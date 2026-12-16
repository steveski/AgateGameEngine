#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Image.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// The generators of the Feature Test project's binary assets (Design/Testing.md §3 "Generated fixtures", §5.1), which
// Tests/FeatureTest/Provenance.md names. Each builds its file from integer formulas and compile-time float constants
// only, with little-endian fields written byte by byte, PNG files through Image::EncodePNG and the GLB JSON chunk
// through WriteJSONCompact, so GCC, Clang, MSVC and Apple Clang give the same bytes. The case "FeatureTestAssets: every
// committed binary asset equals its generator's output and stays within 64 KiB" checks the committed files against
// them. Pure functions of no input; main thread, like the PNG and JSON writers they call.
namespace Onyx::Testing {

	// The size limit of every asset that Onyx created for the Feature Test project (Testing.md §5.1)
	inline constexpr size_t MaxFeatureTestAssetSize = size_t{ 64 } * 1024;

	// The fixed handles of the generated assets, which their committed .meta files hold
	inline constexpr AssetHandle TinyModelHandle{ 0xfea7000000010001 };
	inline constexpr AssetHandle GridTextureHandle{ 0xfea7000000020001 };
	inline constexpr AssetHandle TinyEnvironmentHandle{ 0xfea7000000030001 };
	inline constexpr AssetHandle ToneClipHandle{ 0xfea7000000040001 };
	inline constexpr AssetHandle LoopClipHandle{ 0xfea7000000040002 };

	// Grid.png: GridSize × GridSize texels, cells of GridCellSize texels
	inline constexpr uint32_t GridSize = 64;
	inline constexpr uint32_t GridCellSize = 8;
	// Tiny.hdr: an equirectangular map twice as wide as it is high (Assets.md §3.3)
	inline constexpr uint32_t TinyHDRWidth = 64;
	inline constexpr uint32_t TinyHDRHeight = 32;
	// Tone.wav: 0.25 s of 16-bit stereo PCM
	inline constexpr uint32_t ToneSampleRate = 44100;
	inline constexpr uint32_t ToneChannelCount = 2;
	inline constexpr uint32_t ToneFrameCount = 11025;
	// Loop.wav: 3 s of 16-bit mono PCM; at 44.1 kHz it would exceed MaxFeatureTestAssetSize
	inline constexpr uint32_t LoopSampleRate = 8000;
	inline constexpr uint32_t LoopFrameCount = 24000;
	// Tiny.glb's embedded PNG, the base color texture of its one material
	inline constexpr uint32_t TinyCheckerSize = 16;

	// Grid.png's texels, RGBA8 and opaque: 8 × 8 cells of 7 × 7 texels whose red rises with the cell column and green
	// with the cell row, blue alternating like a checkerboard, separated by light gray lines one texel wide on every
	// eighth row and column (the first included), so the image shows its orientation and its texel centers
	Image MakeGridImage();
	// Assets/Textures/Grid.png: MakeGridImage through Image::EncodePNG; Internal when stb fails
	Result<Buffer> MakeGridPNG();
	// Assets/Environments/Tiny.hdr: a Radiance RGBE file, TinyHDRWidth × TinyHDRHeight with rows top first (the zenith
	// first), each row a new-style run-length scanline of literal runs only (2, 2, width >> 8, width & 255, then each
	// channel in runs of at most 128 bytes). A sky that pales toward the horizon, darker ground below it and a sun
	// disc of 21 texels whose brightest channel is 8,160, inside the half range, so the import clamps nothing. Never
	// fails.
	Result<Buffer> MakeTinyHDR();
	// Assets/Audio/Tone.wav: a canonical 44-byte RIFF header and 16-bit PCM; left a triangle wave of 441 Hz (period
	// 100 frames, peak 8,000), right a square wave of 294 Hz (period 150 frames, level 6,000). Never fails.
	Result<Buffer> MakeToneWAV();
	// Assets/Audio/Loop.wav: a canonical 44-byte RIFF header and 16-bit mono PCM; a triangle wave of 200 Hz (period 40
	// frames) whose peak follows a triangle envelope of period 8,000 frames between 10,000 and 30,000. Both periods
	// divide LoopFrameCount, so the clip loops without a seam. Never fails.
	Result<Buffer> MakeLoopWAV();
	// Assets/Models/Tiny.glb: a binary glTF 2.0 file (12-byte header, JSON chunk padded with spaces, BIN chunk padded
	// with zeros) with one scene "Tiny" holding node "Base" (mesh "Cube", a cube 1 m wide) and its child "Top" (mesh
	// "Pyramid", 0.75 m wide and 0.5 m high), each with its own translation, rotation and scale; triangle primitives
	// with POSITION (min and max given), NORMAL, TEXCOORD_0 and unsigned short indices; one material "Checker" whose
	// base color texture is the embedded TinyCheckerSize × TinyCheckerSize PNG "Checker" (a bufferView and mimeType
	// image/png); no extensions, lights or cameras. The rotations are the unit quaternions (1, 2, 2, 4) / 5 and (-2, 1,
	// 2, 4) / 5 (x, y, z, w), whose canonical Euler angles lie far from the decomposition's branch points (β = ±90°,
	// angles of ±180°). Internal when stb fails.
	Result<Buffer> MakeTinyGLB();

	// The generator of one asset's bytes
	using FeatureTestAssetGenerator = Result<Buffer> (*)();

	// One generated asset of the Feature Test project
	struct FeatureTestAsset
	{
		std::string_view Path = {}; // Repository path, "Tests/FeatureTest/Assets/..."
		FeatureTestAssetGenerator Generate = nullptr;
	};

	// Every generated asset of the project, in byte order of their paths
	inline constexpr std::array<FeatureTestAsset, 5> FeatureTestAssets = {
		FeatureTestAsset{ .Path = "Tests/FeatureTest/Assets/Audio/Loop.wav", .Generate = &MakeLoopWAV },
		FeatureTestAsset{ .Path = "Tests/FeatureTest/Assets/Audio/Tone.wav", .Generate = &MakeToneWAV },
		FeatureTestAsset{ .Path = "Tests/FeatureTest/Assets/Environments/Tiny.hdr", .Generate = &MakeTinyHDR },
		FeatureTestAsset{ .Path = "Tests/FeatureTest/Assets/Models/Tiny.glb", .Generate = &MakeTinyGLB },
		FeatureTestAsset{ .Path = "Tests/FeatureTest/Assets/Textures/Grid.png", .Generate = &MakeGridPNG }
	};

}
