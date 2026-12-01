// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissGroup.hpp"
#include "containers/maps/MapTypes.hpp"
#include "CoreMinimal.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "memory/allocators/AllocatorConcepts.hpp"
#include "memory/Memory.hpp"
#include "memory/MemoryBase.hpp"
#include "memory/utils/MemoryOps.hpp"
#include "templates/NumericLimits.hpp"
#include "templates/Pair.hpp"
#include <iterator>
#include <new>
#include <type_traits>
#include <utility>

namespace gp::container::detail
{

/// @brief Dual-view flat map slot allowing zero-copy key moves on rehash while exposing immutable keys to callers.
/// @tparam InKeyType Unqualified map key type.
/// @tparam InValueType Unqualified map value type.
template <typename InKeyType, typename InValueType>
union SwissMapSlot
{
    Pair<const InKeyType, InValueType> value;
    Pair<InKeyType, InValueType> mutableValue;

    /// @brief Uninitialized trivial union constructor; slot lifetime is tracked by control bytes.
    SwissMapSlot() noexcept
    {}

    /// @brief Trivial union destructor; live entries are destroyed explicitly before deallocation.
    ~SwissMapSlot() noexcept
    {}
};

/// @brief Forward iterator traversing live occupied slots inside a flat SwissTable map.
/// @tparam InKeyType Unqualified key type.
/// @tparam InValueType Unqualified mapped value type.
/// @tparam InIsConst True for `ConstIterator`, false for mutable `Iterator`.
template <typename InKeyType, typename InValueType, bool InIsConst>
class SwissMapIterator
{
    template <typename InK, typename InV, bool InOtherConst>
    friend class SwissMapIterator;

    template <typename InK, typename InV, typename InH, typename InE, typename InA, bool InAllowDup>
    friend class SwissMapBase;

    template <typename InK, typename InV, typename InH, typename InE, typename InA>
    friend class gp::Map;

    template <typename InK, typename InV, typename InH, typename InE, typename InA>
    friend class gp::MultiMap;

public:
    using SlotType = SwissMapSlot<InKeyType, InValueType>;
    using EntryType = std::conditional_t<
        InIsConst,
        const Pair<const InKeyType, InValueType>,
        Pair<const InKeyType, InValueType>>;
    using ValueRefType = std::conditional_t<InIsConst, const InValueType&, InValueType&>;

    using iterator_category = std::forward_iterator_tag;
    using iterator_concept = std::forward_iterator_tag;
    using value_type = Pair<const InKeyType, InValueType>;
    using difference_type = gp::ISize;
    using pointer = EntryType*;
    using reference = EntryType&;

public:
    /// @brief Constructs an unassociated null iterator.
    [[nodiscard]] constexpr SwissMapIterator() noexcept = default;

    /// @brief Implicit conversion from mutable iterator to const iterator.
    template <bool InOtherConst>
    requires(InIsConst && !InOtherConst)
    [[nodiscard]] constexpr SwissMapIterator(
        const SwissMapIterator<InKeyType, InValueType, InOtherConst>& other
    ) noexcept
        : m_ctrl(other.m_ctrl)
        , m_slot(other.m_slot)
    {}

public:
    /// @brief Dereferences the current `Pair<const Key, Value>` entry.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator*() const noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl),
            "Cannot dereference end or invalid SwissTable map iterator."
        );
        return m_slot->value;
    }

    /// @brief Returns a pointer to the current `Pair<const Key, Value>` entry.
    [[nodiscard]] GP_FORCEINLINE_HINT pointer operator->() const noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl),
            "Cannot dereference end or invalid SwissTable map iterator."
        );
        return &m_slot->value;
    }

    /// @brief Returns an immutable reference to the current entry's key.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& key() const noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl),
            "Cannot read key() from end or invalid SwissTable map iterator."
        );
        return m_slot->mutableValue.first;
    }

    /// @brief Returns a reference to the current entry's mapped value.
    [[nodiscard]] GP_FORCEINLINE_HINT ValueRefType value() const noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl),
            "Cannot read value() from end or invalid SwissTable map iterator."
        );
        return m_slot->mutableValue.second;
    }

    /// @brief Advances the iterator to the next occupied slot (or `end()`).
    GP_FORCEINLINE_HINT SwissMapIterator& operator++() noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl),
            "Cannot increment end or invalid SwissTable map iterator."
        );
        ++m_ctrl;
        ++m_slot;
        skipEmptyOrDeleted();
        return *this;
    }

    /// @brief Post-increments the iterator, returning its prior position.
    GP_FORCEINLINE_HINT SwissMapIterator operator++(int) noexcept
    {
        const SwissMapIterator copy(*this);
        ++(*this);
        return copy;
    }

    /// @brief Compares two iterators for positional equality.
    template <bool InOtherConst>
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool
        operator==(const SwissMapIterator<InKeyType, InValueType, InOtherConst>& other) const noexcept
    {
        return m_ctrl == other.m_ctrl;
    }

    /// @brief Compares two iterators for positional inequality.
    template <bool InOtherConst>
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool
        operator!=(const SwissMapIterator<InKeyType, InValueType, InOtherConst>& other) const noexcept
    {
        return m_ctrl != other.m_ctrl;
    }

