// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file HzbPasses.cpp
/// @brief Hi-Z pyramid of the culling stage: the cross-frame history (rotated and imported before `InstanceCull`) and
///        the single-pass `BuildHZB` (`BuildHZBPass1` for Pass 2 disocclusion, `BuildHZB` for the next frame).

#include "culling/HzbPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "culling/HzbPyramid.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "shaders/RDGShaderParameterMacros.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Shader parameters of `BuildHZB.hlsl`: one UAV per Hi-Z mip slot, then the single-pass counter.
GP_BEGIN_SHADER_PARAMS(BuildHzbShaderParams)
GP_CONSTANTS(BuildHzbParams, globals)
GP_TEXTURE(gSceneDepth)
GP_UAV_TEXTURE(gHZBMip0)
GP_UAV_TEXTURE(gHZBMip1)
GP_UAV_TEXTURE(gHZBMip2)
GP_UAV_TEXTURE(gHZBMip3)
GP_UAV_TEXTURE(gHZBMip4)
GP_UAV_TEXTURE(gHZBMip5)
GP_UAV_TEXTURE(gHZBMip6)
GP_UAV_TEXTURE(gHZBMip7)
GP_UAV_TEXTURE(gHZBMip8)
GP_UAV_TEXTURE(gHZBMip9)
GP_UAV_TEXTURE(gHZBMip10)
GP_UAV_TEXTURE(gHZBMip11)
GP_UAV_TEXTURE(gHZBMip12)
GP_UAV_BUFFER(gSpdCounter)
GP_END_SHADER_PARAMS()

static_assert(DeferredRenderer::kMaxHzbMipCount == 13u, "BuildHzbShaderParams declares one gHZBMip member per slot.");

}   // namespace

void rotateHzbHistory(
    gp::rdg::RDGResourcePool& pool,
    const gp::UInt32 hzbWidth,
    const gp::UInt32 hzbHeight,
    const gp::UInt32 historyWidth,
    const gp::UInt32 historyHeight,
    gp::rdg::RDGPooledTextureHandle& inOutPending,
    gp::rdg::RDGPooledTextureHandle& inOutHistory
) noexcept
{
    if (inOutPending.isValid())
    {
        if (inOutHistory.isValid() && inOutHistory != inOutPending)
        {
            static_cast<void>(pool.releaseExtractedTexture(inOutHistory));
        }
        inOutHistory = inOutPending;
        inOutPending = gp::rdg::RDGPooledTextureHandle{};
    }
    if (inOutHistory.isValid() && (historyWidth != hzbWidth || historyHeight != hzbHeight))
    {
        static_cast<void>(pool.releaseExtractedTexture(inOutHistory));
        inOutHistory = gp::rdg::RDGPooledTextureHandle{};
    }
}

