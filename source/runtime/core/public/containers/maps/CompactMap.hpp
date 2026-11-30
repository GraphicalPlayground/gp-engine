// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissGroup.hpp"
#include "containers/maps/Map.hpp"
#include "containers/maps/MapTypes.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "memory/allocators/AllocatorConcepts.hpp"
#include "memory/allocators/FixedBufferAllocator.hpp"     // IWYU pragma: keep
#include "memory/allocators/HeapAllocator.hpp"            // IWYU pragma: keep
#include "memory/allocators/InlineAllocator.hpp"          // IWYU pragma: keep
#include "memory/allocators/PolymorphicAllocator.hpp"     // IWYU pragma: keep
#include "memory/allocators/ThreadScratchAllocator.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"
#include "memory/MemoryBase.hpp"
#include "memory/utils/MemoryOps.hpp"
#include "templates/Pair.hpp"
#include <compare>   // IWYU pragma: keep
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <new>   // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp
{

namespace container::detail
{

/// @brief Contiguous random-access iterator over the dense entry array of `gp::CompactMap` / `gp::CompactMultiMap`.
/// @details Traverses packed entries `[0 .. size - 1]` directly with zero holes and full hardware prefetching.
/// @tparam InKeyType Unqualified map key type.
/// @tparam InValueType Unqualified mapped value type.
/// @tparam InIsConst True for `ConstIterator`, false for mutable `Iterator`.
template <typename InKeyType, typename InValueType, bool InIsConst>
class CompactMapIterator
{
    template <typename InK, typename InV, bool InOtherConst>
    friend class CompactMapIterator;

    template <typename InK, typename InV, typename InH, typename InE, typename InA, bool InAllowDup>
    friend class CompactMapBase;

    template <typename InK, typename InV, typename InH, typename InE, typename InA>
    friend class gp::CompactMap;

    template <typename InK, typename InV, typename InH, typename InE, typename InA>
    friend class gp::CompactMultiMap;

public:
    using SlotType = SwissMapSlot<InKeyType, InValueType>;
    using EntryType =
        std::conditional_t<InIsConst, const Pair<const InKeyType, InValueType>, Pair<const InKeyType, InValueType>>;
    using ValueRefType = std::conditional_t<InIsConst, const InValueType&, InValueType&>;

    using iterator_category = std::random_access_iterator_tag;
    using iterator_concept = std::random_access_iterator_tag;
    using value_type = Pair<const InKeyType, InValueType>;
    using difference_type = gp::ISize;
    using pointer = EntryType*;
    using reference = EntryType&;

public:
    /// @brief Constructs a null iterator.
    [[nodiscard]] constexpr CompactMapIterator() noexcept = default;

    /// @brief Implicit conversion from mutable iterator to const iterator.
    /// @tparam InOtherConst Must be `false` when `InIsConst == true`.
    /// @param[in] other Source mutable iterator.
    template <bool InOtherConst>
    requires(InIsConst && !InOtherConst) [[nodiscard]] constexpr CompactMapIterator(
        const CompactMapIterator<InKeyType, InValueType, InOtherConst>& other
    ) noexcept
        : m_slot(other.m_slot)
    {}

public:
    /// @brief Dereferences the current dense key-value pair.
    /// @return Reference to `Pair<const Key, Value>`.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator*() const noexcept
    {
        return m_slot->value;
    }

    /// @brief Returns a pointer to the current dense key-value pair.
    /// @return Pointer to `Pair<const Key, Value>`.
    [[nodiscard]] GP_FORCEINLINE_HINT pointer operator->() const noexcept
    {
        return &m_slot->value;
    }

    /// @brief Returns an immutable reference to the current entry's key.
    /// @return Const key reference.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& key() const noexcept
    {
        return m_slot->mutableValue.first;
    }

    /// @brief Returns a reference to the current entry's mapped value.
    /// @return Value reference.
    [[nodiscard]] GP_FORCEINLINE_HINT ValueRefType value() const noexcept
    {
        return m_slot->mutableValue.second;
    }

    /// @brief Random-access indexing relative to the current dense position.
    /// @param[in] offset Signed element offset.
    /// @return Reference to the offset entry.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator[](const difference_type offset) const noexcept
    {
        return (m_slot + offset)->value;
    }

    /// @brief Pre-increments the iterator.
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator& operator++() noexcept
    {
        ++m_slot;
        return *this;
    }

    /// @brief Post-increments the iterator.
    /// @return Copy prior to advancing.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator operator++(int) noexcept
    {
        const CompactMapIterator copy(*this);
        ++m_slot;
        return copy;
    }

    /// @brief Pre-decrements the iterator.
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator& operator--() noexcept
    {
        --m_slot;
        return *this;
    }

    /// @brief Post-decrements the iterator.
    /// @return Copy prior to decrementing.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator operator--(int) noexcept
    {
        const CompactMapIterator copy(*this);
        --m_slot;
        return copy;
    }

    /// @brief Advances by @p delta entries.
    /// @param[in] delta Signed offset.
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator& operator+=(const difference_type delta) noexcept
    {
        m_slot += delta;
        return *this;
    }

    /// @brief Retreats by @p delta entries.
    /// @param[in] delta Signed offset.
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator& operator-=(const difference_type delta) noexcept
    {
        m_slot -= delta;
        return *this;
    }

    /// @brief Returns an iterator advanced by @p delta.
    /// @param[in] delta Signed offset.
    /// @return Offset iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr CompactMapIterator operator+(const difference_type delta) const noexcept
    {
        return CompactMapIterator(m_slot + delta);
    }

    /// @brief Returns an iterator retreated by @p delta.
    /// @param[in] delta Signed offset.
    /// @return Offset iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr CompactMapIterator operator-(const difference_type delta) const noexcept
    {
        return CompactMapIterator(m_slot - delta);
    }

    /// @brief Computes signed distance between two dense iterators.
    /// @tparam InOtherConst Constness of right-hand iterator.
    /// @param[in] other Right-hand iterator.
    /// @return Signed element distance.
    template <bool InOtherConst>
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr difference_type
        operator-(const CompactMapIterator<InKeyType, InValueType, InOtherConst>& other) const noexcept
    {
        return static_cast<difference_type>(m_slot - other.m_slot);
    }

    /// @brief Compares two iterators for equality.
    template <bool InOtherConst>
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool
        operator==(const CompactMapIterator<InKeyType, InValueType, InOtherConst>& other) const noexcept
    {
        return m_slot == other.m_slot;
    }

    /// @brief Three-way comparison ordered by dense array address.
    template <bool InOtherConst>
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr auto
        operator<=>(const CompactMapIterator<InKeyType, InValueType, InOtherConst>& other) const noexcept
    {
        return m_slot <=> other.m_slot;
    }

private:
    [[nodiscard]] constexpr explicit CompactMapIterator(SlotType* const slot) noexcept
        : m_slot(slot)
    {}

private:
    SlotType* m_slot{ nullptr };
};

/// @brief Commutative `delta + it` addition for `CompactMapIterator`.
template <typename InKeyType, typename InValueType, bool InIsConst>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr CompactMapIterator<InKeyType, InValueType, InIsConst>
    operator+(const gp::ISize delta, const CompactMapIterator<InKeyType, InValueType, InIsConst>& it) noexcept
{
    return it + delta;
}

/// @brief Shared storage engine for `gp::CompactMap` and `gp::CompactMultiMap` (ADR-0062).
/// @details Decouples dense contiguous payload storage (`m_entries[0 .. m_size - 1]`) from a lightweight 5-byte/slot
///          SwissTable index table (`ctrl[]` + `UInt32 denseIndex[]`). Guarantees zero-hole linear iteration, O(1)
///          tail-swap erasure, and minimal hash-index cache footprint even for large mapped payloads.
/// @tparam InKeyType Key type.
/// @tparam InValueType Mapped value type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
/// @tparam InAllowDuplicates False for `CompactMap`, true for `CompactMultiMap`.
template <
    typename InKeyType,
    typename InValueType,
    typename InHash,
    typename InEqual,
    typename InAllocator,
    bool InAllowDuplicates>
class CompactMapBase
{
    static_assert(!gp::concepts::IsConst<InKeyType>, "CompactMap key type cannot be const.");
    static_assert(!gp::concepts::IsReference<InKeyType>, "CompactMap key type cannot be a reference.");
    static_assert(!gp::concepts::IsConst<InValueType>, "CompactMap value type cannot be const.");
    static_assert(!gp::concepts::IsReference<InValueType>, "CompactMap value type cannot be a reference.");
    static_assert(gp::container::IsMapHasher<InHash, InKeyType>, "CompactMap requires valid InHash.");
    static_assert(gp::container::IsMapKeyEqual<InEqual, InKeyType>, "CompactMap requires valid InEqual.");
    static_assert(gp::concepts::IsAllocator<InAllocator>, "CompactMap requires InAllocator to satisfy IsAllocator.");

protected:
    using CtrlType = SwissCtrl;
    using GroupType = SwissGroup;
    using SlotType = SwissMapSlot<InKeyType, InValueType>;

    struct FindInsertResult
    {
        gp::USize index{ 0u };
        gp::USize groupOffset{ 0u };
    };

public:
    using KeyType = InKeyType;
    using MappedType = InValueType;
    using ValueType = Pair<const InKeyType, InValueType>;
    using MutableValueType = Pair<InKeyType, InValueType>;
    using HashType = InHash;
    using EqualType = InEqual;
    using AllocatorType = InAllocator;
    using SizeType = gp::USize;
    using DifferenceType = gp::ISize;
    using Reference = ValueType&;
    using ConstReference = const ValueType&;
    using Pointer = ValueType*;
    using ConstPointer = const ValueType*;
    using Iterator = CompactMapIterator<InKeyType, InValueType, false>;
    using ConstIterator = CompactMapIterator<InKeyType, InValueType, true>;
    using ReverseIterator = std::reverse_iterator<Iterator>;
    using ConstReverseIterator = std::reverse_iterator<ConstIterator>;

    static constexpr SizeType kGroupWidth = GroupType::kWidth;
    static constexpr gp::UInt32 kEntryAlignment = static_cast<gp::UInt32>(
        alignof(SlotType) > gp::memory::kMinimumAlignment ? alignof(SlotType) : gp::memory::kMinimumAlignment
    );
    static constexpr gp::UInt32 kIndexAlignment = static_cast<gp::UInt32>(
        kGroupWidth > gp::memory::kMinimumAlignment ? kGroupWidth : gp::memory::kMinimumAlignment
    );
    static constexpr bool kIsSlotRelocatable =
        gp::concepts::IsRelocatable<InKeyType> && gp::concepts::IsRelocatable<InValueType>;

public:
    /// @brief Default constructor (zero heap allocations).
    [[nodiscard]] CompactMapBase() noexcept = default;

    /// @brief Constructs an empty compact map with a copy of @p allocator.
    [[nodiscard]] explicit CompactMapBase(const InAllocator& allocator) noexcept
        requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty compact map by moving @p allocator.
    [[nodiscard]] explicit CompactMapBase(InAllocator&& allocator) noexcept
        requires std::is_move_constructible_v<InAllocator>
        : m_allocator(std::move(allocator))
    {}

    /// @brief Constructs an empty compact map pre-reserved for @p initialCount entries.
    [[nodiscard]] explicit CompactMapBase(
        const SizeType initialCount, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : m_hash(hash)
        , m_equal(equal)
    {
        if (initialCount > 0u)
        {
            (void)reserve(initialCount);
        }
    }

    /// @brief Copy constructor.
    [[nodiscard]] CompactMapBase(const CompactMapBase& other) noexcept
        requires(std::is_copy_constructible_v<InKeyType> && std::is_copy_constructible_v<InValueType>)
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(initCopyAllocator(other.m_allocator))
    {
        copyFromOther(other);
    }

    /// @brief Move constructor.
    [[nodiscard]] CompactMapBase(CompactMapBase&& other) noexcept
        : m_hash(std::move(other.m_hash))
        , m_equal(std::move(other.m_equal))
    {
        if constexpr (std::is_move_constructible_v<InAllocator>)
        {
            m_allocator = std::move(other.m_allocator);
            if (m_allocator == other.m_allocator)
            {
                stealStorageFrom(other);
                return;
            }
        }
        moveElementsFrom(other);
        other.reset();
    }

    /// @brief Destructor.
    ~CompactMapBase() noexcept
    {
        reset();
    }

public:
    /// @brief Copy assignment operator.
    CompactMapBase& operator=(const CompactMapBase& other) noexcept
        requires(std::is_copy_constructible_v<InKeyType> && std::is_copy_constructible_v<InValueType>)
    {
        if (this == &other) [[unlikely]]
        {
            return *this;
        }
        if constexpr (std::is_copy_assignable_v<InHash>)
        {
            m_hash = other.m_hash;
        }
        if constexpr (std::is_copy_assignable_v<InEqual>)
        {
            m_equal = other.m_equal;
        }
        clear();
        copyFromOther(other);
        return *this;
    }

    /// @brief Move assignment operator.
    CompactMapBase& operator=(CompactMapBase&& other) noexcept
    {
        if (this == &other) [[unlikely]]
        {
            return *this;
        }
        if constexpr (std::is_move_assignable_v<InHash>)
        {
            m_hash = std::move(other.m_hash);
        }
        if constexpr (std::is_move_assignable_v<InEqual>)
        {
            m_equal = std::move(other.m_equal);
        }
        if constexpr (std::is_move_assignable_v<InAllocator>)
        {
            if (m_allocator == other.m_allocator)
            {
                reset();
                m_allocator = std::move(other.m_allocator);
                stealStorageFrom(other);
                return *this;
            }
        }
        clear();
        moveElementsFrom(other);
        other.reset();
        return *this;
    }

public:
    /// @brief Returns a random-access iterator to the first dense entry.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator begin() noexcept
    {
        return Iterator(m_entries);
    }

    /// @brief Returns a const random-access iterator to the first dense entry.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator begin() const noexcept
    {
        return ConstIterator(m_entries);
    }

    /// @brief Returns a const random-access iterator to the first dense entry.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cbegin() const noexcept
    {
        return ConstIterator(m_entries);
    }

    /// @brief Returns a random-access past-the-end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator end() noexcept
    {
        return Iterator(m_entries + m_size);
    }

    /// @brief Returns a const random-access past-the-end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator end() const noexcept
    {
        return ConstIterator(m_entries + m_size);
    }

    /// @brief Returns a const random-access past-the-end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cend() const noexcept
    {
        return ConstIterator(m_entries + m_size);
    }

    /// @brief Returns a reverse iterator to the last dense entry.
    [[nodiscard]] GP_FORCEINLINE_HINT ReverseIterator rbegin() noexcept
    {
        return ReverseIterator(end());
    }

    /// @brief Returns a const reverse iterator to the last dense entry.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReverseIterator rbegin() const noexcept
    {
        return ConstReverseIterator(end());
    }

    /// @brief Returns a reverse past-the-beginning iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ReverseIterator rend() noexcept
    {
        return ReverseIterator(begin());
    }

    /// @brief Returns a const reverse past-the-beginning iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReverseIterator rend() const noexcept
    {
        return ConstReverseIterator(begin());
    }

    /// @brief Direct O(1) access to the dense entry at index @p denseIndex in `[0, size() - 1]`.
    /// @param[in] denseIndex Zero-based index into the contiguous dense buffer.
    /// @return Reference to `Pair<const Key, Value>`.
    [[nodiscard]] GP_FORCEINLINE_HINT Reference entryAt(const SizeType denseIndex) noexcept
    {
        GP_ASSERT(denseIndex < m_size, "CompactMap::entryAt index out of bounds.");
        return m_entries[denseIndex].value;
    }

    /// @brief Const O(1) access to the dense entry at index @p denseIndex.
    /// @param[in] denseIndex Zero-based dense index.
    /// @return Const reference to `Pair<const Key, Value>`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReference entryAt(const SizeType denseIndex) const noexcept
    {
        GP_ASSERT(denseIndex < m_size, "CompactMap::entryAt const index out of bounds.");
        return m_entries[denseIndex].value;
    }

public:
    /// @brief Returns the number of live packed entries.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType size() const noexcept
    {
        return m_size;
    }

    /// @brief Checks whether the map contains zero entries.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isEmpty() const noexcept
    {
        return m_size == 0u;
    }

    /// @brief Returns current dense entry buffer capacity.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType capacity() const noexcept
    {
        return m_entryCapacity;
    }

    /// @brief Returns current SwissTable index slot capacity (`2^k - 1`, or `0`).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType indexCapacity() const noexcept
    {
        return m_indexCapacity;
    }

    /// @brief Computes index table load factor (`size() / indexCapacity()`).
    [[nodiscard]] GP_FORCEINLINE_HINT gp::Float32 loadFactor() const noexcept
    {
        return m_indexCapacity == 0u ? 0.0f
                                     : static_cast<gp::Float32>(m_size) / static_cast<gp::Float32>(m_indexCapacity);
    }

    /// @brief Returns total bytes currently allocated across both dense entries and index table.
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType getAllocatedSize() const noexcept
    {
        SizeType total = m_entryCapacity * sizeof(SlotType);
        if (m_indexCapacity > 0u)
        {
            total += computeIndexBytes(m_indexCapacity);
        }
        return total;
    }

    /// @brief Reserves both dense entry storage and hash index capacity for @p expectedCount entries.
    /// @param[in] expectedCount Minimum live entries to hold without reallocating.
    /// @return True on success, false if allocator allocation fails.
    bool reserve(const SizeType expectedCount) noexcept
    {
        if (expectedCount == 0u)
        {
            return true;
        }
        if (expectedCount > std::numeric_limits<gp::UInt32>::max() - 1u) [[unlikely]]
        {
            return false;
        }
        if (expectedCount > m_entryCapacity)
        {
            if (!growEntryBuffer(expectedCount))
            {
                return false;
            }
        }
        if (expectedCount > swissCapacityToGrowth(m_indexCapacity))
        {
            const SizeType targetIndexCap = swissNormalizeCapacity(expectedCount);
            if (!rehashIndexToCapacity(targetIndexCap))
            {
                return false;
            }
        }
        else if (expectedCount > m_size && (expectedCount - m_size) > m_growthLeft && m_indexCapacity > 0u)
        {
            rebuildIndexInPlace();
        }
        return true;
    }

    /// @brief Rehashes the hash index table to hold at least @p minIndexSlots slots.
    /// @param[in] minIndexSlots Minimum physical index table slots.
    /// @return True on success, false on overflow or allocation failure.
    bool rehash(const SizeType minIndexSlots) noexcept
    {
        constexpr SizeType kMaxCap = (static_cast<SizeType>(1u) << (sizeof(SizeType) * 8u - 1u)) - 1u;
        if (minIndexSlots > kMaxCap) [[unlikely]]
        {
            return false;
        }
        SizeType targetCap = swissNormalizeCapacity(m_size);
        if (minIndexSlots > targetCap)
        {
            targetCap = kGroupWidth - 1u;
            while (targetCap < minIndexSlots)
            {
                if (targetCap >= kMaxCap) [[unlikely]]
                {
                    return false;
                }
                targetCap = (targetCap * 2u) + 1u;
            }
        }
        if (targetCap == 0u)
        {
            reset();
            return true;
        }
        if (targetCap == m_indexCapacity)
        {
            rebuildIndexInPlace();
            return true;
        }
        return rehashIndexToCapacity(targetCap);
    }

    /// @brief Shrinks dense buffer and hash index to fit `size()` (frees all memory when empty).
    /// @return True on success, false if reallocation fails.
    bool shrinkToFit() noexcept
    {
        if (m_size == 0u)
        {
            reset();
            return true;
        }
        if (m_size < m_entryCapacity)
        {
            if (!growEntryBuffer(m_size))
            {
                return false;
            }
        }
        const SizeType minIdxCap = swissNormalizeCapacity(m_size);
        if (minIdxCap < m_indexCapacity)
        {
            return rehashIndexToCapacity(minIdxCap);
        }
        if (m_growthLeft < (swissCapacityToGrowth(m_indexCapacity) - m_size))
        {
            rebuildIndexInPlace();
        }
        return true;
    }

    /// @brief Destroys all live entries while keeping dense and index allocations intact for reuse.
    void clear() noexcept
    {
        destroyAllEntries();
        m_size = 0u;
        if (m_indexCapacity > 0u)
        {
            resetCtrlArray();
            m_growthLeft = swissCapacityToGrowth(m_indexCapacity);
        }
    }

    /// @brief Destroys all live entries and releases both dense and index buffers back to `m_allocator`.
    void reset() noexcept
    {
        destroyAllEntries();
        if (m_entries != nullptr && m_entryCapacity > 0u)
        {
            m_allocator.deallocate(m_entries, m_entryCapacity * sizeof(SlotType), kEntryAlignment);
        }
        if (m_indexCapacity > 0u)
        {
            m_allocator.deallocate(m_ctrl, computeIndexBytes(m_indexCapacity), kIndexAlignment);
        }
        m_entries = nullptr;
        m_entryCapacity = 0u;
        m_size = 0u;
        m_ctrl = swissEmptyGroupCtrl();
        m_indices = nullptr;
        m_indexCapacity = 0u;
        m_growthLeft = 0u;
    }

public:
    /// @brief Erases the entry at @p pos via O(1) tail-swap compaction and returns an iterator to the next unvisited
    ///        dense entry (the swapped-in element at the same index, or `end()`).
    /// @param[in] pos Valid dereferenceable iterator into this compact map.
    /// @return Iterator safe to continue an erase-during-iteration loop.
    Iterator erase(const ConstIterator pos) noexcept
    {
        GP_ASSERT(
            pos.m_slot != nullptr && pos.m_slot >= m_entries && pos.m_slot < (m_entries + m_size),
            "CompactMap::erase(iterator) requires a valid dereferenceable iterator."
        );
        const gp::UInt32 denseIdx = static_cast<gp::UInt32>(pos.m_slot - m_entries);
        const gp::UInt64 hash = hashKey(m_entries[denseIdx].mutableValue.first);
        const SizeType indexSlot = findIndexSlotByDenseIdx(hash, denseIdx);
        GP_ASSERT(indexSlot != kInvalidSlot, "CompactMap index table corrupted.");
        eraseAtIndexSlot(indexSlot, denseIdx);
        return Iterator(m_entries + denseIdx);
    }

    /// @brief Removes all entries satisfying `predicate(key, value)` in a single dense pass.
    /// @tparam InPredicate Callable accepting `(const InKeyType&, InValueType&)` returning `bool`.
    /// @param[in] predicate Filter predicate.
    /// @return Number of entries removed.
    template <typename InPredicate>
    SizeType eraseIf(InPredicate&& predicate) noexcept
    {
        SizeType removed = 0u;
        for (Iterator it = begin(); it != end();)
        {
            if (predicate(it.key(), it.value()))
            {
                it = erase(it);
                ++removed;
            }
            else
            {
                ++it;
            }
        }
        return removed;
    }

    /// @brief Sorts the dense entry array in-place using @p comparator and rebuilds the compact hash index.
    /// @details Works even for move-only types via move-based heapsort on `SlotType`.
    /// @tparam InComparator Strict weak ordering accepting `(const ValueType&, const ValueType&)`.
    /// @param[in] comparator Entry ordering predicate.
    template <typename InComparator>
    void sortEntries(InComparator&& comparator) noexcept
    {
        if (m_size <= 1u)
        {
            return;
        }
        heapsortSlots(m_entries, m_size, comparator);
        rebuildIndexInPlace();
    }

    /// @brief Sorts the dense entry array in ascending key order (`operator<`) and rebuilds the index.
    void sortByKey() noexcept
    {
        sortEntries(
            [](const ValueType& lhs, const ValueType& rhs) -> bool
        {
            return lhs.first < rhs.first;
        }
        );
    }

    /// @brief Sorts the dense entry array in ascending value order (`operator<`) and rebuilds the index.
    void sortByValue() noexcept
    {
        sortEntries(
            [](const ValueType& lhs, const ValueType& rhs) -> bool
        {
            return lhs.second < rhs.second;
        }
        );
    }

    /// @brief Invokes @p callback for every live `(const Key&, Value&)` pair in dense contiguous order.
    template <typename InCallback>
    void forEach(InCallback&& callback) noexcept
    {
        for (SizeType i = 0u; i < m_size; ++i)
        {
            callback(m_entries[i].mutableValue.first, m_entries[i].mutableValue.second);
        }
    }

    /// @brief Const `forEach` overload.
    template <typename InCallback>
    void forEach(InCallback&& callback) const noexcept
    {
        for (SizeType i = 0u; i < m_size; ++i)
        {
            callback(m_entries[i].mutableValue.first, m_entries[i].mutableValue.second);
        }
    }

    /// @brief Returns a mutable reference to the bound allocator.
    [[nodiscard]] GP_FORCEINLINE_HINT AllocatorType& getAllocator() noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the bound allocator.
    [[nodiscard]] GP_FORCEINLINE_HINT const AllocatorType& getAllocator() const noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the hasher functor.
    [[nodiscard]] GP_FORCEINLINE_HINT const HashType& getHash() const noexcept
    {
        return m_hash;
    }

    /// @brief Returns a const reference to the equality comparator.
    [[nodiscard]] GP_FORCEINLINE_HINT const EqualType& getEqual() const noexcept
    {
        return m_equal;
    }

protected:
    static constexpr SizeType kInvalidSlot = static_cast<SizeType>(-1);

    [[nodiscard]] static InAllocator initCopyAllocator(const InAllocator& source) noexcept
    {
        if constexpr (std::is_copy_constructible_v<InAllocator>)
        {
            return source;
        }
        else
        {
            (void)source;
            return InAllocator();
        }
    }

    [[nodiscard]] static constexpr SizeType computeIndicesOffset(const SizeType indexCap) noexcept
    {
        const SizeType ctrlBytes = indexCap + kGroupWidth;
        return static_cast<SizeType>(
            gp::memory::align(static_cast<gp::UInt64>(ctrlBytes), static_cast<gp::UInt64>(alignof(gp::UInt32)))
        );
    }

    [[nodiscard]] static constexpr SizeType computeIndexBytes(const SizeType indexCap) noexcept
    {
        const SizeType offset = computeIndicesOffset(indexCap);
        if (indexCap > (std::numeric_limits<SizeType>::max() - offset) / sizeof(gp::UInt32)) [[unlikely]]
        {
            return 0u;
        }
        return offset + (indexCap * sizeof(gp::UInt32));
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT gp::UInt64 hashKey(const InQueryKey& key) const noexcept
    {
        return static_cast<gp::UInt64>(m_hash(key));
    }

    [[nodiscard]] GP_FORCEINLINE_HINT SizeType saltedH1(const gp::UInt64 hash) const noexcept
    {
        const SizeType salt = static_cast<SizeType>(reinterpret_cast<std::uintptr_t>(m_ctrl) >> 12u);
        return swissH1(hash) ^ salt;
    }

    [[nodiscard]] GP_FORCEINLINE_HINT bool isAddressInEntries(const void* const ptr) const noexcept
    {
        if (m_entries == nullptr || m_size == 0u)
        {
            return false;
        }
        const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(ptr);
        const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(m_entries);
        const std::uintptr_t finish = reinterpret_cast<std::uintptr_t>(m_entries + m_size);
        return addr >= start && addr < finish;
    }

    template <typename InArg>
    [[nodiscard]] GP_FORCEINLINE_HINT bool isArgumentAliasingEntries(const InArg& arg) const noexcept
    {
        if (isAddressInEntries(&arg))
        {
            return true;
        }
        using DecayedArg = std::remove_cvref_t<InArg>;
        if constexpr (gp::hashing::concepts::IsCharacterSequence<DecayedArg>)
        {
            return isAddressInEntries(arg.data());
        }
        else if constexpr (gp::concepts::IsRawPointer<DecayedArg>)
        {
            return isAddressInEntries(arg);
        }
        return false;
    }

    GP_FORCEINLINE_HINT void setCtrl(const SizeType indexSlot, const CtrlType tag) noexcept
    {
        m_ctrl[indexSlot] = tag;
        if (indexSlot < (kGroupWidth - 1u))
        {
            m_ctrl[indexSlot + m_indexCapacity + 1u] = tag;
        }
    }

    void resetCtrlArray() noexcept
    {
        std::memset(m_ctrl, static_cast<int>(kSwissCtrlEmpty), m_indexCapacity + kGroupWidth);
        m_ctrl[m_indexCapacity] = kSwissCtrlSentinel;
    }

    void destroyAllEntries() noexcept
    {
        if constexpr (
            !gp::concepts::IsTriviallyDestructible<InKeyType> || !gp::concepts::IsTriviallyDestructible<InValueType>
        )
        {
            for (SizeType i = 0u; i < m_size; ++i)
            {
                gp::memory::destructItem(&m_entries[i].mutableValue);
            }
        }
    }

    static GP_FORCEINLINE_HINT void relocateEntry(SlotType* const dst, SlotType* const src) noexcept
    {
        if constexpr (kIsSlotRelocatable)
        {
            gp::memory::copyMemory(dst, src, sizeof(SlotType));
        }
        else
        {
            ::new (static_cast<void*>(&dst->mutableValue)) MutableValueType(std::move(src->mutableValue));
            gp::memory::destructItem(&src->mutableValue);
        }
    }

    static void swapEntries(SlotType* const a, SlotType* const b) noexcept
    {
        if (a == b)
        {
            return;
        }
        if constexpr (kIsSlotRelocatable)
        {
            alignas(SlotType) gp::Byte temp[sizeof(SlotType)];
            gp::memory::copyMemory(temp, a, sizeof(SlotType));
            gp::memory::copyMemory(a, b, sizeof(SlotType));
            gp::memory::copyMemory(b, temp, sizeof(SlotType));
        }
        else
        {
            SlotType temp;
            ::new (static_cast<void*>(&temp.mutableValue)) MutableValueType(std::move(a->mutableValue));
            gp::memory::destructItem(&a->mutableValue);
            ::new (static_cast<void*>(&a->mutableValue)) MutableValueType(std::move(b->mutableValue));
            gp::memory::destructItem(&b->mutableValue);
            ::new (static_cast<void*>(&b->mutableValue)) MutableValueType(std::move(temp.mutableValue));
            gp::memory::destructItem(&temp.mutableValue);
        }
    }

    template <typename InComparator>
    static void siftDownSlot(SlotType* const data, SizeType root, const SizeType count, InComparator& comp) noexcept
    {
        while (true)
        {
            const SizeType left = (root * 2u) + 1u;
            if (left >= count)
            {
                break;
            }
            SizeType largest = root;
            if (comp(data[largest].value, data[left].value))
            {
                largest = left;
            }
            const SizeType right = left + 1u;
            if (right < count && comp(data[largest].value, data[right].value))
            {
                largest = right;
            }
            if (largest == root)
            {
                break;
            }
            swapEntries(data + root, data + largest);
            root = largest;
        }
    }

    template <typename InComparator>
    static void heapsortSlots(SlotType* const data, const SizeType count, InComparator& comp) noexcept
    {
        for (SizeType i = count / 2u; i > 0u; --i)
        {
            siftDownSlot(data, i - 1u, count, comp);
        }
        for (SizeType endIdx = count - 1u; endIdx > 0u; --endIdx)
        {
            swapEntries(data, data + endIdx);
            siftDownSlot(data, 0u, endIdx, comp);
        }
    }

    template <typename InKeyArg, typename... InValArgs>
    static GP_FORCEINLINE_HINT void
        constructEntry(SlotType* const slot, InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        if constexpr (sizeof...(InValArgs) == 1u)
        {
            ::new (static_cast<void*>(&slot->mutableValue))
                MutableValueType(std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...);
        }
        else
        {
            ::new (static_cast<void*>(&slot->mutableValue))
                MutableValueType(std::forward<InKeyArg>(key), InValueType(std::forward<InValArgs>(valueArgs)...));
        }
    }

    bool growEntryBuffer(const SizeType newEntryCapacity) noexcept
    {
        if (newEntryCapacity > (std::numeric_limits<SizeType>::max() / sizeof(SlotType))) [[unlikely]]
        {
            return false;
        }
        const SizeType newBytes = newEntryCapacity * sizeof(SlotType);
        void* const raw = m_allocator.allocate(newBytes, kEntryAlignment);
        if (raw == nullptr) [[unlikely]]
        {
            return false;
        }

        SlotType* const newEntries = static_cast<SlotType*>(raw);
        if (m_entries != nullptr && m_size > 0u)
        {
            if constexpr (kIsSlotRelocatable)
            {
                gp::memory::copyMemory(newEntries, m_entries, m_size * sizeof(SlotType));
            }
            else
            {
                for (SizeType i = 0u; i < m_size; ++i)
                {
                    relocateEntry(newEntries + i, m_entries + i);
                }
            }
        }
        if (m_entries != nullptr && m_entryCapacity > 0u)
        {
            m_allocator.deallocate(m_entries, m_entryCapacity * sizeof(SlotType), kEntryAlignment);
        }
        m_entries = newEntries;
        m_entryCapacity = newEntryCapacity;
        return true;
    }

    bool rehashIndexToCapacity(const SizeType newIndexCap) noexcept
    {
        const SizeType totalBytes = computeIndexBytes(newIndexCap);
        if (totalBytes == 0u) [[unlikely]]
        {
            return false;
        }
        void* const raw = m_allocator.allocate(totalBytes, kIndexAlignment);
        if (raw == nullptr) [[unlikely]]
        {
            return false;
        }

        CtrlType* const oldCtrl = m_ctrl;
        const SizeType oldIndexCap = m_indexCapacity;

        m_ctrl = static_cast<CtrlType*>(raw);
        m_indices = reinterpret_cast<gp::UInt32*>(static_cast<gp::Byte*>(raw) + computeIndicesOffset(newIndexCap));
        m_indexCapacity = newIndexCap;
        resetCtrlArray();

        for (SizeType i = 0u; i < m_size; ++i)
        {
            const gp::UInt64 hash = hashKey(m_entries[i].mutableValue.first);
            const SizeType idxSlot = findFirstNonFullIndexSlot(hash).index;
            setCtrl(idxSlot, swissH2(hash));
            m_indices[idxSlot] = static_cast<gp::UInt32>(i);
        }

        if (oldIndexCap > 0u)
        {
            m_allocator.deallocate(oldCtrl, computeIndexBytes(oldIndexCap), kIndexAlignment);
        }

        m_growthLeft = swissCapacityToGrowth(m_indexCapacity) - m_size;
        return true;
    }

    void rebuildIndexInPlace() noexcept
    {
        if (m_indexCapacity == 0u)
        {
            return;
        }
        resetCtrlArray();
        for (SizeType i = 0u; i < m_size; ++i)
        {
            const gp::UInt64 hash = hashKey(m_entries[i].mutableValue.first);
            const SizeType idxSlot = findFirstNonFullIndexSlot(hash).index;
            setCtrl(idxSlot, swissH2(hash));
            m_indices[idxSlot] = static_cast<gp::UInt32>(i);
        }
        m_growthLeft = swissCapacityToGrowth(m_indexCapacity) - m_size;
    }

    template <typename InQueryKey>
    [[nodiscard]] SizeType findFirstIndexSlot(const InQueryKey& key, const gp::UInt64 hash) const noexcept
    {
        if (m_size == 0u)
        {
            return kInvalidSlot;
        }
        const CtrlType h2 = swissH2(hash);
        SizeType offset = saltedH1(hash) & m_indexCapacity;
        SizeType step = 0u;

        while (true)
        {
            const GroupType group(m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType cand = (offset + lane) & m_indexCapacity;
                const gp::UInt32 denseIdx = m_indices[cand];
                if (m_equal(m_entries[denseIdx].mutableValue.first, key)) [[likely]]
                {
                    return cand;
                }
            }
            if (group.matchEmpty()) [[likely]]
            {
                return kInvalidSlot;
            }
            step += kGroupWidth;
            offset = (offset + step) & m_indexCapacity;
        }
    }

    [[nodiscard]] SizeType
        findIndexSlotByDenseIdx(const gp::UInt64 hash, const gp::UInt32 targetDenseIdx) const noexcept
    {
        const CtrlType h2 = swissH2(hash);
        SizeType offset = saltedH1(hash) & m_indexCapacity;
        SizeType step = 0u;

        while (true)
        {
            const GroupType group(m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType cand = (offset + lane) & m_indexCapacity;
                if (m_indices[cand] == targetDenseIdx) [[likely]]
                {
                    return cand;
                }
            }
            if (group.matchEmpty()) [[unlikely]]
            {
                return kInvalidSlot;
            }
            step += kGroupWidth;
            offset = (offset + step) & m_indexCapacity;
        }
    }

    [[nodiscard]] FindInsertResult findFirstNonFullIndexSlot(const gp::UInt64 hash) const noexcept
    {
        SizeType offset = saltedH1(hash) & m_indexCapacity;
        SizeType step = 0u;
        while (true)
        {
            const GroupType group(m_ctrl + offset);
            const typename GroupType::BitMaskType available = group.matchEmptyOrDeleted();
            if (available) [[likely]]
            {
                return FindInsertResult{ (offset + available.lowestBitSet()) & m_indexCapacity, offset };
            }
            step += kGroupWidth;
            offset = (offset + step) & m_indexCapacity;
        }
    }

    [[nodiscard]] bool ensureCapacityForOneMore() noexcept
    {
        if (m_size >= (std::numeric_limits<gp::UInt32>::max() - 1u)) [[unlikely]]
        {
            return false;
        }
        if (m_size == m_entryCapacity) [[unlikely]]
        {
            const SizeType nextEntryCap = m_entryCapacity == 0u ? 8u : (m_entryCapacity + (m_entryCapacity / 2u) + 4u);
            if (!growEntryBuffer(nextEntryCap))
            {
                if (!growEntryBuffer(m_size + 1u))
                {
                    return false;
                }
            }
        }
        if (m_growthLeft == 0u) [[unlikely]]
        {
            if (m_indexCapacity == 0u)
            {
                if (!rehashIndexToCapacity(swissNormalizeCapacity(1u)))
                {
                    return false;
                }
            }
            else if ((m_size * 2u) < m_indexCapacity)
            {
                rebuildIndexInPlace();
            }
            else
            {
                const SizeType grownCap = (m_indexCapacity * 2u) + 1u;
                if (!rehashIndexToCapacity(grownCap))
                {
                    if (m_size < swissCapacityToGrowth(m_indexCapacity))
                    {
                        rebuildIndexInPlace();
                    }
                    else
                    {
                        return false;
                    }
                }
            }
        }
        return true;
    }

    template <typename InKeyArg, typename... InValArgs>
    Iterator appendNewEntryWithAliasingGuard(const gp::UInt64 hash, InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        if (m_size == m_entryCapacity) [[unlikely]]
        {
            const bool keyAliases = isArgumentAliasingEntries(key);
            bool valAliases = false;
            ((valAliases = valAliases || isArgumentAliasingEntries(valueArgs)), ...);
            if (keyAliases || valAliases) [[unlikely]]
            {
                InKeyType keyCopy(std::forward<InKeyArg>(key));
                InValueType valCopy(std::forward<InValArgs>(valueArgs)...);
                if (!ensureCapacityForOneMore()) [[unlikely]]
                {
                    return end();
                }
                const gp::UInt32 denseIdx = static_cast<gp::UInt32>(m_size);
                ::new (static_cast<void*>(&m_entries[denseIdx].mutableValue))
                    MutableValueType(std::move(keyCopy), std::move(valCopy));
                const SizeType idxSlot = findFirstNonFullIndexSlot(hash).index;
                if (isSwissCtrlEmpty(m_ctrl[idxSlot]))
                {
                    --m_growthLeft;
                }
                setCtrl(idxSlot, swissH2(hash));
                m_indices[idxSlot] = denseIdx;
                ++m_size;
                return Iterator(m_entries + denseIdx);
            }
        }

        if (!ensureCapacityForOneMore()) [[unlikely]]
        {
            return end();
        }
        const gp::UInt32 denseIdx = static_cast<gp::UInt32>(m_size);
        constructEntry(m_entries + denseIdx, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...);
        const SizeType idxSlot = findFirstNonFullIndexSlot(hash).index;
        if (isSwissCtrlEmpty(m_ctrl[idxSlot]))
        {
            --m_growthLeft;
        }
        setCtrl(idxSlot, swissH2(hash));
        m_indices[idxSlot] = denseIdx;
        ++m_size;
        return Iterator(m_entries + denseIdx);
    }

    void eraseAtIndexSlot(const SizeType indexSlot, const gp::UInt32 denseIdx) noexcept
    {
        const SizeType indexBefore = (indexSlot - kGroupWidth) & m_indexCapacity;
        const typename GroupType::BitMaskType emptyBefore = GroupType(m_ctrl + indexBefore).matchEmpty();
        const typename GroupType::BitMaskType emptyAfter = GroupType(m_ctrl + indexSlot).matchEmpty();
        const bool wasNeverFull = emptyBefore && emptyAfter &&
                                  ((static_cast<SizeType>(emptyBefore.leadingZeros()) +
                                    static_cast<SizeType>(emptyAfter.trailingZeros())) < kGroupWidth);

        if (wasNeverFull)
        {
            setCtrl(indexSlot, kSwissCtrlEmpty);
            ++m_growthLeft;
        }
        else
        {
            setCtrl(indexSlot, kSwissCtrlDeleted);
        }

        gp::memory::destructItem(&m_entries[denseIdx].mutableValue);
        const gp::UInt32 lastIdx = static_cast<gp::UInt32>(m_size - 1u);
        --m_size;

        if (denseIdx != lastIdx)
        {
            relocateEntry(m_entries + denseIdx, m_entries + lastIdx);
            const gp::UInt64 movedHash = hashKey(m_entries[denseIdx].mutableValue.first);
            const SizeType movedIndexSlot = findIndexSlotByDenseIdx(movedHash, lastIdx);
            GP_ASSERT(movedIndexSlot != kInvalidSlot, "CompactMap tail-swap index patch failed.");
            m_indices[movedIndexSlot] = denseIdx;
        }
    }

    void stealStorageFrom(CompactMapBase& other) noexcept
    {
        m_entries = other.m_entries;
        m_entryCapacity = other.m_entryCapacity;
        m_size = other.m_size;
        m_ctrl = other.m_ctrl;
        m_indices = other.m_indices;
        m_indexCapacity = other.m_indexCapacity;
        m_growthLeft = other.m_growthLeft;

        other.m_entries = nullptr;
        other.m_entryCapacity = 0u;
        other.m_size = 0u;
        other.m_ctrl = swissEmptyGroupCtrl();
        other.m_indices = nullptr;
        other.m_indexCapacity = 0u;
        other.m_growthLeft = 0u;
    }

    void copyFromOther(const CompactMapBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_size; ++i)
        {
            const MutableValueType& entry = other.m_entries[i].mutableValue;
            ::new (static_cast<void*>(&m_entries[i].mutableValue)) MutableValueType(entry.first, entry.second);
        }
        m_size = other.m_size;
        rebuildIndexInPlace();
    }

    void moveElementsFrom(CompactMapBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_size; ++i)
        {
            MutableValueType& entry = other.m_entries[i].mutableValue;
            ::new (static_cast<void*>(&m_entries[i].mutableValue))
                MutableValueType(std::move(entry.first), std::move(entry.second));
        }
        m_size = other.m_size;
        rebuildIndexInPlace();
    }

    void swapBase(CompactMapBase& other) noexcept
    {
        if (this == &other) [[unlikely]]
        {
            return;
        }
        if constexpr (std::is_move_assignable_v<InAllocator>)
        {
            if (m_allocator == other.m_allocator)
            {
                if constexpr (std::is_swappable_v<InHash>)
                {
                    std::swap(m_hash, other.m_hash);
                }
                if constexpr (std::is_swappable_v<InEqual>)
                {
                    std::swap(m_equal, other.m_equal);
                }
                std::swap(m_entries, other.m_entries);
                std::swap(m_entryCapacity, other.m_entryCapacity);
                std::swap(m_size, other.m_size);
                std::swap(m_ctrl, other.m_ctrl);
                std::swap(m_indices, other.m_indices);
                std::swap(m_indexCapacity, other.m_indexCapacity);
                std::swap(m_growthLeft, other.m_growthLeft);
                return;
            }
        }
        CompactMapBase temp(std::move(*this));
        *this = std::move(other);
        other = std::move(temp);
    }

protected:
    SlotType* m_entries{ nullptr };
    SizeType m_entryCapacity{ 0u };
    SizeType m_size{ 0u };
    CtrlType* m_ctrl{ swissEmptyGroupCtrl() };
    gp::UInt32* m_indices{ nullptr };
    SizeType m_indexCapacity{ 0u };
    SizeType m_growthLeft{ 0u };
    GP_NO_UNIQUE_ADDRESS InHash m_hash{};
    GP_NO_UNIQUE_ADDRESS InEqual m_equal{};
    GP_NO_UNIQUE_ADDRESS InAllocator m_allocator{};
};

}   // namespace container::detail

/// @brief Dense-array hash map with zero-hole random-access iteration and O(1) tail-swap erasure (ADR-0062).
/// @details Inspired by id Tech's `idHashIndex`, Bitsquid's decoupled hash arrays, and UE5's `TCompactSet`.
///          Stores active `Pair<const Key, Value>` entries contiguously in `[0 .. size() - 1]` and indexes them
///          through a lightweight 5-byte/slot SwissTable index table, keeping iteration at 100% cache-line efficiency
///          even after heavy erasures or with large mapped payloads.
/// @tparam InKeyType Map key type.
/// @tparam InValueType Mapped value type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
class CompactMap : public container::detail::CompactMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, false>
{
    using Base = container::detail::CompactMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, false>;

public:
    using typename Base::AllocatorType;
    using typename Base::ConstIterator;
    using typename Base::ConstPointer;
    using typename Base::ConstReference;
    using typename Base::ConstReverseIterator;
    using typename Base::DifferenceType;
    using typename Base::EqualType;
    using typename Base::HashType;
    using typename Base::Iterator;
    using typename Base::KeyType;
    using typename Base::MappedType;
    using typename Base::MutableValueType;
    using typename Base::Pointer;
    using typename Base::Reference;
    using typename Base::ReverseIterator;
    using typename Base::SizeType;
    using typename Base::ValueType;
    using InsertResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a compact map from an initializer list (first value wins on duplicate keys).
    [[nodiscard]] CompactMap(
        const std::initializer_list<MutableValueType> init,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a compact map from an iterator range `[first, last)`.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] CompactMap(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Assigns entries from @p init.
    CompactMap& operator=(const std::initializer_list<MutableValueType> init) noexcept
    {
        this->clear();
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
        return *this;
    }

public:
    /// @brief Finds the entry matching @p key.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Const `find` overload.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous `find` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous const `find` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Precomputed-hash lookup returning an iterator.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMap::findByHash() hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? Iterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    /// @brief Returns a pointer to the mapped value for @p key, or `nullptr` if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InKeyType& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Const `findPtr` overload.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous `findPtr` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InQueryKey& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous const `findPtr` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Returns a mutable reference to the mapped value for @p key; asserts that @p key exists.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InKeyType& key) noexcept
    {
        MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::CompactMap::at() key not found.");
        return *ptr;
    }

    /// @brief Const `at()` overload.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InKeyType& key) const noexcept
    {
        const MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::CompactMap::at() const key not found.");
        return *ptr;
    }

    /// @brief Heterogeneous `at()` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InQueryKey& key) noexcept
    {
        MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::CompactMap::at() heterogeneous key not found.");
        return *ptr;
    }

    /// @brief Heterogeneous const `at()` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InQueryKey& key) const noexcept
    {
        const MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::CompactMap::at() const heterogeneous key not found.");
        return *ptr;
    }

    /// @brief Returns a copy of the mapped value for @p key, or @p fallback if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType
        findOrDefault(const InKeyType& key, const MappedType& fallback = MappedType()) const noexcept
        requires std::is_copy_constructible_v<MappedType>
    {
        const MappedType* const ptr = findPtrImpl(key);
        return ptr != nullptr ? *ptr : fallback;
    }

    /// @brief Checks whether @p key is present.
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Heterogeneous `contains` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Counts occurrences of @p key (`0` or `1`).
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType count(const InKeyType& key) const noexcept
    {
        return contains(key) ? 1u : 0u;
    }

    /// @brief Heterogeneous `count` overload (`0` or `1`).
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType count(const InQueryKey& key) const noexcept
    {
        return contains(key) ? 1u : 0u;
    }

public:
    /// @brief Accesses or default-inserts the mapped value for @p key.
    [[nodiscard]] MappedType& operator[](const InKeyType& key) noexcept
        requires std::is_default_constructible_v<InValueType>
    {
        const InsertResult res = tryEmplace(key);
        GP_ASSERT(res.first != this->end(), "gp::CompactMap::operator[] allocation failed.");
        return res.first.value();
    }

    /// @brief Rvalue-key `operator[]`.
    [[nodiscard]] MappedType& operator[](InKeyType&& key) noexcept requires std::is_default_constructible_v<InValueType>
    {
        const InsertResult res = tryEmplace(std::move(key));
        GP_ASSERT(res.first != this->end(), "gp::CompactMap::operator[] allocation failed.");
        return res.first.value();
    }

    /// @brief Heterogeneous `operator[]`.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> && std::is_default_constructible_v<InValueType>
    )
    [[nodiscard]] MappedType& operator[](const InQueryKey& key) noexcept
    {
        const InsertResult res = tryEmplace(key);
        GP_ASSERT(res.first != this->end(), "gp::CompactMap::operator[] heterogeneous allocation failed.");
        return res.first.value();
    }

    /// @brief Unreal-style `findOrAdd`.
    [[nodiscard]] MappedType& findOrAdd(const InKeyType& key) noexcept
        requires std::is_default_constructible_v<InValueType>
    {
        return (*this)[key];
    }

    /// @brief Unreal-style `findOrAdd` with explicit fallback value.
    template <typename InValArg>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArg&&>
    [[nodiscard]] MappedType& findOrAdd(const InKeyType& key, InValArg&& defaultValue) noexcept
    {
        const InsertResult res = tryEmplace(key, std::forward<InValArg>(defaultValue));
        GP_ASSERT(res.first != this->end(), "gp::CompactMap::findOrAdd() allocation failed.");
        return res.first.value();
    }

    /// @brief Inserts a pair if key is absent.
    InsertResult insert(const MutableValueType& entry) noexcept
    {
        return tryEmplace(entry.first, entry.second);
    }

    /// @brief Move-inserts a pair if key is absent.
    InsertResult insert(MutableValueType&& entry) noexcept
    {
        return tryEmplace(std::move(entry.first), std::move(entry.second));
    }

    /// @brief Inserts a key and value if key is absent.
    template <typename InKeyArg, typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&>
    )
    InsertResult insert(InKeyArg&& key, InValArg&& value) noexcept
    {
        return tryEmplace(std::forward<InKeyArg>(key), std::forward<InValArg>(value));
    }

    /// @brief Inserts all pairs from @p init.
    void insert(const std::initializer_list<MutableValueType> init) noexcept
    {
        for (const MutableValueType& entry: init)
        {
            (void)insert(entry);
        }
    }

    /// @brief Inserts pair-like entries from `[first, last)`.
    template <typename InInputIt>
    void insertRange(InInputIt first, InInputIt last) noexcept
    {
        for (InInputIt it = first; it != last; ++it)
        {
            (void)tryEmplace((*it).first, (*it).second);
        }
    }

    /// @brief Inserts or overwrites the mapped value for @p key.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> && std::is_assignable_v<InValueType&, InValArg &&>
    )
    InsertResult insertOrAssign(const InKeyType& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            const gp::UInt32 denseIdx = this->m_indices[existing];
            this->m_entries[denseIdx].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(this->m_entries + denseIdx), false);
        }
        const Iterator it = this->appendNewEntryWithAliasingGuard(hash, key, std::forward<InValArg>(value));
        return InsertResult(it, it != this->end());
    }

    /// @brief Move-key `insertOrAssign`.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> && std::is_assignable_v<InValueType&, InValArg &&>
    )
    InsertResult insertOrAssign(InKeyType&& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            const gp::UInt32 denseIdx = this->m_indices[existing];
            this->m_entries[denseIdx].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(this->m_entries + denseIdx), false);
        }
        const Iterator it = this->appendNewEntryWithAliasingGuard(hash, std::move(key), std::forward<InValArg>(value));
        return InsertResult(it, it != this->end());
    }

    /// @brief Heterogeneous `insertOrAssign`.
    template <typename InQueryKey, typename InValArg>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> && std::is_assignable_v<InValueType&, InValArg &&>
    )
    InsertResult insertOrAssign(const InQueryKey& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            const gp::UInt32 denseIdx = this->m_indices[existing];
            this->m_entries[denseIdx].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(this->m_entries + denseIdx), false);
        }
        const Iterator it = this->appendNewEntryWithAliasingGuard(hash, key, std::forward<InValArg>(value));
        return InsertResult(it, it != this->end());
    }

    /// @brief Emplaces a new key-value pair if @p key does not exist.
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs && ...>
    )
    InsertResult emplace(InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        return tryEmplace(std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...);
    }

    /// @brief Emplaces in-place only if @p key is absent.
    template <typename... InValArgs>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    InsertResult tryEmplace(const InKeyType& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_entries + this->m_indices[existing]), false);
        }
        const Iterator it = this->appendNewEntryWithAliasingGuard(hash, key, std::forward<InValArgs>(valueArgs)...);
        return InsertResult(it, it != this->end());
    }

    /// @brief Move-key `tryEmplace`.
    template <typename... InValArgs>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    InsertResult tryEmplace(InKeyType&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_entries + this->m_indices[existing]), false);
        }
        const Iterator it =
            this->appendNewEntryWithAliasingGuard(hash, std::move(key), std::forward<InValArgs>(valueArgs)...);
        return InsertResult(it, it != this->end());
    }

    /// @brief Heterogeneous `tryEmplace`.
    template <typename InQueryKey, typename... InValArgs>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs && ...>
    )
    InsertResult tryEmplace(const InQueryKey& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_entries + this->m_indices[existing]), false);
        }
        const Iterator it = this->appendNewEntryWithAliasingGuard(hash, key, std::forward<InValArgs>(valueArgs)...);
        return InsertResult(it, it != this->end());
    }

    /// @brief Removes the entry matching @p key in O(1) via tail-swap compaction.
    bool erase(const InKeyType& key) noexcept
    {
        return eraseKeyImpl(key);
    }

    /// @brief Heterogeneous `erase` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool erase(const InQueryKey& key) noexcept
    {
        return eraseKeyImpl(key);
    }

    /// @brief Engine-style alias for `erase(key)`.
    bool remove(const InKeyType& key) noexcept
    {
        return eraseKeyImpl(key);
    }

    /// @brief Heterogeneous alias for `erase(key)`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool remove(const InQueryKey& key) noexcept
    {
        return eraseKeyImpl(key);
    }

    /// @brief Moves the mapped value for @p key into @p outValue and erases the entry if present.
    bool removeAndCopyValue(const InKeyType& key, MappedType& outValue) noexcept
    {
        return removeAndCopyValueImpl(key, outValue);
    }

    /// @brief Heterogeneous `removeAndCopyValue`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool removeAndCopyValue(const InQueryKey& key, MappedType& outValue) noexcept
    {
        return removeAndCopyValueImpl(key, outValue);
    }

    /// @brief Transfers non-conflicting entries from @p source into `*this`.
    void merge(CompactMap& source) noexcept
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 dstHash = this->hashKey(it.key());
            if (this->findFirstIndexSlot(it.key(), dstHash) == Base::kInvalidSlot)
            {
                const gp::UInt32 srcDenseIdx = static_cast<gp::UInt32>(it.m_slot - source.m_entries);
                const gp::UInt64 srcHash = source.hashKey(it.key());
                const SizeType srcIndexSlot = source.findIndexSlotByDenseIdx(srcHash, srcDenseIdx);
                const Iterator ins = this->appendNewEntryWithAliasingGuard(
                    dstHash, std::move(it.m_slot->mutableValue.first), std::move(it.m_slot->mutableValue.second)
                );
                if (ins == this->end())
                {
                    return;
                }
                GP_ASSERT(srcIndexSlot != Base::kInvalidSlot, "CompactMap::merge source index corrupted.");
                source.eraseAtIndexSlot(srcIndexSlot, srcDenseIdx);
                it = Iterator(source.m_entries + srcDenseIdx);
            }
            else
            {
                ++it;
            }
        }
    }

    /// @brief Exchanges contents with @p other.
    void swap(CompactMap& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent value equality comparison.
    [[nodiscard]] bool operator==(const CompactMap& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        if (this == &other)
        {
            return true;
        }
        if (this->m_size != other.m_size)
        {
            return false;
        }
        for (SizeType i = 0u; i < this->m_size; ++i)
        {
            const MappedType* const otherVal = other.findPtrImpl(this->m_entries[i].mutableValue.first);
            if (otherVal == nullptr || !(*otherVal == this->m_entries[i].mutableValue.second))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Value inequality comparison.
    [[nodiscard]] bool operator!=(const CompactMap& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        return !(*this == other);
    }

private:
    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator findImpl(const InQueryKey& key) noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        return idxSlot != Base::kInvalidSlot ? Iterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator findImpl(const InQueryKey& key) const noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        return idxSlot != Base::kInvalidSlot ? ConstIterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtrImpl(const InQueryKey& key) noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        return idxSlot != Base::kInvalidSlot ? &this->m_entries[this->m_indices[idxSlot]].mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtrImpl(const InQueryKey& key) const noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        return idxSlot != Base::kInvalidSlot ? &this->m_entries[this->m_indices[idxSlot]].mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    bool eraseKeyImpl(const InQueryKey& key) noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        if (idxSlot == Base::kInvalidSlot)
        {
            return false;
        }
        this->eraseAtIndexSlot(idxSlot, this->m_indices[idxSlot]);
        return true;
    }

    template <typename InQueryKey>
    bool removeAndCopyValueImpl(const InQueryKey& key, MappedType& outValue) noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        if (idxSlot == Base::kInvalidSlot)
        {
            return false;
        }
        const gp::UInt32 denseIdx = this->m_indices[idxSlot];
        outValue = std::move(this->m_entries[denseIdx].mutableValue.second);
        this->eraseAtIndexSlot(idxSlot, denseIdx);
        return true;
    }
};

