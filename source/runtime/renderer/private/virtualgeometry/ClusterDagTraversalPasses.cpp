// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file ClusterDagTraversalPasses.cpp
/// @brief Records the level-batched cluster DAG traversal (`ClusterDagTraverse.hlsl`): transient bounded queues, the
///        seed pass, and `kClusterDagTraverseDispatchCount` indirect dispatches per traversal.
/// @details The CPU decides every binding before recording (`planClusterDagDispatch`); the GPU decides only how many
///          groups each dispatch runs, through the args record the previous dispatch published.

#include "virtualgeometry/ClusterDagTraversalPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandTypes.hpp"
#include "resources/GpuResourceManager.hpp"   // IWYU pragma: keep
#include "resources/RDGResourceResolver.hpp"
#include "resources/Texture.hpp"              // IWYU pragma: keep
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"   // IWYU pragma: keep

namespace gp::renderer::deferred
{

namespace
{

constexpr gp::UInt32 kQueueItemStride = static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagQueueItem));
constexpr gp::UInt32 kUintStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
constexpr gp::UInt32 kQueueArgsBytes = kClusterDagQueueArgsUintCount * kUintStride;
constexpr gp::UInt32 kClusterIndirectStride = static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));

/// @brief Debug names of one view's traversal buffers (RDG keeps the pointers, so they are static).
struct ClusterDagQueueNames
{
    const char* queueA;
    const char* queueB;
    const char* instanceArgs;
    const char* occludedNodes;
    const char* occludedNodeArgs;
    const char* levelArgs[kClusterDagTraverseDispatchCount];
};

static_assert(kClusterDagTraverseDispatchCount == 4u, "Update the level args debug names.");

constexpr ClusterDagQueueNames kMainQueueNames{
    "ClusterDagQueueA",
    "ClusterDagQueueB",
    "ClusterDagInstanceArgs",
    "ClusterDagPass1OccludedNodes",
    "ClusterDagPass1OccludedNodeArgs",
    { "ClusterDagLevelArgs0", "ClusterDagLevelArgs1", "ClusterDagLevelArgs2", "ClusterDagLevelArgs3" }
};

constexpr ClusterDagQueueNames kShadowQueueNames{
    "ShadowDagQueueA",
    "ShadowDagQueueB",
    "ShadowDagInstanceArgs",
    "ShadowDagUnusedOccNodes",
    "ShadowDagUnusedOccArgs",
    { "ShadowDagLevelArgs0", "ShadowDagLevelArgs1", "ShadowDagLevelArgs2", "ShadowDagLevelArgs3" }
};

/// @brief Pass data of `ClusterDagSeed` (`ClusterDagTraverse.hlsl:seedCS`).
struct ClusterDagSeedPassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    ClusterDagTraverseParams params{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGUAVHandle instanceArgs{};
    RDGUAVHandle clusterIndirectCounts{};
    RDGUAVHandle pass1OccludedNodeArgs{};
    RDGUAVHandle dagStats{};
    RDGUAVHandle swIndirectArgs{};
};

/// @brief Pass data of the level-args reset that opens every traversal.
struct ClusterDagClearLevelArgsPassData
{
    RDGUAVHandle levelArgs[kClusterDagTraverseDispatchCount]{};
};

/// @brief Pass data of one `traverseNodeCS` dispatch. Handles are in binding order.
struct ClusterDagTraversePassData
{
    PassResources resources{};
    const ShadedView* view{ nullptr };
    ClusterDagTraverseParams params{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };
    RDGTextureHandle hzb{};
    RDGBufferHandle inQueueArgsBuf{};
    RDGSRVHandle inQueue{};
    RDGSRVHandle inQueueArgs{};
    RDGSRVHandle worldFromLocal{};
    RDGSRVHandle clusterNodes{};
    RDGSRVHandle clusterGroups{};
    RDGSRVHandle meshlets{};
    RDGSRVHandle meshletBounds{};
    RDGSRVHandle clusterSourceGroups{};
    RDGUAVHandle outQueue{};
    RDGUAVHandle outQueueArgs{};
    RDGUAVHandle pass1OccludedNodes{};
    RDGUAVHandle pass1OccludedNodeArgs{};
    RDGUAVHandle visibleClusters{};
    RDGUAVHandle clusterIndirectArgs{};
    RDGUAVHandle clusterIndirectCounts{};
    RDGUAVHandle dagStats{};
    RDGUAVHandle swClusterIndices{};
    RDGUAVHandle swIndirectArgs{};
    RDGUAVHandle disoccludedClusterArgs{};
    RDGSRVHandle clusterPageFixups{};
    RDGSRVHandle pageResidencyTable{};
    RDGUAVHandle pageFeedbackRing{};
    RDGUAVHandle disoccludedSwClusterIndices{};
    RDGSRVHandle dagInstances{};
};

