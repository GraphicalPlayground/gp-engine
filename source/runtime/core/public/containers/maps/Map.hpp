// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissGroup.hpp"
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

/// @brief Dual-view flat map slot allowing zero-copy key moves on rehash while exposing immutable keys to callers.
/// @details `value` (`Pair<const Key, Value>`) and `mutableValue` (`Pair<Key, Value>`) share identical size, alignment,
///          and member offsets. Storing entries inside this union lets internal rehash/compaction move non-relocatable
///          or move-only keys without copying while public iterators expose `const Key` to prevent hash corruption.
/// @tparam InKeyType Unqualified map key type.
/// @tparam InValueType Unqualified map value type.
template <typename InKeyType, typename InValueType>
union SwissMapSlot
{
    Pair<const InKeyType, InValueType> value;
    Pair<InKeyType, InValueType> mutableValue;

    /// @brief Uninitialized trivial union constructor; slot lifetime is managed explicitly by control bytes.
    SwissMapSlot() noexcept
    {}

    /// @brief Trivial union destructor; live elements are destroyed explicitly before deallocation.
    ~SwissMapSlot() noexcept
    {}
};

/// @brief Forward iterator traversing live occupied slots inside a flat SwissTable map.
/// @details Uses SIMD `SwissGroup::countLeadingEmptyOrDeleted()` to jump over runs of empty and deleted slots and
///          terminates deterministically at `kSwissCtrlSentinel`.
/// @tparam InKeyType Unqualified key type.
/// @tparam InValueType Unqualified mapped value type.
/// @tparam InIsConst True for `ConstIterator`, false for mutable `Iterator`.
template <typename InKeyType, typename InValueType, bool InIsConst>
class SwissMapIterator
{
    template <typename InK, typename InV, bool InOtherConst>
    friend class SwissMapIterator;

    template <typename InK, typename InV, typename InH, typename InE, typename InA>
    friend class gp::Map;

    template <typename InK, typename InV, typename InH, typename InE, typename InA>
    friend class gp::MultiMap;

public:
    using SlotType = SwissMapSlot<InKeyType, InValueType>;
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
    /// @brief Constructs an unassociated null iterator.
    [[nodiscard]] constexpr SwissMapIterator() noexcept = default;

    /// @brief Implicit conversion from mutable iterator to const iterator.
    /// @tparam InOtherConst Source constness flag (must be `false` when `InIsConst == true`).
    /// @param[in] other Source mutable iterator.
    template <bool InOtherConst>
    requires(InIsConst && !InOtherConst) [[nodiscard]] constexpr SwissMapIterator(
        const SwissMapIterator<InKeyType, InValueType, InOtherConst>& other
    ) noexcept
        : m_ctrl(other.m_ctrl)
        , m_slot(other.m_slot)
    {}

public:
    /// @brief Dereferences the current `Pair<const Key, Value>` entry.
    /// @return Reference to the current key-value pair.
    [[nodiscard]] GP_FORCEINLINE_HINT reference operator*() const noexcept
    {
        GP_ASSERT(m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl), "Cannot dereference end or invalid gp::Map iterator.");
        return m_slot->value;
    }

    /// @brief Returns a pointer to the current `Pair<const Key, Value>` entry.
    /// @return Pointer to the current key-value pair.
    [[nodiscard]] GP_FORCEINLINE_HINT pointer operator->() const noexcept
    {
        GP_ASSERT(m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl), "Cannot dereference end or invalid gp::Map iterator.");
        return &m_slot->value;
    }

    /// @brief Returns an immutable reference to the current entry's key.
    /// @return Const reference to the key.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType& key() const noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl), "Cannot read key() from end or invalid gp::Map iterator."
        );
        return m_slot->mutableValue.first;
    }

    /// @brief Returns a reference to the current entry's mapped value.
    /// @return Reference (or const reference) to the mapped value.
    [[nodiscard]] GP_FORCEINLINE_HINT ValueRefType value() const noexcept
    {
        GP_ASSERT(
            m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl), "Cannot read value() from end or invalid gp::Map iterator."
        );
        return m_slot->mutableValue.second;
    }

    /// @brief Advances the iterator to the next occupied slot (or `end()`).
    /// @return Reference to `*this`.
    GP_FORCEINLINE_HINT SwissMapIterator& operator++() noexcept
    {
        GP_ASSERT(m_ctrl != nullptr && isSwissCtrlFull(*m_ctrl), "Cannot increment end or invalid gp::Map iterator.");
        ++m_ctrl;
        ++m_slot;
        skipEmptyOrDeleted();
        return *this;
    }

    /// @brief Post-increments the iterator, returning its prior position.
    /// @return Copy of the iterator prior to advancing.
    GP_FORCEINLINE_HINT SwissMapIterator operator++(int) noexcept
    {
        const SwissMapIterator copy(*this);
        ++(*this);
        return copy;
    }

    /// @brief Compares two iterators for positional equality.
    /// @tparam InOtherConst Constness of the right-hand iterator.
    /// @param[in] other Right-hand iterator.
    /// @return True if both iterators point to the same control byte.
    template <bool InOtherConst>
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool
        operator==(const SwissMapIterator<InKeyType, InValueType, InOtherConst>& other) const noexcept
    {
        return m_ctrl == other.m_ctrl;
    }

    /// @brief Compares two iterators for positional inequality.
    /// @tparam InOtherConst Constness of the right-hand iterator.
    /// @param[in] other Right-hand iterator.
    /// @return True if iterators point to different control bytes.
    template <bool InOtherConst>
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool
        operator!=(const SwissMapIterator<InKeyType, InValueType, InOtherConst>& other) const noexcept
    {
        return m_ctrl != other.m_ctrl;
    }

private:
    /// @brief Internal constructor from raw control and slot pointers.
    /// @param[in] ctrl Pointer to control byte (occupied slot or `kSwissCtrlSentinel`).
    /// @param[in] slot Matching slot pointer (or past-the-end slot pointer).
    [[nodiscard]] constexpr SwissMapIterator(const SwissCtrl* const ctrl, SlotType* const slot) noexcept
        : m_ctrl(ctrl)
        , m_slot(slot)
    {}

    /// @brief Advances `m_ctrl` and `m_slot` past consecutive `Empty`/`Deleted` bytes using SIMD group scans.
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

}   // namespace container::detail

/// @brief Flat SIMD-probed open-addressed hash map modeled after Google Abseil SwissTable (ADR-0062).
/// @details Allocates a single contiguous block through `InAllocator` containing a 16-byte-aligned control-byte array
///          (`ctrl[0 .. capacity-1]`, sentinel, and mirrored tail) immediately followed by flat key-value slots.
///          Each lookup hashes keys via `InHash` (defaulting to `gp::hashing::hashOf`), matches 16 tags per SIMD
///          instruction on x86-64 SSE2 (8 on ARM64 NEON / portable SWAR), and maintains up to an 87.5% (`7/8`) load
///          factor with triangular group probing and zero-allocation tombstone reclamation.
/// @note Because growth and rehashes relocate the backing buffer, raw pointers, references, and iterators are
///       invalidated on rehash. For stable integer slot handles across erasures use `gp::SparseMap`; for dense
///       hole-free iteration use `gp::CompactMap`.
/// @tparam InKeyType Map key type (cannot be `const` or a reference).
/// @tparam InValueType Mapped value type (cannot be `const` or a reference).
/// @tparam InHash Hasher functor satisfying `gp::container::IsMapHasher<InHash, InKeyType>`.
/// @tparam InEqual Equality functor satisfying `gp::container::IsMapKeyEqual<InEqual, InKeyType>`.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
class Map
{
    static_assert(!gp::concepts::IsConst<InKeyType>, "gp::Map key type InKeyType cannot be const.");
    static_assert(!gp::concepts::IsReference<InKeyType>, "gp::Map key type InKeyType cannot be a reference.");
    static_assert(!gp::concepts::IsConst<InValueType>, "gp::Map value type InValueType cannot be const.");
    static_assert(!gp::concepts::IsReference<InValueType>, "gp::Map value type InValueType cannot be a reference.");
    static_assert(
        gp::container::IsMapHasher<InHash, InKeyType>,
        "gp::Map requires InHash(const InKeyType&) to return an integral digest."
    );
    static_assert(
        gp::container::IsMapKeyEqual<InEqual, InKeyType>,
        "gp::Map requires InEqual(const InKeyType&, const InKeyType&) to return a boolean."
    );
    static_assert(
        gp::concepts::IsAllocator<InAllocator>, "gp::Map requires InAllocator to satisfy gp::concepts::IsAllocator."
    );

    template <typename InK, typename InV, typename InH, typename InE, typename InA>
    friend class Map;

private:
    using CtrlType = container::detail::SwissCtrl;
    using GroupType = container::detail::SwissGroup;
    using SlotType = container::detail::SwissMapSlot<InKeyType, InValueType>;

    static_assert(
        sizeof(Pair<const InKeyType, InValueType>) == sizeof(Pair<InKeyType, InValueType>) &&
            alignof(Pair<const InKeyType, InValueType>) == alignof(Pair<InKeyType, InValueType>),
        "gp::Pair<const K, V> and gp::Pair<K, V> must share identical layout."
    );

    /// @brief Internal probe outcome pairing target slot index with the start offset of its probe group.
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
    using Iterator = container::detail::SwissMapIterator<InKeyType, InValueType, false>;
    using ConstIterator = container::detail::SwissMapIterator<InKeyType, InValueType, true>;
    using InsertResult = Pair<Iterator, bool>;

    /// @brief Number of control bytes probed simultaneously per SIMD step (`16` SSE2, `8` NEON/SWAR).
    static constexpr SizeType kGroupWidth = GroupType::kWidth;

    /// @brief Byte alignment requested from `InAllocator` for the combined control + slot block.
    static constexpr gp::UInt32 kAllocAlignment = static_cast<gp::UInt32>(
        (alignof(SlotType) > kGroupWidth ? alignof(SlotType) : kGroupWidth) > gp::memory::kMinimumAlignment
            ? (alignof(SlotType) > kGroupWidth ? alignof(SlotType) : kGroupWidth)
            : gp::memory::kMinimumAlignment
    );

    /// @brief True when both `InKeyType` and `InValueType` can relocate bitwise via `copyMemory`.
    static constexpr bool kIsSlotRelocatable =
        gp::concepts::IsRelocatable<InKeyType> && gp::concepts::IsRelocatable<InValueType>;

public:
    /// @brief Default constructor. Initializes an empty map with zero heap allocations.
    [[nodiscard]] Map() noexcept = default;

    /// @brief Constructs an empty map bound to a copy of @p allocator.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] explicit Map(const InAllocator& allocator) noexcept requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty map by moving @p allocator.
    /// @param[in,out] allocator Allocator instance to move from.
    [[nodiscard]] explicit Map(InAllocator&& allocator) noexcept requires std::is_move_constructible_v<InAllocator>
        : m_allocator(std::move(allocator))
    {}

    /// @brief Constructs an empty map pre-reserved for at least @p initialElementCount entries.
    /// @param[in] initialElementCount Minimum number of entries to reserve without rehashing.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Key equality comparator instance.
    [[nodiscard]] explicit Map(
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

    /// @brief Constructs an empty map with reserved capacity and an explicit allocator.
    /// @param[in] initialElementCount Minimum number of entries to reserve.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Key equality comparator instance.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] Map(
        const SizeType initialElementCount, const InHash& hash, const InEqual& equal, const InAllocator& allocator
    ) noexcept requires std::is_copy_constructible_v<InAllocator>
        : m_hash(hash)
        , m_equal(equal)
        , m_allocator(allocator)
    {
        if (initialElementCount > 0u)
        {
            (void)reserve(initialElementCount);
        }
    }

