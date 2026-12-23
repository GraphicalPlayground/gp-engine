// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file ShadowPasses.cpp
/// @brief Shadow stage: four directional cascaded shadow maps, each an independent indirect depth-only raster view.
/// @details The cascade matrices are computed during frame setup (`computeShadowCascades()` in
///          `shadows/ShadowCascades.hpp`), not here: GPU culling runs before this stage and already needs them to
///          build each cascade's indirect draw list.

#include "builder/RDGBuilder.hpp"
#include "core/ClearValueBinding.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shadows/vsm/VsmCache.hpp"
#include "shadows/vsm/VsmClipmap.hpp"
#include "shadows/vsm/VsmPageMarking.hpp"
#include "shadows/vsm/VsmPagePool.hpp"
#include "shadows/vsm/VsmPageRaster.hpp"
#include "templates/NumericLimits.hpp"
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterDagViews.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Pass names for the four directional shadow cascades.
constexpr const char* kShadowCascadeNames[DeferredRenderer::kShadowCascadeCount] = {
    "ShadowCascade0", "ShadowCascade1", "ShadowCascade2", "ShadowCascade3"
};

/// @brief `$Globals` of `VsmPageCommit.hlsl` (16 bytes).
struct alignas(16) VsmPageCommitGlobals
{
    gp::UInt32 commitParams[4]{};   ///< `x`: physicalPageIndex, `y`: atlasPagesX, `z`: sliceIndex, `w`: 0.
};

static_assert(sizeof(VsmPageCommitGlobals) == 16u, "VsmPageCommitGlobals must be 16 bytes.");

GP_BEGIN_SHADER_PARAMS(VsmPageCommitParams)
GP_CONSTANTS(VsmPageCommitGlobals, globals)
GP_TEXTURE(gPageDepth)
GP_UAV_TEXTURE(gPhysicalPagePool)
GP_END_SHADER_PARAMS()

