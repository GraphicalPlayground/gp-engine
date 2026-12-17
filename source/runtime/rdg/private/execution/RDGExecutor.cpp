// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/RDGTypes.hpp"
#include "diagnostics/Assert.hpp"   // IWYU pragma: keep
#include "execution/RDGParallelExecutor.hpp"
#include "execution/RDGWorkerCommandPool.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "sync/Transition.hpp"   // IWYU pragma: keep
#include "threading/jobs/JobSystem.hpp"
#include "validation/RDGDebugModes.hpp"
#include "validation/RDGValidation.hpp"

namespace gp::rdg
{

rhi::resource::Texture* RDGResourceResolver::getTexture(const RDGTextureHandle texture) const noexcept
{
    const RDGTextureNode* const node = m_builder->getTextureNode(texture);
    return (node != nullptr && isAccessAllowed(RDGResourceKind::Texture, texture.getIndex())) ? node->physicalTexture
                                                                                              : nullptr;
}

rhi::resource::Buffer* RDGResourceResolver::getBuffer(const RDGBufferHandle buffer) const noexcept
{
    const RDGBufferNode* const node = m_builder->getBufferNode(buffer);
    return (node != nullptr && isAccessAllowed(RDGResourceKind::Buffer, buffer.getIndex())) ? node->physicalBuffer
                                                                                            : nullptr;
}

rhi::resource::RayTracingAccelerationStructure*
    RDGResourceResolver::getAccelStruct(const RDGAccelStructHandle accelStruct) const noexcept
{
    const RDGAccelStructNode* const node = m_builder->getAccelStructNode(accelStruct);
    return (node != nullptr && isAccessAllowed(RDGResourceKind::AccelStruct, accelStruct.getIndex()))
               ? node->physicalAccelStruct
               : nullptr;
}

rhi::view::ShaderResourceView* RDGResourceResolver::getSRV(const RDGSRVHandle srv) const noexcept
{
    const RDGViewNode* const node = m_builder->getViewNode(srv);
    return (node != nullptr && isAccessAllowed(node->parentKind, node->parentIndex)) ? node->physicalSRV : nullptr;
}

rhi::view::UnorderedAccessView* RDGResourceResolver::getUAV(const RDGUAVHandle uav) const noexcept
{
    const RDGViewNode* const node = m_builder->getViewNode(uav);
    return (node != nullptr && isAccessAllowed(node->parentKind, node->parentIndex)) ? node->physicalUAV : nullptr;
}

bool RDGResourceResolver::isAccessAllowed(
    const RDGResourceKind resourceKind, const gp::UInt32 resourceIndex
) const noexcept
{
#if GP_ENABLE_RDG_VALIDATION
    return m_pass == nullptr || checkResourceDeclaredByPass(*m_builder, *m_pass, resourceKind, resourceIndex);
#else
    static_cast<void>(resourceKind);
    static_cast<void>(resourceIndex);
    return true;
#endif
}

void RDGBuilder::commitReservedBuffers(rhi::command::CommandListImmediate& cmdList) noexcept
{
    // Walks nodes, not live passes: a commit is never culled with the passes that would have touched the buffer.
    for (gp::UInt32 i = 0u; i < m_buffers.count; ++i)
    {
        RDGBufferNode& node = m_buffers.data[i];
        if (!node.hasReservedCommit || node.physicalBuffer == nullptr)
        {
            continue;
        }
        const gp::UInt64 requested = (node.reservedCommitFn != nullptr)
                                         ? node.reservedCommitFn(node.reservedCommitUserData)
                                         : node.reservedCommitSize;
        const gp::UInt64 reservedSize = static_cast<gp::UInt64>(node.desc.size);
        const gp::UInt64 commitSize = (requested < reservedSize) ? requested : reservedSize;
        // Same access on both sides: the barrier only orders the bind; the graph's own transitions follow.
        cmdList.transition(
            rhi::sync::TransitionInfo(
                node.physicalBuffer, node.initialAccess, node.initialAccess, rhi::sync::CommitResourceInfo(commitSize)
            )
        );
        node.hasReservedCommit = false;
    }
}

bool RDGBuilder::execute(rhi::command::CommandListImmediate& cmdList, gp::thread::JobSystem* const jobSystem) noexcept
{
    GP_CHECKF(m_recordingPass == nullptr, "RDGBuilder::execute() called from inside a pass setup callback.");
    if (m_executablePool == nullptr || m_recordingPass != nullptr)
    {
        return false;
    }

    RDGResourcePool& pool = *m_executablePool;
    m_executablePool = nullptr;

    const RDGResourceResolver resolver(*this);
    commitReservedBuffers(cmdList);
    beginSplitsBeforeFirstPass(cmdList, m_compiledGraph);
    bool recordedInParallel = false;
    if (jobSystem != nullptr && jobSystem->isInitialized())
    {
        RDGWorkerCommandPool& workerPool = pool.getWorkerCommandPool(jobSystem->getTotalWorkerSlotCount());
        workerPool.beginFrame(m_frameIndex);
        recordedInParallel = recordPassesInParallel(
            cmdList, jobSystem, workerPool, m_passes.data, m_compiledGraph, resolver, *m_frameArena
        );
    }
    if (!recordedInParallel)
    {
        // FlushGPU records one pass at a time and waits for the GPU after each, so a fault stops at its pass.
        const gp::thread::JobContext jobContext{};
        const gp::UInt32 liveCount = m_compiledGraph.livePassCount;
        const bool isFlushingEachPass = isDebugFlushGpuEnabled();
        const gp::UInt32 step = isFlushingEachPass ? 1u : liveCount;
        for (gp::UInt32 order = 0u; order < liveCount; order += step)
        {
            const gp::UInt32 endOrder = (liveCount - order > step) ? order + step : liveCount;
            recordPassRange(cmdList, m_passes.data, m_compiledGraph, resolver, jobContext, order, endOrder);
            if (isFlushingEachPass)
            {
                cmdList.blockUntilGPUIdle();
            }
        }
    }
    endSplitsBeforeEpilogue(cmdList, m_compiledGraph);
    releaseRecordedSplits(m_compiledGraph);
    if (m_compiledGraph.epilogueTransition != nullptr)
    {
        cmdList.beginTransition(m_compiledGraph.epilogueTransition);
        cmdList.endTransition(m_compiledGraph.epilogueTransition);
        m_compiledGraph.epilogueTransition = nullptr;
    }
    m_compiledGraph.epilogueTransitionInfos = {};

    // Compile already recorded each pooled end state; extraction pins the lease so later frames keep the contents.
    for (gp::UInt32 i = 0u; i < m_textures.count; ++i)
    {
        RDGTextureNode& node = m_textures.data[i];
        if (node.lifetime != RDGResourceLifetime::Extracted || !node.pooledHandle.isValid())
        {
            continue;
        }
        RDGRenderTargetPool& texturePool = pool.getTexturePool();
        if (pool.extractTexture(
                node.pooledHandle,
                texturePool.getLastAccess(node.pooledHandle),
                texturePool.getLastPipeline(node.pooledHandle)
            ) &&
            node.extractionTarget != nullptr)
        {
            *node.extractionTarget = node.pooledHandle;
        }
    }
    for (gp::UInt32 i = 0u; i < m_buffers.count; ++i)
    {
        RDGBufferNode& node = m_buffers.data[i];
        if (node.lifetime != RDGResourceLifetime::Extracted || !node.pooledHandle.isValid())
        {
            continue;
        }
        RDGBufferPool& bufferPool = pool.getBufferPool();
        if (pool.extractBuffer(
                node.pooledHandle,
                bufferPool.getLastAccess(node.pooledHandle),
                bufferPool.getLastPipeline(node.pooledHandle)
            ) &&
            node.extractionTarget != nullptr)
        {
            *node.extractionTarget = node.pooledHandle;
        }
    }
    return true;
}

}   // namespace gp::rdg