/// @brief Node buffers one dispatch binds, resolved from its `ClusterDagDispatchStep`.
struct ClusterDagDispatchBuffers
{
    RDGBufferHandle inQueue{};
    RDGBufferHandle inQueueArgs{};
    RDGBufferHandle outQueue{};
    RDGBufferHandle outQueueArgs{};
    RDGBufferHandle occludedNodes{};
    RDGBufferHandle occludedNodeArgs{};
};

/// @brief Returns the queue buffer of `list` (`QueueA` or `QueueB`).
[[nodiscard]] RDGBufferHandle getQueueBuffer(const CullingData& culling, const ClusterDagNodeList list) noexcept
{
    return (list == ClusterDagNodeList::QueueA) ? culling.dagQueueA : culling.dagQueueB;
}

/// @brief Resolves the buffers of dispatch `dispatchIndex`.
/// @details A dispatch that reads the instance list binds the spare queue (the one it does not write) as its unused
///          `gInQueue`. A dispatch that reads the occluded list binds the spare queue and the (pass-1 only) instance
///          args to the occluded slots, which pass 2 never writes.
[[nodiscard]] ClusterDagDispatchBuffers resolveDispatchBuffers(
    const CullingData& culling, const ClusterDagDispatchStep& step, const gp::UInt32 dispatchIndex
) noexcept
{
    const ClusterDagNodeList spare =
        (step.output == ClusterDagNodeList::QueueA) ? ClusterDagNodeList::QueueB : ClusterDagNodeList::QueueA;

    ClusterDagDispatchBuffers buffers{};
    buffers.outQueue = getQueueBuffer(culling, step.output);
    buffers.outQueueArgs = culling.dagLevelArgs[dispatchIndex];
    buffers.occludedNodes = culling.pass1OccludedNodes;
    buffers.occludedNodeArgs = culling.pass1OccludedNodeArgs;
    switch (step.input)
    {
    case ClusterDagNodeList::Instances:
        buffers.inQueue = getQueueBuffer(culling, spare);
        buffers.inQueueArgs = culling.dagInstanceArgs;
        break;
    case ClusterDagNodeList::OccludedNodes:
        buffers.inQueue = culling.pass1OccludedNodes;
        buffers.inQueueArgs = culling.pass1OccludedNodeArgs;
        buffers.occludedNodes = getQueueBuffer(culling, spare);
        buffers.occludedNodeArgs = culling.dagInstanceArgs;
        break;
    case ClusterDagNodeList::QueueA:
    case ClusterDagNodeList::QueueB:
        buffers.inQueue = getQueueBuffer(culling, step.input);
        buffers.inQueueArgs = culling.dagLevelArgs[dispatchIndex - 1u];
        break;
    default:
        break;
    }
    return buffers;
}

/// @brief Resolves the pipeline and shader of a pass, or returns false when either is missing.
[[nodiscard]] bool resolveComputeShader(
    const PassResources& resources,
    const PipelineHandle pipelineHandle,
    const ShaderAssetHandle shaderHandle,
    gp::rhi::pipeline::ComputePipelineState*& outPipeline,
    gp::rhi::shader::ComputeShader*& outShader
) noexcept
{
    if (!pipelineHandle.isValid() || resources.pipelines == nullptr || resources.shaders == nullptr)
    {
        return false;
    }
    outPipeline = resources.pipelines->resolveComputePipeline(pipelineHandle);
    outShader = resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(shaderHandle);
    return outPipeline != nullptr && outShader != nullptr;
}

