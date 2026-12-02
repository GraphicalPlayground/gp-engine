// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/BitWordOps.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/sets/SetTypes.hpp"
#include "CoreMinimal.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "maths/base/Bitwise.hpp"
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

/// @brief Contiguous sparse slot holding either a live key or an intrusive free-list index, plus bucket chain link.
/// @tparam InKeyType Unqualified set key type.
template <typename InKeyType>
struct SparseSetSlot
{
    /// @brief Storage union reusing vacant slot space for the intrusive O(1) free list.
    union Storage
    {
        const InKeyType value;
        InKeyType mutableValue;
        gp::UInt32 nextFreeSlot;

        Storage() noexcept
        {}

        ~Storage() noexcept
        {}
    };

    Storage storage;
    gp::UInt32 nextInBucket{ kInvalidSetSlotIndex };
};

/// @brief Word-accelerated forward iterator skipping sparse holes at 64 slots per cycle via `BitWord` occupancy masks.
/// @details Always yields `const InKeyType&` and exposes the stable `SetSlotId` handle via `id()`.
/// @tparam InKeyType Unqualified set key type.
template <typename InKeyType>
class SparseSetIterator
{
    template <typename InK, typename InH, typename InE, typename InA, bool InAllowDup>
    friend class SparseSetBase;

    template <typename InK, typename InH, typename InE, typename InA>
    friend class gp::SparseSet;

    template <typename InK, typename InH, typename InE, typename InA>
    friend class gp::SparseMultiSet;

public:
    using SlotType = SparseSetSlot<InKeyType>;

    using iterator_category = std::forward_iterator_tag;
    using iterator_concept = std::forward_iterator_tag;
    using value_type = InKeyType;
    using difference_type = gp::ISize;
    using pointer = const InKeyType*;
    using reference = const InKeyType&;

public:
    /// @brief Constructs an unassociated end-like iterator.
    [[nodiscard]] constexpr SparseSetIterator() noexcept = default;

public:
    /// @brief Dereferences the current occupied element.
    /// @return Const reference to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator*() const noexcept
    {
        GP_ASSERT(
            m_slots != nullptr && m_index < m_highWaterMark && testBit(m_occupancy, m_index),
            "Cannot dereference end or invalid gp::SparseSet iterator."
        );
        return m_slots[m_index].storage.value;
    }

    /// @brief Returns a pointer to the current occupied element.
    /// @return Const pointer to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT pointer operator->() const noexcept
    {
        GP_ASSERT(
            m_slots != nullptr && m_index < m_highWaterMark && testBit(m_occupancy, m_index),
            "Cannot dereference end or invalid gp::SparseSet iterator."
        );
        return &m_slots[m_index].storage.value;
    }

    /// @brief Returns the stable `SetSlotId` handle for the current element (`SetSlotId::invalid()` at `end()`).
    /// @return Stable slot handle.
    [[nodiscard]] GP_FORCEINLINE_HINT SetSlotId id() const noexcept
    {
        return m_index < m_highWaterMark ? SetSlotId(m_index) : SetSlotId::invalid();
    }

    /// @brief Returns an immutable reference to the current element.
    /// @return Const reference to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& key() const noexcept
    {
        return operator*();
    }

    /// @brief Returns an immutable reference to the current element (alias for `key()`).
    /// @return Const reference to the current element.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& value() const noexcept
    {
        return operator*();
    }

    /// @brief Advances to the next occupied slot using 64-bit word scans.
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT SparseSetIterator& operator++() noexcept
    {
        GP_ASSERT(m_index < m_highWaterMark, "Cannot increment end gp::SparseSet iterator.");
        ++m_index;
        advanceToNextLive();
        return *this;
    }

    /// @brief Post-increments the iterator.
    /// @return Copy prior to advancing.
    GP_FORCEINLINE_HINT SparseSetIterator operator++(int) noexcept
    {
        const SparseSetIterator copy(*this);
        ++(*this);
        return copy;
    }

    /// @brief Compares two iterators for positional equality.
    /// @param[in] other Peer iterator.
    /// @return True if both refer to the same slot in the same table.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool operator==(const SparseSetIterator& other) const noexcept
    {
        return m_slots == other.m_slots && m_index == other.m_index;
    }

    /// @brief Compares two iterators for positional inequality.
    /// @param[in] other Peer iterator.
    /// @return True if iterators differ.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool operator!=(const SparseSetIterator& other) const noexcept
    {
        return !(*this == other);
    }

private:
    [[nodiscard]] constexpr SparseSetIterator(
        SlotType* const slots, const BitWord* const occupancy, const gp::UInt32 highWaterMark, const gp::UInt32 index
    ) noexcept
        : m_slots(slots)
        , m_occupancy(occupancy)
        , m_highWaterMark(highWaterMark)
        , m_index(index)
    {}

