#include "oxpch.h"

#include "Onyx/Core/Migrations.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Internal/JSONNumber.h"
#include "Onyx/Core/Internal/JSONTypeName.h"
#include "Onyx/Core/Log.h"

#include <spdlog/fmt/fmt.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx {

	namespace {

		constexpr std::string_view FormatVersionKey = "FormatVersion";
		constexpr std::string_view TypeKey = "Type";

		Error MakeDocumentError(ErrorCode code, std::string message, std::string_view key, std::string hint = {})
		{
			return Error{ .Code = code,
				.Message = std::move(message),
				.Pointer = AppendJSONPointer("", key),
				.Hint = std::move(hint) };
		}

	}

	Result<JSON> MigrateDocument(JSON document, const DocumentMigrations& migrations, std::string_view sourceName)
	{
		OX_CORE_ASSERT(migrations.OldestVersion <= migrations.CurrentVersion
				&& migrations.Steps.size() == migrations.CurrentVersion - migrations.OldestVersion,
			"The '{}' migrations from v{} to v{} need {} steps, not {}", migrations.Type, migrations.OldestVersion,
			migrations.CurrentVersion, migrations.CurrentVersion - migrations.OldestVersion, migrations.Steps.size());

		if (!document.is_object())
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message =
					fmt::format("{} must be a JSON object, not {}", sourceName, Utils::DescribeJSONType(document)) };
		}

		// The keys are looked up in the object's own map, whose iterators always point at a value (nlohmann's
		// iterator can also stand for a primitive, which GCC's -Wnull-dereference cannot rule out at -O3)
		const JSON::object_t& object = document.get_ref<const JSON::object_t&>();
		const auto typeMember = object.find(TypeKey);
		if (typeMember == object.end())
		{
			return MakeDocumentError(ErrorCode::ParseError,
				fmt::format("{} has no 'Type'; expected '{}'", sourceName, migrations.Type), TypeKey);
		}
		const JSON& type = typeMember->second;
		if (!type.is_string())
		{
			return MakeDocumentError(ErrorCode::ParseError,
				fmt::format(
					"{} has a Type that is {}, not '{}'", sourceName, Utils::DescribeJSONType(type), migrations.Type),
				TypeKey);
		}
		if (type.get_ref<const JSON::string_t&>() != migrations.Type)
		{
			return MakeDocumentError(ErrorCode::ParseError,
				fmt::format("{} has the Type {}, not '{}'", sourceName,
					Utils::QuoteText(type.get_ref<const JSON::string_t&>()), migrations.Type),
				TypeKey);
		}

		const auto formatVersionMember = object.find(FormatVersionKey);
		if (formatVersionMember == object.end())
		{
			return MakeDocumentError(ErrorCode::ParseError,
				fmt::format("{} has no 'FormatVersion'; a '{}' document needs one from {} to {}", sourceName,
					migrations.Type, migrations.OldestVersion, migrations.CurrentVersion),
				FormatVersionKey);
		}
		const JSON& formatVersion = formatVersionMember->second;
		// An integral number such as 2.0 counts, as for every reflected integer
		const std::optional<double> versionNumber = Utils::GetIntegralJSONNumber(formatVersion);
		if (!versionNumber)
		{
			const std::string actual = formatVersion.is_number() ? Utils::FormatJSONNumber(formatVersion)
																 : std::string(Utils::DescribeJSONType(formatVersion));
			return MakeDocumentError(ErrorCode::ParseError,
				fmt::format("{} has a FormatVersion that is not an integer: {}", sourceName, actual), FormatVersionKey);
		}
		if (*versionNumber > static_cast<double>(migrations.CurrentVersion))
		{
			return MakeDocumentError(ErrorCode::VersionTooNew,
				fmt::format("{} has FormatVersion {}, newer than the version {} this build reads", sourceName,
					*versionNumber, migrations.CurrentVersion),
				FormatVersionKey, "Open it with the newer Onyx that wrote it");
		}
		if (*versionNumber < static_cast<double>(migrations.OldestVersion))
		{
			return MakeDocumentError(ErrorCode::ParseError,
				fmt::format("{} has FormatVersion {}, older than the oldest version {} this build reads", sourceName,
					*versionNumber, migrations.OldestVersion),
				FormatVersionKey);
		}

		// Within OldestVersion-CurrentVersion, so the conversion is exact
		for (auto version = static_cast<uint32_t>(*versionNumber); version < migrations.CurrentVersion; ++version)
		{
			const MigrationStep step = migrations.Steps[version - migrations.OldestVersion];
			OX_CORE_ASSERT(step != nullptr, "The '{}' migration from v{} is null", migrations.Type, version);
			Result<JSON> migrated = step(std::move(document));
			if (!migrated.IsOk())
				return migrated.GetError();
			document = std::move(migrated).GetValue();
			if (!document.is_object())
			{
				// A step that drops the root object is a bug in its table
				OX_CORE_ASSERT(false, "The '{}' migration from v{} returned {}", migrations.Type, version,
					Utils::DescribeJSONType(document));
				return Error{ .Code = ErrorCode::Internal,
					.Message = fmt::format("The '{}' migration of {} from v{} returned {}, not an object",
						migrations.Type, sourceName, version, Utils::DescribeJSONType(document)) };
			}
			document[FormatVersionKey] = version + 1;
			OX_CORE_INFO("Migrated {} from v{} to v{}", sourceName, version, version + 1);
		}
		document[FormatVersionKey] = migrations.CurrentVersion;
		return document;
	}

	JSON ToDocument(const TypeInfo& type, const void* instance, const DocumentMigrations& migrations)
	{
		JSON document = ToJSON(type, instance);
		OX_CORE_ASSERT(document.is_object() && !document.contains(FormatVersionKey) && !document.contains(TypeKey),
			"'{}' cannot be a document: a TypeInfo never describes the envelope keys FormatVersion and Type",
			type.GetName());
		document[FormatVersionKey] = migrations.CurrentVersion;
		document[TypeKey] = migrations.Type;
		return document;
	}

	Result<void> FromDocument(const TypeInfo& type, JSON document, void* instance, const DocumentMigrations& migrations,
		std::string_view sourceName, const JSONReadOptions& options)
	{
		Result<JSON> migrated = MigrateDocument(std::move(document), migrations, sourceName);
		if (!migrated.IsOk())
			return migrated.GetError();
		JSON fields = std::move(migrated).GetValue();
		fields.erase(FormatVersionKey);
		fields.erase(TypeKey);

		JSONReadOptions readOptions = options;
		readOptions.Code = ErrorCode::ParseError;
		Result<void> read = FromJSON(type, fields, instance, readOptions);
		if (read.IsOk())
			return read;
		// Document errors name the document (Arch §7)
		Error error = read.GetError();
		error.Message = fmt::format("{}: {}", sourceName, error.Message);
		return error;
	}

	JSON GenerateDocumentSchema(const TypeInfo& type, const DocumentMigrations& migrations)
	{
		JSON schema = GenerateJSONSchema(type);
		OX_CORE_ASSERT(schema.is_object(), "The schema of '{}' is not an object", type.GetName());

		JSON& properties = schema["properties"];
		if (!properties.is_object())
			properties = JSON::object();
		OX_CORE_ASSERT(!properties.contains(FormatVersionKey) && !properties.contains(TypeKey),
			"'{}' cannot be a document: a TypeInfo never describes the envelope keys FormatVersion and Type",
			type.GetName());
		const std::string versionDescription = migrations.OldestVersion == migrations.CurrentVersion
			? fmt::format("The format version of the document, {}.", migrations.CurrentVersion)
			: fmt::format("The format version of the document, {} to {}; readers migrate older versions to {}.",
				  migrations.OldestVersion, migrations.CurrentVersion, migrations.CurrentVersion);
		properties[FormatVersionKey] = JSON{ { "type", "integer" }, { "minimum", migrations.OldestVersion },
			{ "maximum", migrations.CurrentVersion }, { "description", versionDescription } };
		properties[TypeKey] = JSON{ { "type", "string" }, { "enum", JSON::array({ migrations.Type }) },
			{ "description", fmt::format("The document type, always '{}'.", migrations.Type) } };

		// The envelope keys first, then the fields the type requires
		JSON required = JSON::array({ FormatVersionKey, TypeKey });
		if (const auto fieldsRequired = schema.find("required"); fieldsRequired != schema.end())
		{
			for (const JSON& field : *fieldsRequired)
				required.push_back(field);
		}
		schema["required"] = std::move(required);
		return schema;
	}

}