/// @brief Adds the reset of every level args record to the empty `{ 0, 0, 0, 0 }` dispatch.
void addClearLevelArgsPass(gp::rdg::RDGBuilder& builder, const CullingData& culling) noexcept
{
    static_cast<void>(builder.addPass<ClusterDagClearLevelArgsPassData>(
        "ClusterDagClearLevelArgs",
        RDGPassFlags::Compute,
        [&culling](RDGPassBuilder& passBuilder, ClusterDagClearLevelArgsPassData& passData) -> void
    {
        for (gp::UInt32 i = 0u; i < kClusterDagTraverseDispatchCount; ++i)
        {
            static_cast<void>(passBuilder.writeBuffer(culling.dagLevelArgs[i], ResourceAccess::UAVCompute));
            passData.levelArgs[i] = passBuilder.createUAV(
                culling.dagLevelArgs[i], makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
            );
        }
    },
        [](const RDGPassExecutionContext& ctx, const ClusterDagClearLevelArgsPassData& passData) -> void
    {
        for (const RDGUAVHandle levelArgs: passData.levelArgs)
        {
            ctx.cmdList.clearUAVUint(ctx.resources.getUAV(levelArgs), gp::rhi::resource::UIntVector4{ 0u, 0u, 0u, 0u });
        }
    }
    ));
}

