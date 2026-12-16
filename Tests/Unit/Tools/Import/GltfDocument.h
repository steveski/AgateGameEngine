#pragma once

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Result.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Synthetic glTF 2.0 files for the importer and cooker tests (Design/Assets.md §13), and the one builder of them: the
// JSON and one binary buffer, which the .gltf form embeds as a base64 data: URI or names as an external file and the
// .glb form carries as its BIN chunk. A case states only the parts it is about and can break any of them on purpose
// (an overflowing count, a URI that leaves the folder, a required extension that the importer lacks). Every synthetic
// file is built here, not with cgltf_write: cgltf_write writes counts and URIs verbatim and lists
// KHR_draco_mesh_compression and EXT_mesh_gpu_instancing as required extensions when it writes them, but it requires
// no other extension and cannot write raw JSON damage or a damaged GLB container. Main thread.
namespace Onyx::Testing {

	// text with each '~' replaced by a backslash. Tests spell the backslash of a raw JSON escape that they splice into
	// a document as '~' ("Caf~u00e9"), one form for every escape: in an ordinary C++ string literal, a backslash, u
	// and four hex digits form a universal character name, which the compiler replaces before the test sees the text.
	inline std::string MakeJSONEscapes(std::string_view text)
	{
		std::string escaped(text);
		std::ranges::replace(escaped, '~', '\\');
		return escaped;
	}

	// glTF accessor componentType values
	enum class GltfComponentType : uint32_t
	{
		Byte = 5120,
		UnsignedByte = 5121,
		Short = 5122,
		UnsignedShort = 5123,
		UnsignedInt = 5125,
		Float = 5126
	};

	// glTF primitive modes
	enum class GltfPrimitiveMode : uint32_t
	{
		Points = 0,
		Lines,
		LineLoop,
		LineStrip,
		Triangles,
		TriangleStrip,
		TriangleFan
	};

	class GltfDocument
	{
	public:
		GltfDocument() { m_JSON["asset"]["version"] = "2.0"; }

		// Appends element to the top-level array name ("accessors", "nodes", ...); returns its index
		uint32_t Add(std::string_view name, JSON element)
		{
			JSON& elements = m_JSON[std::string(name)];
			if (elements.is_null())
				elements = JSON::array();
			elements.push_back(std::move(element));
			return static_cast<uint32_t>(elements.size() - 1);
		}

		// Appends bytes to the binary buffer at a 4-byte aligned offset as a buffer view, with byteStride when one is
		// given; returns the view's index
		uint32_t AddBufferView(std::span<const std::byte> bytes, std::optional<uint32_t> byteStride = std::nullopt)
		{
			m_Binary.resize((m_Binary.size() + 3) / 4 * 4, std::byte{ 0 });
			JSON view = { { "buffer", 0 }, { "byteLength", bytes.size() }, { "byteOffset", m_Binary.size() } };
			if (byteStride)
				view["byteStride"] = *byteStride;
			m_Binary.insert(m_Binary.end(), bytes.begin(), bytes.end());
			return Add("bufferViews", std::move(view));
		}

		// Appends count elements of type ("SCALAR", "VEC2", "VEC3" or "VEC4") and componentType, tightly packed in
		// bytes, as an accessor over its own buffer view; returns the accessor's index
		uint32_t AddAccessor(std::span<const std::byte> bytes, GltfComponentType componentType, std::string_view type,
			uint32_t count, bool normalized = false)
		{
			JSON accessor = { { "bufferView", AddBufferView(bytes) },
				{ "componentType", static_cast<uint32_t>(componentType) }, { "count", count },
				{ "type", std::string(type) } };
			if (normalized)
				accessor["normalized"] = true;
			return Add("accessors", std::move(accessor));
		}

		// Appends values as a FLOAT accessor of type; a VEC3 accessor carries the min and max of its finite values,
		// which POSITION requires
		uint32_t AddFloatAccessor(std::span<const float> values, std::string_view type)
		{
			const size_t width = GetComponentCount(type);
			const uint32_t index = AddAccessor(
				std::as_bytes(values), GltfComponentType::Float, type, static_cast<uint32_t>(values.size() / width));
			if (width == 3)
			{
				JSON minimum = JSON::array();
				JSON maximum = JSON::array();
				for (size_t component = 0; component < 3; ++component)
				{
					float low = std::numeric_limits<float>::max();
					float high = std::numeric_limits<float>::lowest();
					for (size_t offset = component; offset < values.size(); offset += 3)
					{
						if (!std::isfinite(values[offset]))
							continue;
						low = std::min(low, values[offset]);
						high = std::max(high, values[offset]);
					}
					minimum.push_back(low <= high ? low : 0.0f);
					maximum.push_back(low <= high ? high : 0.0f);
				}
				m_JSON["accessors"][index]["min"] = std::move(minimum);
				m_JSON["accessors"][index]["max"] = std::move(maximum);
			}
			return index;
		}

		// Appends indices as an UNSIGNED_INT SCALAR accessor; returns its index
		uint32_t AddIndexAccessor(std::span<const uint32_t> indices)
		{
			return AddAccessor(std::as_bytes(indices), GltfComponentType::UnsignedInt, "SCALAR",
				static_cast<uint32_t>(indices.size()));
		}

