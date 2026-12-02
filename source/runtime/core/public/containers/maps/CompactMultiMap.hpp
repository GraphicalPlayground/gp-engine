// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/CompactMapBase.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissGroup.hpp"
#include "containers/maps/MapTypes.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "memory/allocators/FixedBufferAllocator.hpp"     // IWYU pragma: keep
#include "memory/allocators/HeapAllocator.hpp"            // IWYU pragma: keep
#include "memory/allocators/InlineAllocator.hpp"          // IWYU pragma: keep
#include "memory/allocators/PolymorphicAllocator.hpp"     // IWYU pragma: keep
#include "memory/allocators/ThreadScratchAllocator.hpp"   // IWYU pragma: keep
#include "templates/Pair.hpp"
#include <initializer_list>
#include <type_traits>
#include <utility>

namespace gp
{

/// @brief Dense-array multi-map permitting duplicate keys with zero-hole random-access iteration (ADR-0062).
/// @details Stores active entries densely in `[0 .. size() - 1]` and indexes them via a 5-byte/slot SwissTable index
///          table. Tail-swap erasures patch the moved tail entry's exact index slot by matching `denseIdx` directly,
///          handling arbitrary duplicate keys in O(1) without extra key comparisons.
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

    /// @brief Constructs a compact multi-map from an initializer list using an explicit allocator.
    [[nodiscard]] CompactMultiMap(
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

    /// @brief Precomputed-hash lookup returning the first matching entry.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMultiMap::findByHash() hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? Iterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    /// @brief Const precomputed-hash lookup.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMultiMap::findByHash() const hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? ConstIterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup returning the first matching value, or `nullptr`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMultiMap::findPtrByHash() hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? &this->m_entries[this->m_indices[idxSlot]].mutableValue.second : nullptr;
    }

    /// @brief Const precomputed-hash pointer lookup.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT const MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMultiMap::findPtrByHash() const hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? &this->m_entries[this->m_indices[idxSlot]].mutableValue.second : nullptr;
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
        if constexpr (
            gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType> ||
            container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InKeyArg>
        )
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
        else
        {
            InKeyType materializedKey(std::forward<InKeyArg>(key));
            return insertUnique(std::move(materializedKey), std::forward<InValArg>(value));
        }
    }

    /// @brief Constructs a new entry in-place at the back of the dense array.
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
            return this->appendNewEntryWithAliasingGuard(
                hash, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...
            );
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

/// @brief Opts `gp::CompactMultiMap` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::CompactMultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
