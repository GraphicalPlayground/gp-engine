// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../lighting/lightgrid/LightGrid.hpp"
#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "postprocess/DisplayOutput.hpp"

namespace gp::renderer
{

/// @brief Color target a host wants the scene rendered into instead of the swapchain backbuffer.
/// @details Published on the frame blackboard by a pass callback registered *before* the scene renderer, e.g. an editor
///          importing the texture its Viewport panel samples. Absent (or invalid), the renderer targets the backbuffer.
struct SceneViewOutput
{
    GP_RDG_BLACKBOARD_STRUCT(SceneViewOutput);

    /// @brief Render-targetable color texture of the active graph.
    gp::rdg::RDGTextureHandle colorTarget{};

    /// @brief Encoding of the target; a target created with the sRGB flag always gets `Linear`.
    DisplayEncoding encoding{ DisplayEncoding::Srgb };
};

/// @brief Scene textures a scene renderer publishes for the passes composited after it (forward, gizmos, overlays).
/// @details Handles only: consumers declare their own accesses, so RDG still orders the passes and places the barriers.
///          The geometry stage creates the entry; the output stage fills `sceneColor` last, so it is only valid for
///          callbacks registered after the scene renderer.
struct SceneTextures
{
    GP_RDG_BLACKBOARD_STRUCT(SceneTextures);

    /// @brief Scene depth (`D32_Float`, render resolution), complete after the depth pre-pass.
    gp::rdg::RDGTextureHandle sceneDepth{};

    /// @brief Visibility Buffer (`R32_UInt`, render resolution) storing packed `(visibleClusterSlot + 1, triangleId)`
    ///        when `r.Renderer.UseVisBuffer` (or a Visibility Buffer debug view) is active; invalid otherwise.
    gp::rdg::RDGTextureHandle visibilityBuffer{};

    /// @brief G-buffer MRTs: albedo, normal, metallic/roughness/AO, emissive (see `GBuffer.hlsl`).
    gp::rdg::RDGTextureHandle gbuffers[4]{};

    /// @brief Material AOV (`R32G32_UInt`): material index + 1 (`0` = no surface) and the octahedral shading tangent,
    ///        so full-screen passes rebuild a pixel's layered closures (`MaterialClosures.hlsli`). Written by the
    ///        `GBuffer` pass or by Visibility Buffer shading.
    gp::rdg::RDGTextureHandle materialAov{};

    /// @brief Screen-space UV motion vectors (`R16G16_Float`).
    gp::rdg::RDGTextureHandle velocity{};

    /// @brief Demodulated linear eye-space distance AOV (`R32_Float`, meters; `0` for sky), produced by
    ///        `VisBufferShade` for post-FX and Phase 14 path-tracing denoising (`RND-904`).
    gp::rdg::RDGTextureHandle linearDepth{};

    /// @brief Final LDR color the renderer wrote: `SceneViewOutput::colorTarget`, the backbuffer, or a transient target
    ///        when headless.
    gp::rdg::RDGTextureHandle sceneColor{};
};

/// @brief Directional cascaded shadow maps published by the shadow stage.
struct ShadowData
{
    GP_RDG_BLACKBOARD_STRUCT(ShadowData);

    /// @brief Number of directional shadow cascades.
    static constexpr gp::UInt32 kCascadeCount = 4u;

    /// @brief Cascade depth maps (`D32_Float`, `mapSize` squared).
    gp::rdg::RDGTextureHandle cascades[kCascadeCount]{};

    /// @brief Edge resolution in texels of each cascade.
    gp::UInt32 mapSize{ 0u };
};

/// @brief Raster light buffer and froxel light grid, built once per view by the lighting stage.
/// @details Layout and lookups in `LightGridCommon.hlsli` (CPU twin `lighting/lightgrid/LightGrid.hpp`).
struct LightGridData
{
    /// @brief `GpuLight` structured buffer: directional lights first, then the point and spot lights the grid lists.
    gp::rdg::RDGBufferHandle lights{};

    /// @brief Elements of `lights` (at least 1, so the view is never empty).
    gp::UInt32 lightCapacity{ 1u };

    /// @brief `uint2 { firstIndex, count }` per cell, then one header entry `{ requested, stored }`.
    gp::rdg::RDGBufferHandle cells{};

    /// @brief Light indices of every cell (`UInt32`).
    gp::rdg::RDGBufferHandle indices{};

    /// @brief Grid layout uploaded to every reader's `$Globals`.
    LightGridParams params{};

    /// @brief Returns the element count of `cells`.
    /// @return One entry per cell plus the header.
    [[nodiscard]] constexpr gp::UInt32 getCellEntryCount() const noexcept
    {
        return params.lights[3] + 1u;
    }

    /// @brief Returns the element count of `indices`.
    /// @return The index capacity (at least 1).
    [[nodiscard]] constexpr gp::UInt32 getIndexCapacity() const noexcept
    {
        return params.lights[2] > 0u ? params.lights[2] : 1u;
    }
};

/// @brief Lit HDR scene and its lighting inputs, published by the lighting stage.
struct LightingData
{
    GP_RDG_BLACKBOARD_STRUCT(LightingData);

    /// @brief Lit HDR scene color (`R16G16B16A16_Float`, before TAA).
    gp::rdg::RDGTextureHandle sceneColorHDR{};

    /// @brief Bilateral-blurred ambient occlusion (`R8_UNorm`).
    gp::rdg::RDGTextureHandle ssao{};

    /// @brief Procedural sky and prefiltered IBL octahedral atlas.
    gp::rdg::RDGTextureHandle skyIBL{};

    /// @brief Raster lights and the froxel grid that lists them per cell.
    LightGridData lightGrid{};
};

/// @brief Post-processing outputs consumed by the final output stage (tonemap, visualization, inspect).
struct PostProcessData
{
    GP_RDG_BLACKBOARD_STRUCT(PostProcessData);

    /// @brief Temporally resolved HDR scene color.
    gp::rdg::RDGTextureHandle sceneColorTAA{};

    /// @brief Blurred scene color, any resolution (`sceneColorTAA` itself when bloom is off).
    gp::rdg::RDGTextureHandle bloom{};

    /// @brief Bilateral grid of log luminance (`LocalExposure.hpp`).
    gp::rdg::RDGTextureHandle localExposureGrid{};

    /// @brief Adapted exposure (`ExposureData`).
    gp::rdg::RDGBufferHandle exposureBuffer{};
};

}   // namespace gp::renderer
