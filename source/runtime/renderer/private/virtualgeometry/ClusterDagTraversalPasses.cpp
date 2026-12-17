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
#include "dispatch/RDGComputePass.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/GpuResourceManager.hpp"                     // IWYU pragma: keep
#include "resources/RDGResourceResolver.hpp"
#include "resources/Texture.hpp"                                // IWYU pragma: keep
#include "shaders/RDGShaderParameterMacros.hpp"
#include "virtualgeometry/streaming/PageStreamingManager.hpp"   // IWYU pragma: keep

namespace gp::renderer::deferred
{

namespace
{

constexpr gp::UInt32 kQueueItemStride = static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagQueueItem));
constexpr gp::UInt32 kOccludedClusterStride = static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagOccludedCluster));
constexpr gp::UInt32 kUintStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
constexpr gp::UInt32 kQueueArgsBytes = kClusterDagQueueArgsUintCount * kUintStride;
constexpr gp::UInt32 kClusterIndirectStride = static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));

constexpr gp::UInt32 kPackedViewStride = static_cast<gp::UInt32>(sizeof(rendercore::PackedView));

static_assert(kClusterDagTraverseDispatchCount == 4u, "Update the level args debug names.");

/// @brief Debug names of the level args records (RDG keeps the pointers, so they are static).
constexpr const char* kLevelArgsNames[kClusterDagTraverseDispatchCount]{
    "ClusterDagLevelArgs0", "ClusterDagLevelArgs1", "ClusterDagLevelArgs2", "ClusterDagLevelArgs3"
};

/// @brief Pass data of the `PackedView` upload that opens every traversal.
struct ClusterDagViewsUploadPassData
{
    RDGBufferHandle views{};
    rendercore::PackedView source[kClusterDagMaxViews]{};
    gp::UInt32 count{ 0u };
};

/// @brief Shader parameters of `ClusterDagTraverse.hlsl:seedCS`.
GP_BEGIN_SHADER_PARAMS(ClusterDagSeedShaderParams)
GP_CONSTANTS(ClusterDagTraverseParams, globals)
GP_UAV_BUFFER(gDagInstanceArgs)
GP_UAV_BUFFER(gClusterIndirectCounts)
GP_UAV_BUFFER(gPass1OccludedNodeArgs)
GP_UAV_BUFFER(gDagStats)
GP_UAV_BUFFER(gSwIndirectArgs)
GP_UAV_BUFFER(gPass1OccludedClusterArgs)
GP_END_SHADER_PARAMS()

/// @brief `$Globals` of `ClusterDagSeedCull.hlsl` (16 bytes).
struct alignas(16) ClusterDagSeedCullGlobals
{
    gp::UInt32 seedParams[4]{};   ///< x: dagInstanceCount, y: viewCount, z: candidate mask word count.
};

/// @brief Shader parameters of `ClusterDagSeedCull.hlsl:mainCS`.
GP_BEGIN_SHADER_PARAMS(ClusterDagSeedCullShaderParams)
GP_CONSTANTS(ClusterDagSeedCullGlobals, globals)
GP_SRV_BUFFER(gDagInstances)
GP_SRV_BUFFER(gCandidateMask)
GP_UAV_BUFFER(gOutDagInstances)
GP_UAV_BUFFER(gDagInstanceArgs)
GP_END_SHADER_PARAMS()

/// @brief Pass data of the level-args reset that opens every traversal.
struct ClusterDagClearLevelArgsPassData
{
    RDGUAVHandle levelArgs[kClusterDagTraverseDispatchCount]{};
};

