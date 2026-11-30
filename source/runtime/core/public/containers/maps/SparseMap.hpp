// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/BitWordOps.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/maps/MapTypes.hpp"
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
#include <bit>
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

/// @brief Contiguous sparse slot holding either a live `Pair<K, V>` or an intrusive free-list index, plus bucket link.
/// @tparam InKeyType Unqualified map key type.
/// @tparam InValueType Unqualified mapped value type.
template <typename InKeyType, typename InValueType>
struct SparseMapSlot
{
    union Storage
    {
        Pair<const InKeyType, InValueType> value;
        Pair<InKeyType, InValueType> mutableValue;
        gp::UInt32 nextFreeSlot;

        Storage() noexcept
        {}

        ~Storage() noexcept
        {}
    };

    Storage storage;
    gp::UInt32 nextInBucket{ kInvalidMapSlotIndex };
};

/// @brief Word-accelerated forward iterator skipping sparse holes at 64 slots per cycle via `BitWord` occupancy masks.
/// @tparam InKeyType Unqualified key type.
/// @tparam InValueType Unqualified mapped value type.
/// @tparam InIsConst True for `ConstIterator`, false for mutable `Iterator`.
template <typename InKeyType, typename InValueType, bool InIsConst>
class SparseMapIterator
{
    template <typename InK, typename InV, bool InOtherConst>
    friend class SparseMapIterator;

    template <typename InK, typename InV, typename InH, typename InE, typename InA, bool InAllowDup>
    friend class SparseMapBase;

    template <typename InK, typename InV, typename InH, typename InE, typename InA>
    friend class gp::SparseMap;

    template <typename InK, typename InV, typename InH, typename InE, typename InA>
    friend class gp::SparseMultiMap;

public:
    using SlotType = SparseMapSlot<InKeyType, InValueType>;
    using EntryType =
        std::conditional_t<InIsConst, const Pair<const InKeyType, InValueType>, Pair<const InKeyType, InValueType>>;
    using ValueRefType = std::conditional_t<InIsConst, const InValueType&, InValueType&>;

    using iterator_category = std::forward_iterator_tag;
    using iterator_concept = std::forward_iterator_tag;
    using value_type = Pair<const InKeyType, InValueType>;
    using difference_type = gp::ISize;
    using pointer = EntryType*;
    using reference = EntryType&;

public:
    /// @brief Constructs an unassociated end-like iterator.
    [[nodiscard]] constexpr SparseMapIterator() noexcept = default;

    /// @brief Implicit conversion from mutable iterator to const iterator.
    template <bool InOtherConst>
    requires(InIsConst && !InOtherConst) [[nodiscard]] constexpr SparseMapIterator(
        const SparseMapIterator<InKeyType, InValueType, InOtherConst>& other
    ) noexcept
        : m_slots(other.m_slots)
        , m_occupancy(other.m_occupancy)
        , m_highWaterMark(other.m_highWaterMark)
        , m_index(other.m_index)
    {}

public:
    /// @brief Dereferences the current occupied entry.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator*() const noexcept
    {
        GP_ASSERT(
            m_slots != nullptr && m_index < m_highWaterMark && testBit(m_occupancy, m_index),
            "Cannot dereference end or invalid gp::SparseMap iterator."
        );
        return m_slots[m_index].storage.value;
    }

    /// @brief Returns a pointer to the current occupied entry.
    [[nodiscard]] GP_FORCEINLINE_HINT pointer operator->() const noexcept
    {
        GP_ASSERT(
            m_slots != nullptr && m_index < m_highWaterMark && testBit(m_occupancy, m_index),
            "Cannot dereference end or invalid gp::SparseMap iterator."
        );
        return &m_slots[m_index].storage.value;
    }

    /// @brief Returns the stable `MapSlotId` handle for the current entry (`MapSlotId::invalid()` at `end()`).
    [[nodiscard]] GP_FORCEINLINE_HINT MapSlotId id() const noexcept
    {
        return m_index < m_highWaterMark ? MapSlotId(m_index) : MapSlotId::invalid();
    }

    /// @brief Returns an immutable reference to the current entry's key.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& key() const noexcept
    {
        GP_ASSERT(
            m_slots != nullptr && m_index < m_highWaterMark && testBit(m_occupancy, m_index),
            "Cannot read key() from end or invalid gp::SparseMap iterator."
        );
        return m_slots[m_index].storage.mutableValue.first;
    }

    /// @brief Returns a reference to the current entry's mapped value.
    [[nodiscard]] GP_FORCEINLINE_HINT ValueRefType value() const noexcept
    {
        GP_ASSERT(
            m_slots != nullptr && m_index < m_highWaterMark && testBit(m_occupancy, m_index),
            "Cannot read value() from end or invalid gp::SparseMap iterator."
        );
        return m_slots[m_index].storage.mutableValue.second;
    }

    /// @brief Advances to the next occupied slot using 64-bit word scans.
    GP_FORCEINLINE_HINT SparseMapIterator& operator++() noexcept
    {
        GP_ASSERT(m_index < m_highWaterMark, "Cannot increment end gp::SparseMap iterator.");
        ++m_index;
        advanceToNextLive();
        return *this;
    }

    /// @brief Post-increments the iterator.
    GP_FORCEINLINE_HINT SparseMapIterator operator++(int) noexcept
    {
        const SparseMapIterator copy(*this);
        ++(*this);
        return copy;
    }

    /// @brief Compares two iterators for positional equality.
    template <bool InOtherConst>
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool
        operator==(const SparseMapIterator<InKeyType, InValueType, InOtherConst>& other) const noexcept
    {
        return m_slots == other.m_slots && m_index == other.m_index;
    }

    /// @brief Compares two iterators for positional inequality.
    template <bool InOtherConst>
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool
        operator!=(const SparseMapIterator<InKeyType, InValueType, InOtherConst>& other) const noexcept
    {
        return !(*this == other);
    }

private:
    [[nodiscard]] constexpr SparseMapIterator(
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

        const gp::USize found = (wordIdx * kBitsPerWord) + static_cast<gp::USize>(std::countr_zero(word));
        m_index = found < static_cast<gp::USize>(m_highWaterMark) ? static_cast<gp::UInt32>(found) : m_highWaterMark;
    }

private:
    SlotType* m_slots{ nullptr };
    const BitWord* m_occupancy{ nullptr };
    gp::UInt32 m_highWaterMark{ 0u };
    gp::UInt32 m_index{ 0u };
};