    /// @brief Constructs a map populated from an initializer list of key-value pairs.
    /// @details Duplicate keys in @p init keep the first inserted value, matching standard map insertion semantics.
    /// @param[in] init Initializer list of `Pair<Key, Value>` entries.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Key equality comparator instance.
    [[nodiscard]] Map(
        const std::initializer_list<MutableValueType> init,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : m_hash(hash)
        , m_equal(equal)
    {
        if (init.size() > 0u)
        {
            (void)reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a map from an initializer list using an explicit allocator.
    /// @param[in] init Initializer list of key-value pairs.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] Map(const std::initializer_list<MutableValueType> init, const InAllocator& allocator) noexcept
        requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(allocator)
    {
        if (init.size() > 0u)
        {
            (void)reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a map from an iterator range `[first, last)` yielding pair-like elements.
    /// @tparam InInputIt Input iterator type.
    /// @param[in] first Start of source range.
    /// @param[in] last End of source range.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Key equality comparator instance.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] Map(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : m_hash(hash)
        , m_equal(equal)
    {
        insertRange(first, last);
    }

    /// @brief Copy constructor. Duplicates all live entries from @p other.
    /// @param[in] other Source map to copy.
    [[nodiscard]] Map(const Map& other) noexcept
        requires(std::is_copy_constructible_v<InKeyType> && std::is_copy_constructible_v<InValueType>)
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(initCopyAllocator(other.m_allocator))
    {
        copyFromOther(other);
    }

    /// @brief Allocator-extended copy constructor.
    /// @param[in] other Source map to copy.
    /// @param[in] allocator Allocator instance to copy for the new map.
    [[nodiscard]] Map(const Map& other, const InAllocator& allocator) noexcept
        requires(std::is_copy_constructible_v<InKeyType> && std::is_copy_constructible_v<InValueType> &&
                 std::is_copy_constructible_v<InAllocator>)
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(allocator)
    {
        copyFromOther(other);
    }

    /// @brief Move constructor. Steals backing storage in O(1) when allocators are movable and equal.
    /// @param[in,out] other Source map to move from (left valid and empty).
    [[nodiscard]] Map(Map&& other) noexcept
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

    /// @brief Allocator-extended move constructor.
    /// @param[in,out] other Source map to move from.
    /// @param[in] allocator Allocator instance for the new map.
    [[nodiscard]] Map(Map&& other, const InAllocator& allocator) noexcept
        requires std::is_copy_constructible_v<InAllocator>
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

    /// @brief Destructor. Destroys all live key-value entries and releases backing memory.
    ~Map() noexcept
    {
        reset();
    }

public:
    /// @brief Copy assignment operator. Reuses existing storage when capacity is sufficient.
    /// @param[in] other Source map to copy.
    /// @return Reference to `*this`.
    Map& operator=(const Map& other) noexcept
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

        if (other.isEmpty())
        {
            clear();
            return *this;
        }

        clear();
        if (container::detail::swissCapacityToGrowth(m_capacity) < other.m_size)
        {
            if (!reserve(other.m_size))
            {
                return *this;
            }
        }

        for (SizeType i = 0u; i < other.m_capacity; ++i)
        {
            if (container::detail::isSwissCtrlFull(other.m_ctrl[i]))
            {
                const MutableValueType& entry = other.m_slots[i].mutableValue;
                insertUniqueUnsafe(entry.first, entry.second);
            }
        }
        return *this;
    }

    /// @brief Move assignment operator. Steals backing storage in O(1) whenever allocators compare equal.
    /// @param[in,out] other Source map to move from (left valid and empty).
    /// @return Reference to `*this`.
    Map& operator=(Map&& other) noexcept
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

    /// @brief Replaces contents with entries from @p init.
    /// @param[in] init Initializer list of key-value pairs.
    /// @return Reference to `*this`.
    Map& operator=(const std::initializer_list<MutableValueType> init) noexcept
    {
        clear();
        if (init.size() > 0u)
        {
            (void)reserve(init.size());
            insert(init);
        }
        return *this;
    }

public:
    /// @brief Returns a mutable iterator to the first occupied entry, or `end()` if empty.
    /// @return Forward iterator to the first live entry.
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

    /// @brief Returns a const iterator to the first occupied entry, or `end()` if empty.
    /// @return Const forward iterator to the first live entry.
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

    /// @brief Returns a const iterator to the first occupied entry, or `cend()` if empty.
    /// @return Const forward iterator to the first live entry.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cbegin() const noexcept
    {
        return begin();
    }

    /// @brief Returns the past-the-end mutable iterator sentinel.
    /// @return End iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator end() noexcept
    {
        return Iterator(m_ctrl + m_capacity, m_slots + m_capacity);
    }

    /// @brief Returns the past-the-end const iterator sentinel.
    /// @return Const end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator end() const noexcept
    {
        return ConstIterator(m_ctrl + m_capacity, m_slots + m_capacity);
    }

    /// @brief Returns the past-the-end const iterator sentinel.
    /// @return Const end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cend() const noexcept
    {
        return end();
    }

public:
    /// @brief Returns the number of live key-value pairs currently stored.
    /// @return Live entry count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType size() const noexcept
    {
        return m_size;
    }

    /// @brief Checks whether the map contains zero live entries.
    /// @return True if `size() == 0`, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isEmpty() const noexcept
    {
        return m_size == 0u;
    }

    /// @brief Returns the total slot capacity (`2^k - 1`, or `0` when unallocated).
    /// @return Number of physical slots in the flat table.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType capacity() const noexcept
    {
        return m_capacity;
    }

    /// @brief Returns the bucket/slot count (alias for `capacity()`).
    /// @return Number of physical slots in the flat table.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType bucketCount() const noexcept
    {
        return m_capacity;
    }

    /// @brief Returns the maximum number of live entries permitted at the current capacity without rehashing.
    /// @return Growth threshold (`7/8` of `capacity()`).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxElementsBeforeRehash() const noexcept
    {
        return container::detail::swissCapacityToGrowth(m_capacity);
    }

    /// @brief Returns remaining insertions allowed before triggering a rehash or in-place tombstone drop.
    /// @return Remaining growth budget (`m_growthLeft`).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType growthLeft() const noexcept
    {
        return m_growthLeft;
    }

    /// @brief Returns the theoretical maximum number of entries addressable by `SizeType`.
    /// @return Maximum theoretical entry count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxSize() const noexcept
    {
        return (std::numeric_limits<SizeType>::max() / sizeof(SlotType)) / 2u;
    }

    /// @brief Computes the current live load factor (`size() / capacity()`).
    /// @return Load factor in `[0.0f, 0.875f]`, or `0.0f` when unallocated.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::Float32 loadFactor() const noexcept
    {
        if (m_capacity == 0u)
        {
            return 0.0f;
        }
        return static_cast<gp::Float32>(m_size) / static_cast<gp::Float32>(m_capacity);
    }

    /// @brief Returns the maximum SwissTable load factor (`0.875f` = `7/8`).
    /// @return Maximum load factor (`0.875f`).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::Float32 maxLoadFactor() const noexcept
    {
        return 0.875f;
    }

    /// @brief Returns the exact byte size of the currently allocated control + slot buffer (`0` if unallocated).
    /// @return Allocated byte count.
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType getAllocatedSize() const noexcept
    {
        if (m_capacity == 0u)
        {
            return 0u;
        }
        return computeTotalBytes(m_capacity);
    }

    /// @brief Ensures the map can store at least @p expectedElementCount entries without rehashing.
    /// @param[in] expectedElementCount Minimum number of live entries to accommodate.
    /// @return True if capacity is satisfied, false if allocator allocation failed (existing state preserved).
    bool reserve(const SizeType expectedElementCount) noexcept
    {
        if (expectedElementCount <= container::detail::swissCapacityToGrowth(m_capacity))
        {
            if (expectedElementCount > m_size && (expectedElementCount - m_size) > m_growthLeft && m_capacity > 0u)
            {
                dropDeletesWithoutResize();
            }
            return true;
        }

        const SizeType targetCapacity = container::detail::swissNormalizeCapacity(expectedElementCount);
        return rehashToCapacity(targetCapacity);
    }

    /// @brief Rehashes the table to hold at least @p minSlotCapacity physical slots (or reclaims tombstones).
    /// @param[in] minSlotCapacity Minimum requested slot capacity (`0` shrinks to fit current size).
    /// @return True on success, false if requested capacity overflows or allocator allocation failed.
    bool rehash(const SizeType minSlotCapacity) noexcept
    {
        constexpr SizeType kMaxCapacity = (static_cast<SizeType>(1u) << (sizeof(SizeType) * 8u - 1u)) - 1u;
        if (minSlotCapacity > kMaxCapacity) [[unlikely]]
        {
            return false;
        }

        const SizeType requiredForSize = container::detail::swissNormalizeCapacity(m_size);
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

        const SizeType minCapacity = container::detail::swissNormalizeCapacity(m_size);
        if (minCapacity < m_capacity)
        {
            return rehashToCapacity(minCapacity);
        }

        if (m_growthLeft < (container::detail::swissCapacityToGrowth(m_capacity) - m_size))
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
        m_growthLeft = container::detail::swissCapacityToGrowth(m_capacity);
    }

    /// @brief Destroys all live entries and deallocates the backing buffer, returning to the empty sentinel state.
    void reset() noexcept
    {
        if (m_capacity == 0u)
        {
            return;
        }

        destroyAllSlots();
        m_allocator.deallocate(m_ctrl, computeTotalBytes(m_capacity), kAllocAlignment);
        m_ctrl = container::detail::swissEmptyGroupCtrl();
        m_slots = nullptr;
        m_size = 0u;
        m_capacity = 0u;
        m_growthLeft = 0u;
    }

public:
    /// @brief Finds the entry matching @p key.
    /// @param[in] key Key to search for.
    /// @return Iterator to the matching entry, or `end()` if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Finds the entry matching @p key (const overload).
    /// @param[in] key Key to search for.
    /// @return Const iterator to the matching entry, or `end()` if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous zero-allocation lookup for transparent hashers/comparators (e.g., `StringView` on
    ///        `Map<String, V>`).
    /// @tparam InQueryKey External transparent lookup key type.
    /// @param[in] key Query key value.
    /// @return Iterator to the matching entry, or `end()` if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous zero-allocation const lookup.
    /// @tparam InQueryKey External transparent lookup key type.
    /// @param[in] key Query key value.
    /// @return Const iterator to the matching entry, or `end()` if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Returns a pointer to the mapped value for @p key, or `nullptr` if absent.
    /// @param[in] key Key to search for.
    /// @return Pointer to the mapped value, or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InKeyType& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Returns a const pointer to the mapped value for @p key, or `nullptr` if absent.
    /// @param[in] key Key to search for.
    /// @return Const pointer to the mapped value, or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous zero-allocation `findPtr` overload.
    /// @tparam InQueryKey External transparent lookup key type.
    /// @param[in] key Query key value.
    /// @return Pointer to the mapped value, or `nullptr`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InQueryKey& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous zero-allocation const `findPtr` overload.
    /// @tparam InQueryKey External transparent lookup key type.
    /// @param[in] key Query key value.
    /// @return Const pointer to the mapped value, or `nullptr`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Returns a reference to the mapped value for @p key; asserts that @p key exists.
    /// @param[in] key Existing key to look up.
    /// @return Mutable reference to the mapped value.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InKeyType& key) noexcept
    {
        MappedType* const valuePtr = findPtrImpl(key);
        GP_ASSERT(valuePtr != nullptr, "gp::Map::at() key not found.");
        return *valuePtr;
    }

    /// @brief Returns a const reference to the mapped value for @p key; asserts that @p key exists.
    /// @param[in] key Existing key to look up.
    /// @return Const reference to the mapped value.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InKeyType& key) const noexcept
    {
        const MappedType* const valuePtr = findPtrImpl(key);
        GP_ASSERT(valuePtr != nullptr, "gp::Map::at() const key not found.");
        return *valuePtr;
    }

    /// @brief Heterogeneous `at()` lookup; asserts that @p key exists.
    /// @tparam InQueryKey External transparent lookup key type.
    /// @param[in] key Query key value.
    /// @return Mutable reference to the mapped value.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InQueryKey& key) noexcept
    {
        MappedType* const valuePtr = findPtrImpl(key);
        GP_ASSERT(valuePtr != nullptr, "gp::Map::at() heterogeneous key not found.");
        return *valuePtr;
    }

    /// @brief Heterogeneous const `at()` lookup; asserts that @p key exists.
    /// @tparam InQueryKey External transparent lookup key type.
    /// @param[in] key Query key value.
    /// @return Const reference to the mapped value.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InQueryKey& key) const noexcept
    {
        const MappedType* const valuePtr = findPtrImpl(key);
        GP_ASSERT(valuePtr != nullptr, "gp::Map::at() const heterogeneous key not found.");
        return *valuePtr;
    }

    /// @brief Returns a copy of the mapped value for @p key, or @p fallback if absent.
    /// @param[in] key Key to look up.
    /// @param[in] fallback Default value returned when @p key is not present.
    /// @return Copy of the found value or @p fallback.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType
        findOrDefault(const InKeyType& key, const MappedType& fallback = MappedType()) const noexcept
        requires std::is_copy_constructible_v<MappedType>
    {
        const MappedType* const valuePtr = findPtrImpl(key);
        return valuePtr != nullptr ? *valuePtr : fallback;
    }

    /// @brief Heterogeneous `findOrDefault` overload.
    /// @tparam InQueryKey External transparent lookup key type.
    /// @param[in] key Query key value.
    /// @param[in] fallback Default value returned when @p key is not present.
    /// @return Copy of the found value or @p fallback.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        std::is_copy_constructible_v<MappedType>
    ) [[nodiscard]] GP_FORCEINLINE_HINT MappedType
        findOrDefault(const InQueryKey& key, const MappedType& fallback = MappedType()) const noexcept
    {
        const MappedType* const valuePtr = findPtrImpl(key);
        return valuePtr != nullptr ? *valuePtr : fallback;
    }

    /// @brief Checks whether @p key exists in the map.
    /// @param[in] key Key to search for.
    /// @return True if present, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Heterogeneous zero-allocation `contains` overload.
    /// @tparam InQueryKey External transparent lookup key type.
    /// @param[in] key Query key value.
    /// @return True if present, false otherwise.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Counts entries matching @p key (`0` or `1` for unique `gp::Map`).
    /// @param[in] key Key to search for.
    /// @return `1` if found, `0` otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType count(const InKeyType& key) const noexcept
    {
        return contains(key) ? 1u : 0u;
    }

    /// @brief Heterogeneous `count` overload (`0` or `1`).
    /// @tparam InQueryKey External transparent lookup key type.
    /// @param[in] key Query key value.
    /// @return `1` if found, `0` otherwise.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType count(const InQueryKey& key) const noexcept
    {
        return contains(key) ? 1u : 0u;
    }

    /// @brief Looks up @p key using a caller-precomputed 64-bit @p precomputedHash to avoid redundant hashing across
    ///        multi-tier caches.
    /// @note Precondition: @p precomputedHash MUST equal `static_cast<gp::UInt64>(getHash()(key))`.
    /// @tparam InQueryKey Exact key type or transparent lookup key type.
    /// @param[in] precomputedHash Precomputed 64-bit key hash.
    /// @param[in] key Key to locate.
    /// @return Iterator to the matching entry, or `end()` if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(
            precomputedHash == hashKey(key), "gp::Map::findByHash() precomputedHash does not match getHash()(key)."
        );
        if (m_size == 0u)
        {
            return end();
        }
        const SizeType index = findSlotIndex(key, precomputedHash);
        return index != kInvalidSlot ? Iterator(m_ctrl + index, m_slots + index) : end();
    }

    /// @brief Const precomputed-hash lookup returning a `ConstIterator`.
    /// @tparam InQueryKey Exact key type or transparent lookup key type.
    /// @param[in] precomputedHash Precomputed 64-bit key hash.
    /// @param[in] key Key to locate.
    /// @return Const iterator to the matching entry, or `end()` if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(
            precomputedHash == hashKey(key),
            "gp::Map::findByHash() const precomputedHash does not match getHash()(key)."
        );
        if (m_size == 0u)
        {
            return end();
        }
        const SizeType index = findSlotIndex(key, precomputedHash);
        return index != kInvalidSlot ? ConstIterator(m_ctrl + index, m_slots + index) : end();
    }

    /// @brief Precomputed-hash pointer lookup returning `MappedType*` or `nullptr`.
    /// @tparam InQueryKey Exact key type or transparent lookup key type.
    /// @param[in] precomputedHash Precomputed 64-bit key hash.
    /// @param[in] key Key to locate.
    /// @return Pointer to mapped value, or `nullptr` if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(
            precomputedHash == hashKey(key), "gp::Map::findPtrByHash() precomputedHash does not match getHash()(key)."
        );
        if (m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = findSlotIndex(key, precomputedHash);
        return index != kInvalidSlot ? &m_slots[index].mutableValue.second : nullptr;
    }

    /// @brief Const precomputed-hash pointer lookup returning `const MappedType*` or `nullptr`.
    /// @tparam InQueryKey Exact key type or transparent lookup key type.
    /// @param[in] precomputedHash Precomputed 64-bit key hash.
    /// @param[in] key Key to locate.
    /// @return Const pointer to mapped value, or `nullptr` if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT const MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(
            precomputedHash == hashKey(key),
            "gp::Map::findPtrByHash() const precomputedHash does not match getHash()(key)."
        );
        if (m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = findSlotIndex(key, precomputedHash);
        return index != kInvalidSlot ? &m_slots[index].mutableValue.second : nullptr;
    }

    /// @brief Checks membership using a caller-precomputed 64-bit hash.
    /// @tparam InQueryKey Exact key type or transparent lookup key type.
    /// @param[in] precomputedHash Precomputed 64-bit key hash.
    /// @param[in] key Key to locate.
    /// @return True if present, false otherwise.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT bool
        containsByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        return findPtrByHash(precomputedHash, key) != nullptr;
    }

