// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"   // IWYU pragma: keep
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissGroup.hpp"
#include "containers/details/SwissSetBase.hpp"
#include "containers/sets/SetTypes.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"
#include "CoreMinimal.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "memory/allocators/AllocatorConcepts.hpp"
#include "memory/Memory.hpp"
#include "memory/MemoryBase.hpp"
#include "memory/utils/MemoryOps.hpp"
#include "templates/NumericLimits.hpp"
#include <compare>   // IWYU pragma: keep
#include <iterator>
#include <new>       // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp::container::detail
{

/// @brief Contiguous random-access iterator over the dense element array of `gp::CompactSet` / `gp::CompactMultiSet`.
/// @details Always yields `const InKeyType&` so callers cannot mutate a key's hash identity in place.
/// @tparam InKeyType Unqualified set key type.
template <typename InKeyType>
class CompactSetIterator
{
    template <typename InK, typename InH, typename InE, typename InA, bool InAllowDup>
    friend class CompactSetBase;

    template <typename InK, typename InH, typename InE, typename InA>
    friend class gp::CompactSet;

    template <typename InK, typename InH, typename InE, typename InA>
    friend class gp::CompactMultiSet;

public:
    using SlotType = SwissSetSlot<InKeyType>;

    using iterator_category = std::random_access_iterator_tag;
    using iterator_concept = std::random_access_iterator_tag;
    using value_type = InKeyType;
    using difference_type = gp::ISize;
    using pointer = const InKeyType*;
    using reference = const InKeyType&;

public:
    /// @brief Constructs a null iterator.
    [[nodiscard]] constexpr CompactSetIterator() noexcept = default;

public:
    /// @brief Dereferences the current dense element.
    /// @return Const reference to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator*() const noexcept
    {
        return m_slot->value;
    }

    /// @brief Returns a pointer to the current dense element.
    /// @return Const pointer to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT pointer operator->() const noexcept
    {
        return &m_slot->value;
    }

    /// @brief Returns an immutable reference to the current element.
    /// @return Const reference to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& key() const noexcept
    {
        return m_slot->value;
    }

    /// @brief Returns an immutable reference to the current element (alias for `key()`).
    /// @return Const reference to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& value() const noexcept
    {
        return m_slot->value;
    }

    /// @brief Random-access indexing relative to the current dense position.
    /// @param[in] offset Signed element offset.
    /// @return Const reference to the element at `this + offset`.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator[](const difference_type offset) const noexcept
    {
        return (m_slot + offset)->value;
    }

    /// @brief Pre-increments the iterator.
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT constexpr CompactSetIterator& operator++() noexcept
    {
        ++m_slot;
        return *this;
    }

    /// @brief Post-increments the iterator.
    /// @return Copy of the iterator prior to advancing.
    GP_FORCEINLINE_HINT constexpr CompactSetIterator operator++(int) noexcept
    {
        const CompactSetIterator copy(*this);
        ++m_slot;
        return copy;
    }

    /// @brief Pre-decrements the iterator.
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT constexpr CompactSetIterator& operator--() noexcept
    {
        --m_slot;
        return *this;
    }

    /// @brief Post-decrements the iterator.
    /// @return Copy of the iterator prior to retreating.
    GP_FORCEINLINE_HINT constexpr CompactSetIterator operator--(int) noexcept
    {
        const CompactSetIterator copy(*this);
        --m_slot;
        return copy;
    }

    /// @brief Advances by @p delta elements.
    /// @param[in] delta Signed offset.
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT constexpr CompactSetIterator& operator+=(const difference_type delta) noexcept
    {
        m_slot += delta;
        return *this;
    }

    /// @brief Retreats by @p delta elements.
    /// @param[in] delta Signed offset.
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT constexpr CompactSetIterator& operator-=(const difference_type delta) noexcept
    {
        m_slot -= delta;
        return *this;
    }

    /// @brief Returns an iterator advanced by @p delta.
    /// @param[in] delta Signed offset.
    /// @return Shifted iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr CompactSetIterator operator+(const difference_type delta) const noexcept
    {
        return CompactSetIterator(m_slot + delta);
    }

    /// @brief Returns an iterator retreated by @p delta.
    /// @param[in] delta Signed offset.
    /// @return Shifted iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr CompactSetIterator operator-(const difference_type delta) const noexcept
    {
        return CompactSetIterator(m_slot - delta);
    }

    /// @brief Computes signed distance between two dense iterators.
    /// @param[in] other Peer iterator.
    /// @return Signed element distance.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr difference_type
        operator-(const CompactSetIterator& other) const noexcept
    {
        return static_cast<difference_type>(m_slot - other.m_slot);
    }

    /// @brief Compares two iterators for positional equality.
    /// @param[in] other Peer iterator.
    /// @return True if both point to the same dense slot.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool operator==(const CompactSetIterator& other) const noexcept
    {
        return m_slot == other.m_slot;
    }

    /// @brief Three-way comparison ordered by dense array address.
    /// @param[in] other Peer iterator.
    /// @return Ordering result.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr auto operator<=>(const CompactSetIterator& other) const noexcept
    {
        return m_slot <=> other.m_slot;
    }

private:
    /// @brief Internal constructor binding a dense slot pointer.
    /// @param[in] slot Pointer into `m_entries`.
    [[nodiscard]] constexpr explicit CompactSetIterator(SlotType* const slot) noexcept
        : m_slot(slot)
    {}

private:
    SlotType* m_slot{ nullptr };
};

/// @brief Commutative `delta + it` addition for `CompactSetIterator`.
/// @tparam InKeyType Set key type.
/// @param[in] delta Signed element offset.
/// @param[in] it Base iterator.
/// @return Shifted iterator.
template <typename InKeyType>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr CompactSetIterator<InKeyType>
    operator+(const gp::ISize delta, const CompactSetIterator<InKeyType>& it) noexcept
{
    return it + delta;
}

/// @brief Shared key-only dense-array + 5B/slot SwissTable index engine backing `CompactSet` and `CompactMultiSet`.
/// @tparam InKeyType Unqualified set key type.
/// @tparam InHash Hasher functor satisfying `gp::container::IsMapHasher<InHash, InKeyType>`.
/// @tparam InEqual Equality comparator satisfying `gp::container::IsMapKeyEqual<InEqual, InKeyType>`.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
/// @tparam InAllowDuplicates False for `gp::CompactSet`, true for `gp::CompactMultiSet`.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator, bool InAllowDuplicates>
class CompactSetBase
{
    static_assert(!gp::concepts::IsConst<InKeyType>, "CompactSet key type cannot be const.");
    static_assert(!gp::concepts::IsReference<InKeyType>, "CompactSet key type cannot be a reference.");
    static_assert(gp::container::IsMapHasher<InHash, InKeyType>, "CompactSet requires valid InHash.");
    static_assert(gp::container::IsMapKeyEqual<InEqual, InKeyType>, "CompactSet requires valid InEqual.");
    static_assert(gp::concepts::IsAllocator<InAllocator>, "CompactSet requires InAllocator to satisfy IsAllocator.");

protected:
    using CtrlType = SwissCtrl;
    using GroupType = SwissGroup;
    using SlotType = SwissSetSlot<InKeyType>;

    static_assert(
        sizeof(SlotType) == sizeof(InKeyType) && alignof(SlotType) == alignof(InKeyType),
        "SwissSetSlot<T> must match sizeof(T) and alignof(T) exactly."
    );

    /// @brief Result of probing the compact SwissTable index for a free slot.
    struct FindInsertResult
    {
        gp::USize index{ 0u };
        gp::USize groupOffset{ 0u };
    };

public:
    using KeyType = InKeyType;
    using ValueType = InKeyType;
    using HashType = InHash;
    using EqualType = InEqual;
    using AllocatorType = InAllocator;
    using SizeType = gp::USize;
    using DifferenceType = gp::ISize;
    using Reference = const InKeyType&;
    using ConstReference = const InKeyType&;
    using Pointer = const InKeyType*;
    using ConstPointer = const InKeyType*;
    using Iterator = CompactSetIterator<InKeyType>;
    using ConstIterator = CompactSetIterator<InKeyType>;
    using ReverseIterator = std::reverse_iterator<Iterator>;
    using ConstReverseIterator = std::reverse_iterator<ConstIterator>;

    static constexpr SizeType kGroupWidth = GroupType::kWidth;
    static constexpr gp::UInt32 kEntryAlignment = static_cast<gp::UInt32>(
        alignof(SlotType) > gp::memory::kMinimumAlignment ? alignof(SlotType) : gp::memory::kMinimumAlignment
    );
    static constexpr gp::UInt32 kIndexAlignment = static_cast<gp::UInt32>(
        kGroupWidth > gp::memory::kMinimumAlignment ? kGroupWidth : gp::memory::kMinimumAlignment
    );
    static constexpr bool kIsSlotRelocatable = gp::concepts::IsRelocatable<InKeyType>;

public:
    /// @brief Default constructor (zero allocations).
    [[nodiscard]] CompactSetBase() noexcept = default;

    /// @brief Constructs an empty compact set with a copy of @p allocator.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] explicit CompactSetBase(const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty compact set by moving @p allocator.
    /// @param[in,out] allocator Allocator instance to move from.
    [[nodiscard]] explicit CompactSetBase(InAllocator&& allocator) noexcept
        requires gp::concepts::IsMoveConstructible<InAllocator>
        : m_allocator(std::move(allocator))
    {}

    /// @brief Constructs an empty compact set pre-reserved for @p initialCount elements.
    /// @param[in] initialCount Minimum element count to reserve.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] explicit CompactSetBase(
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

    /// @brief Constructs an empty compact set with reserved capacity and an explicit allocator.
    /// @param[in] initialCount Minimum element count to reserve.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] CompactSetBase(
        const SizeType initialCount, const InHash& hash, const InEqual& equal, const InAllocator& allocator
    ) noexcept requires gp::concepts::IsCopyConstructible<InAllocator>
        : m_hash(hash)
        , m_equal(equal)
        , m_allocator(allocator)
    {
        if (initialCount > 0u)
        {
            (void)reserve(initialCount);
        }
    }

    /// @brief Copy constructor.
    /// @param[in] other Source compact set.
    [[nodiscard]] CompactSetBase(const CompactSetBase& other) noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(initCopyAllocator(other.m_allocator))
    {
        copyFromOther(other);
    }

    /// @brief Allocator-extended copy constructor.
    /// @param[in] other Source compact set.
    /// @param[in] allocator Explicit allocator instance.
    [[nodiscard]] CompactSetBase(const CompactSetBase& other, const InAllocator& allocator) noexcept
        requires(gp::concepts::IsCopyConstructible<InKeyType> && gp::concepts::IsCopyConstructible<InAllocator>)
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(allocator)
    {
        copyFromOther(other);
    }

    /// @brief Move constructor. Steals backing buffers in O(1) when allocators are movable and equal.
    /// @param[in,out] other Source compact set.
    [[nodiscard]] CompactSetBase(CompactSetBase&& other) noexcept
        : m_hash(std::move(other.m_hash))
        , m_equal(std::move(other.m_equal))
        , m_allocator(initMoveAllocator(other.m_allocator))
    {
        if constexpr (gp::concepts::IsMoveConstructible<InAllocator>)
        {
            if (m_allocator == other.m_allocator)
            {
                stealStorageFrom(other);
                return;
            }
        }
        moveElementsFrom(other);
        other.reset();
    }

    /// @brief Allocator-extended move constructor.
    /// @param[in,out] other Source compact set.
    /// @param[in] allocator Explicit allocator instance.
    [[nodiscard]] CompactSetBase(CompactSetBase&& other, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : m_hash(std::move(other.m_hash))
        , m_equal(std::move(other.m_equal))
        , m_allocator(allocator)
    {
        if (m_allocator == other.m_allocator)
        {
            stealStorageFrom(other);
        }
        else
        {
            moveElementsFrom(other);
            other.reset();
        }
    }

    /// @brief Destructor. Destroys all live elements and releases both buffers.
    ~CompactSetBase() noexcept
    {
        reset();
    }

public:
    /// @brief Copy assignment operator.
    /// @param[in] other Source compact set.
    /// @return Reference to `*this`.
    CompactSetBase& operator=(const CompactSetBase& other) noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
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
    /// @param[in,out] other Source compact set.
    /// @return Reference to `*this`.
    CompactSetBase& operator=(CompactSetBase&& other) noexcept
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
    /// @brief Returns a random-access iterator to the first dense element.
    /// @return Begin iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator begin() noexcept
    {
        return Iterator(m_entries);
    }

    /// @brief Returns a const random-access iterator to the first dense element.
    /// @return Const begin iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator begin() const noexcept
    {
        return ConstIterator(m_entries);
    }

    /// @brief Returns a const random-access iterator to the first dense element.
    /// @return Const begin iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cbegin() const noexcept
    {
        return ConstIterator(m_entries);
    }

    /// @brief Returns a random-access past-the-end iterator.
    /// @return End iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator end() noexcept
    {
        return Iterator(m_entries + m_size);
    }

    /// @brief Returns a const random-access past-the-end iterator.
    /// @return Const end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator end() const noexcept
    {
        return ConstIterator(m_entries + m_size);
    }

    /// @brief Returns a const random-access past-the-end iterator.
    /// @return Const end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cend() const noexcept
    {
        return ConstIterator(m_entries + m_size);
    }

    /// @brief Returns a reverse iterator to the last dense element.
    /// @return Reverse begin iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ReverseIterator rbegin() noexcept
    {
        return ReverseIterator(end());
    }

    /// @brief Returns a const reverse iterator to the last dense element.
    /// @return Const reverse begin iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReverseIterator rbegin() const noexcept
    {
        return ConstReverseIterator(end());
    }

    /// @brief Returns a const reverse iterator to the last dense element.
    /// @return Const reverse begin iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReverseIterator crbegin() const noexcept
    {
        return ConstReverseIterator(end());
    }

    /// @brief Returns a reverse past-the-beginning iterator.
    /// @return Reverse end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ReverseIterator rend() noexcept
    {
        return ReverseIterator(begin());
    }

    /// @brief Returns a const reverse past-the-beginning iterator.
    /// @return Const reverse end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReverseIterator rend() const noexcept
    {
        return ConstReverseIterator(begin());
    }

    /// @brief Returns a const reverse past-the-beginning iterator.
    /// @return Const reverse end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReverseIterator crend() const noexcept
    {
        return ConstReverseIterator(begin());
    }

    /// @brief Returns a const pointer to the contiguous dense element array (`nullptr` when unallocated).
    /// @return Pointer to dense elements or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstPointer data() const noexcept
    {
        return m_entries != nullptr ? &m_entries[0].value : nullptr;
    }

    /// @brief Returns a non-owning contiguous `ConstVectorView<InKeyType>` spanning `[0 .. size() - 1]` (ADR-0056).
    /// @return Contiguous read-only sequence view over the dense elements.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::ConstVectorView<InKeyType> asView() const noexcept
    {
        return gp::ConstVectorView<InKeyType>(data(), m_size);
    }

    /// @brief Returns a const reference to the first dense element; asserts non-empty.
    /// @return Const reference to `entryAt(0)`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReference front() const noexcept
    {
        GP_ASSERT(m_size > 0u, "CompactSet::front() called on an empty set.");
        return m_entries[0].value;
    }

    /// @brief Returns a const reference to the last dense element; asserts non-empty.
    /// @return Const reference to `entryAt(size() - 1)`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReference back() const noexcept
    {
        GP_ASSERT(m_size > 0u, "CompactSet::back() called on an empty set.");
        return m_entries[m_size - 1u].value;
    }

    /// @brief Direct O(1) access to the dense element at @p denseIndex in `[0, size() - 1]`.
    /// @param[in] denseIndex Zero-based index into the packed element array.
    /// @return Const reference to the element at @p denseIndex.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReference entryAt(const SizeType denseIndex) const noexcept
    {
        GP_ASSERT(denseIndex < m_size, "CompactSet::entryAt index out of bounds.");
        return m_entries[denseIndex].value;
    }

public:
    /// @brief Returns the number of live packed elements.
    /// @return Live element count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType size() const noexcept
    {
        return m_size;
    }

    /// @brief Checks whether the set contains zero elements.
    /// @return True if empty, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isEmpty() const noexcept
    {
        return m_size == 0u;
    }

    /// @brief Returns current dense element buffer capacity.
    /// @return Dense buffer capacity.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType capacity() const noexcept
    {
        return m_entryCapacity;
    }

    /// @brief Returns current SwissTable index slot capacity (`2^k - 1`, or `0`).
    /// @return Index table slot capacity.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType indexCapacity() const noexcept
    {
        return m_indexCapacity;
    }

    /// @brief Alias for `indexCapacity()` providing API parity with `gp::Set`.
    /// @return Index table slot capacity.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType bucketCount() const noexcept
    {
        return m_indexCapacity;
    }

    /// @brief Returns the maximum theoretical element count addressable by `gp::UInt32` dense indices.
    /// @return Upper bound on element count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxSize() const noexcept
    {
        return static_cast<SizeType>(gp::NumericLimits<gp::UInt32>::max() - 1u);
    }

    /// @brief Computes index table load factor (`size() / indexCapacity()`).
    /// @return Load factor in `[0.0f, 0.875f]`, or `0.0f` when unallocated.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::Float32 loadFactor() const noexcept
    {
        return m_indexCapacity == 0u ? 0.0f
                                     : static_cast<gp::Float32>(m_size) / static_cast<gp::Float32>(m_indexCapacity);
    }

    /// @brief Returns the maximum SwissTable index load factor (`0.875f` = `7/8`).
    /// @return `0.875f`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::Float32 maxLoadFactor() const noexcept
    {
        return 0.875f;
    }

    /// @brief Returns total bytes currently allocated across both dense elements and index table.
    /// @return Total allocated byte count.
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType getAllocatedSize() const noexcept
    {
        SizeType total = m_entryCapacity * sizeof(SlotType);
        if (m_indexCapacity > 0u)
        {
            total += computeIndexBytes(m_indexCapacity);
        }
        return total;
    }

    /// @brief Reserves both dense element storage and hash index capacity for @p expectedCount elements.
    /// @param[in] expectedCount Minimum element capacity to reserve.
    /// @return True on success, false on overflow or allocation failure.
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
    /// @param[in] minIndexSlots Minimum index slot count (`0` shrinks to fit current size).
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
    /// @return True on success, false if reallocation failed.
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

    /// @brief Destroys all live elements while keeping dense and index allocations intact for reuse.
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

    /// @brief Destroys all live elements and releases both dense and index buffers back to `m_allocator`.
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

    /// @brief Erases the element at @p pos via O(1) tail-swap compaction and returns an iterator to the next unvisited
    ///        dense element (the swapped-in element at the same index, or `end()`).
    /// @param[in] pos Valid dereferenceable iterator belonging to this set.
    /// @return Iterator pointing to the element now at `pos`'s index, or `end()`.
    Iterator erase(const ConstIterator pos) noexcept
    {
        GP_ASSERT(
            pos.m_slot != nullptr && pos.m_slot >= m_entries && pos.m_slot < (m_entries + m_size),
            "CompactSet::erase(iterator) requires a valid dereferenceable iterator."
        );
        const gp::UInt32 denseIdx = static_cast<gp::UInt32>(pos.m_slot - m_entries);
        const gp::UInt64 hash = hashKey(m_entries[denseIdx].mutableValue);
        const SizeType indexSlot = findIndexSlotByDenseIdx(hash, denseIdx);
        GP_ASSERT(indexSlot != kInvalidSlot, "CompactSet index table corrupted.");
        eraseAtIndexSlot(indexSlot, denseIdx);
        return Iterator(m_entries + denseIdx);
    }

    /// @brief Removes all elements satisfying `predicate(element)` in a single dense pass.
    /// @tparam InPredicate Unary predicate invocable with `const InKeyType&`.
    /// @param[in] predicate Removal predicate.
    /// @return Number of elements removed.
    template <typename InPredicate>
    SizeType eraseIf(InPredicate&& predicate) noexcept
    {
        SizeType removed = 0u;
        for (Iterator it = begin(); it != end();)
        {
            if (predicate(*it))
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

    /// @brief Sorts the dense element array in-place using @p comparator and rebuilds the compact hash index.
    /// @details Executes zero-allocation in-place heapsort followed by an O(N) linear index rebuild.
    /// @tparam InComparator Strict weak ordering functor `(const InKeyType&, const InKeyType&) -> bool`.
    /// @param[in] comparator Ordering predicate.
    template <typename InComparator>
    void sort(InComparator&& comparator) noexcept
    {
        if (m_size <= 1u)
        {
            return;
        }
        heapsortSlots(m_entries, m_size, comparator);
        rebuildIndexInPlace();
    }

    /// @brief Sorts the dense element array in ascending order (`operator<`) and rebuilds the index.
    void sort() noexcept
    {
        sort(
            [](const InKeyType& lhs, const InKeyType& rhs) -> bool
        {
            return lhs < rhs;
        }
        );
    }

    /// @brief Invokes @p callback for every live element in dense contiguous order.
    /// @tparam InCallback Unary functor invocable with `const InKeyType&`.
    /// @param[in] callback Visitor callback.
    template <typename InCallback>
    void forEach(InCallback&& callback) const noexcept
    {
        for (SizeType i = 0u; i < m_size; ++i)
        {
            callback(m_entries[i].value);
        }
    }

    /// @brief Returns a mutable reference to the bound allocator.
    /// @return Reference to allocator.
    [[nodiscard]] GP_FORCEINLINE_HINT AllocatorType& getAllocator() noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the bound allocator.
    /// @return Const reference to allocator.
    [[nodiscard]] GP_FORCEINLINE_HINT const AllocatorType& getAllocator() const noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the hasher functor.
    /// @return Const reference to hasher.
    [[nodiscard]] GP_FORCEINLINE_HINT const HashType& getHash() const noexcept
    {
        return m_hash;
    }

    /// @brief Returns a const reference to the equality comparator.
    /// @return Const reference to equality comparator.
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

    [[nodiscard]] static InAllocator initMoveAllocator(InAllocator& source) noexcept
    {
        if constexpr (gp::concepts::IsMoveConstructible<InAllocator>)
        {
            return std::move(source);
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
        if constexpr (!gp::concepts::IsTriviallyDestructible<InKeyType>)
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
            ::new (static_cast<void*>(&dst->mutableValue)) InKeyType(std::move(src->mutableValue));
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
            ::new (static_cast<void*>(&temp.mutableValue)) InKeyType(std::move(a->mutableValue));
            gp::memory::destructItem(&a->mutableValue);
            ::new (static_cast<void*>(&a->mutableValue)) InKeyType(std::move(b->mutableValue));
            gp::memory::destructItem(&b->mutableValue);
            ::new (static_cast<void*>(&b->mutableValue)) InKeyType(std::move(temp.mutableValue));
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
            const gp::UInt64 hash = hashKey(m_entries[i].mutableValue);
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
            const gp::UInt64 hash = hashKey(m_entries[i].mutableValue);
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
                if (m_equal(m_entries[denseIdx].mutableValue, key)) [[likely]]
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

    template <typename InKeyArg>
    Iterator appendNewEntryWithAliasingGuard(const gp::UInt64 hash, InKeyArg&& keyArg) noexcept
    {
        if (m_size == m_entryCapacity) [[unlikely]]
        {
            if (isArgumentAliasingEntries(keyArg)) [[unlikely]]
            {
                InKeyType keyCopy(std::forward<InKeyArg>(keyArg));
                if (!ensureCapacityForOneMore()) [[unlikely]]
                {
                    return end();
                }
                const gp::UInt32 denseIdx = static_cast<gp::UInt32>(m_size);
                ::new (static_cast<void*>(&m_entries[denseIdx].mutableValue)) InKeyType(std::move(keyCopy));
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
        ::new (static_cast<void*>(&m_entries[denseIdx].mutableValue)) InKeyType(std::forward<InKeyArg>(keyArg));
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
            const gp::UInt64 movedHash = hashKey(m_entries[denseIdx].mutableValue);
            const SizeType movedIndexSlot = findIndexSlotByDenseIdx(movedHash, lastIdx);
            GP_ASSERT(movedIndexSlot != kInvalidSlot, "CompactSet tail-swap index patch failed.");
            m_indices[movedIndexSlot] = denseIdx;
        }
    }

    void stealStorageFrom(CompactSetBase& other) noexcept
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

    void copyFromOther(const CompactSetBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_size; ++i)
        {
            ::new (static_cast<void*>(&m_entries[i].mutableValue)) InKeyType(other.m_entries[i].mutableValue);
        }
        m_size = other.m_size;
        rebuildIndexInPlace();
    }

    void moveElementsFrom(CompactSetBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_size; ++i)
        {
            ::new (static_cast<void*>(&m_entries[i].mutableValue))
                InKeyType(std::move(other.m_entries[i].mutableValue));
        }
        m_size = other.m_size;
        rebuildIndexInPlace();
    }

    void swapBase(CompactSetBase& other) noexcept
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
        CompactSetBase temp(std::move(*this));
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
