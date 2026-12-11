// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../../Renderer.hpp"
#include "../../scene/GpuLight.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Screen tile edge, in pixels, of one light grid cell.
inline constexpr UInt32 kLightGridTileSize = 64u;

/// @brief Exponential depth slices between the near and far planes.
inline constexpr UInt32 kLightGridSliceCount = 32u;

/// @brief Average light indices budgeted per cell; the index list holds `cells * kLightGridAverageLightsPerCell`.
inline constexpr UInt32 kLightGridAverageLightsPerCell = 32u;

/// @brief Threads per group of the count and scatter dispatches (one thread per cell, `LightGridBuild.hlsl`).
inline constexpr UInt32 kLightGridBuildGroupSize = 64u;

/// @brief Threads of the single prefix-sum group (`LightGridBuild.hlsl:prefixSumCS`).
inline constexpr UInt32 kLightGridScanGroupSize = 1024u;

/// @brief How the raster light buffer splits: directional lights first, then the local lights the grid lists.
struct RasterLightCounts
{
    UInt32 directionalCount{ 0u };   ///< Directional lights; they light every pixel and never enter the grid.
    UInt32 localCount{ 0u };         ///< Point and spot lights, stored after the directional ones.

    /// @brief Returns the number of lights in the raster light buffer.
    /// @return `directionalCount + localCount`.
    [[nodiscard]] constexpr UInt32 getTotal() const noexcept
    {
        return directionalCount + localCount;
    }
};

/// @brief Per-view light grid layout read by the grid build and every shading pass (64 bytes, four `float4` rows).
/// @details Mirrors `LightGridParams` in `LightGridCommon.hlsli` byte for byte; it rides in each pass's `$Globals`.
struct LightGridParams
{
    Float32 depthRow[4]{};   ///< Row 3 of the unjittered view-projection: `dot(depthRow, (world, 1))` is view depth.
    UInt32 gridSize[4]{};    ///< Tiles along X, tiles along Y, depth slices, tile edge in pixels.
    Float32 zParams[4]{};    ///< Slice scale, slice bias, near plane, far plane.
    UInt32 lights[4]{};      ///< Directional count (first local light), total lights, index capacity, cell count.
};

static_assert(sizeof(LightGridParams) == 64u, "LightGridParams must match the HLSL struct (4 x 16 bytes).");
static_assert(std::is_trivially_copyable_v<LightGridParams>);

/// @brief What the grid build needs to rebuild cell corners in world space (96 bytes).
/// @details Mirrors `LightGridFrustum` in `LightGridCommon.hlsli` byte for byte; only `LightGridBuild.hlsl` reads it.
struct LightGridFrustum
{
    Float32 inverseViewProjection[16]{};   ///< Inverse of the unjittered view-projection, column-major.
    Float32 cameraPosition[4]{};           ///< xyz: eye position, w: unused.
    Float32 targetSize[4]{};               ///< xy: render target size in pixels, zw: unused.
};

static_assert(sizeof(LightGridFrustum) == 96u, "LightGridFrustum must match the HLSL struct (6 x 16 bytes).");
static_assert(std::is_trivially_copyable_v<LightGridFrustum>);

/// @brief World-space axis-aligned box around one froxel.
struct LightGridCellBounds
{
    Float32 minimum[3]{};   ///< Smallest corner.
    Float32 maximum[3]{};   ///< Largest corner.
};

/// @brief Counts the scene lights the raster path shades, split as the raster light buffer stores them.
/// @param[in] sceneLights Every analytic light of the scene, in scene order.
/// @return Directional and local (point + spot) counts; area lights are not counted.
[[nodiscard]] GP_RENDERER_API RasterLightCounts
    countRasterLights(const gp::ConstVectorView<GpuLight> sceneLights) noexcept;

/// @brief Packs the scene lights into raster light buffer order: directional lights, then point and spot lights.
/// @details Each group keeps scene order, so light 0 is the scene's first directional light: the shadowed sun.
/// @note shortcut: area lights are skipped (only the path tracer samples them); add an LTC area term to raster when
///       scenes rely on area lights.
/// @param[in] sceneLights Every analytic light of the scene, in scene order.
/// @param[out] outLights Receives the packed lights; must hold `countRasterLights(sceneLights).getTotal()` entries.
/// @return Counts of what was written (stops early when `outLights` is full).
GP_RENDERER_API RasterLightCounts
    packRasterLights(const gp::ConstVectorView<GpuLight> sceneLights, gp::VectorView<GpuLight> outLights) noexcept;

/// @brief Returns how many cells the grid of a `width x height` view holds.
/// @param[in] width Render target width in pixels.
/// @param[in] height Render target height in pixels.
/// @return `tilesX * tilesY * kLightGridSliceCount`.
[[nodiscard]] GP_RENDERER_API UInt32 getLightGridCellCount(const UInt32 width, const UInt32 height) noexcept;

/// @brief Returns the light index list capacity for a grid of `cellCount` cells.
/// @param[in] cellCount Cells of the grid (`getLightGridCellCount`).
/// @return `cellCount * kLightGridAverageLightsPerCell`; a cell past the budget keeps only what fits.
[[nodiscard]] GP_RENDERER_API UInt32 getLightGridIndexCapacity(const UInt32 cellCount) noexcept;

