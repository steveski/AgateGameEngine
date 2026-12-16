#include "oxpch.h"

#include "OnyxTools/Import/Internal/GltfCameraBuilder.h"

#include "Onyx/Asset/ModelData.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/RenderTypes.h"

#include <cgltf.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <optional>
#include <string>

namespace Onyx::Utils {

	namespace {

		constexpr double DegreesPerRadian = 180.0 / std::numbers::pi;
		constexpr double MaxFloat = std::numeric_limits<float>::max();
		// CameraComponent's ranges (Arch §10.3) and §3.2's clip rules
		constexpr double MinVerticalFieldOfView = 1.0;
		constexpr double MaxVerticalFieldOfView = 179.0;
		constexpr double DefaultVerticalFieldOfView = 60.0;
		constexpr float DefaultOrthographicSize = 10.0f;
		constexpr float DefaultNearClip = 0.1f;
		constexpr float MinNearClip = 0.001f;
		constexpr float MaxNearClip = 1.0e30f;
		constexpr float InfiniteFarClip = 1000.0f; // The far plane of an infinite projection, at least

		// The OrthographicSize of ymag: 2 × ymag × scale, clamped to FLT_MAX, and the default when it is not positive
		float GetOrthographicSize(float ymag, float scale, const std::string& pointer, const GltfWarnings& warnings)
		{
			const double size = 2.0 * static_cast<double>(ymag) * scale;
			if (size > MaxFloat)
			{
				warnings.Warn(AppendJSONPointer(pointer, "ymag"),
					fmt::format("2 × ymag × Scale ({} × {}) exceeds the float range, so OrthographicSize was clamped "
								"to the largest float",
						ymag, scale));
				return std::numeric_limits<float>::max();
			}
			const auto clamped = static_cast<float>(size > 0.0 ? size : 0.0);
			if (clamped > 0.0f)
				return clamped;
			warnings.Warn(AppendJSONPointer(pointer, "ymag"),
				fmt::format("ymag {} gives no positive OrthographicSize (2 × ymag × Scale), so it takes its default, "
							"{} m",
					ymag, DefaultOrthographicSize));
			return DefaultOrthographicSize;
		}

		// NearClip = max(znear × scale, 0.001) at most 1e30, then FarClip = zfar × scale when that product is finite
		// and above NearClip, else max(1000, 1000 × NearClip); zfar is nullopt for an infinite projection
		void SetClips(float znear, std::optional<float> zfar, float scale, const std::string& pointer,
			ModelCamera& camera, const GltfWarnings& warnings)
		{
			const std::string nearPointer = AppendJSONPointer(pointer, "znear");
			const double nearProduct = static_cast<double>(znear) * scale;
			if (std::isnan(nearProduct))
			{
				warnings.Warn(nearPointer,
					fmt::format("znear is not a number, so NearClip takes its default, {} m", DefaultNearClip));
				camera.NearClip = DefaultNearClip;
			}
			else if (!std::isfinite(znear) || nearProduct < 0.0 || nearProduct > MaxNearClip)
			{
				// glTF's znear is at least 0; between 0 and 0.001 m the formula's floor applies quietly
				camera.NearClip = nearProduct > 0.0 ? MaxNearClip : MinNearClip;
				warnings.Warn(nearPointer,
					fmt::format("znear × Scale ({} × {}) lies outside [0, {}] m, so NearClip was clamped to {} m",
						znear, scale, MaxNearClip, camera.NearClip));
			}
			else
				camera.NearClip = std::max(static_cast<float>(nearProduct), MinNearClip);

			// 1000 × NearClip stays finite: NearClip is at most 1e30
			const float fallback = std::max(InfiniteFarClip, 1000.0f * camera.NearClip);
			camera.FarClip = fallback;
			if (!zfar.has_value())
				return;
			const std::string farPointer = AppendJSONPointer(pointer, "zfar");
			const double farProduct = static_cast<double>(*zfar) * scale;
			if (!std::isfinite(farProduct) || std::abs(farProduct) > MaxFloat)
			{
				warnings.Warn(farPointer,
					fmt::format("zfar × Scale ({} × {}) is not finite as a float, so FarClip is max(1000, 1000 × "
								"NearClip) = {} m",
						*zfar, scale, fallback));
				return;
			}
			const auto farClip = static_cast<float>(farProduct);
			if (farClip > camera.NearClip)
			{
				camera.FarClip = farClip;
				return;
			}
			warnings.Warn(farPointer,
				fmt::format("zfar × Scale ({} m) is not above NearClip ({} m), so FarClip is max(1000, 1000 × "
							"NearClip) = {} m",
					farClip, camera.NearClip, fallback));
		}

	}

	std::optional<ModelCamera> BuildGltfCamera(
		const cgltf_data& data, size_t index, float scale, const GltfWarnings& warnings)
	{
		OX_CORE_ASSERT(index < data.cameras_count, "Camera {} does not exist ({} cameras)", index, data.cameras_count);
		const cgltf_camera& camera = data.cameras[index];
		const std::string pointer = AppendJSONPointer("/cameras", index);

		ModelCamera result;
		switch (camera.type)
		{
			case cgltf_camera_type_perspective:
			{
				// aspectRatio is ignored: the aspect comes from the viewport (Arch §10.3)
				const cgltf_camera_perspective& perspective = camera.data.perspective;
				const std::string perspectivePointer = AppendJSONPointer(pointer, "perspective");
				result.Projection = CameraProjection::Perspective;
				result.VerticalFieldOfView = static_cast<float>(warnings.Clamp(perspective.yfov * DegreesPerRadian,
					MinVerticalFieldOfView, MaxVerticalFieldOfView, DefaultVerticalFieldOfView,
					AppendJSONPointer(perspectivePointer, "yfov"), "The vertical field of view in degrees (yfov)"));
				const std::optional<float> zfar =
					perspective.has_zfar ? std::optional<float>(perspective.zfar) : std::nullopt;
				SetClips(perspective.znear, zfar, scale, perspectivePointer, result, warnings);
				return result;
			}
			case cgltf_camera_type_orthographic:
			{
				// xmag is ignored: the aspect comes from the viewport (Arch §10.3)
				const cgltf_camera_orthographic& orthographic = camera.data.orthographic;
				const std::string orthographicPointer = AppendJSONPointer(pointer, "orthographic");
				result.Projection = CameraProjection::Orthographic;
				result.OrthographicSize = GetOrthographicSize(orthographic.ymag, scale, orthographicPointer, warnings);
				SetClips(orthographic.znear, orthographic.zfar, scale, orthographicPointer, result, warnings);
				return result;
			}
			case cgltf_camera_type_invalid:
			case cgltf_camera_type_max_enum:
				break;
		}
		// cgltf takes the type from the projection object that the camera holds, not from its "type" string
		warnings.Warn(pointer,
			fmt::format("camera {} holds neither a perspective nor an orthographic projection, so the nodes that use "
						"it carry no camera",
				index));
		return std::nullopt;
	}

}