/// @brief Shader parameters of `ClusterDagTraverse.hlsl:traverseNodeCS`.
GP_BEGIN_SHADER_PARAMS(ClusterDagTraverseShaderParams)
GP_CONSTANTS(ClusterDagTraverseParams, globals)
GP_TEXTURE(gHZB)
GP_SAMPLER(gPointClampSampler)
GP_SRV_BUFFER(gInQueue)
GP_SRV_BUFFER(gInQueueArgs)
GP_SRV_BUFFER(gWorldFromLocal)
GP_SRV_BUFFER(gClusterNodes)
GP_SRV_BUFFER(gClusterGroups)
GP_SRV_BUFFER(gMeshlets)
GP_SRV_BUFFER(gMeshletBounds)
GP_SRV_BUFFER(gClusterSourceGroups)
GP_UAV_BUFFER(gOutQueue)
GP_UAV_BUFFER(gOutQueueArgs)
GP_UAV_BUFFER(gPass1OccludedNodes)
GP_UAV_BUFFER(gPass1OccludedNodeArgs)
GP_UAV_BUFFER(gVisibleClusters)
GP_UAV_BUFFER(gClusterIndirectArgs)
GP_UAV_BUFFER(gClusterIndirectCounts)
GP_UAV_BUFFER(gDagStats)
GP_UAV_BUFFER(gSwClusterIndices)
GP_UAV_BUFFER(gSwIndirectArgs)
GP_UAV_BUFFER(gDisoccludedClusterArgs)
GP_SRV_BUFFER(gClusterPageFixups)
GP_SRV_BUFFER(gPageResidencyTable)
GP_UAV_BUFFER(gPageFeedbackRing)
GP_UAV_BUFFER(gDisoccludedSwClusterIndices)
GP_SRV_BUFFER(gDagInstances)
GP_UAV_BUFFER(gGpuMessages)
GP_SRV_BUFFER(gPackedViews)
GP_UAV_BUFFER(gPass1OccludedClusters)
GP_UAV_BUFFER(gPass1OccludedClusterArgs)
GP_SRV_BUFFER(gInstanceData)
GP_SRV_BUFFER(gInstancePayload)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `ClusterDagTraverse.hlsl:retestOccludedClustersCS`.
GP_BEGIN_SHADER_PARAMS(ClusterDagRetestClustersShaderParams)
GP_CONSTANTS(ClusterDagTraverseParams, globals)
GP_TEXTURE(gHZB)
GP_SAMPLER(gPointClampSampler)
GP_SRV_BUFFER(gInOccludedClusters)
GP_SRV_BUFFER(gInOccludedClusterArgs)
GP_SRV_BUFFER(gWorldFromLocal)
GP_SRV_BUFFER(gMeshlets)
GP_SRV_BUFFER(gMeshletBounds)
GP_SRV_BUFFER(gDagInstances)
GP_SRV_BUFFER(gPackedViews)
GP_UAV_BUFFER(gVisibleClusters)
GP_UAV_BUFFER(gClusterIndirectArgs)
GP_UAV_BUFFER(gClusterIndirectCounts)
GP_UAV_BUFFER(gDagStats)
GP_UAV_BUFFER(gSwClusterIndices)
GP_UAV_BUFFER(gSwIndirectArgs)
GP_UAV_BUFFER(gDisoccludedClusterArgs)
GP_UAV_BUFFER(gDisoccludedSwClusterIndices)
GP_UAV_BUFFER(gGpuMessages)
GP_SRV_BUFFER(gInstanceData)
GP_SRV_BUFFER(gInstancePayload)
GP_END_SHADER_PARAMS()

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
    const ClusterDagViewSet& views,
    const ClusterDagTraverseParams& params,
    const ClusterDagDispatchBuffers& buffers
) noexcept
{
    const gp::UInt32 visibleCapacity = culling.getVisibleClusterCapacity();
    ClusterDagTraverseShaderParams shaderParams{};
    shaderParams.globals = params;
    shaderParams.gHZB = views.hzb;
    shaderParams.gPointClampSampler = shaders.pointClampSampler;
    shaderParams.gInQueue =
        builder.createSRV(buffers.inQueue, makeStructuredBufferSRVDesc(kQueueItemStride, culling.maxDagQueueItems));
    shaderParams.gInQueueArgs =
        builder.createSRV(buffers.inQueueArgs, makeStructuredBufferSRVDesc(kUintStride, kClusterDagQueueArgsUintCount));
    shaderParams.gWorldFromLocal = builder.createSRV(
        culling.getGpuScene(GpuSceneBuffer::WorldFromLocal),
        makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity)
    );
    shaderParams.gInstanceData = builder.createSRV(
        culling.getGpuScene(GpuSceneBuffer::InstanceData),
        makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
    );
    shaderParams.gInstancePayload = builder.createSRV(
        culling.instancePayload,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(GpuSceneInstancePayloadElement)), culling.instancePayloadCapacity
        )
    );
    shaderParams.gClusterNodes = builder.createSRV(
        culling.clusterNodes,
        makeStructuredBufferSRVDesc(
            GeometryPool::getArenaStride(GeometryArena::ClusterNode), culling.clusterNodeCapacity
        )
    );
    shaderParams.gClusterGroups = builder.createSRV(
        culling.clusterGroups,
        makeStructuredBufferSRVDesc(
            GeometryPool::getArenaStride(GeometryArena::ClusterGroup), culling.clusterGroupCapacity
        )
    );
    shaderParams.gMeshlets = builder.createSRV(
        culling.meshlets,
        makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), culling.meshletCapacity)
    );
    shaderParams.gMeshletBounds = builder.createSRV(
        culling.meshletBounds,
        makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::MeshletBounds), culling.meshletCapacity)
    );
    shaderParams.gClusterSourceGroups = builder.createSRV(
        culling.clusterSourceGroups,
        makeStructuredBufferSRVDesc(
            GeometryPool::getArenaStride(GeometryArena::ClusterSourceGroup), culling.meshletCapacity
        )
    );
    shaderParams.gOutQueue =
        builder.createUAV(buffers.outQueue, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems));
    shaderParams.gOutQueueArgs = builder.createUAV(
        buffers.outQueueArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
    );
    shaderParams.gPass1OccludedNodes = builder.createUAV(
        buffers.occludedNodes, makeStructuredBufferUAVDesc(kQueueItemStride, culling.maxDagQueueItems)
    );
    shaderParams.gPass1OccludedNodeArgs = builder.createUAV(
        buffers.occludedNodeArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
    );
    shaderParams.gVisibleClusters = builder.createUAV(
        culling.visibleClusters,
        makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), visibleCapacity)
    );
    shaderParams.gClusterIndirectArgs = builder.createUAV(
        culling.clusterIndirectArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, visibleCapacity)
    );
    shaderParams.gClusterIndirectCounts = builder.createUAV(
        culling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUintStride, kClusterDagCountSlotCount)
    );
    shaderParams.gDagStats =
        builder.createUAV(culling.clusterStats, makeStructuredBufferUAVDesc(kUintStride, kClusterDagStatsCounterCount));
    shaderParams.gSwClusterIndices = builder.createUAV(
        culling.swClusterIndices, makeStructuredBufferUAVDesc(kUintStride, culling.maxVisibleClusters)
    );
    shaderParams.gSwIndirectArgs = builder.createUAV(
        culling.swIndirectArgs, makeStructuredBufferUAVDesc(kUintStride, kSwClusterIndirectArgsUintCount)
    );
    shaderParams.gPass1OccludedClusterArgs = builder.createUAV(
        culling.pass1OccludedDagClusterArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
    );
    shaderParams.gDisoccludedClusterArgs = builder.createUAV(
        culling.disoccludedClusterArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, culling.maxVisibleClusters)
    );
    shaderParams.gClusterPageFixups = builder.createSRV(
        culling.clusterPageFixups,
        makeStructuredBufferSRVDesc(
            GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
        )
    );
    shaderParams.gPageResidencyTable = builder.createSRV(
        culling.pageResidencyTable,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry)), culling.pageResidencyCapacity
        )
    );
    shaderParams.gPageFeedbackRing = builder.createUAV(
        culling.pageFeedbackRing,
        gp::rhi::view::ViewDesc::createBufferUAV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc()
    );
    shaderParams.gDisoccludedSwClusterIndices = builder.createUAV(
        culling.disoccludedSwClusterIndices, makeStructuredBufferUAVDesc(kUintStride, culling.maxVisibleClusters)
    );
    shaderParams.gDagInstances = builder.createSRV(
        culling.dagInstances,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagInstanceRecord)),
            gp::math::max(culling.dagInstanceCount, 1u)
        )
    );
    shaderParams.gGpuMessages =
        builder.createUAV(culling.gpuMessages, makeStructuredBufferUAVDesc(kUintStride, kGpuMessageBufferWords));
    shaderParams.gPackedViews =
        builder.createSRV(views.buffer, makeStructuredBufferSRVDesc(kPackedViewStride, gp::math::max(views.count, 1u)));
    shaderParams.gPass1OccludedClusters = builder.createUAV(
        culling.pass1OccludedDagClusters,
        makeStructuredBufferUAVDesc(kOccludedClusterStride, culling.maxVisibleClusters)
    );
    shaderParams.gPass1OccludedClusterArgs = builder.createUAV(
        culling.pass1OccludedDagClusterArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
    );

    // `gInQueueArgs` is both this dispatch's group count and an SRV the shader reads: both reads merge into one edge.
    static_cast<void>(gp::rdg::addIndirectComputePass(
        builder,
        passName,
        shaderParams,
        gp::rdg::RDGComputeShader{
          passResources.shaders, passResources.pipelines, shaders.traverseShader, shaders.traversePipeline },
        gp::rdg::RDGIndirectDispatch{ (shadedView != nullptr) ? buffers.inQueueArgs : RDGBufferHandle{}, 0u },
        RDGPassFlags::NeverCull
    ));
}

}   // namespace

