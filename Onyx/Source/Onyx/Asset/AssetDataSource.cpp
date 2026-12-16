#include "oxpch.h"

#include "Onyx/Asset/AssetDataSource.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Platform/PakFile.h"
#include "Onyx/Platform/VirtualFileSystem.h"

#include <string_view>
#include <vector>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// The sources hold no data: scans report nothing, reads and PakSource::Create report Unsupported, nothing changes, no
// cook leaves diagnostics and nothing is read-only.
namespace Onyx {

	namespace {

		// The result of every stubbed operation; operation names it with its input
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the Asset module is a stub", operation),
				.Hint = "WP 3.1 implements the Asset module (Arch D109)" };
		}

	}

	struct ProjectDirectorySource::Implementation
	{};

	ProjectDirectorySource::ProjectDirectorySource(std::string_view, const VirtualFileSystem&, ProjectAccess)
		: m_Implementation(CreateScope<Implementation>())
	{}

	ProjectDirectorySource::~ProjectDirectorySource() = default;

	AssetRefreshReport ProjectDirectorySource::Scan(AssetRegistry&)
	{
		return {};
	}

	Result<Buffer> ProjectDirectorySource::ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry&)
	{
		return MakeStubError(fmt::format("ProjectDirectorySource::ReadRuntimeData(\"{}\")", metadata.Path));
	}

	bool ProjectDirectorySource::PollForChanges(float)
	{
		return false;
	}

	std::vector<AssetDiagnostic> ProjectDirectorySource::GetCookDiagnostics(AssetHandle) const
	{
		return {};
	}

	bool ProjectDirectorySource::IsReadOnly() const
	{
		return false;
	}

	// NOLINTNEXTLINE(performance-unnecessary-value-param): a sink of the frozen interface; WP 3.1 keeps the function
	void ProjectDirectorySource::SetCookFunction(CookFunction)
	{}

	struct PakSource::Implementation
	{};

	// NOLINTNEXTLINE(performance-unnecessary-value-param): a sink of the frozen interface; WP 3.1 keeps the pak
	Result<Scope<PakSource>> PakSource::Create(Ref<const PakFile>)
	{
		return MakeStubError("PakSource::Create");
	}

	PakSource::PakSource()
		: m_Implementation(CreateScope<Implementation>())
	{}

	PakSource::~PakSource() = default;

	AssetRefreshReport PakSource::Scan(AssetRegistry&)
	{
		return {};
	}

	Result<Buffer> PakSource::ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry&)
	{
		return MakeStubError(fmt::format("PakSource::ReadRuntimeData(\"{}\")", metadata.Path));
	}

	bool PakSource::PollForChanges(float)
	{
		return false;
	}

	std::vector<AssetDiagnostic> PakSource::GetCookDiagnostics(AssetHandle) const
	{
		return {};
	}

	bool PakSource::IsReadOnly() const
	{
		return false;
	}

}
