#include "oxpch.h"

#include "Onyx/Core/CoverageDump.h"

#include "Onyx/Core/Hash.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Reflection.h"

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace Onyx {

	template<>
	std::span<const std::string_view> GetEnumNames<CoverageKind>()
	{
		static constexpr std::array<std::string_view, 4> Names = { "Commands", "LuaBindings", "ComponentFields",
			"Components" };
		return Names;
	}

	template<>
	void DescribeType(TypeBuilder<CoverageDump>& type)
	{
		type.Name("CoverageDump")
			.Documentation("The coverage counters of one kind that one producer process counted (Arch D101).");
		type.Field("Kind", &CoverageDump::Kind, "What the dump counts.");
		type.Field("Producer", &CoverageDump::Producer, "Fixed identity of the producing program, such as OnyxPlayer.");
		type.Field("Project", &CoverageDump::Project, "The only project the counting process opened, else empty.");
		type.Field("TestCase", &CoverageDump::TestCase, "The doctest case that wrote or recorded the dump.");
		type.Field("BuildID", &CoverageDump::BuildID, "The build ID of the producer.");
		type.Field("Pid", &CoverageDump::Pid, "The process ID of the counting process.");
		type.Field(
			"Entries", &CoverageDump::Entries, "Every ID of the producer's universe with its count, zeros included.");
		type.Field("Asserted", &CoverageDump::Asserted,
			"The IDs entered inside passing cases with checks, with their counts; empty for Commands.");
		type.Field("UniverseHash", &CoverageDump::UniverseHash,
			"FNV-1a 64 of the IDs of Entries joined by newlines, as 16 lowercase hex digits.");
	}

	std::string ComputeCoverageUniverseHash(const JSON& entries)
	{
		OX_CORE_ASSERT(entries.is_object(), "A coverage universe is the object of a dump's Entries");
		// The keys of a JSON object iterate in ascending byte order (std::map), the order every producer hashes in
		FNV1a64 hash;
		bool isFirst = true;
		for (const auto& entry : entries.items())
		{
			if (!isFirst)
				hash.Update(std::string_view("\n"));
			hash.Update(std::string_view(entry.key()));
			isFirst = false;
		}
		return ToHex64(hash.GetHash());
	}

	const DocumentMigrations& GetCoverageDumpMigrations()
	{
		static const DocumentMigrations CoverageDumpMigrations = {
			.Type = "CoverageDump", .CurrentVersion = 1, .OldestVersion = 1, .Steps = {}
		};
		return CoverageDumpMigrations;
	}

}