    void advanceToNextLive() noexcept
    {
        if (m_index >= m_highWaterMark || m_occupancy == nullptr)
        {
            m_index = m_highWaterMark;
            return;
        }

        gp::USize wordIdx = static_cast<gp::USize>(m_index) / kBitsPerWord;
        const gp::UInt32 bitOff = static_cast<gp::UInt32>(static_cast<gp::USize>(m_index) % kBitsPerWord);
        const gp::USize maxWords = (static_cast<gp::USize>(m_highWaterMark) + kBitsPerWord - 1u) / kBitsPerWord;

        BitWord word = m_occupancy[wordIdx] & (~static_cast<BitWord>(0u) << bitOff);
        while (word == 0u)
        {
            ++wordIdx;
            if (wordIdx >= maxWords)
            {
                m_index = m_highWaterMark;
                return;
            }
            word = m_occupancy[wordIdx];
        }

        const gp::USize found = (wordIdx * kBitsPerWord) + static_cast<gp::USize>(gp::math::countTrailingZeros(word));
        m_index = found < static_cast<gp::USize>(m_highWaterMark) ? static_cast<gp::UInt32>(found) : m_highWaterMark;
    }

private:
    SlotType* m_slots{ nullptr };
    const BitWord* m_occupancy{ nullptr };
    gp::UInt32 m_highWaterMark{ 0u };
    gp::UInt32 m_index{ 0u };
};

/// @brief Shared key-only sparse-slot + occupancy-bitmask + bucket-chaining engine backing `SparseSet` and
///        `SparseMultiSet` (ADR-0062).
/// @tparam InKeyType Unqualified set key type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
/// @tparam InAllowDuplicates False for `gp::SparseSet`, true for `gp::SparseMultiSet`.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator, bool InAllowDuplicates>
class SparseSetBase
{
    static_assert(!gp::concepts::IsConst<InKeyType>, "SparseSet key type cannot be const.");
    static_assert(!gp::concepts::IsReference<InKeyType>, "SparseSet key type cannot be a reference.");
    static_assert(gp::container::IsMapHasher<InHash, InKeyType>, "SparseSet requires valid InHash.");
    static_assert(gp::container::IsMapKeyEqual<InEqual, InKeyType>, "SparseSet requires valid InEqual.");
    static_assert(gp::concepts::IsAllocator<InAllocator>, "SparseSet requires InAllocator to satisfy IsAllocator.");

protected:
    using SlotType = SparseSetSlot<InKeyType>;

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
    using SlotIdType = SetSlotId;
    using Iterator = SparseSetIterator<InKeyType>;
    using ConstIterator = SparseSetIterator<InKeyType>;

    static constexpr gp::UInt32 kSlotAlignment = static_cast<gp::UInt32>(
        (alignof(SlotType) > alignof(BitWord) ? alignof(SlotType) : alignof(BitWord)) > gp::memory::kMinimumAlignment
            ? (alignof(SlotType) > alignof(BitWord) ? alignof(SlotType) : alignof(BitWord))
            : gp::memory::kMinimumAlignment
    );
    static constexpr gp::UInt32 kBucketAlignment = static_cast<gp::UInt32>(
        alignof(gp::UInt32) > gp::memory::kMinimumAlignment ? alignof(gp::UInt32) : gp::memory::kMinimumAlignment
    );
    static constexpr bool kIsSlotRelocatable = gp::concepts::IsRelocatable<InKeyType>;

public:
    /// @brief Default constructor (zero heap allocations).
    [[nodiscard]] SparseSetBase() noexcept = default;

    /// @brief Constructs an empty sparse set bound to a copy of @p allocator.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] explicit SparseSetBase(const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty sparse set by moving @p allocator.
    /// @param[in,out] allocator Allocator instance to move from.
    [[nodiscard]] explicit SparseSetBase(InAllocator&& allocator) noexcept
        requires gp::concepts::IsMoveConstructible<InAllocator>
        : m_allocator(std::move(allocator))
    {}

    /// @brief Constructs an empty sparse set pre-reserved for @p initialCount elements.
    /// @param[in] initialCount Minimum element count to reserve.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] explicit SparseSetBase(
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

    /// @brief Constructs an empty sparse set with reserved capacity and an explicit allocator.
    /// @param[in] initialCount Minimum element count to reserve.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] SparseSetBase(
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
    /// @param[in] other Source sparse set.
    [[nodiscard]] SparseSetBase(const SparseSetBase& other) noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(initCopyAllocator(other.m_allocator))
    {
        copyFromOther(other);
    }

    /// @brief Allocator-extended copy constructor.
    /// @param[in] other Source sparse set.
    /// @param[in] allocator Explicit allocator instance.
    [[nodiscard]] SparseSetBase(const SparseSetBase& other, const InAllocator& allocator) noexcept
        requires(gp::concepts::IsCopyConstructible<InKeyType> && gp::concepts::IsCopyConstructible<InAllocator>)
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(allocator)
    {
        copyFromOther(other);
    }

    /// @brief Move constructor. Steals backing buffers in O(1) when allocators are movable and equal.
    /// @param[in,out] other Source sparse set.
    [[nodiscard]] SparseSetBase(SparseSetBase&& other) noexcept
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
    /// @param[in,out] other Source sparse set.
    /// @param[in] allocator Explicit allocator instance.
    [[nodiscard]] SparseSetBase(SparseSetBase&& other, const InAllocator& allocator) noexcept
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

