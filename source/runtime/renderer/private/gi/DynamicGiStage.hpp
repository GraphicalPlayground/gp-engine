// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

class DeferredRenderer;

namespace deferred
{

/// @brief Tells the shading passes whether the stage below runs this frame and brings the indirect light of the base
/// lobes.
/// @details The shading passes then leave the sky out: added and subtracted again, a noon sky would leave its 16-bit
///          rounding error, several nits, in every dark room.
/// @param[in] builder Active frame render graph builder, with the view and GI data on its blackboard.
/// @return True when `addDynamicGiAndStochasticLightingStage` adds its passes this frame.
[[nodiscard]] bool replacesSkyLight(gp::rdg::RDGBuilder& builder) noexcept;

/// @brief Adds the full live Dynamic GI + Stochastic Many-Lights stage (P5.8 + P6.1–P6.5) inside `DeferredRenderer`.
/// @details Runs when `r.Gi.Method` is `Dynamic` or `SSGI` (and path tracing is inactive):
///          1. P5.8 `StochasticTileClassify` (shared 8x8 tile classification + half-res depth/normal history)
///          2. P6.2 `RadianceCacheTrace` (camera-centered toroidal world probe clipmaps)
///          3. P6.1 `ScreenProbePlace -> ScreenProbeTrace -> ScreenProbeSpatialFilter -> ScreenProbeInterpolate`
///          4. P6.3 `GiReflectionTrace -> GiReflectionDenoise`
///          5. P6.4 `TranslucencyVolumeInject` (froxel SH2 volume lit from RadianceCache)
///          6. P6.5 `StochasticManyLightsSample -> Trace -> Denoise` (when scene has active lights)
///          7. `DynamicGiComposite` adding the diffuse & specular light `replacesSkyLight` promised to `sceneColorHDR`
/// @param[in,out] builder Active frame render graph builder.
/// @param[in,out] renderer Owning `DeferredRenderer` holding persistent GI histories and pipelines.
/// @param[in] sceneDepth Full-res Reverse-Z scene depth.
/// @param[in] gbufferA Full-res base color.
/// @param[in] gbufferB Full-res world normal.
/// @param[in] gbufferC Full-res metallic/roughness/bakedAO.
/// @param[in] velocityBuffer Full-res motion vectors.
/// @param[in] bentNormalAo Full-res short-range bent-normal AO texture.
/// @param[in] skyIBL Sky capture, read by rays that leave the scene.
/// @param[in] lightsBuffer Structured `GpuLight` buffer from `LightGridData`.
/// @param[in] totalLightCount Active light count in `lightsBuffer`.
/// @param[in,out] sceneColorHDR In-place HDR scene color texture composited with Dynamic GI.
void addDynamicGiAndStochasticLightingStage(
    gp::rdg::RDGBuilder& builder,
    DeferredRenderer& renderer,
    gp::rdg::RDGTextureHandle sceneDepth,
    gp::rdg::RDGTextureHandle gbufferA,
    gp::rdg::RDGTextureHandle gbufferB,
    gp::rdg::RDGTextureHandle gbufferC,
    gp::rdg::RDGTextureHandle velocityBuffer,
    gp::rdg::RDGTextureHandle bentNormalAo,
    gp::rdg::RDGTextureHandle skyIBL,
    gp::rdg::RDGBufferHandle lightsBuffer,
    gp::UInt32 totalLightCount,
    gp::rdg::RDGTextureHandle sceneColorHDR
) noexcept;

}   // namespace deferred
}   // namespace gp::renderer
