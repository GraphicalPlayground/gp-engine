// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file CullingPasses.cpp
/// @brief GPU-driven culling stage: `UploadDrawData` (per-draw records every geometry pass reads), `InstanceCull`
///        (frustum + previous-frame Hi-Z occlusion -> indirect draw arguments) and `BuildHZB` (this frame's Hi-Z
///        pyramid, extracted for the next frame's `InstanceCull`).
/// @details Two stages share this TU because they share one cross-frame resource: `BuildHZB` must follow the depth
///          pre-pass, while `InstanceCull` must precede every raster pass, so they are registered on either side of
///          the geometry stage.

#include "commands/CommandList.hpp"
#include "commands/CommandTypes.hpp"
#include "core/ResourceEnums.hpp"
#include "DeferredRendererInternal.hpp"
#include "RDGBuilder.hpp"
#include "RDGHost.hpp"
#include "RDGResourcePool.hpp"
#include "RDGResourceResolver.hpp"
#include "resources/Texture.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "views/DescriptorHandle.hpp"
#include <cmath>
#include <cstring>

namespace gp::renderer::deferred
{

namespace
{

/// @brief `$Globals` of `BuildHZB.hlsl`.
struct BuildHZBGlobals
{
    gp::Float32 sourceSize[4];
};

/// @brief `$Globals` of `InstanceCull.hlsl`.
struct InstanceCullGlobals
{
    gp::Float32 prevViewProj[16];
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16];
    gp::Float32 frustumPlanes[6][4];
    gp::Float32 cullParams[4];
    gp::Float32 hzbSize[4];
    gp::Float32 drawSpheres[DeferredRenderer::kMaxCulledDraws][4];
    gp::UInt32 drawRanges[DeferredRenderer::kMaxCulledDraws][4];   ///< Index count, first index, base vertex, unused.
};

/// @brief Pass data of the per-draw record upload.
struct UploadDrawDataPassData
{
    const SceneRenderView* view{ nullptr };
    RDGBufferHandle drawData{};
};

/// @brief Pass data of the GPU frustum + Hi-Z instance culling pass.
struct InstanceCullPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    gp::Float32 unjitteredViewProj[16]{};
    gp::Float32 prevViewProj[16]{};
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };
    RDGTextureHandle prevHzb{};
    RDGUAVHandle indirectArgs{};
    gp::UInt32 hzbWidth{ 16u };
    gp::UInt32 hzbHeight{ 16u };
    bool enableFrustum{ true };
    bool enableHZB{ false };
};

/// @brief Pass data of the 5-mip conservative Hi-Z pyramid builder pass.
struct BuildHZBPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle sceneDepth{};
    RDGUAVHandle hzbMips[DeferredRenderer::kHzbMipCount]{};
    gp::UInt32 sourceWidth{ 1u };
    gp::UInt32 sourceHeight{ 1u };
    gp::UInt32 hzbWidth{ 16u };
    gp::UInt32 hzbHeight{ 16u };
};

/// @brief Extracts six normalized inward-pointing frustum planes from a column-major `[0, 1]`-depth view-projection
///        matrix (Left, Right, Bottom, Top, Near, Far).
void extractFrustumPlanes(const gp::Float32 (&vp)[16], gp::Float32 (&outPlanes)[6][4]) noexcept
{
    const gp::Float32 r0[4] = { vp[0], vp[4], vp[8], vp[12] };
    const gp::Float32 r1[4] = { vp[1], vp[5], vp[9], vp[13] };
    const gp::Float32 r2[4] = { vp[2], vp[6], vp[10], vp[14] };
    const gp::Float32 r3[4] = { vp[3], vp[7], vp[11], vp[15] };

    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        outPlanes[0][i] = r3[i] + r0[i];   // Left:   x >= -w
        outPlanes[1][i] = r3[i] - r0[i];   // Right:  x <=  w
        outPlanes[2][i] = r3[i] + r1[i];   // Bottom: y >= -w
        outPlanes[3][i] = r3[i] - r1[i];   // Top:    y <=  w
        outPlanes[4][i] = r2[i];           // Near:   z >=  0
        outPlanes[5][i] = r3[i] - r2[i];   // Far:    z <=  w
    }

    for (gp::UInt32 p = 0u; p < 6u; ++p)
    {
        const gp::Float32 len = std::sqrt(
            outPlanes[p][0] * outPlanes[p][0] + outPlanes[p][1] * outPlanes[p][1] + outPlanes[p][2] * outPlanes[p][2]
        );
        if (len > 1e-6f)
        {
            const gp::Float32 invLen = 1.0f / len;
            outPlanes[p][0] *= invLen;
            outPlanes[p][1] *= invLen;
            outPlanes[p][2] *= invLen;
            outPlanes[p][3] *= invLen;
        }
    }
}

