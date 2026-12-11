// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "deferred/SceneTextures.hpp"
#include "scene/GpuLight.hpp"

namespace gp::renderer::deferred
{

/// @brief Pipelines and shaders of `LightGridBuild.hlsl`.
struct LightGridShaders
{
public:
    PipelineHandle countPipeline{};        ///< `countCS`.
    PipelineHandle prefixSumPipeline{};    ///< `prefixSumCS`.
    PipelineHandle scatterPipeline{};      ///< `scatterCS`.
    ShaderAssetHandle countShader{};       ///< `countCS`.
    ShaderAssetHandle prefixSumShader{};   ///< `prefixSumCS`.
    ShaderAssetHandle scatterShader{};     ///< `scatterCS`.
};

/// @brief What one view's light grid is built from.
struct LightGridViewInputs
{
public:
    const ShadedView* view{ nullptr };   ///< View to light; null records the passes as no-ops (headless).
    gp::Float32 viewProjection[16]{};    ///< Shading view-projection, column-major (the one depth was drawn with).
    gp::Float32 inverseViewProjection[16]{};   ///< Its inverse, column-major.
    gp::UInt32 width{ 1u };                    ///< Render width in pixels.
    gp::UInt32 height{ 1u };                   ///< Render height in pixels.
};

/// @brief Shader views a shading pass binds to read the raster lights through the grid.
struct LightGridShaderViews
{
public:
    RDGSRVHandle cells{};     ///< `StructuredBuffer<uint2> gLightGridCells`.
    RDGSRVHandle indices{};   ///< `StructuredBuffer<uint> gLightGridIndices`.
    RDGSRVHandle lights{};    ///< `StructuredBuffer<GpuLight> gLights`.
};

/// @brief Declares a shading pass's reads of the light grid and creates its three views.
/// @param[in,out] passBuilder Setup builder of the reading pass.
/// @param[in] grid Grid published by `addLightGridPasses`.
/// @param[in] access Shader stage the pass reads in (`SRVCompute` or `SRVGraphicsPixel`).
/// @return The cells, indices and lights views.
[[nodiscard]] LightGridShaderViews
    readLightGrid(RDGPassBuilder& passBuilder, const LightGridData& grid, ResourceAccess access) noexcept;

/// @brief Adds the raster light upload and the froxel grid build: `RasterLights`, `LightGridCount`,
///        `LightGridPrefixSum`, `LightGridScatter`.
/// @details Packs the view's lights into `lightStaging` while the graph is built (zero allocations once the staging
///          vector has grown), copies them to a transient `GpuLight` buffer on the copy queue, then builds the grid
///          with count -> prefix sum -> scatter on async compute. Nothing reads depth, so the grid overlaps the whole
///          geometry phase.
/// @param[in,out] builder Graph the passes are added to.
/// @param[in] shaders Grid build shaders.
/// @param[in] passResources Shader and pipeline registries.
/// @param[in] inputs View, matrices and resolution.
/// @param[in,out] lightStaging Renderer-owned staging the lights are packed into; must outlive the graph execution.
/// @return The light buffer, grid buffers and layout, for `LightingData::lightGrid`.
[[nodiscard]] LightGridData addLightGridPasses(
    gp::rdg::RDGBuilder& builder,
    const LightGridShaders& shaders,
    const PassResources& passResources,
    const LightGridViewInputs& inputs,
    gp::Vector<GpuLight>& lightStaging
) noexcept;

}   // namespace gp::renderer::deferred
