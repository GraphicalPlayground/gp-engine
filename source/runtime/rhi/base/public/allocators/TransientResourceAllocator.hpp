// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/ResourceForward.hpp"
#include "CoreMinimal.hpp"
#include "RHIBase.hpp"

namespace gp::rhi::allocator
{

/// @brief Size and placement alignment a transient resource needs inside a heap.
struct TransientAllocationRequirements
{
    /// @brief Bytes the resource occupies.
    gp::UInt64 size{ 0u };

    /// @brief Required alignment of the resource's byte offset inside a heap (a power of two).
    gp::UInt64 alignment{ 1u };
};

/// @brief Places frame-transient textures and buffers at caller-chosen offsets inside large, reusable memory heaps.
/// @details This is the backend half of transient memory aliasing. The render graph decides placement: it packs
///          resources whose lifetimes do not overlap onto the same heap bytes, then asks the allocator to create each
///          one at `(heapIndex, offset)`. The allocator only owns the heaps (created lazily, `getHeapSize()` bytes
///          each) and binds every resource to its slice of memory.
///
///          Two resources sharing bytes have undefined contents across the switch. The graph therefore wraps every
///          lifetime in `sync::TransientAliasingInfo::acquire()` / `discard()` and makes the first access of each
///          resource a `ResourceAccess::Discard` transition; the backend turns the acquire into a memory dependency
///          on the previous occupants and the discard source into an `UNDEFINED` layout.
///
///          The interface is shaped for placed-resource APIs (Vulkan `vkBind*Memory`, D3D12 placed resources, Metal
///          heaps). An RHI without them returns no allocator from `DynamicRHI::createTransientResourceAllocator()`
///          and the graph falls back to its committed resource pool.
/// @note Not thread-safe: one owner (the render graph) drives it from the render thread. Textures it creates must be
///       released before the allocator is destroyed, since their memory goes away with it.
class GP_RHI_API IRHITransientResourceAllocator
{
public:
    /// @brief Releases every heap.
    virtual ~IRHITransientResourceAllocator() noexcept = default;

    /// @brief Returns the byte size of one heap; no single resource may exceed it.
    /// @return Heap size in bytes.
    [[nodiscard]] virtual gp::UInt64 getHeapSize() const noexcept = 0;

    /// @brief Returns the number of heaps created so far.
    /// @return Heap count; the committed transient memory is `getHeapCount() * getHeapSize()`.
    [[nodiscard]] virtual gp::UInt32 getHeapCount() const noexcept = 0;

    /// @brief Computes how many bytes, at which alignment, a texture would take inside a heap.
    /// @param[in] createDesc Texture description.
    /// @return Size and alignment; a zero size means the texture cannot be placed.
    [[nodiscard]] virtual TransientAllocationRequirements
        getTextureRequirements(const resource::TextureCreateDesc& createDesc) noexcept = 0;

    /// @brief Creates a texture bound to `[offset, offset + size)` of heap `heapIndex`, creating heaps up to it.
    /// @details The texture is flagged `TextureCreateFlags::Transient` and starts in `ResourceAccess::Discard`: its
    ///          first use must be an aliasing acquire plus a transition out of `Discard`.
    /// @param[in] createDesc Texture description.
    /// @param[in] heapIndex Heap to place the texture in.
    /// @param[in] offset Byte offset inside the heap; must honour `getTextureRequirements().alignment`.
    /// @return The texture, or an empty reference if the placement is invalid or memory ran out.
    [[nodiscard]] virtual resource::TextureRef createTexture(
        const resource::TextureCreateDesc& createDesc, gp::UInt32 heapIndex, gp::UInt64 offset
    ) noexcept = 0;

    /// @brief Computes how many bytes, at which alignment, a buffer would take inside a heap.
    /// @details Heaps are device-local, so CPU-written (`AnyDynamic`) buffers are never placeable. A backend
    ///          without placed buffers keeps this default and every transient buffer stays committed.
    /// @param[in] createDesc Buffer description.
    /// @return Size and alignment; a zero size means the buffer cannot be placed.
    [[nodiscard]] virtual TransientAllocationRequirements
        getBufferRequirements(const resource::BufferCreateDesc& createDesc) noexcept;

    /// @brief Creates a buffer bound to `[offset, offset + size)` of heap `heapIndex`, creating heaps up to it.
    /// @details Same contract as `createTexture()`: the buffer is flagged `BufferUsageFlags::Transient` and its first
    ///          use is an aliasing acquire plus a transition out of `ResourceAccess::Discard`.
    /// @param[in] createDesc Buffer description.
    /// @param[in] heapIndex Heap to place the buffer in.
    /// @param[in] offset Byte offset inside the heap; must honour `getBufferRequirements().alignment`.
    /// @return The buffer, or an empty reference if the placement is invalid or memory ran out.
    [[nodiscard]] virtual resource::BufferRef
        createBuffer(const resource::BufferCreateDesc& createDesc, gp::UInt32 heapIndex, gp::UInt64 offset) noexcept;
};

}   // namespace gp::rhi::allocator