/// @brief Returns the bindless heap slot of `texture`.
/// @param[in] texture Material texture; may be null.
/// @return Heap slot of its default view.
[[nodiscard]] gp::UInt32 getBindlessSlot(const gp::rhi::resource::Texture* const texture) noexcept
{
    // shortcut: a missing texture reads slot 0 (whichever texture owns it); reserve a default slot if that shows.
    if (texture == nullptr)
    {
        return 0u;
    }
    const gp::rhi::view::DescriptorHandle handle = texture->getDefaultBindlessHandle();
    return handle.isValid() ? handle.getIndex() : 0u;
}

/// @brief Packs the per-draw record a geometry pass reads for `draw`.
/// @param[in] draw Host draw.
/// @param[out] outData Record to fill.
void packSceneDrawData(const SceneMeshDraw& draw, SceneDrawData& outData) noexcept
{
    std::memcpy(outData.model, draw.worldTransform, sizeof(outData.model));
    std::memcpy(
        outData.prevModel,
        draw.hasPrevWorldTransform ? draw.prevWorldTransform : draw.worldTransform,
        sizeof(outData.prevModel)
    );
    std::memcpy(outData.baseColorFactor, draw.baseColorFactor, sizeof(outData.baseColorFactor));
    outData.materialParams[0] = draw.metallicFactor;
    outData.materialParams[1] = draw.roughnessFactor;
    outData.materialParams[2] = draw.alphaCutoff;
    outData.materialParams[3] = draw.normalScale;
    outData.emissiveOcclusion[0] = draw.emissiveFactor[0];
    outData.emissiveOcclusion[1] = draw.emissiveFactor[1];
    outData.emissiveOcclusion[2] = draw.emissiveFactor[2];
    outData.emissiveOcclusion[3] = draw.occlusionStrength;
    outData.textures[0] = getBindlessSlot(draw.baseColorTexture);
    outData.textures[1] = getBindlessSlot(draw.metallicRoughnessTexture);
    outData.textures[2] = getBindlessSlot(draw.normalTexture);
    outData.textures[3] = getBindlessSlot(draw.occlusionTexture);
    outData.emissiveTexture[0] = getBindlessSlot(draw.emissiveTexture);
    outData.emissiveTexture[1] = 0u;
    outData.emissiveTexture[2] = 0u;
    outData.emissiveTexture[3] = 0u;
}

}   // namespace

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addCullingPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const SceneRenderView* const shadedView = viewData.view;
    const gp::Float32(&prevUnjitteredVP)[16] = viewData.prevUnjitteredViewProj;
    const gp::Float32(&cascadeVP)[kShadowCascadeCount][16] = viewData.cascadeViewProj;
    const gp::UInt32 hzbWidth = getHzbExtent(viewData.width);
    const gp::UInt32 hzbHeight = getHzbExtent(viewData.height);

    // Rotate the Hi-Z pyramid extracted by the previous executed frame; drop it when the render extent changed.
    if (renderer.m_host != nullptr)
    {
        gp::rdg::RDGResourcePool& pool = renderer.m_host->getResourcePool();
        if (renderer.m_pendingHzbHistory.isValid())
        {
            if (renderer.m_hzbHistory.isValid() && renderer.m_hzbHistory != renderer.m_pendingHzbHistory)
            {
                static_cast<void>(pool.releaseExtractedTexture(renderer.m_hzbHistory));
            }
            renderer.m_hzbHistory = renderer.m_pendingHzbHistory;
            renderer.m_pendingHzbHistory = gp::rdg::RDGPooledTextureHandle{};
        }
        if (renderer.m_hzbHistory.isValid() &&
            (renderer.m_hzbHistoryWidth != hzbWidth || renderer.m_hzbHistoryHeight != hzbHeight))
        {
            static_cast<void>(pool.releaseExtractedTexture(renderer.m_hzbHistory));
            renderer.m_hzbHistory = gp::rdg::RDGPooledTextureHandle{};
        }
    }

    constexpr gp::UInt32 kIndirectArgCount = (1u + kShadowCascadeCount) * kMaxCulledDraws;
    constexpr gp::UInt32 kIndirectArgStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));
    const RDGBufferHandle indirectDrawArgs = builder.createBuffer(
        "IndirectDrawArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "IndirectDrawArgs", kIndirectArgCount * kIndirectArgStride, kIndirectArgStride, kIndirectRW
        )
    );

    RDGTextureHandle hzbHistoryPrev{};
    bool hasValidHzbHistory = false;
    if (renderer.m_host != nullptr && renderer.m_hzbHistory.isValid())
    {
        gp::rhi::resource::Texture* const prevHzb =
            renderer.m_host->getResourcePool().resolveTexture(renderer.m_hzbHistory);
        if (prevHzb != nullptr)
        {
            hzbHistoryPrev = builder.importExternalTexture(
                "HZBHistoryPrev", prevHzb, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            hasValidHzbHistory = hzbHistoryPrev.isValid();
        }
    }
    if (!hasValidHzbHistory)
    {
        // Frame-0 fallback so `gPrevHZB` always binds a valid SRV image layout; `enableHZB = 0` skips sampling.
        hzbHistoryPrev = builder.createTexture(
            "HZBHistoryFallback",
            makeTargetDesc("HZBHistoryFallback", 1u, 1u, gp::rhi::PixelFormat::R32_Float, kStorage)
        );
    }

    // Wave 0: InstanceCull (Async), feeding the shadow, depth, G-buffer, and velocity passes.
    static_cast<void>(builder.addPass<InstanceCullPassData>(
        "InstanceCull",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         shadedView,
         &prevUnjitteredVP,
         &cascadeVP,
         hzbHistoryPrev,
         indirectDrawArgs,
         hzbWidth,
         hzbHeight,
         hasValidHzbHistory,
         &settings](RDGPassBuilder& passBuilder, InstanceCullPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(hzbHistoryPrev, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(indirectDrawArgs, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        if (shadedView != nullptr)
        {
            std::memcpy(passData.unjitteredViewProj, shadedView->viewProjection, sizeof(passData.unjitteredViewProj));
        }
        std::memcpy(passData.prevViewProj, prevUnjitteredVP, sizeof(passData.prevViewProj));
        std::memcpy(passData.cascadeViewProj, cascadeVP, sizeof(passData.cascadeViewProj));
        passData.pipeline = renderer.m_instanceCullPipeline;
        passData.computeShader = settings.shaders.instanceCullCS;
        passData.pointClampSampler = renderer.m_clampPointSampler.get();
        passData.prevHzb = hzbHistoryPrev;
        passData.indirectArgs =
            passBuilder.createUAV(indirectDrawArgs, makeStructuredBufferUAVDesc(kIndirectArgStride, kIndirectArgCount));
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
        passData.enableFrustum = settings.enableGPUCulling;
        passData.enableHZB = settings.enableGPUCulling && settings.enableHZBOcclusion && hasValidHzbHistory &&
                             (shadedView != nullptr) && shadedView->hasPrevViewProjection;
    },
        [](const RDGPassExecutionContext& ctx, const InstanceCullPassData& passData) -> void
    {
        if (passData.view == nullptr || passData.view->draws.isEmpty())
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        const gp::UInt32 drawCount = (passData.view->draws.size() < kMaxCulledDraws)
                                         ? static_cast<gp::UInt32>(passData.view->draws.size())
                                         : kMaxCulledDraws;
        InstanceCullGlobals globals{};
        std::memcpy(globals.prevViewProj, passData.prevViewProj, sizeof(globals.prevViewProj));
        std::memcpy(globals.cascadeViewProj, passData.cascadeViewProj, sizeof(globals.cascadeViewProj));
        extractFrustumPlanes(passData.unjitteredViewProj, globals.frustumPlanes);
        globals.cullParams[0] = static_cast<gp::Float32>(drawCount);
        globals.cullParams[1] = passData.enableFrustum ? 1.0f : 0.0f;
        globals.cullParams[2] = passData.enableHZB ? 1.0f : 0.0f;
        globals.cullParams[3] = static_cast<gp::Float32>(kHzbMipCount - 1u);
        globals.hzbSize[0] = static_cast<gp::Float32>(passData.hzbWidth);
        globals.hzbSize[1] = static_cast<gp::Float32>(passData.hzbHeight);
        for (gp::UInt32 i = 0u; i < drawCount; ++i)
        {
            const SceneMeshDraw& draw = passData.view->draws[i];
            globals.drawSpheres[i][0] = draw.worldBoundsCenter[0];
            globals.drawSpheres[i][1] = draw.worldBoundsCenter[1];
            globals.drawSpheres[i][2] = draw.worldBoundsCenter[2];
            globals.drawSpheres[i][3] = draw.worldBoundsRadius;
            globals.drawRanges[i][0] = draw.indexCount;
            globals.drawRanges[i][1] = draw.firstIndex;
            globals.drawRanges[i][2] = static_cast<gp::UInt32>(draw.baseVertex);
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.prevHzb));
        params.setShaderSampler(2u, passData.pointClampSampler);
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.indirectArgs));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getGroupCount(drawCount, 64u), 1u, 1u);
    }
    ));

    // Wave 0: per-draw records of every geometry pass, rewritten in place (staging copy, outside any render pass).
    RDGBufferHandle drawData{};
    if (shadedView != nullptr && renderer.m_drawDataBuffer.isValid())
    {
        drawData = builder.importExternalBuffer(
            "SceneDrawData",
            renderer.m_drawDataBuffer.get(),
            ResourceAccess::SRVGraphicsNonPixel,
            ResourceAccess::SRVGraphicsNonPixel
        );
        static_cast<void>(builder.addPass<UploadDrawDataPassData>(
            "UploadDrawData",
            RDGPassFlags::Copy,
            [shadedView, drawData](RDGPassBuilder& passBuilder, UploadDrawDataPassData& passData) -> void
        {
            static_cast<void>(passBuilder.writeBuffer(drawData, ResourceAccess::CopyDest));
            passData.view = shadedView;
            passData.drawData = drawData;
        },
            [](const RDGPassExecutionContext& ctx, const UploadDrawDataPassData& passData) -> void
        {
            const gp::UInt32 drawCount = getSceneDrawCount(*passData.view);
            gp::rhi::resource::Buffer* const buffer = ctx.resources.getBuffer(passData.drawData);
            if (drawCount == 0u || buffer == nullptr)
            {
                return;
            }
            SceneDrawData* const records = static_cast<SceneDrawData*>(ctx.cmdList.lockBuffer(
                buffer,
                0u,
                drawCount * static_cast<gp::UInt32>(sizeof(SceneDrawData)),
                gp::rhi::resource::ResourceLockMode::WriteOnly
            ));
            if (records == nullptr)
            {
                return;
            }
            for (gp::UInt32 i = 0u; i < drawCount; ++i)
            {
                packSceneDrawData(passData.view->draws[i], records[i]);
            }
            ctx.cmdList.unlockBuffer(buffer);
        }
        ));
    }

    CullingData& culling = builder.getBlackboard().create<CullingData>();
    culling.indirectDrawArgs = indirectDrawArgs;
    culling.drawData = drawData;
}