/// @brief Shared sparse-slot + occupancy-bitmask + bucket-chaining engine for `SparseMap` and `SparseMultiMap`
///        (ADR-0062).
/// @details Modeled after Unreal Engine 5's `TSparseArray` + `TSet` / `TMap`. Stores slots contiguously alongside a
///          packed `BitWord` occupancy mask and an intrusive `UInt32` free-list, indexed by a power-of-two `UInt32`
///          bucket table. Erasures unlink in O(1) with zero tombstones and never invalidate `MapSlotId` handles of
///          other live entries until explicit `compact()` or `compactStable()`.
template <
    typename InKeyType,
    typename InValueType,
    typename InHash,
    typename InEqual,
    typename InAllocator,
    bool InAllowDuplicates>
class SparseMapBase
{
    static_assert(!gp::concepts::IsConst<InKeyType>, "SparseMap key type cannot be const.");
    static_assert(!gp::concepts::IsReference<InKeyType>, "SparseMap key type cannot be a reference.");
    static_assert(!gp::concepts::IsConst<InValueType>, "SparseMap value type cannot be const.");
    static_assert(!gp::concepts::IsReference<InValueType>, "SparseMap value type cannot be a reference.");
    static_assert(gp::container::IsMapHasher<InHash, InKeyType>, "SparseMap requires valid InHash.");
    static_assert(gp::container::IsMapKeyEqual<InEqual, InKeyType>, "SparseMap requires valid InEqual.");
    static_assert(gp::concepts::IsAllocator<InAllocator>, "SparseMap requires InAllocator to satisfy IsAllocator.");

protected:
    using SlotType = SparseMapSlot<InKeyType, InValueType>;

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
    using SlotIdType = MapSlotId;
    using Iterator = SparseMapIterator<InKeyType, InValueType, false>;
    using ConstIterator = SparseMapIterator<InKeyType, InValueType, true>;

    static constexpr gp::UInt32 kSlotAlignment = static_cast<gp::UInt32>(
        (alignof(SlotType) > alignof(BitWord) ? alignof(SlotType) : alignof(BitWord)) > gp::memory::kMinimumAlignment
            ? (alignof(SlotType) > alignof(BitWord) ? alignof(SlotType) : alignof(BitWord))
            : gp::memory::kMinimumAlignment
    );
    static constexpr gp::UInt32 kBucketAlignment = static_cast<gp::UInt32>(
        alignof(gp::UInt32) > gp::memory::kMinimumAlignment ? alignof(gp::UInt32) : gp::memory::kMinimumAlignment
    );
    static constexpr bool kIsSlotRelocatable =
        gp::concepts::IsRelocatable<InKeyType> && gp::concepts::IsRelocatable<InValueType>;

public:
    /// @brief Default constructor (zero heap allocations).
    [[nodiscard]] SparseMapBase() noexcept = default;

    /// @brief Constructs an empty sparse map bound to a copy of @p allocator.
    [[nodiscard]] explicit SparseMapBase(const InAllocator& allocator) noexcept
        requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty sparse map by moving @p allocator.
    [[nodiscard]] explicit SparseMapBase(InAllocator&& allocator) noexcept
        requires std::is_move_constructible_v<InAllocator>
        : m_allocator(std::move(allocator))
    {}