/// @brief Builds the grid layout of one view.
/// @param[in] width Render target width in pixels.
/// @param[in] height Render target height in pixels.
/// @param[in] nearPlane Positive near plane distance (start of slice 0).
/// @param[in] farPlane Far plane distance (end of the last slice); clamped above `nearPlane`.
/// @param[in] viewProjection Unjittered view-projection (column-vector convention; its row 3 gives view depth).
/// @param[in] counts Raster light buffer split (`countRasterLights`).
/// @return The packed layout to upload in `$Globals`.
[[nodiscard]] GP_RENDERER_API LightGridParams makeLightGridParams(
    const UInt32 width,
    const UInt32 height,
    const Float32 nearPlane,
    const Float32 farPlane,
    const math::Matrix4x4F& viewProjection,
    const RasterLightCounts counts
) noexcept;

/// @brief Builds the frustum data the grid build reads to place cell corners.
/// @param[in] inverseViewProjection Inverse of the unjittered view-projection; stored column-major for upload.
/// @param[in] cameraPosition World-space eye position.
/// @param[in] width Render target width in pixels.
/// @param[in] height Render target height in pixels.
/// @return The packed frustum to upload in the grid build's `$Globals`.
[[nodiscard]] GP_RENDERER_API LightGridFrustum makeLightGridFrustum(
    const math::Matrix4x4F& inverseViewProjection,
    const Float32 (&cameraPosition)[3],
    const UInt32 width,
    const UInt32 height
) noexcept;

/// @brief Returns the depth slice holding a point at `viewDepth` (`computeLightGridSlice` in HLSL).
/// @param[in] params Grid layout.
/// @param[in] viewDepth Positive view-space depth (clip w).
/// @return `clamp(floor(log2(viewDepth) * scale + bias), 0, slices - 1)`.
[[nodiscard]] GP_RENDERER_API UInt32
    computeLightGridSlice(const LightGridParams& params, const Float32 viewDepth) noexcept;

/// @brief Returns the view depth where `slice` starts (`computeLightGridSliceDepth` in HLSL).
/// @param[in] params Grid layout.
/// @param[in] slice Slice index; the slice count gives the far plane.
/// @return `near * (far / near)^(slice / sliceCount)`.
[[nodiscard]] GP_RENDERER_API Float32
    computeLightGridSliceDepth(const LightGridParams& params, const UInt32 slice) noexcept;

/// @brief Returns the flat index of the cell at tile `(tileX, tileY)` and depth `slice`.
/// @param[in] params Grid layout.
/// @param[in] tileX Tile column (from the left).
/// @param[in] tileY Tile row (from the top).
/// @param[in] slice Depth slice.
/// @return `(slice * tilesY + tileY) * tilesX + tileX`.
[[nodiscard]] GP_RENDERER_API UInt32 computeLightGridCellIndex(
    const LightGridParams& params, const UInt32 tileX, const UInt32 tileY, const UInt32 slice
) noexcept;

/// @brief Returns the flat index of the cell holding a shaded point (`computeLightGridCellIndexAtPixel` in HLSL).
/// @param[in] params Grid layout.
/// @param[in] pixelX Pixel column of the shaded point.
/// @param[in] pixelY Pixel row of the shaded point (from the top).
/// @param[in] worldPosition World-space position of the shaded point (picks the slice).
/// @return Cell index, clamped to the grid.
[[nodiscard]] GP_RENDERER_API UInt32 computeLightGridCellIndexAtPixel(
    const LightGridParams& params, const UInt32 pixelX, const UInt32 pixelY, const Float32 (&worldPosition)[3]
) noexcept;

/// @brief Returns the world-space box around one cell (`computeLightGridCellBounds` in HLSL).
/// @details Unprojects the 4 tile corners at NDC depth 1 (reverse-Z near) to `h = invViewProj * (ndc, 1, 1)`. That
///          point sits at view depth `1 / h.w`, so the corner at view depth `z` is `eye + (h.xyz / h.w - eye) * z *
///          h.w`. The box spans those corners at the slice's near and far depth.
/// @param[in] params Grid layout.
/// @param[in] frustum Inverse view-projection, eye, and target size.
/// @param[in] tileX Tile column (from the left).
/// @param[in] tileY Tile row (from the top).
/// @param[in] slice Depth slice.
/// @return The cell's world-space box.
[[nodiscard]] GP_RENDERER_API LightGridCellBounds computeLightGridCellBounds(
    const LightGridParams& params,
    const LightGridFrustum& frustum,
    const UInt32 tileX,
    const UInt32 tileY,
    const UInt32 slice
) noexcept;

/// @brief Tests whether a light belongs in a cell's list (`doesLightTouchCellBounds` in HLSL).
/// @note shortcut: spot lights are tested as full range spheres (no cone test); add a cone-vs-box test when
///       spot-heavy scenes show long cell lists.
/// @param[in] light Light to test.
/// @param[in] bounds Cell box.
/// @return True when a point or spot light's range sphere overlaps the box; false for directional and area lights.
[[nodiscard]] GP_RENDERER_API bool
    doesLightTouchCellBounds(const GpuLight& light, const LightGridCellBounds& bounds) noexcept;

}   // namespace gp::renderer
