// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandForward.hpp"
#include "containers/handles/SlotMap.hpp"
#include "core/RDGHandle.hpp"
#include "core/ResourceForward.hpp"
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "memory/pointers/UniquePtr.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"   // IWYU pragma: export
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/BufferDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/TextureDesc.hpp"
#include "sync/SyncEnums.hpp"

namespace gp::rdg
{

class RDGTransientAllocator;
class RDGWorkerCommandPool;

/// @brief Cumulative and live diagnostic telemetry reported by `RDGResourcePool`.
struct RDGResourcePoolStats
{
    /// @brief Total resident textures currently stored in `RDGRenderTargetPool`.
    gp::UInt32 pooledTextureCount{ 0u };

    /// @brief Number of pooled textures currently leased by the active frame.
    gp::UInt32 activeTextureCount{ 0u };

    /// @brief Number of pooled textures pinned cross-frame as extracted resources.
    gp::UInt32 extractedTextureCount{ 0u };

    /// @brief Total resident buffers currently stored in `RDGBufferPool`.
    gp::UInt32 pooledBufferCount{ 0u };

    /// @brief Number of pooled buffers currently leased by the active frame.
    gp::UInt32 activeBufferCount{ 0u };

    /// @brief Number of pooled buffers pinned cross-frame as extracted resources.
    gp::UInt32 extractedBufferCount{ 0u };

    /// @brief Cumulative texture descriptor-match reuses from the pool.
    gp::UInt64 textureCacheHits{ 0ULL };

    /// @brief Cumulative new GPU texture creations on pool miss.
    gp::UInt64 textureCacheMisses{ 0ULL };

    /// @brief Cumulative idle textures evicted due to frame age.
    gp::UInt64 textureEvictions{ 0ULL };

    /// @brief Cumulative buffer descriptor-match reuses from the pool.
    gp::UInt64 bufferCacheHits{ 0ULL };

    /// @brief Cumulative new GPU buffer creations on pool miss.
    gp::UInt64 bufferCacheMisses{ 0ULL };

    /// @brief Cumulative idle buffers evicted due to frame age.
    gp::UInt64 bufferEvictions{ 0ULL };
};

/// @brief Descriptor-hashed frame-aged GPU texture pool backing Phase 1 RDG transients and extracted history targets.
/// @details Stores owning `rhi::resource::TextureRef` entries inside a generational `gp::SlotMap` addressed by 8-byte
///          `RDGPooledTextureHandle` values:
///          - **Zero Intra-Frame Aliasing:** Once an entry is leased during a frame (`inUseThisFrame = true`), it is
///            never handed out again within that same frame even if another transient requests the exact same
///            `TextureDesc`.
///          - **Cross-Frame Reuse:** Calling `endFrame()` releases frame leases so subsequent frames reuse resident
///            GPU textures with identical descriptors at zero allocation cost.
///          - **Extracted History Handoff:** Calling `extract()` increments `externalRefCount` and records the final
///            `(ResourceAccess, PipelineStage)` state, pinning the texture across frames until `releaseExtracted()`
///            returns it seamlessly to the reusable pool.
///          - **Age-Based Eviction:** Idle entries (`!inUseThisFrame && externalRefCount == 0`) untouched for at least
///            `evictFrameAge` frames (default `kDefaultPoolEvictFrameAge = 60`) are evicted on `endFrame()`.
/// @note Not thread-safe; accessed exclusively on the render thread during RDG Compile/Execute and frame boundaries.
class GP_RDG_API RDGRenderTargetPool final
{
private:
    /// @brief Resident pool slot record owning a physical RHI texture and its frame-age metadata.
    struct Entry
    {
        rhi::resource::TextureDesc desc{};
        gp::UInt64 descHash{ 0ULL };
        rhi::resource::TextureRef texture{};
        rhi::sync::ResourceAccess lastAccess{ rhi::sync::ResourceAccess::Discard };
        rhi::sync::PipelineStage lastPipeline{ rhi::sync::PipelineStage::Graphics };
        gp::UInt64 lastUsedFrame{ 0ULL };
        gp::UInt32 externalRefCount{ 0u };
        bool inUseThisFrame{ false };
    };

public:
    /// @brief Constructs an empty render-target pool using `evictFrameAge` frames before idle eviction.
    /// @param[in] evictFrameAge Number of unused frames before an idle texture is evicted (defaults to `60`).
    explicit RDGRenderTargetPool(gp::UInt32 evictFrameAge = kDefaultPoolEvictFrameAge) noexcept;