/// @brief Projects a 3x3 clipmap page neighborhood around `cameraPos` across directional clipmaps `0 ..
/// clipmapCount-1`.
void collectCameraClipmapPages(
    const VsmPhysicalPagePool& pool,
    const math::Vector3F& cameraPos,
    const gp::UInt32 clipmapCount,
    gp::Vector<VsmPageCoord>& outCoords
) noexcept
{
    outCoords.clear();
    const gp::ConstVectorView<VsmProjectionData> projections = pool.getProjections();
    const gp::UInt32 count = gp::math::min(clipmapCount, static_cast<gp::UInt32>(projections.size()));
    for (gp::UInt32 level = 0u; level < count; ++level)
    {
        const VsmProjectionData& proj = projections[level];
        // Column-major viewProj multiplication of cameraPos (w = 1).
        const gp::Float32* const m = proj.viewProj;
        const gp::Float32 cx = m[0] * cameraPos.x + m[4] * cameraPos.y + m[8] * cameraPos.z + m[12];
        const gp::Float32 cy = m[1] * cameraPos.x + m[5] * cameraPos.y + m[9] * cameraPos.z + m[13];
        const gp::Float32 cw = m[3] * cameraPos.x + m[7] * cameraPos.y + m[11] * cameraPos.z + m[15];
        const gp::Float32 invW = (gp::math::abs(cw) > 1.0e-6f) ? (1.0f / cw) : 1.0f;
        const gp::Float32 uvX = (cx * invW) * 0.5f + 0.5f;
        const gp::Float32 uvY = 0.5f - (cy * invW) * 0.5f;
        const gp::Int32 centerX = gp::math::clamp(
            static_cast<gp::Int32>(uvX * static_cast<gp::Float32>(kVsmPageTableDim)),
            0,
            static_cast<gp::Int32>(kVsmPageTableDim) - 1
        );
        const gp::Int32 centerY = gp::math::clamp(
            static_cast<gp::Int32>(uvY * static_cast<gp::Float32>(kVsmPageTableDim)),
            0,
            static_cast<gp::Int32>(kVsmPageTableDim) - 1
        );
        for (gp::Int32 dy = -1; dy <= 1; ++dy)
        {
            const gp::Int32 py = centerY + dy;
            if (py < 0 || py >= static_cast<gp::Int32>(kVsmPageTableDim))
            {
                continue;
            }
            for (gp::Int32 dx = -1; dx <= 1; ++dx)
            {
                const gp::Int32 px = centerX + dx;
                if (px < 0 || px >= static_cast<gp::Int32>(kVsmPageTableDim))
                {
                    continue;
                }
                VsmPageCoord coord{};
                coord.vsmId = level;
                coord.pageX = static_cast<gp::UInt16>(px);
                coord.pageY = static_cast<gp::UInt16>(py);
                outCoords.pushBack(coord);
            }
        }
    }
}

}   // namespace

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addShadowPasses(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    GP_RDG_EVENT_SCOPE(builder, "Shadows");
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView* const shadedView = viewData.view;
    const math::Matrix4x4F(&cascadeVP)[kShadowCascadeCount] = viewData.cascadeViewProj;
    const gp::UInt32 shadowMapSize = viewData.shadowMapSize;
    const CullingData& culling = builder.getBlackboard().get<CullingData>();
    const RDGBufferHandle indirectDrawArgs = culling.indirectDrawArgs;
    const RDGBufferHandle indirectDrawCounts = culling.indirectDrawCounts;

    ShadowData& shadows = builder.getBlackboard().create<ShadowData>();
    shadows.mapSize = shadowMapSize;

    // P4.1: Virtual Shadow Maps physical page pool (`Texture2DArray` with dynamic + static slices) behind
    // `r.Shadow.Virtual.Enable`. CSM remains the active default shadow path until P4.4-P4.6 complete VSM raster &
    // projection.
    VsmFrameData& vsmFrame = builder.getBlackboard().create<VsmFrameData>();
    if (viewData.useVirtualShadowMaps)
    {
        const bool needsRecreate =
            !renderer.m_vsmPagePool || !renderer.m_vsmPagePool->isValid() ||
            (renderer.m_vsmPagePool->getStats().maxPhysicalPages != viewData.vsmMaxPhysicalPages);
        if (needsRecreate)
        {
            if (renderer.m_vsmPagePool)
            {
                renderer.m_vsmPagePool->releaseGpuResources();
            }
            VsmPoolDesc poolDesc{};
            poolDesc.maxVirtualMaps = kVsmDefaultMaxVirtualMaps;
            poolDesc.maxPhysicalPages = viewData.vsmMaxPhysicalPages;
            poolDesc.enableStaticCache = true;
            poolDesc.allocateGpuBuffers = true;
            renderer.m_vsmPagePool = gp::makeUnique<VsmPhysicalPagePool>(poolDesc);
            for (VsmClipmapLevelState& state: renderer.m_vsmClipmapStates)
            {
                state = VsmClipmapLevelState{};
            }
        }

        if (renderer.m_vsmPagePool && renderer.m_vsmPagePool->isValid())
        {
            renderer.m_vsmPagePool->beginFrame(builder.getFrameIndex());
            if (shadedView != nullptr)
            {
                const math::Vector3F sunDir{ shadedView->sunDirection[0],
                                             shadedView->sunDirection[1],
                                             shadedView->sunDirection[2] };
                const math::Vector3F camPos{ shadedView->cameraPosition[0],
                                             shadedView->cameraPosition[1],
                                             shadedView->cameraPosition[2] };
                const Float32 baseHalfExtent = getVsmBaseHalfExtent(settings.shadowMaxDistance);
                static_cast<void>(updateVsmSceneLights(
                    *renderer.m_vsmPagePool,
                    sunDir,
                    camPos,
                    baseHalfExtent,
                    kVsmClipmapCount,
                    renderer.m_vsmClipmapStates,
                    shadedView->analyticLights
                ));
            }
            if (renderer.m_gpuScene)
            {
                static_cast<void>(invalidateVsmCacheFromGpuScene(*renderer.m_vsmPagePool, *renderer.m_gpuScene));
            }
            if (renderer.m_vsmMarkStatsReadback.isValid())
            {
                while (renderer.m_vsmMarkStatsReadback.tryRead(builder.getFrameIndex(), renderer.m_lastVsmMarkFeedback))
                {
                }
            }

            gp::Vector<VsmPageCoord> requestedPages{};
            const gp::UInt32 feedbackPageCount =
                gp::math::min(renderer.m_lastVsmMarkFeedback.stats.uniquePagesMarked, kVsmMaxFeedbackPages);
            if (feedbackPageCount > 0u)
            {
                // shortcut: every block draws the whole caster list, so few fit in a frame; raise this once blocks cull
                // their own casters.
                constexpr gp::UInt32 kMaxNewVsmBlocksPerFrame = 12u;
                // Frames until a bias change shows in the feedback.
                constexpr gp::UInt64 kLevelBiasHoldFrames = 8u;
                if (builder.getFrameIndex() >= renderer.m_vsmLevelBiasHoldFrame)
                {
                    const gp::UInt32 levelBias = updateVsmLevelBias(
                        renderer.m_vsmLevelBias,
                        renderer.m_lastVsmMarkFeedback.stats.uniquePagesMarked,
                        viewData.vsmMaxPhysicalPages
                    );
                    if (levelBias != renderer.m_vsmLevelBias)
                    {
                        renderer.m_vsmLevelBias = levelBias;
                        renderer.m_vsmLevelBiasHoldFrame = builder.getFrameIndex() + kLevelBiasHoldFrames;
                    }
                }
                selectVsmPagesForFrame(
                    *renderer.m_vsmPagePool,
                    gp::ConstVectorView<gp::UInt32>(renderer.m_lastVsmMarkFeedback.packedPages, feedbackPageCount),
                    kVsmClipmapCount,
                    kMaxNewVsmBlocksPerFrame,
                    requestedPages
                );
            }
            else if (shadedView != nullptr)
            {
                const math::Vector3F camPos{ shadedView->cameraPosition[0],
                                             shadedView->cameraPosition[1],
                                             shadedView->cameraPosition[2] };
                collectCameraClipmapPages(*renderer.m_vsmPagePool, camPos, kVsmClipmapCount, requestedPages);
            }
            if (!requestedPages.isEmpty())
            {
                renderer.m_vsmPagePool->processRequestedPages(
                    gp::ConstVectorView<VsmPageCoord>(requestedPages.data(), requestedPages.size())
                );
            }
            // Capture dirty pages before committing so we rasterize only newly allocated / invalidated pages.
            gp::Vector<VsmDirtyPageRecord> dirtyPages{};
            const gp::ConstVectorView<VsmDirtyPageRecord> poolDirty = renderer.m_vsmPagePool->getDirtyPages();
            dirtyPages.reserve(poolDirty.size());
            for (const VsmDirtyPageRecord& rec: poolDirty)
            {
                dirtyPages.pushBack(rec);
            }
            // Pages of one block follow each other, so each block is drawn once.
            dirtyPages.sort(
                [](const VsmDirtyPageRecord& a, const VsmDirtyPageRecord& b) -> bool
            {
                return getVsmPageBlockKey(a.vsmId, a.pageX, a.pageY) < getVsmPageBlockKey(b.vsmId, b.pageX, b.pageY);
            }
            );
            renderer.m_vsmPagePool->commitDirtyPagesRendered();
            static_cast<void>(renderer.m_vsmPagePool->syncPageTableToGpu());

            vsmFrame = renderer.m_vsmPagePool->importIntoGraph(builder);
            renderer.m_vsmPoolStats = renderer.m_vsmPagePool->getStats();
            renderer.m_vsmPoolStats.markedPagesThisFrame = renderer.m_lastVsmMarkFeedback.stats.uniquePagesMarked;
            renderer.m_vsmPoolStats.isEnabled = vsmFrame.isEnabled;

            // P4.4: Rasterize dirty physical pages into `VSM.PhysicalPagePool` (0 passes when cache hits 100%).
            if (!dirtyPages.isEmpty() && vsmFrame.isEnabled && vsmFrame.physicalPagePool.isValid() &&
                shadedView != nullptr && renderer.m_vsmPageCommitPipeline.isValid() &&
                settings.shaders.vsmPageCommitCS.isValid())
            {
                const bool useClusterDagShadowsVsm = culling.useClusterDagShadows;
                const RDGBufferHandle vsmArgs =
                    useClusterDagShadowsVsm ? culling.clusterIndirectArgs : indirectDrawArgs;
                const RDGBufferHandle vsmCounts =
                    useClusterDagShadowsVsm ? culling.clusterIndirectCounts : indirectDrawCounts;
                const SceneGeometryViews vsmSceneViews =
                    createSceneGeometryViews(builder, culling, renderer.m_materialSampler.get());
                const gp::ConstVectorView<VsmProjectionData> projections = renderer.m_vsmPagePool->getProjections();

                constexpr gp::UInt32 kBlockSize = kVsmPageBlockDim * kVsmPageSize;
                const gp::rhi::resource::TextureDesc pageDepthDesc =
                    TextureCreateDesc::create2D(
                        "VsmDirtyPageDepth",
                        static_cast<gp::Int32>(kBlockSize),
                        static_cast<gp::Int32>(kBlockSize),
                        gp::rhi::PixelFormat::D32_Float
                    )
                        .setFlags(TextureCreateFlags::DepthStencilTargetable | TextureCreateFlags::ShaderResource)
                        .setClearValue(gp::rhi::resource::ClearValueBinding::kDepthFar);
                const RDGTextureHandle pageDepthTex = builder.createTexture("VsmDirtyPageDepth", pageDepthDesc);

                const gp::rhi::view::ViewDesc poolUavDesc =
                    gp::rhi::view::ViewDesc::createTextureUAV()
                        .setDimension(gp::rhi::resource::TextureDimension::Texture2DArray)
                        .setMipLevel(0u)
                        .setArrayRange(0u, static_cast<gp::UInt16>(vsmFrame.arraySliceCount))
                        .asViewDesc();
                const RDGUAVHandle poolUav = builder.createUAV(vsmFrame.physicalPagePool, poolUavDesc);
                const gp::UInt32 targetSlice =
                    (vsmFrame.arraySliceCount > 1u) ? kVsmPhysicalSliceStatic : kVsmPhysicalSliceDynamic;

                gp::UInt32 vsmPagesSkippedBySpatialHash = 0u;
                gp::UInt32 drawnBlock = NumericLimits<gp::UInt32>::max();
                for (const VsmDirtyPageRecord& dirty: dirtyPages)
                {
                    if (dirty.vsmId >= static_cast<gp::UInt32>(projections.size()))
                    {
                        continue;
                    }
                    const gp::UInt32 block = getVsmPageBlockKey(dirty.vsmId, dirty.pageX, dirty.pageY);
                    if (block != drawnBlock)
                    {
                        drawnBlock = block;
                        const math::Matrix4x4F blockViewProj =
                            makeVsmPageBlockViewProjection(projections[dirty.vsmId], dirty.pageX, dirty.pageY);
                        // A block without casters is still cleared: its slots hold the shadows of their last owners.
                        bool hasCasters = true;
                        if (renderer.m_sceneCullingExtension.isEnabled())
                        {
                            const SpatialHashCullingVolume blockVolume = SpatialHashCullingVolume::fromViewProjection(
                                blockViewProj, dirty.vsmId, dirty.physicalPageIndex
                            );
                            if (!renderer.m_sceneCullingExtension.getGrid().hasAnyIntersection(blockVolume))
                            {
                                ++vsmPagesSkippedBySpatialHash;
                                hasCasters = false;
                            }
                        }
                        // The last cascade's list is culled against the coarsest clipmap level (`shadowCullViewProj`).
                        const gp::UInt32 cascadeIdx = kShadowCascadeCount - 1u;
                        GeometryPassData pagePassData{};
                        pagePassData.resources = passResources;
                        pagePassData.view = hasCasters ? shadedView : nullptr;
                        pagePassData.viewProjection = blockViewProj;
                        pagePassData.pipeline =
                            useClusterDagShadowsVsm ? renderer.m_clusterShadowPipeline : renderer.m_shadowPipeline;
                        pagePassData.vertexShader = useClusterDagShadowsVsm ? settings.shaders.clusterGeometryVS
                                                                            : settings.shaders.depthPrePassVS;
                        pagePassData.pixelShader = settings.shaders.depthPrePassPS;
                        pagePassData.indirectArgs = vsmArgs;
                        pagePassData.indirectCounts = vsmCounts;
                        pagePassData.viewSlot = 1u + cascadeIdx;
                        pagePassData.countSlot =
                            useClusterDagShadowsVsm ? getClusterDagViewCountSlot(1u + cascadeIdx) : (1u + cascadeIdx);
                        pagePassData.indirectViewStride =
                            useClusterDagShadowsVsm ? culling.maxVisibleClusters : culling.indirectViewStride;
                        pagePassData.width = kBlockSize;
                        pagePassData.height = kBlockSize;
                        pagePassData.useClusterPath = useClusterDagShadowsVsm;
                        pagePassData.geometry = vsmSceneViews;
                        if (useClusterDagShadowsVsm)
                        {
                            createClusterGeometryViews(builder, culling, vsmArgs, false, pagePassData.geometry);
                        }

                        static_cast<void>(builder.addPass<GeometryPassData>(
                            "VsmPageRaster",
                            RDGPassFlags::Raster,
                            [pageDepthTex, vsmArgs, vsmCounts, &pagePassData](
                                RDGPassBuilder& passBuilder, GeometryPassData& passData
                            ) -> void
                        {
                            static_cast<void>(passBuilder.useIndirectArgsBuffer(vsmArgs));
                            static_cast<void>(passBuilder.useIndirectArgsBuffer(vsmCounts));
                            static_cast<void>(passBuilder.writeDepthStencil(
                                pageDepthTex,
                                RenderTargetLoadAction::Clear,
                                RenderTargetStoreAction::Store,
                                RenderTargetLoadAction::NoAction,
                                RenderTargetStoreAction::NoAction,
                                gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
                            ));
                            passData = pagePassData;
                            declareSceneGeometry(passBuilder, passData);
                        },
                            [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
                        {
                            if (passData.view != nullptr)
                            {
                                drawSceneGeometry(ctx, passData);
                            }
                        }
                        ));
                    }

                    VsmPageCommitParams commitParams{};
                    commitParams.globals.commitParams[0] = dirty.physicalPageIndex;
                    commitParams.globals.commitParams[1] = vsmFrame.atlasPagesX;
                    commitParams.globals.commitParams[2] = targetSlice;
                    commitParams.globals.commitParams[3] = ((dirty.pageX % kVsmPageBlockDim) * kVsmPageSize) |
                                                           (((dirty.pageY % kVsmPageBlockDim) * kVsmPageSize) << 16u);
                    commitParams.gPageDepth = pageDepthTex;
                    commitParams.gPhysicalPagePool = poolUav;
                    static_cast<void>(gp::rdg::addComputePass(
                        builder,
                        "VsmPageCommit",
                        commitParams,
                        gp::rdg::RDGComputeShader{ passResources.shaders,
                                                   passResources.pipelines,
                                                   settings.shaders.vsmPageCommitCS,
                                                   renderer.m_vsmPageCommitPipeline },
                        gp::rdg::RDGGroupCount{ getGroupCount(kVsmPageSize, 8u), getGroupCount(kVsmPageSize, 8u), 1u }
                    ));
                }
                if (vsmPagesSkippedBySpatialHash > 0u)
                {
                    renderer.m_sceneCullingExtension.recordQueryStats(0u, 0u, vsmPagesSkippedBySpatialHash);
                }
            }
        }
        else
        {
            renderer.m_vsmPoolStats = VsmPoolStats{};
            renderer.m_vsmPoolStats.isEnabled = false;
        }
    }
    else
    {
        renderer.m_vsmPoolStats = renderer.m_vsmPagePool ? renderer.m_vsmPagePool->getStats() : VsmPoolStats{};
        renderer.m_vsmPoolStats.isEnabled = false;
    }

    RDGTextureHandle(&shadowCascades)[kShadowCascadeCount] = shadows.cascades;
    for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
    {
        const gp::rhi::resource::TextureDesc cascadeDesc =
            TextureCreateDesc::create2D(
                kShadowCascadeNames[c],
                static_cast<gp::Int32>(shadowMapSize),
                static_cast<gp::Int32>(shadowMapSize),
                gp::rhi::PixelFormat::D32_Float
            )
                .setFlags(TextureCreateFlags::DepthStencilTargetable | TextureCreateFlags::ShaderResource)
                .setClearValue(gp::rhi::resource::ClearValueBinding::kDepthFar);
        shadowCascades[c] = builder.createTexture(kShadowCascadeNames[c], cascadeDesc);
    }

    // Wave 1: 4 directional shadow cascades (multi-view, indirect).
    // NG-502: with cluster DAG shadows, cascade `c` is view `1 + c` of the main traversal (`ClusterDagPasses.cpp`):
    // its clusters share the visible list, and its draws are slice `1 + c` of the cluster draw args.
    const bool useClusterDagShadows = culling.useClusterDagShadows;

    // Every cascade binds the same scene views; only the cluster views differ per cascade.
    const SceneGeometryViews sceneViews = createSceneGeometryViews(builder, culling, renderer.m_materialSampler.get());
    for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
    {
        const RDGBufferHandle cascadeArgs = useClusterDagShadows ? culling.clusterIndirectArgs : indirectDrawArgs;
        const RDGBufferHandle cascadeCounts = useClusterDagShadows ? culling.clusterIndirectCounts : indirectDrawCounts;

        GeometryPassData shadowData{};
        shadowData.resources = passResources;
        shadowData.view = shadedView;
        shadowData.viewProjection = cascadeVP[c];
        shadowData.pipeline = useClusterDagShadows ? renderer.m_clusterShadowPipeline : renderer.m_shadowPipeline;
        shadowData.vertexShader =
            useClusterDagShadows ? settings.shaders.clusterGeometryVS : settings.shaders.depthPrePassVS;
        shadowData.pixelShader = settings.shaders.depthPrePassPS;
        shadowData.indirectArgs = cascadeArgs;
        shadowData.indirectCounts = cascadeCounts;
        shadowData.viewSlot = 1u + c;
        shadowData.countSlot = useClusterDagShadows ? getClusterDagViewCountSlot(1u + c) : (1u + c);
        shadowData.indirectViewStride = useClusterDagShadows ? culling.maxVisibleClusters : culling.indirectViewStride;
        shadowData.width = shadowMapSize;
        shadowData.height = shadowMapSize;
        shadowData.useClusterPath = useClusterDagShadows;
        shadowData.geometry = sceneViews;
        if (useClusterDagShadows)
        {
            createClusterGeometryViews(builder, culling, cascadeArgs, false, shadowData.geometry);
        }

        const RDGTextureHandle cascadeTarget = shadowCascades[c];
        static_cast<void>(builder.addPass<GeometryPassData>(
            kShadowCascadeNames[c],
            RDGPassFlags::Raster,
            [cascadeTarget, cascadeArgs, cascadeCounts, &shadowData](
                RDGPassBuilder& passBuilder, GeometryPassData& passData
            ) -> void
        {
            static_cast<void>(passBuilder.useIndirectArgsBuffer(cascadeArgs));
            static_cast<void>(passBuilder.useIndirectArgsBuffer(cascadeCounts));
            static_cast<void>(passBuilder.writeDepthStencil(
                cascadeTarget,
                RenderTargetLoadAction::Clear,
                RenderTargetStoreAction::Store,
                RenderTargetLoadAction::NoAction,
                RenderTargetStoreAction::NoAction,
                gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
            ));
            passData = shadowData;
            declareSceneGeometry(passBuilder, passData);
        },
            [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
        {
            if (passData.view != nullptr)
            {
                drawSceneGeometry(ctx, passData);
            }
        }
        ));
    }
}

}   // namespace gp::renderer
