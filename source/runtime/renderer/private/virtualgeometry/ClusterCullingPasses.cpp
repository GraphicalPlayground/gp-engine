// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file ClusterCullingPasses.cpp
/// @brief Two-pass cluster culling of the main view: the cluster buffers, the flat per-instance `ClusterCull` /
///        `ClusterCullPass2`, and the Pass 2 entry that picks between the flat cull and the cluster DAG traversal.

#include "virtualgeometry/ClusterCullingPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandTypes.hpp"
#include "culling/CullingViewSetup.hpp"
#include "maths/base/Arithmetic.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/GpuResourceManager.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "virtualgeometry/ClusterDagPasses.hpp"
#include "virtualgeometry/ClusterDagViews.hpp"

namespace gp::renderer::deferred
{

namespace
{

constexpr gp::UInt32 kIndirectArgStride =
    static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));
constexpr gp::UInt32 kClusterIndirectStride = static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));
constexpr gp::UInt32 kUIntStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));

/// @brief Shader parameters of `ClusterCull.hlsl` (Pass 1 and Pass 2).
GP_BEGIN_SHADER_PARAMS(ClusterCullShaderParams)
GP_CONSTANTS(ClusterCullParams, globals)
GP_TEXTURE(gHZB)
GP_SAMPLER(gPointClampSampler)
GP_SRV_BUFFER(gVisibleInstanceArgs)
GP_SRV_BUFFER(gInstanceCounts)
GP_SRV_BUFFER(gInstanceData)
GP_SRV_BUFFER(gWorldFromLocal)
GP_SRV_BUFFER(gMeshlets)
GP_SRV_BUFFER(gMeshletBounds)
GP_UAV_BUFFER(gVisibleClusters)
GP_UAV_BUFFER(gClusterIndirectArgs)
GP_UAV_BUFFER(gDisoccludedClusterArgs)
GP_UAV_BUFFER(gClusterIndirectCounts)
GP_UAV_BUFFER(gPass1OccludedClusters)
GP_UAV_BUFFER(gPass1OccludedClusterCount)
GP_UAV_BUFFER(gClusterStats)
GP_UAV_BUFFER(gSwClusterIndices)
GP_UAV_BUFFER(gSwIndirectArgs)
GP_END_SHADER_PARAMS()

/// @brief Creates the views of `ClusterCull.hlsl` that both cluster culling passes share.
/// @param[in,out] builder Graph builder.
/// @param[in] culling Frame culling resources.
/// @param[in] shadedView Frame view (its geometry pool sizes the meshlet views), or `nullptr`.
/// @param[out] outParams Receives every buffer member except `gVisibleInstanceArgs`; the scene and meshlet SRVs stay
///             null when any of their buffers is missing.
/// @return Instances to expand: `culling.instanceCount`, or 0 when a scene or meshlet buffer is missing.
[[nodiscard]] gp::UInt32 makeClusterCullViews(
    gp::rdg::RDGBuilder& builder,
    const CullingData& culling,
    const ShadedView* const shadedView,
    ClusterCullShaderParams& outParams
) noexcept
{
    const gp::UInt32 maxVisibleClusters = culling.maxVisibleClusters;
    outParams.gInstanceCounts = builder.createSRV(
        culling.indirectDrawCounts, makeStructuredBufferSRVDesc(kUIntStride, kIndirectCountSlotCount)
    );
    outParams.gVisibleClusters = builder.createUAV(
        culling.visibleClusters,
        makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), maxVisibleClusters)
    );
    outParams.gClusterIndirectArgs = builder.createUAV(
        culling.clusterIndirectArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, maxVisibleClusters)
    );
    outParams.gDisoccludedClusterArgs = builder.createUAV(
        culling.disoccludedClusterArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, maxVisibleClusters)
    );
    outParams.gClusterIndirectCounts = builder.createUAV(
        culling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUIntStride, kClusterCullCountSlotCount)
    );
    outParams.gPass1OccludedClusters = builder.createUAV(
        culling.pass1OccludedClusters,
        makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(OccludedClusterRecord)), maxVisibleClusters)
    );
    outParams.gPass1OccludedClusterCount =
        builder.createUAV(culling.pass1OccludedClusterCount, makeStructuredBufferUAVDesc(kUIntStride, 1u));
    outParams.gClusterStats = builder.createUAV(
        culling.clusterStats, makeStructuredBufferUAVDesc(kUIntStride, kClusterCullStatsCounterCount)
    );
    outParams.gSwClusterIndices =
        builder.createUAV(culling.swClusterIndices, makeStructuredBufferUAVDesc(kUIntStride, maxVisibleClusters));
    outParams.gSwIndirectArgs = builder.createUAV(
        culling.swIndirectArgs, makeStructuredBufferUAVDesc(kUIntStride, kSwClusterIndirectArgsUintCount)
    );

    const RDGBufferHandle instanceData = culling.getGpuScene(GpuSceneBuffer::InstanceData);
    const RDGBufferHandle worldFromLocal = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
    if (shadedView == nullptr || !instanceData.isValid() || !worldFromLocal.isValid() || !culling.meshlets.isValid() ||
        !culling.meshletBounds.isValid())
    {
        return 0u;
    }
    outParams.gInstanceData = builder.createSRV(
        instanceData,
        makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
    );
    outParams.gWorldFromLocal = builder.createSRV(
        worldFromLocal,
        makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity)
    );
    const GeometryPool& pool = shadedView->resources->getGeometryPool();
    const gp::UInt32 meshletCapacity = static_cast<gp::UInt32>(
        pool.getBuffer(GeometryArena::Meshlet)->getSize() / GeometryPool::getArenaStride(GeometryArena::Meshlet)
    );
    outParams.gMeshlets = builder.createSRV(
        culling.meshlets,
        makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), meshletCapacity)
    );
    outParams.gMeshletBounds = builder.createSRV(
        culling.meshletBounds,
        makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::MeshletBounds), meshletCapacity)
    );
    return culling.instanceCount;
}

