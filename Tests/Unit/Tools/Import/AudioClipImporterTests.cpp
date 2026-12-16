#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Buffer.h"
#include "OnyxTools/Import/AudioClipImporter.h"
#include "Support/Testing.h"
#include "Unit/Audio/AudioClipProbeFiles.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>

#include <string_view>
#include <utility>

namespace Onyx {

	namespace {

		constexpr std::string_view ClipPath = "Assets/Audio/Theme.wav";

		Testing::ImportCapture ImportClip(std::string_view path, Buffer bytes, bool stream = false)
		{
			const AudioClipImporter importer{};
			return Testing::CaptureImport(importer,
				Testing::MakeImportSource(path, std::move(bytes), AudioClipImportSettings{ .Stream = stream }));
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("AudioClipImporter: truncated WAV, Ogg Vorbis and FLAC files are errors" * OX_TEST_PENDING("3.2"))
		{
			std::string_view path;
			Buffer bytes;
			SUBCASE("WAV")
			{
				path = "Assets/Audio/Theme.wav";
				bytes = Testing::TakeFirstHalf(Testing::MakeWavFile(2, 44100, 4410));
			}
			SUBCASE("Ogg Vorbis")
			{
				path = "Assets/Audio/Theme.ogg";
				bytes = Testing::TakeFirstHalf(Testing::ReadRepositoryFile(Testing::VorbisFixture));
			}
			SUBCASE("FLAC")
			{
				path = "Assets/Audio/Theme.flac";
				bytes = Testing::TakeFirstHalf(Testing::ReadRepositoryFile(Testing::FlacFixture));
			}

			const Testing::ImportCapture capture = ImportClip(path, std::move(bytes));
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);
			CHECK(capture.Products.empty());
		}

		TEST_CASE("AudioClipImporter: the length of 48000-stereo.ogg equals a full decode in 48 kHz frames"
			* OX_TEST_PENDING("3.2"))
		{
			// Arch D59: the clip info's LengthFrames ends and wraps every voice, so it must count every decoded frame
			Buffer bytes = Testing::ReadRepositoryFile(Testing::VorbisFixture);
			const Testing::VorbisDecode expected = Testing::DecodeVorbis(bytes);
			REQUIRE(expected.Succeeded);
			REQUIRE(expected.SampleRate == 48000);
			REQUIRE(expected.Frames > 0);

			const Testing::ImportCapture capture = ImportClip("Assets/Audio/Theme.ogg", std::move(bytes));
			REQUIRE(capture.Succeeded);
			CHECK(capture.Products.size() == 1);
			CHECK(capture.SubAssets.empty());
			const CookedClipInfo info = Testing::ReadClipInfoProduct(capture);
			CHECK(info.LengthFrames == expected.Frames);
			CHECK(info.SourceFrames == expected.Frames);
			CHECK(info.SourceRate == 48000);
			CHECK(info.Channels == expected.Channels);
		}

		TEST_CASE("AudioClipImporter: a clip without frames is an error" * OX_TEST_PENDING("3.2"))
		{
			const Testing::ImportCapture capture = ImportClip(ClipPath, Testing::MakeWavFile(2, 48000, 0));
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);
			CHECK(capture.Products.empty());
		}

		TEST_CASE("AudioClipImporter: the product is the probe's clip info and an info diagnostic reports it"
			* OX_TEST_PENDING("3.2"))
		{
			const Testing::ImportCapture capture = ImportClip(ClipPath, Testing::MakeWavFile(2, 22050, 1000));
			REQUIRE(capture.Succeeded);
			CHECK(capture.Products.size() == 1);
			CHECK(capture.SubAssets.empty());
			const CookedClipInfo info = Testing::ReadClipInfoProduct(capture);
			CHECK(info.LengthFrames == 2177); // ceil(1000 × 48000 / 22050)
			CHECK(info.SourceFrames == 1000);
			CHECK(info.SourceRate == 22050);
			CHECK(info.Channels == 2);
			CHECK(capture.FindDiagnosticNaming(DiagnosticSeverity::Info, "22050") != nullptr);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Warning) == nullptr);
		}

		TEST_CASE("AudioClipImporter: a clip longer than 300 s warns unless it streams" * OX_TEST_PENDING("3.2"))
		{
			// Audio refuses to load a clip above 300 × 48000 frames whole (Audio.md §6.4). At 1000 Hz, 300,000 frames
			// play exactly 300 s and one frame more plays 48 output frames longer.
			const Testing::ImportCapture exact = ImportClip(ClipPath, Testing::MakeWavFile(1, 1000, 300000));
			REQUIRE(exact.Succeeded);
			const CookedClipInfo exactInfo = Testing::ReadClipInfoProduct(exact);
			CHECK(exactInfo.LengthFrames == 14400000);
			CHECK(exact.FindDiagnostic(DiagnosticSeverity::Warning) == nullptr);

			const Testing::ImportCapture longer = ImportClip(ClipPath, Testing::MakeWavFile(1, 1000, 300001));
			REQUIRE(longer.Succeeded);
			const CookedClipInfo longerInfo = Testing::ReadClipInfoProduct(longer);
			CHECK(longerInfo.LengthFrames == 14400048);
			CHECK(longer.CountDiagnostics(DiagnosticSeverity::Warning) == 1);

			const Testing::ImportCapture streamed = ImportClip(ClipPath, Testing::MakeWavFile(1, 1000, 300001), true);
			REQUIRE(streamed.Succeeded);
			CHECK(streamed.Products.size() == 1);
			CHECK(streamed.FindDiagnostic(DiagnosticSeverity::Warning) == nullptr);
		}
	}

}