    /// @brief Destructor releasing all pooled `TextureRef` handles.
    ~RDGRenderTargetPool() noexcept;

    RDGRenderTargetPool(const RDGRenderTargetPool&) = delete;
    RDGRenderTargetPool& operator=(const RDGRenderTargetPool&) = delete;
    RDGRenderTargetPool(RDGRenderTargetPool&&) = delete;
    RDGRenderTargetPool& operator=(RDGRenderTargetPool&&) = delete;

public:
    /// @brief Advances the pool's active frame index prior to RDG compilation.
    /// @param[in] frameIndex Monotonically increasing frame counter.
    void beginFrame(gp::UInt64 frameIndex) noexcept;

    /// @brief Releases all intra-frame transient leases and evicts idle entries aged `>= getEvictFrameAge()` frames.
    /// @return Number of idle textures evicted during this frame boundary.
    gp::UInt32 endFrame() noexcept;

    /// @brief Immediately releases all pooled and extracted `TextureRef` instances and resets counters.
    void shutdown() noexcept;

    /// @brief Leases an idle matching GPU texture or allocates a new one through `cmdList` on cache miss.
    /// @param[in,out] cmdList Active RHI command list used to create a new texture on miss.
    /// @param[in] createDesc Desired texture descriptor, debug name, and initial access state.
    /// @param[out] outHandle Receives the persistent `RDGPooledTextureHandle` for the leased slot.
    /// @return Non-owning pointer to the leased `rhi::resource::Texture`, or `nullptr` if creation failed.
    [[nodiscard]] rhi::resource::Texture* acquire(
        rhi::command::CommandListBase& cmdList,
        const rhi::resource::TextureCreateDesc& createDesc,
        RDGPooledTextureHandle& outHandle
    ) noexcept;

    /// @brief Promotes a leased pooled texture into a cross-frame extracted resource pinned against reuse and eviction.
    /// @param[in] handle Handle previously returned by `acquire()`.
    /// @param[in] finalAccess GPU access state the texture was transitioned into at the end of the frame.
    /// @param[in] finalPipeline Hardware pipeline owning `finalAccess`.
    /// @return True if `handle` was valid and pinned; false if invalid or stale.
    bool extract(
        RDGPooledTextureHandle handle,
        rhi::sync::ResourceAccess finalAccess = rhi::sync::ResourceAccess::SRVGraphics,
        rhi::sync::PipelineStage finalPipeline = rhi::sync::PipelineStage::Graphics
    ) noexcept;

    /// @brief Increments the external pin count on an already-valid pooled texture handle.
    /// @param[in] handle Valid pooled texture handle.
    /// @return True if `handle` was valid and retained; false otherwise.
    bool retainExtracted(RDGPooledTextureHandle handle) noexcept;

    /// @brief Releases one external pin from an extracted texture, returning it to the reusable pool when count hits 0.
    /// @param[in] handle Extracted pooled texture handle to release.
    /// @return True if `handle` was valid and had an active external pin; false otherwise.
    bool releaseExtracted(RDGPooledTextureHandle handle) noexcept;

    /// @brief Updates the tracked last `(ResourceAccess, PipelineStage)` state stored on a pooled texture entry.
    /// @param[in] handle Valid pooled texture handle.
    /// @param[in] access New tracked access state.
    /// @param[in] pipeline New owning pipeline stage.
    /// @return True if `handle` was valid and updated; false otherwise.
    bool updateTrackedState(
        RDGPooledTextureHandle handle, rhi::sync::ResourceAccess access, rhi::sync::PipelineStage pipeline
    ) noexcept;