/// @brief Adds one `traverseNodeCS` dispatch.
void addTraverseDispatchPass(
    gp::rdg::RDGBuilder& builder,
    const char* const passName,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* const shadedView,
    const CullingData& culling,
    const RDGTextureHandle hzb,
    const ClusterDagTraverseParams& params,
    const ClusterDagDispatchBuffers& buffers
) noexcept
{
    static_cast<void>(builder.addPass<ClusterDagTraversePassData>(
        passName,
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [shaders, &passResources, shadedView, &culling, hzb, params, buffers](
            RDGPassBuilder& passBuilder, ClusterDagTraversePassData& passData
        ) -> void
    {
        const RDGBufferHandle worldFromLocal = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
        static_cast<void>(passBuilder.readTexture(hzb, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(buffers.inQueue, ResourceAccess::SRVCompute));
        static_cast<void>(
            passBuilder.readBuffer(buffers.inQueueArgs, ResourceAccess::IndirectArgs | ResourceAccess::SRVCompute)
        );
        static_cast<void>(passBuilder.readBuffer(worldFromLocal, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.clusterNodes, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.clusterGroups, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.meshlets, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.meshletBounds, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.clusterSourceGroups, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(buffers.outQueue, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(buffers.outQueueArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(buffers.occludedNodes, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(buffers.occludedNodeArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.visibleClusters, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectCounts, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterStats, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.swClusterIndices, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.swIndirectArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.disoccludedClusterArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.clusterPageFixups, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.pageResidencyTable, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.pageFeedbackRing, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.disoccludedSwClusterIndices, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.readBuffer(culling.dagInstances, ResourceAccess::SRVCompute));

        passData.resources = passResources;
        passData.view = shadedView;
        passData.params = params;
        passData.pipeline = shaders.traversePipeline;
        passData.computeShader = shaders.traverseShader;
        passData.pointClampSampler = shaders.pointClampSampler;
        passData.hzb = hzb;
        passData.inQueueArgsBuf = buffers.inQueueArgs;
        passData.inQueue = passBuilder.createSRV(
            buffers.inQueue, makeStructuredBufferSRVDesc(kQueueItemStride, culling.maxDagQueueItems)
        );
        passData.inQueueArgs = passBuilder.createSRV(
            buffers.inQueueArgs, makeStructuredBufferSRVDesc(kUintStride, kClusterDagQueueArgsUintCount)
        );
        passData.worldFromLocal = passBuilder.createSRV(
            worldFromLocal,
            makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity)
        );
        passData.clusterNodes = passBuilder.createSRV(
            culling.clusterNodes,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterNode), culling.clusterNodeCapacity
            )
        );
        passData.clusterGroups = passBuilder.createSRV(
            culling.clusterGroups,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterGroup), culling.clusterGroupCapacity
            )
        );
        passData.meshlets = passBuilder.createSRV(
            culling.meshlets,
            makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), culling.meshletCapacity)
        );
        passData.meshletBounds = passBuilder.createSRV(
            culling.meshletBounds,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::MeshletBounds), culling.meshletCapacity
            )
        );
        passData.clusterSourceGroups = passBuilder.createSRV(
            culling.clusterSourceGroups,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterSourceGroup), culling.meshletCapacity
            )
        );
        passData.outQueue = passBuilder.createUAV(
            buffers.outQueue, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems)
        );
        passData.outQueueArgs = passBuilder.createUAV(
            buffers.outQueueArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
        );
        passData.pass1OccludedNodes = passBuilder.createUAV(
            buffers.occludedNodes, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems)
        );
        passData.pass1OccludedNodeArgs = passBuilder.createUAV(
            buffers.occludedNodeArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
        );
        passData.visibleClusters = passBuilder.createUAV(
            culling.visibleClusters,
            makeStructuredBufferUAVDesc(
                static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), culling.maxVisibleClusters
            )
        );
        passData.clusterIndirectArgs = passBuilder.createUAV(
            culling.clusterIndirectArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, culling.maxVisibleClusters)
        );
        passData.clusterIndirectCounts = passBuilder.createUAV(
            culling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUintStride, kClusterCullCountSlotCount)
        );
        passData.dagStats = passBuilder.createUAV(
            culling.clusterStats, makeStructuredBufferUAVDesc(kUintStride, kClusterDagStatsCounterCount)
        );
        passData.swClusterIndices = passBuilder.createUAV(
            culling.swClusterIndices, makeStructuredBufferUAVDesc(kUintStride, culling.maxVisibleClusters)
        );
        passData.swIndirectArgs = passBuilder.createUAV(
            culling.swIndirectArgs, makeStructuredBufferUAVDesc(kUintStride, kSwClusterIndirectArgsUintCount)
        );
        passData.disoccludedClusterArgs = passBuilder.createUAV(
            culling.disoccludedClusterArgs,
            makeStructuredBufferUAVDesc(kClusterIndirectStride, culling.maxVisibleClusters)
        );
        passData.clusterPageFixups = passBuilder.createSRV(
            culling.clusterPageFixups,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
            )
        );
        passData.pageResidencyTable = passBuilder.createSRV(
            culling.pageResidencyTable,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry)), culling.pageResidencyCapacity
            )
        );
        passData.pageFeedbackRing = passBuilder.createUAV(
            culling.pageFeedbackRing,
            gp::rhi::view::ViewDesc::createBufferUAV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc()
        );
        passData.disoccludedSwClusterIndices = passBuilder.createUAV(
            culling.disoccludedSwClusterIndices, makeStructuredBufferUAVDesc(kUintStride, culling.maxVisibleClusters)
        );
        passData.dagInstances = passBuilder.createSRV(
            culling.dagInstances,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagInstanceRecord)),
                gp::math::max(culling.dagInstanceCount, 1u)
            )
        );
    },
        [](const RDGPassExecutionContext& ctx, const ClusterDagTraversePassData& passData) -> void
    {
        gp::rhi::pipeline::ComputePipelineState* pipeline = nullptr;
        gp::rhi::shader::ComputeShader* shader = nullptr;
        gp::rhi::resource::Buffer* const argsBuf = ctx.resources.getBuffer(passData.inQueueArgsBuf);
        if (passData.view == nullptr || argsBuf == nullptr ||
            !resolveComputeShader(passData.resources, passData.pipeline, passData.computeShader, pipeline, shader))
        {
            return;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& sp = ctx.cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.params)), &passData.params);
        sp.setShaderTexture(1u, ctx.resources.getTexture(passData.hzb));
        sp.setShaderSampler(2u, passData.pointClampSampler);
        sp.setShaderResourceViewParameter(3u, ctx.resources.getSRV(passData.inQueue));
        sp.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.inQueueArgs));
        sp.setShaderResourceViewParameter(5u, ctx.resources.getSRV(passData.worldFromLocal));
        sp.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.clusterNodes));
        sp.setShaderResourceViewParameter(7u, ctx.resources.getSRV(passData.clusterGroups));
        sp.setShaderResourceViewParameter(8u, ctx.resources.getSRV(passData.meshlets));
        sp.setShaderResourceViewParameter(9u, ctx.resources.getSRV(passData.meshletBounds));
        sp.setShaderResourceViewParameter(10u, ctx.resources.getSRV(passData.clusterSourceGroups));
        sp.setUAVParameter(11u, ctx.resources.getUAV(passData.outQueue));
        sp.setUAVParameter(12u, ctx.resources.getUAV(passData.outQueueArgs));
        sp.setUAVParameter(13u, ctx.resources.getUAV(passData.pass1OccludedNodes));
        sp.setUAVParameter(14u, ctx.resources.getUAV(passData.pass1OccludedNodeArgs));
        sp.setUAVParameter(15u, ctx.resources.getUAV(passData.visibleClusters));
        sp.setUAVParameter(16u, ctx.resources.getUAV(passData.clusterIndirectArgs));
        sp.setUAVParameter(17u, ctx.resources.getUAV(passData.clusterIndirectCounts));
        sp.setUAVParameter(18u, ctx.resources.getUAV(passData.dagStats));
        sp.setUAVParameter(19u, ctx.resources.getUAV(passData.swClusterIndices));
        sp.setUAVParameter(20u, ctx.resources.getUAV(passData.swIndirectArgs));
        sp.setUAVParameter(21u, ctx.resources.getUAV(passData.disoccludedClusterArgs));
        sp.setShaderResourceViewParameter(22u, ctx.resources.getSRV(passData.clusterPageFixups));
        sp.setShaderResourceViewParameter(23u, ctx.resources.getSRV(passData.pageResidencyTable));
        sp.setUAVParameter(24u, ctx.resources.getUAV(passData.pageFeedbackRing));
        sp.setUAVParameter(25u, ctx.resources.getUAV(passData.disoccludedSwClusterIndices));
        sp.setShaderResourceViewParameter(26u, ctx.resources.getSRV(passData.dagInstances));
        ctx.cmdList.setBatchedShaderParameters(shader, sp);
        ctx.cmdList.dispatchIndirectComputeShader(argsBuf, 0u);
    }
    ));
}

}   // namespace

