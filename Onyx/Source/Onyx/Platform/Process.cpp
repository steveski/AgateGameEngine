#include "oxpch.h"

#include "Onyx/Platform/Process.h"

// WP 2.0's stub definitions (Arch D109): the engine and the test executables link before WP 2.4 replaces this file with
// the process services. Every function that returns a Result reports Unsupported, so no Process exists; the others
// return the neutral values Process.h names.
namespace Onyx {

	namespace {

		// The result of every stubbed operation
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the Platform process services are a stub", operation),
				.Hint = "WP 2.4 implements Platform's OS services (Arch D109)" };
		}

	}

	struct Process::Implementation
	{};

	std::optional<std::string> ReadEnvironmentVariable(std::string_view)
	{
		return std::nullopt;
	}

	Result<void> WriteEnvironmentVariable(std::string_view name, std::optional<std::string_view>)
	{
		return MakeStubError(fmt::format("WriteEnvironmentVariable(\"{}\")", name));
	}

	uint32_t GetCurrentProcessID()
	{
		return 0;
	}

	bool IsProcessAlive(uint32_t)
	{
		return false;
	}

	std::string GetMathLibraryVersion()
	{
		return {};
	}

	Result<Scope<Process>> Process::Start(const ProcessSpecification& specification)
	{
		return MakeStubError(fmt::format("Process::Start(\"{}\")", specification.Executable));
	}

	Process::~Process() = default;

	Result<void> Process::WriteStdin(std::span<const std::byte>)
	{
		return MakeStubError("Process::WriteStdin");
	}

	void Process::CloseStdin()
	{}

	bool Process::Pump(uint32_t)
	{
		return true;
	}

	std::optional<std::string> Process::TakeStdoutLine()
	{
		return std::nullopt;
	}

	std::string Process::TakeStdout()
	{
		return {};
	}

	std::string Process::TakeStderr()
	{
		return {};
	}

	void Process::Kill()
	{}

	std::optional<ProcessExit> Process::GetExit() const
	{
		return std::nullopt;
	}

	uint32_t Process::GetPid() const
	{
		return 0;
	}

	bool Process::IsOutputTruncated() const
	{
		return false;
	}

	Process::Process() = default;

	Result<ProcessResult> RunProcess(const ProcessSpecification& specification, uint32_t)
	{
		return MakeStubError(fmt::format("RunProcess(\"{}\")", specification.Executable));
	}

}
