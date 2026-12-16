#include "oxpch.h"

#include "Onyx/Asset/CookKey.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/Internal/GlbContainer.h"
#include "Onyx/Asset/Internal/UriDecoding.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Platform/FileSystem.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// Item 1 of the §5 byte sequence: "OnyxCookKey" and a 0 byte
		constexpr std::string_view CookKeyTag("OnyxCookKey\0", 12);

		// The deepest JSON nesting that FindGltfDependencies parses (A5): far beyond real glTF documents, and the bound
		// that keeps a hostile one from exhausting the stack
		constexpr uint32_t MaxGltfJSONDepth = 64;

		void UpdateUInt8(SHA256& hash, uint8_t value)
		{
			const std::array<std::byte, 1> bytes = { std::byte{ value } };
			hash.Update(bytes);
		}

		void UpdateUInt32(SHA256& hash, uint32_t value)
		{
			std::array<std::byte, 4> bytes = {};
			for (size_t index = 0; index < bytes.size(); ++index)
				bytes[index] = static_cast<std::byte>((value >> (8 * index)) & 0xFFu);
			hash.Update(bytes);
		}

		void UpdateUInt64(SHA256& hash, uint64_t value)
		{
			std::array<std::byte, 8> bytes = {};
			for (size_t index = 0; index < bytes.size(); ++index)
				bytes[index] = static_cast<std::byte>((value >> (8 * index)) & 0xFFu);
			hash.Update(bytes);
		}

		// The canonical text (WriteJSON) of member of the .meta document, without the final newline
		std::string GetCanonicalMemberText(const JSON& document, std::string_view member)
		{
			const auto found = document.find(member);
			OX_CORE_ASSERT(found != document.end(), "SerializeAssetMeta wrote no '{}'", member);
			if (found == document.end())
				return {};
			Result<std::string> text = WriteJSON(*found);
			// SerializeAssetMeta writes finite settings and the UTF-8 names of a valid .meta
			OX_CORE_ASSERT(text.IsOk(), "The .meta '{}' of a cook key has no canonical text: {}", member,
				text.IsOk() ? std::string() : text.GetError().ToString());
			if (!text.IsOk())
				return {};
			std::string canonical = std::move(text).GetValue();
			if (canonical.ends_with('\n'))
				canonical.pop_back();
			return canonical;
		}

		// A FindGltfDependencies failure: messages name the source and carry the JSON Pointer of the value
		Error MakeDependencyError(ErrorCode code, std::string_view sourcePath, std::string_view rule,
			std::string pointer, std::string hint = {})
		{
			return Error{ .Code = code,
				.Message = fmt::format("{}: {}", sourcePath, rule),
				.Pointer = std::move(pointer),
				.Hint = std::move(hint) };
		}

		// The project path of the external file that uri (a string at pointer, not a data: URI) names beside the glTF
		// source at sourcePath, resolved like cgltf_load_buffer_file: percent-decoded, then appended to the source's
		// folder
		Result<std::string> ResolveGltfUri(
			std::string_view uri, std::string_view sourcePath, const std::string& pointer)
		{
			const std::string decoded = Utils::DecodeUri(uri);
			std::string_view escape;
			switch (Utils::GetUriEscape(decoded))
			{
				case Utils::UriEscape::None:
					break;
				case Utils::UriEscape::URL:
					escape = "is a URL";
					break;
				case Utils::UriEscape::AbsolutePath:
					escape = "is an absolute path";
					break;
				case Utils::UriEscape::ParentSegment:
					escape = "has a '..' segment";
					break;
			}
			const std::string shown = decoded == uri
				? Utils::QuoteUri(uri)
				: fmt::format("{} (decoded {})", Utils::QuoteUri(uri), Utils::QuoteUri(decoded));
			if (!escape.empty())
			{
				return MakeDependencyError(ErrorCode::PathOutsideProject, sourcePath,
					fmt::format(
						"the URI {} {}: a glTF model reads only files in its own folder and below", shown, escape),
					pointer, "Keep the model's buffers and images beside it and name them by relative paths");
			}

			const std::string_view folder = GetParentPath(sourcePath);
			std::string path = folder.empty() ? decoded : fmt::format("{}/{}", folder, decoded);
			const Result<void> valid = ValidateProjectPath(path);
			if (!valid.IsOk())
			{
				return MakeDependencyError(ErrorCode::ParseError, sourcePath,
					fmt::format("the URI {} names no valid project path: {}", shown, valid.GetError().Message),
					pointer);
			}
			return path;
		}

		// Appends the files that the "uri" members of the array at key of root name, in array order, to dependencies,
		// skipping data: URIs and the paths in listed
		Result<void> AppendUriDependencies(const JSON& root, std::string_view key, std::string_view sourcePath,
			std::set<std::string, std::less<>>& listed, std::vector<std::string>& dependencies)
		{
			const auto array = root.find(key);
			if (array == root.end())
				return {};
			const std::string arrayPointer = AppendJSONPointer("", key);
			if (!array->is_array())
			{
				return MakeDependencyError(ErrorCode::ParseError, sourcePath,
					fmt::format("'{}' must be an array, not {}", key, array->type_name()), arrayPointer);
			}

			for (size_t index = 0; index < array->size(); ++index)
			{
				const JSON& element = (*array)[index];
				const std::string elementPointer = AppendJSONPointer(arrayPointer, index);
				if (!element.is_object())
				{
					return MakeDependencyError(ErrorCode::ParseError, sourcePath,
						fmt::format("'{}[{}]' must be an object, not {}", key, index, element.type_name()),
						elementPointer);
				}
				const auto uri = element.find("uri");
				if (uri == element.end())
					continue;
				const std::string uriPointer = AppendJSONPointer(elementPointer, "uri");
				if (!uri->is_string())
				{
					return MakeDependencyError(ErrorCode::ParseError, sourcePath,
						fmt::format("'{}[{}].uri' must be a string, not {}", key, index, uri->type_name()), uriPointer);
				}
				const std::string& text = uri->get_ref<const JSON::string_t&>();
				if (Utils::IsDataUri(text))
					continue;

				Result<std::string> path = ResolveGltfUri(text, sourcePath, uriPointer);
				if (!path.IsOk())
					return path.GetError();
				if (listed.insert(path.GetValue()).second)
					dependencies.push_back(std::move(path).GetValue());
			}
			return {};
		}

	}

	CookKey ComputeCookKey(const CookKeyInputs& inputs)
	{
		OX_CORE_ASSERT(inputs.Sources.size() <= std::numeric_limits<uint32_t>::max(),
			"A cook key has {} sources; the count is a u32", inputs.Sources.size());

		SHA256 hash;
		hash.Update(CookKeyTag);
		UpdateUInt32(hash, CookKeyLayoutVersion);
		UpdateUInt32(hash, static_cast<uint32_t>(inputs.ProductType));
		UpdateUInt32(hash, inputs.ProductIndex);
		UpdateUInt32(hash, inputs.ImporterVersion);
		UpdateUInt32(hash, inputs.FormatVersion);
		UpdateUInt64(hash, inputs.CanonicalSettings.size());
		hash.Update(inputs.CanonicalSettings);
		UpdateUInt64(hash, inputs.CanonicalSubAssets.size());
		hash.Update(inputs.CanonicalSubAssets);
		UpdateUInt32(hash, static_cast<uint32_t>(inputs.Sources.size()));
		for (const std::optional<Digest256>& source : inputs.Sources)
		{
			if (source.has_value())
			{
				UpdateUInt8(hash, 1);
				hash.Update(*source);
			}
			else
				UpdateUInt8(hash, 0);
		}
		return hash.Finalize();
	}

	CookKeyInputs MakeCookKeyInputs(const AssetMeta& meta, AssetType productType, uint32_t productIndex,
		std::vector<std::optional<Digest256>> sources)
	{
		const std::optional<uint32_t> importerVersion = GetImporterVersion(meta.AssetType);
		const std::optional<uint32_t> formatVersion = GetCookedFormatVersion(productType);
		OX_CORE_ASSERT(importerVersion.has_value(), "MakeCookKeyInputs needs a cooked source type, not AssetType {}",
			static_cast<uint32_t>(meta.AssetType));
		OX_CORE_ASSERT(formatVersion.has_value(),
			"MakeCookKeyInputs needs a product type with a cooked format, not AssetType {}",
			static_cast<uint32_t>(productType));

		// Paths, the .meta file's own bytes and the source's handle never enter a key (§5): only the canonical text of
		// the two members that change products
		const JSON document = SerializeAssetMeta(meta);
		return CookKeyInputs{ .ProductType = productType,
			.ProductIndex = productIndex,
			.ImporterVersion = importerVersion.value_or(0),
			.FormatVersion = formatVersion.value_or(0),
			.CanonicalSettings = GetCanonicalMemberText(document, "Importer"),
			.CanonicalSubAssets = GetCanonicalMemberText(document, "SubAssets"),
			.Sources = std::move(sources) };
	}

	Result<std::vector<std::string>> FindGltfDependencies(const Buffer& source, std::string_view sourcePath)
	{
		const Result<std::string_view> container = Utils::GetGltfJSONText(source.GetBytes(), sourcePath);
		if (!container.IsOk())
			return container.GetError();

		// cgltf's tokenizer (jsmn) ends the text at its first NUL byte, so a JSON chunk padded with zeros parses; the
		// same text is read here, so both see the same document
		std::string_view text = container.GetValue();
		text = text.substr(0, text.find('\0'));

		// The importer takes sources up to MaxSourceFileSize, and a .gltf that embeds its buffers as data: URIs can be
		// most of that, so that is the bound rather than ParseJSON's default
		Result<JSON> document = ParseJSON(text,
			JSONParseOptions{
				.SourceName = std::string(sourcePath), .MaxBytes = MaxSourceFileSize, .MaxDepth = MaxGltfJSONDepth });
		if (!document.IsOk())
			return document.GetError();
		const JSON& root = document.GetValue();
		if (!root.is_object())
		{
			return MakeDependencyError(ErrorCode::ParseError, sourcePath,
				fmt::format("the glTF document must be a JSON object, not {}", root.type_name()), "");
		}

		// buffers[] before images[], each in array order, every file once (A5)
		std::set<std::string, std::less<>> listed;
		std::vector<std::string> dependencies;
		OX_TRY(AppendUriDependencies(root, "buffers", sourcePath, listed, dependencies));
		OX_TRY(AppendUriDependencies(root, "images", sourcePath, listed, dependencies));
		return dependencies;
	}

}