RDGTextureHandle importHzbHistory(
    gp::rdg::RDGBuilder& builder,
    const gp::rdg::RDGResourcePool* const pool,
    const gp::rdg::RDGPooledTextureHandle history,
    bool& outHasHistory
) noexcept
{
    outHasHistory = false;
    if (pool != nullptr && history.isValid())
    {
        gp::rhi::resource::Texture* const prevHzb = pool->resolveTexture(history);
        if (prevHzb != nullptr)
        {
            const RDGTextureHandle imported = builder.importExternalTexture(
                "HZBHistoryPrev", prevHzb, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            if (imported.isValid())
            {
                outHasHistory = true;
                return imported;
            }
        }
    }
    return builder.createTexture(
        "HZBHistoryFallback", makeTargetDesc("HZBHistoryFallback", 1u, 1u, gp::rhi::PixelFormat::R32_Float, kStorage)
    );
}

RDGBufferHandle createHzbSpdCounter(gp::rdg::RDGBuilder& builder) noexcept
{
    constexpr gp::UInt32 kCounterBytes = static_cast<gp::UInt32>(sizeof(gp::UInt32));
    return builder.createBuffer(
        "HZBSpdCounter",
        gp::rhi::resource::BufferCreateDesc::create(
            "HZBSpdCounter", kCounterBytes, kCounterBytes, gp::rhi::resource::BufferUsageFlags::Static | kStructuredRW
        )
    );
}

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

gp::rdg::RDGTextureHandle DeferredRenderer::addBuildHzbPass(
    gp::rdg::RDGBuilder& builder,
    DeferredRenderer& renderer,
    const RDGTextureHandle sceneDepth,
    const char* const passName,
    const char* const textureName,
    gp::rdg::RDGPooledTextureHandle* const outExtractTarget
) noexcept
{
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 hzbWidth = getHzbExtent(width);
    const gp::UInt32 hzbHeight = getHzbExtent(height);
    const gp::UInt32 hzbMipCount = computeHzbMipCount(hzbWidth, hzbHeight);
    const RDGBufferHandle spdCounter = builder.getBlackboard().get<CullingData>().hzbSpdCounter;

    const gp::rhi::resource::TextureDesc hzbDesc = TextureCreateDesc::create2D(
                                                       textureName,
                                                       static_cast<gp::Int32>(hzbWidth),
                                                       static_cast<gp::Int32>(hzbHeight),
                                                       gp::rhi::PixelFormat::R32_Float
    )
                                                       .setNumMips(static_cast<gp::UInt8>(hzbMipCount))
                                                       .setFlags(kStorage);
    const RDGTextureHandle hzb = builder.createTexture(textureName, hzbDesc);
    RDGTextureHandle hzbDummyMips{};
    if (hzbMipCount < kMaxHzbMipCount)
    {
        const gp::rhi::resource::TextureDesc dummyDesc =
            TextureCreateDesc::create2DArray(
                "HZBDummyMips", 1, 1, static_cast<gp::UInt16>(kMaxHzbMipCount), gp::rhi::PixelFormat::R32_Float
            )
                .setFlags(kStorage);
        hzbDummyMips = builder.createTexture("HZBDummyMips", dummyDesc);
    }
    if (outExtractTarget != nullptr)
    {
        renderer.m_hzbHistoryWidth = hzbWidth;
        renderer.m_hzbHistoryHeight = hzbHeight;
        builder.queueTextureExtraction(hzb, outExtractTarget, ResourceAccess::SRVCompute);
    }

    BuildHzbShaderParams hzbParams{};
    hzbParams.globals = makeBuildHzbParams(width, height, hzbWidth, hzbHeight);
    hzbParams.gSceneDepth = sceneDepth;
    gp::rdg::RDGUAVHandle* const mipSlots[] = { &hzbParams.gHZBMip0, &hzbParams.gHZBMip1,  &hzbParams.gHZBMip2,
                                                &hzbParams.gHZBMip3, &hzbParams.gHZBMip4,  &hzbParams.gHZBMip5,
                                                &hzbParams.gHZBMip6, &hzbParams.gHZBMip7,  &hzbParams.gHZBMip8,
                                                &hzbParams.gHZBMip9, &hzbParams.gHZBMip10, &hzbParams.gHZBMip11,
                                                &hzbParams.gHZBMip12 };
    for (gp::UInt32 mip = 0u; mip < hzbMipCount; ++mip)
    {
        *mipSlots[mip] = builder.createUAV(hzb, makeTexture2DMipUAVDesc(mip));
    }
    // Bind distinct 1x1 dummy slices to unused trailing shader mip slots so every UAV slot has a unique
    // subresource (no UAV aliasing in ValidationRHI, valid VkImageView in every Vulkan descriptor slot).
    for (gp::UInt32 mip = hzbMipCount; mip < kMaxHzbMipCount; ++mip)
    {
        const gp::rhi::view::ViewDesc dummySliceDesc = gp::rhi::view::ViewDesc::createTextureUAV()
                                                           .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
                                                           .setMipLevel(0u)
                                                           .setArrayRange(static_cast<gp::UInt16>(mip), 1u)
                                                           .asViewDesc();
        *mipSlots[mip] = builder.createUAV(hzbDummyMips, dummySliceDesc);
    }
    hzbParams.gSpdCounter =
        builder.createUAV(spdCounter, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), 1u));
    const gp::rdg::RDGComputeShader hzbShader{
        passResources.shaders, passResources.pipelines, settings.shaders.buildHzbCS, renderer.m_buildHzbPipeline
    };
    const gp::rdg::RDGGroupCount hzbGroups =
        (viewData.view != nullptr)
            ? gp::rdg::RDGGroupCount{ hzbParams.globals.spdParams[2], hzbParams.globals.spdParams[3], 1u }
            : gp::rdg::RDGGroupCount{ 0u, 1u, 1u };
    static_cast<void>(
        gp::rdg::addComputePass(builder, passName, hzbParams, hzbShader, hzbGroups, RDGPassFlags::AsyncCompute)
    );
    return hzb;
}

void DeferredRenderer::addHZBPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    GP_RDG_EVENT_SCOPE(builder, "HZB");
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const RDGTextureHandle sceneDepth = builder.getBlackboard().get<SceneTextures>().sceneDepth;
    static_cast<void>(addBuildHzbPass(builder, renderer, sceneDepth, "BuildHZB", "HZB", &renderer.m_pendingHzbHistory));
}

}   // namespace gp::renderer