    /// @brief Constructs an empty sparse map pre-reserved for @p initialCount entries.
    [[nodiscard]] explicit SparseMapBase(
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

    /// @brief Copy constructor (packs live entries compactly into the destination sparse map).
    [[nodiscard]] SparseMapBase(const SparseMapBase& other) noexcept
        requires(std::is_copy_constructible_v<InKeyType> && std::is_copy_constructible_v<InValueType>)
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(initCopyAllocator(other.m_allocator))
    {
        copyFromOther(other);
    }

    /// @brief Move constructor.
    [[nodiscard]] SparseMapBase(SparseMapBase&& other) noexcept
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
    ~SparseMapBase() noexcept
    {
        reset();
    }

public:
    /// @brief Copy assignment operator.
    SparseMapBase& operator=(const SparseMapBase& other) noexcept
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
    SparseMapBase& operator=(SparseMapBase&& other) noexcept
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
    /// @brief Returns a mutable iterator to the first occupied slot, or `end()`.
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
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cbegin() const noexcept
    {
        return begin();
    }

    /// @brief Returns the past-the-end mutable iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator end() noexcept
    {
        return Iterator(m_slots, m_occupancy, m_highWaterMark, m_highWaterMark);
    }

    /// @brief Returns the past-the-end const iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator end() const noexcept
    {
        return ConstIterator(m_slots, m_occupancy, m_highWaterMark, m_highWaterMark);
    }

    /// @brief Returns the past-the-end const iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cend() const noexcept
    {
        return end();
    }

public:
    /// @brief Returns live entry count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType size() const noexcept
    {
        return m_size;
    }

    /// @brief Checks whether the sparse map has zero live entries.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isEmpty() const noexcept
    {
        return m_size == 0u;
    }

    /// @brief Returns allocated physical slot capacity.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType capacity() const noexcept
    {
        return m_slotCapacity;
    }

    /// @brief Returns power-of-two hash bucket count (`0` when unallocated).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType bucketCount() const noexcept
    {
        return m_bucketCount;
    }

    /// @brief Returns one past the highest allocated slot index (`m_highWaterMark`).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxSlotIndex() const noexcept
    {
        return static_cast<SizeType>(m_highWaterMark);
    }

    /// @brief Returns the number of vacant free-list holes below `maxSlotIndex()`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType holeCount() const noexcept
    {
        return static_cast<SizeType>(m_highWaterMark) - m_size;
    }

    /// @brief Computes bucket load factor (`size() / bucketCount()`).
    [[nodiscard]] GP_FORCEINLINE_HINT gp::Float32 loadFactor() const noexcept
    {
        return m_bucketCount == 0u ? 0.0f : static_cast<gp::Float32>(m_size) / static_cast<gp::Float32>(m_bucketCount);
    }

    /// @brief Returns total bytes allocated across the slot+occupancy block and bucket table.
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
    /// @param[in] id Candidate slot handle.
    /// @return True if @p id is in bounds and occupied.
    [[nodiscard]] GP_FORCEINLINE_HINT bool isValidId(const MapSlotId id) const noexcept
    {
        return id.isValid() && id.index < m_highWaterMark && m_occupancy != nullptr && testBit(m_occupancy, id.index);
    }

    /// @brief Direct O(1) entry access by stable `MapSlotId`.
    [[nodiscard]] GP_FORCEINLINE_HINT Reference getById(const MapSlotId id) noexcept
    {
        GP_ASSERT(isValidId(id), "gp::SparseMap::getById() invalid or vacant MapSlotId.");
        return m_slots[id.index].storage.value;
    }

    /// @brief Const direct O(1) entry access by stable `MapSlotId`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstReference getById(const MapSlotId id) const noexcept
    {
        GP_ASSERT(isValidId(id), "gp::SparseMap::getById() const invalid or vacant MapSlotId.");
        return m_slots[id.index].storage.value;
    }

    /// @brief Direct O(1) key access by stable `MapSlotId`.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& keyById(const MapSlotId id) const noexcept
    {
        GP_ASSERT(isValidId(id), "gp::SparseMap::keyById() invalid or vacant MapSlotId.");
        return m_slots[id.index].storage.mutableValue.first;
    }

    /// @brief Direct O(1) mutable value access by stable `MapSlotId`.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& valueById(const MapSlotId id) noexcept
    {
        GP_ASSERT(isValidId(id), "gp::SparseMap::valueById() invalid or vacant MapSlotId.");
        return m_slots[id.index].storage.mutableValue.second;
    }

    /// @brief Direct O(1) const value access by stable `MapSlotId`.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& valueById(const MapSlotId id) const noexcept
    {
        GP_ASSERT(isValidId(id), "gp::SparseMap::valueById() const invalid or vacant MapSlotId.");
        return m_slots[id.index].storage.mutableValue.second;
    }

    /// @brief Erases the live entry referenced by @p id in O(1) without moving any other slot.
    /// @param[in] id Stable slot handle to remove.
    /// @return True if @p id was valid and removed, false if invalid or already vacant.
    bool eraseById(const MapSlotId id) noexcept
    {
        if (!isValidId(id))
        {
            return false;
        }
        const gp::UInt64 hash = hashKey(m_slots[id.index].storage.mutableValue.first);
        unlinkAndFreeSlot(id.index, hash);
        return true;
    }

    /// @brief Engine-style alias for `eraseById`.
    bool removeById(const MapSlotId id) noexcept
    {
        return eraseById(id);
    }

    /// @brief Erases the entry at @p pos and returns an iterator to the next live entry.
    Iterator erase(const ConstIterator pos) noexcept
    {
        GP_ASSERT(
            pos.m_slots == m_slots && pos.m_index < m_highWaterMark && testBit(m_occupancy, pos.m_index),
            "gp::SparseMap::erase(iterator) requires a valid dereferenceable iterator."
        );
        const gp::UInt32 idx = pos.m_index;
        const gp::UInt64 hash = hashKey(m_slots[idx].storage.mutableValue.first);
        unlinkAndFreeSlot(idx, hash);

        Iterator next(m_slots, m_occupancy, m_highWaterMark, idx + 1u);
        next.advanceToNextLive();
        return next;
    }

    /// @brief Removes all entries satisfying `predicate(key, value)`.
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

    /// @brief Reserves slot storage and bucket capacity for at least @p expectedCount entries.
    /// @param[in] expectedCount Minimum live entry capacity.
    /// @return True on success, false if allocator fails.
    bool reserve(const SizeType expectedCount) noexcept
    {
        if (expectedCount == 0u)
        {
            return true;
        }
        if (expectedCount > (std::numeric_limits<gp::UInt32>::max() - 1u)) [[unlikely]]
        {
            return false;
        }
        if (expectedCount > m_slotCapacity)
        {
            if (!growSlotBlock(expectedCount))
            {
                return false;
            }
        }
        const SizeType neededBuckets = normalizeBucketCount(expectedCount);
        if (neededBuckets > m_bucketCount)
        {
            if (!rehashBuckets(neededBuckets))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Rehashes the bucket table to at least @p minBuckets power-of-two buckets without moving slots.
    /// @note Preserves all existing `MapSlotId` handles!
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

    /// @brief Eliminates all sparse holes in O(N) by relocating tail entries into vacant slots, then rebuilds buckets.
    /// @note Invalidates `MapSlotId` handles of relocated entries; preserves zero-hole packing `[0 .. size() - 1]`.
    void compact() noexcept
    {
        if (holeCount() == 0u)
        {
            return;
        }

        if (m_size == 0u)
        {
            m_highWaterMark = 0u;
            m_freeListHead = kInvalidMapSlotIndex;
            if (m_occupancy != nullptr)
            {
                std::memset(m_occupancy, 0, wordCountForBits(m_slotCapacity) * sizeof(BitWord));
            }
            if (m_buckets != nullptr)
            {
                std::memset(m_buckets, 0xFF, m_bucketCount * sizeof(gp::UInt32));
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

        m_freeListHead = kInvalidMapSlotIndex;
        rebuildBucketsInPlace();
    }

    /// @brief Eliminates all sparse holes in O(N) while preserving the relative slot order of all live entries.
    /// @note Invalidates `MapSlotId` handles of shifted entries.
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
        m_freeListHead = kInvalidMapSlotIndex;
        rebuildBucketsInPlace();
    }

    /// @brief Compacts all holes and shrinks slot and bucket buffers to minimal capacity (frees if empty).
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

    /// @brief Destroys all live entries while keeping slot and bucket buffers allocated for reuse.
    void clear() noexcept
    {
        destroyAllLiveSlots();
        m_size = 0u;
        m_highWaterMark = 0u;
        m_freeListHead = kInvalidMapSlotIndex;
        if (m_occupancy != nullptr && m_slotCapacity > 0u)
        {
            std::memset(m_occupancy, 0, wordCountForBits(m_slotCapacity) * sizeof(BitWord));
        }
        if (m_buckets != nullptr && m_bucketCount > 0u)
        {
            std::memset(m_buckets, 0xFF, m_bucketCount * sizeof(gp::UInt32));
        }
    }

    /// @brief Destroys all live entries and deallocates slot and bucket memory.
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
        m_freeListHead = kInvalidMapSlotIndex;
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
        if (slotCap > (std::numeric_limits<SizeType>::max() / sizeof(SlotType)) / 2u) [[unlikely]]
        {
            return 0u;
        }
        const SizeType occOffset = computeOccupancyOffset(slotCap);
        const SizeType occBytes = wordCountForBits(slotCap) * sizeof(BitWord);
        if (occBytes > (std::numeric_limits<SizeType>::max() - occOffset)) [[unlikely]]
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
        const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(ptr);
        const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(m_slots);
        const std::uintptr_t finish = reinterpret_cast<std::uintptr_t>(m_slots + m_highWaterMark);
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
            ::new (static_cast<void*>(&dst->storage.mutableValue))
                MutableValueType(std::move(src->storage.mutableValue));
            gp::memory::destructItem(&src->storage.mutableValue);
        }
    }

    template <typename InKeyArg, typename... InValArgs>
    static GP_FORCEINLINE_HINT void
        constructSlotPayload(SlotType* const slot, InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        if constexpr (sizeof...(InValArgs) == 1u)
        {
            ::new (static_cast<void*>(&slot->storage.mutableValue))
                MutableValueType(std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...);
        }
        else
        {
            ::new (static_cast<void*>(&slot->storage.mutableValue))
                MutableValueType(std::forward<InKeyArg>(key), InValueType(std::forward<InValArgs>(valueArgs)...));
        }
    }

    void destroyAllLiveSlots() noexcept
    {
        if constexpr (
            !gp::concepts::IsTriviallyDestructible<InKeyType> || !gp::concepts::IsTriviallyDestructible<InValueType>
        )
        {
            if (m_size == 0u || m_slots == nullptr || m_occupancy == nullptr)
            {
                return;
            }
            for (gp::UInt32 i = 0u; i < m_highWaterMark; ++i)
            {
                if (testBit(m_occupancy, i))
                {
                    gp::memory::destructItem(&m_slots[i].storage.mutableValue);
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
        std::memset(newOccupancy, 0, newWordCount * sizeof(BitWord));

        if (m_slots != nullptr && m_highWaterMark > 0u)
        {
            const SizeType copyWords = wordCountForBits(static_cast<SizeType>(m_highWaterMark));
            std::memcpy(newOccupancy, m_occupancy, copyWords * sizeof(BitWord));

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
        if (newBucketCount > (std::numeric_limits<SizeType>::max() / sizeof(gp::UInt32))) [[unlikely]]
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
        std::memset(m_buckets, 0xFF, m_bucketCount * sizeof(gp::UInt32));
        if (m_size == 0u)
        {
            return;
        }
        const SizeType mask = m_bucketCount - 1u;
        for (gp::UInt32 i = 0u; i < m_highWaterMark; ++i)
        {
            if (testBit(m_occupancy, i))
            {
                const SizeType bucket = static_cast<SizeType>(hashKey(m_slots[i].storage.mutableValue.first)) & mask;
                m_slots[i].nextInBucket = m_buckets[bucket];
                m_buckets[bucket] = i;
            }
        }
    }

    template <typename InQueryKey>
    [[nodiscard]] gp::UInt32 findFirstSlot(const InQueryKey& key, const gp::UInt64 hash) const noexcept
    {
        if (m_size == 0u || m_bucketCount == 0u)
        {
            return kInvalidMapSlotIndex;
        }
        const SizeType bucket = static_cast<SizeType>(hash) & (m_bucketCount - 1u);
        gp::UInt32 cur = m_buckets[bucket];
        while (cur != kInvalidMapSlotIndex)
        {
            if (m_equal(m_slots[cur].storage.mutableValue.first, key)) [[likely]]
            {
                return cur;
            }
            cur = m_slots[cur].nextInBucket;
        }
        return kInvalidMapSlotIndex;
    }

    [[nodiscard]] bool ensureCapacityForOneMore() noexcept
    {
        if (m_size >= (std::numeric_limits<gp::UInt32>::max() - 1u)) [[unlikely]]
        {
            return false;
        }
        if (m_freeListHead == kInvalidMapSlotIndex && static_cast<SizeType>(m_highWaterMark) == m_slotCapacity)
        {
            const SizeType nextCap = m_slotCapacity == 0u ? 8u : (m_slotCapacity + (m_slotCapacity / 2u) + 4u);
            if (!growSlotBlock(nextCap))
            {
                if (!growSlotBlock(static_cast<SizeType>(m_highWaterMark) + 1u))
                {
                    return false;
                }
            }
        }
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
        return true;
    }

    [[nodiscard]] gp::UInt32 acquireFreeSlotIndex() noexcept
    {
        if (m_freeListHead != kInvalidMapSlotIndex)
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
        while (*link != kInvalidMapSlotIndex)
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
        m_slots[slotIdx].nextInBucket = kInvalidMapSlotIndex;
        m_slots[slotIdx].storage.nextFreeSlot = m_freeListHead;
        m_freeListHead = slotIdx;
        --m_size;
    }

    template <typename InKeyArg, typename... InValArgs>
    gp::UInt32 insertNewSlotWithAliasingGuard(const gp::UInt64 hash, InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        const bool willGrowSlots =
            (m_freeListHead == kInvalidMapSlotIndex) && (static_cast<SizeType>(m_highWaterMark) == m_slotCapacity);
        if (willGrowSlots) [[unlikely]]
        {
            const bool keyAliases = isArgumentAliasingSlots(key);
            bool valAliases = false;
            ((valAliases = valAliases || isArgumentAliasingSlots(valueArgs)), ...);
            if (keyAliases || valAliases) [[unlikely]]
            {
                InKeyType keyCopy(std::forward<InKeyArg>(key));
                InValueType valCopy(std::forward<InValArgs>(valueArgs)...);
                if (!ensureCapacityForOneMore()) [[unlikely]]
                {
                    return kInvalidMapSlotIndex;
                }
                const gp::UInt32 slotIdx = acquireFreeSlotIndex();
                ::new (static_cast<void*>(&m_slots[slotIdx].storage.mutableValue))
                    MutableValueType(std::move(keyCopy), std::move(valCopy));
                linkSlotIntoBucket(slotIdx, hash);
                return slotIdx;
            }
        }

        if (!ensureCapacityForOneMore()) [[unlikely]]
        {
            return kInvalidMapSlotIndex;
        }
        const gp::UInt32 slotIdx = acquireFreeSlotIndex();
        constructSlotPayload(m_slots + slotIdx, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...);
        linkSlotIntoBucket(slotIdx, hash);
        return slotIdx;
    }

    void stealStorageFrom(SparseMapBase& other) noexcept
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
        other.m_freeListHead = kInvalidMapSlotIndex;
    }

    void copyFromOther(const SparseMapBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (ConstIterator it = other.begin(); it != other.end(); ++it)
        {
            const gp::UInt64 hash = hashKey(it.key());
            const gp::UInt32 slotIdx = acquireFreeSlotIndex();
            ::new (static_cast<void*>(&m_slots[slotIdx].storage.mutableValue)) MutableValueType(it.key(), it.value());
            linkSlotIntoBucket(slotIdx, hash);
        }
    }

    void moveElementsFrom(SparseMapBase& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (Iterator it = other.begin(); it != other.end(); ++it)
        {
            const gp::UInt64 hash = hashKey(it.key());
            const gp::UInt32 slotIdx = acquireFreeSlotIndex();
            ::new (static_cast<void*>(&m_slots[slotIdx].storage.mutableValue)) MutableValueType(
                std::move(other.m_slots[it.m_index].storage.mutableValue.first),
                std::move(other.m_slots[it.m_index].storage.mutableValue.second)
            );
            linkSlotIntoBucket(slotIdx, hash);
        }
    }

    void swapBase(SparseMapBase& other) noexcept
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
                std::swap(m_slots, other.m_slots);
                std::swap(m_occupancy, other.m_occupancy);
                std::swap(m_slotCapacity, other.m_slotCapacity);
                std::swap(m_buckets, other.m_buckets);
                std::swap(m_bucketCount, other.m_bucketCount);
                std::swap(m_size, other.m_size);
                std::swap(m_highWaterMark, other.m_highWaterMark);
                std::swap(m_freeListHead, other.m_freeListHead);
                return;
            }
        }
        SparseMapBase temp(std::move(*this));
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
    gp::UInt32 m_freeListHead{ kInvalidMapSlotIndex };
    GP_NO_UNIQUE_ADDRESS InHash m_hash{};
    GP_NO_UNIQUE_ADDRESS InEqual m_equal{};
    GP_NO_UNIQUE_ADDRESS InAllocator m_allocator{};
};

}   // namespace container::detail

/// @brief Handle-stable sparse hash map backed by a contiguous slot pool, `BitWord` occupancy mask, and zero-tombstone
///        bucket chaining (ADR-0062).
/// @details Modeled after Unreal Engine 5's `TMap` / `TSparseArray`. Erasing an entry unlinks it from its hash bucket
///          in O(1) without leaving tombstones or moving any other element, keeping `MapSlotId` handles valid across
///          insertions, rehashes, and erasures until explicit `compact()` or `compactStable()`.
/// @tparam InKeyType Map key type.
/// @tparam InValueType Mapped value type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
class SparseMap : public container::detail::SparseMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, false>
{
    using Base = container::detail::SparseMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, false>;

public:
    using typename Base::AllocatorType;
    using typename Base::ConstIterator;
    using typename Base::ConstPointer;
    using typename Base::ConstReference;
    using typename Base::DifferenceType;
    using typename Base::EqualType;
    using typename Base::HashType;
    using typename Base::Iterator;
    using typename Base::KeyType;
    using typename Base::MappedType;
    using typename Base::MutableValueType;
    using typename Base::Pointer;
    using typename Base::Reference;
    using typename Base::SizeType;
    using typename Base::SlotIdType;
    using typename Base::ValueType;
    using InsertResult = Pair<Iterator, bool>;
    using InsertIdResult = Pair<MapSlotId, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a sparse map from an initializer list (first value wins on duplicates).
    [[nodiscard]] SparseMap(
        const std::initializer_list<MutableValueType> init,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a sparse map from `[first, last)`.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] SparseMap(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Replaces contents with pairs from @p init.
    SparseMap& operator=(const std::initializer_list<MutableValueType> init) noexcept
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
    /// @brief Finds the stable `MapSlotId` for @p key, or `MapSlotId::invalid()` if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT MapSlotId findId(const InKeyType& key) const noexcept
    {
        return MapSlotId(this->findFirstSlot(key, this->hashKey(key)));
    }

    /// @brief Heterogeneous `findId` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MapSlotId findId(const InQueryKey& key) const noexcept
    {
        return MapSlotId(this->findFirstSlot(key, this->hashKey(key)));
    }

    /// @brief Precomputed-hash `findIdByHash` overload.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT MapSlotId
        findIdByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMap::findIdByHash() hash mismatch.");
        return MapSlotId(this->findFirstSlot(key, precomputedHash));
    }

    /// @brief Finds the entry matching @p key.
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

    /// @brief Returns a pointer to the mapped value for @p key, or `nullptr`.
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

    /// @brief Returns a mutable reference to the mapped value for @p key; asserts existence.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InKeyType& key) noexcept
    {
        MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::SparseMap::at() key not found.");
        return *ptr;
    }

    /// @brief Const `at()`.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InKeyType& key) const noexcept
    {
        const MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::SparseMap::at() const key not found.");
        return *ptr;
    }

    /// @brief Heterogeneous `at()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InQueryKey& key) noexcept
    {
        MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::SparseMap::at() heterogeneous key not found.");
        return *ptr;
    }

    /// @brief Heterogeneous const `at()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InQueryKey& key) const noexcept
    {
        const MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::SparseMap::at() const heterogeneous key not found.");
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

    /// @brief Checks whether @p key exists.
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

    /// @brief Counts entries matching @p key (`0` or `1`).
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType count(const InKeyType& key) const noexcept
    {
        return contains(key) ? 1u : 0u;
    }

    /// @brief Heterogeneous `count` (`0` or `1`).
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
        GP_ASSERT(res.first != this->end(), "gp::SparseMap::operator[] allocation failed.");
        return res.first.value();
    }

    /// @brief Move-key `operator[]`.
    [[nodiscard]] MappedType& operator[](InKeyType&& key) noexcept requires std::is_default_constructible_v<InValueType>
    {
        const InsertResult res = tryEmplace(std::move(key));
        GP_ASSERT(res.first != this->end(), "gp::SparseMap::operator[] allocation failed.");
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
        GP_ASSERT(res.first != this->end(), "gp::SparseMap::operator[] heterogeneous allocation failed.");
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
        GP_ASSERT(res.first != this->end(), "gp::SparseMap::findOrAdd() allocation failed.");
        return res.first.value();
    }

    /// @brief Inserts a pair if absent and returns `{ MapSlotId, inserted }`.
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs && ...>
    )
    InsertIdResult emplaceWithId(InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            return InsertIdResult(MapSlotId(existing), false);
        }
        const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(
            hash, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...
        );
        return InsertIdResult(MapSlotId(slotIdx), slotIdx != kInvalidMapSlotIndex);
    }