		// A primitive of mode over attributes (an object of attribute name to accessor index), with the indices
		// accessor when one is given
		static JSON MakePrimitive(JSON attributes, std::optional<uint32_t> indices = std::nullopt,
			GltfPrimitiveMode mode = GltfPrimitiveMode::Triangles)
		{
			JSON primitive = { { "attributes", std::move(attributes) } };
			if (indices)
				primitive["indices"] = *indices;
			if (mode != GltfPrimitiveMode::Triangles)
				primitive["mode"] = static_cast<uint32_t>(mode);
			return primitive;
		}

		// Appends a mesh named name with one primitive; returns the mesh's index
		uint32_t AddMesh(JSON primitive, std::string_view name)
		{
			return Add("meshes",
				JSON{ { "name", std::string(name) }, { "primitives", JSON::array({ std::move(primitive) }) } });
		}

		// Appends node and, when root, adds it to the root nodes of scene 0, the default scene; returns its index
		uint32_t AddNode(JSON node, bool root = true)
		{
			const uint32_t index = Add("nodes", std::move(node));
			if (root)
			{
				m_JSON["scene"] = 0;
				JSON& scenes = m_JSON["scenes"];
				if (scenes.is_null())
					scenes = JSON::array({ JSON{ { "nodes", JSON::array() } } });
				scenes[0]["nodes"].push_back(index);
			}
			return index;
		}

		// The document without its buffers, for cases that add or break parts
		JSON& GetJSON() { return m_JSON; }
		const JSON& GetJSON() const { return m_JSON; }
		// Every byte that the buffer views address: buffer 0
		std::span<const std::byte> GetBinary() const { return m_Binary; }

		// The .gltf document: buffers[0] holds the binary as a base64 data: URI, or names the external file uri when
		// uri is not empty; no buffers while the binary is empty
		JSON GetGltfJSON(std::string_view uri = {}) const
		{
			JSON document = m_JSON;
			if (!m_Binary.empty())
			{
				std::string bufferUri = std::string(uri);
				if (uri.empty())
					bufferUri = "data:application/octet-stream;base64," + EncodeBase64(m_Binary);
				document["buffers"] =
					JSON::array({ JSON{ { "byteLength", m_Binary.size() }, { "uri", std::move(bufferUri) } } });
			}
			return document;
		}

		// The .gltf file of GetGltfJSON(uri)
		Buffer ToGltf(std::string_view uri = {}) const { return WriteText(GetGltfJSON(uri)); }

		// The .glb file: the 12-byte header, the JSON chunk (the document, buffers[0] without a uri) padded with spaces
		// and, unless the binary is empty, the BIN chunk (the binary) padded with zeros
		Buffer ToGlb() const
		{
			JSON document = m_JSON;
			if (!m_Binary.empty())
				document["buffers"] = JSON::array({ JSON{ { "byteLength", m_Binary.size() } } });
			std::string json(WriteText(document).GetText());
			json.resize((json.size() + 3) / 4 * 4, ' ');
			std::vector<std::byte> binary = m_Binary;
			binary.resize((binary.size() + 3) / 4 * 4, std::byte{ 0 });
			const size_t size = 12 + 8 + json.size() + (binary.empty() ? 0 : 8 + binary.size());

			std::vector<std::byte> bytes;
			AppendUInt32(bytes, 0x46546C67); // "glTF"
			AppendUInt32(bytes, 2);
			AppendUInt32(bytes, static_cast<uint32_t>(size));
			AppendUInt32(bytes, static_cast<uint32_t>(json.size()));
			AppendUInt32(bytes, 0x4E4F534A); // "JSON"
			for (const char character : json)
				bytes.push_back(static_cast<std::byte>(character));
			if (!binary.empty())
			{
				AppendUInt32(bytes, static_cast<uint32_t>(binary.size()));
				AppendUInt32(bytes, 0x004E4942); // "BIN"
				bytes.insert(bytes.end(), binary.begin(), binary.end());
			}
			return Buffer::Copy(std::span<const std::byte>(bytes));
		}

		// The canonical text of document; a document that WriteJSON refuses (NaN, infinity) fails the running case
		static Buffer WriteText(const JSON& document)
		{
			const Result<std::string> text = WriteJSON(document);
			if (!text.IsOk())
				FAIL(text.GetError().ToString());
			return Buffer::Copy(text.GetValue());
		}

		// bytes in base64 (RFC 4648 §4) with padding
		static std::string EncodeBase64(std::span<const std::byte> bytes)
		{
			constexpr std::string_view Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			std::string text;
			text.reserve((bytes.size() + 2) / 3 * 4);
			for (size_t offset = 0; offset < bytes.size(); offset += 3)
			{
				const size_t count = std::min<size_t>(3, bytes.size() - offset);
				uint32_t group = 0;
				for (size_t index = 0; index < 3; ++index)
				{
					group <<= 8u;
					if (index < count)
						group |= std::to_integer<uint32_t>(bytes[offset + index]);
				}
				for (size_t index = 0; index < 4; ++index)
					text += index <= count ? Alphabet[(group >> (18u - 6u * index)) & 0x3Fu] : '=';
			}
			return text;
		}
	private:
		// The components per element of an accessor type
		static size_t GetComponentCount(std::string_view type)
		{
			if (type == "VEC2")
				return 2;
			if (type == "VEC3")
				return 3;
			if (type == "VEC4")
				return 4;
			return 1;
		}

		static void AppendUInt32(std::vector<std::byte>& bytes, uint32_t value)
		{
			for (uint32_t shift = 0; shift < 32; shift += 8)
				bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
		}
	private:
		JSON m_JSON;
		std::vector<std::byte> m_Binary;
	};

}
