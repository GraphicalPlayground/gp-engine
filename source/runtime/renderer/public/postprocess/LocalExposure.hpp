// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "Renderer.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief Screen tile, in pixels, of one column of the bilateral grid.
/// @note Mirrors `GP_LOCAL_EXPOSURE_TILE_SIZE` in `LocalExposureCommon.hlsli`.
inline constexpr gp::UInt32 kLocalExposureTileSize = 64u;

/// @brief Log2-luminance slices of the bilateral grid.
/// @note Mirrors `GP_LOCAL_EXPOSURE_SLICE_COUNT` in `LocalExposureCommon.hlsli`.
inline constexpr gp::UInt32 kLocalExposureSliceCount = 32u;

/// @brief Inputs of `addLocalExposurePasses`.
struct LocalExposureInputs
{
    gp::rdg::RDGTextureHandle sceneColor{};    ///< Pre-exposed HDR color.
    gp::UInt32 width{ 0u };                    ///< Width of `sceneColor`.
    gp::UInt32 height{ 0u };                   ///< Height of `sceneColor`.
    gp::Float32 exposedScale{ 1.0f };          ///< `sceneColor` to exposed color.
    bool isActive{ false };                    ///< False records no dispatch and keeps the graph edges.
    gp::rdg::RDGComputeShader buildShader{};   ///< `LocalExposure.hlsl` `buildGridCS`.
    gp::rdg::RDGComputeShader blurShader{};    ///< `LocalExposure.hlsl` `blurGridCS`.
};

/// @brief Adds the passes that build and blur the bilateral grid of log luminance (async compute).
/// @param[in,out] builder The frame's graph builder.
/// @param[in] inputs Color and shaders.
/// @return `Texture3D<float2>` for `Tonemap.hlsl`.
[[nodiscard]] GP_RENDERER_API gp::rdg::RDGTextureHandle
    addLocalExposurePasses(gp::rdg::RDGBuilder& builder, const LocalExposureInputs& inputs) noexcept;

}   // namespace gp::renderer