void createClusterDagQueueBuffers(
    gp::rdg::RDGBuilder& builder, const gp::UInt32 queueCapacity, CullingData& outCulling
) noexcept
{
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
    outCulling.dagQueueA = createQueue("ClusterDagQueueA");
    outCulling.dagQueueB = createQueue("ClusterDagQueueB");
    outCulling.pass1OccludedNodes = createQueue("ClusterDagPass1OccludedNodes");
    outCulling.dagInstanceArgs = createArgs("ClusterDagInstanceArgs");
    outCulling.pass1OccludedNodeArgs = createArgs("ClusterDagPass1OccludedNodeArgs");
    const gp::UInt32 occludedClusterBytes = outCulling.maxVisibleClusters * kOccludedClusterStride;
    outCulling.pass1OccludedDagClusters = builder.createBuffer(
        "ClusterDagPass1OccludedClusters",
        gp::rhi::resource::BufferCreateDesc::create(
            "ClusterDagPass1OccludedClusters", occludedClusterBytes, kOccludedClusterStride, kStructuredRW
        )
    );
    outCulling.pass1OccludedDagClusterArgs = createArgs("ClusterDagPass1OccludedClusterArgs");
    for (gp::UInt32 i = 0u; i < kClusterDagTraverseDispatchCount; ++i)
    {
        outCulling.dagLevelArgs[i] = createArgs(kLevelArgsNames[i]);
    }
}

