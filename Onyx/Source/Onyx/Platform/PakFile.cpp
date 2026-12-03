#include "oxpch.h"

#include "Onyx/Platform/PakFile.h"

// WP 2.0's stub definitions (Arch D109): the engine and the test executables link before WP 2.4 replaces this file with
// the pak reader. Every operation that returns a Result reports Unsupported and Find returns nullptr.
namespace Onyx {

	namespace {

		// The result of every stubbed operation; operation names it with its path
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the Platform pak reader is a stub", operation),
				.Hint = "WP 2.4 implements Platform's OS services (Arch D109)" };
		}

	}

	Result<Ref<PakFile>> PakFile::Open(std::string_view path)
	{
		return MakeStubError(fmt::format("PakFile::Open(\"{}\")", path));
	}

	const PakEntry* PakFile::Find(std::string_view) const
	{
		return nullptr;
	}

	Result<Buffer> PakFile::Read(const PakEntry& entry) const
	{
		return MakeStubError(fmt::format("PakFile::Read(\"{}\", \"{}\")", m_Path, entry.Path));
	}

	Result<Scope<VFSFile>> PakFile::OpenStream(const PakEntry& entry) const
	{
		return MakeStubError(fmt::format("PakFile::OpenStream(\"{}\", \"{}\")", m_Path, entry.Path));
	}

	Result<void> PakFile::VerifyAll() const
	{
		return MakeStubError(fmt::format("PakFile::VerifyAll(\"{}\")", m_Path));
	}

}