    /// @brief Resolves a valid `RDGPooledTextureHandle` to its underlying physical `rhi::resource::Texture*`.
    /// @param[in] handle Handle to resolve.
    /// @return Physical texture pointer, or `nullptr` if `handle` is invalid or stale.
    [[nodiscard]] rhi::resource::Texture* resolve(RDGPooledTextureHandle handle) const noexcept;

    /// @brief Queries the last recorded `ResourceAccess` state of a pooled texture (`Unknown` if handle is invalid).
    /// @param[in] handle Handle to inspect.
    /// @return Last recorded `rhi::sync::ResourceAccess`.
    [[nodiscard]] rhi::sync::ResourceAccess getLastAccess(RDGPooledTextureHandle handle) const noexcept;

    /// @brief Queries the last recorded `PipelineStage` of a pooled texture (`Graphics` if handle is invalid).
    /// @param[in] handle Handle to inspect.
    /// @return Last recorded `rhi::sync::PipelineStage`.
    [[nodiscard]] rhi::sync::PipelineStage getLastPipeline(RDGPooledTextureHandle handle) const noexcept;

    /// @brief Checks whether `handle` currently addresses a live resident entry in this pool.
    /// @param[in] handle Handle to validate.
    /// @return True if live, false otherwise.
    [[nodiscard]] bool isValid(RDGPooledTextureHandle handle) const noexcept;

    /// @brief Checks whether `handle` currently has one or more active cross-frame extraction pins.
    /// @param[in] handle Handle to query.
    /// @return True if live and `externalRefCount > 0`, false otherwise.
    [[nodiscard]] bool isExtracted(RDGPooledTextureHandle handle) const noexcept;

    /// @brief Configures the unused-frame threshold for age-based eviction (`0` evicts immediately at `endFrame()`).
    /// @param[in] evictFrameAge Unused frame count threshold.
    void setEvictFrameAge(gp::UInt32 evictFrameAge) noexcept;

    /// @brief Returns the configured unused-frame eviction threshold.
    /// @return Frame age threshold.
    [[nodiscard]] gp::UInt32 getEvictFrameAge() const noexcept;

    /// @brief Returns total number of resident textures currently stored in the pool.
    /// @return Resident texture count.
    [[nodiscard]] gp::UInt32 getPooledCount() const noexcept;

    /// @brief Returns number of textures currently leased during the active frame.
    /// @return Active leased texture count.
    [[nodiscard]] gp::UInt32 getActiveCount() const noexcept;

    /// @brief Returns number of textures currently pinned as extracted resources.
    /// @return Extracted texture count.
    [[nodiscard]] gp::UInt32 getExtractedCount() const noexcept;

    /// @brief Returns cumulative descriptor-match reuse count.
    /// @return Cache hit count.
    [[nodiscard]] gp::UInt64 getCacheHits() const noexcept;

    /// @brief Returns cumulative new texture creation count.
    /// @return Cache miss count.
    [[nodiscard]] gp::UInt64 getCacheMisses() const noexcept;