void createClusterDagQueueBuffers(
    gp::rdg::RDGBuilder& builder,
    const ClusterDagTraversalView view,
    const gp::UInt32 queueCapacity,
    CullingData& outCulling
) noexcept
{
    const ClusterDagQueueNames& names = (view == ClusterDagTraversalView::Shadow) ? kShadowQueueNames : kMainQueueNames;
    const gp::UInt32 queueBytes = queueCapacity * kQueueItemStride;
    const auto createQueue = [&builder, queueBytes](const char* const name) -> RDGBufferHandle
    {
        return builder.createBuffer(
            name, gp::rhi::resource::BufferCreateDesc::create(name, queueBytes, kQueueItemStride, kStructuredRW)
        );
    };
    const auto createArgs = [&builder](const char* const name) -> RDGBufferHandle
    {
        return builder.createBuffer(
            name, gp::rhi::resource::BufferCreateDesc::create(name, kQueueArgsBytes, kUintStride, kIndirectRW)
        );
    };

    outCulling.maxDagQueueItems = queueCapacity;
    outCulling.dagQueueA = createQueue(names.queueA);
    outCulling.dagQueueB = createQueue(names.queueB);
    outCulling.pass1OccludedNodes = createQueue(names.occludedNodes);
    outCulling.dagInstanceArgs = createArgs(names.instanceArgs);
    outCulling.pass1OccludedNodeArgs = createArgs(names.occludedNodeArgs);
    for (gp::UInt32 i = 0u; i < kClusterDagTraverseDispatchCount; ++i)
    {
        outCulling.dagLevelArgs[i] = createArgs(names.levelArgs[i]);
    }
}