RDGBufferHandle addClusterDagViewsUploadPass(
    gp::rdg::RDGBuilder& builder, const rendercore::PackedView* const views, const gp::UInt32 viewCount
) noexcept
{
    const gp::UInt32 count = gp::math::min(viewCount, kClusterDagMaxViews);
    const RDGBufferHandle buffer = builder.createBuffer(
        "ClusterDagViews",
        gp::rhi::resource::BufferCreateDesc::create(
            "ClusterDagViews", gp::math::max(count, 1u) * kPackedViewStride, kPackedViewStride, kStructuredRW
        )
    );
    static_cast<void>(builder.addPass<ClusterDagViewsUploadPassData>(
        "ClusterDagViews",
        RDGPassFlags::Copy,
        [buffer, views, count](RDGPassBuilder& passBuilder, ClusterDagViewsUploadPassData& passData) -> void
    {
        static_cast<void>(passBuilder.writeBuffer(buffer, ResourceAccess::CopyDest));
        passData.views = buffer;
        passData.count = count;
        // Copied into the arena-owned pass data: the caller's array may die before the graph executes.
        gp::memory::copyMemory(passData.source, views, count * sizeof(rendercore::PackedView));
    },
        [](const RDGPassExecutionContext& ctx, const ClusterDagViewsUploadPassData& passData) -> void
    {
        gp::rhi::resource::Buffer* const target = ctx.resources.getBuffer(passData.views);
        if (target == nullptr || passData.count == 0u)
        {
            return;
        }
        const gp::UInt32 bytes = passData.count * kPackedViewStride;
        void* const mapped = ctx.cmdList.lockBuffer(target, 0u, bytes, gp::rhi::resource::ResourceLockMode::WriteOnly);
        if (mapped != nullptr)
        {
            gp::memory::copyMemory(mapped, passData.source, bytes);
            ctx.cmdList.unlockBuffer(target);
        }
    }
    ));
    return buffer;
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
    ClusterDagSeedShaderParams shaderParams{};
    shaderParams.globals = params;
    shaderParams.gDagInstanceArgs = builder.createUAV(
        culling.dagInstanceArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
    );
    shaderParams.gClusterIndirectCounts = builder.createUAV(
        culling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUintStride, kClusterDagCountSlotCount)
    );
    shaderParams.gPass1OccludedNodeArgs = builder.createUAV(
        culling.pass1OccludedNodeArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
    );
    shaderParams.gDagStats =
        builder.createUAV(culling.clusterStats, makeStructuredBufferUAVDesc(kUintStride, kClusterDagStatsCounterCount));
    shaderParams.gSwIndirectArgs = builder.createUAV(
        culling.swIndirectArgs, makeStructuredBufferUAVDesc(kUintStride, kSwClusterIndirectArgsUintCount)
    );
    shaderParams.gPass1OccludedClusterArgs = builder.createUAV(
        culling.pass1OccludedDagClusterArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
    );
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        passName,
        shaderParams,
        gp::rdg::RDGComputeShader{
          passResources.shaders, passResources.pipelines, shaders.seedShader, shaders.seedPipeline },
        gp::rdg::RDGGroupCount{ (shadedView != nullptr) ? 1u : 0u, 1u, 1u }
    ));
}