private:
    [[nodiscard]] constexpr SwissMapIterator(const SwissCtrl* const ctrl, SlotType* const slot) noexcept
        : m_ctrl(ctrl)
        , m_slot(slot)
    {}

    GP_FORCEINLINE_HINT void skipEmptyOrDeleted() noexcept
    {
        while (isSwissCtrlEmptyOrDeleted(*m_ctrl))
        {
            const gp::UInt32 shift = SwissGroup(m_ctrl).countLeadingEmptyOrDeleted();
            m_ctrl += shift;
            m_slot += shift;
        }
    }

private:
    const SwissCtrl* m_ctrl{ nullptr };
    SlotType* m_slot{ nullptr };
};

/// @brief Shared single-allocation SIMD SwissTable storage engine backing `gp::Map` and `gp::MultiMap` (ADR-0062).
/// @tparam InKeyType Unqualified key type.
/// @tparam InValueType Unqualified mapped value type.
/// @tparam InHash Hasher functor satisfying `IsMapHasher`.
/// @tparam InEqual Equality comparator satisfying `IsMapKeyEqual`.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
/// @tparam InAllowDuplicates False for `gp::Map`, true for `gp::MultiMap`.
template <
    typename InKeyType,
    typename InValueType,
    typename InHash,
    typename InEqual,
    typename InAllocator,
    bool InAllowDuplicates>
class SwissMapBase
{
    static_assert(!gp::concepts::IsConst<InKeyType>, "SwissTable map key type InKeyType cannot be const.");
    static_assert(!gp::concepts::IsReference<InKeyType>, "SwissTable map key type InKeyType cannot be a reference.");
    static_assert(!gp::concepts::IsConst<InValueType>, "SwissTable map value type InValueType cannot be const.");
    static_assert(!gp::concepts::IsReference<InValueType>, "SwissTable map value type InValueType cannot be a reference.");
    static_assert(
        gp::container::IsMapHasher<InHash, InKeyType>,
        "SwissTable map requires InHash(const InKeyType&) to return an integral digest."
    );
    static_assert(
        gp::container::IsMapKeyEqual<InEqual, InKeyType>,
        "SwissTable map requires InEqual(const InKeyType&, const InKeyType&) to return a boolean."
    );
    static_assert(
        gp::concepts::IsAllocator<InAllocator>,
        "SwissTable map requires InAllocator to satisfy gp::concepts::IsAllocator."
    );

protected:
    using CtrlType = SwissCtrl;
    using GroupType = SwissGroup;
    using SlotType = SwissMapSlot<InKeyType, InValueType>;

    static_assert(
        sizeof(Pair<const InKeyType, InValueType>) == sizeof(Pair<InKeyType, InValueType>) &&
            alignof(Pair<const InKeyType, InValueType>) == alignof(Pair<InKeyType, InValueType>),
        "gp::Pair<const K, V> and gp::Pair<K, V> must share identical layout."
    );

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
    using Iterator = SwissMapIterator<InKeyType, InValueType, false>;
    using ConstIterator = SwissMapIterator<InKeyType, InValueType, true>;

    static constexpr SizeType kGroupWidth = GroupType::kWidth;
    static constexpr gp::UInt32 kAllocAlignment = static_cast<gp::UInt32>(
        (alignof(SlotType) > kGroupWidth ? alignof(SlotType) : kGroupWidth) > gp::memory::kMinimumAlignment
            ? (alignof(SlotType) > kGroupWidth ? alignof(SlotType) : kGroupWidth)
            : gp::memory::kMinimumAlignment
    );
    static constexpr bool kIsSlotRelocatable =
        gp::concepts::IsRelocatable<InKeyType> && gp::concepts::IsRelocatable<InValueType>;

public:
    /// @brief Default constructor. Initializes an empty table pointing at `kSwissEmptyGroup` with zero allocations.
    [[nodiscard]] SwissMapBase() noexcept = default;