    /// @brief Returns cumulative age-based eviction count.
    /// @return Eviction count.
    [[nodiscard]] gp::UInt64 getEvictionCount() const noexcept;

private:
    gp::SlotMap<Entry, PooledTextureTag> m_entries{};
    gp::UInt64 m_currentFrame{ 0ULL };
    gp::UInt32 m_evictFrameAge{ kDefaultPoolEvictFrameAge };
    gp::UInt64 m_cacheHits{ 0ULL };
    gp::UInt64 m_cacheMisses{ 0ULL };
    gp::UInt64 m_evictions{ 0ULL };
};

/// @brief Descriptor-hashed frame-aged GPU buffer pool backing Phase 1 RDG transient and extracted buffers.
/// @details Mirrors `RDGRenderTargetPool` for `rhi::resource::BufferRef` entries keyed by `rhi::resource::BufferDesc`
///          inside a generational `gp::SlotMap` addressed by `RDGPooledBufferHandle`.
/// @note Not thread-safe; accessed exclusively on the render thread during RDG Compile/Execute and frame boundaries.
class GP_RDG_API RDGBufferPool final
{
private:
    /// @brief Resident pool slot record owning a physical RHI buffer and its frame-age metadata.
    struct Entry
    {
        rhi::resource::BufferDesc desc{};
        gp::UInt64 descHash{ 0ULL };
        rhi::resource::BufferRef buffer{};
        rhi::sync::ResourceAccess lastAccess{ rhi::sync::ResourceAccess::Discard };
        rhi::sync::PipelineStage lastPipeline{ rhi::sync::PipelineStage::Graphics };
        gp::UInt64 lastUsedFrame{ 0ULL };
        gp::UInt32 externalRefCount{ 0u };
        bool inUseThisFrame{ false };
    };

public:
    /// @brief Constructs an empty buffer pool using `evictFrameAge` frames before idle eviction.
    /// @param[in] evictFrameAge Number of unused frames before an idle buffer is evicted (defaults to `60`).
    explicit RDGBufferPool(gp::UInt32 evictFrameAge = kDefaultPoolEvictFrameAge) noexcept;

    /// @brief Destructor releasing all pooled `BufferRef` handles.
    ~RDGBufferPool() noexcept;

    RDGBufferPool(const RDGBufferPool&) = delete;
    RDGBufferPool& operator=(const RDGBufferPool&) = delete;
    RDGBufferPool(RDGBufferPool&&) = delete;
    RDGBufferPool& operator=(RDGBufferPool&&) = delete;

public:
    /// @brief Advances the pool's active frame index prior to RDG compilation.
    /// @param[in] frameIndex Monotonically increasing frame counter.
    void beginFrame(gp::UInt64 frameIndex) noexcept;

    /// @brief Releases all intra-frame transient leases and evicts idle entries aged `>= getEvictFrameAge()` frames.
    /// @return Number of idle buffers evicted during this frame boundary.
    gp::UInt32 endFrame() noexcept;

    /// @brief Immediately releases all pooled and extracted `BufferRef` instances and resets counters.
    void shutdown() noexcept;

    /// @brief Leases an idle matching GPU buffer or allocates a new one through `cmdList` on cache miss.
    /// @param[in,out] cmdList Active RHI command list used to create a new buffer on miss.
    /// @param[in] createDesc Desired buffer descriptor, debug name, and initial access state.
    /// @param[out] outHandle Receives the persistent `RDGPooledBufferHandle` for the leased slot.
    /// @return Non-owning pointer to the leased `rhi::resource::Buffer`, or `nullptr` if creation failed.
    [[nodiscard]] rhi::resource::Buffer* acquire(
        rhi::command::CommandListBase& cmdList,
        const rhi::resource::BufferCreateDesc& createDesc,
        RDGPooledBufferHandle& outHandle
    ) noexcept;

    /// @brief Promotes a leased pooled buffer into a cross-frame extracted resource pinned against reuse and eviction.
    /// @param[in] handle Handle previously returned by `acquire()`.
    /// @param[in] finalAccess GPU access state the buffer was transitioned into at the end of the frame.
    /// @param[in] finalPipeline Hardware pipeline owning `finalAccess`.
    /// @return True if `handle` was valid and pinned; false if invalid or stale.
    bool extract(
        RDGPooledBufferHandle handle,
        rhi::sync::ResourceAccess finalAccess = rhi::sync::ResourceAccess::SRVGraphics,
        rhi::sync::PipelineStage finalPipeline = rhi::sync::PipelineStage::Graphics
    ) noexcept;

    /// @brief Increments the external pin count on an already-valid pooled buffer handle.
    /// @param[in] handle Valid pooled buffer handle.
    /// @return True if `handle` was valid and retained; false otherwise.
    bool retainExtracted(RDGPooledBufferHandle handle) noexcept;

