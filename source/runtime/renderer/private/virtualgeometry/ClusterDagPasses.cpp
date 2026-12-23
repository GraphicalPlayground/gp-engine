// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file ClusterDagPasses.cpp
/// @brief Cluster DAG culling policy of the deferred renderer: which views the traversal serves (the main camera in
///        Pass 1 and Pass 2, plus the shadow cascades), with which constants and buffers, plus the stats readback.
/// @details The traversal mechanics (queues, seed, level-batched dispatches) live in `ClusterDagTraversalPasses.cpp`;
///          this TU only decides what to traverse, through the single `addClusterDagCullPasses` entry.

#include "virtualgeometry/ClusterDagPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandTypes.hpp"         // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "execution/RDGHost.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "transfer/RDGCopyPasses.hpp"
#include "virtualgeometry/ClusterCullingPasses.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Packed GPU readback layout matching `ClusterDagLiveStats` (traverse counters, then HW and SW counts).
struct ClusterDagStatsReadbackPayload
{
    ClusterDagTraverseStats traverse{};
    gp::UInt32 hwClusters{ 0u };
    gp::UInt32 swClusters{ 0u };
};

static_assert(sizeof(ClusterDagStatsReadbackPayload) == sizeof(ClusterDagTraverseStats) + 2u * sizeof(gp::UInt32));

/// @brief Packs shadow cascade `cascadeIndex` as a DAG view.
/// @details Cascade LOD follows the live main camera with a relaxed pixel error on distant cascades, so shadows and
///          the main view select matching cuts; the frustum test runs against the cascade. No Hi-Z: shadow casters
///          hidden from the camera still cast.
/// @param[in] viewData Frame view contract.
/// @param[in] cascadeIndex Cascade in `[0, kShadowCascadeCount)`.
/// @return The cascade's view.
[[nodiscard]] rendercore::PackedView
    makeShadowCascadeView(const DeferredViewData& viewData, const gp::UInt32 cascadeIndex) noexcept
{
    const DeferredRendererSettings& settings = viewData.settings;
    CullingViewParams view{};
    view.viewProj = viewData.shadowCullViewProj[cascadeIndex];
    view.hzbViewProj = viewData.shadowCullViewProj[cascadeIndex];
    gp::memory::copyMemory(view.cameraPosition, viewData.view->cameraPosition, sizeof(view.cameraPosition));
    view.tanHalfFov = viewData.view->tanHalfFov;
    view.viewportWidth = viewData.shadowMapSize;
    view.viewportHeight = viewData.shadowMapSize;
    const ClusterCullFlags flags = (settings.enableGPUCulling && settings.enableClusterFrustumCull)
                                       ? ClusterCullFlags::Frustum
                                       : ClusterCullFlags::None;
    return makeClusterDagPackedView(
        view, flags, getClusterDagCascadeMaxPixelsPerEdge(settings.clusterDagMaxPixelsPerEdge, cascadeIndex), 0u
    );
}

}   // namespace

void addClusterDagCullPasses(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, const ClusterDagCullDesc& desc, const CullPass pass
) noexcept
{
    ClusterDagViewSet views{};
    views.count = desc.viewCount;
    views.buffer = addClusterDagViewsUploadPass(builder, desc.views, desc.viewCount);
    views.hzb = desc.hzb;

    const ClusterDagTraverseParams params = makeClusterDagTraverseParams(
        culling.maxDagQueueItems,
        culling.dagInstanceCount,
        desc.viewCount,
        culling.getVisibleClusterCapacity(),
        culling.maxVisibleClusters,
        pass
    );
    if (pass == CullPass::Pass1)
    {
        const bool isSeedCulled = culling.dagSeedMask.isValid();
        ClusterDagTraverseParams seedParams = params;
        if (isSeedCulled)
        {
            seedParams.queueLimits[1] = 0u;   // Seed no roots: `addClusterDagSeedCullPass` appends the survivors.
        }
        addClusterDagSeedPass(
            builder, "ClusterDagSeed", desc.shaders, desc.passResources, desc.shadedView, culling, seedParams
        );
        if (isSeedCulled)
        {
            addClusterDagSeedCullPass(
                builder, desc.shaders, desc.passResources, desc.shadedView, culling, desc.viewCount
            );
        }
    }
    addClusterDagTraversalPasses(
        builder,
        desc.shaders,
        desc.passResources,
        desc.shadedView,
        culling,
        views,
        params,
        (pass == CullPass::Pass1) ? ClusterDagNodeList::Instances : ClusterDagNodeList::OccludedNodes
    );
    if (pass == CullPass::Pass2)
    {
        addClusterDagRetestClustersPass(
            builder, desc.shaders, desc.passResources, desc.shadedView, culling, views, params
        );
    }
}

ClusterDagCullDesc makeMainClusterDagCullDesc(
    const DeferredViewData& viewData,
    const CullingData& culling,
    const CullingViewParams& view,
    const RDGTextureHandle hzb,
    const bool hasUsableHzb
) noexcept
{
    ClusterDagCullDesc desc{};
    desc.passResources = viewData.resources;
    desc.shadedView = viewData.view;
    desc.hzb = hzb;

    ClusterCullFlags flags = getMainClusterCullFlags(viewData, hasUsableHzb);
    if (culling.usePageStreaming)
    {
        flags |= ClusterCullFlags::PageStreaming;
    }
    desc.views[0] = makeClusterDagPackedView(
        view, flags, viewData.settings.clusterDagMaxPixelsPerEdge, rendercore::kPackedViewFlagSwRaster
    );
    desc.viewCount = 1u;
    if (culling.useClusterDagShadows && viewData.view != nullptr)
    {
        for (gp::UInt32 c = 0u; c < DeferredRenderer::kShadowCascadeCount; ++c)
        {
            desc.views[desc.viewCount++] = makeShadowCascadeView(viewData, c);
        }
    }
    return desc;
}