void DeferredRenderer::addHZBPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const SceneRenderView* const shadedView = viewData.view;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 hzbWidth = getHzbExtent(width);
    const gp::UInt32 hzbHeight = getHzbExtent(height);
    const RDGTextureHandle sceneDepth = builder.getBlackboard().get<SceneTextures>().sceneDepth;

    const gp::rhi::resource::TextureDesc hzbDesc =
        TextureCreateDesc::create2D(
            "HZB", static_cast<gp::Int32>(hzbWidth), static_cast<gp::Int32>(hzbHeight), gp::rhi::PixelFormat::R32_Float
        )
            .setNumMips(static_cast<gp::UInt8>(kHzbMipCount))
            .setFlags(kStorage);
    const RDGTextureHandle hzb = builder.createTexture("HZB", hzbDesc);
    renderer.m_hzbHistoryWidth = hzbWidth;
    renderer.m_hzbHistoryHeight = hzbHeight;
    builder.queueTextureExtraction(hzb, &renderer.m_pendingHzbHistory, ResourceAccess::SRVCompute);

    // Wave 2: BuildHZB (Async) overlaps the G-buffer and velocity passes; extracted for next frame's InstanceCull.
    static_cast<void>(builder.addPass<BuildHZBPassData>(
        "BuildHZB",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, sceneDepth, hzb, width, height, hzbWidth, hzbHeight, &settings](
            RDGPassBuilder& passBuilder, BuildHZBPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(hzb, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_buildHzbPipeline;
        passData.computeShader = settings.shaders.buildHzbCS;
        passData.sceneDepth = sceneDepth;
        for (gp::UInt32 mip = 0u; mip < kHzbMipCount; ++mip)
        {
            passData.hzbMips[mip] = passBuilder.createUAV(hzb, makeTexture2DMipUAVDesc(mip));
        }
        passData.sourceWidth = width;
        passData.sourceHeight = height;
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
    },
        [](const RDGPassExecutionContext& ctx, const BuildHZBPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        BuildHZBGlobals globals{};
        globals.sourceSize[0] = static_cast<gp::Float32>(passData.sourceWidth);
        globals.sourceSize[1] = static_cast<gp::Float32>(passData.sourceHeight);
        globals.sourceSize[2] = static_cast<gp::Float32>(passData.hzbWidth);
        globals.sourceSize[3] = static_cast<gp::Float32>(passData.hzbHeight);

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneDepth));
        for (gp::UInt32 mip = 0u; mip < kHzbMipCount; ++mip)
        {
            params.setUAVParameter(2u + mip, ctx.resources.getUAV(passData.hzbMips[mip]));
        }
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(
            getGroupCount(passData.hzbWidth, 16u), getGroupCount(passData.hzbHeight, 16u), 1u
        );
    }
    ));
}

}   // namespace gp::renderer
