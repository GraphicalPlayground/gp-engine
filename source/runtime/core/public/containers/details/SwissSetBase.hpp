// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"   // IWYU pragma: keep
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissGroup.hpp"
#include "containers/sets/SetTypes.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "memory/allocators/AllocatorConcepts.hpp"
#include "memory/Memory.hpp"
#include "memory/MemoryBase.hpp"
#include "memory/utils/MemoryOps.hpp"
#include "templates/NumericLimits.hpp"
#include <iterator>
#include <new>   // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp::container::detail
{

/// @brief Dual-view flat set slot allowing zero-copy key moves on rehash while exposing immutable keys to callers.
/// @details Occupies exact `sizeof(InKeyType)` bytes with zero dummy-value padding. Slot object lifetime is governed
///          exclusively by the paired SwissTable control byte (`isSwissCtrlFull(ctrl[i])`).
/// @tparam InKeyType Unqualified set key type.
template <typename InKeyType>
union SwissSetSlot
{
    const InKeyType value;
    InKeyType mutableValue;

    /// @brief Uninitialized trivial union constructor; slot lifetime is tracked by control bytes.
    SwissSetSlot() noexcept
    {}

    /// @brief Trivial union destructor; live entries are destroyed explicitly before deallocation.
    ~SwissSetSlot() noexcept
    {}
};

/// @brief Forward iterator traversing live occupied slots inside a flat SwissTable set.
/// @details Always yields `const InKeyType&` so callers cannot mutate a key's hash identity in place.
/// @tparam InKeyType Unqualified set key type.
template <typename InKeyType>
class SwissSetIterator
{
    template <typename InK, typename InH, typename InE, typename InA, bool InAllowDup>
    friend class SwissSetBase;

    template <typename InK, typename InH, typename InE, typename InA>
    friend class gp::Set;

    template <typename InK, typename InH, typename InE, typename InA>
    friend class gp::MultiSet;

public:
    using SlotType = SwissSetSlot<InKeyType>;

    using iterator_category = std::forward_iterator_tag;
    using iterator_concept = std::forward_iterator_tag;
    using value_type = InKeyType;
    using difference_type = gp::ISize;
    using pointer = const InKeyType*;
    using reference = const InKeyType&;

public:
    /// @brief Constructs an unassociated null iterator.
    [[nodiscard]] constexpr SwissSetIterator() noexcept = default;

public:
    /// @brief Dereferences the current immutable element.
    /// @return Const reference to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator*() const noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl), "Cannot dereference end or invalid SwissTable set iterator."
        );
        return m_slot->value;
    }

    /// @brief Returns a pointer to the current immutable element.
    /// @return Const pointer to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT pointer operator->() const noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl), "Cannot dereference end or invalid SwissTable set iterator."
        );
        return &m_slot->value;
    }

    /// @brief Returns an immutable reference to the current element (engine-style convenience accessor).
    /// @return Const reference to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& key() const noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl),
            "Cannot read key() from end or invalid SwissTable set iterator."
        );
        return m_slot->value;
    }

    /// @brief Returns an immutable reference to the current element (alias for `key()`).
    /// @return Const reference to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& value() const noexcept
    {
        return key();
    }

    /// @brief Advances the iterator to the next occupied slot (or `end()`).
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT SwissSetIterator& operator++() noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl), "Cannot increment end or invalid SwissTable set iterator."
        );
        ++m_ctrl;
        ++m_slot;
        skipEmptyOrDeleted();
        return *this;
    }

    /// @brief Post-increments the iterator, returning its prior position.
    /// @return Copy of the iterator prior to advancing.
    GP_FORCEINLINE_HINT SwissSetIterator operator++(int) noexcept
    {
        const SwissSetIterator copy(*this);
        ++(*this);
        return copy;
    }

    /// @brief Compares two iterators for positional equality.
    /// @param[in] other Iterator to compare against.
    /// @return True if both iterators point to the same control slot.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool operator==(const SwissSetIterator& other) const noexcept
    {
        return m_ctrl == other.m_ctrl;
    }

    /// @brief Compares two iterators for positional inequality.
    /// @param[in] other Iterator to compare against.
    /// @return True if the iterators point to different control slots.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool operator!=(const SwissSetIterator& other) const noexcept
    {
        return m_ctrl != other.m_ctrl;
    }