    /// @brief Destructor. Destroys all live elements and releases slot and bucket memory.
    ~SparseSetBase() noexcept
    {
        reset();
    }

public:
    /// @brief Copy assignment operator.
    /// @param[in] other Source sparse set.
    /// @return Reference to `*this`.
    SparseSetBase& operator=(const SparseSetBase& other) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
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
        if (other.m_size > m_slotCapacity || normalizeBucketCount(other.m_size) > m_bucketCount)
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
    /// @param[in,out] other Source sparse set.
    /// @return Reference to `*this`.
    SparseSetBase& operator=(SparseSetBase&& other) noexcept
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
        if (other.m_size > m_slotCapacity || normalizeBucketCount(other.m_size) > m_bucketCount)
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
    /// @brief Returns an iterator to the first occupied slot, or `end()`.
    /// @return Begin iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator begin() noexcept
    {
        if (m_size == 0u)
        {
            return end();
        }
        Iterator it(m_slots, m_occupancy, m_highWaterMark, 0u);
        it.advanceToNextLive();
        return it;
    }

    /// @brief Returns a const iterator to the first occupied slot, or `end()`.
    /// @return Const begin iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator begin() const noexcept
    {
        if (m_size == 0u)
        {
            return end();
        }
        ConstIterator it(m_slots, m_occupancy, m_highWaterMark, 0u);
        it.advanceToNextLive();
        return it;
    }

    /// @brief Returns a const iterator to the first occupied slot.
    /// @return Const begin iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cbegin() const noexcept
    {
        return begin();
    }

    /// @brief Returns the past-the-end iterator.
    /// @return End iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator end() noexcept
    {
        return Iterator(m_slots, m_occupancy, m_highWaterMark, m_highWaterMark);
    }

    /// @brief Returns the past-the-end const iterator.
    /// @return Const end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator end() const noexcept
    {
        return ConstIterator(m_slots, m_occupancy, m_highWaterMark, m_highWaterMark);
    }

    /// @brief Returns the past-the-end const iterator.
    /// @return Const end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cend() const noexcept
    {
        return end();
    }

public:
    /// @brief Returns live element count.
    /// @return Number of live elements.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType size() const noexcept
    {
        return m_size;
    }

    /// @brief Checks whether the sparse set has zero live elements.
    /// @return True if empty, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isEmpty() const noexcept
    {
        return m_size == 0u;
    }

    /// @brief Returns allocated physical slot capacity.
    /// @return Slot pool capacity.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType capacity() const noexcept
    {
        return m_slotCapacity;
    }

    /// @brief Returns power-of-two hash bucket count (`0` when unallocated).
    /// @return Bucket count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType bucketCount() const noexcept
    {
        return m_bucketCount;
    }

    /// @brief Returns one past the highest allocated slot index (`m_highWaterMark`).
    /// @return High-water mark slot index.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxSlotIndex() const noexcept
    {
        return static_cast<SizeType>(m_highWaterMark);
    }

    /// @brief Returns the number of vacant free-list holes below `maxSlotIndex()`.
    /// @return Vacant slot count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType holeCount() const noexcept
    {
        return static_cast<SizeType>(m_highWaterMark) - m_size;
    }

    /// @brief Computes bucket load factor (`size() / bucketCount()`).
    /// @return Load factor, or `0.0f` when unallocated.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::Float32 loadFactor() const noexcept
    {
        return m_bucketCount == 0u ? 0.0f : static_cast<gp::Float32>(m_size) / static_cast<gp::Float32>(m_bucketCount);
    }

    /// @brief Returns the target maximum bucket load factor (`1.0f`) before automatic bucket doubling.
    /// @return `1.0f`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::Float32 maxLoadFactor() const noexcept
    {
        return 1.0f;
    }

    /// @brief Returns the maximum theoretical element count addressable by `gp::UInt32` slot IDs.
    /// @return Upper bound on element count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxSize() const noexcept
    {
        return static_cast<SizeType>(gp::NumericLimits<gp::UInt32>::max() - 1u);
    }

    /// @brief Returns total bytes allocated across the slot+occupancy block and bucket table.
    /// @return Total allocated byte count.
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType getAllocatedSize() const noexcept
    {
        SizeType total = 0u;
        if (m_slotCapacity > 0u)
        {
            total += computeSlotBlockBytes(m_slotCapacity);
        }
        if (m_bucketCount > 0u)
        {
            total += m_bucketCount * sizeof(gp::UInt32);
        }
        return total;
    }

    /// @brief Checks whether @p id currently refers to a live occupied slot in O(1).
    /// @param[in] id Stable slot handle to test.
    /// @return True if @p id is valid and occupied.
    [[nodiscard]] GP_FORCEINLINE_HINT bool isValidId(const SetSlotId id) const noexcept
    {
        return id.isValid() && id.index < m_highWaterMark && m_occupancy != nullptr && testBit(m_occupancy, id.index);
    }

    /// @brief Direct O(1) element access by stable `SetSlotId`; asserts that @p id is valid.
    /// @param[in] id Valid occupied slot handle.
    /// @return Const reference to the element at @p id.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReference getById(const SetSlotId id) const noexcept
    {
        GP_ASSERT(isValidId(id), "gp::SparseSet::getById() invalid or vacant SetSlotId.");
        return m_slots[id.index].storage.value;
    }

