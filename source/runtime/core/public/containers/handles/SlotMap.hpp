// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"   // IWYU pragma: keep
#include "containers/handles/Handle.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/allocators/AllocatorConcepts.hpp"
#include "memory/allocators/HeapAllocator.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"
#include "memory/MemoryBase.hpp"
#include "memory/utils/AllocatorUtilities.hpp"
#include "memory/utils/MemoryOps.hpp"
#include <cstdint>   // IWYU pragma: keep
#include <new>       // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp
{

/// @brief Dense-packed, generational handle-addressed associative slot map backed by a pluggable `InAllocator`.
/// @details Separates a compact 8-byte sparse indirection table (`SparseSlot`) from a tightly packed contiguous dense
///          payload array (`m_denseValues`) and a parallel dense-to-sparse back-reference array (`m_denseToSlot`).
///          - **O(1) Insert / Emplace:** Reuses freed sparse slots from an intrusive LIFO free list or lazily carves a
///            fresh slot, bumping its generation counter to the next odd value.
///          - **O(1) Erase:** Swap-removes the target dense element with the trailing dense element, updates the
///            relocated element's sparse indirection slot, advances the erased slot's generation to an even value, and
///            pushes the slot onto the free list so stale handles are rejected immediately.
///          - **O(1) Lookup:** Validates bounds, odd occupancy bit, and exact 32-bit generation match before indexing
///            into `m_denseValues`.
///          - **Cache-Friendly Iteration:** `begin()` / `end()` and `values()` expose the contiguous `m_denseValues`
///            array with zero holes and zero pointer chasing.
/// @note Raw pointers or references returned by `get()` / `operator[]` are invalidated on dense growth or `erase()`
///       (due to swap-with-last compaction). `HandleType` values remain stable across growth and across erasures of
///       other elements until their own entry is erased or `clear()` / `reset()` is invoked.
/// @tparam InValueType Stored payload type (cannot be const or a reference; must be movable or bitwise relocatable).
/// @tparam InTag Phantom tag differentiating `Handle<InTag>` across unrelated slot maps (defaults to `InValueType`).
/// @tparam InAllocator Engine memory allocator satisfying `gp::concepts::IsAllocator`.
template <typename InValueType, typename InTag, typename InAllocator>
class SlotMap
{
    static_assert(!gp::concepts::IsConst<InValueType>, "gp::SlotMap value type cannot be const.");
    static_assert(!gp::concepts::IsReference<InValueType>, "gp::SlotMap value type cannot be a reference.");
    static_assert(
        std::is_move_constructible_v<InValueType> || gp::concepts::IsRelocatable<InValueType>,
        "gp::SlotMap requires InValueType to be move-constructible or bitwise relocatable."
    );
    static_assert(
        gp::concepts::IsAllocator<InAllocator>, "gp::SlotMap requires InAllocator to satisfy gp::concepts::IsAllocator."
    );

private:
    /// @brief 8-byte sparse indirection entry mapping a handle index to its current dense slot or next free slot.
    struct SparseSlot
    {
        /// @brief Dense payload index when occupied (odd `generation`), or next free sparse slot index when free.
        gp::UInt32 denseOrNextFree{ kInvalidHandleIndex };

        /// @brief Generation counter: odd = live/occupied, even = free/dead (`0` initially when freshly carved).
        gp::UInt32 generation{ 0u };
    };

    static_assert(sizeof(SparseSlot) == 8u, "SlotMap::SparseSlot must be 8 bytes.");

public:
    using ValueType = InValueType;
    using TagType = InTag;
    using HandleType = Handle<InTag>;
    using AllocatorType = InAllocator;
    using SizeType = gp::USize;
    using DifferenceType = gp::ISize;
    using Reference = ValueType&;
    using ConstReference = const ValueType&;
    using Pointer = ValueType*;
    using ConstPointer = const ValueType*;
    using Iterator = Pointer;
    using ConstIterator = ConstPointer;
    using ViewType = VectorView<ValueType>;
    using ConstViewType = ConstVectorView<ValueType>;

    /// @brief Byte alignment enforced on sparse slot table allocations.
    static constexpr gp::UInt32 kSlotAlignment = static_cast<gp::UInt32>(
        alignof(SparseSlot) > gp::memory::kMinimumAlignment ? alignof(SparseSlot) : gp::memory::kMinimumAlignment
    );

    /// @brief Byte alignment enforced on dense value buffer allocations.
    static constexpr gp::UInt32 kValueAlignment = static_cast<gp::UInt32>(
        alignof(InValueType) > gp::memory::kMinimumAlignment ? alignof(InValueType) : gp::memory::kMinimumAlignment
    );

    /// @brief Byte alignment enforced on dense-to-sparse index table allocations.
    static constexpr gp::UInt32 kIndexAlignment = static_cast<gp::UInt32>(
        alignof(gp::UInt32) > gp::memory::kMinimumAlignment ? alignof(gp::UInt32) : gp::memory::kMinimumAlignment
    );

public:
    /// @brief Constructs an empty slot map with zero allocations.
    constexpr SlotMap() noexcept = default;

    /// @brief Constructs an empty slot map bound to a copy of `allocator`.
    /// @param[in] allocator Allocator instance to copy.
    constexpr explicit SlotMap(const InAllocator& allocator) noexcept requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty slot map by moving `allocator`.
    /// @param[in,out] allocator Allocator instance to move from.
    constexpr explicit SlotMap(InAllocator&& allocator) noexcept requires std::is_move_constructible_v<InAllocator>
        : m_allocator(std::move(allocator))
    {}

    /// @brief Copy constructor preserving exact sparse slot indices and generations so existing handles stay valid.
    /// @param[in] other Source slot map to deep-copy.
    SlotMap(const SlotMap& other) noexcept
        requires(std::is_copy_constructible_v<InValueType> && std::is_copy_constructible_v<InAllocator>)
        : m_allocator(other.m_allocator)
    {
        copyStateFrom(other);
    }

    /// @brief Copy constructor with an explicit target allocator, preserving sparse slot indices and generations.
    /// @param[in] other Source slot map to deep-copy.
    /// @param[in] allocator Allocator instance to copy into this slot map.
    SlotMap(const SlotMap& other, const InAllocator& allocator) noexcept
        requires(std::is_copy_constructible_v<InValueType> && std::is_copy_constructible_v<InAllocator>)
        : m_allocator(allocator)
    {
        copyStateFrom(other);
    }

    /// @brief Move constructor transferring buffer ownership in O(1) time.
    /// @param[in,out] other Source slot map, left empty.
    SlotMap(SlotMap&& other) noexcept requires std::is_move_constructible_v<InAllocator>
        : m_allocator(std::move(other.m_allocator))
    {
        stealStateFrom(other);
    }

    /// @brief Destructor destroying all live dense elements and releasing backing buffers to `m_allocator`.
    ~SlotMap() noexcept
    {
        reset();
    }

    /// @brief Copy assignment operator preserving sparse slot indices and generations.
    /// @param[in] other Source slot map to copy from.
    /// @return Reference to `*this`.
    SlotMap& operator=(const SlotMap& other) noexcept
        requires(std::is_copy_constructible_v<InValueType> && std::is_copy_assignable_v<InAllocator>)
    {
        if (this == &other)
        {
            return *this;
        }

        reset();
        m_allocator = other.m_allocator;
        copyStateFrom(other);
        return *this;
    }

    /// @brief Move assignment operator transferring ownership in O(1) time when allocators are equal.
    /// @param[in,out] other Source slot map, left empty.
    /// @return Reference to `*this`.
    SlotMap& operator=(SlotMap&& other) noexcept requires std::is_move_assignable_v<InAllocator>
    {
        if (this == &other)
        {
            return *this;
        }

        reset();
        if constexpr (gp::concepts::IsStatelessAllocator<InAllocator>)
        {
            stealStateFrom(other);
        }
        else if (m_allocator == other.m_allocator)
        {
            stealStateFrom(other);
        }
        else
        {
            m_allocator = std::move(other.m_allocator);
            stealStateFrom(other);
        }
        return *this;
    }

public:
    /// @brief Inserts a copy of `value` into the slot map and returns its generational handle.
    /// @param[in] value Element value to copy into the map.
    /// @return Valid `HandleType` addressing the inserted element, or `HandleType::invalid()` if allocation failed.
    [[nodiscard]] HandleType insert(const InValueType& value) noexcept
        requires std::is_copy_constructible_v<InValueType>
    {
        return emplace(value);
    }

    /// @brief Moves `value` into the slot map and returns its generational handle.
    /// @param[in,out] value Element value to move into the map.
    /// @return Valid `HandleType` addressing the inserted element, or `HandleType::invalid()` if allocation failed.
    [[nodiscard]] HandleType insert(InValueType&& value) noexcept
    {
        return emplace(std::move(value));
    }

    /// @brief Constructs an element in place from `args...` and returns its generational handle.
    /// @details When storage growth is required, stages the constructed value on the stack before reallocating so
    ///          arguments aliasing an existing element inside `m_denseValues` remain safe across reallocation.
    /// @tparam InArgs Constructor argument types forwarded to `InValueType`.
    /// @param[in,out] args Constructor arguments for the new element.
    /// @return Valid `HandleType` addressing the emplaced element, or `HandleType::invalid()` if allocation failed.
    template <typename... InArgs>
    [[nodiscard]] HandleType emplace(InArgs&&... args) noexcept requires std::is_constructible_v<InValueType, InArgs...>
    {
        const bool needsDenseGrow = (m_size >= m_denseCapacity);
        const bool needsSlotGrow = (m_freeHead == kInvalidHandleIndex && m_slotCarvedCount >= m_slotCapacity);

        if (needsDenseGrow || needsSlotGrow) [[unlikely]]
        {
            // Stage on the stack before reallocating so self-referential inserts stay valid.
            InValueType stagedValue(std::forward<InArgs>(args)...);

            if (needsDenseGrow && !growDenseForOneMore()) [[unlikely]]
            {
                return HandleType::invalid();
            }

            if (needsSlotGrow && !growSlotsForOneMore()) [[unlikely]]
            {
                return HandleType::invalid();
            }

            return commitValue(std::move(stagedValue));
        }

        return commitValue(std::forward<InArgs>(args)...);
    }

    /// @brief Removes the element addressed by `handle` in O(1) time and invalidates the handle's generation.
    /// @details Swaps the trailing dense element into the erased dense slot so `m_denseValues` stays contiguous,
    ///          patches the relocated element's sparse indirection slot, advances the erased slot's generation to even,
    ///          and pushes the slot onto the free list.
    /// @param[in] handle Generational handle identifying the element to erase.
    /// @return True if `handle` referred to a live element and was erased; false if invalid or stale.
    bool erase(const HandleType handle) noexcept
    {
        if (!isValid(handle)) [[unlikely]]
        {
            return false;
        }

        const gp::UInt32 slotIdx = handle.index;
        const gp::UInt32 denseIdx = m_slots[slotIdx].denseOrNextFree;
        const gp::UInt32 lastDenseIdx = m_size - 1u;

        gp::memory::destructItem(m_denseValues + denseIdx);

        if (denseIdx != lastDenseIdx)
        {
            gp::memory::relocateConstructItems<InValueType, InValueType>(
                m_denseValues + denseIdx, m_denseValues + lastDenseIdx, 1u
            );
            const gp::UInt32 movedSlotIdx = m_denseToSlot[lastDenseIdx];
            m_denseToSlot[denseIdx] = movedSlotIdx;
            m_slots[movedSlotIdx].denseOrNextFree = denseIdx;
        }

        --m_size;

        // Advance generation from odd (occupied) to even (free), catching any future stale handle lookups.
        ++m_slots[slotIdx].generation;
        m_slots[slotIdx].denseOrNextFree = m_freeHead;
        m_freeHead = slotIdx;
        return true;
    }

    /// @brief Checks whether `handle` currently points to a live entry in this slot map.
    /// @param[in] handle Generational handle to validate.
    /// @return True if `handle` is live and matches the current slot generation, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT bool isValid(const HandleType handle) const noexcept
    {
        if (!handle.isValid() || handle.index >= m_slotCarvedCount)
        {
            return false;
        }

        const SparseSlot& slot = m_slots[handle.index];
        return ((slot.generation & 1u) != 0u) && (slot.generation == handle.generation);
    }

    /// @brief Alias for `isValid(handle)` matching associative container conventions.
    /// @param[in] handle Generational handle to test.
    /// @return True if `handle` refers to a live element, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const HandleType handle) const noexcept
    {
        return isValid(handle);
    }

    /// @brief Looks up the mutable payload addressed by `handle` in O(1) time.
    /// @param[in] handle Generational handle to resolve.
    /// @return Pointer to the live element, or `nullptr` if `handle` is invalid or stale.
    [[nodiscard]] GP_FORCEINLINE_HINT Pointer get(const HandleType handle) noexcept
    {
        if (!isValid(handle)) [[unlikely]]
        {
            return nullptr;
        }
        return m_denseValues + m_slots[handle.index].denseOrNextFree;
    }

    /// @brief Looks up the const payload addressed by `handle` in O(1) time.
    /// @param[in] handle Generational handle to resolve.
    /// @return Const pointer to the live element, or `nullptr` if `handle` is invalid or stale.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstPointer get(const HandleType handle) const noexcept
    {
        if (!isValid(handle)) [[unlikely]]
        {
            return nullptr;
        }
        return m_denseValues + m_slots[handle.index].denseOrNextFree;
    }

    /// @brief Unchecked mutable reference lookup for a handle known to be valid.
    /// @note Triggers `GP_ASSERT` in debug/development builds if `handle` is invalid or stale.
    /// @param[in] handle Live generational handle.
    /// @return Mutable reference to the element.
    [[nodiscard]] GP_FORCEINLINE_HINT Reference operator[](const HandleType handle) noexcept
    {
        GP_ASSERT(isValid(handle) && "SlotMap::operator[] called with invalid or stale handle.");
        return m_denseValues[m_slots[handle.index].denseOrNextFree];
    }

    /// @brief Unchecked const reference lookup for a handle known to be valid.
    /// @note Triggers `GP_ASSERT` in debug/development builds if `handle` is invalid or stale.
    /// @param[in] handle Live generational handle.
    /// @return Const reference to the element.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReference operator[](const HandleType handle) const noexcept
    {
        GP_ASSERT(isValid(handle) && "SlotMap::operator[] called with invalid or stale handle.");
        return m_denseValues[m_slots[handle.index].denseOrNextFree];
    }

    /// @brief Destroys all live elements while retaining allocated buffers and advancing generations.
    /// @details Every previously live sparse slot advances its generation to even and returns to the free list so all
    ///          handles handed out prior to `clear()` remain detectably stale on subsequent re-insertions.
    void clear() noexcept
    {
        if (m_size == 0u)
        {
            return;
        }

        gp::memory::destructItems(m_denseValues, m_size);

        for (gp::UInt32 denseIdx = 0u; denseIdx < m_size; ++denseIdx)
        {
            const gp::UInt32 slotIdx = m_denseToSlot[denseIdx];
            ++m_slots[slotIdx].generation;
            m_slots[slotIdx].denseOrNextFree = m_freeHead;
            m_freeHead = slotIdx;
        }

        m_size = 0u;
    }

    /// @brief Destroys all live elements and releases all sparse and dense buffers back to `m_allocator`.
    void reset() noexcept
    {
        if (m_denseValues != nullptr)
        {
            gp::memory::destructItems(m_denseValues, m_size);
            m_allocator.deallocate(
                m_denseValues, static_cast<gp::USize>(m_denseCapacity) * sizeof(InValueType), kValueAlignment
            );
            m_denseValues = nullptr;
        }

        if (m_denseToSlot != nullptr)
        {
            m_allocator.deallocate(
                m_denseToSlot, static_cast<gp::USize>(m_denseCapacity) * sizeof(gp::UInt32), kIndexAlignment
            );
            m_denseToSlot = nullptr;
        }

        if (m_slots != nullptr)
        {
            m_allocator.deallocate(
                m_slots, static_cast<gp::USize>(m_slotCapacity) * sizeof(SparseSlot), kSlotAlignment
            );
            m_slots = nullptr;
        }

        m_size = 0u;
        m_denseCapacity = 0u;
        m_slotCapacity = 0u;
        m_slotCarvedCount = 0u;
        m_freeHead = kInvalidHandleIndex;
    }

    /// @brief Pre-allocates both sparse slot and dense storage for at least `minCapacity` elements.
    /// @param[in] minCapacity Minimum element capacity to reserve without reallocating on subsequent inserts.
    /// @return True if both sparse and dense capacities are at least `minCapacity`; false if allocation failed.
    bool reserve(const SizeType minCapacity) noexcept
    {
        if (minCapacity == 0u)
        {
            return true;
        }

        if (minCapacity > static_cast<SizeType>(kMaxHandleSlotCapacity)) [[unlikely]]
        {
            GP_ASSERT(false && "SlotMap::reserve() requested capacity exceeding 32-bit handle index limit.");
            return false;
        }

        const gp::UInt32 targetMin = static_cast<gp::UInt32>(minCapacity);

        if (targetMin > m_denseCapacity)
        {
            gp::UInt32 targetDense = gp::memory::calculateSlackReserve<gp::UInt32>(
                m_allocator, targetMin, sizeof(InValueType), true, kValueAlignment
            );
            if (targetDense < targetMin)
            {
                targetDense = targetMin;
            }
            if (targetDense > kMaxHandleSlotCapacity)
            {
                targetDense = kMaxHandleSlotCapacity;
            }
            if (!reallocateDense(targetDense)) [[unlikely]]
            {
                return false;
            }
        }

        if (targetMin > m_slotCapacity)
        {
            gp::UInt32 targetSlots = gp::memory::calculateSlackReserve<gp::UInt32>(
                m_allocator, targetMin, sizeof(SparseSlot), true, kSlotAlignment
            );
            if (targetSlots < targetMin)
            {
                targetSlots = targetMin;
            }
            if (targetSlots > kMaxHandleSlotCapacity)
            {
                targetSlots = kMaxHandleSlotCapacity;
            }
            if (!reallocateSlots(targetSlots)) [[unlikely]]
            {
                return false;
            }
        }

        return true;
    }

    /// @brief Swaps internal buffers, metadata, and allocator state with `other` in O(1) time.
    /// @param[in,out] other Other slot map instance to swap with.
    void swap(SlotMap& other) noexcept
    {
        if (this == &other)
        {
            return;
        }

        std::swap(m_slots, other.m_slots);
        std::swap(m_denseValues, other.m_denseValues);
        std::swap(m_denseToSlot, other.m_denseToSlot);
        std::swap(m_size, other.m_size);
        std::swap(m_denseCapacity, other.m_denseCapacity);
        std::swap(m_slotCapacity, other.m_slotCapacity);
        std::swap(m_slotCarvedCount, other.m_slotCarvedCount);
        std::swap(m_freeHead, other.m_freeHead);

        if constexpr (!gp::concepts::IsStatelessAllocator<InAllocator>)
        {
            std::swap(m_allocator, other.m_allocator);
        }
    }

public:
    /// @brief Returns the number of currently live elements stored in the slot map.
    /// @return Live element count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType size() const noexcept
    {
        return static_cast<SizeType>(m_size);
    }

    /// @brief Returns the currently allocated dense element capacity.
    /// @return Dense capacity in elements.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType capacity() const noexcept
    {
        return static_cast<SizeType>(m_denseCapacity);
    }

    /// @brief Returns the currently allocated sparse slot table capacity.
    /// @return Sparse slot table capacity in slots.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType slotCapacity() const noexcept
    {
        return static_cast<SizeType>(m_slotCapacity);
    }

    /// @brief Checks whether the slot map contains zero live elements.
    /// @return True if `size() == 0`, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isEmpty() const noexcept
    {
        return m_size == 0u;
    }

    /// @brief Returns a mutable contiguous view over all live dense elements.
    /// @return `VectorView<ValueType>` spanning `[m_denseValues, m_denseValues + m_size)`.
    [[nodiscard]] GP_FORCEINLINE_HINT ViewType values() noexcept
    {
        return ViewType(m_denseValues, static_cast<SizeType>(m_size));
    }

    /// @brief Returns a const contiguous view over all live dense elements.
    /// @return `ConstVectorView<ValueType>` spanning `[m_denseValues, m_denseValues + m_size)`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstViewType values() const noexcept
    {
        return ConstViewType(m_denseValues, static_cast<SizeType>(m_size));
    }

    /// @brief Returns a raw mutable pointer to the contiguous dense element array.
    /// @return Pointer to the first dense element, or `nullptr` if unallocated.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr Pointer data() noexcept
    {
        return m_denseValues;
    }

    /// @brief Returns a raw const pointer to the contiguous dense element array.
    /// @return Const pointer to the first dense element, or `nullptr` if unallocated.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr ConstPointer data() const noexcept
    {
        return m_denseValues;
    }

    /// @brief Returns the live generational handle corresponding to dense element index `denseIndex`.
    /// @param[in] denseIndex Zero-based index in `[0, size())`.
    /// @return Valid `HandleType` for the entry at `denseIndex`, or `HandleType::invalid()` if out of bounds.
    [[nodiscard]] GP_FORCEINLINE_HINT HandleType handleAtDenseIndex(const gp::UInt32 denseIndex) const noexcept
    {
        if (denseIndex >= m_size) [[unlikely]]
        {
            return HandleType::invalid();
        }
        const gp::UInt32 slotIdx = m_denseToSlot[denseIndex];
        return HandleType{ slotIdx, m_slots[slotIdx].generation };
    }

    /// @brief Invokes `callback(handle, value)` for every live entry in dense array order.
    /// @note Mutating the slot map (inserting or erasing) inside `callback` is unsupported and may skip entries.
    /// @tparam InCallback Callable invocable with `(HandleType, Reference)`.
    /// @param[in,out] callback Visitor invoked per live entry.
    template <typename InCallback>
    void forEach(InCallback&& callback) noexcept
    {
        for (gp::UInt32 denseIdx = 0u; denseIdx < m_size; ++denseIdx)
        {
            const gp::UInt32 slotIdx = m_denseToSlot[denseIdx];
            const HandleType handle{ slotIdx, m_slots[slotIdx].generation };
            callback(handle, m_denseValues[denseIdx]);
        }
    }

    /// @brief Invokes `callback(handle, value)` for every live entry in dense array order (const overload).
    /// @tparam InCallback Callable invocable with `(HandleType, ConstReference)`.
    /// @param[in,out] callback Visitor invoked per live entry.
    template <typename InCallback>
    void forEach(InCallback&& callback) const noexcept
    {
        for (gp::UInt32 denseIdx = 0u; denseIdx < m_size; ++denseIdx)
        {
            const gp::UInt32 slotIdx = m_denseToSlot[denseIdx];
            const HandleType handle{ slotIdx, m_slots[slotIdx].generation };
            callback(handle, m_denseValues[denseIdx]);
        }
    }

    /// @brief Returns a mutable iterator to the first dense element.
    /// @return Pointer to the start of `m_denseValues`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr Iterator begin() noexcept
    {
        return m_denseValues;
    }

    /// @brief Returns a mutable iterator past the last dense element.
    /// @return Pointer one past the last live element in `m_denseValues`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr Iterator end() noexcept
    {
        return m_denseValues + m_size;
    }

    /// @brief Returns a const iterator to the first dense element.
    /// @return Const pointer to the start of `m_denseValues`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr ConstIterator begin() const noexcept
    {
        return m_denseValues;
    }

    /// @brief Returns a const iterator past the last dense element.
    /// @return Const pointer one past the last live element in `m_denseValues`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr ConstIterator end() const noexcept
    {
        return m_denseValues + m_size;
    }

    /// @brief Returns a const iterator to the first dense element.
    /// @return Const pointer to the start of `m_denseValues`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr ConstIterator cbegin() const noexcept
    {
        return m_denseValues;
    }

    /// @brief Returns a const iterator past the last dense element.
    /// @return Const pointer one past the last live element in `m_denseValues`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr ConstIterator cend() const noexcept
    {
        return m_denseValues + m_size;
    }

    /// @brief Returns a mutable reference to the bound allocator instance.
    /// @return Reference to `m_allocator`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr AllocatorType& getAllocator() noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the bound allocator instance.
    /// @return Const reference to `m_allocator`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr const AllocatorType& getAllocator() const noexcept
    {
        return m_allocator;
    }

private:
    /// @brief Constructs a new element at `m_denseValues[m_size]` and links it to a recycled or freshly carved slot.
    template <typename... InArgs>
    [[nodiscard]] GP_FORCEINLINE_HINT HandleType commitValue(InArgs&&... args) noexcept
    {
        gp::UInt32 slotIdx = kInvalidHandleIndex;
        if (m_freeHead != kInvalidHandleIndex) [[likely]]
        {
            slotIdx = m_freeHead;
            m_freeHead = m_slots[slotIdx].denseOrNextFree;
        }
        else
        {
            slotIdx = m_slotCarvedCount++;
            m_slots[slotIdx].generation = 0u;
        }

        const gp::UInt32 denseIdx = m_size;
        ::new (static_cast<void*>(m_denseValues + denseIdx)) InValueType(std::forward<InArgs>(args)...);
        m_denseToSlot[denseIdx] = slotIdx;

        // Generation starts even (0 or post-erase even); incrementing yields an odd non-zero live generation.
        ++m_slots[slotIdx].generation;
        if (m_slots[slotIdx].generation == 0u) [[unlikely]]
        {
            m_slots[slotIdx].generation = 1u;
        }
        m_slots[slotIdx].denseOrNextFree = denseIdx;
        ++m_size;

        return HandleType{ slotIdx, m_slots[slotIdx].generation };
    }

    /// @brief Grows the dense value and back-reference arrays to fit at least one additional element.
    [[nodiscard]] bool growDenseForOneMore() noexcept
    {
        if (m_denseCapacity >= kMaxHandleSlotCapacity) [[unlikely]]
        {
            return false;
        }

        const gp::UInt32 minRequired = m_denseCapacity + 1u;
        gp::UInt32 nextCapacity = gp::memory::calculateSlackGrow<gp::UInt32>(
            m_allocator, minRequired, m_denseCapacity, sizeof(InValueType), true, kValueAlignment
        );
        if (nextCapacity < minRequired)
        {
            nextCapacity = minRequired;
        }
        if (nextCapacity > kMaxHandleSlotCapacity)
        {
            nextCapacity = kMaxHandleSlotCapacity;
        }

        return reallocateDense(nextCapacity);
    }

    /// @brief Grows the sparse slot table to fit at least one additional carved slot.
    [[nodiscard]] bool growSlotsForOneMore() noexcept
    {
        if (m_slotCapacity >= kMaxHandleSlotCapacity) [[unlikely]]
        {
            return false;
        }

        const gp::UInt32 minRequired = m_slotCapacity + 1u;
        gp::UInt32 nextCapacity = gp::memory::calculateSlackGrow<gp::UInt32>(
            m_allocator, minRequired, m_slotCapacity, sizeof(SparseSlot), true, kSlotAlignment
        );
        if (nextCapacity < minRequired)
        {
            nextCapacity = minRequired;
        }
        if (nextCapacity > kMaxHandleSlotCapacity)
        {
            nextCapacity = kMaxHandleSlotCapacity;
        }

        return reallocateSlots(nextCapacity);
    }

    /// @brief Reallocates `m_denseValues` and `m_denseToSlot` to `newCapacity` elements, preserving live payloads.
    [[nodiscard]] bool reallocateDense(const gp::UInt32 newCapacity) noexcept
    {
        const gp::USize newValueBytes = static_cast<gp::USize>(newCapacity) * sizeof(InValueType);
        InValueType* const newValues = static_cast<InValueType*>(m_allocator.allocate(newValueBytes, kValueAlignment));
        if (newValues == nullptr) [[unlikely]]
        {
            return false;
        }

        const gp::USize newIndexBytes = static_cast<gp::USize>(newCapacity) * sizeof(gp::UInt32);
        gp::UInt32* const newDenseToSlot =
            static_cast<gp::UInt32*>(m_allocator.allocate(newIndexBytes, kIndexAlignment));
        if (newDenseToSlot == nullptr) [[unlikely]]
        {
            m_allocator.deallocate(newValues, newValueBytes, kValueAlignment);
            return false;
        }

        if (m_size > 0u)
        {
            gp::memory::relocateConstructItems<InValueType, InValueType>(newValues, m_denseValues, m_size);
            gp::memory::copyMemory(newDenseToSlot, m_denseToSlot, static_cast<gp::USize>(m_size) * sizeof(gp::UInt32));
        }

        if (m_denseValues != nullptr)
        {
            m_allocator.deallocate(
                m_denseValues, static_cast<gp::USize>(m_denseCapacity) * sizeof(InValueType), kValueAlignment
            );
        }
        if (m_denseToSlot != nullptr)
        {
            m_allocator.deallocate(
                m_denseToSlot, static_cast<gp::USize>(m_denseCapacity) * sizeof(gp::UInt32), kIndexAlignment
            );
        }

        m_denseValues = newValues;
        m_denseToSlot = newDenseToSlot;
        m_denseCapacity = newCapacity;
        return true;
    }

    /// @brief Reallocates `m_slots` to `newCapacity` sparse slots, preserving all carved generations and free links.
    [[nodiscard]] bool reallocateSlots(const gp::UInt32 newCapacity) noexcept
    {
        const gp::USize newSlotBytes = static_cast<gp::USize>(newCapacity) * sizeof(SparseSlot);
        SparseSlot* const newSlots = static_cast<SparseSlot*>(m_allocator.allocate(newSlotBytes, kSlotAlignment));
        if (newSlots == nullptr) [[unlikely]]
        {
            return false;
        }

        if (m_slotCarvedCount > 0u)
        {
            gp::memory::copyMemory(newSlots, m_slots, static_cast<gp::USize>(m_slotCarvedCount) * sizeof(SparseSlot));
        }

        if (m_slots != nullptr)
        {
            m_allocator.deallocate(
                m_slots, static_cast<gp::USize>(m_slotCapacity) * sizeof(SparseSlot), kSlotAlignment
            );
        }

        m_slots = newSlots;
        m_slotCapacity = newCapacity;
        return true;
    }

    /// @brief Deep-copies sparse slots, free list, dense payloads, and back-references from `other`.
    void copyStateFrom(const SlotMap& other) noexcept
    {
        if (other.m_slotCarvedCount == 0u)
        {
            return;
        }

        if (!reallocateSlots(other.m_slotCarvedCount)) [[unlikely]]
        {
            return;
        }

        if (other.m_size > 0u && !reallocateDense(other.m_size)) [[unlikely]]
        {
            reset();
            return;
        }

        gp::memory::copyMemory(
            m_slots, other.m_slots, static_cast<gp::USize>(other.m_slotCarvedCount) * sizeof(SparseSlot)
        );
        m_slotCarvedCount = other.m_slotCarvedCount;
        m_freeHead = other.m_freeHead;

        if (other.m_size > 0u)
        {
            gp::memory::constructItems<InValueType, InValueType>(m_denseValues, other.m_denseValues, other.m_size);
            gp::memory::copyMemory(
                m_denseToSlot, other.m_denseToSlot, static_cast<gp::USize>(other.m_size) * sizeof(gp::UInt32)
            );
            m_size = other.m_size;
        }
    }

    /// @brief Steals raw pointers and counters from `other` in O(1) time, leaving `other` empty.
    void stealStateFrom(SlotMap& other) noexcept
    {
        m_slots = other.m_slots;
        m_denseValues = other.m_denseValues;
        m_denseToSlot = other.m_denseToSlot;
        m_size = other.m_size;
        m_denseCapacity = other.m_denseCapacity;
        m_slotCapacity = other.m_slotCapacity;
        m_slotCarvedCount = other.m_slotCarvedCount;
        m_freeHead = other.m_freeHead;

        other.m_slots = nullptr;
        other.m_denseValues = nullptr;
        other.m_denseToSlot = nullptr;
        other.m_size = 0u;
        other.m_denseCapacity = 0u;
        other.m_slotCapacity = 0u;
        other.m_slotCarvedCount = 0u;
        other.m_freeHead = kInvalidHandleIndex;
    }

private:
    /// @brief Sparse indirection table indexed by `HandleType::index`.
    SparseSlot* m_slots{ nullptr };

    /// @brief Contiguous dense payload array storing live elements in `[0, m_size)`.
    InValueType* m_denseValues{ nullptr };

    /// @brief Parallel array mapping dense index `d` back to its owning sparse slot index in `m_slots`.
    gp::UInt32* m_denseToSlot{ nullptr };

    /// @brief Number of currently live elements in `m_denseValues`.
    gp::UInt32 m_size{ 0u };

    /// @brief Allocated element capacity of `m_denseValues` and `m_denseToSlot`.
    gp::UInt32 m_denseCapacity{ 0u };

    /// @brief Allocated slot capacity of `m_slots`.
    gp::UInt32 m_slotCapacity{ 0u };

    /// @brief High-water mark of carved slots in `[0, m_slotCarvedCount)` with initialized generations.
    gp::UInt32 m_slotCarvedCount{ 0u };

    /// @brief Head sparse slot index of the intrusive LIFO free list, or `kInvalidHandleIndex` when empty.
    gp::UInt32 m_freeHead{ kInvalidHandleIndex };

    /// @brief Bound allocator instance (zero bytes when stateless via `GP_NO_UNIQUE_ADDRESS`).
    GP_NO_UNIQUE_ADDRESS InAllocator m_allocator{};
};

}   // namespace gp
