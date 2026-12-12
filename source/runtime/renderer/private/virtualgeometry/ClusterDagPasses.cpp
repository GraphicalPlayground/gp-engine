// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file ClusterDagPasses.cpp
/// @brief Cluster DAG culling policy of the deferred renderer: which traversal runs for the main view (Pass 1 and
///        Pass 2) and each shadow cascade, with which constants and buffers, plus the stats readback.
/// @details The traversal mechanics (queues, seed, level-batched dispatches) live in `ClusterDagTraversalPasses.cpp`;
///          this TU only decides what to traverse, through the single `addClusterDagCullPasses` entry.

#include "virtualgeometry/ClusterDagPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "commands/CommandTypes.hpp"
#include "containers/views/VectorView.hpp"     // IWYU pragma: keep
#include "memory/Memory.hpp"
#include "transfer/RDGCopyPasses.hpp"
#include "virtualgeometry/ClusterCullingPasses.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"

namespace gp::renderer::deferred
{

namespace
{

constexpr gp::UInt32 kUintStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
constexpr gp::UInt32 kClusterIndirectStride = static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));

/// @brief Extra pixel error each farther shadow cascade tolerates (cascade `c` uses `1 + c * scale`).
constexpr gp::Float32 kShadowCascadeErrorScaleStep = 0.75f;

/// @brief Packed GPU readback layout matching `ClusterDagLiveStats` (traverse counters, then HW and SW counts).
struct ClusterDagStatsReadbackPayload
{
    ClusterDagTraverseStats traverse{};
    gp::UInt32 hwClusters{ 0u };
    gp::UInt32 swClusters{ 0u };
};

static_assert(sizeof(ClusterDagStatsReadbackPayload) == sizeof(ClusterDagTraverseStats) + 2u * sizeof(gp::UInt32));

/// @brief Gives a shadow cascade its own traversal outputs so its cull never clobbers the main view's lists.
/// @param[in,out] builder Graph the buffers are created in.
/// @param[in,out] inOutCulling Copy of the frame's culling data; its cluster outputs and queues are replaced.
void createShadowClusterDagBuffers(gp::rdg::RDGBuilder& builder, CullingData& inOutCulling) noexcept
{
    const gp::UInt32 maxClusters = inOutCulling.maxVisibleClusters;
    const gp::UInt32 maxQueue = inOutCulling.maxDagQueueItems;
    inOutCulling.visibleClusters = builder.createBuffer(
        "ShadowDagVisibleClusters",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagVisibleClusters",
            maxClusters * static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)),
            static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)),
            kStructuredRW
        )
    );
    inOutCulling.clusterIndirectArgs = builder.createBuffer(
        "ShadowDagIndirectArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagIndirectArgs", maxClusters * kClusterIndirectStride, kClusterIndirectStride, kIndirectRW
        )
    );
    inOutCulling.disoccludedClusterArgs = inOutCulling.clusterIndirectArgs;
    inOutCulling.clusterIndirectCounts = builder.createBuffer(
        "ShadowDagIndirectCounts",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagIndirectCounts", kClusterCullCountSlotCount * kUintStride, kUintStride, kIndirectRW
        )
    );
    inOutCulling.clusterStats = builder.createBuffer(
        "ShadowDagStats",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagStats", kClusterDagStatsCounterCount * kUintStride, kUintStride, kStructuredRW
        )
    );
    inOutCulling.swClusterIndices = builder.createBuffer(
        "ShadowDagSwIndices",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagSwIndices", maxClusters * kUintStride, kUintStride, kStructuredRW
        )
    );
    inOutCulling.disoccludedSwClusterIndices = inOutCulling.swClusterIndices;
    inOutCulling.swIndirectArgs = builder.createBuffer(
        "ShadowDagSwIndirectArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadowDagSwIndirectArgs", kSwClusterIndirectArgsUintCount * kUintStride, kUintStride, kIndirectRW
        )
    );
    createClusterDagQueueBuffers(builder, ClusterDagTraversalView::Shadow, maxQueue, inOutCulling);
}

}   // namespace

void addClusterDagCullPasses(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, const ClusterDagCullDesc& desc, const CullPass pass
) noexcept
{
    const ClusterDagTraverseParams params = makeClusterDagTraverseParams(
        desc.view,
        desc.flags,
        desc.maxPixelsPerEdge,
        culling.maxDagQueueItems,
        culling.dagInstanceCount,
        culling.maxVisibleClusters,
        pass
    );
    if (pass == CullPass::Pass1)
    {
        const char* const seedName =
            (desc.traversalView == ClusterDagTraversalView::Shadow) ? "ShadowClusterDagSeed" : "ClusterDagSeed";
        addClusterDagSeedPass(builder, seedName, desc.shaders, desc.passResources, desc.shadedView, culling, params);
    }
    addClusterDagTraversalPasses(
        builder,
        desc.shaders,
        desc.passResources,
        desc.shadedView,
        culling,
        desc.hzb,
        params,
        (pass == CullPass::Pass1) ? ClusterDagNodeList::Instances : ClusterDagNodeList::OccludedNodes
    );
}