    /// @brief Alias for `getById(id)`.
    /// @param[in] id Valid occupied slot handle.
    /// @return Const reference to the element at @p id.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& keyById(const SetSlotId id) const noexcept
    {
        return getById(id);
    }

    /// @brief Safe non-asserting O(1) lookup by `SetSlotId`, returning a const pointer or `nullptr`.
    /// @param[in] id Slot handle to query.
    /// @return Pointer to the stored element, or `nullptr` if invalid/vacant.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtrById(const SetSlotId id) const noexcept
    {
        return isValidId(id) ? &m_slots[id.index].storage.value : nullptr;
    }

    /// @brief Safe non-asserting O(1) lookup by `SetSlotId`, returning a valid `Iterator` or `end()`.
    /// @param[in] id Slot handle to query.
    /// @return Iterator to slot @p id, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator findById(const SetSlotId id) noexcept
    {
        return isValidId(id) ? Iterator(m_slots, m_occupancy, m_highWaterMark, id.index) : end();
    }

    /// @brief Const safe non-asserting O(1) lookup by `SetSlotId`.
    /// @param[in] id Slot handle to query.
    /// @return Const iterator to slot @p id, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator findById(const SetSlotId id) const noexcept
    {
        return isValidId(id) ? ConstIterator(m_slots, m_occupancy, m_highWaterMark, id.index) : end();
    }

    /// @brief Erases the live element referenced by @p id in O(1) without moving any other slot.
    /// @param[in] id Stable slot handle to erase.
    /// @return True if erased, false if @p id was invalid or vacant.
    bool eraseById(const SetSlotId id) noexcept
    {
        if (!isValidId(id))
        {
            return false;
        }
        const gp::UInt64 hash = hashKey(m_slots[id.index].storage.mutableValue);
        unlinkAndFreeSlot(id.index, hash);
        return true;
    }

    /// @brief Engine-style alias for `eraseById`.
    /// @param[in] id Stable slot handle to remove.
    /// @return True if removed, false otherwise.
    bool removeById(const SetSlotId id) noexcept
    {
        return eraseById(id);
    }

    /// @brief Erases the element at @p pos and returns an iterator to the next live element.
    /// @param[in] pos Valid dereferenceable iterator.
    /// @return Iterator to the next live element, or `end()`.
    Iterator erase(const ConstIterator pos) noexcept
    {
        GP_ASSERT(
            pos.m_slots == m_slots && pos.m_index < m_highWaterMark && testBit(m_occupancy, pos.m_index),
            "gp::SparseSet::erase(iterator) requires a valid dereferenceable iterator."
        );
        const gp::UInt32 idx = pos.m_index;
        const gp::UInt64 hash = hashKey(m_slots[idx].storage.mutableValue);
        unlinkAndFreeSlot(idx, hash);

        Iterator next(m_slots, m_occupancy, m_highWaterMark, idx + 1u);
        next.advanceToNextLive();
        return next;
    }

    /// @brief Removes all elements satisfying `predicate(element)`.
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

