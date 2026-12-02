// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/BitWordOps.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/details/SparseMapBase.hpp"
#include "containers/maps/MapTypes.hpp"
#include "CoreMinimal.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "memory/allocators/FixedBufferAllocator.hpp"     // IWYU pragma: keep
#include "memory/allocators/HeapAllocator.hpp"            // IWYU pragma: keep
#include "memory/allocators/InlineAllocator.hpp"          // IWYU pragma: keep
#include "memory/allocators/PolymorphicAllocator.hpp"     // IWYU pragma: keep
#include "memory/allocators/ThreadScratchAllocator.hpp"   // IWYU pragma: keep
#include "memory/utils/MemoryOps.hpp"
#include "templates/Pair.hpp"
#include <initializer_list>
#include <type_traits>
#include <utility>

namespace gp
{

/// @brief Handle-stable sparse multi-map permitting duplicate keys via O(1) bucket chaining (ADR-0062).
/// @details Duplicate keys chain directly in the same power-of-two bucket via `nextInBucket`, so `count()`,
///          `forEachKey()`, `findAll()`, and `eraseAll()` walk only colliding entries in one bucket chain while
///          preserving `MapSlotId` stability across insertions, rehashes, and erasures.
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

    /// @brief Constructs a sparse multi-map from an initializer list using an explicit allocator.
    [[nodiscard]] SparseMultiMap(
        const std::initializer_list<MutableValueType> init, const InAllocator& allocator
    ) noexcept requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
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

    /// @brief Precomputed-hash `findIdByHash` overload.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT MapSlotId
        findIdByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiMap::findIdByHash() hash mismatch.");
        return MapSlotId(this->findFirstSlot(key, precomputedHash));
    }

    /// @brief Precomputed-hash iterator lookup returning the first matching entry.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiMap::findByHash() hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidMapSlotIndex ? makeIter(slotIdx) : this->end();
    }

    /// @brief Const precomputed-hash iterator lookup.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiMap::findByHash() const hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidMapSlotIndex ? makeConstIter(slotIdx) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup returning the first matching value, or `nullptr`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiMap::findPtrByHash() hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidMapSlotIndex ? &this->m_slots[slotIdx].storage.mutableValue.second : nullptr;
    }

    /// @brief Const precomputed-hash pointer lookup.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT const MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiMap::findPtrByHash() const hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidMapSlotIndex ? &this->m_slots[slotIdx].storage.mutableValue.second : nullptr;
    }

    /// @brief Checks membership using a caller-precomputed 64-bit hash.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT bool
        containsByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        return findPtrByHash(precomputedHash, key) != nullptr;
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
        gp::concepts::IsCopyConstructible<MappedType>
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
        if constexpr (
            gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType> ||
            container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InKeyArg>
        )
        {
            const gp::UInt64 hash = this->hashKey(key);
            return MapSlotId(this->insertNewSlotWithAliasingGuard(
                hash, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...
            ));
        }
        else
        {
            InKeyType materializedKey(std::forward<InKeyArg>(key));
            return emplaceWithId(std::move(materializedKey), std::forward<InValArgs>(valueArgs)...);
        }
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
        if constexpr (
            gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType> ||
            container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InKeyArg>
        )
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
        else
        {
            InKeyType materializedKey(std::forward<InKeyArg>(key));
            return insertUnique(std::move(materializedKey), std::forward<InValArg>(value));
        }
    }

    /// @brief Constructs a new entry in-place (duplicates allowed).
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs && ...>
    )
    Iterator emplace(InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        if constexpr (
            gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType> ||
            container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InKeyArg>
        )
        {
            const gp::UInt64 hash = this->hashKey(key);
            const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(
                hash, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...
            );
            return slotIdx != kInvalidMapSlotIndex ? makeIter(slotIdx) : this->end();
        }
        else
        {
            InKeyType materializedKey(std::forward<InKeyArg>(key));
            return emplace(std::move(materializedKey), std::forward<InValArgs>(valueArgs)...);
        }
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

    /// @brief Heterogeneous alias for `eraseOne`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool removeOne(const InQueryKey& key) noexcept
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

/// @brief Opts `gp::SparseMultiMap` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::SparseMultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