private:
    /// @brief Internal constructor binding a control pointer and matching slot pointer.
    /// @param[in] ctrl Pointer into the control byte array.
    /// @param[in] slot Pointer into the flat slot array.
    [[nodiscard]] constexpr SwissSetIterator(const SwissCtrl* const ctrl, SlotType* const slot) noexcept
        : m_ctrl(ctrl)
        , m_slot(slot)
    {}

    /// @brief Skips leading `Empty` and `Deleted` slots in SIMD group strides until hitting `Full` or `Sentinel`.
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

/// @brief Shared single-allocation SIMD SwissTable storage engine backing `gp::Set` and `gp::MultiSet` (ADR-0062).
/// @details Allocates one contiguous block `[ctrl | sentinel | mirror | pad | slots]` where each slot is exact
///          `sizeof(InKeyType)`. Uses SIMD 7-bit H2 tag matching, triangular probing, an 87.5% max load factor,
///          zero-allocation empty construction via `kSwissEmptyGroup`, and in-place tombstone reclamation.
/// @tparam InKeyType Unqualified set key type.
/// @tparam InHash Hasher functor satisfying `gp::container::IsMapHasher<InHash, InKeyType>`.
/// @tparam InEqual Equality comparator satisfying `gp::container::IsMapKeyEqual<InEqual, InKeyType>`.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
/// @tparam InAllowDuplicates False for `gp::Set`, true for `gp::MultiSet`.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator, bool InAllowDuplicates>
class SwissSetBase
{
    static_assert(!gp::concepts::IsConst<InKeyType>, "SwissTable set key type InKeyType cannot be const.");
    static_assert(!gp::concepts::IsReference<InKeyType>, "SwissTable set key type InKeyType cannot be a reference.");
    static_assert(
        gp::container::IsMapHasher<InHash, InKeyType>,
        "SwissTable set requires InHash(const InKeyType&) to return an integral digest."
    );
    static_assert(
        gp::container::IsMapKeyEqual<InEqual, InKeyType>,
        "SwissTable set requires InEqual(const InKeyType&, const InKeyType&) to return a boolean."
    );
    static_assert(
        gp::concepts::IsAllocator<InAllocator>,
        "SwissTable set requires InAllocator to satisfy gp::concepts::IsAllocator."
    );

protected:
    using CtrlType = SwissCtrl;
    using GroupType = SwissGroup;
    using SlotType = SwissSetSlot<InKeyType>;

    static_assert(
        sizeof(SlotType) == sizeof(InKeyType) && alignof(SlotType) == alignof(InKeyType),
        "SwissSetSlot<T> must match sizeof(T) and alignof(T) exactly with zero padding."
    );

    /// @brief Result of probing for the first available (`Empty` or `Deleted`) slot.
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
    using Iterator = SwissSetIterator<InKeyType>;
    using ConstIterator = SwissSetIterator<InKeyType>;

    static constexpr SizeType kGroupWidth = GroupType::kWidth;
    static constexpr gp::UInt32 kAllocAlignment = static_cast<gp::UInt32>(
        (alignof(SlotType) > kGroupWidth ? alignof(SlotType) : kGroupWidth) > gp::memory::kMinimumAlignment
            ? (alignof(SlotType) > kGroupWidth ? alignof(SlotType) : kGroupWidth)
            : gp::memory::kMinimumAlignment
    );
    static constexpr bool kIsSlotRelocatable = gp::concepts::IsRelocatable<InKeyType>;

public:
    /// @brief Default constructor. Initializes an empty table pointing at `kSwissEmptyGroup` with zero allocations.
    [[nodiscard]] SwissSetBase() noexcept = default;

    /// @brief Constructs an empty set bound to a copy of @p allocator.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] explicit SwissSetBase(const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty set by moving @p allocator.
    /// @param[in,out] allocator Allocator instance to move from.
    [[nodiscard]] explicit SwissSetBase(InAllocator&& allocator) noexcept
        requires gp::concepts::IsMoveConstructible<InAllocator>
        : m_allocator(std::move(allocator))
    {}