/// @brief Creates one structured read-write buffer of `count` elements.
/// @param[in,out] builder Graph the buffer is created in.
/// @param[in] name Static debug name.
/// @param[in] stride Element size in bytes.
/// @param[in] count Element count.
/// @param[in] usage Usage flags.
/// @return The buffer.
[[nodiscard]] RDGBufferHandle createArrayBuffer(
    gp::rdg::RDGBuilder& builder,
    const char* const name,
    const gp::UInt32 stride,
    const gp::UInt32 count,
    const gp::rhi::resource::BufferUsageFlags usage
) noexcept
{
    return builder.createBuffer(name, gp::rhi::resource::BufferCreateDesc::create(name, count * stride, stride, usage));
}

}   // namespace

void createClusterCullingBuffers(
    gp::rdg::RDGBuilder& builder, const gp::UInt32 instanceCount, const gp::UInt32 viewSlices, CullingData& outCulling
) noexcept
{
    constexpr gp::rhi::resource::BufferUsageFlags kStatic = gp::rhi::resource::BufferUsageFlags::Static;
    const gp::UInt32 maxVisibleClusters = (instanceCount > 0u) ? kDefaultMaxVisibleClusters : 1u;
    outCulling.maxVisibleClusters = maxVisibleClusters;
    outCulling.clusterViewSlices = gp::math::max(viewSlices, 1u);
    const gp::UInt32 visibleCapacity = outCulling.getVisibleClusterCapacity();
    outCulling.visibleClusters = createArrayBuffer(
        builder,
        "VisibleClusters",
        static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)),
        visibleCapacity,
        kStructuredRW
    );
    outCulling.clusterIndirectArgs =
        createArrayBuffer(builder, "ClusterIndirectArgs", kClusterIndirectStride, visibleCapacity, kIndirectRW);
    outCulling.disoccludedClusterArgs =
        createArrayBuffer(builder, "DisoccludedClusterArgs", kClusterIndirectStride, maxVisibleClusters, kIndirectRW);
    outCulling.clusterIndirectCounts = createArrayBuffer(
        builder, "ClusterIndirectCounts", kUIntStride, kClusterDagCountSlotCount, kStatic | kIndirectRW
    );
    outCulling.pass1OccludedClusters = createArrayBuffer(
        builder,
        "Pass1OccludedClusters",
        static_cast<gp::UInt32>(sizeof(OccludedClusterRecord)),
        maxVisibleClusters,
        kStructuredRW
    );
    outCulling.pass1OccludedClusterCount =
        createArrayBuffer(builder, "Pass1OccludedClusterCount", kUIntStride, 1u, kStatic | kStructuredRW);
    // Shared by flat culling and DAG traversal: size it for the larger counter set.
    outCulling.clusterStats = createArrayBuffer(
        builder,
        "ClusterStats",
        kUIntStride,
        gp::math::max(kClusterCullStatsCounterCount, kClusterDagStatsCounterCount),
        kStatic | kStructuredRW
    );
    outCulling.swClusterIndices =
        createArrayBuffer(builder, "SwClusterIndices", kUIntStride, maxVisibleClusters, kStructuredRW);
    outCulling.disoccludedSwClusterIndices =
        createArrayBuffer(builder, "DisoccludedSwClusterIndices", kUIntStride, maxVisibleClusters, kStructuredRW);
    outCulling.swIndirectArgs = createArrayBuffer(
        builder,
        "SwRasterIndirectArgs",
        kUIntStride,
        kSwClusterIndirectArgsUintCount,
        kStatic | kStructuredRW | gp::rhi::resource::BufferUsageFlags::DrawIndirect
    );
}

