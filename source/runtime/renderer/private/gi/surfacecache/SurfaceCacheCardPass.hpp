// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "deferred/DeferredRendererInternal.hpp"
#include "gi/GiSceneData.hpp"
#include "gi/surfacecache/SurfaceCacheTypes.hpp"

namespace gp::renderer::deferred
{

/// @brief Color targets of the card raster pass, in `SV_Target` order: albedo, normal, emissive, linear depth.
inline constexpr gp::UInt32 kSurfaceCacheCardTargetCount = 4u;

/// @brief Formats of those targets, as `SurfaceCacheAtlas` creates them.
inline constexpr gp::rhi::PixelFormat kSurfaceCacheCardFormats[kSurfaceCacheCardTargetCount] = {
    gp::rhi::PixelFormat::R8G8B8A8_UNorm,
    gp::rhi::PixelFormat::R8G8B8A8_UNorm,
    gp::rhi::PixelFormat::R16G16B16A16_Float,
    gp::rhi::PixelFormat::R16_UNorm,
};

/// @brief Inputs of `addSurfaceCacheCardPass`.
struct SurfaceCacheCardPassInputs
{
    gp::ConstVectorView<SurfaceCacheCaptureJob> jobs{};         ///< Tiles to capture this frame.
    gp::ConstVectorView<SurfaceCacheCardGpu> cards{};           ///< Card records, by `SurfaceCacheCaptureJob::cardId`.
    gp::ConstVectorView<GiInstanceRecord> instances{};          ///< Tracked instances owning the cards.
    RDGTextureHandle targets[kSurfaceCacheCardTargetCount]{};   ///< Atlases, in `kSurfaceCacheCardFormats` order.
    gp::UInt32 atlasWidth{ 0u };                                ///< Atlas width in texels.
    gp::UInt32 atlasHeight{ 0u };                               ///< Atlas height in texels.
    ShaderAssetHandle vertexShader{};                           ///< `captureCardVS`.
    ShaderAssetHandle pixelShader{};                            ///< `captureCardPS`, uber or material switch.
    PipelineHandle pipeline{};                                  ///< Pipeline of the two.
    gp::rhi::pipeline::SamplerState* materialSampler{ nullptr };   ///< Sampler of the material textures.
};

/// @brief Rasterizes each job's owner mesh with the card's orthographic view into its atlas tile
///        (`SurfaceCacheCardRaster.hlsl`).
/// @details One raster pass for every job: a viewport per tile, one indexed draw per section of the owner. The draws
///          read the LOD the GPU scene holds this frame. The tiles must be cleared first: texels no triangle covers
///          keep their content. An owner that left the scene draws nothing.
/// @param[in,out] builder Active render graph builder.
/// @param[in] viewData Frame view and shader registries.
/// @param[in] culling GPU scene, vertex streams and material table.
/// @param[in] inputs Jobs, atlases and pipeline.
void addSurfaceCacheCardPass(
    gp::rdg::RDGBuilder& builder,
    const DeferredViewData& viewData,
    const CullingData& culling,
    const SurfaceCacheCardPassInputs& inputs
) noexcept;

}   // namespace gp::renderer::deferred
