// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "lighting/lightgrid/LightGrid.hpp"    // IWYU pragma: keep
#include "visbuffer/shading/ShadingBinPipelineCache.hpp"
#include "visbuffer/shading/ShadingBins.hpp"   // IWYU pragma: keep

namespace gp::renderer::deferred
{

/// @brief Inputs required to build per-material shading bins and dispatch `VisBufferShadeBin.hlsl` indirectly.
struct VisBufferShadingBinInputs
{
public:
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
    gp::UInt32 shadowMapSize{ 0u };
    bool hasView{ false };
    gp::Float32 preExposure{ 1.0f };   ///< Factor `sceneColorHDR` is stored with.
    bool enableShadows{ false };
    const ShadedView* shadedView{ nullptr };
    const DeferredRendererSettings* settings{ nullptr };
    const PassResources* passResources{ nullptr };
    const CullingData* culling{ nullptr };
    const LightGridData* lightGrid{ nullptr };
    const GpuScene* gpuScene{ nullptr };
    ShadingBinPipelineCache* pipelineCache{ nullptr };
    PipelineHandle countPipeline{};
    PipelineHandle reservePipeline{};
    PipelineHandle scatterPipeline{};
    gp::rhi::pipeline::SamplerState* materialSampler{ nullptr };
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    gp::math::Matrix4x4F jitteredVP{};
    gp::math::Matrix4x4F invJitteredVP{};
    gp::math::Matrix4x4F prevUnjitteredVP{};
    gp::math::Matrix4x4F cascadeVP[DeferredRenderer::kShadowCascadeCount]{};
    gp::Float32 cascadeSplits[DeferredRenderer::kShadowCascadeCount]{};
    RDGTextureHandle visibilityBuffer{};
    RDGTextureHandle shadowCascades[DeferredRenderer::kShadowCascadeCount]{};
    RDGTextureHandle vsmShadowMask{};
    gp::UInt32 shadeFlags{ 0u };   ///< Bit 0: read the VSM shadow mask, bit 1: GI replaces the sky light.
    RDGTextureHandle ssaoBlurred{};
    RDGTextureHandle skyIBL{};
    RDGTextureHandle energyLut{};   ///< Layered BSDF energy tables (`EnergyConservationLut`).
    RDGTextureHandle sceneColorHDR{};
    RDGTextureHandle gbufferA{};
    RDGTextureHandle gbufferB{};
    RDGTextureHandle gbufferC{};
    RDGTextureHandle linearDepth{};
    RDGTextureHandle velocityBuffer{};
    RDGTextureHandle primaryEmissive{};
    RDGTextureHandle materialAov{};   ///< `AovMaterial`: material index + shading tangent (`MaterialClosures.hlsli`).
};

/// @brief Records the 4-pass per-material pixel shading-bin pipeline (`ShadingBinClear` -> `ShadingBinCount` ->
///        `ShadingBinReserve` -> `ShadingBinScatter` -> `VisBufferShade`).
/// @param[in,out] builder Active render graph builder.
/// @param[in] inputs Scene buffers, textures, views, and background PSO precompiler.
void addVisBufferShadingBinPasses(gp::rdg::RDGBuilder& builder, const VisBufferShadingBinInputs& inputs) noexcept;

}   // namespace gp::renderer::deferred