    /// @brief Releases one external pin from an extracted buffer, returning it to the reusable pool when count hits 0.
    /// @param[in] handle Extracted pooled buffer handle to release.
    /// @return True if `handle` was valid and had an active external pin; false otherwise.
    bool releaseExtracted(RDGPooledBufferHandle handle) noexcept;

    /// @brief Updates the tracked last `(ResourceAccess, PipelineStage)` state stored on a pooled buffer entry.
    /// @param[in] handle Valid pooled buffer handle.
    /// @param[in] access New tracked access state.
    /// @param[in] pipeline New owning pipeline stage.
    /// @return True if `handle` was valid and updated; false otherwise.
    bool updateTrackedState(
        RDGPooledBufferHandle handle, rhi::sync::ResourceAccess access, rhi::sync::PipelineStage pipeline
    ) noexcept;

    /// @brief Resolves a valid `RDGPooledBufferHandle` to its underlying physical `rhi::resource::Buffer*`.
    /// @param[in] handle Handle to resolve.
    /// @return Physical buffer pointer, or `nullptr` if `handle` is invalid or stale.
    [[nodiscard]] rhi::resource::Buffer* resolve(RDGPooledBufferHandle handle) const noexcept;

    /// @brief Queries the last recorded `ResourceAccess` state of a pooled buffer (`Unknown` if handle is invalid).
    /// @param[in] handle Handle to inspect.
    /// @return Last recorded `rhi::sync::ResourceAccess`.
    [[nodiscard]] rhi::sync::ResourceAccess getLastAccess(RDGPooledBufferHandle handle) const noexcept;

    /// @brief Queries the last recorded `PipelineStage` of a pooled buffer (`Graphics` if handle is invalid).
    /// @param[in] handle Handle to inspect.
    /// @return Last recorded `rhi::sync::PipelineStage`.
    [[nodiscard]] rhi::sync::PipelineStage getLastPipeline(RDGPooledBufferHandle handle) const noexcept;

    /// @brief Checks whether `handle` currently addresses a live resident entry in this pool.
    /// @param[in] handle Handle to validate.
    /// @return True if live, false otherwise.
    [[nodiscard]] bool isValid(RDGPooledBufferHandle handle) const noexcept;

    /// @brief Checks whether `handle` currently has one or more active cross-frame extraction pins.
    /// @param[in] handle Handle to query.
    /// @return True if live and `externalRefCount > 0`, false otherwise.
    [[nodiscard]] bool isExtracted(RDGPooledBufferHandle handle) const noexcept;

    /// @brief Configures the unused-frame threshold for age-based eviction.
    /// @param[in] evictFrameAge Unused frame count threshold.
    void setEvictFrameAge(gp::UInt32 evictFrameAge) noexcept;

    /// @brief Returns the configured unused-frame eviction threshold.
    /// @return Frame age threshold.
    [[nodiscard]] gp::UInt32 getEvictFrameAge() const noexcept;

    /// @brief Returns total number of resident buffers currently stored in the pool.
    /// @return Resident buffer count.
    [[nodiscard]] gp::UInt32 getPooledCount() const noexcept;

    /// @brief Returns number of buffers currently leased during the active frame.
    /// @return Active leased buffer count.
    [[nodiscard]] gp::UInt32 getActiveCount() const noexcept;

    /// @brief Returns number of buffers currently pinned as extracted resources.
    /// @return Extracted buffer count.
    [[nodiscard]] gp::UInt32 getExtractedCount() const noexcept;

    /// @brief Returns cumulative descriptor-match reuse count.
    /// @return Cache hit count.
    [[nodiscard]] gp::UInt64 getCacheHits() const noexcept;

    /// @brief Returns cumulative new buffer creation count.
    /// @return Cache miss count.
    [[nodiscard]] gp::UInt64 getCacheMisses() const noexcept;