    /// @brief Constructs an empty set pre-reserved for @p initialElementCount entries.
    /// @param[in] initialElementCount Minimum element count to reserve without rehashing.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] explicit SwissSetBase(
        const SizeType initialElementCount, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : m_hash(hash)
        , m_equal(equal)
    {
        if (initialElementCount > 0u)
        {
            (void)reserve(initialElementCount);
        }
    }

    /// @brief Constructs an empty set with reserved capacity and an explicit allocator.
    /// @param[in] initialElementCount Minimum element count to reserve.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] SwissSetBase(
        const SizeType initialElementCount, const InHash& hash, const InEqual& equal, const InAllocator& allocator
    ) noexcept requires gp::concepts::IsCopyConstructible<InAllocator>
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
    /// @param[in] other Source set to copy from.
    [[nodiscard]] SwissSetBase(const SwissSetBase& other) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(initCopyAllocator(other.m_allocator))
    {
        copyFromOther(other);
    }

    /// @brief Allocator-extended copy constructor.
    /// @param[in] other Source set to copy from.
    /// @param[in] allocator Explicit allocator instance for the new set.
    [[nodiscard]] SwissSetBase(const SwissSetBase& other, const InAllocator& allocator) noexcept
        requires(gp::concepts::IsCopyConstructible<InKeyType> && gp::concepts::IsCopyConstructible<InAllocator>)
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(allocator)
    {
        copyFromOther(other);
    }

    /// @brief Move constructor. Steals backing storage in O(1) when allocators are movable and equal.
    /// @param[in,out] other Source set to move from.
    [[nodiscard]] SwissSetBase(SwissSetBase&& other) noexcept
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
    /// @param[in,out] other Source set to move from.
    /// @param[in] allocator Explicit allocator instance for the new set.
    [[nodiscard]] SwissSetBase(SwissSetBase&& other, const InAllocator& allocator) noexcept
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
    ~SwissSetBase() noexcept
    {
        reset();
    }

public:
    /// @brief Copy assignment operator.
    /// @param[in] other Source set to copy from.
    /// @return Reference to `*this`.
    SwissSetBase& operator=(const SwissSetBase& other) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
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
                insertPresizedUnsafe(other.m_slots[i].mutableValue);
            }
        }
        return *this;
    }

    /// @brief Move assignment operator.
    /// @param[in,out] other Source set to move from.
    /// @return Reference to `*this`.
    SwissSetBase& operator=(SwissSetBase&& other) noexcept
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
    /// @brief Returns an iterator to the first occupied element, or `end()`.
    /// @return Iterator to the first occupied slot or `end()`.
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

    /// @brief Returns a const iterator to the first occupied element, or `end()`.
    /// @return Const iterator to the first occupied slot or `end()`.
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

    /// @brief Returns a const iterator to the first occupied element, or `end()`.
    /// @return Const iterator to the first occupied slot or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cbegin() const noexcept
    {
        return begin();
    }

    /// @brief Returns the past-the-end iterator sentinel.
    /// @return End iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator end() noexcept
    {
        return Iterator(m_ctrl + m_capacity, m_slots + m_capacity);
    }

    /// @brief Returns the past-the-end const iterator sentinel.
    /// @return End const iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator end() const noexcept
    {
        return ConstIterator(m_ctrl + m_capacity, m_slots + m_capacity);
    }

    /// @brief Returns the past-the-end const iterator sentinel.
    /// @return End const iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cend() const noexcept
    {
        return end();
    }

