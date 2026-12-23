// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../../Renderer.hpp"
#include "CoreMinimal.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Default SMRT ray count per screen pixel.
inline constexpr UInt32 kVsmDefaultSmrtRayCount = 8u;

/// @brief Default SMRT march steps per ray.
inline constexpr UInt32 kVsmDefaultSmrtStepsPerRay = 8u;

/// @brief Default directional sun angular radius in radians (~0.53 degrees).
inline constexpr Float32 kVsmDefaultLightSourceAngleRad = 0.00925f;

/// @brief Configuration for Virtual Shadow Map Shadow-Map Ray-Tracing (SMRT) contact-hardening projection (P4.6).
struct VsmSmrtSettings
{
public:
    UInt32 rayCount{ kVsmDefaultSmrtRayCount };         ///< Rays marched per pixel across the Vogel light disk.
    UInt32 stepsPerRay{ kVsmDefaultSmrtStepsPerRay };   ///< March steps along each ray.
    Float32 lightSourceAngleRad{ kVsmDefaultLightSourceAngleRad };   ///< Angular radius of the light source (radians).
    Float32 rayMaxDepthDelta{ 0.25f };   ///< Maximum Reverse-Z depth delta marched toward light.
    Float32 depthBias{ 1.0e-4f };        ///< Reverse-Z receiver depth bias preventing acne.
    bool useNoise{ true };               ///< Rotate Vogel disk per pixel via interleaved gradient.
};

/// @brief `$Globals` uniform block for `VsmProjection.hlsl` (144 bytes).
struct VsmProjectionParams
{
public:
    Float32 invViewProj[16]{};          ///< Column-major inverse camera view-projection for world reconstruction.
    Float32 lightDirAndPenumbra[4]{};   ///< `xyz`: unit light direction, `w`: max SMRT penumbra radius in virtual UV.
    Float32 smrtParams[4]{};            ///< `x`: rayMaxDepthDelta, `y`: depthBias, `z`: rayCount, `w`: stepsPerRay.
    UInt32 targetParams[4]{};           ///< `x`: width, `y`: height, `z`: vsmId, `w`: atlasPagesX.
    UInt32
        poolParams[4]{};   ///< `x`: sliceCount, `y`: useNoise (0/1), `z`: frameIndex, `w`: clipmap levels (0: one map).
    UInt32 rayParams[4]{ 0xFFFFFFFFu, 0u, 0u, 0u };   ///< `x`: bindless TLAS index, `0xFFFFFFFF` without rays.
};

static_assert(sizeof(VsmProjectionParams) == 144u);
static_assert(std::is_trivially_copyable_v<VsmProjectionParams>);

/// @brief Computes the analytical SMRT penumbra radius in virtual UV space for an occluder at Reverse-Z depth offset
///        `occluderDepthDelta` closer to the light than the receiver.
/// @param[in] occluderDepthDelta Positive Reverse-Z depth delta (`storedOccluderDepth - receiverDepth`).
/// @param[in] rayMaxDepthDelta Maximum Reverse-Z depth delta covered by one SMRT ray.
/// @param[in] maxPenumbraUv Maximum SMRT cone radius in virtual UV space at `t = 1`.
/// @return Contact-hardening penumbra radius in virtual UV space, monotonically increasing with `occluderDepthDelta`.
[[nodiscard]] GP_RENDERER_API Float32
    computeSmrtPenumbraRadiusUv(Float32 occluderDepthDelta, Float32 rayMaxDepthDelta, Float32 maxPenumbraUv) noexcept;

/// @brief Packs `VsmProjectionParams` for `VsmProjection.hlsl:mainCS`.
/// @param[in] invViewProj Inverse camera view-projection matrix (row-major `Matrix4x4F`).
/// @param[in] lightDirection Unit direction pointing toward the light.
/// @param[in] maxPenumbraUv Maximum SMRT cone radius in virtual UV space.
/// @param[in] smrt SMRT ray count, step count, depth delta, bias, and noise settings.
/// @param[in] width Output shadow mask width in pixels.
/// @param[in] height Output shadow mask height in pixels.
/// @param[in] vsmId Target VSM index in `gVsmProjections`.
/// @param[in] atlasPagesX Physical atlas width in pages.
/// @param[in] sliceCount Number of `VSM.PhysicalPagePool` slices (`1` or `2`).
/// @param[in] frameIndex Monotonic frame index for temporal Vogel-disk rotation.
/// @return Populated `VsmProjectionParams` ready for upload to `$Globals`.
[[nodiscard]] GP_RENDERER_API VsmProjectionParams makeVsmProjectionParams(
    const math::Matrix4x4F& invViewProj,
    const math::Vector3F& lightDirection,
    Float32 maxPenumbraUv,
    const VsmSmrtSettings& smrt,
    UInt32 width,
    UInt32 height,
    UInt32 vsmId,
    UInt32 atlasPagesX,
    UInt32 sliceCount,
    UInt32 frameIndex
) noexcept;

}   // namespace gp::renderer