void addClusterDagStatsReadback(
    gp::rdg::RDGBuilder& builder, gp::rdg::RDGReadbackBufferRing& readback, const CullingData& culling
) noexcept
{
    if (!readback.isValid())
    {
        static_cast<void>(readback.initialize(
            "ClusterDagStatsReadback", static_cast<gp::UInt32>(sizeof(ClusterDagStatsReadbackPayload))
        ));
    }
    // Gather the scattered counters into one buffer, so the readback is a single copy.
    const RDGBufferHandle stats = builder.createBuffer(
        "ClusterDagStatsGather",
        gp::rhi::resource::BufferCreateDesc::create(
            "ClusterDagStatsGather",
            static_cast<gp::UInt32>(sizeof(ClusterDagStatsReadbackPayload)),
            0u,
            gp::rhi::resource::BufferUsageFlags::Static
        )
    );
    if (!readback.isValid() || !stats.isValid())
    {
        return;
    }
    constexpr gp::UInt64 kTraverseBytes = sizeof(ClusterDagTraverseStats);
    constexpr gp::UInt64 kCountBytes = sizeof(gp::UInt32);
    static_cast<void>(gp::rdg::addCopyBufferPass(builder, culling.clusterStats, 0u, stats, 0u, kTraverseBytes));
    static_cast<void>(
        gp::rdg::addCopyBufferPass(builder, culling.clusterIndirectCounts, 0u, stats, kTraverseBytes, kCountBytes)
    );
    static_cast<void>(gp::rdg::addCopyBufferPass(
        builder,
        culling.swIndirectArgs,
        kSwRasterArgsClusterCountIndex * kCountBytes,
        stats,
        kTraverseBytes + kCountBytes,
        kCountBytes
    ));
    static_cast<void>(readback.enqueue(builder, stats));
}

void readClusterDagStats(
    gp::rdg::RDGReadbackBufferRing& readback, const gp::UInt64 frameIndex, ClusterDagLiveStats& outStats
) noexcept
{
    ClusterDagStatsReadbackPayload payload{};
    if (!readback.tryRead(
            frameIndex, gp::VectorView<gp::UInt8>(reinterpret_cast<gp::UInt8*>(&payload), sizeof(payload))
        ))
    {
        return;
    }
    outStats.traverse = payload.traverse;
    outStats.hwClusters = payload.hwClusters;
    outStats.swClusters = payload.swClusters;
    outStats.isActive = true;
}

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

gp::rdg::PipelineHandle DeferredRenderer::findOrRegisterClusterDagPipeline(
    const gp::rdg::ShaderAssetHandle shader,
    const ClusterDagTraverseDomain& domain,
    gp::Array<gp::rdg::PipelineHandle, ClusterDagTraverseDomain::kSpecializationVariantCount>& table
) noexcept
{
    if (!shader.isValid() || m_host == nullptr)
    {
        return PipelineHandle{};
    }
    const gp::UInt32 specId = domain.toSpecializationId();
    if (!table[specId].isValid())
    {
        gp::rhi::shader::SpecializationContainer constants{};
        constants.reserve(ClusterDagTraverseDomain::kSpecializationCount);
        domain.collectSpecializationConstants(constants);
        gp::rdg::RuntimePSOCache& cache = m_host->getPSOCache();
        table[specId] = cache.registerComputePipeline(
            shader, gp::rhi::shader::SpecializationView(constants.data(), constants.size())
        );
        // Warm on the render thread (OS stack) so first-use resolution never invokes driver compilation on a 64 KiB
        // parallel-recording worker fiber.
        static_cast<void>(cache.resolveComputePipeline(table[specId]));
    }
    return table[specId];
}

ClusterDagTraversalShaders DeferredRenderer::getClusterDagTraversalShaders(
    const DeferredRendererSettings& settings, const ClusterDagTraverseDomain& domain
) noexcept
{
    ClusterDagTraversalShaders shaders{};
    shaders.seedPipeline = m_clusterDagSeedPipeline;
    shaders.seedCullPipeline = m_clusterDagSeedCullPipeline;
    shaders.traversePipeline =
        findOrRegisterClusterDagPipeline(settings.shaders.clusterDagTraverseCS, domain, m_clusterDagTraversePipelines);
    shaders.retestClustersPipeline = findOrRegisterClusterDagPipeline(
        settings.shaders.clusterDagRetestClustersCS, domain, m_clusterDagRetestClustersPipelines
    );
    shaders.seedShader = settings.shaders.clusterDagSeedCS;
    shaders.seedCullShader = settings.shaders.clusterDagSeedCullCS;
    shaders.traverseShader = settings.shaders.clusterDagTraverseCS;
    shaders.retestClustersShader = settings.shaders.clusterDagRetestClustersCS;
    shaders.pointClampSampler = m_clampPointSampler.get();
    return shaders;
}

}   // namespace gp::renderer
