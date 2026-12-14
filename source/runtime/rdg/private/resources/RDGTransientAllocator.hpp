// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "allocators/TransientResourceAllocator.hpp"
#include "containers/arrays/Vector.hpp"        // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "memory/pointers/UniquePtr.hpp"
#include "RDGBase.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureDesc.hpp"
#include "sync/TransitionDesc.hpp"

namespace gp::rdg
{

/// @brief Sentinel heap index of an interval that fits no heap (it falls back to a committed pooled resource).
inline constexpr gp::UInt32 kInvalidTransientHeap = 0xFFFFFFFFu;

/// @brief Lifetime and memory footprint of one transient resource, in compiled pass order.
struct RDGTransientInterval
{
    /// @brief Compiled order of the pass whose prologue acquires the resource.
    gp::UInt32 firstOrder{ 0u };

    /// @brief Compiled order of the pass whose prologue discards it (`livePassCount`: the epilogue), inclusive.
    /// @note The discard batch must end before the next occupant's acquire batch begins (the acquire validates that
    ///       every overlap finished discarding), so the next occupant may start only after this order.
    gp::UInt32 lastOrder{ 0u };

    /// @brief Byte size required by the backend.
    gp::UInt64 size{ 0u };

    /// @brief Byte alignment required by the backend (power of two).
    gp::UInt64 alignment{ 1u };
};

/// @brief Where a transient resource lives: one heap and a byte offset inside it.
struct RDGTransientPlacement
{
    /// @brief Heap index (`kInvalidTransientHeap` when the interval fits no heap).
    gp::UInt32 heapIndex{ kInvalidTransientHeap };

    /// @brief Byte offset inside the heap (aligned to the interval's alignment).
    gp::UInt64 offset{ 0u };
};

/// @brief Checks whether an eviction age keeps evicted bytes out of reach of frames the GPU may still run.
/// @details Once a placed resource is evicted, later acquires stop naming it as an overlap of the bytes it held. That
///          is only safe if no frame still in flight can touch it, i.e. it went unused for at least
///          `kMaxFramesInFlight` frames before eviction.
/// @param[in] evictFrameAge Unused frames before a placed resource is evicted.
/// @return True if `evictFrameAge >= kMaxFramesInFlight`.
[[nodiscard]] constexpr bool isTransientEvictFrameAgeSafe(const gp::UInt32 evictFrameAge) noexcept
{
    return evictFrameAge >= kMaxFramesInFlight;
}

static_assert(
    isTransientEvictFrameAgeSafe(kDefaultPoolEvictFrameAge),
    "kDefaultPoolEvictFrameAge must cover kMaxFramesInFlight, or an evicted transient may alias in-flight GPU work."
);

/// @brief Reports whether `r.RDG.TransientAliasing` is set and the active RHI can place aliased resources.
/// @details `r.RDG.ImmediateMode` turns aliasing off so every transient owns its memory while bisecting.
/// @return True when transient textures should be packed onto shared heaps.
[[nodiscard]] GP_RDG_API bool isTransientAliasingEnabled() noexcept;

/// @brief Packs lifetimes onto heaps so that resources alive at the same time never share a byte.
/// @details Interval-graph first fit: resources are visited largest first, and each one takes the lowest aligned
///          offset, in the first heap where one exists, that collides with no already placed resource whose lifetime
///          overlaps its own. Candidate offsets are 0 and the aligned end of each such resource, which is enough:
///          the lowest free offset always starts at 0 or right after a blocker. O(n^3) in the worst case; graphs hold
///          tens to hundreds of transient textures.
/// @param[in] intervals Lifetimes and footprints to place.
/// @param[in] heapSize Byte size of every heap.
/// @param[in,out] scratch Frame arena backing the visit order.
/// @param[out] outPlacements One placement per interval (`intervals.size()` entries).
/// @return False if the arena is exhausted (no placement written); an interval larger than a heap is left invalid.
[[nodiscard]] GP_RDG_API bool packTransientIntervals(
    gp::ConstVectorView<RDGTransientInterval> intervals,
    gp::UInt64 heapSize,
    gp::memory::IAllocator& scratch,
    RDGTransientPlacement* outPlacements
) noexcept;

/// @brief Persistent cache of placed transient textures and buffers, and the RHI heaps behind them.
/// @details Owned by `RDGResourcePool`. A placed resource is keyed by descriptor and placement, so a stable graph
///          reuses the same RHI resource every frame and only the aliasing barriers change hands. Textures and buffers
///          share the heaps. Each entry is handed out at most once per compile; a second node with the same key gets
///          its own RHI resource over the same
///          bytes, and the acquire names the first one as an overlap.
class GP_RDG_API RDGTransientAllocator final
{
public:
    /// @brief Sentinel entry index for a node that is not aliased.
    static constexpr gp::UInt32 kInvalidEntry = 0xFFFFFFFFu;