    /// @brief Inserts a key-value pair if absent and returns `{ MapSlotId, inserted }`.
    template <typename InKeyArg, typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&>
    )
    InsertIdResult insertWithId(InKeyArg&& key, InValArg&& value) noexcept
    {
        return emplaceWithId(std::forward<InKeyArg>(key), std::forward<InValArg>(value));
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

    /// @brief Inserts or assigns the mapped value for @p key.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> && std::is_assignable_v<InValueType&, InValArg &&>
    )
    InsertResult insertOrAssign(const InKeyType& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            this->m_slots[existing].storage.mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(hash, key, std::forward<InValArg>(value));
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
    }

    /// @brief Move-key `insertOrAssign`.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> && std::is_assignable_v<InValueType&, InValArg &&>
    )
    InsertResult insertOrAssign(InKeyType&& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            this->m_slots[existing].storage.mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx =
            this->insertNewSlotWithAliasingGuard(hash, std::move(key), std::forward<InValArg>(value));
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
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
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            this->m_slots[existing].storage.mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(hash, key, std::forward<InValArg>(value));
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
    }

    /// @brief Emplaces a new key-value pair if absent.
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
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx =
            this->insertNewSlotWithAliasingGuard(hash, key, std::forward<InValArgs>(valueArgs)...);
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
    }

    /// @brief Move-key `tryEmplace`.
    template <typename... InValArgs>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    InsertResult tryEmplace(InKeyType&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx =
            this->insertNewSlotWithAliasingGuard(hash, std::move(key), std::forward<InValArgs>(valueArgs)...);
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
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
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx =
            this->insertNewSlotWithAliasingGuard(hash, key, std::forward<InValArgs>(valueArgs)...);
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
    }

    /// @brief Removes the entry matching @p key in O(1) without moving other slots.
    bool erase(const InKeyType& key) noexcept
    {
        return eraseKeyImpl(key);
    }

    /// @brief Heterogeneous `erase`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool erase(const InQueryKey& key) noexcept
    {
        return eraseKeyImpl(key);
    }

    /// @brief Alias for `erase(key)`.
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
    void merge(SparseMap& source) noexcept
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 dstHash = this->hashKey(it.key());
            if (this->findFirstSlot(it.key(), dstHash) == kInvalidMapSlotIndex)
            {
                const gp::UInt32 srcIdx = it.id().index;
                const gp::UInt64 srcHash = source.hashKey(it.key());
                const gp::UInt32 dstIdx = this->insertNewSlotWithAliasingGuard(
                    dstHash,
                    std::move(source.m_slots[srcIdx].storage.mutableValue.first),
                    std::move(source.m_slots[srcIdx].storage.mutableValue.second)
                );
                if (dstIdx == kInvalidMapSlotIndex)
                {
                    return;
                }
                source.unlinkAndFreeSlot(srcIdx, srcHash);
                Iterator next(source.m_slots, source.m_occupancy, source.m_highWaterMark, srcIdx + 1u);
                next.advanceToNextLive();
                it = next;
            }
            else
            {
                ++it;
            }
        }
    }

    /// @brief Exchanges contents with @p other.
    void swap(SparseMap& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent value equality comparison.
    [[nodiscard]] bool operator==(const SparseMap& other) const noexcept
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
        for (ConstIterator it = this->begin(); it != this->end(); ++it)
        {
            const MappedType* const otherVal = other.findPtrImpl(it.key());
            if (otherVal == nullptr || !(*otherVal == it.value()))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Value inequality comparison.
    [[nodiscard]] bool operator!=(const SparseMap& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        return !(*this == other);
    }

private:
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator makeIter(const gp::UInt32 slotIdx) noexcept
    {
        return Iterator(this->m_slots, this->m_occupancy, this->m_highWaterMark, slotIdx);
    }

    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator makeConstIter(const gp::UInt32 slotIdx) const noexcept
    {
        return ConstIterator(this->m_slots, this->m_occupancy, this->m_highWaterMark, slotIdx);
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator findImpl(const InQueryKey& key) noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidMapSlotIndex ? makeIter(slotIdx) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator findImpl(const InQueryKey& key) const noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidMapSlotIndex ? makeConstIter(slotIdx) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtrImpl(const InQueryKey& key) noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidMapSlotIndex ? &this->m_slots[slotIdx].storage.mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtrImpl(const InQueryKey& key) const noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidMapSlotIndex ? &this->m_slots[slotIdx].storage.mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    bool eraseKeyImpl(const InQueryKey& key) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 slotIdx = this->findFirstSlot(key, hash);
        if (slotIdx == kInvalidMapSlotIndex)
        {
            return false;
        }
        this->unlinkAndFreeSlot(slotIdx, hash);
        return true;
    }

    template <typename InQueryKey>
    bool removeAndCopyValueImpl(const InQueryKey& key, MappedType& outValue) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 slotIdx = this->findFirstSlot(key, hash);
        if (slotIdx == kInvalidMapSlotIndex)
        {
            return false;
        }
        outValue = std::move(this->m_slots[slotIdx].storage.mutableValue.second);
        this->unlinkAndFreeSlot(slotIdx, hash);
        return true;
    }
};

