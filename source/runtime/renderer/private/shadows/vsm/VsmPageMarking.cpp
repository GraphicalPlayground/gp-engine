// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file VsmPageMarking.cpp
/// @brief Virtual Shadow Map screen-space page marking RDG passes (`VsmMarkPages.hlsl`) and parameter builders.

#include "shadows/vsm/VsmPageMarking.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"   // IWYU pragma: keep
#include "dispatch/RDGComputePass.hpp"
#include "memory/Memory.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shadows/vsm/VsmPageMarkingInternal.hpp"
#include "shadows/vsm/VsmPagePool.hpp"
#include "transfer/RDGClearPasses.hpp"

namespace gp::renderer
{

VsmMarkPagesParams makeVsmMarkPagesParams(
    const math::Matrix4x4F& invViewProj,
    const Float32 cameraPosition[3],
    const Float32 baseClipmapHalfExtent,
    const UInt32 depthWidth,
    const UInt32 depthHeight,
    const UInt32 clipmapCount,
    const UInt32 totalVsmCount
) noexcept
{
    VsmMarkPagesParams params{};
    rendercore::toGpuColumnMajor(invViewProj, params.invViewProj);
    params.cameraPos[0] = cameraPosition[0];
    params.cameraPos[1] = cameraPosition[1];
    params.cameraPos[2] = cameraPosition[2];
    params.cameraPos[3] = gp::math::max(baseClipmapHalfExtent, 0.5f);
    params.markParams[0] = depthWidth;
    params.markParams[1] = depthHeight;
    params.markParams[2] = gp::math::min(clipmapCount, kVsmMaxClipmapLevels);
    params.markParams[3] = totalVsmCount;
    return params;
}

void selectVsmPagesForFrame(
    const VsmPhysicalPagePool& pool,
    const gp::ConstVectorView<UInt32> markedPages,
    const UInt32 clipmapCount,
    const UInt32 maxNewBlocks,
    gp::Vector<VsmPageCoord>& outPages
) noexcept
{
    constexpr UInt32 kAllocated = static_cast<UInt32>(VsmPageFlags::Allocated);
    constexpr UInt32 kDirtyDynamic = static_cast<UInt32>(VsmPageFlags::DirtyDynamic);
    const USize poolCapacity = pool.getStats().maxPhysicalPages;

    outPages.clear();
    outPages.reserve(poolCapacity);
    gp::Vector<VsmPageCoord> waiting{};
    waiting.reserve(markedPages.size());
    for (USize i = 0u; i < markedPages.size(); ++i)
    {
        const UInt32 packed = markedPages[i];
        if (!isVsmMarkedPageVisValid(packed))
        {
            continue;
        }
        VsmPageCoord coord{};
        coord.vsmId = unpackVsmMarkedPageVsmId(packed);
        coord.pageX = static_cast<UInt16>(unpackVsmMarkedPageX(packed));
        coord.pageY = static_cast<UInt16>(unpackVsmMarkedPageY(packed));
        const UInt32 entry = pool.getPageTableEntry(coord.vsmId, coord.pageX, coord.pageY);
        const bool isReady =
            isVsmPageCleanCached(entry) || ((entry & (kAllocated | kDirtyDynamic)) == (kAllocated | kDirtyDynamic));
        if (!isReady)
        {
            waiting.pushBack(coord);
        }
        else if (outPages.size() < poolCapacity)
        {
            outPages.pushBack(coord);
        }
    }

    gp::Vector<UInt32> newBlocks{};
    newBlocks.reserve(maxNewBlocks);
    for (UInt32 level = clipmapCount; level > 0u; --level)
    {
        for (const VsmPageCoord& coord: waiting)
        {
            if (coord.vsmId != level - 1u)
            {
                continue;
            }
            if (outPages.size() >= poolCapacity)
            {
                return;
            }
            const UInt32 block = getVsmPageBlockKey(coord.vsmId, coord.pageX, coord.pageY);
            bool isChosen = false;
            for (const UInt32 chosen: newBlocks)
            {
                isChosen = isChosen || (chosen == block);
            }
            if (!isChosen && newBlocks.size() < maxNewBlocks)
            {
                newBlocks.pushBack(block);
                isChosen = true;
            }
            if (isChosen)
            {
                outPages.pushBack(coord);
            }
        }
    }
}

namespace deferred
{

namespace
{

/// @brief Shader parameters of `VsmMarkPages.hlsl:clearRequestedCS`.
GP_BEGIN_SHADER_PARAMS(VsmClearRequestedShaderParams)
GP_CONSTANTS(VsmClearRequestedParams, globals)
GP_UAV_BUFFER(gVsmPageTable)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `VsmMarkPages.hlsl:mainCS`.
GP_BEGIN_SHADER_PARAMS(VsmMarkPagesShaderParams)
GP_CONSTANTS(VsmMarkPagesParams, globals)
GP_SRV_TEXTURE(gSceneDepth)
GP_SRV_BUFFER(gVsmProjections)
GP_UAV_BUFFER(gVsmPageTable)
GP_UAV_TEXTURE(gOutMarkedPageVis)
GP_UAV_BUFFER(gOutMarkStats)
GP_END_SHADER_PARAMS()

/// @brief Pass payload for uploading the active VSM projection array on the copy queue.
struct VsmUploadProjectionsData
{
    RDGBufferHandle projectionsBuffer{};
    gp::Array<VsmProjectionData, kVsmDefaultMaxVirtualMaps> projections{};
    gp::UInt32 count{ 0u };
};

}   // namespace

void addVsmPageMarkingPasses(
    gp::rdg::RDGBuilder& builder,
    const PipelineHandle clearPipeline,
    const PipelineHandle markPipeline,
    const DeferredViewData& viewData,
    const VsmPhysicalPagePool& pool,
    const RDGTextureHandle sceneDepth,
    const gp::UInt32 levelBias,
    VsmFrameData& vsmFrame,
    gp::rdg::RDGReadbackRing<VsmMarkFeedback>& statsReadback
) noexcept
{
    if (!vsmFrame.isEnabled || !vsmFrame.pageTable.isValid() || !sceneDepth.isValid() || !clearPipeline.isValid() ||
        !markPipeline.isValid() || viewData.view == nullptr || viewData.resources.shaders == nullptr ||
        viewData.resources.pipelines == nullptr)
    {
        return;
    }

    const gp::ConstVectorView<VsmProjectionData> poolProjections = pool.getProjections();
    const gp::UInt32 activeMapCount =
        gp::math::min(vsmFrame.activeVirtualMapCount, static_cast<gp::UInt32>(poolProjections.size()));
    const gp::UInt32 uploadCount = gp::math::min(activeMapCount, kVsmDefaultMaxVirtualMaps);
    if (uploadCount == 0u)
    {
        return;
    }

    const gp::UInt32 width = gp::math::max(viewData.width, 1u);
    const gp::UInt32 height = gp::math::max(viewData.height, 1u);
    const gp::UInt32 totalPageEntries = uploadCount * kVsmPagesPerMap;
    const gp::UInt32 maxPageEntries = pool.getStats().maxVirtualMaps * kVsmPagesPerMap;

    // 1. Upload active VSM projections for this frame.
    const RDGBufferHandle projectionsBuf = builder.createBuffer(
        "VSM.Projections",
        gp::rhi::resource::BufferCreateDesc::createStructured(
            "VSM.Projections",
            uploadCount * static_cast<gp::UInt32>(sizeof(VsmProjectionData)),
            static_cast<gp::UInt32>(sizeof(VsmProjectionData))
        )
            .setUsage(kStructuredRW)
    );

    static_cast<void>(builder.addPass<VsmUploadProjectionsData>(
        "VsmUploadProjections",
        RDGPassFlags::Copy,
        [projectionsBuf, poolProjections, uploadCount](RDGPassBuilder& passBuilder, VsmUploadProjectionsData& passData)
            -> void
    {
        static_cast<void>(passBuilder.writeBuffer(projectionsBuf, ResourceAccess::CopyDest));
        passData.projectionsBuffer = projectionsBuf;
        passData.count = uploadCount;
        for (gp::UInt32 i = 0u; i < uploadCount; ++i)
        {
            passData.projections[i] = poolProjections[i];
        }
    },
        [](const RDGPassExecutionContext& ctx, const VsmUploadProjectionsData& passData) -> void
    {
        gp::rhi::resource::Buffer* const buf = ctx.resources.getBuffer(passData.projectionsBuffer);
        if (buf == nullptr || passData.count == 0u)
        {
            return;
        }
        const gp::UInt32 byteSize = passData.count * static_cast<gp::UInt32>(sizeof(VsmProjectionData));
        // The buffer shares heap memory with other transients: only the pass's own list orders the write after them.
        void* const mapped = ctx.cmdList.lockBuffer(buf, 0u, byteSize, gp::rhi::resource::ResourceLockMode::WriteOnly);
        if (mapped != nullptr)
        {
            gp::memory::copyMemory(mapped, passData.projections.data(), byteSize);
            ctx.cmdList.unlockBuffer(buf);
        }
    }
    ));

    // 2. Clear per-frame `Requested` bits on the GPU page table.
    VsmClearRequestedShaderParams clearParams{};
    clearParams.globals.pageEntryCount = totalPageEntries;
    clearParams.gVsmPageTable =
        builder.createUAV(vsmFrame.pageTable, makeStructuredBufferUAVDesc(sizeof(gp::UInt32), maxPageEntries));
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "VsmClearRequested",
        clearParams,
        gp::rdg::RDGComputeShader{ viewData.resources.shaders,
                                   viewData.resources.pipelines,
                                   viewData.settings.shaders.vsmClearRequestedCS,
                                   clearPipeline },
        gp::rdg::RDGGroupCount{ getGroupCount(totalPageEntries, 64u), 1u, 1u }
    ));