void addClusterDagSeedPass(
    gp::rdg::RDGBuilder& builder,
    const char* const passName,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* const shadedView,
    const CullingData& culling,
    const ClusterDagTraverseParams& params
) noexcept
{
    static_cast<void>(builder.addPass<ClusterDagSeedPassData>(
        passName,
        RDGPassFlags::Compute,
        [shaders, &passResources, shadedView, &culling, params](
            RDGPassBuilder& passBuilder, ClusterDagSeedPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.writeBuffer(culling.dagInstanceArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterIndirectCounts, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.pass1OccludedNodeArgs, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.clusterStats, ResourceAccess::UAVCompute));
        static_cast<void>(passBuilder.writeBuffer(culling.swIndirectArgs, ResourceAccess::UAVCompute));

        passData.resources = passResources;
        passData.view = shadedView;
        passData.params = params;
        passData.pipeline = shaders.seedPipeline;
        passData.computeShader = shaders.seedShader;
        passData.instanceArgs = passBuilder.createUAV(
            culling.dagInstanceArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
        );
        passData.clusterIndirectCounts = passBuilder.createUAV(
            culling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUintStride, kClusterCullCountSlotCount)
        );
        passData.pass1OccludedNodeArgs = passBuilder.createUAV(
            culling.pass1OccludedNodeArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
        );
        passData.dagStats = passBuilder.createUAV(
            culling.clusterStats, makeStructuredBufferUAVDesc(kUintStride, kClusterDagStatsCounterCount)
        );
        passData.swIndirectArgs = passBuilder.createUAV(
            culling.swIndirectArgs, makeStructuredBufferUAVDesc(kUintStride, kSwClusterIndirectArgsUintCount)
        );
    },
        [](const RDGPassExecutionContext& ctx, const ClusterDagSeedPassData& passData) -> void
    {
        gp::rhi::pipeline::ComputePipelineState* pipeline = nullptr;
        gp::rhi::shader::ComputeShader* shader = nullptr;
        if (passData.view == nullptr ||
            !resolveComputeShader(passData.resources, passData.pipeline, passData.computeShader, pipeline, shader))
        {
            return;
        }
        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& sp = ctx.cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.params)), &passData.params);
        sp.setUAVParameter(1u, ctx.resources.getUAV(passData.instanceArgs));
        sp.setUAVParameter(2u, ctx.resources.getUAV(passData.clusterIndirectCounts));
        sp.setUAVParameter(3u, ctx.resources.getUAV(passData.pass1OccludedNodeArgs));
        sp.setUAVParameter(4u, ctx.resources.getUAV(passData.dagStats));
        sp.setUAVParameter(5u, ctx.resources.getUAV(passData.swIndirectArgs));
        ctx.cmdList.setBatchedShaderParameters(shader, sp);
        ctx.cmdList.dispatchComputeShader(1u, 1u, 1u);
    }
    ));
}

void addClusterDagTraversalPasses(
    gp::rdg::RDGBuilder& builder,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* const shadedView,
    const CullingData& culling,
    const RDGTextureHandle hzb,
    const ClusterDagTraverseParams& params,
    const ClusterDagNodeList source
) noexcept
{
    addClearLevelArgsPass(builder, culling);

    const char* const passName =
        (source == ClusterDagNodeList::OccludedNodes) ? "ClusterDagTraversePass2" : "ClusterDagTraversePass1";
    for (gp::UInt32 dispatchIndex = 0u; dispatchIndex < kClusterDagTraverseDispatchCount; ++dispatchIndex)
    {
        const ClusterDagDispatchStep step =
            planClusterDagDispatch(dispatchIndex, kClusterDagTraverseDispatchCount, source);
        const ClusterDagDispatchBuffers buffers = resolveDispatchBuffers(culling, step, dispatchIndex);
        ClusterDagTraverseParams dispatchParams = params;
        dispatchParams.queueLimits[2] = static_cast<gp::UInt32>(step.flags);
        addTraverseDispatchPass(
            builder, passName, shaders, passResources, shadedView, culling, hzb, dispatchParams, buffers
        );
    }
}

}   // namespace gp::renderer::deferred
