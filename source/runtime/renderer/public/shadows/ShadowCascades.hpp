// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

/// @brief Number of directional shadow cascades the deferred renderer draws.
inline constexpr UInt32 kDirectionalShadowCascadeCount = 4u;

/// @brief Computes the texel-snapped light view-projection of every directional shadow cascade.
/// @details The camera range `[nearPlane, min(farPlane, shadowMaxDistance)]` is split by a practical log-linear blend
///          (`lambda = 0.55`). Each slice of the camera frustum is wrapped in a bounding sphere whose radius is rounded
///          to 1/16 m and whose center is snapped to whole shadow texels along the light's right/up axes, so the
///          cascade does not shimmer when the camera rotates or moves. The light looks down `-sunDirection` with a
///          right-handed view (`lookAtRH`) and a Reverse-Z orthographic projection (`orthographicReverseZRH`).
/// @note Pure CPU math: no allocation, no GPU state. Matrices are column-vector (`clip = M * p`); convert them with
///       `rendercore::toGpuColumnMajor` at upload.
/// @param[in] inverseViewProjection Inverse of the camera's unjittered view-projection.
/// @param[in] nearPlane Camera near plane (values `<= 0.001` fall back to `0.1`).
/// @param[in] farPlane Camera far plane (values too close to `nearPlane` fall back to `100`).
/// @param[in] sunDirection Direction toward the sun; need not be unit length (zero falls back to `+Y`).
/// @param[in] shadowMapSize Cascade edge in texels, for texel snapping (`0` falls back to 1024).
/// @param[in] shadowMaxDistance World distance the cascades cover.
/// @param[out] outCascadeViewProjection Receives the light view-projection of each cascade.
/// @param[out] outCascadeSplits Receives the view-space far distance of each cascade.
GP_RENDERER_API void computeShadowCascades(
    const math::Matrix4x4F& inverseViewProjection,
    Float32 nearPlane,
    Float32 farPlane,
    const math::Vector3F& sunDirection,
    UInt32 shadowMapSize,
    Float32 shadowMaxDistance,
    math::Matrix4x4F (&outCascadeViewProjection)[kDirectionalShadowCascadeCount],
    Float32 (&outCascadeSplits)[kDirectionalShadowCascadeCount]
) noexcept;

}   // namespace gp::renderer