public:
    /// @brief Accesses or default-inserts the mapped value for @p key.
    /// @param[in] key Key to locate or insert.
    /// @return Mutable reference to the mapped value.
    [[nodiscard]] MappedType& operator[](const InKeyType& key) noexcept
        requires std::is_default_constructible_v<InValueType>
    {
        const InsertResult result = tryEmplace(key);
        GP_ASSERT(result.first != end(), "gp::Map::operator[] failed to allocate storage.");
        return result.first.value();
    }

    /// @brief Accesses or default-inserts the mapped value by moving @p key if absent.
    /// @param[in,out] key Rvalue key to locate or insert.
    /// @return Mutable reference to the mapped value.
    [[nodiscard]] MappedType& operator[](InKeyType&& key) noexcept requires std::is_default_constructible_v<InValueType>
    {
        const InsertResult result = tryEmplace(std::move(key));
        GP_ASSERT(result.first != end(), "gp::Map::operator[] failed to allocate storage.");
        return result.first.value();
    }

    /// @brief Heterogeneous `operator[]`; constructs `InKeyType` from @p key only when absent.
    /// @tparam InQueryKey External transparent lookup key type convertible to `InKeyType`.
    /// @param[in] key Query key value.
    /// @return Mutable reference to the mapped value.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> && std::is_default_constructible_v<InValueType>
    )
    [[nodiscard]] MappedType& operator[](const InQueryKey& key) noexcept
    {
        const InsertResult result = tryEmplace(key);
        GP_ASSERT(result.first != end(), "gp::Map::operator[] heterogeneous failed to allocate storage.");
        return result.first.value();
    }

    /// @brief Finds an existing mapped value for @p key or inserts a default-constructed value (Unreal-style helper).
    /// @param[in] key Key to locate or insert.
    /// @return Mutable reference to the existing or newly created mapped value.
    [[nodiscard]] MappedType& findOrAdd(const InKeyType& key) noexcept
        requires std::is_default_constructible_v<InValueType>
    {
        return (*this)[key];
    }

    /// @brief Finds an existing mapped value for @p key or inserts @p defaultValue if absent.
    /// @tparam InValArg Value argument type convertible to `InValueType`.
    /// @param[in] key Key to locate or insert.
    /// @param[in] defaultValue Value inserted only when @p key does not exist.
    /// @return Mutable reference to the existing or newly inserted mapped value.
    template <typename InValArg>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArg&&>
    [[nodiscard]] MappedType& findOrAdd(const InKeyType& key, InValArg&& defaultValue) noexcept
    {
        const InsertResult result = tryEmplace(key, std::forward<InValArg>(defaultValue));
        GP_ASSERT(result.first != end(), "gp::Map::findOrAdd() failed to allocate storage.");
        return result.first.value();
    }

    /// @brief Heterogeneous `findOrAdd` overload; constructs `InKeyType` from @p key only when absent.
    /// @tparam InQueryKey Transparent lookup key type convertible to `InKeyType`.
    /// @param[in] key Transparent query key.
    /// @return Mutable reference to the existing or default-constructed mapped value.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> && std::is_default_constructible_v<InValueType>
    )
    [[nodiscard]] MappedType& findOrAdd(const InQueryKey& key) noexcept
    {
        return (*this)[key];
    }

    /// @brief Heterogeneous `findOrAdd` overload with explicit fallback value.
    /// @tparam InQueryKey Transparent lookup key type convertible to `InKeyType`.
    /// @tparam InValArg Value argument type convertible to `InValueType`.
    /// @param[in] key Transparent query key.
    /// @param[in] defaultValue Value inserted only when @p key is absent.
    /// @return Mutable reference to the existing or newly inserted mapped value.
    template <typename InQueryKey, typename InValArg>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&>
    )
    [[nodiscard]] MappedType& findOrAdd(const InQueryKey& key, InValArg&& defaultValue) noexcept
    {
        const InsertResult result = tryEmplace(key, std::forward<InValArg>(defaultValue));
        GP_ASSERT(result.first != end(), "gp::Map::findOrAdd() heterogeneous failed to allocate storage.");
        return result.first.value();
    }

    /// @brief Inserts a key-value pair if the key is not already present.
    /// @param[in] entry Pair to copy-insert.
    /// @return `Pair<Iterator, bool>` where `second` is true iff insertion occurred.
    InsertResult insert(const MutableValueType& entry) noexcept
    {
        return tryEmplace(entry.first, entry.second);
    }

    /// @brief Move-inserts a key-value pair if the key is not already present.
    /// @param[in,out] entry Pair to move-insert.
    /// @return `Pair<Iterator, bool>` where `second` is true iff insertion occurred.
    InsertResult insert(MutableValueType&& entry) noexcept
    {
        return tryEmplace(std::move(entry.first), std::move(entry.second));
    }

    /// @brief Inserts a key and mapped value if the key is not already present.
    /// @tparam InKeyArg Forwarded key type.
    /// @tparam InValArg Forwarded mapped value type.
    /// @param[in] key Key to insert.
    /// @param[in] value Value to insert if @p key is absent.
    /// @return `Pair<Iterator, bool>` where `second` is true iff insertion occurred.
    template <typename InKeyArg, typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&>
    )
    InsertResult insert(InKeyArg&& key, InValArg&& value) noexcept
    {
        return tryEmplace(std::forward<InKeyArg>(key), std::forward<InValArg>(value));
    }

    /// @brief Inserts all entries from an initializer list (existing keys are left unchanged).
    /// @param[in] init Source initializer list.
    void insert(const std::initializer_list<MutableValueType> init) noexcept
    {
        for (const MutableValueType& entry: init)
        {
            (void)insert(entry);
        }
    }

    /// @brief Inserts all pair-like entries from iterator range `[first, last)`.
    /// @tparam InInputIt Input iterator type.
    /// @param[in] first Start of source range.
    /// @param[in] last End of source range.
    template <typename InInputIt>
    void insertRange(InInputIt first, InInputIt last) noexcept
    {
        for (InInputIt it = first; it != last; ++it)
        {
            (void)tryEmplace((*it).first, (*it).second);
        }
    }

    /// @brief Inserts a new entry if @p key is absent, or assigns @p value to the existing entry.
    /// @tparam InValArg Forwarded value type.
    /// @param[in] key Key to insert or update.
    /// @param[in] value New mapped value.
    /// @return `Pair<Iterator, bool>` where `second` is true if inserted, false if assigned.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> && std::is_assignable_v<InValueType&, InValArg &&>
    )
    InsertResult insertOrAssign(const InKeyType& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        const SizeType existing = findSlotIndex(key, hash);
        if (existing != kInvalidSlot)
        {
            m_slots[existing].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(m_ctrl + existing, m_slots + existing), false);
        }

        return emplaceNewKeyWithAliasingGuard(key, hash, std::forward<InValArg>(value));
    }

    /// @brief Move-key overload of `insertOrAssign`.
    /// @tparam InValArg Forwarded value type.
    /// @param[in,out] key Rvalue key to insert or update.
    /// @param[in] value New mapped value.
    /// @return `Pair<Iterator, bool>` where `second` is true if inserted, false if assigned.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> && std::is_assignable_v<InValueType&, InValArg &&>
    )
    InsertResult insertOrAssign(InKeyType&& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        const SizeType existing = findSlotIndex(key, hash);
        if (existing != kInvalidSlot)
        {
            m_slots[existing].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(m_ctrl + existing, m_slots + existing), false);
        }

        return emplaceNewKeyWithAliasingGuard(std::move(key), hash, std::forward<InValArg>(value));
    }

    /// @brief Heterogeneous `insertOrAssign`; constructs `InKeyType` from @p key only when absent.
    /// @tparam InQueryKey Transparent query key type convertible to `InKeyType`.
    /// @tparam InValArg Forwarded value type.
    /// @param[in] key Transparent query key.
    /// @param[in] value New mapped value.
    /// @return `Pair<Iterator, bool>` where `second` is true if inserted, false if assigned.
    template <typename InQueryKey, typename InValArg>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> && std::is_assignable_v<InValueType&, InValArg &&>
    )
    InsertResult insertOrAssign(const InQueryKey& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        const SizeType existing = findSlotIndex(key, hash);
        if (existing != kInvalidSlot)
        {
            m_slots[existing].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(m_ctrl + existing, m_slots + existing), false);
        }

        return emplaceNewKeyWithAliasingGuard(key, hash, std::forward<InValArg>(value));
    }

    /// @brief Constructs a `Pair<Key, Value>` in-place and inserts it if the key does not already exist.
    /// @tparam InKeyArg Key constructor argument type.
    /// @tparam InValArgs Mapped value constructor argument types.
    /// @param[in] key Key argument.
    /// @param[in] valueArgs Arguments forwarded to construct `MappedType` if absent.
    /// @return `Pair<Iterator, bool>` where `second` is true iff insertion occurred.
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs && ...>
    )
    InsertResult emplace(InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        return tryEmplace(std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...);
    }

    /// @brief Inserts a key-value entry in-place only if @p key is absent, without moving @p key or constructing
    ///        `MappedType` on collision.
    /// @tparam InValArgs Arguments forwarded to construct `MappedType`.
    /// @param[in] key Key to look up or copy-insert.
    /// @param[in] valueArgs Value constructor arguments.
    /// @return `Pair<Iterator, bool>` where `second` is true iff insertion occurred.
    template <typename... InValArgs>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    InsertResult tryEmplace(const InKeyType& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        const SizeType existing = findSlotIndex(key, hash);
        if (existing != kInvalidSlot)
        {
            return InsertResult(Iterator(m_ctrl + existing, m_slots + existing), false);
        }

        return emplaceNewKeyWithAliasingGuard(key, hash, std::forward<InValArgs>(valueArgs)...);
    }

    /// @brief Move-key overload of `tryEmplace`; leaves @p key untouched if it already exists.
    /// @tparam InValArgs Arguments forwarded to construct `MappedType`.
    /// @param[in,out] key Rvalue key moved only if insertion occurs.
    /// @param[in] valueArgs Value constructor arguments.
    /// @return `Pair<Iterator, bool>` where `second` is true iff insertion occurred.
    template <typename... InValArgs>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    InsertResult tryEmplace(InKeyType&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        const SizeType existing = findSlotIndex(key, hash);
        if (existing != kInvalidSlot)
        {
            return InsertResult(Iterator(m_ctrl + existing, m_slots + existing), false);
        }

        return emplaceNewKeyWithAliasingGuard(std::move(key), hash, std::forward<InValArgs>(valueArgs)...);
    }

    /// @brief Heterogeneous `tryEmplace`; constructs `InKeyType` from @p key only when absent.
    /// @tparam InQueryKey Transparent query key type convertible to `InKeyType`.
    /// @tparam InValArgs Arguments forwarded to construct `MappedType`.
    /// @param[in] key Transparent query key.
    /// @param[in] valueArgs Value constructor arguments.
    /// @return `Pair<Iterator, bool>` where `second` is true iff insertion occurred.
    template <typename InQueryKey, typename... InValArgs>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs && ...>
    )
    InsertResult tryEmplace(const InQueryKey& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        const SizeType existing = findSlotIndex(key, hash);
        if (existing != kInvalidSlot)
        {
            return InsertResult(Iterator(m_ctrl + existing, m_slots + existing), false);
        }

        return emplaceNewKeyWithAliasingGuard(key, hash, std::forward<InValArgs>(valueArgs)...);
    }

    /// @brief Erases the entry at @p pos and returns an iterator to the next live entry.
    /// @details Safe to call while iterating (`it = map.erase(it);`). Uses SwissTable tombstone avoidance to write
    ///          `kEmpty` instead of `kDeleted` whenever no probe chain could have crossed @p pos.
    /// @param[in] pos Valid dereferenceable iterator into this map.
    /// @return Iterator following the erased element, or `end()`.
    Iterator erase(const ConstIterator pos) noexcept
    {
        GP_ASSERT(
            pos.m_ctrl != nullptr && pos.m_ctrl >= m_ctrl && pos.m_ctrl < (m_ctrl + m_capacity) &&
                container::detail::isSwissCtrlFull(*pos.m_ctrl),
            "gp::Map::erase(iterator) requires a valid dereferenceable iterator belonging to this map."
        );

        const SizeType index = static_cast<SizeType>(pos.m_ctrl - m_ctrl);
        eraseAtSlot(index);

        Iterator next(m_ctrl + index + 1u, m_slots + index + 1u);
        next.skipEmptyOrDeleted();
        return next;
    }

    /// @brief Removes the entry matching @p key if present.
    /// @param[in] key Key to remove.
    /// @return True if an entry was removed, false if @p key was not found.
    bool erase(const InKeyType& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Heterogeneous zero-allocation `erase` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to remove.
    /// @return True if an entry was removed, false if @p key was not found.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool erase(const InQueryKey& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Engine-style alias for `erase(key)`.
    /// @param[in] key Key to remove.
    /// @return True if an entry was removed, false otherwise.
    bool remove(const InKeyType& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Heterogeneous engine-style alias for `erase(key)`.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to remove.
    /// @return True if an entry was removed, false otherwise.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool remove(const InQueryKey& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Moves the mapped value for @p key into @p outValue and removes the entry if present.
    /// @param[in] key Key to extract.
    /// @param[out] outValue Receives the moved value when @p key is found (untouched if absent).
    /// @return True if found and extracted, false otherwise.
    bool removeAndCopyValue(const InKeyType& key, MappedType& outValue) noexcept
    {
        return removeAndCopyValueImpl(key, outValue);
    }

    /// @brief Heterogeneous `removeAndCopyValue` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Transparent query key to extract.
    /// @param[out] outValue Receives the moved value when @p key is found.
    /// @return True if found and extracted, false otherwise.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool removeAndCopyValue(const InQueryKey& key, MappedType& outValue) noexcept
    {
        return removeAndCopyValueImpl(key, outValue);
    }

    /// @brief Removes all entries satisfying `predicate(key, value)`.
    /// @tparam InPredicate Callable accepting `(const InKeyType&, InValueType&)` and returning `bool`.
    /// @param[in] predicate Filter predicate.
    /// @return Number of entries removed.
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

    /// @brief Transfers all entries from @p source whose keys do not already exist in `*this`.
    /// @details Conflicting keys remain untouched inside @p source; moved keys are erased from @p source.
    /// @param[in,out] source Source map to merge from.
    void merge(Map& source) noexcept
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }

        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 hash = hashKey(it.key());
            if (findSlotIndex(it.key(), hash) == kInvalidSlot)
            {
                const SizeType target = prepareInsertSlot(hash);
                if (target == kInvalidSlot)
                {
                    return;
                }
                ::new (static_cast<void*>(&m_slots[target].mutableValue)) MutableValueType(
                    std::move(it.m_slot->mutableValue.first), std::move(it.m_slot->mutableValue.second)
                );
                commitInsertSlot(target, hash);
                it = source.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    /// @brief Invokes @p callback for every live `(const Key&, Value&)` pair in the map.
    /// @tparam InCallback Callable accepting `(const InKeyType&, InValueType&)`.
    /// @param[in] callback Visitor callback.
    template <typename InCallback>
    void forEach(InCallback&& callback) noexcept
    {
        for (Iterator it = begin(); it != end(); ++it)
        {
            callback(it.key(), it.value());
        }
    }

    /// @brief Invokes @p callback for every live `(const Key&, const Value&)` pair in the map.
    /// @tparam InCallback Callable accepting `(const InKeyType&, const InValueType&)`.
    /// @param[in] callback Const visitor callback.
    template <typename InCallback>
    void forEach(InCallback&& callback) const noexcept
    {
        for (ConstIterator it = begin(); it != end(); ++it)
        {
            callback(it.key(), it.value());
        }
    }

    /// @brief Exchanges contents with @p other in O(1) when allocators compare equal and are movable.
    /// @param[in,out] other Map to swap with.
    void swap(Map& other) noexcept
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
                std::swap(m_ctrl, other.m_ctrl);
                std::swap(m_slots, other.m_slots);
                std::swap(m_size, other.m_size);
                std::swap(m_capacity, other.m_capacity);
                std::swap(m_growthLeft, other.m_growthLeft);
                return;
            }
        }

        Map temp(std::move(*this));
        *this = std::move(other);
        other = std::move(temp);
    }