    /// @brief Constructs an empty table bound to a copy of @p allocator.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] explicit SwissMapBase(const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty table by moving @p allocator.
    /// @param[in,out] allocator Allocator instance to move from.
    [[nodiscard]] explicit SwissMapBase(InAllocator&& allocator) noexcept
        requires gp::concepts::IsMoveConstructible<InAllocator>
        : m_allocator(std::move(allocator))
    {}

    /// @brief Constructs an empty table pre-reserved for @p initialElementCount entries.
    /// @param[in] initialElementCount Minimum entry capacity to reserve.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] explicit SwissMapBase(
        const SizeType initialElementCount,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : m_hash(hash)
        , m_equal(equal)
    {
        if (initialElementCount > 0u)
        {
            (void)reserve(initialElementCount);
        }
    }

    /// @brief Constructs an empty table with reserved capacity and an explicit allocator.
    [[nodiscard]] SwissMapBase(
        const SizeType initialElementCount,
        const InHash& hash,
        const InEqual& equal,
        const InAllocator& allocator
    ) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : m_hash(hash)
        , m_equal(equal)
        , m_allocator(allocator)
    {
        if (initialElementCount > 0u)
        {
            (void)reserve(initialElementCount);
        }
    }

    /// @brief Copy constructor.
    [[nodiscard]] SwissMapBase(const SwissMapBase& other) noexcept
        requires(gp::concepts::IsCopyConstructible<InKeyType> && gp::concepts::IsCopyConstructible<InValueType>)
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(initCopyAllocator(other.m_allocator))
    {
        copyFromOther(other);
    }

    /// @brief Allocator-extended copy constructor.
    [[nodiscard]] SwissMapBase(const SwissMapBase& other, const InAllocator& allocator) noexcept
        requires(
            gp::concepts::IsCopyConstructible<InKeyType> && gp::concepts::IsCopyConstructible<InValueType> &&
            gp::concepts::IsCopyConstructible<InAllocator>
        )
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(allocator)
    {
        copyFromOther(other);
    }

    /// @brief Move constructor. Steals backing storage in O(1) when allocators are movable and equal.
    [[nodiscard]] SwissMapBase(SwissMapBase&& other) noexcept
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

    /// @brief Allocator-extended move constructor.
    [[nodiscard]] SwissMapBase(SwissMapBase&& other, const InAllocator& allocator) noexcept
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

    /// @brief Destructor. Destroys all live entries and releases backing storage.
    ~SwissMapBase() noexcept
    {
        reset();
    }

public:
    /// @brief Copy assignment operator.
    SwissMapBase& operator=(const SwissMapBase& other) noexcept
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
        if (other.isEmpty())
        {
            clear();
            return *this;
        }
        if (swissCapacityToGrowth(m_capacity) < other.m_size)
        {
            reset();
            if (!reserve(other.m_size))
            {
                return *this;
            }
        }
        else
        {
            clear();
        }
        for (SizeType i = 0u; i < other.m_capacity; ++i)
        {
            if (isSwissCtrlFull(other.m_ctrl[i]))
            {
                const MutableValueType& entry = other.m_slots[i].mutableValue;
                insertPresizedUnsafe(entry.first, entry.second);
            }
        }
        return *this;
    }

    /// @brief Move assignment operator.
    SwissMapBase& operator=(SwissMapBase&& other) noexcept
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
        if (swissCapacityToGrowth(m_capacity) < other.m_size)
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
    /// @brief Returns a mutable iterator to the first occupied entry, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator begin() noexcept
    {
        if (m_size == 0u)
        {
            return end();
        }
        Iterator it(m_ctrl, m_slots);
        it.skipEmptyOrDeleted();
        return it;
    }

    /// @brief Returns a const iterator to the first occupied entry, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator begin() const noexcept
    {
        if (m_size == 0u)
        {
            return end();
        }
        ConstIterator it(m_ctrl, m_slots);
        it.skipEmptyOrDeleted();
        return it;
    }

    /// @brief Returns a const iterator to the first occupied entry.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cbegin() const noexcept
    {
        return begin();
    }

    /// @brief Returns the past-the-end mutable iterator sentinel.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator end() noexcept
    {
        return Iterator(m_ctrl + m_capacity, m_slots + m_capacity);
    }

    /// @brief Returns the past-the-end const iterator sentinel.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator end() const noexcept
    {
        return ConstIterator(m_ctrl + m_capacity, m_slots + m_capacity);
    }

    /// @brief Returns the past-the-end const iterator sentinel.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cend() const noexcept
    {
        return end();
    }