/// @brief Handle-stable sparse multi-map permitting duplicate keys via O(1) bucket chaining (ADR-0062).
/// @details Duplicate keys chain directly in the same power-of-two bucket via `nextInBucket`, so `count()`,
///          `forEachKey()`, `findAll()`, and `eraseAll()` walk only colliding entries in one bucket chain.
/// @tparam InKeyType Map key type.
/// @tparam InValueType Mapped value type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
class SparseMultiMap
    : public container::detail::SparseMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, true>
{
    using Base = container::detail::SparseMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, true>;

public:
    using typename Base::AllocatorType;
    using typename Base::ConstIterator;
    using typename Base::ConstPointer;
    using typename Base::ConstReference;
    using typename Base::DifferenceType;
    using typename Base::EqualType;
    using typename Base::HashType;
    using typename Base::Iterator;
    using typename Base::KeyType;
    using typename Base::MappedType;
    using typename Base::MutableValueType;
    using typename Base::Pointer;
    using typename Base::Reference;
    using typename Base::SizeType;
    using typename Base::SlotIdType;
    using typename Base::ValueType;
    using InsertUniqueResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a sparse multi-map from an initializer list (duplicates preserved).
    [[nodiscard]] SparseMultiMap(
        const std::initializer_list<MutableValueType> init,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a sparse multi-map from `[first, last)`.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] SparseMultiMap(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Replaces contents with pairs from @p init.
    SparseMultiMap& operator=(const std::initializer_list<MutableValueType> init) noexcept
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
    /// @brief Finds the stable `MapSlotId` of the first entry matching @p key.
    [[nodiscard]] GP_FORCEINLINE_HINT MapSlotId findId(const InKeyType& key) const noexcept
    {
        return MapSlotId(this->findFirstSlot(key, this->hashKey(key)));
    }

    /// @brief Heterogeneous `findId`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MapSlotId findId(const InQueryKey& key) const noexcept
    {
        return MapSlotId(this->findFirstSlot(key, this->hashKey(key)));
    }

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

    /// @brief Returns a pointer to the first mapped value matching @p key, or `nullptr`.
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

    /// @brief Counts all entries matching @p key along the target bucket chain.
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
    /// @brief Emplaces a new entry (duplicates allowed) and returns its stable `MapSlotId`.
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs && ...>
    )
    MapSlotId emplaceWithId(InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        return MapSlotId(this->insertNewSlotWithAliasingGuard(
            hash, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...
        ));
    }

    /// @brief Inserts a key-value pair (duplicates allowed) and returns its stable `MapSlotId`.
    template <typename InKeyArg, typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&>
    )
    MapSlotId insertWithId(InKeyArg&& key, InValArg&& value) noexcept
    {
        return emplaceWithId(std::forward<InKeyArg>(key), std::forward<InValArg>(value));
    }

    /// @brief Inserts a new pair (duplicates allowed).
    Iterator insert(const MutableValueType& entry) noexcept
    {
        return emplace(entry.first, entry.second);
    }

    /// @brief Move-inserts a new pair.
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
        const gp::UInt32 existing = findExactPairSlot(key, value, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            return InsertUniqueResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx =
            this->insertNewSlotWithAliasingGuard(hash, std::forward<InKeyArg>(key), std::forward<InValArg>(value));
        return slotIdx != kInvalidMapSlotIndex ? InsertUniqueResult(makeIter(slotIdx), true)
                                               : InsertUniqueResult(this->end(), false);
    }

    /// @brief Constructs a new entry in-place (duplicates allowed).
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs && ...>
    )
    Iterator emplace(InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(
            hash, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...
        );
        return slotIdx != kInvalidMapSlotIndex ? makeIter(slotIdx) : this->end();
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
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 slotIdx = findExactPairSlot(key, value, hash);
        if (slotIdx == kInvalidMapSlotIndex)
        {
            return false;
        }
        this->unlinkAndFreeSlot(slotIdx, hash);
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

    /// @brief Removes all entries matching @p key in a single bucket-chain walk.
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
    void merge(SparseMultiMap& source) noexcept
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt32 srcIdx = it.id().index;
            const gp::UInt64 dstHash = this->hashKey(it.key());
            const gp::UInt64 srcHash = source.hashKey(it.key());
            const gp::UInt32 dstIdx = this->insertNewSlotWithAliasingGuard(
                dstHash,
                std::move(source.m_slots[srcIdx].storage.mutableValue.first),
                std::move(source.m_slots[srcIdx].storage.mutableValue.second)
            );
            if (dstIdx == kInvalidMapSlotIndex)
            {
                return;
            }
            source.unlinkAndFreeSlot(srcIdx, srcHash);
            Iterator next(source.m_slots, source.m_occupancy, source.m_highWaterMark, srcIdx + 1u);
            next.advanceToNextLive();
            it = next;
        }
    }

    /// @brief Exchanges contents with @p other.
    void swap(SparseMultiMap& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent multiset value equality comparison.
    [[nodiscard]] bool operator==(const SparseMultiMap& other) const noexcept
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
        for (ConstIterator it = this->begin(); it != this->end(); ++it)
        {
            if (countExactPair(it.key(), it.value()) != other.countExactPair(it.key(), it.value()))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Value inequality comparison.
    [[nodiscard]] bool operator!=(const SparseMultiMap& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        return !(*this == other);
    }

private:
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator makeIter(const gp::UInt32 slotIdx) noexcept
    {
        return Iterator(this->m_slots, this->m_occupancy, this->m_highWaterMark, slotIdx);
    }

    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator makeConstIter(const gp::UInt32 slotIdx) const noexcept
    {
        return ConstIterator(this->m_slots, this->m_occupancy, this->m_highWaterMark, slotIdx);
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator findImpl(const InQueryKey& key) noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidMapSlotIndex ? makeIter(slotIdx) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator findImpl(const InQueryKey& key) const noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidMapSlotIndex ? makeConstIter(slotIdx) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtrImpl(const InQueryKey& key) noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidMapSlotIndex ? &this->m_slots[slotIdx].storage.mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtrImpl(const InQueryKey& key) const noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidMapSlotIndex ? &this->m_slots[slotIdx].storage.mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    [[nodiscard]] gp::UInt32
        findExactPairSlot(const InQueryKey& key, const InValueType& value, const gp::UInt64 hash) const noexcept
    {
        if (this->m_size == 0u || this->m_bucketCount == 0u)
        {
            return kInvalidMapSlotIndex;
        }
        const SizeType bucket = static_cast<SizeType>(hash) & (this->m_bucketCount - 1u);
        gp::UInt32 cur = this->m_buckets[bucket];
        while (cur != kInvalidMapSlotIndex)
        {
            if (this->m_equal(this->m_slots[cur].storage.mutableValue.first, key) &&
                (this->m_slots[cur].storage.mutableValue.second == value))
            {
                return cur;
            }
            cur = this->m_slots[cur].nextInBucket;
        }
        return kInvalidMapSlotIndex;
    }

    [[nodiscard]] SizeType countExactPair(const InKeyType& key, const InValueType& value) const noexcept
    {
        if (this->m_size == 0u || this->m_bucketCount == 0u)
        {
            return 0u;
        }
        const SizeType bucket = static_cast<SizeType>(this->hashKey(key)) & (this->m_bucketCount - 1u);
        gp::UInt32 cur = this->m_buckets[bucket];
        SizeType total = 0u;
        while (cur != kInvalidMapSlotIndex)
        {
            if (this->m_equal(this->m_slots[cur].storage.mutableValue.first, key) &&
                (this->m_slots[cur].storage.mutableValue.second == value))
            {
                ++total;
            }
            cur = this->m_slots[cur].nextInBucket;
        }
        return total;
    }

    template <typename InQueryKey>
    [[nodiscard]] SizeType countImpl(const InQueryKey& key) const noexcept
    {
        if (this->m_size == 0u || this->m_bucketCount == 0u)
        {
            return 0u;
        }
        const SizeType bucket = static_cast<SizeType>(this->hashKey(key)) & (this->m_bucketCount - 1u);
        gp::UInt32 cur = this->m_buckets[bucket];
        SizeType total = 0u;
        while (cur != kInvalidMapSlotIndex)
        {
            if (this->m_equal(this->m_slots[cur].storage.mutableValue.first, key))
            {
                ++total;
            }
            cur = this->m_slots[cur].nextInBucket;
        }
        return total;
    }

    template <typename InQueryKey, typename InCallback>
    SizeType forEachKeyImpl(const InQueryKey& key, InCallback&& callback) noexcept
    {
        if (this->m_size == 0u || this->m_bucketCount == 0u)
        {
            return 0u;
        }
        const SizeType bucket = static_cast<SizeType>(this->hashKey(key)) & (this->m_bucketCount - 1u);
        gp::UInt32 cur = this->m_buckets[bucket];
        SizeType visited = 0u;
        while (cur != kInvalidMapSlotIndex)
        {
            if (this->m_equal(this->m_slots[cur].storage.mutableValue.first, key))
            {
                callback(this->m_slots[cur].storage.mutableValue.second);
                ++visited;
            }
            cur = this->m_slots[cur].nextInBucket;
        }
        return visited;
    }

    template <typename InQueryKey, typename InCallback>
    SizeType forEachKeyImpl(const InQueryKey& key, InCallback&& callback) const noexcept
    {
        if (this->m_size == 0u || this->m_bucketCount == 0u)
        {
            return 0u;
        }
        const SizeType bucket = static_cast<SizeType>(this->hashKey(key)) & (this->m_bucketCount - 1u);
        gp::UInt32 cur = this->m_buckets[bucket];
        SizeType visited = 0u;
        while (cur != kInvalidMapSlotIndex)
        {
            if (this->m_equal(this->m_slots[cur].storage.mutableValue.first, key))
            {
                callback(this->m_slots[cur].storage.mutableValue.second);
                ++visited;
            }
            cur = this->m_slots[cur].nextInBucket;
        }
        return visited;
    }

    template <typename InQueryKey>
    bool eraseOneImpl(const InQueryKey& key) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 slotIdx = this->findFirstSlot(key, hash);
        if (slotIdx == kInvalidMapSlotIndex)
        {
            return false;
        }
        this->unlinkAndFreeSlot(slotIdx, hash);
        return true;
    }

    template <typename InQueryKey>
    SizeType eraseAllImpl(const InQueryKey& key) noexcept
    {
        if (this->m_size == 0u || this->m_bucketCount == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType bucket = static_cast<SizeType>(hash) & (this->m_bucketCount - 1u);
        gp::UInt32* link = &this->m_buckets[bucket];
        SizeType removed = 0u;

        while (*link != kInvalidMapSlotIndex)
        {
            const gp::UInt32 cur = *link;
            if (this->m_equal(this->m_slots[cur].storage.mutableValue.first, key))
            {
                *link = this->m_slots[cur].nextInBucket;
                gp::memory::destructItem(&this->m_slots[cur].storage.mutableValue);
                container::detail::clearBit(this->m_occupancy, cur);
                this->m_slots[cur].nextInBucket = kInvalidMapSlotIndex;
                this->m_slots[cur].storage.nextFreeSlot = this->m_freeListHead;
                this->m_freeListHead = cur;
                --this->m_size;
                ++removed;
            }
            else
            {
                link = &this->m_slots[cur].nextInBucket;
            }
        }

        return removed;
    }
};

/// @brief ADL-discoverable swap overload for `gp::SparseMap`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    SparseMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& lhs,
    SparseMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

/// @brief ADL-discoverable swap overload for `gp::SparseMultiMap`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    SparseMultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& lhs,
    SparseMultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::SparseMap` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::SparseMap<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

/// @brief Opts `gp::SparseMultiMap` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::SparseMultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
