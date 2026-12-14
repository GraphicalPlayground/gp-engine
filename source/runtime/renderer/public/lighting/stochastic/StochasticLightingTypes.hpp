// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "templates/Enums.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Edge size in pixels of one shared stochastic lighting classification tile (`8x8`).
inline constexpr UInt32 kStochasticTileSize = 8u;

/// @brief Per-tile classification bitmask shared by GI, reflections, and stochastic many-lights.
/// @details Mirrors `GP_STOCHASTIC_TILE_*` in `StochasticLightingCommon.hlsli`.
enum class StochasticTileFlags : UInt32
{
    None = 0u,
    HasGeometry = 1u << 0u,        ///< At least one non-sky pixel (`Reverse-Z depth > 0`) in the 8x8 tile.
    NeedsGi = 1u << 1u,            ///< Tile requires GI screen-probe / indirect diffuse evaluation.
    NeedsReflections = 1u << 2u,   ///< Tile contains specular pixels with roughness <= reflection threshold.
    NeedsManyLights = 1u << 3u,    ///< Tile requires stochastic many-lights direct evaluation.
};

/// @brief Computes the 8x8 tile grid dimensions covering a `(width, height)` render target.
/// @param[in] width Full-resolution width in pixels.
/// @param[in] height Full-resolution height in pixels.
/// @param[out] outTilesX Tile columns (`ceil(width / 8)`).
/// @param[out] outTilesY Tile rows (`ceil(height / 8)`).
constexpr void computeStochasticTileGridSize(
    const UInt32 width, const UInt32 height, UInt32& outTilesX, UInt32& outTilesY
) noexcept
{
    outTilesX = (width + kStochasticTileSize - 1u) / kStochasticTileSize;
    outTilesY = (height + kStochasticTileSize - 1u) / kStochasticTileSize;
}

/// @brief Computes half-resolution downsampled buffer dimensions for `(width, height)`.
/// @param[in] width Full-resolution width in pixels.
/// @param[in] height Full-resolution height in pixels.
/// @param[out] outHalfWidth Half-res width (`max(1, (width + 1) / 2)`).
/// @param[out] outHalfHeight Half-res height (`max(1, (height + 1) / 2)`).
constexpr void computeStochasticDownsampledSize(
    const UInt32 width, const UInt32 height, UInt32& outHalfWidth, UInt32& outHalfHeight
) noexcept
{
    outHalfWidth = (width > 1u) ? ((width + 1u) / 2u) : 1u;
    outHalfHeight = (height > 1u) ? ((height + 1u) / 2u) : 1u;
}

/// @brief Packs an 8x8 tile coordinate `(tileX, tileY)` into one `UInt32` (mirrors `packStochasticTileCoord`).
[[nodiscard]] constexpr UInt32 packStochasticTileCoord(const UInt32 tileX, const UInt32 tileY) noexcept
{
    return (tileX & 0xFFFFu) | ((tileY & 0xFFFFu) << 16u);
}

/// @brief GPU-visible parameters for `StochasticTileClassify.hlsl` (48 bytes, 16-byte aligned).
struct StochasticLightingParamsGpu
{
    /// @brief `xy` = full-resolution width/height, `zw` = 8x8 tile grid width/height.
    UInt32 fullAndTileDims[4]{};

    /// @brief `xy` = half-resolution width/height, `z` = total tile count, `w` = reserved.
    UInt32 downsampledDimsAndCount[4]{};

    /// @brief `x` = reflection roughness threshold (`[0, 1]`), `y` = sky Reverse-Z epsilon, `zw` = reserved.
    Float32 thresholds[4]{ 0.45f, 1e-6f, 0.0f, 0.0f };
};

static_assert(sizeof(StochasticLightingParamsGpu) == 48u, "StochasticLightingParamsGpu must be 48 bytes.");
static_assert(
    std::is_trivially_copyable_v<StochasticLightingParamsGpu>, "StochasticLightingParamsGpu is uploaded raw."
);

/// @brief Compacted tile counter indices in `StochasticLightingFrameData::tileCounters`.
enum class StochasticTileCounterSlot : UInt32
{
    Gi = 0u,
    Reflections = 1u,
    ManyLights = 2u,
    Geometry = 3u,
    Count = 4u,
};

/// @brief Shared per-frame RDG blackboard data published once by the stochastic front-end and read by GI,
///        reflections, and stochastic many-lights without duplicate classification passes.
struct StochasticLightingFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(StochasticLightingFrameData);

    rdg::RDGTextureHandle downsampledDepth{};    ///< Half-res `R32_Float` Reverse-Z depth.
    rdg::RDGTextureHandle downsampledNormal{};   ///< Half-res `R16G16B16A16_Float` (`xyz`=world normal, `w`=roughness).
    rdg::RDGTextureHandle prevDownsampledDepth{};    ///< Previous frame's half-res depth history.
    rdg::RDGTextureHandle prevDownsampledNormal{};   ///< Previous frame's half-res normal/roughness history.

    rdg::RDGBufferHandle tileBitmask{};              ///< `StructuredBuffer<uint>` per-tile `StochasticTileFlags`.
    rdg::RDGBufferHandle giTileList{};               ///< Compacted packed-coord tiles needing GI.
    rdg::RDGBufferHandle reflectionTileList{};       ///< Compacted packed-coord tiles needing reflections.
    rdg::RDGBufferHandle manyLightsTileList{};       ///< Compacted packed-coord tiles needing many-lights.
    rdg::RDGBufferHandle tileCounters{};             ///< 4-uint counters (`StochasticTileCounterSlot`).

    UInt32 tileCountX{ 0u };
    UInt32 tileCountY{ 0u };
    UInt32 downsampledWidth{ 0u };
    UInt32 downsampledHeight{ 0u };
    bool hasValidHistory{ false };

    /// @brief Returns true when the shared front-end resources were built for this frame.
    [[nodiscard]] bool isValid() const noexcept
    {
        return downsampledDepth.isValid() && downsampledNormal.isValid() && tileBitmask.isValid() &&
               tileCounters.isValid();
    }
};

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::StochasticTileFlags);
