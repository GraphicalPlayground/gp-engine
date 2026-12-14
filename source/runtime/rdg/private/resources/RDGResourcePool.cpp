// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/RDGResourcePool.hpp"
#include "commands/CommandListBase.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "execution/RDGWorkerCommandPool.hpp"
#include "resources/RDGTransientAllocator.hpp"
#include <utility>

namespace gp::rdg
{

RDGRenderTargetPool::RDGRenderTargetPool(const gp::UInt32 evictFrameAge) noexcept
    : m_evictFrameAge(evictFrameAge)
{}

RDGRenderTargetPool::~RDGRenderTargetPool() noexcept
{
    shutdown();
}

void RDGRenderTargetPool::beginFrame(const gp::UInt64 frameIndex) noexcept
{
    m_currentFrame = frameIndex;
}

gp::UInt32 RDGRenderTargetPool::endFrame() noexcept
{
    gp::InlineVector<RDGPooledTextureHandle, 16u> toEvict;

    const gp::UInt32 count = static_cast<gp::UInt32>(m_entries.size());
    for (gp::UInt32 denseIdx = 0u; denseIdx < count; ++denseIdx)
    {
        Entry& entry = m_entries.data()[denseIdx];
        if (entry.inUseThisFrame)
        {
            entry.inUseThisFrame = false;
        }

        if (!entry.inUseThisFrame && entry.externalRefCount == 0u && m_currentFrame >= entry.lastUsedFrame)
        {
            const gp::UInt64 unusedFrames = m_currentFrame - entry.lastUsedFrame;
            if (unusedFrames >= static_cast<gp::UInt64>(m_evictFrameAge))
            {
                toEvict.pushBack(m_entries.handleAtDenseIndex(denseIdx));
            }
        }
    }

    gp::UInt32 evictedCount = 0u;
    for (const RDGPooledTextureHandle staleHandle: toEvict)
    {
        if (m_entries.erase(staleHandle))
        {
            ++evictedCount;
            ++m_evictions;
        }
    }

    return evictedCount;
}

void RDGRenderTargetPool::shutdown() noexcept
{
    m_entries.reset();
    m_currentFrame = 0ULL;
    m_cacheHits = 0ULL;
    m_cacheMisses = 0ULL;
    m_evictions = 0ULL;
}

rhi::resource::Texture* RDGRenderTargetPool::acquire(
    rhi::command::CommandListBase& cmdList,
    const rhi::resource::TextureCreateDesc& createDesc,
    RDGPooledTextureHandle& outHandle
) noexcept
{
    outHandle = RDGPooledTextureHandle::invalid();

    const rhi::resource::TextureDesc& targetDesc = createDesc;
    const gp::UInt64 targetHash = targetDesc.getHash();

    // Scan contiguous dense pool entries for an idle, non-extracted exact descriptor match.
    const gp::UInt32 count = static_cast<gp::UInt32>(m_entries.size());
    for (gp::UInt32 denseIdx = 0u; denseIdx < count; ++denseIdx)
    {
        Entry& entry = m_entries.data()[denseIdx];
        if (entry.inUseThisFrame || entry.externalRefCount > 0u || entry.descHash != targetHash)
        {
            continue;
        }

        if (entry.desc == targetDesc)
        {
            entry.inUseThisFrame = true;
            entry.lastUsedFrame = m_currentFrame;
            ++m_cacheHits;
            outHandle = m_entries.handleAtDenseIndex(denseIdx);
            return entry.texture.get();
        }
    }

    // Cache miss: allocate a new GPU texture through the active RHI backend.
    // Create in the exact state the pool records so the backend's tracked state and the pool never disagree.
    const rhi::sync::ResourceAccess resolvedInitialAccess =
        (createDesc.initialState != rhi::sync::ResourceAccess::Unknown)
            ? createDesc.initialState
            : rhi::resource::getDefaultResourceState(createDesc.flags, false);
    rhi::resource::TextureCreateDesc resolvedDesc = createDesc;
    resolvedDesc.initialState = resolvedInitialAccess;
    rhi::resource::TextureRef newTexture = cmdList.createTexture(resolvedDesc);
    if (!newTexture.isValid()) [[unlikely]]
    {
        return nullptr;
    }

    Entry newEntry{};
    newEntry.desc = targetDesc;
    newEntry.descHash = targetHash;
    newEntry.texture = std::move(newTexture);
    newEntry.lastAccess = resolvedInitialAccess;
    newEntry.lastPipeline = rhi::sync::PipelineStage::Graphics;
    newEntry.lastUsedFrame = m_currentFrame;
    newEntry.externalRefCount = 0u;
    newEntry.inUseThisFrame = true;

    const RDGPooledTextureHandle handle = m_entries.insert(std::move(newEntry));
    if (!handle.isValid()) [[unlikely]]
    {
        return nullptr;
    }

    ++m_cacheMisses;
    outHandle = handle;
    return m_entries[handle].texture.get();
}

bool RDGRenderTargetPool::extract(
    const RDGPooledTextureHandle handle,
    const rhi::sync::ResourceAccess finalAccess,
    const rhi::sync::PipelineStage finalPipeline
) noexcept
{
    Entry* const entry = m_entries.get(handle);
    if (entry == nullptr) [[unlikely]]
    {
        return false;
    }

    ++entry->externalRefCount;
    entry->lastAccess = finalAccess;
    entry->lastPipeline = finalPipeline;
    entry->lastUsedFrame = m_currentFrame;
    return true;
}

bool RDGRenderTargetPool::retainExtracted(const RDGPooledTextureHandle handle) noexcept
{
    Entry* const entry = m_entries.get(handle);
    if (entry == nullptr) [[unlikely]]
    {
        return false;
    }

    ++entry->externalRefCount;
    entry->lastUsedFrame = m_currentFrame;
    return true;
}

bool RDGRenderTargetPool::releaseExtracted(const RDGPooledTextureHandle handle) noexcept
{
    Entry* const entry = m_entries.get(handle);
    if (entry == nullptr || entry->externalRefCount == 0u) [[unlikely]]
    {
        return false;
    }

    --entry->externalRefCount;
    entry->lastUsedFrame = m_currentFrame;
    return true;
}

bool RDGRenderTargetPool::updateTrackedState(
    const RDGPooledTextureHandle handle, const rhi::sync::ResourceAccess access, const rhi::sync::PipelineStage pipeline
) noexcept
{
    Entry* const entry = m_entries.get(handle);
    if (entry == nullptr) [[unlikely]]
    {
        return false;
    }

    entry->lastAccess = access;
    entry->lastPipeline = pipeline;
    return true;
}

rhi::resource::Texture* RDGRenderTargetPool::resolve(const RDGPooledTextureHandle handle) const noexcept
{
    const Entry* const entry = m_entries.get(handle);
    return (entry != nullptr) ? entry->texture.get() : nullptr;
}

rhi::sync::ResourceAccess RDGRenderTargetPool::getLastAccess(const RDGPooledTextureHandle handle) const noexcept
{
    const Entry* const entry = m_entries.get(handle);
    return (entry != nullptr) ? entry->lastAccess : rhi::sync::ResourceAccess::Unknown;
}

rhi::sync::PipelineStage RDGRenderTargetPool::getLastPipeline(const RDGPooledTextureHandle handle) const noexcept
{
    const Entry* const entry = m_entries.get(handle);
    return (entry != nullptr) ? entry->lastPipeline : rhi::sync::PipelineStage::Graphics;
}

bool RDGRenderTargetPool::isValid(const RDGPooledTextureHandle handle) const noexcept
{
    return m_entries.isValid(handle);
}

bool RDGRenderTargetPool::isExtracted(const RDGPooledTextureHandle handle) const noexcept
{
    const Entry* const entry = m_entries.get(handle);
    return (entry != nullptr) && (entry->externalRefCount > 0u);
}

void RDGRenderTargetPool::setEvictFrameAge(const gp::UInt32 evictFrameAge) noexcept
{
    m_evictFrameAge = evictFrameAge;
}

gp::UInt32 RDGRenderTargetPool::getEvictFrameAge() const noexcept
{
    return m_evictFrameAge;
}

gp::UInt32 RDGRenderTargetPool::getPooledCount() const noexcept
{
    return static_cast<gp::UInt32>(m_entries.size());
}

gp::UInt32 RDGRenderTargetPool::getActiveCount() const noexcept
{
    gp::UInt32 activeCount = 0u;
    for (const Entry& entry: m_entries)
    {
        if (entry.inUseThisFrame)
        {
            ++activeCount;
        }
    }
    return activeCount;
}

gp::UInt32 RDGRenderTargetPool::getExtractedCount() const noexcept
{
    gp::UInt32 extractedCount = 0u;
    for (const Entry& entry: m_entries)
    {
        if (entry.externalRefCount > 0u)
        {
            ++extractedCount;
        }
    }
    return extractedCount;
}

gp::UInt64 RDGRenderTargetPool::getCacheHits() const noexcept
{
    return m_cacheHits;
}

gp::UInt64 RDGRenderTargetPool::getCacheMisses() const noexcept
{
    return m_cacheMisses;
}

gp::UInt64 RDGRenderTargetPool::getEvictionCount() const noexcept
{
    return m_evictions;
}

RDGBufferPool::RDGBufferPool(const gp::UInt32 evictFrameAge) noexcept
    : m_evictFrameAge(evictFrameAge)
{}

RDGBufferPool::~RDGBufferPool() noexcept
{
    shutdown();
}

void RDGBufferPool::beginFrame(const gp::UInt64 frameIndex) noexcept
{
    m_currentFrame = frameIndex;
}

gp::UInt32 RDGBufferPool::endFrame() noexcept
{
    gp::InlineVector<RDGPooledBufferHandle, 16u> toEvict;

    const gp::UInt32 count = static_cast<gp::UInt32>(m_entries.size());
    for (gp::UInt32 denseIdx = 0u; denseIdx < count; ++denseIdx)
    {
        Entry& entry = m_entries.data()[denseIdx];
        if (entry.inUseThisFrame)
        {
            entry.inUseThisFrame = false;
        }

        if (!entry.inUseThisFrame && entry.externalRefCount == 0u && m_currentFrame >= entry.lastUsedFrame)
        {
            const gp::UInt64 unusedFrames = m_currentFrame - entry.lastUsedFrame;
            if (unusedFrames >= static_cast<gp::UInt64>(m_evictFrameAge))
            {
                toEvict.pushBack(m_entries.handleAtDenseIndex(denseIdx));
            }
        }
    }

    gp::UInt32 evictedCount = 0u;
    for (const RDGPooledBufferHandle staleHandle: toEvict)
    {
        if (m_entries.erase(staleHandle))
        {
            ++evictedCount;
            ++m_evictions;
        }
    }

    return evictedCount;
}

void RDGBufferPool::shutdown() noexcept
{
    m_entries.reset();
    m_currentFrame = 0ULL;
    m_cacheHits = 0ULL;
    m_cacheMisses = 0ULL;
    m_evictions = 0ULL;
}

rhi::resource::Buffer* RDGBufferPool::acquire(
    rhi::command::CommandListBase& cmdList,
    const rhi::resource::BufferCreateDesc& createDesc,
    RDGPooledBufferHandle& outHandle
) noexcept
{
    outHandle = RDGPooledBufferHandle::invalid();

    const rhi::resource::BufferDesc& targetDesc = createDesc;
    const gp::UInt64 targetHash = targetDesc.getHash();

    const gp::UInt32 count = static_cast<gp::UInt32>(m_entries.size());
    for (gp::UInt32 denseIdx = 0u; denseIdx < count; ++denseIdx)
    {
        Entry& entry = m_entries.data()[denseIdx];
        if (entry.inUseThisFrame || entry.externalRefCount > 0u || entry.descHash != targetHash)
        {
            continue;
        }

        if (entry.desc == targetDesc)
        {
            entry.inUseThisFrame = true;
            entry.lastUsedFrame = m_currentFrame;
            ++m_cacheHits;
            outHandle = m_entries.handleAtDenseIndex(denseIdx);
            return entry.buffer.get();
        }
    }

    // Create in the exact state the pool records so the backend's tracked state and the pool never disagree.
    const rhi::sync::ResourceAccess resolvedInitialAccess =
        (createDesc.initialState != rhi::sync::ResourceAccess::Unknown)
            ? createDesc.initialState
            : rhi::resource::getDefaultResourceState(createDesc.usage, false);
    rhi::resource::BufferCreateDesc resolvedDesc = createDesc;
    resolvedDesc.initialState = resolvedInitialAccess;
    rhi::resource::BufferRef newBuffer = cmdList.createBuffer(resolvedDesc);
    if (!newBuffer.isValid()) [[unlikely]]
    {
        return nullptr;
    }

    Entry newEntry{};
    newEntry.desc = targetDesc;
    newEntry.descHash = targetHash;
    newEntry.buffer = std::move(newBuffer);
    newEntry.lastAccess = resolvedInitialAccess;
    newEntry.lastPipeline = rhi::sync::PipelineStage::Graphics;
    newEntry.lastUsedFrame = m_currentFrame;
    newEntry.externalRefCount = 0u;
    newEntry.inUseThisFrame = true;

    const RDGPooledBufferHandle handle = m_entries.insert(std::move(newEntry));
    if (!handle.isValid()) [[unlikely]]
    {
        return nullptr;
    }

    ++m_cacheMisses;
    outHandle = handle;
    return m_entries[handle].buffer.get();
}

bool RDGBufferPool::extract(
    const RDGPooledBufferHandle handle,
    const rhi::sync::ResourceAccess finalAccess,
    const rhi::sync::PipelineStage finalPipeline
) noexcept
{
    Entry* const entry = m_entries.get(handle);
    if (entry == nullptr) [[unlikely]]
    {
        return false;
    }

    ++entry->externalRefCount;
    entry->lastAccess = finalAccess;
    entry->lastPipeline = finalPipeline;
    entry->lastUsedFrame = m_currentFrame;
    return true;
}

bool RDGBufferPool::retainExtracted(const RDGPooledBufferHandle handle) noexcept
{
    Entry* const entry = m_entries.get(handle);
    if (entry == nullptr) [[unlikely]]
    {
        return false;
    }

    ++entry->externalRefCount;
    entry->lastUsedFrame = m_currentFrame;
    return true;
}

bool RDGBufferPool::releaseExtracted(const RDGPooledBufferHandle handle) noexcept
{
    Entry* const entry = m_entries.get(handle);
    if (entry == nullptr || entry->externalRefCount == 0u) [[unlikely]]
    {
        return false;
    }

    --entry->externalRefCount;
    entry->lastUsedFrame = m_currentFrame;
    return true;
}

bool RDGBufferPool::updateTrackedState(
    const RDGPooledBufferHandle handle, const rhi::sync::ResourceAccess access, const rhi::sync::PipelineStage pipeline
) noexcept
{
    Entry* const entry = m_entries.get(handle);
    if (entry == nullptr) [[unlikely]]
    {
        return false;
    }

    entry->lastAccess = access;
    entry->lastPipeline = pipeline;
    return true;
}

rhi::resource::Buffer* RDGBufferPool::resolve(const RDGPooledBufferHandle handle) const noexcept
{
    const Entry* const entry = m_entries.get(handle);
    return (entry != nullptr) ? entry->buffer.get() : nullptr;
}

rhi::sync::ResourceAccess RDGBufferPool::getLastAccess(const RDGPooledBufferHandle handle) const noexcept
{
    const Entry* const entry = m_entries.get(handle);
    return (entry != nullptr) ? entry->lastAccess : rhi::sync::ResourceAccess::Unknown;
}

rhi::sync::PipelineStage RDGBufferPool::getLastPipeline(const RDGPooledBufferHandle handle) const noexcept
{
    const Entry* const entry = m_entries.get(handle);
    return (entry != nullptr) ? entry->lastPipeline : rhi::sync::PipelineStage::Graphics;
}

bool RDGBufferPool::isValid(const RDGPooledBufferHandle handle) const noexcept
{
    return m_entries.isValid(handle);
}

bool RDGBufferPool::isExtracted(const RDGPooledBufferHandle handle) const noexcept
{
    const Entry* const entry = m_entries.get(handle);
    return (entry != nullptr) && (entry->externalRefCount > 0u);
}

void RDGBufferPool::setEvictFrameAge(const gp::UInt32 evictFrameAge) noexcept
{
    m_evictFrameAge = evictFrameAge;
}

gp::UInt32 RDGBufferPool::getEvictFrameAge() const noexcept
{
    return m_evictFrameAge;
}

gp::UInt32 RDGBufferPool::getPooledCount() const noexcept
{
    return static_cast<gp::UInt32>(m_entries.size());
}

gp::UInt32 RDGBufferPool::getActiveCount() const noexcept
{
    gp::UInt32 activeCount = 0u;
    for (const Entry& entry: m_entries)
    {
        if (entry.inUseThisFrame)
        {
            ++activeCount;
        }
    }
    return activeCount;
}

gp::UInt32 RDGBufferPool::getExtractedCount() const noexcept
{
    gp::UInt32 extractedCount = 0u;
    for (const Entry& entry: m_entries)
    {
        if (entry.externalRefCount > 0u)
        {
            ++extractedCount;
        }
    }
    return extractedCount;
}

gp::UInt64 RDGBufferPool::getCacheHits() const noexcept
{
    return m_cacheHits;
}

gp::UInt64 RDGBufferPool::getCacheMisses() const noexcept
{
    return m_cacheMisses;
}

gp::UInt64 RDGBufferPool::getEvictionCount() const noexcept
{
    return m_evictions;
}

RDGResourcePool::RDGResourcePool(const gp::UInt32 evictFrameAge) noexcept
    : m_texturePool(evictFrameAge)
    , m_bufferPool(evictFrameAge)
    , m_transientAllocator(gp::makeUnique<RDGTransientAllocator>(evictFrameAge))
{}

RDGResourcePool::~RDGResourcePool() noexcept
{
    shutdown();
}

void RDGResourcePool::beginFrame(const gp::UInt64 frameIndex) noexcept
{
    m_texturePool.beginFrame(frameIndex);
    m_bufferPool.beginFrame(frameIndex);
    m_transientAllocator->beginFrame(frameIndex);
}

gp::UInt32 RDGResourcePool::endFrame() noexcept
{
    return m_texturePool.endFrame() + m_bufferPool.endFrame() + m_transientAllocator->endFrame();
}

void RDGResourcePool::shutdown() noexcept
{
    m_texturePool.shutdown();
    m_bufferPool.shutdown();
    m_transientAllocator->shutdown();
    m_workerCommandPool.reset();
}

void RDGResourcePool::setEvictFrameAge(const gp::UInt32 evictFrameAge) noexcept
{
    m_texturePool.setEvictFrameAge(evictFrameAge);
    m_bufferPool.setEvictFrameAge(evictFrameAge);
    m_transientAllocator->setEvictFrameAge(evictFrameAge);
}

rhi::resource::Texture* RDGResourcePool::acquireTexture(
    rhi::command::CommandListBase& cmdList,
    const rhi::resource::TextureCreateDesc& createDesc,
    RDGPooledTextureHandle& outHandle
) noexcept
{
    return m_texturePool.acquire(cmdList, createDesc, outHandle);
}

rhi::resource::Buffer* RDGResourcePool::acquireBuffer(
    rhi::command::CommandListBase& cmdList,
    const rhi::resource::BufferCreateDesc& createDesc,
    RDGPooledBufferHandle& outHandle
) noexcept
{
    return m_bufferPool.acquire(cmdList, createDesc, outHandle);
}

bool RDGResourcePool::extractTexture(
    const RDGPooledTextureHandle handle,
    const rhi::sync::ResourceAccess finalAccess,
    const rhi::sync::PipelineStage finalPipeline
) noexcept
{
    return m_texturePool.extract(handle, finalAccess, finalPipeline);
}

bool RDGResourcePool::extractBuffer(
    const RDGPooledBufferHandle handle,
    const rhi::sync::ResourceAccess finalAccess,
    const rhi::sync::PipelineStage finalPipeline
) noexcept
{
    return m_bufferPool.extract(handle, finalAccess, finalPipeline);
}

bool RDGResourcePool::releaseExtractedTexture(const RDGPooledTextureHandle handle) noexcept
{
    return m_texturePool.releaseExtracted(handle);
}

bool RDGResourcePool::releaseExtractedBuffer(const RDGPooledBufferHandle handle) noexcept
{
    return m_bufferPool.releaseExtracted(handle);
}

rhi::resource::Texture* RDGResourcePool::resolveTexture(const RDGPooledTextureHandle handle) const noexcept
{
    return m_texturePool.resolve(handle);
}

rhi::resource::Buffer* RDGResourcePool::resolveBuffer(const RDGPooledBufferHandle handle) const noexcept
{
    return m_bufferPool.resolve(handle);
}

RDGRenderTargetPool& RDGResourcePool::getTexturePool() noexcept
{
    return m_texturePool;
}

const RDGRenderTargetPool& RDGResourcePool::getTexturePool() const noexcept
{
    return m_texturePool;
}

RDGBufferPool& RDGResourcePool::getBufferPool() noexcept
{
    return m_bufferPool;
}

const RDGBufferPool& RDGResourcePool::getBufferPool() const noexcept
{
    return m_bufferPool;
}

RDGTransientAllocator& RDGResourcePool::getTransientAllocator() noexcept
{
    return *m_transientAllocator;
}

RDGWorkerCommandPool& RDGResourcePool::getWorkerCommandPool(const gp::UInt32 workerSlotCount) noexcept
{
    if (!m_workerCommandPool.isValid() || m_workerCommandPool->getWorkerSlotCount() != workerSlotCount)
    {
        m_workerCommandPool = gp::makeUnique<RDGWorkerCommandPool>(workerSlotCount);
    }
    return *m_workerCommandPool;
}

RDGResourcePoolStats RDGResourcePool::getStats() const noexcept
{
    RDGResourcePoolStats stats{};
    stats.pooledTextureCount = m_texturePool.getPooledCount();
    stats.activeTextureCount = m_texturePool.getActiveCount();
    stats.extractedTextureCount = m_texturePool.getExtractedCount();
    stats.pooledBufferCount = m_bufferPool.getPooledCount();
    stats.activeBufferCount = m_bufferPool.getActiveCount();
    stats.extractedBufferCount = m_bufferPool.getExtractedCount();
    stats.textureCacheHits = m_texturePool.getCacheHits();
    stats.textureCacheMisses = m_texturePool.getCacheMisses();
    stats.textureEvictions = m_texturePool.getEvictionCount();
    stats.bufferCacheHits = m_bufferPool.getCacheHits();
    stats.bufferCacheMisses = m_bufferPool.getCacheMisses();
    stats.bufferEvictions = m_bufferPool.getEvictionCount();
    return stats;
}

}   // namespace gp::rdg