/// @brief Dense-array multi-map permitting duplicate keys with zero-hole random-access iteration (ADR-0062).
/// @tparam InKeyType Map key type.
/// @tparam InValueType Mapped value type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
class CompactMultiMap
    : public container::detail::CompactMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, true>
{
    using Base = container::detail::CompactMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, true>;
    using GroupType = typename Base::GroupType;
    using CtrlType = typename Base::CtrlType;

public:
    using typename Base::AllocatorType;
    using typename Base::ConstIterator;
    using typename Base::ConstPointer;
    using typename Base::ConstReference;
    using typename Base::ConstReverseIterator;
    using typename Base::DifferenceType;
    using typename Base::EqualType;
    using typename Base::HashType;
    using typename Base::Iterator;
    using typename Base::KeyType;
    using typename Base::MappedType;
    using typename Base::MutableValueType;
    using typename Base::Pointer;
    using typename Base::Reference;
    using typename Base::ReverseIterator;
    using typename Base::SizeType;
    using typename Base::ValueType;
    using InsertUniqueResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a compact multi-map from an initializer list (duplicates preserved).
    [[nodiscard]] CompactMultiMap(
        const std::initializer_list<MutableValueType> init,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a compact multi-map from `[first, last)`.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] CompactMultiMap(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Assigns all entries from @p init.
    CompactMultiMap& operator=(const std::initializer_list<MutableValueType> init) noexcept
    {
        this->clear();
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
        return *this;
    }

public:
    /// @brief Finds the first entry matching @p key.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Const `find`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous `find`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous const `find`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Returns a pointer to the mapped value of the first matching entry, or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InKeyType& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Const `findPtr`.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous `findPtr`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InQueryKey& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous const `findPtr`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Checks whether at least one entry matches @p key.
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Heterogeneous `contains`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Counts all entries matching @p key.
    [[nodiscard]] SizeType count(const InKeyType& key) const noexcept
    {
        return countImpl(key);
    }

    /// @brief Heterogeneous `count`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] SizeType count(const InQueryKey& key) const noexcept
    {
        return countImpl(key);
    }

    /// @brief Invokes @p callback for every mapped value matching @p key.
    template <typename InQueryKey, typename InCallback>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    SizeType forEachKey(const InQueryKey& key, InCallback&& callback) noexcept
    {
        return forEachKeyImpl(key, std::forward<InCallback>(callback));
    }

    /// @brief Const `forEachKey`.
    template <typename InQueryKey, typename InCallback>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    SizeType forEachKey(const InQueryKey& key, InCallback&& callback) const noexcept
    {
        return forEachKeyImpl(key, std::forward<InCallback>(callback));
    }

    /// @brief Appends copies of all values associated with @p key into @p outValues.
    template <typename InQueryKey, typename InOutContainer>
    requires(
        (gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
         container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>) &&
        std::is_copy_constructible_v<MappedType>
    )
    SizeType findAll(const InQueryKey& key, InOutContainer& outValues) const noexcept
    {
        return forEachKeyImpl(
            key,
            [&outValues](const MappedType& val) -> void
        {
            outValues.pushBack(val);
        }
        );
    }

public:
    /// @brief Inserts a new entry (duplicates allowed).
    Iterator insert(const MutableValueType& entry) noexcept
    {
        return emplace(entry.first, entry.second);
    }

    /// @brief Move-inserts a new entry.
    Iterator insert(MutableValueType&& entry) noexcept
    {
        return emplace(std::move(entry.first), std::move(entry.second));
    }

    /// @brief Inserts a key and mapped value (duplicates allowed).
    template <typename InKeyArg, typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&>
    )
    Iterator insert(InKeyArg&& key, InValArg&& value) noexcept
    {
        return emplace(std::forward<InKeyArg>(key), std::forward<InValArg>(value));
    }

    /// @brief Inserts all pairs from @p init.
    void insert(const std::initializer_list<MutableValueType> init) noexcept
    {
        for (const MutableValueType& entry: init)
        {
            (void)insert(entry);
        }
    }

    /// @brief Inserts pair-like entries from `[first, last)`.
    template <typename InInputIt>
    void insertRange(InInputIt first, InInputIt last) noexcept
    {
        for (InInputIt it = first; it != last; ++it)
        {
            (void)emplace((*it).first, (*it).second);
        }
    }

    /// @brief Inserts `(key, value)` only if the exact pair does not already exist.
    template <typename InKeyArg, typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> && gp::concepts::IsEqualityComparable<InValueType>
    )
    InsertUniqueResult insertUnique(InKeyArg&& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = findExactPairIndexSlot(key, value, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertUniqueResult(Iterator(this->m_entries + this->m_indices[existing]), false);
        }
        const Iterator ins =
            this->appendNewEntryWithAliasingGuard(hash, std::forward<InKeyArg>(key), std::forward<InValArg>(value));
        return InsertUniqueResult(ins, ins != this->end());
    }

    /// @brief Constructs a new entry in-place at the back of the dense array.
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs && ...>
    )
    Iterator emplace(InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        return this->appendNewEntryWithAliasingGuard(
            hash, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...
        );
    }

    /// @brief Removes one entry matching @p key.
    bool eraseOne(const InKeyType& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Heterogeneous `eraseOne`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool eraseOne(const InQueryKey& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Alias for `eraseOne`.
    bool removeOne(const InKeyType& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Removes the first entry matching both @p key and @p value.
    template <typename InQueryKey>
    requires(
        (gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
         container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>) &&
        gp::concepts::IsEqualityComparable<InValueType>
    )
    bool eraseSingle(const InQueryKey& key, const InValueType& value) noexcept
    {
        if (this->m_size == 0u)
        {
            return false;
        }
        const SizeType idxSlot = findExactPairIndexSlot(key, value, this->hashKey(key));
        if (idxSlot == Base::kInvalidSlot)
        {
            return false;
        }
        this->eraseAtIndexSlot(idxSlot, this->m_indices[idxSlot]);
        return true;
    }

    /// @brief Alias for `eraseSingle`.
    template <typename InQueryKey>
    requires(
        (gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
         container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>) &&
        gp::concepts::IsEqualityComparable<InValueType>
    )
    bool removeSingle(const InQueryKey& key, const InValueType& value) noexcept
    {
        return eraseSingle(key, value);
    }

    /// @brief Removes all entries whose key matches @p key.
    SizeType eraseAll(const InKeyType& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Heterogeneous `eraseAll`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    SizeType eraseAll(const InQueryKey& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Alias for `eraseAll`.
    SizeType removeAll(const InKeyType& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Heterogeneous alias for `eraseAll`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    SizeType removeAll(const InQueryKey& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Moves all entries from @p source into `*this`.
    void merge(CompactMultiMap& source) noexcept
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt32 srcDenseIdx = static_cast<gp::UInt32>(it.m_slot - source.m_entries);
            const gp::UInt64 dstHash = this->hashKey(it.key());
            const gp::UInt64 srcHash = source.hashKey(it.key());
            const SizeType srcIndexSlot = source.findIndexSlotByDenseIdx(srcHash, srcDenseIdx);
            const Iterator ins = this->appendNewEntryWithAliasingGuard(
                dstHash, std::move(it.m_slot->mutableValue.first), std::move(it.m_slot->mutableValue.second)
            );
            if (ins == this->end())
            {
                return;
            }
            GP_ASSERT(srcIndexSlot != Base::kInvalidSlot, "CompactMultiMap::merge source index corrupted.");
            source.eraseAtIndexSlot(srcIndexSlot, srcDenseIdx);
            it = Iterator(source.m_entries + srcDenseIdx);
        }
    }

    /// @brief Exchanges contents with @p other.
    void swap(CompactMultiMap& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent multiset value equality comparison.
    [[nodiscard]] bool operator==(const CompactMultiMap& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        if (this == &other)
        {
            return true;
        }
        if (this->m_size != other.m_size)
        {
            return false;
        }
        for (SizeType i = 0u; i < this->m_size; ++i)
        {
            const MutableValueType& entry = this->m_entries[i].mutableValue;
            if (countExactPair(entry.first, entry.second) != other.countExactPair(entry.first, entry.second))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Value inequality comparison.
    [[nodiscard]] bool operator!=(const CompactMultiMap& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        return !(*this == other);
    }

private:
    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator findImpl(const InQueryKey& key) noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        return idxSlot != Base::kInvalidSlot ? Iterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator findImpl(const InQueryKey& key) const noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        return idxSlot != Base::kInvalidSlot ? ConstIterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtrImpl(const InQueryKey& key) noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        return idxSlot != Base::kInvalidSlot ? &this->m_entries[this->m_indices[idxSlot]].mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtrImpl(const InQueryKey& key) const noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        return idxSlot != Base::kInvalidSlot ? &this->m_entries[this->m_indices[idxSlot]].mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    [[nodiscard]] SizeType
        findExactPairIndexSlot(const InQueryKey& key, const InValueType& value, const gp::UInt64 hash) const noexcept
    {
        if (this->m_size == 0u)
        {
            return Base::kInvalidSlot;
        }
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = this->saltedH1(hash) & this->m_indexCapacity;
        SizeType step = 0u;
        while (true)
        {
            const GroupType group(this->m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType cand = (offset + lane) & this->m_indexCapacity;
                const gp::UInt32 denseIdx = this->m_indices[cand];
                if (this->m_equal(this->m_entries[denseIdx].mutableValue.first, key) &&
                    (this->m_entries[denseIdx].mutableValue.second == value))
                {
                    return cand;
                }
            }
            if (group.matchEmpty())
            {
                return Base::kInvalidSlot;
            }
            step += Base::kGroupWidth;
            offset = (offset + step) & this->m_indexCapacity;
        }
    }

    [[nodiscard]] SizeType countExactPair(const InKeyType& key, const InValueType& value) const noexcept
    {
        if (this->m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = this->hashKey(key);
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = this->saltedH1(hash) & this->m_indexCapacity;
        SizeType step = 0u;
        SizeType total = 0u;
        while (true)
        {
            const GroupType group(this->m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType cand = (offset + lane) & this->m_indexCapacity;
                const gp::UInt32 denseIdx = this->m_indices[cand];
                if (this->m_equal(this->m_entries[denseIdx].mutableValue.first, key) &&
                    (this->m_entries[denseIdx].mutableValue.second == value))
                {
                    ++total;
                }
            }
            if (group.matchEmpty())
            {
                return total;
            }
            step += Base::kGroupWidth;
            offset = (offset + step) & this->m_indexCapacity;
        }
    }

    template <typename InQueryKey>
    [[nodiscard]] SizeType countImpl(const InQueryKey& key) const noexcept
    {
        if (this->m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = this->hashKey(key);
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = this->saltedH1(hash) & this->m_indexCapacity;
        SizeType step = 0u;
        SizeType total = 0u;
        while (true)
        {
            const GroupType group(this->m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType cand = (offset + lane) & this->m_indexCapacity;
                const gp::UInt32 denseIdx = this->m_indices[cand];
                if (this->m_equal(this->m_entries[denseIdx].mutableValue.first, key))
                {
                    ++total;
                }
            }
            if (group.matchEmpty())
            {
                return total;
            }
            step += Base::kGroupWidth;
            offset = (offset + step) & this->m_indexCapacity;
        }
    }

    template <typename InQueryKey, typename InCallback>
    SizeType forEachKeyImpl(const InQueryKey& key, InCallback&& callback) noexcept
    {
        if (this->m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = this->hashKey(key);
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = this->saltedH1(hash) & this->m_indexCapacity;
        SizeType step = 0u;
        SizeType visited = 0u;
        while (true)
        {
            const GroupType group(this->m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType cand = (offset + lane) & this->m_indexCapacity;
                const gp::UInt32 denseIdx = this->m_indices[cand];
                if (this->m_equal(this->m_entries[denseIdx].mutableValue.first, key))
                {
                    callback(this->m_entries[denseIdx].mutableValue.second);
                    ++visited;
                }
            }
            if (group.matchEmpty())
            {
                return visited;
            }
            step += Base::kGroupWidth;
            offset = (offset + step) & this->m_indexCapacity;
        }
    }

    template <typename InQueryKey, typename InCallback>
    SizeType forEachKeyImpl(const InQueryKey& key, InCallback&& callback) const noexcept
    {
        if (this->m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = this->hashKey(key);
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = this->saltedH1(hash) & this->m_indexCapacity;
        SizeType step = 0u;
        SizeType visited = 0u;
        while (true)
        {
            const GroupType group(this->m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType cand = (offset + lane) & this->m_indexCapacity;
                const gp::UInt32 denseIdx = this->m_indices[cand];
                if (this->m_equal(this->m_entries[denseIdx].mutableValue.first, key))
                {
                    callback(this->m_entries[denseIdx].mutableValue.second);
                    ++visited;
                }
            }
            if (group.matchEmpty())
            {
                return visited;
            }
            step += Base::kGroupWidth;
            offset = (offset + step) & this->m_indexCapacity;
        }
    }

    template <typename InQueryKey>
    bool eraseOneImpl(const InQueryKey& key) noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        if (idxSlot == Base::kInvalidSlot)
        {
            return false;
        }
        this->eraseAtIndexSlot(idxSlot, this->m_indices[idxSlot]);
        return true;
    }

    template <typename InQueryKey>
    SizeType eraseAllImpl(const InQueryKey& key) noexcept
    {
        if (this->m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = this->hashKey(key);
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = this->saltedH1(hash) & this->m_indexCapacity;
        SizeType step = 0u;
        SizeType removed = 0u;

        while (true)
        {
            const GroupType group(this->m_ctrl + offset);
            const bool sawEmpty = static_cast<bool>(group.matchEmpty());
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType cand = (offset + lane) & this->m_indexCapacity;
                if (!container::detail::isSwissCtrlFull(this->m_ctrl[cand]))
                {
                    continue;
                }
                const gp::UInt32 denseIdx = this->m_indices[cand];
                if (this->m_equal(this->m_entries[denseIdx].mutableValue.first, key))
                {
                    this->eraseAtIndexSlot(cand, denseIdx);
                    ++removed;
                }
            }
            if (sawEmpty)
            {
                return removed;
            }
            step += Base::kGroupWidth;
            offset = (offset + step) & this->m_indexCapacity;
        }
    }
};

/// @brief ADL-discoverable swap overload for `gp::CompactMap`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    CompactMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& lhs,
    CompactMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

/// @brief ADL-discoverable swap overload for `gp::CompactMultiMap`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    CompactMultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& lhs,
    CompactMultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::CompactMap` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::CompactMap<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

/// @brief Opts `gp::CompactMultiMap` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::CompactMultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