    /// @brief Returns cumulative age-based eviction count.
    /// @return Eviction count.
    [[nodiscard]] gp::UInt64 getEvictionCount() const noexcept;

private:
    gp::SlotMap<Entry, PooledBufferTag> m_entries{};
    gp::UInt64 m_currentFrame{ 0ULL };
    gp::UInt32 m_evictFrameAge{ kDefaultPoolEvictFrameAge };
    gp::UInt64 m_cacheHits{ 0ULL };
    gp::UInt64 m_cacheMisses{ 0ULL };
    gp::UInt64 m_evictions{ 0ULL };
};

/// @brief Unified persistent RDG GPU resource pool combining `RDGRenderTargetPool` and `RDGBufferPool`.
/// @details Owned by `RDGHost` in persistent `gp-rdg.dll` so pooled textures, buffers, and cross-frame extracted
///          history targets survive hot-reloads of `gp-renderer.dll` and feature modules.
class GP_RDG_API RDGResourcePool final
{
public:
    /// @brief Constructs the combined pool with a shared idle eviction age threshold.
    /// @param[in] evictFrameAge Number of unused frames before idle resources are evicted (defaults to `60`).
    explicit RDGResourcePool(gp::UInt32 evictFrameAge = kDefaultPoolEvictFrameAge) noexcept;

    /// @brief Destructor releasing all pooled textures and buffers cleanly.
    ~RDGResourcePool() noexcept;

    RDGResourcePool(const RDGResourcePool&) = delete;
    RDGResourcePool& operator=(const RDGResourcePool&) = delete;
    RDGResourcePool(RDGResourcePool&&) = delete;
    RDGResourcePool& operator=(RDGResourcePool&&) = delete;

public:
    /// @brief Advances both texture and buffer pools to `frameIndex`.
    /// @param[in] frameIndex Monotonically increasing frame counter.
    void beginFrame(gp::UInt64 frameIndex) noexcept;

    /// @brief Releases all intra-frame leases and evicts stale idle resources across both pools.
    /// @return Total number of textures and buffers evicted on this frame boundary.
    gp::UInt32 endFrame() noexcept;

    /// @brief Releases every pooled and extracted texture and buffer immediately.
    void shutdown() noexcept;

    /// @brief Configures the unused-frame eviction threshold for both texture and buffer pools.
    /// @param[in] evictFrameAge Unused frame count threshold.
    void setEvictFrameAge(gp::UInt32 evictFrameAge) noexcept;

    /// @brief Leases a matching pooled texture or allocates a new one on cache miss.
    /// @param[in,out] cmdList Active RHI command list.
    /// @param[in] createDesc Texture creation descriptor.
    /// @param[out] outHandle Persistent pooled texture handle.
    /// @return Physical `rhi::resource::Texture*`, or `nullptr` on failure.
    [[nodiscard]] rhi::resource::Texture* acquireTexture(
        rhi::command::CommandListBase& cmdList,
        const rhi::resource::TextureCreateDesc& createDesc,
        RDGPooledTextureHandle& outHandle
    ) noexcept;

    /// @brief Leases a matching pooled buffer or allocates a new one on cache miss.
    /// @param[in,out] cmdList Active RHI command list.
    /// @param[in] createDesc Buffer creation descriptor.
    /// @param[out] outHandle Persistent pooled buffer handle.
    /// @return Physical `rhi::resource::Buffer*`, or `nullptr` on failure.
    [[nodiscard]] rhi::resource::Buffer* acquireBuffer(
        rhi::command::CommandListBase& cmdList,
        const rhi::resource::BufferCreateDesc& createDesc,
        RDGPooledBufferHandle& outHandle
    ) noexcept;

    /// @brief Pins a leased texture for cross-frame persistence.
    /// @param[in] handle Pooled texture handle to extract.
    /// @param[in] finalAccess End-of-frame GPU access state.
    /// @param[in] finalPipeline End-of-frame owning pipeline stage.
    /// @return True if pinned; false if invalid or stale.
    bool extractTexture(
        RDGPooledTextureHandle handle,
        rhi::sync::ResourceAccess finalAccess = rhi::sync::ResourceAccess::SRVGraphics,
        rhi::sync::PipelineStage finalPipeline = rhi::sync::PipelineStage::Graphics
    ) noexcept;

