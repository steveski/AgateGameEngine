#include "oxpch.h"

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Process.h"
#include "OnyxTools/Import/EnvironmentImporter.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <variant>

namespace Onyx {

	namespace {

		// One built-in environment that OnyxResources cooks at build time (Design/Assets.md §8,
		// cmake/OnyxResources.cmake)
		struct EngineEnvironment
		{
			std::string_view Name;   // <bin>/Resources/Environments/<Name>.oxenv
			std::string_view Source; // The pinned Radiance HDR file, relative to the repository
		};

		constexpr std::array<EngineEnvironment, 2> EngineEnvironments = { {
			{ "Studio", "Vendor/PolyHaven/studio_small_09_2k.hdr" },
			{ "Outdoor", "Vendor/PolyHaven/kloofendal_48d_partly_cloudy_puresky_2k.hdr" },
		} };

		// The engine fonts that OnyxResources copies to <bin>/Resources/Fonts/ (D26)
		constexpr std::array<std::string_view, 2> EngineFonts = { "Roboto-Medium.ttf", "Cousine-Regular.ttf" };

		std::string GetCookerPath()
		{
#if defined(_WIN32)
			return JoinPath(Testing::GetBinaryDirectory(), "OnyxCooker.exe");
#else
			return JoinPath(Testing::GetBinaryDirectory(), "OnyxCooker");
#endif
		}

		bool HaveEqualBytes(const Buffer& first, const Buffer& second)
		{
			return std::ranges::equal(first.GetBytes(), second.GetBytes());
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("EngineResources: two cooks of each HDRI equal each other and <bin>/Resources")
		{
			for (const EngineEnvironment& environment : EngineEnvironments)
			{
				CAPTURE(environment.Name);
				const Testing::TempDirectory directory;
				const std::string source = JoinPath(Testing::GetRepositoryDirectory(), environment.Source);
				const std::array<std::string, 2> outputs = { JoinPath(directory.GetPath(), "First.oxenv"),
					JoinPath(directory.GetPath(), "Second.oxenv") };
				for (const std::string& output : outputs)
				{
					const ProcessResult run = Testing::RunChildProcess(
						GetCookerPath(), { "--engine-environment", "--input", source, "--output", output });
					CAPTURE(run.Stderr);
					REQUIRE(run.Exit.Kind == ProcessExitKind::Exited);
					REQUIRE(run.Exit.Code == 0);
					// The engine form reports through the log only
					CHECK(run.Stdout.empty());
				}
				const Buffer first = Testing::RequireValue(FileSystem::ReadFile(outputs[0]));
				const Buffer second = Testing::RequireValue(FileSystem::ReadFile(outputs[1]));
				const std::string builtPath = JoinPath(Testing::GetBinaryDirectory(),
					"Resources/Environments/" + std::string(environment.Name) + ".oxenv");
				const Buffer built = Testing::RequireValue(FileSystem::ReadFile(builtPath));
				CHECK(HaveEqualBytes(first, second));
				CHECK(HaveEqualBytes(first, built));

				// The engine environment is the environment importer's product, which the reader accepts
				const Testing::ImportCapture capture = Testing::CaptureImport(EnvironmentImporter{},
					Testing::MakeImportSource("Assets/Environments/Sky.hdr",
						Testing::ReadRepositoryFile(environment.Source), std::monostate{}));
				REQUIRE(capture.Succeeded);
				const Buffer& product = Testing::RequireProduct(capture, AssetType::Environment, 0);
				CHECK(HaveEqualBytes(first, product));
				const Result<EnvironmentData> read = ReadCookedEnvironment(first);
				REQUIRE(read.IsOk());
				CHECK(read.GetValue().Width == 2 * read.GetValue().Height);
			}
		}

		TEST_CASE("EngineResources: the engine fonts are the pinned Dear ImGui fonts")
		{
			for (const std::string_view font : EngineFonts)
			{
				CAPTURE(font);
				const Buffer pinned = Testing::ReadRepositoryFile("Vendor/ImGui/misc/fonts/" + std::string(font));
				const Buffer built = Testing::RequireValue(FileSystem::ReadFile(
					JoinPath(Testing::GetBinaryDirectory(), "Resources/Fonts/" + std::string(font))));
				CHECK(HaveEqualBytes(built, pinned));
			}
		}
	}

}
