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

namespace gp::rdg
{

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
        const gp::thread::JobContext jobContext{};
        recordPassRange(
            cmdList, m_passes.data, m_compiledGraph, resolver, jobContext, 0u, m_compiledGraph.livePassCount
        );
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
