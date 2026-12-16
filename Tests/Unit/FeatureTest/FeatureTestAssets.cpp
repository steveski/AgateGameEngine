#include "oxpch.h"

#include "Unit/FeatureTest/FeatureTestAssets.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Image.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Testing {

	namespace {

		// One RGBA8 texel, or one Radiance RGBE texel (mantissas R, G, B and the shared exponent E)
		using Texel = std::array<uint8_t, 4>;

		// Bytes appended field by field, multi-byte fields little-endian
		class ByteWriter
		{
		public:
			void AppendUInt8(uint8_t value) { m_Bytes.push_back(static_cast<std::byte>(value)); }
			void AppendUInt16(uint16_t value)
			{
				AppendUInt8(static_cast<uint8_t>(value & 0xFFu));
				AppendUInt8(static_cast<uint8_t>(value >> 8u));
			}
			void AppendUInt32(uint32_t value)
			{
				for (uint32_t shift = 0; shift < 32; shift += 8)
					AppendUInt8(static_cast<uint8_t>((value >> shift) & 0xFFu));
			}
			// Two's complement, as RIFF PCM stores signed samples
			void AppendInt16(int16_t value) { AppendUInt16(static_cast<uint16_t>(value)); }
			// IEEE 754 binary32, as glTF stores FLOAT components
			void AppendFloat(float value) { AppendUInt32(std::bit_cast<uint32_t>(value)); }
			void AppendText(std::string_view text)
			{
				for (const char character : text)
					AppendUInt8(static_cast<uint8_t>(character));
			}
			void AppendBytes(std::span<const std::byte> bytes)
			{
				m_Bytes.insert(m_Bytes.end(), bytes.begin(), bytes.end());
			}
			// Appends fill until the size is a multiple of 4, the alignment of GLB chunks and buffer views
			void PadToFour(std::byte fill)
			{
				while (m_Bytes.size() % 4 != 0)
					m_Bytes.push_back(fill);
			}

			size_t GetSize() const { return m_Bytes.size(); }
			std::span<const std::byte> GetBytes() const { return m_Bytes; }
			Buffer ToBuffer() const { return Buffer::Copy(GetBytes()); }
		private:
			std::vector<std::byte> m_Bytes;
		};

		// Writes texel at (x, y) of an RGBA8 image
		void SetTexel(Image& image, uint32_t x, uint32_t y, const Texel& texel)
		{
			const size_t offset = size_t{ y } * image.GetRowPitch() + size_t{ x } * texel.size();
			const std::span<std::byte> pixels = image.GetPixels().subspan(offset, texel.size());
			std::ranges::transform(texel, pixels.begin(), [](uint8_t value) { return static_cast<std::byte>(value); });
		}

		Texel GetGridTexel(uint32_t x, uint32_t y)
		{
			if (x % GridCellSize == 0 || y % GridCellSize == 0)
				return { 232, 232, 232, 255 };
			const uint32_t column = x / GridCellSize;
			const uint32_t row = y / GridCellSize;
			const uint8_t blue = (column + row) % 2 == 0 ? uint8_t{ 176 } : uint8_t{ 80 };
			return { static_cast<uint8_t>(40 + 24 * column), static_cast<uint8_t>(40 + 24 * row), blue, 255 };
		}

		// Tiny.glb's base color image: a checkerboard of 4 × 4 texel cells, orange and blue
		Image MakeCheckerImage()
		{
			constexpr uint32_t CellSize = 4;
			constexpr std::array<Texel, 2> Colors = { Texel{ 232, 160, 40, 255 }, Texel{ 40, 96, 200, 255 } };
			Image image(TinyCheckerSize, TinyCheckerSize, ImageFormat::RGBA8);
			for (uint32_t y = 0; y < TinyCheckerSize; ++y)
			{
				for (uint32_t x = 0; x < TinyCheckerSize; ++x)
					SetTexel(image, x, y, Colors.at((x / CellSize + y / CellSize) % 2));
			}
			return image;
		}

		// The RGBE texel (x, y) of Tiny.hdr, row 0 at the zenith. A texel holds mantissa × 2^(E - 136) per channel
		// (Radiance's convention, which stb_image decodes), so exponent 128 gives mantissa / 256.
		Texel GetTinyHDRTexel(uint32_t x, uint32_t y)
		{
			// The sun: the 21 texels within √5 of (40, 9), 32 × the mantissa (exponent 141), at most 8,160
			const int32_t dx = static_cast<int32_t>(x) - 40;
			const int32_t dy = static_cast<int32_t>(y) - 9;
			if (dx * dx + dy * dy <= 5)
				return { 255, 236, 200, 141 };

			// The sky (exponent 128): deep blue at the zenith, paler toward the horizon
			if (y < TinyHDRHeight / 2)
			{
				return { static_cast<uint8_t>(64 + 8 * y), static_cast<uint8_t>(96 + 8 * y),
					static_cast<uint8_t>(224 - 2 * y), 128 };
			}

			// The ground (exponent 127, half as bright per mantissa step): brown, darker toward the nadir
			const uint32_t depth = y - TinyHDRHeight / 2;
			return { static_cast<uint8_t>(136 - 4 * depth), static_cast<uint8_t>(112 - 4 * depth),
				static_cast<uint8_t>(88 - 3 * depth), 127 };
		}

		// A canonical WAV file: the RIFF header, a 16-byte "fmt " chunk of 16-bit PCM and the "data" chunk of samples,
		// interleaved by frame
		Buffer MakeWAV(uint32_t sampleRate, uint32_t channelCount, std::span<const int16_t> samples)
		{
			constexpr uint32_t BytesPerSample = sizeof(int16_t);
			constexpr uint16_t PCMFormat = 1; // WAVE_FORMAT_PCM
			const auto dataSize = static_cast<uint32_t>(samples.size() * BytesPerSample);
			ByteWriter writer;
			writer.AppendText("RIFF");
			writer.AppendUInt32(36 + dataSize); // Everything after this field: "WAVE", the "fmt " chunk and "data"
			writer.AppendText("WAVE");
			writer.AppendText("fmt ");
			writer.AppendUInt32(16);
			writer.AppendUInt16(PCMFormat);
			writer.AppendUInt16(static_cast<uint16_t>(channelCount));
			writer.AppendUInt32(sampleRate);
			writer.AppendUInt32(sampleRate * channelCount * BytesPerSample);           // Bytes per second
			writer.AppendUInt16(static_cast<uint16_t>(channelCount * BytesPerSample)); // Bytes per frame
			writer.AppendUInt16(static_cast<uint16_t>(8 * BytesPerSample));            // Bits per sample
			writer.AppendText("data");
			writer.AppendUInt32(dataSize);
			for (const int16_t sample : samples)
				writer.AppendInt16(sample);
			return writer.ToBuffer();
		}

		// glTF 2.0 enumerations: accessor component types, buffer view targets and the primitive mode
		constexpr uint32_t GltfUnsignedShort = 5123;
		constexpr uint32_t GltfFloat = 5126;
		constexpr uint32_t GltfArrayBuffer = 34962;
		constexpr uint32_t GltfElementArrayBuffer = 34963;
		constexpr uint32_t GltfTriangles = 4;

		// One vertex of a Tiny.glb mesh: the position and texture coordinates count eighths, which floats hold exactly;
		// the normal is a float constant
		struct GLBVertex
		{
			std::array<int32_t, 3> Position = {};
			std::array<float, 3> Normal = {};
			std::array<int32_t, 2> TexCoord = {};
		};

		// One mesh of Tiny.glb: a single triangle-list primitive, counter-clockwise seen from outside
		struct GLBMesh
		{
			std::string_view Name = {};
			std::vector<GLBVertex> Vertices = {};
			std::vector<uint16_t> Indices = {};
		};

		// Eighths as a float: a small integer scaled by a power of two, which is exact
		float ConvertEighths(int32_t eighths)
		{
			return static_cast<float>(eighths) * 0.125f;
		}

		// A cube 1 m wide around the origin: per face four vertices with the face's normal, its texture upright
		GLBMesh MakeCubeMesh()
		{
			// A face's outward normal and the right and up axes of its texture, with right × up = normal, so the
			// corners -right - up, right - up, right + up and -right + up run counter-clockwise seen from outside
			struct Face
			{
				std::array<int32_t, 3> Normal = {};
				std::array<int32_t, 3> Right = {};
				std::array<int32_t, 3> Up = {};
			};
			constexpr std::array<Face, 6> Faces = {
				Face{ .Normal = { 1, 0, 0 }, .Right = { 0, 0, -1 }, .Up = { 0, 1, 0 } },
				Face{ .Normal = { -1, 0, 0 }, .Right = { 0, 0, 1 }, .Up = { 0, 1, 0 } },
				Face{ .Normal = { 0, 1, 0 }, .Right = { 1, 0, 0 }, .Up = { 0, 0, -1 } },
				Face{ .Normal = { 0, -1, 0 }, .Right = { 1, 0, 0 }, .Up = { 0, 0, 1 } },
				Face{ .Normal = { 0, 0, 1 }, .Right = { 1, 0, 0 }, .Up = { 0, 1, 0 } },
				Face{ .Normal = { 0, 0, -1 }, .Right = { -1, 0, 0 }, .Up = { 0, 1, 0 } }
			};
			// A corner's steps along right and up and its texture coordinates in eighths (v runs down, glTF's origin
			// being the image's top left corner)
			struct Corner
			{
				int32_t Right = 0;
				int32_t Up = 0;
				std::array<int32_t, 2> TexCoord = {};
			};
			constexpr std::array<Corner, 4> Corners = { Corner{ -1, -1, { 0, 8 } }, Corner{ 1, -1, { 8, 8 } },
				Corner{ 1, 1, { 8, 0 } }, Corner{ -1, 1, { 0, 0 } } };
			constexpr std::array<uint16_t, 6> FaceIndices = { 0, 1, 2, 0, 2, 3 };
			constexpr int32_t HalfWidth = 4; // Eighths

			GLBMesh mesh{ .Name = "Cube" };
			for (const Face& face : Faces)
			{
				const auto first = static_cast<uint16_t>(mesh.Vertices.size());
				for (const Corner& corner : Corners)
				{
					GLBVertex vertex{ .TexCoord = corner.TexCoord };
					for (size_t axis = 0; axis < vertex.Position.size(); ++axis)
					{
						vertex.Position.at(axis) = HalfWidth
							* (face.Normal.at(axis) + corner.Right * face.Right.at(axis)
								+ corner.Up * face.Up.at(axis));
						vertex.Normal.at(axis) = static_cast<float>(face.Normal.at(axis));
					}
					mesh.Vertices.push_back(vertex);
				}
				for (const uint16_t index : FaceIndices)
					mesh.Indices.push_back(static_cast<uint16_t>(first + index));
			}
			return mesh;
		}

		// A square pyramid on the origin, 0.75 m wide and 0.5 m high: four sides of three vertices and a base of four.
		// The base's half width (3 eighths) and the height (4) make every side's normal an exact 3-4-5 ratio.
		GLBMesh MakePyramidMesh()
		{
			struct Side
			{
				std::array<int32_t, 3> Left = {}; // The base corners, counter-clockwise seen from outside
				std::array<int32_t, 3> Right = {};
				std::array<float, 3> Normal = {};
			};
			constexpr std::array<Side, 4> Sides = {
				Side{ .Left = { -3, 0, 3 }, .Right = { 3, 0, 3 }, .Normal = { 0.0f, 0.6f, 0.8f } },
				Side{ .Left = { 3, 0, 3 }, .Right = { 3, 0, -3 }, .Normal = { 0.8f, 0.6f, 0.0f } },
				Side{ .Left = { 3, 0, -3 }, .Right = { -3, 0, -3 }, .Normal = { 0.0f, 0.6f, -0.8f } },
				Side{ .Left = { -3, 0, -3 }, .Right = { -3, 0, 3 }, .Normal = { -0.8f, 0.6f, 0.0f } }
			};
			constexpr std::array<int32_t, 3> Apex = { 0, 4, 0 };
			constexpr std::array<float, 3> Down = { 0.0f, -1.0f, 0.0f };
			constexpr std::array<GLBVertex, 4> Base = {
				GLBVertex{ .Position = { -3, 0, -3 }, .Normal = Down, .TexCoord = { 0, 8 } },
				GLBVertex{ .Position = { 3, 0, -3 }, .Normal = Down, .TexCoord = { 8, 8 } },
				GLBVertex{ .Position = { 3, 0, 3 }, .Normal = Down, .TexCoord = { 8, 0 } },
				GLBVertex{ .Position = { -3, 0, 3 }, .Normal = Down, .TexCoord = { 0, 0 } }
			};
			constexpr std::array<uint16_t, 6> BaseIndices = { 0, 1, 2, 0, 2, 3 };

			GLBMesh mesh{ .Name = "Pyramid" };
			for (const Side& side : Sides)
			{
				const auto first = static_cast<uint16_t>(mesh.Vertices.size());
				mesh.Vertices.push_back(
					GLBVertex{ .Position = side.Left, .Normal = side.Normal, .TexCoord = { 0, 8 } });
				mesh.Vertices.push_back(
					GLBVertex{ .Position = side.Right, .Normal = side.Normal, .TexCoord = { 8, 8 } });
				mesh.Vertices.push_back(GLBVertex{ .Position = Apex, .Normal = side.Normal, .TexCoord = { 4, 0 } });
				for (uint16_t corner = 0; corner < 3; ++corner)
					mesh.Indices.push_back(static_cast<uint16_t>(first + corner));
			}
			const auto first = static_cast<uint16_t>(mesh.Vertices.size());
			mesh.Vertices.insert(mesh.Vertices.end(), Base.begin(), Base.end());
			for (const uint16_t index : BaseIndices)
				mesh.Indices.push_back(static_cast<uint16_t>(first + index));
			return mesh;
		}

		// A GLB file under construction: the glTF JSON and the binary buffer that its BIN chunk carries
		class GLBBuilder
		{
		public:
			JSON& GetDocument() { return m_Document; }

			// Appends bytes to the binary buffer at a 4-byte aligned offset as a new buffer view, with target when it
			// holds vertex or index data; returns the view's index
			uint32_t AddView(std::span<const std::byte> bytes, std::optional<uint32_t> target)
			{
				m_Binary.PadToFour(std::byte{ 0 });
				JSON view = JSON::object();
				view["buffer"] = 0;
				view["byteLength"] = bytes.size();
				view["byteOffset"] = m_Binary.GetSize();
				if (target.has_value())
					view["target"] = *target;
				m_Binary.AppendBytes(bytes);
				return Append("bufferViews", std::move(view));
			}

			// Writes mesh's attributes and indices as accessors; returns its primitive, which uses material
			JSON AddPrimitive(const GLBMesh& mesh, uint32_t material)
			{
				ByteWriter positions;
				ByteWriter normals;
				ByteWriter texCoords;
				ByteWriter indices;
				std::array<int32_t, 3> minimum = mesh.Vertices.front().Position;
				std::array<int32_t, 3> maximum = minimum;
				for (const GLBVertex& vertex : mesh.Vertices)
				{
					for (size_t axis = 0; axis < vertex.Position.size(); ++axis)
					{
						positions.AppendFloat(ConvertEighths(vertex.Position.at(axis)));
						normals.AppendFloat(vertex.Normal.at(axis));
						minimum.at(axis) = std::min(minimum.at(axis), vertex.Position.at(axis));
						maximum.at(axis) = std::max(maximum.at(axis), vertex.Position.at(axis));
					}
					for (const int32_t coordinate : vertex.TexCoord)
						texCoords.AppendFloat(ConvertEighths(coordinate));
				}
				for (const uint16_t index : mesh.Indices)
					indices.AppendUInt16(index);

				const size_t vertexCount = mesh.Vertices.size();
				JSON position =
					MakeAccessor(AddView(positions.GetBytes(), GltfArrayBuffer), GltfFloat, vertexCount, "VEC3");
				position["max"] =
					JSON::array({ ConvertEighths(maximum[0]), ConvertEighths(maximum[1]), ConvertEighths(maximum[2]) });
				position["min"] =
					JSON::array({ ConvertEighths(minimum[0]), ConvertEighths(minimum[1]), ConvertEighths(minimum[2]) });
				JSON attributes = JSON::object();
				attributes["POSITION"] = Append("accessors", std::move(position));
				attributes["NORMAL"] = Append("accessors",
					MakeAccessor(AddView(normals.GetBytes(), GltfArrayBuffer), GltfFloat, vertexCount, "VEC3"));
				attributes["TEXCOORD_0"] = Append("accessors",
					MakeAccessor(AddView(texCoords.GetBytes(), GltfArrayBuffer), GltfFloat, vertexCount, "VEC2"));

				JSON primitive = JSON::object();
				primitive["attributes"] = std::move(attributes);
				primitive["indices"] = Append("accessors",
					MakeAccessor(AddView(indices.GetBytes(), GltfElementArrayBuffer), GltfUnsignedShort,
						mesh.Indices.size(), "SCALAR"));
				primitive["material"] = material;
				primitive["mode"] = GltfTriangles;
				return primitive;
			}

			// The GLB file: the 12-byte header, the JSON chunk (WriteJSONCompact, padded with spaces) and the BIN
			// chunk (padded with zeros); the buffer's byteLength excludes the padding
			Result<Buffer> Finish()
			{
				constexpr uint32_t GLBMagic = 0x46546C67; // "glTF"
				constexpr uint32_t GLBVersion = 2;
				constexpr uint32_t JSONChunkType = 0x4E4F534A;   // "JSON"
				constexpr uint32_t BinaryChunkType = 0x004E4942; // "BIN\0"
				constexpr size_t HeaderSize = 12;
				constexpr size_t ChunkHeaderSize = 8;

				JSON buffer = JSON::object();
				buffer["byteLength"] = m_Binary.GetSize();
				m_Document["buffers"] = JSON::array({ std::move(buffer) });
				const Result<std::string> text = WriteJSONCompact(m_Document);
				if (!text.IsOk())
					return text.GetError();
				ByteWriter json;
				json.AppendText(text.GetValue());
				json.PadToFour(std::byte{ ' ' });
				m_Binary.PadToFour(std::byte{ 0 });

				ByteWriter file;
				file.AppendUInt32(GLBMagic);
				file.AppendUInt32(GLBVersion);
				file.AppendUInt32(
					static_cast<uint32_t>(HeaderSize + 2 * ChunkHeaderSize + json.GetSize() + m_Binary.GetSize()));
				file.AppendUInt32(static_cast<uint32_t>(json.GetSize()));
				file.AppendUInt32(JSONChunkType);
				file.AppendBytes(json.GetBytes());
				file.AppendUInt32(static_cast<uint32_t>(m_Binary.GetSize()));
				file.AppendUInt32(BinaryChunkType);
				file.AppendBytes(m_Binary.GetBytes());
				return file.ToBuffer();
			}
		private:
			static JSON MakeAccessor(uint32_t view, uint32_t componentType, size_t count, std::string_view type)
			{
				JSON accessor = JSON::object();
				accessor["bufferView"] = view;
				accessor["componentType"] = componentType;
				accessor["count"] = count;
				accessor["type"] = std::string(type);
				return accessor;
			}

			// Appends element to the document's top-level array name; returns its index
			uint32_t Append(const std::string& name, JSON element)
			{
				JSON& elements = m_Document[name];
				if (elements.is_null())
					elements = JSON::array();
				elements.push_back(std::move(element));
				return static_cast<uint32_t>(elements.size() - 1);
			}
		private:
			JSON m_Document = JSON::object();
			ByteWriter m_Binary;
		};

		// A glTF node of Tiny.glb with its own translation, rotation (x, y, z, w) and scale
		JSON MakeNode(std::string_view name, uint32_t mesh, const std::array<float, 3>& translation,
			const std::array<float, 4>& rotation, const std::array<float, 3>& scale)
		{
			JSON node = JSON::object();
			node["mesh"] = mesh;
			node["name"] = std::string(name);
			node["rotation"] = JSON::array({ rotation[0], rotation[1], rotation[2], rotation[3] });
			node["scale"] = JSON::array({ scale[0], scale[1], scale[2] });
			node["translation"] = JSON::array({ translation[0], translation[1], translation[2] });
			return node;
		}

	}

	Image MakeGridImage()
	{
		Image image(GridSize, GridSize, ImageFormat::RGBA8);
		for (uint32_t y = 0; y < GridSize; ++y)
		{
			for (uint32_t x = 0; x < GridSize; ++x)
				SetTexel(image, x, y, GetGridTexel(x, y));
		}
		return image;
	}

	Result<Buffer> MakeGridPNG()
	{
		return MakeGridImage().EncodePNG();
	}

	Result<Buffer> MakeTinyHDR()
	{
		constexpr uint32_t MaxRunLength = 128; // A count byte of 1-128 starts a literal run, 129-255 a repeat
		constexpr size_t ChannelCount = 4;
		ByteWriter writer;
		writer.AppendText("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n");
		writer.AppendText(fmt::format("-Y {} +X {}\n", TinyHDRHeight, TinyHDRWidth));
		for (uint32_t y = 0; y < TinyHDRHeight; ++y)
		{
			// A new-style scanline: 2, 2 and the width's high and low bytes, then each channel's literal runs
			writer.AppendUInt8(2);
			writer.AppendUInt8(2);
			writer.AppendUInt8(static_cast<uint8_t>(TinyHDRWidth >> 8u));
			writer.AppendUInt8(static_cast<uint8_t>(TinyHDRWidth & 0xFFu));
			for (size_t channel = 0; channel < ChannelCount; ++channel)
			{
				for (uint32_t start = 0; start < TinyHDRWidth; start += MaxRunLength)
				{
					const uint32_t length = std::min(MaxRunLength, TinyHDRWidth - start);
					writer.AppendUInt8(static_cast<uint8_t>(length));
					for (uint32_t x = start; x < start + length; ++x)
						writer.AppendUInt8(GetTinyHDRTexel(x, y).at(channel));
				}
			}
		}
		return writer.ToBuffer();
	}

	Result<Buffer> MakeToneWAV()
	{
		constexpr uint32_t TrianglePeriod = 100; // Frames: 441 Hz
		constexpr uint32_t SquarePeriod = 150;   // Frames: 294 Hz
		std::vector<int16_t> samples;
		samples.reserve(size_t{ ToneFrameCount } * ToneChannelCount);
		for (uint32_t frame = 0; frame < ToneFrameCount; ++frame)
		{
			// Left: up from -8,000 to 8,000 in 50 steps of 320, then down again
			const auto phase = static_cast<int32_t>(frame % TrianglePeriod);
			const int32_t left = phase < 50 ? -8000 + 320 * phase : 8000 - 320 * (phase - 50);
			// Right: 6,000 for half a period, then -6,000
			const int32_t right = frame % SquarePeriod < SquarePeriod / 2 ? 6000 : -6000;
			samples.push_back(static_cast<int16_t>(left));
			samples.push_back(static_cast<int16_t>(right));
		}
		return MakeWAV(ToneSampleRate, ToneChannelCount, samples);
	}

	Result<Buffer> MakeLoopWAV()
	{
		constexpr uint32_t TrianglePeriod = 40;   // Frames: 200 Hz
		constexpr uint32_t EnvelopePeriod = 8000; // Frames: 1 s
		static_assert(LoopFrameCount % TrianglePeriod == 0 && LoopFrameCount % EnvelopePeriod == 0,
			"The clip must hold whole periods to loop without a seam");
		std::vector<int16_t> samples;
		samples.reserve(LoopFrameCount);
		for (uint32_t frame = 0; frame < LoopFrameCount; ++frame)
		{
			// A triangle between -10 and 10, one step per frame, times a gain that falls from 3,000 to 1,000 over
			// half the envelope's period and rises back over the other half
			const auto phase = static_cast<int32_t>(frame % TrianglePeriod);
			const int32_t wave = phase < 20 ? phase - 10 : 30 - phase;
			const auto envelopePhase = static_cast<int32_t>(frame % EnvelopePeriod);
			const int32_t gain = 1000 + (envelopePhase < 4000 ? 4000 - envelopePhase : envelopePhase - 4000) / 2;
			samples.push_back(static_cast<int16_t>(wave * gain));
		}
		return MakeWAV(LoopSampleRate, 1, samples);
	}

	Result<Buffer> MakeTinyGLB()
	{
		const Result<Buffer> checker = MakeCheckerImage().EncodePNG();
		if (!checker.IsOk())
			return checker.GetError();

		GLBBuilder builder;
		JSON meshes = JSON::array();
		for (const GLBMesh& mesh : { MakeCubeMesh(), MakePyramidMesh() })
		{
			JSON entry = JSON::object();
			entry["name"] = std::string(mesh.Name);
			entry["primitives"] = JSON::array({ builder.AddPrimitive(mesh, 0) });
			meshes.push_back(std::move(entry));
		}

		JSON image = JSON::object();
		image["bufferView"] = builder.AddView(checker.GetValue().GetBytes(), std::nullopt);
		image["mimeType"] = "image/png";
		image["name"] = "Checker";
		JSON texture = JSON::object();
		texture["source"] = 0;
		JSON baseColorTexture = JSON::object();
		baseColorTexture["index"] = 0;
		JSON metallicRoughness = JSON::object();
		metallicRoughness["baseColorTexture"] = std::move(baseColorTexture);
		metallicRoughness["metallicFactor"] = 0.0f;
		metallicRoughness["roughnessFactor"] = 0.75f;
		JSON material = JSON::object();
		material["name"] = "Checker";
		material["pbrMetallicRoughness"] = std::move(metallicRoughness);

		// The rotations are unit quaternions (1, 2, 2, 4) / 5 and (-2, 1, 2, 4) / 5, whose canonical Euler angles are
		// about (46.8°, 28.7°, 65.8°) and (-38.7°, 39.8°, 38.7°)
		JSON base = MakeNode("Base", 0, { 0.25f, 0.75f, -0.5f }, { 0.2f, 0.4f, 0.4f, 0.8f }, { 1.5f, 1.5f, 1.5f });
		base["children"] = JSON::array({ 1 });
		JSON top = MakeNode("Top", 1, { 0.0f, 0.75f, 0.125f }, { -0.4f, 0.2f, 0.4f, 0.8f }, { 0.5f, 0.75f, 0.5f });
		JSON scene = JSON::object();
		scene["name"] = "Tiny";
		scene["nodes"] = JSON::array({ 0 });

		JSON& document = builder.GetDocument();
		JSON asset = JSON::object();
		asset["generator"] = "Onyx Tests/Unit/FeatureTest/FeatureTestAssets.cpp";
		asset["version"] = "2.0";
		document["asset"] = std::move(asset);
		document["images"] = JSON::array({ std::move(image) });
		document["materials"] = JSON::array({ std::move(material) });
		document["meshes"] = std::move(meshes);
		document["nodes"] = JSON::array({ std::move(base), std::move(top) });
		document["scene"] = 0;
		document["scenes"] = JSON::array({ std::move(scene) });
		document["textures"] = JSON::array({ std::move(texture) });
		return builder.Finish();
	}

}
