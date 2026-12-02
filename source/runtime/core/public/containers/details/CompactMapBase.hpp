// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"   // IWYU pragma: keep
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissGroup.hpp"
#include "containers/details/SwissMapBase.hpp"
#include "containers/maps/MapTypes.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "memory/allocators/AllocatorConcepts.hpp"
#include "memory/Memory.hpp"
#include "memory/MemoryBase.hpp"
#include "memory/utils/MemoryOps.hpp"
#include "templates/NumericLimits.hpp"
#include "templates/Pair.hpp"
#include <compare>   // IWYU pragma: keep
#include <iterator>
#include <new>       // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp::container::detail
{

/// @brief Contiguous random-access iterator over the dense entry array of `gp::CompactMap` / `gp::CompactMultiMap`.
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
    template <bool InOtherConst>
    requires(InIsConst && !InOtherConst) [[nodiscard]] constexpr CompactMapIterator(
        const CompactMapIterator<InKeyType, InValueType, InOtherConst>& other
    ) noexcept
        : m_slot(other.m_slot)
    {}

public:
    /// @brief Dereferences the current dense key-value pair.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator*() const noexcept
    {
        return m_slot->value;
    }

    /// @brief Returns a pointer to the current dense key-value pair.
    [[nodiscard]] GP_FORCEINLINE_HINT pointer operator->() const noexcept
    {
        return &m_slot->value;
    }

    /// @brief Returns an immutable reference to the current entry's key.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& key() const noexcept
    {
        return m_slot->mutableValue.first;
    }

    /// @brief Returns a reference to the current entry's mapped value.
    [[nodiscard]] GP_FORCEINLINE_HINT ValueRefType value() const noexcept
    {
        return m_slot->mutableValue.second;
    }

    /// @brief Random-access indexing relative to the current dense position.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator[](const difference_type offset) const noexcept
    {
        return (m_slot + offset)->value;
    }

    /// @brief Pre-increments the iterator.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator& operator++() noexcept
    {
        ++m_slot;
        return *this;
    }

    /// @brief Post-increments the iterator.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator operator++(int) noexcept
    {
        const CompactMapIterator copy(*this);
        ++m_slot;
        return copy;
    }

    /// @brief Pre-decrements the iterator.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator& operator--() noexcept
    {
        --m_slot;
        return *this;
    }

    /// @brief Post-decrements the iterator.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator operator--(int) noexcept
    {
        const CompactMapIterator copy(*this);
        --m_slot;
        return copy;
    }

    /// @brief Advances by @p delta entries.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator& operator+=(const difference_type delta) noexcept
    {
        m_slot += delta;
        return *this;
    }

    /// @brief Retreats by @p delta entries.
    GP_FORCEINLINE_HINT constexpr CompactMapIterator& operator-=(const difference_type delta) noexcept
    {
        m_slot -= delta;
        return *this;
    }

    /// @brief Returns an iterator advanced by @p delta.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr CompactMapIterator operator+(const difference_type delta) const noexcept
    {
        return CompactMapIterator(m_slot + delta);
    }

    /// @brief Returns an iterator retreated by @p delta.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr CompactMapIterator operator-(const difference_type delta) const noexcept
    {
        return CompactMapIterator(m_slot - delta);
    }

    /// @brief Computes signed distance between two dense iterators.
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

/// @brief Shared dense-array + 5B/slot SwissTable index engine backing `gp::CompactMap` and `gp::CompactMultiMap`.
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
    /// @brief Default constructor (zero allocations).
    [[nodiscard]] CompactMapBase() noexcept = default;

    /// @brief Constructs an empty compact map with a copy of @p allocator.
    [[nodiscard]] explicit CompactMapBase(const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty compact map by moving @p allocator.
    [[nodiscard]] explicit CompactMapBase(InAllocator&& allocator) noexcept
        requires gp::concepts::IsMoveConstructible<InAllocator>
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
        requires(gp::concepts::IsCopyConstructible<InKeyType> && gp::concepts::IsCopyConstructible<InValueType>)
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
        if constexpr (gp::concepts::IsMoveConstructible<InAllocator>)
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
        requires(gp::concepts::IsCopyConstructible<InKeyType> && gp::concepts::IsCopyConstructible<InValueType>)
    {
        if (this == &other) [[unlikely]]
        {
            return *this;
        }
        if constexpr (gp::concepts::IsCopyAssignable<InHash>)
        {
            m_hash = other.m_hash;
        }
        if constexpr (gp::concepts::IsCopyAssignable<InEqual>)
        {
            m_equal = other.m_equal;
        }
        if (other.m_size > m_entryCapacity || other.m_size > swissCapacityToGrowth(m_indexCapacity))
        {
            reset();
        }
        else
        {
            clear();
        }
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
        if constexpr (gp::concepts::IsMoveAssignable<InHash>)
        {
            m_hash = std::move(other.m_hash);
        }
        if constexpr (gp::concepts::IsMoveAssignable<InEqual>)
        {
            m_equal = std::move(other.m_equal);
        }
        if constexpr (gp::concepts::IsMoveAssignable<InAllocator>)
        {
            if (m_allocator == other.m_allocator)
            {
                reset();
                m_allocator = std::move(other.m_allocator);
                stealStorageFrom(other);
                return *this;
            }
        }
        if (other.m_size > m_entryCapacity || other.m_size > swissCapacityToGrowth(m_indexCapacity))
        {
            reset();
        }
        else
        {
            clear();
        }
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

    /// @brief Returns a pointer to the contiguous dense entry array (`nullptr` when unallocated).
    [[nodiscard]] GP_FORCEINLINE_HINT Pointer data() noexcept
    {
        return m_entries != nullptr ? &m_entries[0].value : nullptr;
    }

    /// @brief Const overload of `data()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstPointer data() const noexcept
    {
        return m_entries != nullptr ? &m_entries[0].value : nullptr;
    }

    /// @brief Returns a reference to the first dense entry; asserts non-empty.
    [[nodiscard]] GP_FORCEINLINE_HINT Reference front() noexcept
    {
        GP_ASSERT(m_size > 0u, "CompactMap::front() called on an empty map.");
        return m_entries[0].value;
    }

    /// @brief Const overload of `front()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReference front() const noexcept
    {
        GP_ASSERT(m_size > 0u, "CompactMap::front() const called on an empty map.");
        return m_entries[0].value;
    }

    /// @brief Returns a reference to the last dense entry; asserts non-empty.
    [[nodiscard]] GP_FORCEINLINE_HINT Reference back() noexcept
    {
        GP_ASSERT(m_size > 0u, "CompactMap::back() called on an empty map.");
        return m_entries[m_size - 1u].value;
    }

    /// @brief Const overload of `back()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReference back() const noexcept
    {
        GP_ASSERT(m_size > 0u, "CompactMap::back() const called on an empty map.");
        return m_entries[m_size - 1u].value;
    }

    /// @brief Direct O(1) access to the dense entry at index @p denseIndex in `[0, size() - 1]`.
    [[nodiscard]] GP_FORCEINLINE_HINT Reference entryAt(const SizeType denseIndex) noexcept
    {
        GP_ASSERT(denseIndex < m_size, "CompactMap::entryAt index out of bounds.");
        return m_entries[denseIndex].value;
    }

    /// @brief Const O(1) access to the dense entry at index @p denseIndex.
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

    /// @brief Alias for `indexCapacity()` providing API parity with `gp::Map`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType bucketCount() const noexcept
    {
        return m_indexCapacity;
    }

    /// @brief Returns the maximum theoretical entry count addressable by `gp::UInt32` dense indices.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxSize() const noexcept
    {
        return static_cast<SizeType>(gp::NumericLimits<gp::UInt32>::max() - 1u);
    }

    /// @brief Computes index table load factor (`size() / indexCapacity()`).
    [[nodiscard]] GP_FORCEINLINE_HINT gp::Float32 loadFactor() const noexcept
    {
        return m_indexCapacity == 0u ? 0.0f
                                     : static_cast<gp::Float32>(m_size) / static_cast<gp::Float32>(m_indexCapacity);
    }

    /// @brief Returns the maximum SwissTable index load factor (`0.875f` = `7/8`).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::Float32 maxLoadFactor() const noexcept
    {
        return 0.875f;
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
    bool reserve(const SizeType expectedCount) noexcept
    {
        if (expectedCount == 0u)
        {
            return true;
        }
        if (expectedCount > maxSize()) [[unlikely]]
        {
            return false;
        }
        const bool needsEntries = expectedCount > m_entryCapacity;
        const bool needsIndex = expectedCount > swissCapacityToGrowth(m_indexCapacity);
        const SizeType targetIndexCap = needsIndex ? swissNormalizeCapacity(expectedCount) : 0u;
        if (needsIndex && targetIndexCap == 0u) [[unlikely]]
        {
            return false;
        }
        const bool wasEmptyUnallocated = (m_entries == nullptr && m_indexCapacity == 0u);
        if (needsIndex)
        {
            if (!rehashIndexToCapacity(targetIndexCap))
            {
                return false;
            }
        }
        if (needsEntries)
        {
            if (!growEntryBuffer(expectedCount))
            {
                if (wasEmptyUnallocated && m_indexCapacity > 0u)
                {
                    reset();
                }
                return false;
            }
        }
        if (!needsIndex && expectedCount > m_size && (expectedCount - m_size) > m_growthLeft && m_indexCapacity > 0u)
        {
            rebuildIndexInPlace();
        }
        return true;
    }

    /// @brief Rehashes the hash index table to hold at least @p minIndexSlots slots.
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

    /// @brief Erases the entry at @p pos via O(1) tail-swap compaction and returns an iterator to the next unvisited
    ///        dense entry (the swapped-in element at the same index, or `end()`).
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

    /// @brief Sorts the dense entry array using a custom key comparator @p keyComp and rebuilds the index.
    template <typename InKeyComparator>
    void sortByKey(InKeyComparator&& keyComp) noexcept
    {
        sortEntries(
            [&keyComp](const ValueType& lhs, const ValueType& rhs) -> bool
        {
            return keyComp(lhs.first, rhs.first);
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

    /// @brief Sorts the dense entry array using a custom value comparator @p valComp and rebuilds the index.
    template <typename InValueComparator>
    void sortByValue(InValueComparator&& valComp) noexcept
    {
        sortEntries(
            [&valComp](const ValueType& lhs, const ValueType& rhs) -> bool
        {
            return valComp(lhs.second, rhs.second);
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
        if constexpr (gp::concepts::IsCopyConstructible<InAllocator>)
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
        if (indexCap > (gp::NumericLimits<SizeType>::max() - offset) / sizeof(gp::UInt32)) [[unlikely]]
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
        const SizeType salt = static_cast<SizeType>(reinterpret_cast<gp::UIntPtr>(m_ctrl) >> 12u);
        return swissH1(hash) ^ salt;
    }

    [[nodiscard]] GP_FORCEINLINE_HINT bool isAddressInEntries(const void* const ptr) const noexcept
    {
        if (m_entries == nullptr || m_size == 0u)
        {
            return false;
        }
        const gp::UIntPtr addr = reinterpret_cast<gp::UIntPtr>(ptr);
        const gp::UIntPtr start = reinterpret_cast<gp::UIntPtr>(m_entries);
        const gp::UIntPtr finish = reinterpret_cast<gp::UIntPtr>(m_entries + m_size);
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
        gp::memory::setMemory(m_ctrl, static_cast<int>(kSwissCtrlEmpty), m_indexCapacity + kGroupWidth);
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
        if (newEntryCapacity > (gp::NumericLimits<SizeType>::max() / sizeof(SlotType))) [[unlikely]]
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
        if (m_size >= maxSize()) [[unlikely]]
        {
            return false;
        }
        const bool wasEmptyUnallocated = (m_entries == nullptr && m_indexCapacity == 0u);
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
        if (m_size == m_entryCapacity) [[unlikely]]
        {
            const SizeType nextEntryCap = m_entryCapacity == 0u ? 8u : (m_entryCapacity + (m_entryCapacity / 2u) + 4u);
            if (!growEntryBuffer(nextEntryCap))
            {
                if (!growEntryBuffer(m_size + 1u))
                {
                    if (wasEmptyUnallocated)
                    {
                        reset();
                    }
                    return false;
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
        if constexpr (gp::concepts::IsMoveAssignable<InAllocator>)
        {
            if (m_allocator == other.m_allocator)
            {
                if constexpr (IsMoveSwappable<InHash>)
                {
                    swapValues(m_hash, other.m_hash);
                }
                if constexpr (IsMoveSwappable<InEqual>)
                {
                    swapValues(m_equal, other.m_equal);
                }
                swapValues(m_entries, other.m_entries);
                swapValues(m_entryCapacity, other.m_entryCapacity);
                swapValues(m_size, other.m_size);
                swapValues(m_ctrl, other.m_ctrl);
                swapValues(m_indices, other.m_indices);
                swapValues(m_indexCapacity, other.m_indexCapacity);
                swapValues(m_growthLeft, other.m_growthLeft);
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

}   // namespace gp::container::detail