void addClusterDagSeedCullPass(
    gp::rdg::RDGBuilder& builder,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* const shadedView,
    const CullingData& culling,
    const gp::UInt32 viewCount
) noexcept
{
    constexpr gp::UInt32 kRecordStride = static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagInstanceRecord));
    const gp::UInt32 recordCapacity = gp::math::max(culling.dagInstanceCount, 1u);
    ClusterDagSeedCullShaderParams shaderParams{};
    shaderParams.globals.seedParams[0] = culling.dagInstanceCount;
    shaderParams.globals.seedParams[1] = viewCount;
    shaderParams.globals.seedParams[2] = culling.dagSeedMaskWordCount;
    shaderParams.gDagInstances =
        builder.createSRV(culling.dagSourceInstances, makeStructuredBufferSRVDesc(kRecordStride, recordCapacity));
    shaderParams.gCandidateMask = builder.createSRV(
        culling.dagSeedMask, makeStructuredBufferSRVDesc(kUintStride, gp::math::max(culling.dagSeedMaskWordCount, 1u))
    );
    shaderParams.gOutDagInstances =
        builder.createUAV(culling.dagInstances, makeStructuredBufferUAVDesc(kRecordStride, recordCapacity));
    shaderParams.gDagInstanceArgs = builder.createUAV(
        culling.dagInstanceArgs, makeStructuredBufferUAVDesc(kUintStride, kClusterDagQueueArgsUintCount)
    );
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "ClusterDagSeedCull",
        shaderParams,
        gp::rdg::RDGComputeShader{
          passResources.shaders, passResources.pipelines, shaders.seedCullShader, shaders.seedCullPipeline },
        gp::rdg::RDGGroupCount{ (shadedView != nullptr) ? (culling.dagInstanceCount + 63u) / 64u : 0u, 1u, 1u }
    ));
}

void addClusterDagTraversalPasses(
    gp::rdg::RDGBuilder& builder,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* const shadedView,
    const CullingData& culling,
    const ClusterDagViewSet& views,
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
            builder, passName, shaders, passResources, shadedView, culling, views, dispatchParams, buffers
        );
    }
}