    /// @brief Creates an empty cache.
    /// @param[in] evictFrameAge Unused frames before a placed texture is released; checked with
    ///            `isTransientEvictFrameAgeSafe()`.
    explicit RDGTransientAllocator(gp::UInt32 evictFrameAge) noexcept;

    /// @brief Releases every placed texture, then the heaps.
    ~RDGTransientAllocator() noexcept;

    RDGTransientAllocator(const RDGTransientAllocator&) = delete;
    RDGTransientAllocator& operator=(const RDGTransientAllocator&) = delete;

    /// @brief Sets the frame used to age entries.
    /// @param[in] frameIndex Monotonically increasing frame counter.
    void beginFrame(gp::UInt64 frameIndex) noexcept;

    /// @brief Releases placed textures unused for more than the eviction age.
    /// @return Number of released textures.
    /// @note The heaps stay allocated; only the RHI textures over them go away.
    gp::UInt32 endFrame() noexcept;

    /// @brief Releases every placed texture and the RHI allocator with its heaps.
    void shutdown() noexcept;

    /// @brief Sets the unused-frame eviction age.
    /// @param[in] evictFrameAge Unused frames before eviction; checked with `isTransientEvictFrameAgeSafe()`.
    void setEvictFrameAge(gp::UInt32 evictFrameAge) noexcept;

    /// @brief Starts a compile: every entry becomes free to hand out again; creates the RHI allocator on first use.
    /// @return False when aliasing is disabled or unsupported; the caller then uses committed pooled resources.
    [[nodiscard]] bool beginCompile() noexcept;

    /// @brief Returns the byte size of every heap (0 before the RHI allocator exists).
    /// @return Heap size in bytes.
    [[nodiscard]] gp::UInt64 getHeapSize() const noexcept;

    /// @brief Fills `inOutInterval.size` and `.alignment` for a texture of descriptor `desc`.
    /// @param[in] desc Texture descriptor.
    /// @param[in,out] inOutInterval Interval whose footprint is written.
    /// @return False if the backend cannot describe the texture.
    [[nodiscard]] bool
        getRequirements(const rhi::resource::TextureDesc& desc, RDGTransientInterval& inOutInterval) noexcept;

    /// @brief Fills `inOutInterval.size` and `.alignment` for a buffer of descriptor `desc`.
    /// @param[in] desc Buffer descriptor.
    /// @param[in,out] inOutInterval Interval whose footprint is written.
    /// @return False if the backend cannot place the buffer (CPU-written buffers never can).
    [[nodiscard]] bool
        getRequirements(const rhi::resource::BufferDesc& desc, RDGTransientInterval& inOutInterval) noexcept;

    /// @brief Returns the cached placed texture for `desc` at `placement`, creating it on a miss.
    /// @param[in] desc Texture descriptor.
    /// @param[in] name Debug name used when a texture is created.
    /// @param[in] placement Heap and offset chosen by `packTransientIntervals()`.
    /// @param[in] requirements Size and alignment of the texture.
    /// @return Entry index, or `kInvalidEntry` if the backend rejected the placement.
    [[nodiscard]] gp::UInt32 acquireTexture(
        const rhi::resource::TextureDesc& desc,
        gp::StringView name,
        const RDGTransientPlacement& placement,
        const RDGTransientInterval& requirements
    ) noexcept;

    /// @brief Returns the RHI texture of `entry`.
    /// @param[in] entry Entry index.
    /// @return Texture pointer.
    [[nodiscard]] rhi::resource::Texture* getTexture(gp::UInt32 entry) const noexcept;