    /// @brief Pins a leased buffer for cross-frame persistence.
    /// @param[in] handle Pooled buffer handle to extract.
    /// @param[in] finalAccess End-of-frame GPU access state.
    /// @param[in] finalPipeline End-of-frame owning pipeline stage.
    /// @return True if pinned; false if invalid or stale.
    bool extractBuffer(
        RDGPooledBufferHandle handle,
        rhi::sync::ResourceAccess finalAccess = rhi::sync::ResourceAccess::SRVGraphics,
        rhi::sync::PipelineStage finalPipeline = rhi::sync::PipelineStage::Graphics
    ) noexcept;

    /// @brief Releases one external pin from an extracted texture.
    /// @param[in] handle Extracted texture handle.
    /// @return True if released; false if invalid or not extracted.
    bool releaseExtractedTexture(RDGPooledTextureHandle handle) noexcept;

    /// @brief Releases one external pin from an extracted buffer.
    /// @param[in] handle Extracted buffer handle.
    /// @return True if released; false if invalid or not extracted.
    bool releaseExtractedBuffer(RDGPooledBufferHandle handle) noexcept;

    /// @brief Resolves a pooled texture handle to its physical RHI texture pointer.
    /// @param[in] handle Pooled texture handle.
    /// @return Physical texture pointer, or `nullptr` if invalid or stale.
    [[nodiscard]] rhi::resource::Texture* resolveTexture(RDGPooledTextureHandle handle) const noexcept;

    /// @brief Resolves a pooled buffer handle to its physical RHI buffer pointer.
    /// @param[in] handle Pooled buffer handle.
    /// @return Physical buffer pointer, or `nullptr` if invalid or stale.
    [[nodiscard]] rhi::resource::Buffer* resolveBuffer(RDGPooledBufferHandle handle) const noexcept;

    /// @brief Returns direct mutable access to the underlying texture pool.
    /// @return Reference to `m_texturePool`.
    [[nodiscard]] RDGRenderTargetPool& getTexturePool() noexcept;

    /// @brief Returns direct const access to the underlying texture pool.
    /// @return Const reference to `m_texturePool`.
    [[nodiscard]] const RDGRenderTargetPool& getTexturePool() const noexcept;

    /// @brief Returns direct mutable access to the underlying buffer pool.
    /// @return Reference to `m_bufferPool`.
    [[nodiscard]] RDGBufferPool& getBufferPool() noexcept;

    /// @brief Returns direct const access to the underlying buffer pool.
    /// @return Const reference to `m_bufferPool`.
    [[nodiscard]] const RDGBufferPool& getBufferPool() const noexcept;

    /// @brief Returns the cache of placed transient textures that compile Stage B packs onto shared heaps.
    /// @return Reference to the transient allocator.
    [[nodiscard]] RDGTransientAllocator& getTransientAllocator() noexcept;

    /// @brief Returns the per-worker deferred command list pools used by parallel execution.
    /// @param[in] workerSlotCount Job-system worker slot count; the pools are rebuilt if it changes.
    /// @return Reference to the worker command pool.
    [[nodiscard]] RDGWorkerCommandPool& getWorkerCommandPool(gp::UInt32 workerSlotCount) noexcept;

    /// @brief Captures a snapshot of live and cumulative telemetry counters across both pools.
    /// @return Populated `RDGResourcePoolStats`.
    [[nodiscard]] RDGResourcePoolStats getStats() const noexcept;

private:
    RDGRenderTargetPool m_texturePool{};
    RDGBufferPool m_bufferPool{};
    gp::UniquePtr<RDGTransientAllocator> m_transientAllocator{};
    gp::UniquePtr<RDGWorkerCommandPool> m_workerCommandPool{};
};

}   // namespace gp::rdg