public:
    /// @brief Returns the number of live elements stored.
    /// @return Live element count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType size() const noexcept
    {
        return m_size;
    }

    /// @brief Checks whether the set contains zero live elements.
    /// @return True if empty, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isEmpty() const noexcept
    {
        return m_size == 0u;
    }

    /// @brief Returns the total physical slot capacity (`2^k - 1`, or `0` when unallocated).
    /// @return Slot capacity.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType capacity() const noexcept
    {
        return m_capacity;
    }

    /// @brief Returns the bucket/slot count (alias for `capacity()`).
    /// @return Slot capacity.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType bucketCount() const noexcept
    {
        return m_capacity;
    }

    /// @brief Returns the maximum number of live elements permitted at the current capacity without rehashing.
    /// @return Maximum live entries before growth.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxElementsBeforeRehash() const noexcept
    {
        return swissCapacityToGrowth(m_capacity);
    }

    /// @brief Returns remaining insertions allowed before triggering a rehash or in-place tombstone reclamation.
    /// @return Remaining insertion headroom.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType growthLeft() const noexcept
    {
        return m_growthLeft;
    }

    /// @brief Returns the theoretical maximum element count addressable by `SizeType`.
    /// @return Upper bound on element count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxSize() const noexcept
    {
        return (gp::NumericLimits<SizeType>::max() / sizeof(SlotType)) / 2u;
    }

    /// @brief Computes the current live load factor (`size() / capacity()`).
    /// @return Load factor in `[0.0f, 0.875f]`, or `0.0f` when unallocated.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::Float32 loadFactor() const noexcept
    {
        return m_capacity == 0u ? 0.0f : static_cast<gp::Float32>(m_size) / static_cast<gp::Float32>(m_capacity);
    }

    /// @brief Returns the maximum SwissTable load factor (`0.875f` = `7/8`).
    /// @return `0.875f`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::Float32 maxLoadFactor() const noexcept
    {
        return 0.875f;
    }

    /// @brief Returns the exact allocated byte count (`0` when unallocated).
    /// @return Total allocated bytes from `InAllocator`.
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType getAllocatedSize() const noexcept
    {
        return m_capacity == 0u ? 0u : computeTotalBytes(m_capacity);
    }

    /// @brief Ensures the table can store at least @p expectedElementCount elements without rehashing.
    /// @param[in] expectedElementCount Minimum number of live elements to accommodate.
    /// @return True if capacity is satisfied, false if allocator allocation failed or overflowed.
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
    /// @return True on success, false if reallocation failed.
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

    /// @brief Destroys all live elements while keeping the backing allocation intact for zero-alloc reuse.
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

    /// @brief Destroys all live elements and deallocates the backing buffer back to the empty sentinel.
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

    /// @brief Erases the element at @p pos and returns an iterator to the next live element.
    /// @param[in] pos Valid dereferenceable iterator belonging to this set.
    /// @return Iterator pointing to the next live element, or `end()`.
    Iterator erase(const ConstIterator pos) noexcept
    {
        GP_ASSERT(
            pos.m_ctrl != nullptr && pos.m_ctrl >= m_ctrl && pos.m_ctrl < (m_ctrl + m_capacity) &&
                isSwissCtrlFull(*pos.m_ctrl),
            "SwissTable set erase(iterator) requires a valid dereferenceable iterator belonging to this set."
        );
        const SizeType index = static_cast<SizeType>(pos.m_ctrl - m_ctrl);
        eraseAtSlot(index);
        Iterator next(m_ctrl + index + 1u, m_slots + index + 1u);
        next.skipEmptyOrDeleted();
        return next;
    }

    /// @brief Removes all elements satisfying `predicate(element)`.
    /// @tparam InPredicate Unary predicate invocable with `const InKeyType&`.
    /// @param[in] predicate Removal predicate.
    /// @return Number of elements removed.
    template <typename InPredicate>
    SizeType eraseIf(InPredicate&& predicate) noexcept
    {
        SizeType removedCount = 0u;
        for (Iterator it = begin(); it != end();)
        {
            if (predicate(*it))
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

    /// @brief Invokes @p callback for every live element in the set.
    /// @tparam InCallback Unary functor invocable with `const InKeyType&`.
    /// @param[in] callback Visitor callback.
    template <typename InCallback>
    void forEach(InCallback&& callback) const noexcept
    {
        for (ConstIterator it = begin(); it != end(); ++it)
        {
            callback(*it);
        }
    }

    /// @brief Returns a mutable reference to the bound allocator.
    /// @return Reference to the allocator.
    [[nodiscard]] GP_FORCEINLINE_HINT AllocatorType& getAllocator() noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the bound allocator.
    /// @return Const reference to the allocator.
    [[nodiscard]] GP_FORCEINLINE_HINT const AllocatorType& getAllocator() const noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the key hasher functor.
    /// @return Const reference to the hasher.
    [[nodiscard]] GP_FORCEINLINE_HINT const HashType& getHash() const noexcept
    {
        return m_hash;
    }

    /// @brief Returns a const reference to the key equality comparator.
    /// @return Const reference to the equality comparator.
    [[nodiscard]] GP_FORCEINLINE_HINT const EqualType& getEqual() const noexcept
    {
        return m_equal;
    }

protected:
    static constexpr SizeType kInvalidSlot = static_cast<SizeType>(-1);

    /// @brief Copies @p source allocator when copy-constructible, or default-constructs otherwise.
    /// @param[in] source Source allocator.
    /// @return Initialized allocator for the copy.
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

    /// @brief Moves @p source allocator when move-constructible, or default-constructs otherwise.
    /// @param[in,out] source Source allocator.
    /// @return Initialized allocator for the moved-to container.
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

    /// @brief Computes the byte offset from `m_ctrl` to `m_slots` aligned for `SlotType`.
    /// @param[in] capacity Slot capacity (`2^k - 1`).
    /// @return Aligned byte offset of `m_slots`.
    [[nodiscard]] static constexpr SizeType computeSlotsOffset(const SizeType capacity) noexcept
    {
        const SizeType ctrlBytes = capacity + kGroupWidth;
        const gp::UInt64 aligned =
            gp::memory::align(static_cast<gp::UInt64>(ctrlBytes), static_cast<gp::UInt64>(alignof(SlotType)));
        return static_cast<SizeType>(aligned);
    }

    /// @brief Computes total contiguous allocation size in bytes for @p capacity, or `0` on overflow.
    /// @param[in] capacity Slot capacity (`2^k - 1`).
    /// @return Total byte size, or `0` if arithmetic overflows.
    [[nodiscard]] static constexpr SizeType computeTotalBytes(const SizeType capacity) noexcept
    {
        const SizeType slotsOffset = computeSlotsOffset(capacity);
        if (capacity > (gp::NumericLimits<SizeType>::max() - slotsOffset) / sizeof(SlotType)) [[unlikely]]
        {
            return 0u;
        }
        return slotsOffset + (capacity * sizeof(SlotType));
    }

    /// @brief Hashes @p key using `m_hash` and casts to 64-bit unsigned digest.
    /// @tparam InQueryKey Homogeneous or heterogeneous key type.
    /// @param[in] key Key to hash.
    /// @return 64-bit hash value.
    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT gp::UInt64 hashKey(const InQueryKey& key) const noexcept
    {
        return static_cast<gp::UInt64>(m_hash(key));
    }

    /// @brief Mixes `m_ctrl` address entropy into H1 so distinct tables do not suffer correlated collisions.
    /// @param[in] hash Full 64-bit key hash.
    /// @return Salted H1 starting index.
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType saltedH1(const gp::UInt64 hash) const noexcept
    {
        const SizeType salt = static_cast<SizeType>(reinterpret_cast<gp::UIntPtr>(m_ctrl) >> 12u);
        return swissH1(hash) ^ salt;
    }

    /// @brief Checks whether raw address @p ptr lies within the currently allocated `m_slots` array.
    /// @param[in] ptr Candidate pointer.
    /// @return True if @p ptr aliases this table's slot storage.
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

    /// @brief Checks whether argument @p arg (or its character-sequence/pointer payload) aliases `m_slots`.
    /// @tparam InArg Candidate insertion argument type.
    /// @param[in] arg Argument to check.
    /// @return True if @p arg aliases internal slot memory.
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

    /// @brief Writes control byte @p tag at @p index and mirrors it into the trailing wrap-around window.
    /// @param[in] index Slot index in `[0, m_capacity - 1]`.
    /// @param[in] tag Control byte value.
    GP_FORCEINLINE_HINT void setCtrl(const SizeType index, const CtrlType tag) noexcept
    {
        m_ctrl[index] = tag;
        if (index < (kGroupWidth - 1u))
        {
            m_ctrl[index + m_capacity + 1u] = tag;
        }
    }

    /// @brief Resets all control bytes to `kSwissCtrlEmpty` and places `kSwissCtrlSentinel` at `m_ctrl[m_capacity]`.
    void resetCtrlArray() noexcept
    {
        gp::memory::setMemory(m_ctrl, static_cast<int>(kSwissCtrlEmpty), m_capacity + kGroupWidth);
        m_ctrl[m_capacity] = kSwissCtrlSentinel;
    }

    /// @brief Explicitly destroys every occupied slot when `InKeyType` is non-trivially destructible.
    void destroyAllSlots() noexcept
    {
        if constexpr (!gp::concepts::IsTriviallyDestructible<InKeyType>)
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

    /// @brief Relocates a live element from @p src to uninitialized @p dst using `IsRelocatable` fast-path.
    /// @param[out] dst Uninitialized destination slot.
    /// @param[in,out] src Occupied source slot (left uninitialized after relocation).
    static GP_FORCEINLINE_HINT void relocateSlot(SlotType* const dst, SlotType* const src) noexcept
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

    /// @brief Swaps two live slots during in-place tombstone reclamation without requiring move-assignment.
    /// @param[in,out] a First occupied slot.
    /// @param[in,out] b Second occupied slot.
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
            ::new (static_cast<void*>(&temp.mutableValue)) InKeyType(std::move(a->mutableValue));
            gp::memory::destructItem(&a->mutableValue);
            ::new (static_cast<void*>(&a->mutableValue)) InKeyType(std::move(b->mutableValue));
            gp::memory::destructItem(&b->mutableValue);
            ::new (static_cast<void*>(&b->mutableValue)) InKeyType(std::move(temp.mutableValue));
            gp::memory::destructItem(&temp.mutableValue);
        }
    }

    /// @brief Finds the slot index of the first element matching @p key with @p hash, or `kInvalidSlot`.
    /// @tparam InQueryKey Homogeneous or heterogeneous lookup key type.
    /// @param[in] key Key to locate.
    /// @param[in] hash Precomputed 64-bit hash of @p key.
    /// @return Slot index in `[0, m_capacity - 1]`, or `kInvalidSlot` if absent.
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
                if (m_equal(m_slots[candidate].mutableValue, key)) [[likely]]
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

    /// @brief Probes triangularly for the first `Empty` or `Deleted` slot along @p hash's probe sequence.
    /// @param[in] hash 64-bit key hash.
    /// @return Slot index and starting offset of the group containing it.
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

    /// @brief Ensures headroom for one insertion (growing or reclaiming tombstones as needed) and returns target slot.
    /// @param[in] hash 64-bit hash of the key being inserted.
    /// @return Target slot index, or `kInvalidSlot` if allocation failed.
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

    /// @brief Marks @p index occupied with `swissH2(hash)` and updates `m_size` and `m_growthLeft`.
    /// @param[in] index Target slot index.
    /// @param[in] hash 64-bit hash of the inserted element.
    GP_FORCEINLINE_HINT void commitInsertSlot(const SizeType index, const gp::UInt64 hash) noexcept
    {
        if (isSwissCtrlEmpty(m_ctrl[index]))
        {
            --m_growthLeft;
        }
        setCtrl(index, swissH2(hash));
        ++m_size;
    }

    /// @brief Fast-path copy insertion into a pre-sized table guaranteed to have headroom.
    /// @param[in] key Element to copy-insert.
    void insertPresizedUnsafe(const InKeyType& key) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        const SizeType target = findFirstNonFullSlot(hash).index;
        ::new (static_cast<void*>(&m_slots[target].mutableValue)) InKeyType(key);
        commitInsertSlot(target, hash);
    }

    /// @brief Inserts an element constructed from @p keyArg with self-aliasing protection before potential rehash.
    /// @tparam InKeyArg Argument type constructible into `InKeyType`.
    /// @param[in] hash Precomputed 64-bit hash.
    /// @param[in] keyArg Source element or transparent key argument.
    /// @return Iterator to the inserted slot, or `end()` if allocation failed.
    template <typename InKeyArg>
    Iterator emplaceSlotWithAliasingGuard(const gp::UInt64 hash, InKeyArg&& keyArg) noexcept
    {
        if (m_growthLeft == 0u) [[unlikely]]
        {
            if (isArgumentAliasingSlots(keyArg)) [[unlikely]]
            {
                InKeyType keyCopy(std::forward<InKeyArg>(keyArg));
                const SizeType target = prepareInsertSlot(hash);
                if (target == kInvalidSlot) [[unlikely]]
                {
                    return end();
                }
                ::new (static_cast<void*>(&m_slots[target].mutableValue)) InKeyType(std::move(keyCopy));
                commitInsertSlot(target, hash);
                return Iterator(m_ctrl + target, m_slots + target);
            }
        }

        const SizeType target = prepareInsertSlot(hash);
        if (target == kInvalidSlot) [[unlikely]]
        {
            return end();
        }
        ::new (static_cast<void*>(&m_slots[target].mutableValue)) InKeyType(std::forward<InKeyArg>(keyArg));
        commitInsertSlot(target, hash);
        return Iterator(m_ctrl + target, m_slots + target);
    }

    /// @brief Allocates a new single-block buffer of @p newCapacity slots and relocates all live elements.
    /// @param[in] newCapacity Power-of-two minus one (`2^k - 1 >= kGroupWidth - 1`).
    /// @return True on success, false on overflow or allocation failure.
    bool rehashToCapacity(const SizeType newCapacity) noexcept
    {
        GP_ASSERT(
            newCapacity >= (kGroupWidth - 1u) && ((newCapacity & (newCapacity + 1u)) == 0u),
            "SwissSetBase::rehashToCapacity requires newCapacity == 2^k - 1 >= kGroupWidth - 1."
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
                    const gp::UInt64 hash = hashKey(oldSlots[i].mutableValue);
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

    /// @brief Reclaims all tombstones in-place without allocating memory by re-homing displaced elements.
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

            const gp::UInt64 hash = hashKey(m_slots[i].mutableValue);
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

    /// @brief Destroys slot @p index and converts its control byte to `Empty` (if never part of a full window) or
    ///        `Deleted`.
    /// @param[in] index Occupied slot index.
    void eraseAtSlot(const SizeType index) noexcept
    {
        gp::memory::destructItem(&m_slots[index].mutableValue);
        --m_size;

        const SizeType indexBefore = (index - kGroupWidth) & m_capacity;
        const typename GroupType::BitMaskType emptyBefore = GroupType(m_ctrl + indexBefore).matchEmpty();
        const typename GroupType::BitMaskType emptyAfter = GroupType(m_ctrl + index).matchEmpty();

        const bool wasNeverFull = emptyBefore && emptyAfter &&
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

    /// @brief Transfers raw table ownership from @p other in O(1) and resets @p other to the empty sentinel.
    /// @param[in,out] other Source set to steal from.
    void stealStorageFrom(SwissSetBase& other) noexcept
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

    /// @brief Reserves capacity and copies all live elements from @p other.
    /// @param[in] other Source set.
    void copyFromOther(const SwissSetBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_capacity; ++i)
        {
            if (isSwissCtrlFull(other.m_ctrl[i]))
            {
                insertPresizedUnsafe(other.m_slots[i].mutableValue);
            }
        }
    }

    /// @brief Reserves capacity and move-constructs all live elements from @p other.
    /// @param[in,out] other Source set.
    void moveElementsFrom(SwissSetBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_capacity; ++i)
        {
            if (isSwissCtrlFull(other.m_ctrl[i]))
            {
                InKeyType& element = other.m_slots[i].mutableValue;
                const gp::UInt64 hash = hashKey(element);
                const SizeType target = findFirstNonFullSlot(hash).index;
                ::new (static_cast<void*>(&m_slots[target].mutableValue)) InKeyType(std::move(element));
                commitInsertSlot(target, hash);
            }
        }
    }

    /// @brief Exchanges storage and functors with @p other, falling back to element moves for unequal allocators.
    /// @param[in,out] other Peer set to swap with.
    void swapBase(SwissSetBase& other) noexcept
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
        SwissSetBase temp(std::move(*this));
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