    /// @brief Returns the cached placed buffer for `desc` at `placement`, creating it on a miss.
    /// @param[in] desc Buffer descriptor.
    /// @param[in] name Debug name used when a buffer is created.
    /// @param[in] placement Heap and offset chosen by `packTransientIntervals()`.
    /// @param[in] requirements Size and alignment of the buffer.
    /// @return Entry index, or `kInvalidEntry` if the backend rejected the placement.
    [[nodiscard]] gp::UInt32 acquireBuffer(
        const rhi::resource::BufferDesc& desc,
        gp::StringView name,
        const RDGTransientPlacement& placement,
        const RDGTransientInterval& requirements
    ) noexcept;

    /// @brief Returns the RHI buffer of `entry`.
    /// @param[in] entry Entry index.
    /// @return Buffer pointer (null for a texture entry).
    [[nodiscard]] rhi::resource::Buffer* getBuffer(gp::UInt32 entry) const noexcept;

    /// @brief Returns the placement of `entry`.
    /// @param[in] entry Entry index.
    /// @return Heap and offset.
    [[nodiscard]] RDGTransientPlacement getPlacement(gp::UInt32 entry) const noexcept;

    /// @brief Returns the byte size of `entry`.
    /// @param[in] entry Entry index.
    /// @return Size in bytes.
    [[nodiscard]] gp::UInt64 getSize(gp::UInt32 entry) const noexcept;

    /// @brief Builds the acquire of `entry`, naming every other texture whose bytes it reuses as an overlap.
    /// @details Only overlaps that already finished a discard are named (a texture never used yet holds no data the
    ///          GPU could still be touching). They include previous frames' occupants, so the acquire also orders the
    ///          new writes after the last frame's.
    /// @param[in] entry Entry being acquired.
    /// @param[in,out] arena Frame arena backing the overlap list.
    /// @return Acquire info, or a default-constructed info if the arena is exhausted.
    [[nodiscard]] rhi::sync::TransientAliasingInfo
        buildAcquire(gp::UInt32 entry, gp::memory::IAllocator& arena) noexcept;

    /// @brief Records that the discard of `entry` was emitted, so later acquires may name it as an overlap.
    /// @param[in] entry Entry discarded.
    void markDiscarded(gp::UInt32 entry) noexcept;

    /// @brief Returns the number of cached placed resources (textures and buffers).
    /// @return Entry count.
    [[nodiscard]] gp::UInt32 getPlacedTextureCount() const noexcept;

    /// @brief Returns the number of RHI heaps allocated so far.
    /// @return Heap count.
    [[nodiscard]] gp::UInt32 getHeapCount() const noexcept;

private:
    struct Entry;

    /// @brief Claims the entry created for `key` at `placement` that this compile has not handed out yet.
    /// @param[in] key Entry carrying the descriptor to match (`desc` or `bufferDesc`).
    /// @param[in] isBuffer True to match buffer entries on `bufferDesc`, false for texture entries on `desc`.
    /// @param[in] placement Heap and offset.
    /// @return Entry index, or `kInvalidEntry` on a miss.
    [[nodiscard]] gp::UInt32
        claimCachedEntry(const Entry& key, bool isBuffer, const RDGTransientPlacement& placement) noexcept;

    /// @brief Stores a freshly created entry, marked as handed out this compile.
    /// @param[in,out] entry Entry with its resource set; moved from.
    /// @param[in] placement Heap and offset.
    /// @param[in] requirements Size and alignment.
    /// @return Entry index.
    [[nodiscard]] gp::UInt32
        pushEntry(Entry&& entry, const RDGTransientPlacement& placement, const RDGTransientInterval& requirements);

    /// @brief One placed texture or buffer and the key it was created for (exactly one of the references is set).
    struct Entry
    {
        rhi::resource::TextureDesc desc{};
        rhi::resource::TextureRef texture{};
        rhi::resource::BufferDesc bufferDesc{};
        rhi::resource::BufferRef buffer{};
        RDGTransientPlacement placement{};
        gp::UInt64 size{ 0u };
        gp::UInt64 alignment{ 1u };
        gp::UInt64 lastUsedFrame{ 0u };
        gp::UInt64 compileSerial{ 0u };
        bool hasDiscarded{ false };
    };

    gp::UniquePtr<rhi::allocator::IRHITransientResourceAllocator> m_rhiAllocator{};
    gp::Vector<Entry> m_entries{};
    gp::UInt64 m_currentFrame{ 0u };
    gp::UInt64 m_compileSerial{ 0u };
    gp::UInt32 m_evictFrameAge{ 0u };
};

}   // namespace gp::rdg