ClusterDagCullDesc makeMainClusterDagCullDesc(
    const DeferredViewData& viewData,
    const CullingData& culling,
    const ClusterDagTraversalShaders& shaders,
    const CullingViewParams& view,
    const RDGTextureHandle hzb,
    const bool hasUsableHzb
) noexcept
{
    ClusterDagCullDesc desc{};
    desc.shaders = shaders;
    desc.passResources = viewData.resources;
    desc.shadedView = viewData.view;
    desc.view = view;
    desc.flags = getMainClusterCullFlags(viewData, hasUsableHzb);
    if (culling.usePageStreaming)
    {
        desc.flags |= ClusterCullFlags::PageStreaming;
    }
    desc.maxPixelsPerEdge = viewData.settings.clusterDagMaxPixelsPerEdge;
    desc.hzb = hzb;
    desc.traversalView = ClusterDagTraversalView::Main;
    return desc;
}

void addClusterDagStatsReadback(
    gp::rdg::RDGBuilder& builder, gp::rdg::RDGReadbackBufferRing& readback, const CullingData& culling
) noexcept
{
    if (!readback.isValid())
    {
        static_cast<void>(readback.initialize(
            gp::rhi::command::getImmediateCommandList(),
            "ClusterDagStatsReadback",
            static_cast<gp::UInt32>(sizeof(ClusterDagStatsReadbackPayload))
        ));
    }
    const RDGBufferHandle statsSlot = readback.importNextSlot(builder);
    if (!statsSlot.isValid())
    {
        return;
    }
    constexpr gp::UInt64 kTraverseBytes = sizeof(ClusterDagTraverseStats);
    constexpr gp::UInt64 kCountBytes = sizeof(gp::UInt32);
    static_cast<void>(gp::rdg::addCopyBufferPass(builder, culling.clusterStats, 0u, statsSlot, 0u, kTraverseBytes));
    static_cast<void>(
        gp::rdg::addCopyBufferPass(builder, culling.clusterIndirectCounts, 0u, statsSlot, kTraverseBytes, kCountBytes)
    );
    static_cast<void>(gp::rdg::addCopyBufferPass(
        builder,
        culling.swIndirectArgs,
        kSwRasterArgsClusterCountIndex * kCountBytes,
        statsSlot,
        kTraverseBytes + kCountBytes,
        kCountBytes
    ));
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

ClusterDagTraversalShaders
    DeferredRenderer::getClusterDagTraversalShaders(const DeferredRendererSettings& settings) const noexcept
{
    ClusterDagTraversalShaders shaders{};
    shaders.seedPipeline = m_clusterDagSeedPipeline;
    shaders.traversePipeline = m_clusterDagTraversePipeline;
    shaders.seedShader = settings.shaders.clusterDagSeedCS;
    shaders.traverseShader = settings.shaders.clusterDagTraverseCS;
    shaders.pointClampSampler = m_clampPointSampler.get();
    return shaders;
}

void DeferredRenderer::addClusterDagShadowViewPass(
    gp::rdg::RDGBuilder& builder,
    const DeferredViewData& viewData,
    const CullingData& culling,
    const gp::UInt32 cascadeIndex,
    const math::Matrix4x4F& cascadeViewProj,
    RDGBufferHandle& outVisibleClusters,
    RDGBufferHandle& outIndirectArgs,
    RDGBufferHandle& outIndirectCounts
) noexcept
{
    const DeferredRendererSettings& settings = viewData.settings;
    const ShadedView* const shadedView = viewData.view;
    if (shadedView == nullptr || !culling.useClusterDag)
    {
        return;
    }

    CullingData shadowCulling = culling;
    createShadowClusterDagBuffers(builder, shadowCulling);

    // VSM-style shadow LOD: select clusters relative to the live main camera with relaxed pixel error on distant
    // cascades, frustum-culled tightly against `cascadeViewProj` (no Hi-Z: the 1x1 dummy is never sampled).
    ClusterDagCullDesc desc{};
    desc.shaders = getClusterDagTraversalShaders(settings);
    desc.passResources = viewData.resources;
    desc.shadedView = shadedView;
    desc.view.viewProj = cascadeViewProj;
    desc.view.hzbViewProj = cascadeViewProj;
    gp::memory::copyMemory(desc.view.cameraPosition, shadedView->cameraPosition, sizeof(desc.view.cameraPosition));
    desc.view.tanHalfFov = shadedView->tanHalfFov;
    desc.view.viewportWidth = viewData.shadowMapSize;
    desc.view.viewportHeight = viewData.shadowMapSize;
    if (settings.enableGPUCulling && settings.enableClusterFrustumCull)
    {
        desc.flags |= ClusterCullFlags::Frustum;
    }
    desc.maxPixelsPerEdge = settings.clusterDagMaxPixelsPerEdge *
                            (1.0f + static_cast<gp::Float32>(cascadeIndex) * kShadowCascadeErrorScaleStep);
    desc.hzb = builder.createTexture(
        "ShadowDagDummyHZB", makeTargetDesc("ShadowDagDummyHZB", 1u, 1u, gp::rhi::PixelFormat::R32_Float, kStorage)
    );
    desc.traversalView = ClusterDagTraversalView::Shadow;
    addClusterDagCullPasses(builder, shadowCulling, desc, CullPass::Pass1);

    outVisibleClusters = shadowCulling.visibleClusters;
    outIndirectArgs = shadowCulling.clusterIndirectArgs;
    outIndirectCounts = shadowCulling.clusterIndirectCounts;
}

}   // namespace gp::renderer