public:
    /// @brief Returns a mutable reference to the bound allocator.
    /// @return Reference to `m_allocator`.
    [[nodiscard]] GP_FORCEINLINE_HINT AllocatorType& getAllocator() noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the bound allocator.
    /// @return Const reference to `m_allocator`.
    [[nodiscard]] GP_FORCEINLINE_HINT const AllocatorType& getAllocator() const noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the key hasher functor.
    /// @return Const reference to `m_hash`.
    [[nodiscard]] GP_FORCEINLINE_HINT const HashType& getHash() const noexcept
    {
        return m_hash;
    }

    /// @brief Returns a const reference to the key equality comparator.
    /// @return Const reference to `m_equal`.
    [[nodiscard]] GP_FORCEINLINE_HINT const EqualType& getEqual() const noexcept
    {
        return m_equal;
    }

    /// @brief Order-independent value equality comparison between two maps.
    /// @param[in] other Map to compare against.
    /// @return True iff both maps have identical size and equal mapped values for every key.
    [[nodiscard]] bool operator==(const Map& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        if (this == &other)
        {
            return true;
        }
        if (m_size != other.m_size)
        {
            return false;
        }
        for (ConstIterator it = begin(); it != end(); ++it)
        {
            const MappedType* const otherVal = other.findPtrImpl(it.key());
            if (otherVal == nullptr || !(*otherVal == it.value()))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Order-independent value inequality comparison.
    /// @param[in] other Map to compare against.
    /// @return True iff `*this` and @p other differ in size, keys, or mapped values.
    [[nodiscard]] bool operator!=(const Map& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        return !(*this == other);
    }

private:
    static constexpr SizeType kInvalidSlot = static_cast<SizeType>(-1);

    /// @brief Helper returning a copied allocator when copy-constructible, or default-constructed otherwise (SBO).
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

    /// @brief Computes byte offset of the aligned `SlotType[]` array inside a single control+slot allocation.
    /// @param[in] capacity Power-of-two minus one slot count (`> 0`).
    /// @return Aligned byte offset from `m_ctrl`.
    [[nodiscard]] static constexpr SizeType computeSlotsOffset(const SizeType capacity) noexcept
    {
        const SizeType ctrlBytes = capacity + kGroupWidth;
        const gp::UInt64 aligned =
            gp::memory::align(static_cast<gp::UInt64>(ctrlBytes), static_cast<gp::UInt64>(alignof(SlotType)));
        return static_cast<SizeType>(aligned);
    }

    /// @brief Computes total byte size of the single allocation for @p capacity slots (`0` on overflow).
    /// @param[in] capacity Power-of-two minus one slot count (`> 0`).
    /// @return Total allocation size in bytes, or `0` on integer overflow.
    [[nodiscard]] static constexpr SizeType computeTotalBytes(const SizeType capacity) noexcept
    {
        const SizeType slotsOffset = computeSlotsOffset(capacity);
        if (capacity > (std::numeric_limits<SizeType>::max() - slotsOffset) / sizeof(SlotType)) [[unlikely]]
        {
            return 0u;
        }
        return slotsOffset + (capacity * sizeof(SlotType));
    }

    /// @brief Computes a 64-bit hash for any key accepted by `m_hash`.
    /// @tparam InQueryKey Key type.
    /// @param[in] key Key value.
    /// @return 64-bit digest.
    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT gp::UInt64 hashKey(const InQueryKey& key) const noexcept
    {
        return static_cast<gp::UInt64>(m_hash(key));
    }

    /// @brief Checks whether raw address @p ptr lies within `[m_slots, m_slots + m_capacity)`.
    /// @param[in] ptr Candidate pointer.
    /// @return True if @p ptr aliases live slot storage in this map.
    [[nodiscard]] GP_FORCEINLINE_HINT bool isAddressInSlots(const void* const ptr) const noexcept
    {
        if (m_slots == nullptr || m_capacity == 0u)
        {
            return false;
        }
        const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(ptr);
        const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(m_slots);
        const std::uintptr_t finish = reinterpret_cast<std::uintptr_t>(m_slots + m_capacity);
        return addr >= start && addr < finish;
    }

    /// @brief Checks whether argument @p arg (or the character buffer referenced by a string view/pointer) aliases
    ///        live slot memory inside `[m_slots, m_slots + m_capacity)`.
    /// @tparam InArg Candidate argument type.
    /// @param[in] arg Candidate argument reference.
    /// @return True if @p arg or its referenced buffer lies inside this map's slot array.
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

    /// @brief Computes salted primary probe offset `H1` to decorrelate bucket chains across distinct map instances.
    /// @param[in] hash 64-bit key hash.
    /// @return Salted H1 index prior to capacity masking.
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType saltedH1(const gp::UInt64 hash) const noexcept
    {
        const SizeType salt = static_cast<SizeType>(reinterpret_cast<std::uintptr_t>(m_ctrl) >> 12u);
        return container::detail::swissH1(hash) ^ salt;
    }

    /// @brief Writes control byte @p tag at @p index and mirrors it into the tail wraparound zone when needed.
    /// @param[in] index Slot index in `[0, m_capacity - 1]`.
    /// @param[in] tag Control byte value (`H2`, `kEmpty`, or `kDeleted`).
    GP_FORCEINLINE_HINT void setCtrl(const SizeType index, const CtrlType tag) noexcept
    {
        m_ctrl[index] = tag;
        if (index < (kGroupWidth - 1u))
        {
            m_ctrl[index + m_capacity + 1u] = tag;
        }
    }

    /// @brief Initializes all control bytes to `kEmpty`, sets `ctrl[m_capacity] = kSentinel`, and mirrors the tail.
    void resetCtrlArray() noexcept
    {
        std::memset(m_ctrl, static_cast<int>(container::detail::kSwissCtrlEmpty), m_capacity + kGroupWidth);
        m_ctrl[m_capacity] = container::detail::kSwissCtrlSentinel;
    }

    /// @brief Destroys all live `SlotType` elements without deallocating storage.
    void destroyAllSlots() noexcept
    {
        if constexpr (
            !gp::concepts::IsTriviallyDestructible<InKeyType> || !gp::concepts::IsTriviallyDestructible<InValueType>
        )
        {
            if (m_size == 0u)
            {
                return;
            }
            for (SizeType i = 0u; i < m_capacity; ++i)
            {
                if (container::detail::isSwissCtrlFull(m_ctrl[i]))
                {
                    gp::memory::destructItem(&m_slots[i].mutableValue);
                }
            }
        }
    }

    /// @brief Relocates a live entry from @p src into uninitialized @p dst and ends @p src's lifetime.
    /// @param[out] dst Uninitialized destination slot.
    /// @param[in,out] src Live source slot.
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

    /// @brief Exchanges two live slots without requiring copy/move assignment operators.
    /// @param[in,out] a First live slot.
    /// @param[in,out] b Second live slot.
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

    /// @brief Probes for an existing key using SIMD control-group matching and triangular group probing.
    /// @tparam InQueryKey Key type accepted by `m_equal`.
    /// @param[in] key Key to locate.
    /// @param[in] hash Precomputed 64-bit hash of @p key.
    /// @return Slot index in `[0, m_capacity - 1]`, or `kInvalidSlot` if absent.
    template <typename InQueryKey>
    [[nodiscard]] SizeType findSlotIndex(const InQueryKey& key, const gp::UInt64 hash) const noexcept
    {
        if (m_size == 0u)
        {
            return kInvalidSlot;
        }

        const CtrlType h2 = container::detail::swissH2(hash);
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

    /// @brief Finds the first `Empty` or `Deleted` slot along the triangular probe sequence for @p hash.
    /// @param[in] hash 64-bit key hash.
    /// @return Target slot index and the starting offset of the group containing it.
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
                const SizeType target = (offset + available.lowestBitSet()) & m_capacity;
                return FindInsertResult{ target, offset };
            }

            step += kGroupWidth;
            offset = (offset + step) & m_capacity;
        }
    }

    /// @brief Ensures at least one growth slot is available and returns the destination index for a new key.
    /// @param[in] hash 64-bit hash of the key to insert.
    /// @return Valid slot index, or `kInvalidSlot` if allocator memory is exhausted.
    [[nodiscard]] SizeType prepareInsertSlot(const gp::UInt64 hash) noexcept
    {
        if (m_growthLeft == 0u) [[unlikely]]
        {
            if (m_capacity == 0u)
            {
                if (!rehashToCapacity(container::detail::swissNormalizeCapacity(1u)))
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
                    if (m_size < container::detail::swissCapacityToGrowth(m_capacity))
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

    /// @brief Commits a newly constructed slot at @p index by updating control bytes, `m_size`, and `m_growthLeft`.
    /// @param[in] index Destination slot index returned by `prepareInsertSlot`.
    /// @param[in] hash 64-bit hash of the inserted key.
    GP_FORCEINLINE_HINT void commitInsertSlot(const SizeType index, const gp::UInt64 hash) noexcept
    {
        if (container::detail::isSwissCtrlEmpty(m_ctrl[index]))
        {
            --m_growthLeft;
        }
        setCtrl(index, container::detail::swissH2(hash));
        ++m_size;
    }

    /// @brief Inserts a known-unique key-value pair into an already-sized table (used by copy construction).
    /// @param[in] key Key to copy-construct.
    /// @param[in] value Value to copy-construct.
    void insertUniqueUnsafe(const InKeyType& key, const InValueType& value) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        const SizeType target = findFirstNonFullSlot(hash).index;
        ::new (static_cast<void*>(&m_slots[target].mutableValue)) MutableValueType(key, value);
        commitInsertSlot(target, hash);
    }

    /// @brief Guards against key or value arguments aliasing `m_slots` before a growth/rehash, then constructs the
    ///        new entry in-place.
    /// @tparam InKeyArg Key argument type.
    /// @tparam InValArgs Mapped value argument types.
    /// @param[in] key Key argument.
    /// @param[in] hash Precomputed 64-bit hash of @p key.
    /// @param[in] valueArgs Mapped value constructor arguments.
    /// @return `Pair<Iterator, bool>` (`{ end(), false }` only if fixed allocator allocation fails).
    /// @brief Constructs a `Pair<Key, Value>` inside uninitialized @p slot for 0, 1, or N value arguments.
    /// @tparam InKeyArg Key argument type.
    /// @tparam InValArgs Mapped value constructor argument types.
    /// @param[out] slot Uninitialized destination slot.
    /// @param[in] key Key argument.
    /// @param[in] valueArgs Value constructor arguments.
    template <typename InKeyArg, typename... InValArgs>
    static GP_FORCEINLINE_HINT void
        constructSlotEntry(SlotType* const slot, InKeyArg&& key, InValArgs&&... valueArgs) noexcept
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

    template <typename InKeyArg, typename... InValArgs>
    InsertResult
        emplaceNewKeyWithAliasingGuard(InKeyArg&& key, const gp::UInt64 hash, InValArgs&&... valueArgs) noexcept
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
                    return InsertResult(end(), false);
                }
                ::new (static_cast<void*>(&m_slots[target].mutableValue))
                    MutableValueType(std::move(keyCopy), std::move(valueCopy));
                commitInsertSlot(target, hash);
                return InsertResult(Iterator(m_ctrl + target, m_slots + target), true);
            }
        }

        const SizeType target = prepareInsertSlot(hash);
        if (target == kInvalidSlot) [[unlikely]]
        {
            return InsertResult(end(), false);
        }

        constructSlotEntry(m_slots + target, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...);
        commitInsertSlot(target, hash);
        return InsertResult(Iterator(m_ctrl + target, m_slots + target), true);
    }

    /// @brief Reallocates the table to @p newCapacity (`2^k - 1`) and relocates all live entries.
    /// @param[in] newCapacity Target power-of-two minus one slot count (`>= kGroupWidth - 1`).
    /// @return True on success, false if `m_allocator.allocate()` returns `nullptr` (existing table preserved).
    bool rehashToCapacity(const SizeType newCapacity) noexcept
    {
        GP_ASSERT(
            newCapacity >= (kGroupWidth - 1u) && ((newCapacity & (newCapacity + 1u)) == 0u),
            "gp::Map::rehashToCapacity requires newCapacity == 2^k - 1 >= kGroupWidth - 1."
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
                if (container::detail::isSwissCtrlFull(oldCtrl[i]))
                {
                    const gp::UInt64 hash = hashKey(oldSlots[i].mutableValue.first);
                    const SizeType target = findFirstNonFullSlot(hash).index;
                    setCtrl(target, container::detail::swissH2(hash));
                    relocateSlot(m_slots + target, oldSlots + i);
                }
            }

            m_allocator.deallocate(oldCtrl, computeTotalBytes(oldCapacity), kAllocAlignment);
        }

        m_growthLeft = container::detail::swissCapacityToGrowth(m_capacity) - m_size;
        return true;
    }

    /// @brief Reclaims all `kDeleted` tombstones in-place without allocating memory.
    /// @details Converts `Empty`/`Deleted` -> `Empty` and `Full` -> `Deleted` via SIMD, then re-homes every live slot
    ///          into its optimal probe group (leaving entries already in their optimal group untouched).
    void dropDeletesWithoutResize() noexcept
    {
        for (SizeType i = 0u; i <= m_capacity; i += kGroupWidth)
        {
            GroupType(m_ctrl + i).convertSpecialToEmptyAndFullToDeleted(m_ctrl + i);
        }

        m_ctrl[m_capacity] = container::detail::kSwissCtrlSentinel;
        std::memcpy(m_ctrl + m_capacity + 1u, m_ctrl, kGroupWidth - 1u);

        SizeType i = 0u;
        while (i < m_capacity)
        {
            if (m_ctrl[i] != container::detail::kSwissCtrlDeleted)
            {
                ++i;
                continue;
            }

            const gp::UInt64 hash = hashKey(m_slots[i].mutableValue.first);
            const FindInsertResult target = findFirstNonFullSlot(hash);
            const CtrlType h2 = container::detail::swissH2(hash);

            const bool sameProbeGroup = ((i - target.groupOffset) & m_capacity) < kGroupWidth;
            if (sameProbeGroup)
            {
                setCtrl(i, h2);
                ++i;
            }
            else if (container::detail::isSwissCtrlEmpty(m_ctrl[target.index]))
            {
                setCtrl(target.index, h2);
                relocateSlot(m_slots + target.index, m_slots + i);
                setCtrl(i, container::detail::kSwissCtrlEmpty);
                ++i;
            }
            else
            {
                setCtrl(target.index, h2);
                swapSlots(m_slots + i, m_slots + target.index);
            }
        }

        m_growthLeft = container::detail::swissCapacityToGrowth(m_capacity) - m_size;
    }

    /// @brief Destroys the entry at @p index and updates its control byte with tombstone avoidance.
    /// @param[in] index Occupied slot index in `[0, m_capacity - 1]`.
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
            setCtrl(index, container::detail::kSwissCtrlEmpty);
            ++m_growthLeft;
        }
        else
        {
            setCtrl(index, container::detail::kSwissCtrlDeleted);
        }
    }

    /// @brief Shared lookup implementation returning a mutable `Iterator`.
    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator findImpl(const InQueryKey& key) noexcept
    {
        if (m_size == 0u)
        {
            return end();
        }
        const SizeType index = findSlotIndex(key, hashKey(key));
        return index != kInvalidSlot ? Iterator(m_ctrl + index, m_slots + index) : end();
    }

    /// @brief Shared const lookup implementation returning a `ConstIterator`.
    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator findImpl(const InQueryKey& key) const noexcept
    {
        if (m_size == 0u)
        {
            return end();
        }
        const SizeType index = findSlotIndex(key, hashKey(key));
        return index != kInvalidSlot ? ConstIterator(m_ctrl + index, m_slots + index) : end();
    }

    /// @brief Shared pointer lookup implementation.
    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtrImpl(const InQueryKey& key) noexcept
    {
        if (m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = findSlotIndex(key, hashKey(key));
        return index != kInvalidSlot ? &m_slots[index].mutableValue.second : nullptr;
    }

    /// @brief Shared const pointer lookup implementation.
    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtrImpl(const InQueryKey& key) const noexcept
    {
        if (m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = findSlotIndex(key, hashKey(key));
        return index != kInvalidSlot ? &m_slots[index].mutableValue.second : nullptr;
    }

    /// @brief Shared key-based erasure implementation.
    template <typename InQueryKey>
    bool eraseImpl(const InQueryKey& key) noexcept
    {
        if (m_size == 0u)
        {
            return false;
        }
        const SizeType index = findSlotIndex(key, hashKey(key));
        if (index == kInvalidSlot)
        {
            return false;
        }
        eraseAtSlot(index);
        return true;
    }

    /// @brief Shared extract-and-remove implementation.
    template <typename InQueryKey>
    bool removeAndCopyValueImpl(const InQueryKey& key, MappedType& outValue) noexcept
    {
        if (m_size == 0u)
        {
            return false;
        }
        const SizeType index = findSlotIndex(key, hashKey(key));
        if (index == kInvalidSlot)
        {
            return false;
        }
        outValue = std::move(m_slots[index].mutableValue.second);
        eraseAtSlot(index);
        return true;
    }

    /// @brief Steals internal control/slot pointers from @p other and resets @p other to the empty sentinel.
    void stealStorageFrom(Map& other) noexcept
    {
        m_ctrl = other.m_ctrl;
        m_slots = other.m_slots;
        m_size = other.m_size;
        m_capacity = other.m_capacity;
        m_growthLeft = other.m_growthLeft;

        other.m_ctrl = container::detail::swissEmptyGroupCtrl();
        other.m_slots = nullptr;
        other.m_size = 0u;
        other.m_capacity = 0u;
        other.m_growthLeft = 0u;
    }

    /// @brief Copies all live entries from @p other into a fresh table.
    void copyFromOther(const Map& other) noexcept
    {
        if (other.isEmpty())
        {
            return;
        }
        if (!reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_capacity; ++i)
        {
            if (container::detail::isSwissCtrlFull(other.m_ctrl[i]))
            {
                const MutableValueType& entry = other.m_slots[i].mutableValue;
                insertUniqueUnsafe(entry.first, entry.second);
            }
        }
    }

    /// @brief Moves all live entries from @p other into `*this` (used when allocators are unequal or non-movable).
    void moveElementsFrom(Map& other) noexcept
    {
        if (other.isEmpty())
        {
            return;
        }
        if (!reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_capacity; ++i)
        {
            if (container::detail::isSwissCtrlFull(other.m_ctrl[i]))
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

private:
    CtrlType* m_ctrl{ container::detail::swissEmptyGroupCtrl() };
    SlotType* m_slots{ nullptr };
    SizeType m_size{ 0u };
    SizeType m_capacity{ 0u };
    SizeType m_growthLeft{ 0u };
    GP_NO_UNIQUE_ADDRESS InHash m_hash{};
    GP_NO_UNIQUE_ADDRESS InEqual m_equal{};
    GP_NO_UNIQUE_ADDRESS InAllocator m_allocator{};
};

/// @brief ADL-discoverable swap overload for `gp::Map`.
/// @tparam InKeyType Map key type.
/// @tparam InValueType Mapped value type.
/// @tparam InHash Hasher functor type.
/// @tparam InEqual Equality comparator type.
/// @tparam InAllocator Engine allocator type.
/// @param[in,out] lhs First map.
/// @param[in,out] rhs Second map.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    Map<InKeyType, InValueType, InHash, InEqual, InAllocator>& lhs,
    Map<InKeyType, InValueType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

/// @brief Flat SIMD-probed open-addressed multi-map permitting duplicate keys (ADR-0062).
/// @details Shares the single-allocation SwissTable control-byte layout and SIMD probing engine of `gp::Map`.
///          Insertions always allocate a fresh slot along the triangular probe sequence without rejecting duplicates,
///          while `count()`, `forEachKey()`, `findAll()`, and `eraseAll()` probe until a group contains `kEmpty`.
/// @tparam InKeyType Map key type (cannot be `const` or a reference).
/// @tparam InValueType Mapped value type (cannot be `const` or a reference).
/// @tparam InHash Hasher functor satisfying `gp::container::IsMapHasher<InHash, InKeyType>`.
/// @tparam InEqual Equality functor satisfying `gp::container::IsMapKeyEqual<InEqual, InKeyType>`.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
class MultiMap
{
    static_assert(!gp::concepts::IsConst<InKeyType>, "gp::MultiMap key type InKeyType cannot be const.");
    static_assert(!gp::concepts::IsReference<InKeyType>, "gp::MultiMap key type InKeyType cannot be a reference.");
    static_assert(!gp::concepts::IsConst<InValueType>, "gp::MultiMap value type InValueType cannot be const.");
    static_assert(
        !gp::concepts::IsReference<InValueType>, "gp::MultiMap value type InValueType cannot be a reference."
    );
    static_assert(
        gp::container::IsMapHasher<InHash, InKeyType>,
        "gp::MultiMap requires InHash(const InKeyType&) to return an integral digest."
    );
    static_assert(
        gp::container::IsMapKeyEqual<InEqual, InKeyType>,
        "gp::MultiMap requires InEqual(const InKeyType&, const InKeyType&) to return a boolean."
    );
    static_assert(
        gp::concepts::IsAllocator<InAllocator>,
        "gp::MultiMap requires InAllocator to satisfy gp::concepts::IsAllocator."
    );

    template <typename InK, typename InV, typename InH, typename InE, typename InA>
    friend class MultiMap;

private:
    using CtrlType = container::detail::SwissCtrl;
    using GroupType = container::detail::SwissGroup;
    using SlotType = container::detail::SwissMapSlot<InKeyType, InValueType>;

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
    using Iterator = container::detail::SwissMapIterator<InKeyType, InValueType, false>;
    using ConstIterator = container::detail::SwissMapIterator<InKeyType, InValueType, true>;
    using InsertUniqueResult = Pair<Iterator, bool>;

    static constexpr SizeType kGroupWidth = GroupType::kWidth;
    static constexpr gp::UInt32 kAllocAlignment = static_cast<gp::UInt32>(
        (alignof(SlotType) > kGroupWidth ? alignof(SlotType) : kGroupWidth) > gp::memory::kMinimumAlignment
            ? (alignof(SlotType) > kGroupWidth ? alignof(SlotType) : kGroupWidth)
            : gp::memory::kMinimumAlignment
    );
    static constexpr bool kIsSlotRelocatable =
        gp::concepts::IsRelocatable<InKeyType> && gp::concepts::IsRelocatable<InValueType>;

public:
    /// @brief Default constructor. Initializes an empty multi-map with zero allocations.
    [[nodiscard]] MultiMap() noexcept = default;

    /// @brief Constructs an empty multi-map bound to a copy of @p allocator.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] explicit MultiMap(const InAllocator& allocator) noexcept
        requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty multi-map by moving @p allocator.
    /// @param[in,out] allocator Allocator instance to move from.
    [[nodiscard]] explicit MultiMap(InAllocator&& allocator) noexcept requires std::is_move_constructible_v<InAllocator>
        : m_allocator(std::move(allocator))
    {}

    /// @brief Constructs an empty multi-map pre-reserved for @p initialElementCount entries.
    /// @param[in] initialElementCount Minimum entries to reserve.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] explicit MultiMap(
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

    /// @brief Constructs a multi-map from an initializer list, preserving all duplicate keys.
    /// @param[in] init Source key-value pairs.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] MultiMap(
        const std::initializer_list<MutableValueType> init,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : m_hash(hash)
        , m_equal(equal)
    {
        if (init.size() > 0u)
        {
            (void)reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a multi-map from an iterator range `[first, last)`.
    /// @tparam InInputIt Input iterator type.
    /// @param[in] first Start of source range.
    /// @param[in] last End of source range.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] MultiMap(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : m_hash(hash)
        , m_equal(equal)
    {
        insertRange(first, last);
    }

    /// @brief Copy constructor.
    /// @param[in] other Source multi-map to copy.
    [[nodiscard]] MultiMap(const MultiMap& other) noexcept
        requires(std::is_copy_constructible_v<InKeyType> && std::is_copy_constructible_v<InValueType>)
        : m_hash(other.m_hash)
        , m_equal(other.m_equal)
        , m_allocator(initCopyAllocator(other.m_allocator))
    {
        copyFromOther(other);
    }

    /// @brief Move constructor.
    /// @param[in,out] other Source multi-map to move from.
    [[nodiscard]] MultiMap(MultiMap&& other) noexcept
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
    ~MultiMap() noexcept
    {
        reset();
    }

public:
    /// @brief Copy assignment operator.
    /// @param[in] other Source multi-map to copy.
    /// @return Reference to `*this`.
    MultiMap& operator=(const MultiMap& other) noexcept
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
        if (!other.isEmpty())
        {
            if (container::detail::swissCapacityToGrowth(m_capacity) < other.m_size)
            {
                if (!reserve(other.m_size))
                {
                    return *this;
                }
            }
            for (SizeType i = 0u; i < other.m_capacity; ++i)
            {
                if (container::detail::isSwissCtrlFull(other.m_ctrl[i]))
                {
                    const MutableValueType& entry = other.m_slots[i].mutableValue;
                    insertPresizedUnsafe(entry.first, entry.second);
                }
            }
        }
        return *this;
    }

    /// @brief Move assignment operator.
    /// @param[in,out] other Source multi-map to move from.
    /// @return Reference to `*this`.
    MultiMap& operator=(MultiMap&& other) noexcept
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

    /// @brief Replaces contents with all pairs from @p init.
    /// @param[in] init Initializer list of key-value pairs.
    /// @return Reference to `*this`.
    MultiMap& operator=(const std::initializer_list<MutableValueType> init) noexcept
    {
        clear();
        if (init.size() > 0u)
        {
            (void)reserve(init.size());
            insert(init);
        }
        return *this;
    }

public:
    /// @brief Returns a mutable iterator to the first occupied entry.
    /// @return Forward iterator to the first live entry, or `end()`.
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

    /// @brief Returns a const iterator to the first occupied entry.
    /// @return Const forward iterator to the first live entry, or `end()`.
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
    /// @return Const forward iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cbegin() const noexcept
    {
        return begin();
    }

    /// @brief Returns the past-the-end mutable iterator.
    /// @return End iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator end() noexcept
    {
        return Iterator(m_ctrl + m_capacity, m_slots + m_capacity);
    }

    /// @brief Returns the past-the-end const iterator.
    /// @return Const end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator end() const noexcept
    {
        return ConstIterator(m_ctrl + m_capacity, m_slots + m_capacity);
    }

    /// @brief Returns the past-the-end const iterator.
    /// @return Const end iterator.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator cend() const noexcept
    {
        return end();
    }

public:
    /// @brief Returns total live entry count (including duplicate keys).
    /// @return Entry count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType size() const noexcept
    {
        return m_size;
    }

    /// @brief Checks whether the multi-map is empty.
    /// @return True if `size() == 0`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isEmpty() const noexcept
    {
        return m_size == 0u;
    }

    /// @brief Returns physical slot capacity (`2^k - 1`, or `0`).
    /// @return Physical slot count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType capacity() const noexcept
    {
        return m_capacity;
    }

    /// @brief Returns remaining insertions before rehash or tombstone drop.
    /// @return Remaining growth budget.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType growthLeft() const noexcept
    {
        return m_growthLeft;
    }

    /// @brief Returns live load factor (`size() / capacity()`).
    /// @return Load factor in `[0.0f, 0.875f]`.
    [[nodiscard]] GP_FORCEINLINE_HINT gp::Float32 loadFactor() const noexcept
    {
        return m_capacity == 0u ? 0.0f : static_cast<gp::Float32>(m_size) / static_cast<gp::Float32>(m_capacity);
    }

    /// @brief Returns maximum SwissTable load factor (`0.875f`).
    /// @return Maximum load factor.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::Float32 maxLoadFactor() const noexcept
    {
        return 0.875f;
    }

    /// @brief Returns exact allocated bytes (`0` when empty sentinel).
    /// @return Allocated byte count.
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType getAllocatedSize() const noexcept
    {
        return m_capacity == 0u ? 0u : computeTotalBytes(m_capacity);
    }

    /// @brief Ensures the table can store at least @p expectedElementCount entries without rehashing.
    /// @param[in] expectedElementCount Minimum entry count.
    /// @return True on success, false if allocator allocation failed.
    bool reserve(const SizeType expectedElementCount) noexcept
    {
        if (expectedElementCount <= container::detail::swissCapacityToGrowth(m_capacity))
        {
            if (expectedElementCount > m_size && (expectedElementCount - m_size) > m_growthLeft && m_capacity > 0u)
            {
                dropDeletesWithoutResize();
            }
            return true;
        }
        return rehashToCapacity(container::detail::swissNormalizeCapacity(expectedElementCount));
    }

    /// @brief Rehashes to hold at least @p minSlotCapacity physical slots.
    /// @param[in] minSlotCapacity Minimum requested slot capacity.
    /// @return True on success, false on overflow or allocation failure.
    bool rehash(const SizeType minSlotCapacity) noexcept
    {
        constexpr SizeType kMaxCapacity = (static_cast<SizeType>(1u) << (sizeof(SizeType) * 8u - 1u)) - 1u;
        if (minSlotCapacity > kMaxCapacity) [[unlikely]]
        {
            return false;
        }

        const SizeType requiredForSize = container::detail::swissNormalizeCapacity(m_size);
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

    /// @brief Shrinks storage to the smallest valid power-of-two capacity holding `size()`.
    /// @return True on success, false on reallocation failure.
    bool shrinkToFit() noexcept
    {
        if (m_size == 0u)
        {
            reset();
            return true;
        }
        const SizeType minCapacity = container::detail::swissNormalizeCapacity(m_size);
        if (minCapacity < m_capacity)
        {
            return rehashToCapacity(minCapacity);
        }
        if (m_growthLeft < (container::detail::swissCapacityToGrowth(m_capacity) - m_size))
        {
            dropDeletesWithoutResize();
        }
        return true;
    }

    /// @brief Destroys all live entries while keeping the backing allocation intact.
    void clear() noexcept
    {
        if (m_capacity == 0u)
        {
            return;
        }
        destroyAllSlots();
        resetCtrlArray();
        m_size = 0u;
        m_growthLeft = container::detail::swissCapacityToGrowth(m_capacity);
    }

    /// @brief Destroys all live entries and releases backing memory back to the empty sentinel.
    void reset() noexcept
    {
        if (m_capacity == 0u)
        {
            return;
        }
        destroyAllSlots();
        m_allocator.deallocate(m_ctrl, computeTotalBytes(m_capacity), kAllocAlignment);
        m_ctrl = container::detail::swissEmptyGroupCtrl();
        m_slots = nullptr;
        m_size = 0u;
        m_capacity = 0u;
        m_growthLeft = 0u;
    }

public:
    /// @brief Finds the first entry matching @p key.
    /// @param[in] key Key to search for.
    /// @return Iterator to a matching entry, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Const `find` overload.
    /// @param[in] key Key to search for.
    /// @return Const iterator to a matching entry, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous `find` overload.
    /// @tparam InQueryKey Transparent lookup key type.
    /// @param[in] key Query key.
    /// @return Iterator to a matching entry, or `end()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous const `find` overload.
    /// @tparam InQueryKey Transparent lookup key type.
    /// @param[in] key Query key.
    /// @return Const iterator to a matching entry, or `end()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Returns a pointer to the mapped value of the first entry matching @p key, or `nullptr`.
    /// @param[in] key Key to search for.
    /// @return Pointer to mapped value or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InKeyType& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Const `findPtr` overload.
    /// @param[in] key Key to search for.
    /// @return Const pointer to mapped value or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous `findPtr` overload.
    /// @tparam InQueryKey Transparent lookup key type.
    /// @param[in] key Query key.
    /// @return Pointer to mapped value or `nullptr`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InQueryKey& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous const `findPtr` overload.
    /// @tparam InQueryKey Transparent lookup key type.
    /// @param[in] key Query key.
    /// @return Const pointer to mapped value or `nullptr`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Checks whether at least one entry matches @p key.
    /// @param[in] key Key to search for.
    /// @return True if present.
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Heterogeneous `contains` overload.
    /// @tparam InQueryKey Transparent lookup key type.
    /// @param[in] key Query key.
    /// @return True if present.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Counts all entries whose key compares equal to @p key.
    /// @param[in] key Key to count.
    /// @return Number of matching entries.
    [[nodiscard]] SizeType count(const InKeyType& key) const noexcept
    {
        return countImpl(key);
    }

    /// @brief Heterogeneous `count` overload.
    /// @tparam InQueryKey Transparent lookup key type.
    /// @param[in] key Query key.
    /// @return Number of matching entries.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] SizeType count(const InQueryKey& key) const noexcept
    {
        return countImpl(key);
    }

    /// @brief Precomputed-hash `findByHash` overload returning the first matching entry.
    /// @tparam InQueryKey Exact or transparent lookup key type.
    /// @param[in] precomputedHash Precomputed 64-bit hash of @p key.
    /// @param[in] key Key to locate.
    /// @return Iterator to a matching entry, or `end()`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == hashKey(key), "gp::MultiMap::findByHash() hash mismatch.");
        if (m_size == 0u)
        {
            return end();
        }
        const SizeType index = findFirstSlotIndex(key, precomputedHash);
        return index != kInvalidSlot ? Iterator(m_ctrl + index, m_slots + index) : end();
    }

    /// @brief Invokes @p callback for every mapped value associated with @p key.
    /// @tparam InQueryKey Exact or transparent lookup key type.
    /// @tparam InCallback Callable accepting `(MappedType&)`.
    /// @param[in] key Key to match.
    /// @param[in] callback Visitor callback.
    /// @return Number of matched entries visited.
    template <typename InQueryKey, typename InCallback>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    SizeType forEachKey(const InQueryKey& key, InCallback&& callback) noexcept
    {
        return forEachKeyImpl(key, std::forward<InCallback>(callback));
    }

    /// @brief Const `forEachKey` overload.
    /// @tparam InQueryKey Exact or transparent lookup key type.
    /// @tparam InCallback Callable accepting `(const MappedType&)`.
    /// @param[in] key Key to match.
    /// @param[in] callback Visitor callback.
    /// @return Number of matched entries visited.
    template <typename InQueryKey, typename InCallback>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    SizeType forEachKey(const InQueryKey& key, InCallback&& callback) const noexcept
    {
        return forEachKeyImpl(key, std::forward<InCallback>(callback));
    }

    /// @brief Appends copies of all values associated with @p key into @p outValues (any container exposing
    /// `pushBack`).
    /// @tparam InQueryKey Exact or transparent lookup key type.
    /// @tparam InOutContainer Output sequence container supporting `pushBack(const MappedType&)`.
    /// @param[in] key Key to match.
    /// @param[in,out] outValues Destination container receiving copies of matched values.
    /// @return Number of matched values appended.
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
    /// @brief Inserts a new key-value pair (always appends even if @p key already exists).
    /// @param[in] entry Pair to copy-insert.
    /// @return Iterator to the newly inserted entry, or `end()` if fixed allocator allocation failed.
    Iterator insert(const MutableValueType& entry) noexcept
    {
        return emplace(entry.first, entry.second);
    }

    /// @brief Move-inserts a new key-value pair.
    /// @param[in,out] entry Pair to move-insert.
    /// @return Iterator to the newly inserted entry, or `end()` on allocation failure.
    Iterator insert(MutableValueType&& entry) noexcept
    {
        return emplace(std::move(entry.first), std::move(entry.second));
    }

    /// @brief Inserts a key and mapped value (duplicates allowed).
    /// @tparam InKeyArg Forwarded key type.
    /// @tparam InValArg Forwarded value type.
    /// @param[in] key Key to insert.
    /// @param[in] value Mapped value to insert.
    /// @return Iterator to the newly inserted entry, or `end()` on allocation failure.
    template <typename InKeyArg, typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&>
    )
    Iterator insert(InKeyArg&& key, InValArg&& value) noexcept
    {
        return emplace(std::forward<InKeyArg>(key), std::forward<InValArg>(value));
    }

    /// @brief Inserts all pairs from @p init (preserving duplicates).
    /// @param[in] init Initializer list.
    void insert(const std::initializer_list<MutableValueType> init) noexcept
    {
        for (const MutableValueType& entry: init)
        {
            (void)insert(entry);
        }
    }

    /// @brief Inserts all pair-like entries from `[first, last)`.
    /// @tparam InInputIt Input iterator type.
    /// @param[in] first Start of source range.
    /// @param[in] last End of source range.
    template <typename InInputIt>
    void insertRange(InInputIt first, InInputIt last) noexcept
    {
        for (InInputIt it = first; it != last; ++it)
        {
            (void)emplace((*it).first, (*it).second);
        }
    }

    /// @brief Inserts `(key, value)` only if an identical `(key, value)` pair is not already present (Unreal
    /// `AddUnique`).
    /// @tparam InKeyArg Forwarded key type.
    /// @tparam InValArg Forwarded value type.
    /// @param[in] key Key to insert.
    /// @param[in] value Value to insert.
    /// @return `Pair<Iterator, bool>` where `second` is true iff a new pair was inserted.
    template <typename InKeyArg, typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> && gp::concepts::IsEqualityComparable<InValueType>
    )
    InsertUniqueResult insertUnique(InKeyArg&& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        const SizeType existing = findExactPairSlot(key, value, hash);
        if (existing != kInvalidSlot)
        {
            return InsertUniqueResult(Iterator(m_ctrl + existing, m_slots + existing), false);
        }
        const Iterator inserted = emplaceWithHash(hash, std::forward<InKeyArg>(key), std::forward<InValArg>(value));
        return InsertUniqueResult(inserted, inserted != end());
    }

    /// @brief Constructs a new entry in-place (duplicates allowed).
    /// @tparam InKeyArg Key constructor argument type.
    /// @tparam InValArgs Mapped value constructor argument types.
    /// @param[in] key Key argument.
    /// @param[in] valueArgs Value constructor arguments.
    /// @return Iterator to the newly inserted entry, or `end()` on allocation failure.
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs && ...>
    )
    Iterator emplace(InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = hashKey(key);
        return emplaceWithHash(hash, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...);
    }

    /// @brief Erases the single entry at @p pos and returns an iterator to the next live entry.
    /// @param[in] pos Valid dereferenceable iterator into this multi-map.
    /// @return Iterator following @p pos, or `end()`.
    Iterator erase(const ConstIterator pos) noexcept
    {
        GP_ASSERT(
            pos.m_ctrl != nullptr && pos.m_ctrl >= m_ctrl && pos.m_ctrl < (m_ctrl + m_capacity) &&
                container::detail::isSwissCtrlFull(*pos.m_ctrl),
            "gp::MultiMap::erase(iterator) requires a valid dereferenceable iterator."
        );
        const SizeType index = static_cast<SizeType>(pos.m_ctrl - m_ctrl);
        eraseAtSlot(index);
        Iterator next(m_ctrl + index + 1u, m_slots + index + 1u);
        next.skipEmptyOrDeleted();
        return next;
    }

    /// @brief Removes one entry matching @p key.
    /// @param[in] key Key to remove.
    /// @return True if one entry was removed, false if @p key was not present.
    bool eraseOne(const InKeyType& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Heterogeneous `eraseOne` overload.
    /// @tparam InQueryKey Transparent lookup key type.
    /// @param[in] key Query key.
    /// @return True if one entry was removed.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool eraseOne(const InQueryKey& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Engine-style alias for `eraseOne`.
    /// @param[in] key Key to remove.
    /// @return True if one entry was removed.
    bool removeOne(const InKeyType& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Removes the first entry matching both @p key and @p value.
    /// @tparam InQueryKey Exact or transparent lookup key type.
    /// @param[in] key Key to match.
    /// @param[in] value Value to match.
    /// @return True if a matching pair was removed.
    template <typename InQueryKey>
    requires(
        (gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
         container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>) &&
        gp::concepts::IsEqualityComparable<InValueType>
    )
    bool eraseSingle(const InQueryKey& key, const InValueType& value) noexcept
    {
        if (m_size == 0u)
        {
            return false;
        }
        const SizeType slot = findExactPairSlot(key, value, hashKey(key));
        if (slot == kInvalidSlot)
        {
            return false;
        }
        eraseAtSlot(slot);
        return true;
    }

    /// @brief Engine-style alias for `eraseSingle`.
    /// @tparam InQueryKey Exact or transparent lookup key type.
    /// @param[in] key Key to match.
    /// @param[in] value Value to match.
    /// @return True if removed.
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

    /// @brief Removes all entries whose key compares equal to @p key.
    /// @param[in] key Key to erase completely.
    /// @return Number of entries removed.
    SizeType eraseAll(const InKeyType& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Heterogeneous `eraseAll` overload.
    /// @tparam InQueryKey Transparent lookup key type.
    /// @param[in] key Query key.
    /// @return Number of entries removed.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    SizeType eraseAll(const InQueryKey& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Engine-style alias for `eraseAll`.
    /// @param[in] key Key to remove completely.
    /// @return Number of entries removed.
    SizeType removeAll(const InKeyType& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Heterogeneous engine-style alias for `eraseAll`.
    /// @tparam InQueryKey Transparent lookup key type.
    /// @param[in] key Query key.
    /// @return Number of entries removed.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    SizeType removeAll(const InQueryKey& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Removes all entries satisfying `predicate(key, value)`.
    /// @tparam InPredicate Callable accepting `(const InKeyType&, InValueType&)` returning `bool`.
    /// @param[in] predicate Filter predicate.
    /// @return Number of entries removed.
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

    /// @brief Moves all entries from @p source into `*this` (leaving @p source empty).
    /// @param[in,out] source Source multi-map.
    void merge(MultiMap& source) noexcept
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 hash = hashKey(it.key());
            const SizeType target = prepareInsertSlot(hash);
            if (target == kInvalidSlot)
            {
                return;
            }
            ::new (static_cast<void*>(&m_slots[target].mutableValue))
                MutableValueType(std::move(it.m_slot->mutableValue.first), std::move(it.m_slot->mutableValue.second));
            commitInsertSlot(target, hash);
            it = source.erase(it);
        }
    }

    /// @brief Invokes @p callback for every live `(const Key&, Value&)` pair.
    /// @tparam InCallback Visitor callable.
    /// @param[in] callback Visitor callback.
    template <typename InCallback>
    void forEach(InCallback&& callback) noexcept
    {
        for (Iterator it = begin(); it != end(); ++it)
        {
            callback(it.key(), it.value());
        }
    }

    /// @brief Const `forEach` overload.
    /// @tparam InCallback Visitor callable.
    /// @param[in] callback Visitor callback.
    template <typename InCallback>
    void forEach(InCallback&& callback) const noexcept
    {
        for (ConstIterator it = begin(); it != end(); ++it)
        {
            callback(it.key(), it.value());
        }
    }

    /// @brief Exchanges contents with @p other.
    /// @param[in,out] other Multi-map to swap with.
    void swap(MultiMap& other) noexcept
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
                std::swap(m_ctrl, other.m_ctrl);
                std::swap(m_slots, other.m_slots);
                std::swap(m_size, other.m_size);
                std::swap(m_capacity, other.m_capacity);
                std::swap(m_growthLeft, other.m_growthLeft);
                return;
            }
        }
        MultiMap temp(std::move(*this));
        *this = std::move(other);
        other = std::move(temp);
    }

public:
    /// @brief Returns a mutable reference to the bound allocator.
    /// @return Reference to `m_allocator`.
    [[nodiscard]] GP_FORCEINLINE_HINT AllocatorType& getAllocator() noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the bound allocator.
    /// @return Const reference to `m_allocator`.
    [[nodiscard]] GP_FORCEINLINE_HINT const AllocatorType& getAllocator() const noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the key hasher functor.
    /// @return Const reference to `m_hash`.
    [[nodiscard]] GP_FORCEINLINE_HINT const HashType& getHash() const noexcept
    {
        return m_hash;
    }

    /// @brief Returns a const reference to the key equality comparator.
    /// @return Const reference to `m_equal`.
    [[nodiscard]] GP_FORCEINLINE_HINT const EqualType& getEqual() const noexcept
    {
        return m_equal;
    }

    /// @brief Order-independent multiset value equality comparison.
    /// @param[in] other Multi-map to compare against.
    /// @return True iff both multi-maps contain identical `(key, value)` multiplicities.
    [[nodiscard]] bool operator==(const MultiMap& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        if (this == &other)
        {
            return true;
        }
        if (m_size != other.m_size)
        {
            return false;
        }
        for (ConstIterator it = begin(); it != end(); ++it)
        {
            const SizeType countHere = countExactPair(it.key(), it.value());
            const SizeType countThere = other.countExactPair(it.key(), it.value());
            if (countHere != countThere)
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Order-independent value inequality comparison.
    /// @param[in] other Multi-map to compare against.
    /// @return True iff contents differ.
    [[nodiscard]] bool operator!=(const MultiMap& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        return !(*this == other);
    }

private:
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

    [[nodiscard]] static constexpr SizeType computeSlotsOffset(const SizeType capacity) noexcept
    {
        const SizeType ctrlBytes = capacity + kGroupWidth;
        const gp::UInt64 aligned =
            gp::memory::align(static_cast<gp::UInt64>(ctrlBytes), static_cast<gp::UInt64>(alignof(SlotType)));
        return static_cast<SizeType>(aligned);
    }

    [[nodiscard]] static constexpr SizeType computeTotalBytes(const SizeType capacity) noexcept
    {
        const SizeType slotsOffset = computeSlotsOffset(capacity);
        if (capacity > (std::numeric_limits<SizeType>::max() - slotsOffset) / sizeof(SlotType)) [[unlikely]]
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
        const SizeType salt = static_cast<SizeType>(reinterpret_cast<std::uintptr_t>(m_ctrl) >> 12u);
        return container::detail::swissH1(hash) ^ salt;
    }

    [[nodiscard]] GP_FORCEINLINE_HINT bool isAddressInSlots(const void* const ptr) const noexcept
    {
        if (m_slots == nullptr || m_capacity == 0u)
        {
            return false;
        }
        const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(ptr);
        const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(m_slots);
        const std::uintptr_t finish = reinterpret_cast<std::uintptr_t>(m_slots + m_capacity);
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
        std::memset(m_ctrl, static_cast<int>(container::detail::kSwissCtrlEmpty), m_capacity + kGroupWidth);
        m_ctrl[m_capacity] = container::detail::kSwissCtrlSentinel;
    }

    void destroyAllSlots() noexcept
    {
        if constexpr (
            !gp::concepts::IsTriviallyDestructible<InKeyType> || !gp::concepts::IsTriviallyDestructible<InValueType>
        )
        {
            if (m_size == 0u)
            {
                return;
            }
            for (SizeType i = 0u; i < m_capacity; ++i)
            {
                if (container::detail::isSwissCtrlFull(m_ctrl[i]))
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
    static GP_FORCEINLINE_HINT void
        constructSlotEntry(SlotType* const slot, InKeyArg&& key, InValArgs&&... valueArgs) noexcept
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
        const CtrlType h2 = container::detail::swissH2(hash);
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
                if (m_equal(m_slots[candidate].mutableValue.first, key))
                {
                    return candidate;
                }
            }
            if (group.matchEmpty())
            {
                return kInvalidSlot;
            }
            step += kGroupWidth;
            offset = (offset + step) & m_capacity;
        }
    }

    template <typename InQueryKey>
    [[nodiscard]] SizeType
        findExactPairSlot(const InQueryKey& key, const InValueType& value, const gp::UInt64 hash) const noexcept
    {
        if (m_size == 0u)
        {
            return kInvalidSlot;
        }
        const CtrlType h2 = container::detail::swissH2(hash);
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
                if (m_equal(m_slots[candidate].mutableValue.first, key) &&
                    (m_slots[candidate].mutableValue.second == value))
                {
                    return candidate;
                }
            }
            if (group.matchEmpty())
            {
                return kInvalidSlot;
            }
            step += kGroupWidth;
            offset = (offset + step) & m_capacity;
        }
    }

    [[nodiscard]] SizeType countExactPair(const InKeyType& key, const InValueType& value) const noexcept
    {
        if (m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = hashKey(key);
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = saltedH1(hash) & m_capacity;
        SizeType step = 0u;
        SizeType total = 0u;

        while (true)
        {
            const GroupType group(m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType candidate = (offset + lane) & m_capacity;
                if (m_equal(m_slots[candidate].mutableValue.first, key) &&
                    (m_slots[candidate].mutableValue.second == value))
                {
                    ++total;
                }
            }
            if (group.matchEmpty())
            {
                return total;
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
                const SizeType target = (offset + available.lowestBitSet()) & m_capacity;
                return FindInsertResult{ target, offset };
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
                if (!rehashToCapacity(container::detail::swissNormalizeCapacity(1u)))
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
                    if (m_size < container::detail::swissCapacityToGrowth(m_capacity))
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
        if (container::detail::isSwissCtrlEmpty(m_ctrl[index]))
        {
            --m_growthLeft;
        }
        setCtrl(index, container::detail::swissH2(hash));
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
    Iterator emplaceWithHash(const gp::UInt64 hash, InKeyArg&& key, InValArgs&&... valueArgs) noexcept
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
                if (container::detail::isSwissCtrlFull(oldCtrl[i]))
                {
                    const gp::UInt64 hash = hashKey(oldSlots[i].mutableValue.first);
                    const SizeType target = findFirstNonFullSlot(hash).index;
                    setCtrl(target, container::detail::swissH2(hash));
                    relocateSlot(m_slots + target, oldSlots + i);
                }
            }
            m_allocator.deallocate(oldCtrl, computeTotalBytes(oldCapacity), kAllocAlignment);
        }

        m_growthLeft = container::detail::swissCapacityToGrowth(m_capacity) - m_size;
        return true;
    }

    void dropDeletesWithoutResize() noexcept
    {
        for (SizeType i = 0u; i <= m_capacity; i += kGroupWidth)
        {
            GroupType(m_ctrl + i).convertSpecialToEmptyAndFullToDeleted(m_ctrl + i);
        }
        m_ctrl[m_capacity] = container::detail::kSwissCtrlSentinel;
        std::memcpy(m_ctrl + m_capacity + 1u, m_ctrl, kGroupWidth - 1u);

        SizeType i = 0u;
        while (i < m_capacity)
        {
            if (m_ctrl[i] != container::detail::kSwissCtrlDeleted)
            {
                ++i;
                continue;
            }
            const gp::UInt64 hash = hashKey(m_slots[i].mutableValue.first);
            const FindInsertResult target = findFirstNonFullSlot(hash);
            const CtrlType h2 = container::detail::swissH2(hash);
            const bool sameProbeGroup = ((i - target.groupOffset) & m_capacity) < kGroupWidth;
            if (sameProbeGroup)
            {
                setCtrl(i, h2);
                ++i;
            }
            else if (container::detail::isSwissCtrlEmpty(m_ctrl[target.index]))
            {
                setCtrl(target.index, h2);
                relocateSlot(m_slots + target.index, m_slots + i);
                setCtrl(i, container::detail::kSwissCtrlEmpty);
                ++i;
            }
            else
            {
                setCtrl(target.index, h2);
                swapSlots(m_slots + i, m_slots + target.index);
            }
        }
        m_growthLeft = container::detail::swissCapacityToGrowth(m_capacity) - m_size;
    }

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
            setCtrl(index, container::detail::kSwissCtrlEmpty);
            ++m_growthLeft;
        }
        else
        {
            setCtrl(index, container::detail::kSwissCtrlDeleted);
        }
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator findImpl(const InQueryKey& key) noexcept
    {
        if (m_size == 0u)
        {
            return end();
        }
        const SizeType index = findFirstSlotIndex(key, hashKey(key));
        return index != kInvalidSlot ? Iterator(m_ctrl + index, m_slots + index) : end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator findImpl(const InQueryKey& key) const noexcept
    {
        if (m_size == 0u)
        {
            return end();
        }
        const SizeType index = findFirstSlotIndex(key, hashKey(key));
        return index != kInvalidSlot ? ConstIterator(m_ctrl + index, m_slots + index) : end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtrImpl(const InQueryKey& key) noexcept
    {
        if (m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = findFirstSlotIndex(key, hashKey(key));
        return index != kInvalidSlot ? &m_slots[index].mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtrImpl(const InQueryKey& key) const noexcept
    {
        if (m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = findFirstSlotIndex(key, hashKey(key));
        return index != kInvalidSlot ? &m_slots[index].mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    [[nodiscard]] SizeType countImpl(const InQueryKey& key) const noexcept
    {
        if (m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = hashKey(key);
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = saltedH1(hash) & m_capacity;
        SizeType step = 0u;
        SizeType total = 0u;

        while (true)
        {
            const GroupType group(m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType candidate = (offset + lane) & m_capacity;
                if (m_equal(m_slots[candidate].mutableValue.first, key))
                {
                    ++total;
                }
            }
            if (group.matchEmpty())
            {
                return total;
            }
            step += kGroupWidth;
            offset = (offset + step) & m_capacity;
        }
    }

    template <typename InQueryKey, typename InCallback>
    SizeType forEachKeyImpl(const InQueryKey& key, InCallback&& callback) noexcept
    {
        if (m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = hashKey(key);
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = saltedH1(hash) & m_capacity;
        SizeType step = 0u;
        SizeType visited = 0u;

        while (true)
        {
            const GroupType group(m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType candidate = (offset + lane) & m_capacity;
                if (m_equal(m_slots[candidate].mutableValue.first, key))
                {
                    callback(m_slots[candidate].mutableValue.second);
                    ++visited;
                }
            }
            if (group.matchEmpty())
            {
                return visited;
            }
            step += kGroupWidth;
            offset = (offset + step) & m_capacity;
        }
    }

    template <typename InQueryKey, typename InCallback>
    SizeType forEachKeyImpl(const InQueryKey& key, InCallback&& callback) const noexcept
    {
        if (m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = hashKey(key);
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = saltedH1(hash) & m_capacity;
        SizeType step = 0u;
        SizeType visited = 0u;

        while (true)
        {
            const GroupType group(m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType candidate = (offset + lane) & m_capacity;
                if (m_equal(m_slots[candidate].mutableValue.first, key))
                {
                    callback(m_slots[candidate].mutableValue.second);
                    ++visited;
                }
            }
            if (group.matchEmpty())
            {
                return visited;
            }
            step += kGroupWidth;
            offset = (offset + step) & m_capacity;
        }
    }

    template <typename InQueryKey>
    bool eraseOneImpl(const InQueryKey& key) noexcept
    {
        if (m_size == 0u)
        {
            return false;
        }
        const SizeType index = findFirstSlotIndex(key, hashKey(key));
        if (index == kInvalidSlot)
        {
            return false;
        }
        eraseAtSlot(index);
        return true;
    }

    template <typename InQueryKey>
    SizeType eraseAllImpl(const InQueryKey& key) noexcept
    {
        if (m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = hashKey(key);
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = saltedH1(hash) & m_capacity;
        SizeType step = 0u;
        SizeType removed = 0u;

        while (true)
        {
            const GroupType group(m_ctrl + offset);
            const bool sawEmpty = static_cast<bool>(group.matchEmpty());
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType candidate = (offset + lane) & m_capacity;
                if (m_equal(m_slots[candidate].mutableValue.first, key))
                {
                    eraseAtSlot(candidate);
                    ++removed;
                }
            }
            if (sawEmpty)
            {
                return removed;
            }
            step += kGroupWidth;
            offset = (offset + step) & m_capacity;
        }
    }

    void stealStorageFrom(MultiMap& other) noexcept
    {
        m_ctrl = other.m_ctrl;
        m_slots = other.m_slots;
        m_size = other.m_size;
        m_capacity = other.m_capacity;
        m_growthLeft = other.m_growthLeft;

        other.m_ctrl = container::detail::swissEmptyGroupCtrl();
        other.m_slots = nullptr;
        other.m_size = 0u;
        other.m_capacity = 0u;
        other.m_growthLeft = 0u;
    }

    void copyFromOther(const MultiMap& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_capacity; ++i)
        {
            if (container::detail::isSwissCtrlFull(other.m_ctrl[i]))
            {
                const MutableValueType& entry = other.m_slots[i].mutableValue;
                insertPresizedUnsafe(entry.first, entry.second);
            }
        }
    }

    void moveElementsFrom(MultiMap& other) noexcept
    {
        if (other.isEmpty() || !reserve(other.m_size))
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_capacity; ++i)
        {
            if (container::detail::isSwissCtrlFull(other.m_ctrl[i]))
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

private:
    CtrlType* m_ctrl{ container::detail::swissEmptyGroupCtrl() };
    SlotType* m_slots{ nullptr };
    SizeType m_size{ 0u };
    SizeType m_capacity{ 0u };
    SizeType m_growthLeft{ 0u };
    GP_NO_UNIQUE_ADDRESS InHash m_hash{};
    GP_NO_UNIQUE_ADDRESS InEqual m_equal{};
    GP_NO_UNIQUE_ADDRESS InAllocator m_allocator{};
};

/// @brief ADL-discoverable swap overload for `gp::MultiMap`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    MultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& lhs,
    MultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::Map` into bitwise relocation when its allocator is stateless and functors are relocatable.
/// @details Stateless heap/scratch maps store only external buffer pointers (or the global empty sentinel), never
///          self-referential stack pointers, so `gp::Vector<gp::Map<K, V>>` can relocate them via `memmove`.
///          SBO maps (`InlineMap`, `FixedMap`) intentionally remain non-relocatable.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::Map<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

/// @brief Opts `gp::MultiMap` into bitwise relocation when its allocator is stateless and functors are relocatable.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::MultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