    /// @brief Reserves slot storage and bucket capacity for at least @p expectedCount elements.
    /// @param[in] expectedCount Minimum element count to reserve.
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
        const SizeType neededBuckets = normalizeBucketCount(expectedCount);
        if (neededBuckets == 0u) [[unlikely]]
        {
            return false;
        }
        const bool wasEmptyUnallocated = (m_slots == nullptr && m_bucketCount == 0u);
        if (neededBuckets > m_bucketCount)
        {
            if (!rehashBuckets(neededBuckets))
            {
                return false;
            }
        }
        if (expectedCount > m_slotCapacity)
        {
            if (!growSlotBlock(expectedCount))
            {
                if (wasEmptyUnallocated)
                {
                    reset();
                }
                return false;
            }
        }
        return true;
    }

    /// @brief Rehashes the bucket table to at least @p minBuckets power-of-two buckets without moving slots.
    /// @param[in] minBuckets Minimum bucket count (`0` frees when empty).
    /// @return True on success, false on overflow or allocation failure.
    bool rehash(const SizeType minBuckets) noexcept
    {
        if (minBuckets == 0u && m_size == 0u)
        {
            reset();
            return true;
        }
        const SizeType needed = normalizeBucketCount(minBuckets > m_size ? minBuckets : m_size);
        if (needed == 0u)
        {
            return false;
        }
        return rehashBuckets(needed);
    }

    /// @brief Eliminates all sparse holes in O(N) by relocating tail elements into vacant slots, then rebuilds buckets.
    /// @note Invalidates previously stored `SetSlotId` handles for relocated elements.
    void compact() noexcept
    {
        if (holeCount() == 0u)
        {
            return;
        }
        if (m_size == 0u)
        {
            m_highWaterMark = 0u;
            m_freeListHead = kInvalidSetSlotIndex;
            if (m_occupancy != nullptr)
            {
                gp::memory::zeroMemory(m_occupancy, wordCountForBits(m_slotCapacity) * sizeof(BitWord));
            }
            if (m_buckets != nullptr)
            {
                gp::memory::setMemory(m_buckets, 0xFF, m_bucketCount * sizeof(gp::UInt32));
            }
            return;
        }

        gp::UInt32 holeSearch = 0u;
        while (static_cast<SizeType>(m_highWaterMark) > m_size)
        {
            while (m_highWaterMark > 0u && !testBit(m_occupancy, m_highWaterMark - 1u))
            {
                --m_highWaterMark;
            }
            if (static_cast<SizeType>(m_highWaterMark) <= m_size)
            {
                break;
            }
            while (holeSearch < m_highWaterMark && testBit(m_occupancy, holeSearch))
            {
                ++holeSearch;
            }
            const gp::UInt32 tailIdx = m_highWaterMark - 1u;
            relocateSlotPayload(m_slots + holeSearch, m_slots + tailIdx);
            setBit(m_occupancy, holeSearch);
            clearBit(m_occupancy, tailIdx);
            --m_highWaterMark;
            ++holeSearch;
        }

        m_freeListHead = kInvalidSetSlotIndex;
        rebuildBucketsInPlace();
    }

    /// @brief Eliminates all sparse holes in O(N) while preserving the relative slot order of all live elements.
    /// @note Invalidates previously stored `SetSlotId` handles for shifted elements.
    void compactStable() noexcept
    {
        if (holeCount() == 0u)
        {
            return;
        }
        gp::UInt32 writeIdx = 0u;
        for (gp::UInt32 readIdx = 0u; readIdx < m_highWaterMark; ++readIdx)
        {
            if (testBit(m_occupancy, readIdx))
            {
                if (readIdx != writeIdx)
                {
                    relocateSlotPayload(m_slots + writeIdx, m_slots + readIdx);
                    setBit(m_occupancy, writeIdx);
                    clearBit(m_occupancy, readIdx);
                }
                ++writeIdx;
            }
        }
        m_highWaterMark = writeIdx;
        m_freeListHead = kInvalidSetSlotIndex;
        rebuildBucketsInPlace();
    }

    /// @brief Compacts all holes and shrinks slot and bucket buffers to minimal capacity (frees if empty).
    /// @return True on success, false if reallocation failed.
    bool shrinkToFit() noexcept
    {
        if (m_size == 0u)
        {
            reset();
            return true;
        }
        compact();
        if (m_size < m_slotCapacity)
        {
            if (!growSlotBlock(m_size))
            {
                return false;
            }
        }
        const SizeType minBuckets = normalizeBucketCount(m_size);
        if (minBuckets < m_bucketCount)
        {
            return rehashBuckets(minBuckets);
        }
        return true;
    }

    /// @brief Destroys all live elements while keeping slot and bucket buffers allocated for reuse.
    void clear() noexcept
    {
        destroyAllLiveSlots();
        m_size = 0u;
        m_highWaterMark = 0u;
        m_freeListHead = kInvalidSetSlotIndex;
        if (m_occupancy != nullptr && m_slotCapacity > 0u)
        {
            gp::memory::zeroMemory(m_occupancy, wordCountForBits(m_slotCapacity) * sizeof(BitWord));
        }
        if (m_buckets != nullptr && m_bucketCount > 0u)
        {
            gp::memory::setMemory(m_buckets, 0xFF, m_bucketCount * sizeof(gp::UInt32));
        }
    }

    /// @brief Destroys all live elements and deallocates slot and bucket memory.
    void reset() noexcept
    {
        destroyAllLiveSlots();
        if (m_slots != nullptr && m_slotCapacity > 0u)
        {
            m_allocator.deallocate(m_slots, computeSlotBlockBytes(m_slotCapacity), kSlotAlignment);
        }
        if (m_buckets != nullptr && m_bucketCount > 0u)
        {
            m_allocator.deallocate(m_buckets, m_bucketCount * sizeof(gp::UInt32), kBucketAlignment);
        }
        m_slots = nullptr;
        m_occupancy = nullptr;
        m_slotCapacity = 0u;
        m_buckets = nullptr;
        m_bucketCount = 0u;
        m_size = 0u;
        m_highWaterMark = 0u;
        m_freeListHead = kInvalidSetSlotIndex;
    }

    /// @brief Invokes @p callback for every live element in slot order.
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

    [[nodiscard]] static constexpr SizeType wordCountForBits(const SizeType bitCount) noexcept
    {
        return (bitCount + kBitsPerWord - 1u) / kBitsPerWord;
    }

    [[nodiscard]] static constexpr SizeType computeOccupancyOffset(const SizeType slotCap) noexcept
    {
        const SizeType slotsBytes = slotCap * sizeof(SlotType);
        return static_cast<SizeType>(
            gp::memory::align(static_cast<gp::UInt64>(slotsBytes), static_cast<gp::UInt64>(alignof(BitWord)))
        );
    }

    [[nodiscard]] static constexpr SizeType computeSlotBlockBytes(const SizeType slotCap) noexcept
    {
        if (slotCap > (gp::NumericLimits<SizeType>::max() / sizeof(SlotType)) / 2u) [[unlikely]]
        {
            return 0u;
        }
        const SizeType occOffset = computeOccupancyOffset(slotCap);
        const SizeType occBytes = wordCountForBits(slotCap) * sizeof(BitWord);
        if (occBytes > (gp::NumericLimits<SizeType>::max() - occOffset)) [[unlikely]]
        {
            return 0u;
        }
        return occOffset + occBytes;
    }

    [[nodiscard]] static constexpr SizeType normalizeBucketCount(const SizeType minElements) noexcept
    {
        if (minElements == 0u)
        {
            return 0u;
        }
        constexpr SizeType kMaxBuckets = static_cast<SizeType>(1u) << (sizeof(SizeType) * 8u - 2u);
        if (minElements > kMaxBuckets) [[unlikely]]
        {
            return 0u;
        }
        SizeType count = 8u;
        while (count < minElements)
        {
            count <<= 1u;
        }
        return count;
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT gp::UInt64 hashKey(const InQueryKey& key) const noexcept
    {
        return static_cast<gp::UInt64>(m_hash(key));
    }

    [[nodiscard]] GP_FORCEINLINE_HINT bool isAddressInSlots(const void* const ptr) const noexcept
    {
        if (m_slots == nullptr || m_highWaterMark == 0u)
        {
            return false;
        }
        const gp::UIntPtr addr = reinterpret_cast<gp::UIntPtr>(ptr);
        const gp::UIntPtr start = reinterpret_cast<gp::UIntPtr>(m_slots);
        const gp::UIntPtr finish = reinterpret_cast<gp::UIntPtr>(m_slots + m_highWaterMark);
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

    static GP_FORCEINLINE_HINT void relocateSlotPayload(SlotType* const dst, SlotType* const src) noexcept
    {
        if constexpr (kIsSlotRelocatable)
        {
            gp::memory::copyMemory(&dst->storage, &src->storage, sizeof(typename SlotType::Storage));
        }
        else
        {
            ::new (static_cast<void*>(&dst->storage.mutableValue)) InKeyType(std::move(src->storage.mutableValue));
            gp::memory::destructItem(&src->storage.mutableValue);
        }
    }

    void destroyAllLiveSlots() noexcept
    {
        if constexpr (!gp::concepts::IsTriviallyDestructible<InKeyType>)
        {
            if (m_size == 0u || m_slots == nullptr || m_occupancy == nullptr)
            {
                return;
            }
            const SizeType wordCount = wordCountForBits(static_cast<SizeType>(m_highWaterMark));
            for (SizeType wordIdx = 0u; wordIdx < wordCount; ++wordIdx)
            {
                BitWord word = m_occupancy[wordIdx];
                while (word != 0u)
                {
                    const gp::UInt32 bit = static_cast<gp::UInt32>(gp::math::countTrailingZeros(word));
                    const gp::UInt32 slotIdx = static_cast<gp::UInt32>((wordIdx * kBitsPerWord) + bit);
                    if (slotIdx < m_highWaterMark)
                    {
                        gp::memory::destructItem(&m_slots[slotIdx].storage.mutableValue);
                    }
                    word &= (word - 1u);
                }
            }
        }
    }

    bool growSlotBlock(const SizeType newSlotCapacity) noexcept
    {
        const SizeType newBytes = computeSlotBlockBytes(newSlotCapacity);
        if (newBytes == 0u) [[unlikely]]
        {
            return false;
        }
        void* const raw = m_allocator.allocate(newBytes, kSlotAlignment);
        if (raw == nullptr) [[unlikely]]
        {
            return false;
        }

        SlotType* const newSlots = static_cast<SlotType*>(raw);
        BitWord* const newOccupancy =
            reinterpret_cast<BitWord*>(static_cast<gp::Byte*>(raw) + computeOccupancyOffset(newSlotCapacity));
        const SizeType newWordCount = wordCountForBits(newSlotCapacity);
        gp::memory::zeroMemory(newOccupancy, newWordCount * sizeof(BitWord));

        if (m_slots != nullptr && m_highWaterMark > 0u)
        {
            const SizeType copyWords = wordCountForBits(static_cast<SizeType>(m_highWaterMark));
            gp::memory::copyMemory(newOccupancy, m_occupancy, copyWords * sizeof(BitWord));

            if constexpr (kIsSlotRelocatable)
            {
                gp::memory::copyMemory(newSlots, m_slots, static_cast<SizeType>(m_highWaterMark) * sizeof(SlotType));
            }
            else
            {
                for (gp::UInt32 i = 0u; i < m_highWaterMark; ++i)
                {
                    newSlots[i].nextInBucket = m_slots[i].nextInBucket;
                    if (testBit(m_occupancy, i))
                    {
                        relocateSlotPayload(newSlots + i, m_slots + i);
                    }
                    else
                    {
                        newSlots[i].storage.nextFreeSlot = m_slots[i].storage.nextFreeSlot;
                    }
                }
            }
        }

        if (m_slots != nullptr && m_slotCapacity > 0u)
        {
            m_allocator.deallocate(m_slots, computeSlotBlockBytes(m_slotCapacity), kSlotAlignment);
        }

        m_slots = newSlots;
        m_occupancy = newOccupancy;
        m_slotCapacity = newSlotCapacity;
        return true;
    }

    bool rehashBuckets(const SizeType newBucketCount) noexcept
    {
        if (newBucketCount > (gp::NumericLimits<SizeType>::max() / sizeof(gp::UInt32))) [[unlikely]]
        {
            return false;
        }
        const SizeType bytes = newBucketCount * sizeof(gp::UInt32);
        void* const raw = m_allocator.allocate(bytes, kBucketAlignment);
        if (raw == nullptr) [[unlikely]]
        {
            return false;
        }

        gp::UInt32* const newBuckets = static_cast<gp::UInt32*>(raw);
        if (m_buckets != nullptr && m_bucketCount > 0u)
        {
            m_allocator.deallocate(m_buckets, m_bucketCount * sizeof(gp::UInt32), kBucketAlignment);
        }

        m_buckets = newBuckets;
        m_bucketCount = newBucketCount;
        rebuildBucketsInPlace();
        return true;
    }

    void rebuildBucketsInPlace() noexcept
    {
        if (m_buckets == nullptr || m_bucketCount == 0u)
        {
            return;
        }
        gp::memory::setMemory(m_buckets, 0xFF, m_bucketCount * sizeof(gp::UInt32));
        if (m_size == 0u || m_slots == nullptr || m_occupancy == nullptr)
        {
            return;
        }
        const SizeType mask = m_bucketCount - 1u;
        const SizeType wordCount = wordCountForBits(static_cast<SizeType>(m_highWaterMark));
        for (SizeType wordIdx = 0u; wordIdx < wordCount; ++wordIdx)
        {
            BitWord word = m_occupancy[wordIdx];
            while (word != 0u)
            {
                const gp::UInt32 bit = static_cast<gp::UInt32>(gp::math::countTrailingZeros(word));
                const gp::UInt32 slotIdx = static_cast<gp::UInt32>((wordIdx * kBitsPerWord) + bit);
                if (slotIdx < m_highWaterMark)
                {
                    const SizeType bucket =
                        static_cast<SizeType>(hashKey(m_slots[slotIdx].storage.mutableValue)) & mask;
                    m_slots[slotIdx].nextInBucket = m_buckets[bucket];
                    m_buckets[bucket] = slotIdx;
                }
                word &= (word - 1u);
            }
        }
    }

    template <typename InQueryKey>
    [[nodiscard]] gp::UInt32 findFirstSlot(const InQueryKey& key, const gp::UInt64 hash) const noexcept
    {
        if (m_size == 0u || m_bucketCount == 0u)
        {
            return kInvalidSetSlotIndex;
        }
        const SizeType bucket = static_cast<SizeType>(hash) & (m_bucketCount - 1u);
        gp::UInt32 cur = m_buckets[bucket];
        while (cur != kInvalidSetSlotIndex)
        {
            if (m_equal(m_slots[cur].storage.mutableValue, key)) [[likely]]
            {
                return cur;
            }
            cur = m_slots[cur].nextInBucket;
        }
        return kInvalidSetSlotIndex;
    }

    [[nodiscard]] bool ensureCapacityForOneMore() noexcept
    {
        if (m_size >= maxSize()) [[unlikely]]
        {
            return false;
        }
        const bool wasEmptyUnallocated = (m_slots == nullptr && m_bucketCount == 0u);
        if (m_bucketCount == 0u || m_size >= m_bucketCount)
        {
            const SizeType nextBuckets = m_bucketCount == 0u ? 8u : (m_bucketCount << 1u);
            if (!rehashBuckets(nextBuckets))
            {
                if (m_bucketCount == 0u)
                {
                    return false;
                }
            }
        }
        if (m_freeListHead == kInvalidSetSlotIndex && static_cast<SizeType>(m_highWaterMark) == m_slotCapacity)
        {
            const SizeType nextCap = m_slotCapacity == 0u ? 8u : (m_slotCapacity + (m_slotCapacity / 2u) + 4u);
            if (!growSlotBlock(nextCap))
            {
                if (!growSlotBlock(static_cast<SizeType>(m_highWaterMark) + 1u))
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

    [[nodiscard]] gp::UInt32 acquireFreeSlotIndex() noexcept
    {
        if (m_freeListHead != kInvalidSetSlotIndex)
        {
            const gp::UInt32 idx = m_freeListHead;
            m_freeListHead = m_slots[idx].storage.nextFreeSlot;
            return idx;
        }
        return m_highWaterMark++;
    }

    void linkSlotIntoBucket(const gp::UInt32 slotIdx, const gp::UInt64 hash) noexcept
    {
        const SizeType bucket = static_cast<SizeType>(hash) & (m_bucketCount - 1u);
        m_slots[slotIdx].nextInBucket = m_buckets[bucket];
        m_buckets[bucket] = slotIdx;
        setBit(m_occupancy, slotIdx);
        ++m_size;
    }

    void unlinkAndFreeSlot(const gp::UInt32 slotIdx, const gp::UInt64 hash) noexcept
    {
        const SizeType bucket = static_cast<SizeType>(hash) & (m_bucketCount - 1u);
        gp::UInt32* link = &m_buckets[bucket];
        while (*link != kInvalidSetSlotIndex)
        {
            if (*link == slotIdx)
            {
                *link = m_slots[slotIdx].nextInBucket;
                break;
            }
            link = &m_slots[*link].nextInBucket;
        }

        gp::memory::destructItem(&m_slots[slotIdx].storage.mutableValue);
        clearBit(m_occupancy, slotIdx);
        m_slots[slotIdx].nextInBucket = kInvalidSetSlotIndex;
        m_slots[slotIdx].storage.nextFreeSlot = m_freeListHead;
        m_freeListHead = slotIdx;
        --m_size;
    }

    template <typename InKeyArg>
    gp::UInt32 insertNewSlotWithAliasingGuard(const gp::UInt64 hash, InKeyArg&& keyArg) noexcept
    {
        const bool willGrowSlots =
            (m_freeListHead == kInvalidSetSlotIndex) && (static_cast<SizeType>(m_highWaterMark) == m_slotCapacity);
        if (willGrowSlots) [[unlikely]]
        {
            if (isArgumentAliasingSlots(keyArg)) [[unlikely]]
            {
                InKeyType keyCopy(std::forward<InKeyArg>(keyArg));
                if (!ensureCapacityForOneMore()) [[unlikely]]
                {
                    return kInvalidSetSlotIndex;
                }
                const gp::UInt32 slotIdx = acquireFreeSlotIndex();
                ::new (static_cast<void*>(&m_slots[slotIdx].storage.mutableValue)) InKeyType(std::move(keyCopy));
                linkSlotIntoBucket(slotIdx, hash);
                return slotIdx;
            }
        }

        if (!ensureCapacityForOneMore()) [[unlikely]]
        {
            return kInvalidSetSlotIndex;
        }
        const gp::UInt32 slotIdx = acquireFreeSlotIndex();
        ::new (static_cast<void*>(&m_slots[slotIdx].storage.mutableValue)) InKeyType(std::forward<InKeyArg>(keyArg));
        linkSlotIntoBucket(slotIdx, hash);
        return slotIdx;
    }

    void stealStorageFrom(SparseSetBase& other) noexcept
    {
        m_slots = other.m_slots;
        m_occupancy = other.m_occupancy;
        m_slotCapacity = other.m_slotCapacity;
        m_buckets = other.m_buckets;
        m_bucketCount = other.m_bucketCount;
        m_size = other.m_size;
        m_highWaterMark = other.m_highWaterMark;
        m_freeListHead = other.m_freeListHead;

        other.m_slots = nullptr;
        other.m_occupancy = nullptr;
        other.m_slotCapacity = 0u;
        other.m_buckets = nullptr;
        other.m_bucketCount = 0u;
        other.m_size = 0u;
        other.m_highWaterMark = 0u;
        other.m_freeListHead = kInvalidSetSlotIndex;
    }

    void copyFromOther(const SparseSetBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (ConstIterator it = other.begin(); it != other.end(); ++it)
        {
            const gp::UInt64 hash = hashKey(*it);
            const gp::UInt32 slotIdx = acquireFreeSlotIndex();
            ::new (static_cast<void*>(&m_slots[slotIdx].storage.mutableValue)) InKeyType(*it);
            linkSlotIntoBucket(slotIdx, hash);
        }
    }

    void moveElementsFrom(SparseSetBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (Iterator it = other.begin(); it != other.end(); ++it)
        {
            const gp::UInt64 hash = hashKey(*it);
            const gp::UInt32 slotIdx = acquireFreeSlotIndex();
            ::new (static_cast<void*>(&m_slots[slotIdx].storage.mutableValue))
                InKeyType(std::move(other.m_slots[it.m_index].storage.mutableValue));
            linkSlotIntoBucket(slotIdx, hash);
        }
    }

    void swapBase(SparseSetBase& other) noexcept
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
                swapValues(m_slots, other.m_slots);
                swapValues(m_occupancy, other.m_occupancy);
                swapValues(m_slotCapacity, other.m_slotCapacity);
                swapValues(m_buckets, other.m_buckets);
                swapValues(m_bucketCount, other.m_bucketCount);
                swapValues(m_size, other.m_size);
                swapValues(m_highWaterMark, other.m_highWaterMark);
                swapValues(m_freeListHead, other.m_freeListHead);
                return;
            }
        }
        SparseSetBase temp(std::move(*this));
        *this = std::move(other);
        other = std::move(temp);
    }

protected:
    SlotType* m_slots{ nullptr };
    BitWord* m_occupancy{ nullptr };
    SizeType m_slotCapacity{ 0u };
    gp::UInt32* m_buckets{ nullptr };
    SizeType m_bucketCount{ 0u };
    SizeType m_size{ 0u };
    gp::UInt32 m_highWaterMark{ 0u };
    gp::UInt32 m_freeListHead{ kInvalidSetSlotIndex };
    GP_NO_UNIQUE_ADDRESS InHash m_hash{};
    GP_NO_UNIQUE_ADDRESS InEqual m_equal{};
    GP_NO_UNIQUE_ADDRESS InAllocator m_allocator{};
};

}   // namespace gp::container::detail