void addClusterDagRetestClustersPass(
    gp::rdg::RDGBuilder& builder,
    const ClusterDagTraversalShaders& shaders,
    const PassResources& passResources,
    const ShadedView* const shadedView,
    const CullingData& culling,
    const ClusterDagViewSet& views,
    const ClusterDagTraverseParams& params
) noexcept
{
    if (!shaders.retestClustersShader.isValid() || !shaders.retestClustersPipeline.isValid())
    {
        return;
    }
    const gp::UInt32 visibleCapacity = culling.getVisibleClusterCapacity();
    ClusterDagRetestClustersShaderParams shaderParams{};
    shaderParams.globals = params;
    shaderParams.gHZB = views.hzb;
    shaderParams.gPointClampSampler = shaders.pointClampSampler;
    shaderParams.gInOccludedClusters = builder.createSRV(
        culling.pass1OccludedDagClusters,
        makeStructuredBufferSRVDesc(kOccludedClusterStride, culling.maxVisibleClusters)
    );
    shaderParams.gInOccludedClusterArgs = builder.createSRV(
        culling.pass1OccludedDagClusterArgs, makeStructuredBufferSRVDesc(kUintStride, kClusterDagQueueArgsUintCount)
    );
    shaderParams.gWorldFromLocal = builder.createSRV(
        culling.getGpuScene(GpuSceneBuffer::WorldFromLocal),
        makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity)
    );
    shaderParams.gInstanceData = builder.createSRV(
        culling.getGpuScene(GpuSceneBuffer::InstanceData),
        makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
    );
    shaderParams.gInstancePayload = builder.createSRV(
        culling.instancePayload,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(GpuSceneInstancePayloadElement)), culling.instancePayloadCapacity
        )
    );
    shaderParams.gMeshlets = builder.createSRV(
        culling.meshlets,
        makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::Meshlet), culling.meshletCapacity)
    );
    shaderParams.gMeshletBounds = builder.createSRV(
        culling.meshletBounds,
        makeStructuredBufferSRVDesc(GeometryPool::getArenaStride(GeometryArena::MeshletBounds), culling.meshletCapacity)
    );
    shaderParams.gDagInstances = builder.createSRV(
        culling.dagInstances,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagInstanceRecord)),
            gp::math::max(culling.dagInstanceCount, 1u)
        )
    );
    shaderParams.gPackedViews =
        builder.createSRV(views.buffer, makeStructuredBufferSRVDesc(kPackedViewStride, gp::math::max(views.count, 1u)));
    shaderParams.gVisibleClusters = builder.createUAV(
        culling.visibleClusters,
        makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), visibleCapacity)
    );
    shaderParams.gClusterIndirectArgs = builder.createUAV(
        culling.clusterIndirectArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, visibleCapacity)
    );
    shaderParams.gClusterIndirectCounts = builder.createUAV(
        culling.clusterIndirectCounts, makeStructuredBufferUAVDesc(kUintStride, kClusterDagCountSlotCount)
    );
    shaderParams.gDagStats =
        builder.createUAV(culling.clusterStats, makeStructuredBufferUAVDesc(kUintStride, kClusterDagStatsCounterCount));
    shaderParams.gSwClusterIndices = builder.createUAV(
        culling.swClusterIndices, makeStructuredBufferUAVDesc(kUintStride, culling.maxVisibleClusters)
    );
    shaderParams.gSwIndirectArgs = builder.createUAV(
        culling.swIndirectArgs, makeStructuredBufferUAVDesc(kUintStride, kSwClusterIndirectArgsUintCount)
    );
    shaderParams.gDisoccludedClusterArgs = builder.createUAV(
        culling.disoccludedClusterArgs, makeStructuredBufferUAVDesc(kClusterIndirectStride, culling.maxVisibleClusters)
    );
    shaderParams.gDisoccludedSwClusterIndices = builder.createUAV(
        culling.disoccludedSwClusterIndices, makeStructuredBufferUAVDesc(kUintStride, culling.maxVisibleClusters)
    );
    shaderParams.gGpuMessages =
        builder.createUAV(culling.gpuMessages, makeStructuredBufferUAVDesc(kUintStride, kGpuMessageBufferWords));

    static_cast<void>(gp::rdg::addIndirectComputePass(
        builder,
        "ClusterDagRetestClustersPass2",
        shaderParams,
        gp::rdg::RDGComputeShader{ passResources.shaders,
                                   passResources.pipelines,
                                   shaders.retestClustersShader,
                                   shaders.retestClustersPipeline },
        gp::rdg::RDGIndirectDispatch{ (shadedView != nullptr) ? culling.pass1OccludedDagClusterArgs : RDGBufferHandle{},
                                      0u },
        RDGPassFlags::NeverCull
    ));
}

}   // namespace gp::renderer::deferred