    // 3. Allocate per-pixel visualization texture and atomic mark-stats buffer.
    const RDGTextureHandle markedPagesVis = builder.createTexture(
        "VsmMarkedPages",
        TextureCreateDesc::create2D(
            "VsmMarkedPages",
            static_cast<gp::Int32>(width),
            static_cast<gp::Int32>(height),
            gp::rhi::PixelFormat::R32_UInt
        )
            .setFlags(kStorage)
    );

    const RDGBufferHandle markStatsBuf = builder.createBuffer(
        "VSM.MarkStats",
        gp::rhi::resource::BufferCreateDesc::createStructured(
            "VSM.MarkStats",
            static_cast<gp::UInt32>(sizeof(VsmMarkFeedback)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32))
        )
            .setUsage(kStructuredRW)
    );
    static_cast<void>(gp::rdg::addClearUavPass(builder, markStatsBuf, 0u));

    // 4. Mark needed virtual pages from SceneDepth / exported VisBuffer depth via screen-space derivatives.
    // Halving the extent the level choice assumes moves every pixel one level coarser.
    const gp::Float32 baseHalfExtent =
        getVsmBaseHalfExtent(viewData.settings.shadowMaxDistance) / static_cast<gp::Float32>(1u << levelBias);
    const gp::UInt32 clipmapCount = gp::math::min(uploadCount, DeferredRenderer::kVsmClipmapCount);

    VsmMarkPagesShaderParams markParams{};
    markParams.globals = makeVsmMarkPagesParams(
        viewData.invJitteredViewProj,
        viewData.view->cameraPosition,
        baseHalfExtent,
        width,
        height,
        clipmapCount,
        uploadCount
    );
    markParams.gSceneDepth = builder.createSRV(
        sceneDepth,
        gp::rhi::view::ViewDesc::createTextureSRV()
            .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
            .asViewDesc()
    );
    markParams.gVsmProjections =
        builder.createSRV(projectionsBuf, makeStructuredBufferSRVDesc(sizeof(VsmProjectionData), uploadCount));
    markParams.gVsmPageTable =
        builder.createUAV(vsmFrame.pageTable, makeStructuredBufferUAVDesc(sizeof(gp::UInt32), maxPageEntries));
    markParams.gOutMarkedPageVis = builder.createUAV(markedPagesVis, makeTexture2DUAVDesc());
    markParams.gOutMarkStats = builder.createUAV(
        markStatsBuf, makeStructuredBufferUAVDesc(sizeof(gp::UInt32), sizeof(VsmMarkFeedback) / sizeof(gp::UInt32))
    );

    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "VsmMarkPages",
        markParams,
        gp::rdg::RDGComputeShader{ viewData.resources.shaders,
                                   viewData.resources.pipelines,
                                   viewData.settings.shaders.vsmMarkPagesCS,
                                   markPipeline },
        gp::rdg::RDGGroupCount{ getGroupCount(width, 8u), getGroupCount(height, 8u), 1u }
    ));

    if (!statsReadback.isValid())
    {
        static_cast<void>(statsReadback.initialize(gp::Name("VsmMarkStatsReadback")));
    }
    if (statsReadback.isValid())
    {
        static_cast<void>(statsReadback.enqueue(builder, markStatsBuf));
    }

    vsmFrame.markedPagesVis = markedPagesVis;
    vsmFrame.markStats = markStatsBuf;
    vsmFrame.projections = projectionsBuf;
}

}   // namespace deferred

}   // namespace gp::renderer
