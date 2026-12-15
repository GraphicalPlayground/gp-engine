// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../../Renderer.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/vector/Vector3.hpp"
#include "scene/GpuLight.hpp"
#include "shadows/vsm/VsmTypes.hpp"

namespace gp::renderer
{

class VsmPhysicalPagePool;

/// @brief Persistent per-level directional clipmap scroll state tracked across frames.
struct VsmClipmapLevelState
{
public:
    math::Vector3F sunDirection{ 0.0f, 1.0f, 0.0f };   ///< Unit sun direction of the last build.
    Float32 halfExtent{ 0.0f };                        ///< World-space half-extent of this clipmap level.
    Int32 pageOriginX{ 0 };                            ///< Integer page-space X origin in light space.
    Int32 pageOriginY{ 0 };                            ///< Integer page-space Y origin in light space.
    Int32 zSlabOrigin{ 0 };                            ///< Quantized light-space Z slab index.
    bool isInitialized{ false };                       ///< False before the first frame populates this level.
};

/// @brief Result of building one page-snapped directional clipmap level (`orthographicOffCenterReverseZLH`).
struct VsmClipmapUpdateResult
{
public:
    VsmProjectionData projection{};          ///< Updated GPU projection record.
    Int32 deltaPageX{ 0 };                   ///< Page-space X scroll delta relative to the previous frame.
    Int32 deltaPageY{ 0 };                   ///< Page-space Y scroll delta relative to the previous frame.
    bool requiresFullInvalidation{ true };   ///< True on first frame, sun rotation, extent change, or Z-slab shift.
};

/// @brief Summary of virtual shadow map slots populated for a frame.
struct VsmSceneLightAssignment
{
public:
    UInt32 clipmapCount{ 0u };        ///< Directional clipmap VSM slots `[0 .. clipmapCount - 1]`.
    UInt32 spotVsmCount{ 0u };        ///< Spot-light VSM slots (1 per spot light).
    UInt32 pointFaceVsmCount{ 0u };   ///< Point-light cubemap face VSM slots (6 per point light).
    UInt32 totalVsmCount{ 0u };       ///< Total active VSM slots registered in `VsmPhysicalPagePool`.
};

/// @brief Builds one page-snapped directional clipmap level using `Matrix4x4F::orthographicOffCenterReverseZLH`.
/// @details Keeps the light view matrix fixed at the world origin (depending only on `sunDirection`) and shifts the
///          off-center orthographic window in integer multiples of `pageWorldSize = (2 * halfExtent) / 128`.
///          Comparing `(pageOriginX, pageOriginY)` against `ioState` produces `(deltaPageX, deltaPageY)` so
///          `VsmPhysicalPagePool::scrollVirtualMapPages()` relocates overlapping interior pages and invalidates only
///          the newly exposed edge pages.
/// @param[in] sunDirection Unit direction pointing toward the sun.
/// @param[in] cameraPosition World-space camera position.
/// @param[in] level Clipmap level `[0 .. kVsmMaxClipmapLevels - 1]`.
/// @param[in] baseHalfExtent Level-0 world-space half-extent (clamped to `>= 0.5`).
/// @param[in] vsmId Target virtual shadow map slot index.
/// @param[in,out] ioState Previous frame's level state, updated in place for the next frame.
/// @return Updated projection and scroll delta.
[[nodiscard]] GP_RENDERER_API VsmClipmapUpdateResult updateDirectionalClipmapLevel(
    const math::Vector3F& sunDirection,
    const math::Vector3F& cameraPosition,
    UInt32 level,
    Float32 baseHalfExtent,
    UInt32 vsmId,
    VsmClipmapLevelState& ioState
) noexcept;

/// @brief Builds a Reverse-Z perspective virtual shadow map projection for a spot light (1 VSM per spot light).
/// @param[in] light Scene `GpuLight` (`light.type == GpuLightType::Spot`).
/// @param[in] lightId Owning scene light index.
/// @param[in] vsmId Target virtual shadow map slot index.
/// @param[in] nearPlane Minimum near clip distance in world units (clamped to `< range * 0.1`).
/// @return Populated `VsmProjectionData` with `VsmLightType::Spot`.
[[nodiscard]] GP_RENDERER_API VsmProjectionData buildSpotLightVsmProjection(
    const GpuLight& light, UInt32 lightId, UInt32 vsmId, Float32 nearPlane = 0.05f
) noexcept;

/// @brief Builds one Reverse-Z perspective cubemap face projection for a point light (6 VSMs per point light).
/// @param[in] light Scene `GpuLight` (`light.type == GpuLightType::Point`).
/// @param[in] faceIndex Cubemap face index in `[0..5]` (`+X, -X, +Y, -Y, +Z, -Z`).
/// @param[in] lightId Owning scene light index.
/// @param[in] vsmId Target virtual shadow map slot index.
/// @param[in] nearPlane Minimum near clip distance in world units (clamped to `< range * 0.1`).
/// @return Populated `VsmProjectionData` with `VsmLightType::PointFace`.
[[nodiscard]] GP_RENDERER_API VsmProjectionData buildPointLightFaceVsmProjection(
    const GpuLight& light, UInt32 faceIndex, UInt32 lightId, UInt32 vsmId, Float32 nearPlane = 0.05f
) noexcept;

/// @brief Updates directional clipmaps (with scroll-preserving page relocation) and registers local spot/point VSMs
///        into `pool` for the current frame.
/// @param[in,out] pool Target VSM physical page pool.
/// @param[in] sunDirection Unit direction pointing toward the sun.
/// @param[in] cameraPosition World-space camera position.
/// @param[in] baseHalfExtent Level-0 directional clipmap world half-extent.
/// @param[in] clipmapCount Number of directional clipmap levels to maintain (`<= kVsmMaxClipmapLevels`).
/// @param[in,out] clipmapStates Persistent per-level state array (at least `clipmapCount` elements).
/// @param[in] analyticLights Scene analytic lights; spot lights claim 1 VSM each, point lights claim 6 face VSMs each.
/// @return Counts of assigned directional, spot, and point-face VSMs.
[[nodiscard]] GP_RENDERER_API VsmSceneLightAssignment updateVsmSceneLights(
    VsmPhysicalPagePool& pool,
    const math::Vector3F& sunDirection,
    const math::Vector3F& cameraPosition,
    Float32 baseHalfExtent,
    UInt32 clipmapCount,
    VsmClipmapLevelState* clipmapStates,
    gp::ConstVectorView<GpuLight> analyticLights
) noexcept;

}   // namespace gp::renderer