void addClusterCullPass(
    gp::rdg::RDGBuilder& builder, const CullingData& culling, const ClusterCullPassDesc& desc
) noexcept
{
    const bool isPass1 = desc.pass == CullPass::Pass1;
    ClusterCullShaderParams cull{};
    const gp::UInt32 cullInstanceCount = makeClusterCullViews(builder, culling, desc.shadedView, cull);
    // Pass 1 reads every view `InstanceCull` wrote; Pass 2 only the instances `InstanceCullPass2` disoccluded.
    cull.gVisibleInstanceArgs =
        isPass1 ? builder.createSRV(
                      culling.indirectDrawArgs,
                      makeStructuredBufferSRVDesc(
                          kIndirectArgStride, (1u + DeferredRenderer::kShadowCascadeCount) * culling.indirectViewStride
                      )
                  )
                : builder.createSRV(
                      culling.disoccludedIndirectArgs,
                      makeStructuredBufferSRVDesc(kIndirectArgStride, culling.indirectViewStride)
                  );
    cull.gHZB = desc.hzb;
    cull.gPointClampSampler = desc.pointClampSampler;
    cull.globals = makeClusterCullGlobals(desc.view, desc.flags, culling.maxVisibleClusters, desc.pass);

    if (isPass1)
    {
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "ClusterCull",
            cull,
            desc.shader,
            gp::rdg::RDGGroupCount{ cullInstanceCount, 1u, 1u },
            RDGPassFlags::AsyncCompute
        ));
        return;
    }
    // Pass 2 covers both the disoccluded instances (one group each) and the Pass-1-occluded clusters (row y = 1).
    const gp::UInt32 occludedGroups = getGroupCount(culling.maxVisibleClusters, kClusterCullGroupSize);
    const gp::UInt32 groupsX = (cullInstanceCount > occludedGroups) ? cullInstanceCount : occludedGroups;
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "ClusterCullPass2",
        cull,
        desc.shader,
        gp::rdg::RDGGroupCount{ (cullInstanceCount > 0u) ? groupsX : 0u, 2u, 1u },
        RDGPassFlags::NeverCull
    ));
}

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

void DeferredRenderer::addClusterCullPass2(
    gp::rdg::RDGBuilder& builder, DeferredRenderer& renderer, const RDGTextureHandle hzbPass1
) noexcept
{
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const DeferredRendererSettings& settings = viewData.settings;
    const ShadedView* const shadedView = viewData.view;
    const CullingData& culling = builder.getBlackboard().get<CullingData>();
    const bool hasView = shadedView != nullptr;
    // Pass 2 tests against this frame's Pass-1 Hi-Z, built from the culling camera itself.
    const CullingViewParams view = makeMainCullingView(viewData, viewData.cullViewProj, viewData.cullViewProj);

    if (culling.useClusterDag && hasView)
    {
        ClusterDagCullDesc desc = makeMainClusterDagCullDesc(viewData, culling, view, hzbPass1, true);
        desc.shaders = renderer.getClusterDagTraversalShaders(
            settings, makeClusterDagTraverseDomain(desc.views, desc.viewCount, CullPass::Pass2)
        );
        addClusterDagCullPasses(builder, culling, desc, CullPass::Pass2);
        addClusterDagStatsReadback(builder, renderer.m_dagStatsReadback, culling);
        return;
    }

    ClusterCullPassDesc desc{};
    desc.shader = gp::rdg::RDGComputeShader{ viewData.resources.shaders,
                                             viewData.resources.pipelines,
                                             settings.shaders.clusterCullCS,
                                             renderer.m_clusterCullPipeline };
    desc.pointClampSampler = renderer.m_clampPointSampler.get();
    desc.shadedView = shadedView;
    desc.view = view;
    desc.flags = getMainClusterCullFlags(viewData, hasView);
    desc.hzb = hzbPass1;
    desc.pass = CullPass::Pass2;
    addClusterCullPass(builder, culling, desc);
}

}   // namespace gp::renderer