public:
    /// @brief Returns the number of live key-value pairs stored.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType size() const noexcept
    {
        return m_size;
    }

    /// @brief Checks whether the table contains zero live entries.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isEmpty() const noexcept
    {
        return m_size == 0u;
    }

    /// @brief Returns the total physical slot capacity (`2^k - 1`, or `0` when unallocated).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType capacity() const noexcept
    {
        return m_capacity;
    }

    /// @brief Returns the bucket/slot count (alias for `capacity()`).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType bucketCount() const noexcept
    {
        return m_capacity;
    }

    /// @brief Returns the maximum number of live entries permitted at the current capacity without rehashing.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxElementsBeforeRehash() const noexcept
    {
        return swissCapacityToGrowth(m_capacity);
    }

    /// @brief Returns remaining insertions allowed before triggering a rehash or in-place tombstone drop.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType growthLeft() const noexcept
    {
        return m_growthLeft;
    }

    /// @brief Returns the theoretical maximum entry count addressable by `SizeType`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxSize() const noexcept
    {
        return (gp::NumericLimits<SizeType>::max() / sizeof(SlotType)) / 2u;
    }

    /// @brief Computes current live load factor (`size() / capacity()`).
    [[nodiscard]] GP_FORCEINLINE_HINT gp::Float32 loadFactor() const noexcept
    {
        return m_capacity == 0u ? 0.0f : static_cast<gp::Float32>(m_size) / static_cast<gp::Float32>(m_capacity);
    }

    /// @brief Returns the maximum SwissTable load factor (`0.875f` = `7/8`).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::Float32 maxLoadFactor() const noexcept
    {
        return 0.875f;
    }

    /// @brief Returns the exact allocated byte count (`0` when unallocated).
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType getAllocatedSize() const noexcept
    {
        return m_capacity == 0u ? 0u : computeTotalBytes(m_capacity);
    }

    /// @brief Ensures the table can store at least @p expectedElementCount entries without rehashing.
    /// @param[in] expectedElementCount Minimum number of live entries to accommodate.
    /// @return True if capacity is satisfied, false if allocator allocation failed.
    bool reserve(const SizeType expectedElementCount) noexcept
    {
        if (expectedElementCount <= swissCapacityToGrowth(m_capacity))
        {
            if (expectedElementCount > m_size && (expectedElementCount - m_size) > m_growthLeft && m_capacity > 0u)
            {
                dropDeletesWithoutResize();
            }
            return true;
        }
        const SizeType targetCapacity = swissNormalizeCapacity(expectedElementCount);
        if (targetCapacity == 0u) [[unlikely]]
        {
            return false;
        }
        return rehashToCapacity(targetCapacity);
    }

    /// @brief Rehashes the table to hold at least @p minSlotCapacity physical slots (or reclaims tombstones).
    /// @param[in] minSlotCapacity Minimum requested slot capacity (`0` shrinks to fit current size).
    /// @return True on success, false on overflow or allocation failure.
    bool rehash(const SizeType minSlotCapacity) noexcept
    {
        constexpr SizeType kMaxCapacity = (static_cast<SizeType>(1u) << (sizeof(SizeType) * 8u - 1u)) - 1u;
        if (minSlotCapacity > kMaxCapacity) [[unlikely]]
        {
            return false;
        }

        const SizeType requiredForSize = swissNormalizeCapacity(m_size);
        SizeType targetCapacity = requiredForSize;
        if (minSlotCapacity > targetCapacity)
        {
            targetCapacity = kGroupWidth - 1u;
            while (targetCapacity < minSlotCapacity)
            {
                if (targetCapacity >= kMaxCapacity) [[unlikely]]
                {
                    return false;
                }
                targetCapacity = (targetCapacity * 2u) + 1u;
            }
        }

        if (targetCapacity == 0u)
        {
            reset();
            return true;
        }
        if (targetCapacity == m_capacity)
        {
            dropDeletesWithoutResize();
            return true;
        }
        return rehashToCapacity(targetCapacity);
    }

    /// @brief Compacts backing memory to the smallest power-of-two capacity holding `size()` (frees if empty).
    bool shrinkToFit() noexcept
    {
        if (m_size == 0u)
        {
            reset();
            return true;
        }
        const SizeType minCapacity = swissNormalizeCapacity(m_size);
        if (minCapacity < m_capacity)
        {
            return rehashToCapacity(minCapacity);
        }
        if (m_growthLeft < (swissCapacityToGrowth(m_capacity) - m_size))
        {
            dropDeletesWithoutResize();
        }
        return true;
    }

    /// @brief Destroys all live entries while keeping the backing allocation intact for zero-alloc reuse.
    void clear() noexcept
    {
        if (m_capacity == 0u)
        {
            return;
        }
        destroyAllSlots();
        resetCtrlArray();
        m_size = 0u;
        m_growthLeft = swissCapacityToGrowth(m_capacity);
    }

    /// @brief Destroys all live entries and deallocates the backing buffer back to the empty sentinel.
    void reset() noexcept
    {
        if (m_capacity == 0u)
        {
            return;
        }
        destroyAllSlots();
        m_allocator.deallocate(m_ctrl, computeTotalBytes(m_capacity), kAllocAlignment);
        m_ctrl = swissEmptyGroupCtrl();
        m_slots = nullptr;
        m_size = 0u;
        m_capacity = 0u;
        m_growthLeft = 0u;
    }

    /// @brief Erases the entry at @p pos and returns an iterator to the next live entry.
    Iterator erase(const ConstIterator pos) noexcept
    {
        GP_ASSERT(
            pos.m_ctrl != nullptr && pos.m_ctrl >= m_ctrl && pos.m_ctrl < (m_ctrl + m_capacity) &&
                isSwissCtrlFull(*pos.m_ctrl),
            "SwissTable map erase(iterator) requires a valid dereferenceable iterator belonging to this map."
        );
        const SizeType index = static_cast<SizeType>(pos.m_ctrl - m_ctrl);
        eraseAtSlot(index);
        Iterator next(m_ctrl + index + 1u, m_slots + index + 1u);
        next.skipEmptyOrDeleted();
        return next;
    }

    /// @brief Removes all entries satisfying `predicate(key, value)`.
    template <typename InPredicate>
    SizeType eraseIf(InPredicate&& predicate) noexcept
    {
        SizeType removedCount = 0u;
        for (Iterator it = begin(); it != end();)
        {
            if (predicate(it.key(), it.value()))
            {
                it = erase(it);
                ++removedCount;
            }
            else
            {
                ++it;
            }
        }
        return removedCount;
    }

    /// @brief Invokes @p callback for every live `(const Key&, Value&)` pair.
    template <typename InCallback>
    void forEach(InCallback&& callback) noexcept
    {
        for (Iterator it = begin(); it != end(); ++it)
        {
            callback(it.key(), it.value());
        }
    }

    /// @brief Const `forEach` overload.
    template <typename InCallback>
    void forEach(InCallback&& callback) const noexcept
    {
        for (ConstIterator it = begin(); it != end(); ++it)
        {
            callback(it.key(), it.value());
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

    /// @brief Returns a const reference to the key hasher functor.
    [[nodiscard]] GP_FORCEINLINE_HINT const HashType& getHash() const noexcept
    {
        return m_hash;
    }

    /// @brief Returns a const reference to the key equality comparator.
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

    [[nodiscard]] static constexpr SizeType computeSlotsOffset(const SizeType capacity) noexcept
    {
        const SizeType ctrlBytes = capacity + kGroupWidth;
        const gp::UInt64 aligned = gp::memory::align(
            static_cast<gp::UInt64>(ctrlBytes), static_cast<gp::UInt64>(alignof(SlotType))
        );
        return static_cast<SizeType>(aligned);
    }

    [[nodiscard]] static constexpr SizeType computeTotalBytes(const SizeType capacity) noexcept
    {
        const SizeType slotsOffset = computeSlotsOffset(capacity);
        if (capacity > (gp::NumericLimits<SizeType>::max() - slotsOffset) / sizeof(SlotType)) [[unlikely]]
        {
            return 0u;
        }
        return slotsOffset + (capacity * sizeof(SlotType));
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

    [[nodiscard]] GP_FORCEINLINE_HINT bool isAddressInSlots(const void* const ptr) const noexcept
    {
        if (m_slots == nullptr || m_capacity == 0u)
        {
            return false;
        }
        const gp::UIntPtr addr = reinterpret_cast<gp::UIntPtr>(ptr);
        const gp::UIntPtr start = reinterpret_cast<gp::UIntPtr>(m_slots);
        const gp::UIntPtr finish = reinterpret_cast<gp::UIntPtr>(m_slots + m_capacity);
        return addr >= start && addr < finish;
    }

    template <typename InArg>
    [[nodiscard]] GP_FORCEINLINE_HINT bool isArgumentAliasingSlots(const InArg& arg) const noexcept
    {
        if (isAddressInSlots(&arg))
        {
            return true;
        }
        using DecayedArg = std::remove_cvref_t<InArg>;
        if constexpr (gp::hashing::concepts::IsCharacterSequence<DecayedArg>)
        {
            return isAddressInSlots(arg.data());
        }
        else if constexpr (gp::concepts::IsRawPointer<DecayedArg>)
        {
            return isAddressInSlots(arg);
        }
        return false;
    }

    GP_FORCEINLINE_HINT void setCtrl(const SizeType index, const CtrlType tag) noexcept
    {
        m_ctrl[index] = tag;
        if (index < (kGroupWidth - 1u))
        {
            m_ctrl[index + m_capacity + 1u] = tag;
        }
    }

    void resetCtrlArray() noexcept
    {
        gp::memory::setMemory(m_ctrl, static_cast<int>(kSwissCtrlEmpty), m_capacity + kGroupWidth);
        m_ctrl[m_capacity] = kSwissCtrlSentinel;
    }

    void destroyAllSlots() noexcept
    {
        if constexpr (!gp::concepts::IsTriviallyDestructible<InKeyType> ||
                      !gp::concepts::IsTriviallyDestructible<InValueType>)
        {
            if (m_size == 0u)
            {
                return;
            }
            for (SizeType i = 0u; i < m_capacity; ++i)
            {
                if (isSwissCtrlFull(m_ctrl[i]))
                {
                    gp::memory::destructItem(&m_slots[i].mutableValue);
                }
            }
        }
    }

    static GP_FORCEINLINE_HINT void relocateSlot(SlotType* const dst, SlotType* const src) noexcept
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

    static void swapSlots(SlotType* const a, SlotType* const b) noexcept
    {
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

    template <typename InKeyArg, typename... InValArgs>
    static GP_FORCEINLINE_HINT void constructSlotEntry(
        SlotType* const slot,
        InKeyArg&& key,
        InValArgs&&... valueArgs
    ) noexcept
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

    template <typename InQueryKey>
    [[nodiscard]] SizeType findFirstSlotIndex(const InQueryKey& key, const gp::UInt64 hash) const noexcept
    {
        if (m_size == 0u)
        {
            return kInvalidSlot;
        }
        const CtrlType h2 = swissH2(hash);
        SizeType offset = saltedH1(hash) & m_capacity;
        SizeType step = 0u;

        while (true)
        {
            const GroupType group(m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType candidate = (offset + lane) & m_capacity;
                if (m_equal(m_slots[candidate].mutableValue.first, key)) [[likely]]
                {
                    return candidate;
                }
            }
            if (group.matchEmpty()) [[likely]]
            {
                return kInvalidSlot;
            }
            step += kGroupWidth;
            offset = (offset + step) & m_capacity;
        }
    }

    [[nodiscard]] FindInsertResult findFirstNonFullSlot(const gp::UInt64 hash) const noexcept
    {
        SizeType offset = saltedH1(hash) & m_capacity;
        SizeType step = 0u;
        while (true)
        {
            const GroupType group(m_ctrl + offset);
            const typename GroupType::BitMaskType available = group.matchEmptyOrDeleted();
            if (available) [[likely]]
            {
                return FindInsertResult{ (offset + available.lowestBitSet()) & m_capacity, offset };
            }
            step += kGroupWidth;
            offset = (offset + step) & m_capacity;
        }
    }

    [[nodiscard]] SizeType prepareInsertSlot(const gp::UInt64 hash) noexcept
    {
        if (m_growthLeft == 0u) [[unlikely]]
        {
            if (m_capacity == 0u)
            {
                if (!rehashToCapacity(swissNormalizeCapacity(1u)))
                {
                    return kInvalidSlot;
                }
            }
            else if ((m_size * 2u) < m_capacity)
            {
                dropDeletesWithoutResize();
            }
            else
            {
                const SizeType grownCapacity = (m_capacity * 2u) + 1u;
                if (!rehashToCapacity(grownCapacity))
                {
                    if (m_size < swissCapacityToGrowth(m_capacity))
                    {
                        dropDeletesWithoutResize();
                    }
                    else
                    {
                        return kInvalidSlot;
                    }
                }
            }
        }
        return findFirstNonFullSlot(hash).index;
    }

    GP_FORCEINLINE_HINT void commitInsertSlot(const SizeType index, const gp::UInt64 hash) noexcept
    {
        if (isSwissCtrlEmpty(m_ctrl[index]))
        {
            --m_growthLeft;
        }
        setCtrl(index, swissH2(hash));
        ++m_size;
    }

    void insertPresizedUnsafe(const InKeyType& key, const InValueType& value) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        const SizeType target = findFirstNonFullSlot(hash).index;
        ::new (static_cast<void*>(&m_slots[target].mutableValue)) MutableValueType(key, value);
        commitInsertSlot(target, hash);
    }

    template <typename InKeyArg, typename... InValArgs>
    Iterator emplaceSlotWithAliasingGuard(const gp::UInt64 hash, InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        if (m_growthLeft == 0u) [[unlikely]]
        {
            const bool keyAliases = isArgumentAliasingSlots(key);
            bool anyValueAliases = false;
            ((anyValueAliases = anyValueAliases || isArgumentAliasingSlots(valueArgs)), ...);

            if (keyAliases || anyValueAliases) [[unlikely]]
            {
                InKeyType keyCopy(std::forward<InKeyArg>(key));
                InValueType valueCopy(std::forward<InValArgs>(valueArgs)...);
                const SizeType target = prepareInsertSlot(hash);
                if (target == kInvalidSlot) [[unlikely]]
                {
                    return end();
                }
                ::new (static_cast<void*>(&m_slots[target].mutableValue))
                    MutableValueType(std::move(keyCopy), std::move(valueCopy));
                commitInsertSlot(target, hash);
                return Iterator(m_ctrl + target, m_slots + target);
            }
        }

        const SizeType target = prepareInsertSlot(hash);
        if (target == kInvalidSlot) [[unlikely]]
        {
            return end();
        }
        constructSlotEntry(m_slots + target, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...);
        commitInsertSlot(target, hash);
        return Iterator(m_ctrl + target, m_slots + target);
    }

    bool rehashToCapacity(const SizeType newCapacity) noexcept
    {
        GP_ASSERT(
            newCapacity >= (kGroupWidth - 1u) && ((newCapacity & (newCapacity + 1u)) == 0u),
            "SwissMapBase::rehashToCapacity requires newCapacity == 2^k - 1 >= kGroupWidth - 1."
        );

        const SizeType totalBytes = computeTotalBytes(newCapacity);
        if (totalBytes == 0u) [[unlikely]]
        {
            return false;
        }
        void* const rawBuffer = m_allocator.allocate(totalBytes, kAllocAlignment);
        if (rawBuffer == nullptr) [[unlikely]]
        {
            return false;
        }

        CtrlType* const oldCtrl = m_ctrl;
        SlotType* const oldSlots = m_slots;
        const SizeType oldCapacity = m_capacity;

        m_ctrl = static_cast<CtrlType*>(rawBuffer);
        m_slots = reinterpret_cast<SlotType*>(static_cast<gp::Byte*>(rawBuffer) + computeSlotsOffset(newCapacity));
        m_capacity = newCapacity;
        resetCtrlArray();

        if (oldCapacity > 0u)
        {
            for (SizeType i = 0u; i < oldCapacity; ++i)
            {
                if (isSwissCtrlFull(oldCtrl[i]))
                {
                    const gp::UInt64 hash = hashKey(oldSlots[i].mutableValue.first);
                    const SizeType target = findFirstNonFullSlot(hash).index;
                    setCtrl(target, swissH2(hash));
                    relocateSlot(m_slots + target, oldSlots + i);
                }
            }
            m_allocator.deallocate(oldCtrl, computeTotalBytes(oldCapacity), kAllocAlignment);
        }

        m_growthLeft = swissCapacityToGrowth(m_capacity) - m_size;
        return true;
    }

    void dropDeletesWithoutResize() noexcept
    {
        for (SizeType i = 0u; i <= m_capacity; i += kGroupWidth)
        {
            GroupType(m_ctrl + i).convertSpecialToEmptyAndFullToDeleted(m_ctrl + i);
        }
        m_ctrl[m_capacity] = kSwissCtrlSentinel;
        gp::memory::copyMemory(m_ctrl + m_capacity + 1u, m_ctrl, kGroupWidth - 1u);

        SizeType i = 0u;
        while (i < m_capacity)
        {
            if (m_ctrl[i] != kSwissCtrlDeleted)
            {
                ++i;
                continue;
            }

            const gp::UInt64 hash = hashKey(m_slots[i].mutableValue.first);
            const FindInsertResult target = findFirstNonFullSlot(hash);
            const CtrlType h2 = swissH2(hash);
            const bool sameProbeGroup = ((i - target.groupOffset) & m_capacity) < kGroupWidth;
            if (sameProbeGroup)
            {
                setCtrl(i, h2);
                ++i;
            }
            else if (isSwissCtrlEmpty(m_ctrl[target.index]))
            {
                setCtrl(target.index, h2);
                relocateSlot(m_slots + target.index, m_slots + i);
                setCtrl(i, kSwissCtrlEmpty);
                ++i;
            }
            else
            {
                setCtrl(target.index, h2);
                swapSlots(m_slots + i, m_slots + target.index);
            }
        }
        m_growthLeft = swissCapacityToGrowth(m_capacity) - m_size;
    }

    void eraseAtSlot(const SizeType index) noexcept
    {
        gp::memory::destructItem(&m_slots[index].mutableValue);
        --m_size;

        const SizeType indexBefore = (index - kGroupWidth) & m_capacity;
        const typename GroupType::BitMaskType emptyBefore = GroupType(m_ctrl + indexBefore).matchEmpty();
        const typename GroupType::BitMaskType emptyAfter = GroupType(m_ctrl + index).matchEmpty();

        const bool wasNeverFull =
            emptyBefore && emptyAfter &&
            ((static_cast<SizeType>(emptyBefore.leadingZeros()) +
              static_cast<SizeType>(emptyAfter.trailingZeros())) < kGroupWidth);

        if (wasNeverFull)
        {
            setCtrl(index, kSwissCtrlEmpty);
            ++m_growthLeft;
        }
        else
        {
            setCtrl(index, kSwissCtrlDeleted);
        }
    }

    void stealStorageFrom(SwissMapBase& other) noexcept
    {
        m_ctrl = other.m_ctrl;
        m_slots = other.m_slots;
        m_size = other.m_size;
        m_capacity = other.m_capacity;
        m_growthLeft = other.m_growthLeft;

        other.m_ctrl = swissEmptyGroupCtrl();
        other.m_slots = nullptr;
        other.m_size = 0u;
        other.m_capacity = 0u;
        other.m_growthLeft = 0u;
    }

    void copyFromOther(const SwissMapBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_capacity; ++i)
        {
            if (isSwissCtrlFull(other.m_ctrl[i]))
            {
                const MutableValueType& entry = other.m_slots[i].mutableValue;
                insertPresizedUnsafe(entry.first, entry.second);
            }
        }
    }

    void moveElementsFrom(SwissMapBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_capacity; ++i)
        {
            if (isSwissCtrlFull(other.m_ctrl[i]))
            {
                MutableValueType& entry = other.m_slots[i].mutableValue;
                const gp::UInt64 hash = hashKey(entry.first);
                const SizeType target = findFirstNonFullSlot(hash).index;
                ::new (static_cast<void*>(&m_slots[target].mutableValue))
                    MutableValueType(std::move(entry.first), std::move(entry.second));
                commitInsertSlot(target, hash);
            }
        }
    }

    void swapBase(SwissMapBase& other) noexcept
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
                swapValues(m_ctrl, other.m_ctrl);
                swapValues(m_slots, other.m_slots);
                swapValues(m_size, other.m_size);
                swapValues(m_capacity, other.m_capacity);
                swapValues(m_growthLeft, other.m_growthLeft);
                return;
            }
        }
        SwissMapBase temp(std::move(*this));
        *this = std::move(other);
        other = std::move(temp);
    }

protected:
    CtrlType* m_ctrl{ swissEmptyGroupCtrl() };
    SlotType* m_slots{ nullptr };
    SizeType m_size{ 0u };
    SizeType m_capacity{ 0u };
    SizeType m_growthLeft{ 0u };
    GP_NO_UNIQUE_ADDRESS InHash m_hash{};
    GP_NO_UNIQUE_ADDRESS InEqual m_equal{};
    GP_NO_UNIQUE_ADDRESS InAllocator m_allocator{};
};

}   // namespace gp::container::detail
