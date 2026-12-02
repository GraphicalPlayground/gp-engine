// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "commands/CommandListImmediate.hpp"
#include "diagnostics/Assert.hpp"   // IWYU pragma: keep
#include "RDGBuilder.hpp"
#include "RDGResourcePool.hpp"
#include "RDGResourceResolver.hpp"
#include "RDGTypes.hpp"
#include "sync/Transition.hpp"
#include "threading/jobs/JobSystemTypes.hpp"

namespace gp::rdg
{

namespace
{

/// @brief Records a compiled single-queue transition and hands its ownership to the command list.
/// @details Begin and end are recorded back to back (split barriers go through `RDGSplitTransition` instead); the
///          command list marks both halves when it executes, which frees the transition. Clearing the slot stops
///          `endGraph()` from retiring it a second time.
/// @param[in,out] cmdList Command list receiving the barrier.
/// @param[in,out] transition Compiled transition slot; reset to `nullptr`.
void recordTransition(rhi::command::CommandListImmediate& cmdList, rhi::sync::Transition*& transition) noexcept
{
    if (transition == nullptr)
    {
        return;
    }
    cmdList.beginTransition(transition);
    cmdList.endTransition(transition);
    transition = nullptr;
}

}   // namespace

rhi::resource::Texture* RDGResourceResolver::getTexture(const RDGTextureHandle texture) const noexcept
{
    const RDGTextureNode* const node = m_builder->getTextureNode(texture);
    return (node != nullptr) ? node->physicalTexture : nullptr;
}

rhi::resource::Buffer* RDGResourceResolver::getBuffer(const RDGBufferHandle buffer) const noexcept
{
    const RDGBufferNode* const node = m_builder->getBufferNode(buffer);
    return (node != nullptr) ? node->physicalBuffer : nullptr;
}

rhi::resource::RayTracingAccelerationStructure*
    RDGResourceResolver::getAccelStruct(const RDGAccelStructHandle accelStruct) const noexcept
{
    const RDGAccelStructNode* const node = m_builder->getAccelStructNode(accelStruct);
    return (node != nullptr) ? node->physicalAccelStruct : nullptr;
}

rhi::view::ShaderResourceView* RDGResourceResolver::getSRV(const RDGSRVHandle srv) const noexcept
{
    const RDGViewNode* const node = m_builder->getViewNode(srv);
    return (node != nullptr) ? node->physicalSRV : nullptr;
}

rhi::view::UnorderedAccessView* RDGResourceResolver::getUAV(const RDGUAVHandle uav) const noexcept
{
    const RDGViewNode* const node = m_builder->getViewNode(uav);
    return (node != nullptr) ? node->physicalUAV : nullptr;
}

bool RDGBuilder::execute(rhi::command::CommandListImmediate& cmdList) noexcept
{
    GP_CHECKF(m_recordingPass == nullptr, "RDGBuilder::execute() called from inside a pass setup callback.");
    if (m_executablePool == nullptr || m_recordingPass != nullptr)
    {
        return false;
    }

    RDGResourcePool& pool = *m_executablePool;
    m_executablePool = nullptr;

    const RDGResourceResolver resolver(*this);
    const gp::thread::JobContext jobContext{};
    const RDGPassExecutionContext execContext{ .cmdList = cmdList, .resources = resolver, .jobContext = jobContext };

    // Splits are sorted by end order; `splitBeginOrder` walks them by begin order. Each half is recorded on its own
    // queue, so a queue-crossing split signals on the producer's queue (fork) and waits on the consumer's (join).
    RDGSplitTransition* const splits = m_compiledGraph.splitTransitions;
    const gp::UInt32* const splitBeginOrder = m_compiledGraph.splitBeginOrder;
    const gp::UInt32 splitCount = m_compiledGraph.splitTransitionCount;
    gp::UInt32 nextSplitEnd = 0u;
    gp::UInt32 nextSplitBegin = 0u;
    const auto endSplitsBefore = [&cmdList, splits, splitCount, &nextSplitEnd](const gp::UInt32 orderIndex) -> void
    {
        for (; nextSplitEnd < splitCount && splits[nextSplitEnd].endBeforeOrder == orderIndex; ++nextSplitEnd)
        {
            // The begin half was recorded earlier; once both are recorded the command list owns the transition.
            const rhi::command::CommandListScopedPipeline scope(cmdList, splits[nextSplitEnd].dstPipeline);
            cmdList.endTransition(splits[nextSplitEnd].transition);
            splits[nextSplitEnd].transition = nullptr;
        }
    };
    const auto beginSplitsAfter =
        [&cmdList, splits, splitBeginOrder, splitCount, &nextSplitBegin](const gp::UInt32 orderIndex) -> void
    {
        for (; nextSplitBegin < splitCount && splits[splitBeginOrder[nextSplitBegin]].beginAfterOrder == orderIndex;
             ++nextSplitBegin)
        {
            const RDGSplitTransition& split = splits[splitBeginOrder[nextSplitBegin]];
            const rhi::command::CommandListScopedPipeline scope(cmdList, split.srcPipeline);
            cmdList.beginTransition(split.transition);
        }
    };

    beginSplitsAfter(kInvalidPassOrder);
    for (gp::UInt32 orderIndex = 0u; orderIndex < m_compiledGraph.livePassCount; ++orderIndex)
    {
        RDGPassNode& pass = m_passes.data[m_compiledGraph.passOrder[orderIndex]];
        endSplitsBefore(orderIndex);
        const rhi::command::CommandListScopedPipeline passScope(cmdList, pass.pipeline);
        recordTransition(cmdList, pass.prologueTransition);
        pass.prologueTransitionInfos = {};

        const bool opensRenderPass = (pass.flags & RDGPassFlags::Raster) != RDGPassFlags::None &&
                                     (pass.flags & RDGPassFlags::SkipRenderPass) == RDGPassFlags::None;
        const bool isNextMerged = orderIndex + 1u < m_compiledGraph.livePassCount &&
                                  m_passes.data[m_compiledGraph.passOrder[orderIndex + 1u]].isMergedWithPrevious;
        if (opensRenderPass && !pass.isMergedWithPrevious)
        {
            cmdList.beginRenderPass(pass.renderPassInfo, pass.name.baseCString());
        }
        pass.executeFn(execContext, pass.payload);
        if (opensRenderPass && !isNextMerged)
        {
            cmdList.endRenderPass();
        }

        beginSplitsAfter(orderIndex);

        if (pass.destroyPayloadFn != nullptr)
        {
            pass.destroyPayloadFn(pass.payload);
            pass.destroyPayloadFn = nullptr;
        }
    }

    endSplitsBefore(m_compiledGraph.livePassCount);
    recordTransition(cmdList, m_compiledGraph.epilogueTransition);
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
