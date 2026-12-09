// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep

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

    /// @brief Tiled light list (`UInt32` structured buffer; slot 0 of each tile holds its count).
    gp::rdg::RDGBufferHandle lightGrid{};

    /// @brief Element count of `lightGrid`.
    gp::UInt32 lightGridElementCount{ 0u };
};

/// @brief Post-processing outputs consumed by the final output stage (tonemap, visualization, inspect).
struct PostProcessData
{
    GP_RDG_BLACKBOARD_STRUCT(PostProcessData);

    /// @brief Temporally resolved HDR scene color.
    gp::rdg::RDGTextureHandle sceneColorTAA{};

    /// @brief Half-resolution bloom.
    gp::rdg::RDGTextureHandle bloomHalf{};

    /// @brief Adapted exposure (two `Float32`).
    gp::rdg::RDGBufferHandle exposureBuffer{};
};

}   // namespace gp::renderer
