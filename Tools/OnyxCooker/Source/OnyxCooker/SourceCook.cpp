#include "OnyxCooker/SourceCook.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxCooker/CookReport.h"
#include "OnyxCooker/CookerArguments.h"
#include "OnyxCooker/CookerExit.h"
#include "OnyxCooker/CookerOutput.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "OnyxTools/Import/AssetImporter.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Cooker {

	namespace {

		// The command line's paths of the cook, made absolute
		struct CookPaths
		{
			std::string Input = {};
			std::string Output = {};
			std::optional<std::string> Meta = {};
		};

		// value, the path of the argument flag, made absolute; an error names both
		Result<std::string> MakeArgumentAbsolute(std::string_view flag, const std::string& value)
		{
			const Result<std::string> absolute = FileSystem::MakeAbsolute(value);
			if (absolute.IsOk())
				return absolute.GetValue();
			Error error = absolute.GetError();
			error.Message = fmt::format("{} {} cannot be made absolute: {}", flag, value, error.Message);
			return error;
		}

		// value, the path of the optional argument flag, made absolute; nullopt stays nullopt
		Result<std::optional<std::string>> MakeOptionalArgumentAbsolute(
			std::string_view flag, const std::optional<std::string>& value)
		{
			if (!value.has_value())
				return std::optional<std::string>();
			Result<std::string> absolute = MakeArgumentAbsolute(flag, *value);
			if (!absolute.IsOk())
				return absolute.GetError();
			return std::optional<std::string>(std::move(absolute).GetValue());
		}

		// The cook's paths of arguments made absolute (--report resolves on its own); the first error
		Result<CookPaths> MakePathsAbsolute(const CookerArguments& arguments)
		{
			Result<std::string> input = MakeArgumentAbsolute("--input", arguments.Input);
			if (!input.IsOk())
				return input.GetError();
			Result<std::string> output = MakeArgumentAbsolute("--output", arguments.Output);
			if (!output.IsOk())
				return output.GetError();
			Result<std::optional<std::string>> meta = MakeOptionalArgumentAbsolute("--meta", arguments.Meta);
			if (!meta.IsOk())
				return meta.GetError();
			return CookPaths{ .Input = std::move(input).GetValue(),
				.Output = std::move(output).GetValue(),
				.Meta = std::move(meta).GetValue() };
		}

		// The types that CookSource cooks: those with an importer (OnyxTools/Cook/AssetCooker.h)
		bool HasImporter(AssetType type)
		{
			switch (type)
			{
				case AssetType::Texture:
				case AssetType::Environment:
				case AssetType::Model:
				case AssetType::AudioClip:
				case AssetType::Font:
				case AssetType::Script:
					return true;
				default:
					return false;
			}
		}

		// error's message and hint as one diagnostic sentence, the form of the cook's own diagnostics
		std::string DescribeError(const Error& error)
		{
			if (error.Hint.empty())
				return error.Message;
			return fmt::format("{}: {}", error.Message, error.Hint);
		}

		AssetDiagnostic MakeErrorDiagnostic(std::string_view path, std::string message, std::string pointer = {})
		{
			return AssetDiagnostic{ .Severity = DiagnosticSeverity::Error,
				.Path = std::string(path),
				.Pointer = std::move(pointer),
				.Message = std::move(message) };
		}

		AssetDiagnostic MakeErrorDiagnostic(std::string_view path, const Error& error)
		{
			return MakeErrorDiagnostic(path, DescribeError(error), error.Pointer);
		}

		Error MakeMetaError(std::string message, std::string pointer)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = std::move(message),
				.Pointer = std::move(pointer),
				.Hint =
					"OnyxCooker reads a .meta and never writes one, so it cannot assign handles: pass the .meta that "
					"the editor keeps beside the source, or cook without --meta" };
		}

		// Why OnyxCooker cannot use handle (§2.2): the editor re-keys a null or reserved handle, the cooker cannot
		std::optional<std::string> DescribeUnusableHandle(AssetHandle handle)
		{
			if (!handle.IsValid())
				return std::string("no handle (null)");
			if (handle.GetValue() < AssetHandle::FirstGenerated)
				return fmt::format("the reserved handle {}", handle.ToString());
			return std::nullopt;
		}

		// The JSON Pointer of the Handle of the sub-asset (kind, index) in the .meta document as written: the reader
		// sorts the rows by (Kind name, Index), so a row's place in AssetMeta::SubAssets may differ from its place in
		// the file. The reader has checked every row's keys and that (Kind, Index) occurs once.
		std::string FindSubAssetHandlePointer(const JSON& document, AssetType kind, uint32_t index)
		{
			const auto rows = document.find("SubAssets");
			if (rows == document.end() || !rows->is_array())
				return "/SubAssets";
			for (size_t row = 0; row < rows->size(); ++row)
			{
				const JSON& entry = (*rows)[row];
				const auto entryKind = entry.find("Kind");
				const auto entryIndex = entry.find("Index");
				if (entryKind != entry.end() && entryKind->is_string()
					&& entryKind->get_ref<const std::string&>() == GetAssetTypeName(kind) && entryIndex != entry.end()
					&& entryIndex->is_number_unsigned() && entryIndex->get<uint64_t>() == index)
				{
					return AppendJSONPointer(AppendJSONPointer("/SubAssets", row), "Handle");
				}
			}
			return "/SubAssets";
		}

		// The .meta at file for a source of type type (§2.2, §8): DeserializeAssetMeta's strict reading, then what the
		// cooker needs beyond it because it never re-keys or writes a .meta. The .meta's AssetType is the source's, so
		// its settings are the source type's alternative; its handles are neither null nor reserved; no sub-asset has
		// the source's handle, which would name two assets. Errors carry the JSON Pointer of the offending field.
		Result<AssetMeta> ReadMeta(const std::string& file, AssetType type)
		{
			const Result<Buffer> bytes = FileSystem::ReadFile(file, JSONParseOptions().MaxBytes);
			if (!bytes.IsOk())
				return bytes.GetError();
			const Result<JSON> document = ParseJSON(bytes.GetValue().GetText(), { .SourceName = file });
			if (!document.IsOk())
				return document.GetError();
			Result<AssetMeta> meta = DeserializeAssetMeta(document.GetValue(), file);
			if (!meta.IsOk())
				return meta;

			const AssetMeta& value = meta.GetValue();
			if (value.AssetType != type)
			{
				return MakeMetaError(fmt::format("{} is the .meta of a {} source, while the source is a {}", file,
										 GetAssetTypeName(value.AssetType), GetAssetTypeName(type)),
					"/AssetType");
			}
			if (const std::optional<std::string> problem = DescribeUnusableHandle(value.Handle))
				return MakeMetaError(fmt::format("{} gives the source {}", file, *problem), "/Handle");
			for (const SubAssetRecord& record : value.SubAssets)
			{
				std::optional<std::string> problem = DescribeUnusableHandle(record.Handle);
				if (!problem.has_value() && record.Handle == value.Handle)
					problem = fmt::format("the source's own handle {}", record.Handle.ToString());
				if (problem.has_value())
				{
					return MakeMetaError(fmt::format("{} gives the sub-asset {} #{} {}", file,
											 GetAssetTypeName(record.Kind), record.Index, *problem),
						FindSubAssetHandlePointer(document.GetValue(), record.Kind, record.Index));
				}
			}
			return meta;
		}

		// The parent handle of a source cooked without --meta (§8): the first 8 bytes of the SHA-256 digest of its
		// bytes read big-endian, which are the digest's first 16 hex digits, with bit 63 set, so that the handle is
		// neither null nor reserved and equal sources get equal handles
		AssetHandle MakeDefaultHandle(std::span<const std::byte> bytes)
		{
			SHA256 hash;
			hash.Update(bytes);
			const std::array<std::byte, SHA256::DigestSize> digest = hash.Finalize();
			uint64_t value = 0;
			for (size_t index = 0; index < sizeof(uint64_t); ++index)
				value = (value << 8u) | std::to_integer<uint64_t>(digest[index]);
			return AssetHandle(value | (uint64_t{ 1 } << 63u));
		}

		// The cook of RunSourceCook up to and including CookSource; each Error before CookSource ends it with the
		// recorded table (empty without a usable .meta) and no product
		CookOutput Cook(const CookPaths& paths, const std::string& projectPath)
		{
			CookOutput output;
			const AssetType type = GetAssetTypeForPath(projectPath);
			if (!HasImporter(type))
			{
				output.Diagnostics.push_back(MakeErrorDiagnostic(projectPath,
					fmt::format("{} is a source of type {}, which no importer cooks: OnyxCooker cooks Texture, "
								"Environment, Model, AudioClip, Font and Script sources",
						paths.Input, GetAssetTypeName(type))));
				return output;
			}

			AssetHandle handle;
			ImportSettings settings = GetDefaultImportSettings(type);
			std::vector<SubAssetRecord> recorded;
			if (paths.Meta.has_value())
			{
				Result<AssetMeta> meta = ReadMeta(*paths.Meta, type);
				if (!meta.IsOk())
				{
					output.Diagnostics.push_back(MakeErrorDiagnostic(projectPath + ".meta", meta.GetError()));
					return output;
				}
				handle = meta.GetValue().Handle;
				settings = meta.GetValue().Importer;
				recorded = std::move(meta.GetValue().SubAssets);
				output.SubAssets = recorded;
			}

			Result<ImportSource> read = ReadImportSource(paths.Input, projectPath, type, handle, settings);
			if (!read.IsOk())
			{
				output.Diagnostics.push_back(MakeErrorDiagnostic(projectPath, read.GetError()));
				return output;
			}
			ImportSource& source = read.GetValue();
			if (!paths.Meta.has_value())
				source.Handle = MakeDefaultHandle(source.Bytes.GetBytes());

			// CookSource needs an existing directory; the cooker creates a missing one with its parents (§8)
			if (const Result<void> created = FileSystem::CreateDirectories(paths.Output); !created.IsOk())
			{
				output.Diagnostics.push_back(MakeErrorDiagnostic(projectPath,
					fmt::format("The output directory {} cannot be created: {}", paths.Output,
						DescribeError(created.GetError()))));
				return output;
			}

			// Outside the recorded table only the source itself holds a handle, so no sub-asset may take it (§2.3)
			const AssetHandle parent = source.Handle;
			return CookSource(
				type, source, recorded, paths.Output, [parent](AssetHandle candidate) { return candidate == parent; });
		}

		// Cook, with std::bad_alloc as an Error diagnostic as in AssetCooker::Cook: the unwinding has freed what the
		// cook held, and CookSource has discarded what it staged
		CookOutput CookCatchingOutOfMemory(const CookPaths& paths, const std::string& projectPath)
		{
			try
			{
				return Cook(paths, projectPath);
			}
			catch (const std::bad_alloc&)
			{
				CookOutput output;
				output.Diagnostics.push_back(
					MakeErrorDiagnostic(projectPath, fmt::format("Cooking {} ran out of memory", paths.Input)));
				return output;
			}
		}

		// Writes the report of output to file atomically, when there is one, and then to stdout; false, after an Error
		// log line, when a write fails or a string of the report is not well-formed UTF-8 (one of a path, say)
		bool WriteReport(const CookOutput& output, const std::optional<std::string>& file)
		{
			const Result<std::string> text =
				WriteJSON(MakeCookReport(output.Products, output.SubAssets, output.Diagnostics));
			if (!text.IsOk())
			{
				OX_ERROR("The cook report cannot be written: {}", text.GetError().ToString());
				return false;
			}

			const std::string_view bytes = text.GetValue();
			bool isWritten = true;
			if (file.has_value())
			{
				const Result<void> written = FileSystem::WriteFileAtomic(
					*file, std::as_bytes(std::span<const char>(bytes.data(), bytes.size())));
				if (!written.IsOk())
				{
					OX_ERROR("The cook report cannot be written to {}: {}", *file, written.GetError().ToString());
					isWritten = false;
				}
			}
			if (!WriteToStream(stdout, bytes))
			{
				OX_ERROR("The cook report cannot be written to stdout");
				isWritten = false;
			}
			return isWritten;
		}

	}

	CookerExit RunSourceCook(const CookerArguments& arguments)
	{
		OX_ASSERT(arguments.Mode == CookerMode::Cook, "RunSourceCook runs the cook form only");

		// The report file resolves on its own, so that it receives the report of a cook whose other paths fail
		const Result<std::optional<std::string>> reportFile =
			MakeOptionalArgumentAbsolute("--report", arguments.Report);
		const Result<CookPaths> paths = MakePathsAbsolute(arguments);
		// The project path that the source would have in a project; it names the source in every diagnostic
		const std::string projectPath =
			fmt::format("Assets/{}", GetFileName(paths.IsOk() ? paths.GetValue().Input : arguments.Input));

		CookOutput output;
		if (!reportFile.IsOk())
			output.Diagnostics.push_back(MakeErrorDiagnostic(projectPath, reportFile.GetError()));
		else if (!paths.IsOk())
			output.Diagnostics.push_back(MakeErrorDiagnostic(projectPath, paths.GetError()));
		else
			output = CookCatchingOutOfMemory(paths.GetValue(), projectPath);

		for (const AssetDiagnostic& diagnostic : output.Diagnostics)
			LogDiagnostic(diagnostic, diagnostic.Path);
		const bool isReported = WriteReport(output, reportFile.IsOk() ? reportFile.GetValue() : std::nullopt);
		return isReported && !HasErrors(output.Diagnostics) ? CookerExit::Success : CookerExit::Failure;
	}

}
