// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../../Renderer.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "shadows/vsm/VsmTypes.hpp"
#include <type_traits>

namespace gp::renderer
{

class GpuScene;
class VsmPhysicalPagePool;

/// @brief `$Globals` uniform block for `VsmCacheInvalidation.hlsl` (16 bytes).
struct VsmCacheInvalidationParams
{
public:
    UInt32 recordCount{ 0u };   ///< Number of `GpuSceneDirtyBoundsRecord` entries to process.
    UInt32 vsmCount{ 0u };      ///< Number of active VSM projections in `gVsmProjections`.
    UInt32 reserved0{ 0u };     ///< Explicit padding.
    UInt32 reserved1{ 0u };     ///< Explicit padding.
};

/// @brief Per-frame telemetry returned by `invalidateVsmCacheFromGpuScene`.
struct VsmCacheInvalidationStats
{
public:
    UInt32 instancesProcessed{ 0u };         ///< Total `GpuSceneDirtyBoundsRecord` entries inspected.
    UInt32 staticBoundsInvalidated{ 0u };    ///< Old/new bounding boxes invalidated against static VSM slices.
    UInt32 dynamicBoundsInvalidated{ 0u };   ///< Old/new bounding boxes invalidated against dynamic VSM slices.
};

static_assert(sizeof(VsmCacheInvalidationParams) == 16u);
static_assert(std::is_trivially_copyable_v<VsmCacheInvalidationParams>);

/// @brief Invalidates cached VSM pages touched by old and new bounds of dirty `GpuScene` instances.
/// @details Reads `gpuScene.getDirtyBoundsRecords()` from the most recent `GpuScene::sync()`. Instances without
///          `RenderInstanceFlags::CastShadows` are skipped. Instances carrying `RenderInstanceFlags::Dynamic`
///          invalidate only the dynamic slice (`VsmPageFlags::DirtyDynamic`), preserving cached static shadow depth;
///          all other shadow-casting instances invalidate the static slice (`VsmPageFlags::DirtyStatic`). Both the
///          previous-frame bounds (`prevBounds`, if radius `> 0`) and current-frame bounds (`currBounds`, if radius
///          `> 0`) are invalidated so vacated shadow regions and newly covered regions both update cleanly.
/// @param[in,out] pool Target VSM physical page pool.
/// @param[in] gpuScene Synchronized GPU scene supplying dirty instance bounds.
/// @return Per-frame invalidation counts.
[[nodiscard]] GP_RENDERER_API VsmCacheInvalidationStats
    invalidateVsmCacheFromGpuScene(VsmPhysicalPagePool& pool, const GpuScene& gpuScene) noexcept;

/// @brief Partitions `pool.getDirtyPages()` into static-slice and dynamic-slice rasterization worklists.
/// @details Pages with `VsmPageFlags::DirtyStatic` are appended to `outStaticPages` (rasterized into
///          `kVsmPhysicalSliceStatic`); pages with `VsmPageFlags::DirtyDynamic` are appended to `outDynamicPages`
///          (rasterized into `kVsmPhysicalSliceDynamic`). A page with both bits set appears in both lists; a page
///          dirty only due to dynamic objects appears only in `outDynamicPages`, keeping its static slice cached.
/// @param[in] pool Source VSM physical page pool with current-frame dirty pages.
/// @param[out] outStaticPages Cleared and filled with pages needing static-slice rasterization.
/// @param[out] outDynamicPages Cleared and filled with pages needing dynamic-slice rasterization.
GP_RENDERER_API void partitionDirtyVsmPages(
    const VsmPhysicalPagePool& pool,
    gp::Vector<VsmDirtyPageRecord>& outStaticPages,
    gp::Vector<VsmDirtyPageRecord>& outDynamicPages
) noexcept;

}   // namespace gp::renderer
