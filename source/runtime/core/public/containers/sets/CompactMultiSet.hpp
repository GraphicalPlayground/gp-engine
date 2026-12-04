// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/CompactSetBase.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissGroup.hpp"
#include "containers/sets/SetTypes.hpp"   // IWYU pragma: keep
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

/// @brief Dense-array multi-set permitting duplicate elements with zero-hole random-access iteration (ADR-0062).
/// @details Stores active elements densely in `[0 .. size() - 1]` (exposing `data()` and `asView()` as
///          `gp::ConstVectorView<InKeyType>`) and indexes them via a 5-byte/slot SwissTable index table.
///          Tail-swap erasures patch the moved tail entry's exact index slot by matching `denseIdx` directly,
///          handling arbitrary duplicate elements in O(1).
/// @tparam InKeyType Set element type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
class CompactMultiSet : public container::detail::CompactSetBase<InKeyType, InHash, InEqual, InAllocator, true>
{
    using Base = container::detail::CompactSetBase<InKeyType, InHash, InEqual, InAllocator, true>;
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
    using typename Base::Pointer;
    using typename Base::Reference;
    using typename Base::ReverseIterator;
    using typename Base::SizeType;
    using typename Base::ValueType;
    using InsertUniqueResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a compact multi-set from an initializer list (duplicates preserved).
    /// @param[in] init Initializer list of elements.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] CompactMultiSet(
        const std::initializer_list<InKeyType> init, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a compact multi-set from an initializer list using an explicit allocator.
    /// @param[in] init Initializer list of elements.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] CompactMultiSet(const std::initializer_list<InKeyType> init, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a compact multi-set from `[first, last)`.
    /// @tparam InInputIt Input iterator type.
    /// @param[in] first Start of range.
    /// @param[in] last Past-the-end sentinel.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] CompactMultiSet(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Assigns all elements from @p init.
    /// @param[in] init Initializer list of elements.
    /// @return Reference to `*this`.
    CompactMultiSet& operator=(const std::initializer_list<InKeyType> init) noexcept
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
    /// @brief Finds the first element matching @p key.
    /// @param[in] key Key to search for.
    /// @return Iterator to the first matching element, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Const `find` overload.
    /// @param[in] key Key to search for.
    /// @return Const iterator to the first matching element, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous `find` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Iterator to the first matching element, or `end()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous const `find` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Const iterator to the first matching element, or `end()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Precomputed-hash lookup returning the first matching element.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Iterator to the first matching element, or `end()`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMultiSet::findByHash() hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? Iterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    /// @brief Const precomputed-hash lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Const iterator to the first matching element, or `end()`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMultiSet::findByHash() const hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? ConstIterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Pointer to the first matching element, or `nullptr`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMultiSet::findPtrByHash() hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? &this->m_entries[this->m_indices[idxSlot]].value : nullptr;
    }

    /// @brief Checks membership using a caller-precomputed 64-bit hash.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to test.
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

    /// @brief Prefetches the index control group and index slot cache line for @p precomputedHash.
    /// @param[in] precomputedHash Caller-computed 64-bit hash.
    GP_FORCEINLINE_HINT void prefetchByHash(const gp::UInt64 precomputedHash) const noexcept
    {
        if (this->m_indexCapacity == 0u)
        {
            return;
        }
        const SizeType offset = this->saltedH1(precomputedHash) & this->m_indexCapacity;
        container::detail::swissPrefetchRead(this->m_ctrl + offset);
        container::detail::swissPrefetchRead(this->m_indices + offset);
    }

    /// @brief Prefetches the index probe group for @p key.
    /// @param[in] key Key to prefetch.
    GP_FORCEINLINE_HINT void prefetch(const InKeyType& key) const noexcept
    {
        prefetchByHash(this->hashKey(key));
    }

    /// @brief Heterogeneous `prefetch` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to prefetch.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    GP_FORCEINLINE_HINT void prefetch(const InQueryKey& key) const noexcept
    {
        prefetchByHash(this->hashKey(key));
    }

    /// @brief Returns a pointer to the first element matching @p key, or `nullptr`.
    /// @param[in] key Key to search for.
    /// @return Pointer to the first matching element, or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtr(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous `findPtr` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Pointer to the first matching element, or `nullptr`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtr(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Checks whether at least one element matches @p key.
    /// @param[in] key Key to test.
    /// @return True if present, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Heterogeneous `contains` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to test.
    /// @return True if present, false otherwise.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Counts all elements matching @p key.
    /// @param[in] key Key to count.
    /// @return Number of matching occurrences.
    [[nodiscard]] SizeType count(const InKeyType& key) const noexcept
    {
        return countImpl(key);
    }

    /// @brief Heterogeneous `count` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to count.
    /// @return Number of matching occurrences.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] SizeType count(const InQueryKey& key) const noexcept
    {
        return countImpl(key);
    }

    /// @brief Invokes @p callback for every stored element matching @p key.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @tparam InCallback Unary functor invocable with `const InKeyType&`.
    /// @param[in] key Key to match.
    /// @param[in] callback Visitor callback.
    /// @return Number of matching elements visited.
    template <typename InQueryKey, typename InCallback>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    SizeType forEachKey(const InQueryKey& key, InCallback&& callback) const noexcept
    {
        return forEachKeyImpl(key, std::forward<InCallback>(callback));
    }

    /// @brief Appends copies of all elements matching @p key into @p outValues via `pushBack()`.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @tparam InOutContainer Output sequence container supporting `pushBack(const InKeyType&)`.
    /// @param[in] key Key to match.
    /// @param[out] outValues Destination container receiving copies of matching elements.
    /// @return Number of elements appended.
    template <typename InQueryKey, typename InOutContainer>
    requires(
        (gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
         container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>) &&
        gp::concepts::IsCopyConstructible<InKeyType>
    )
    SizeType findAll(const InQueryKey& key, InOutContainer& outValues) const noexcept
    {
        return forEachKeyImpl(
            key,
            [&outValues](const InKeyType& elem) -> void
        {
            outValues.pushBack(elem);
        }
        );
    }

public:
    /// @brief Inserts a copy of @p key (duplicates allowed).
    /// @param[in] key Element to insert.
    /// @return Iterator to the inserted element, or `end()` on allocation failure.
    Iterator insert(const InKeyType& key) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        return this->appendNewEntryWithAliasingGuard(this->hashKey(key), key);
    }

    /// @brief Move-inserts @p key (duplicates allowed).
    /// @param[in,out] key Element to move-insert.
    /// @return Iterator to the inserted element, or `end()` on allocation failure.
    Iterator insert(InKeyType&& key) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        return this->appendNewEntryWithAliasingGuard(this->hashKey(key), std::move(key));
    }

    /// @brief Heterogeneous insert (duplicates allowed).
    /// @tparam InQueryKey Transparent query key constructible into `InKeyType`.
    /// @param[in] key Transparent key to insert.
    /// @return Iterator to the inserted element, or `end()` on allocation failure.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>
    )
    Iterator insert(const InQueryKey& key) noexcept
    {
        return this->appendNewEntryWithAliasingGuard(this->hashKey(key), key);
    }

    /// @brief Inserts @p key using a caller-precomputed 64-bit hash (duplicates allowed).
    /// @tparam InKeyArg Homogeneous or transparent key constructible into `InKeyType`.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Element to insert.
    /// @return Iterator to the inserted element, or `end()` on allocation failure.
    template <typename InKeyArg>
    requires(
        (gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType> ||
         container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InKeyArg>) &&
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&>
    )
    Iterator insertByHash(const gp::UInt64 precomputedHash, InKeyArg&& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMultiSet::insertByHash() hash mismatch.");
        return this->appendNewEntryWithAliasingGuard(precomputedHash, std::forward<InKeyArg>(key));
    }

    /// @brief Inserts all elements from @p init (duplicates preserved).
    /// @param[in] init Initializer list of elements.
    void insert(const std::initializer_list<InKeyType> init) noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        for (const InKeyType& element: init)
        {
            (void)insert(element);
        }
    }

    /// @brief Inserts all elements from `[first, last)`.
    /// @tparam InInputIt Input iterator type.
    /// @param[in] first Start of range.
    /// @param[in] last Past-the-end sentinel.
    template <typename InInputIt>
    void insertRange(InInputIt first, InInputIt last) noexcept
    {
        for (InInputIt it = first; it != last; ++it)
        {
            (void)emplace(*it);
        }
    }

    /// @brief Inserts @p key only if no equivalent element is already present.
    /// @tparam InKeyArg Homogeneous or transparent key constructible into `InKeyType`.
    /// @param[in] key Element to insert uniquely.
    /// @return Pair of iterator and insertion flag.
    template <typename InKeyArg>
    requires gp::concepts::IsConstructibleWith<InKeyType, InKeyArg&&>
    InsertUniqueResult insertUnique(InKeyArg&& key) noexcept
    {
        if constexpr (
            gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType> ||
            container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InKeyArg>
        )
        {
            const gp::UInt64 hash = this->hashKey(key);
            const SizeType existing = this->findFirstIndexSlot(key, hash);
            if (existing != Base::kInvalidSlot)
            {
                return InsertUniqueResult(Iterator(this->m_entries + this->m_indices[existing]), false);
            }
            const Iterator inserted = this->appendNewEntryWithAliasingGuard(hash, std::forward<InKeyArg>(key));
            return InsertUniqueResult(inserted, inserted != this->end());
        }
        else
        {
            InKeyType materialized(std::forward<InKeyArg>(key));
            return insertUnique(std::move(materialized));
        }
    }

    /// @brief Constructs a new element in-place (duplicates allowed).
    /// @tparam InArgs Constructor argument types for `InKeyType`.
    /// @param[in] args Arguments forwarded to `InKeyType`'s constructor.
    /// @return Iterator to the inserted element, or `end()` on allocation failure.
    template <typename... InArgs>
    requires gp::concepts::IsConstructibleWith<InKeyType, InArgs&&...> Iterator emplace(InArgs&&... args) noexcept
    {
        if constexpr (sizeof...(InArgs) == 1u)
        {
            return emplaceSingleArg(std::forward<InArgs>(args)...);
        }
        else
        {
            InKeyType candidate(std::forward<InArgs>(args)...);
            const gp::UInt64 hash = this->hashKey(candidate);
            return this->appendNewEntryWithAliasingGuard(hash, std::move(candidate));
        }
    }

    /// @brief Removes one element matching @p key via O(1) tail-swap compaction.
    /// @param[in] key Key to erase one occurrence of.
    /// @return True if removed, false if absent.
    bool eraseOne(const InKeyType& key) noexcept
    {
        return eraseOneImpl(key, this->hashKey(key));
    }

    /// @brief Heterogeneous `eraseOne` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return True if removed, false if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool eraseOne(const InQueryKey& key) noexcept
    {
        return eraseOneImpl(key, this->hashKey(key));
    }

    /// @brief Removes one element matching @p key using a precomputed hash.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to erase one occurrence of.
    /// @return True if removed, false if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    bool eraseOneByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMultiSet::eraseOneByHash() hash mismatch.");
        return eraseOneImpl(key, precomputedHash);
    }

    /// @brief Engine-style alias for `eraseOne`.
    /// @param[in] key Key to remove one occurrence of.
    /// @return True if removed, false if absent.
    bool removeOne(const InKeyType& key) noexcept
    {
        return eraseOneImpl(key, this->hashKey(key));
    }

    /// @brief Heterogeneous engine-style alias for `eraseOne`.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return True if removed, false if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool removeOne(const InQueryKey& key) noexcept
    {
        return eraseOneImpl(key, this->hashKey(key));
    }

    /// @brief Removes all elements comparing equal to @p key.
    /// @param[in] key Key to erase all occurrences of.
    /// @return Number of elements removed.
    SizeType eraseAll(const InKeyType& key) noexcept
    {
        return eraseAllGuarded(key, this->hashKey(key));
    }

    /// @brief Heterogeneous `eraseAll` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Number of elements removed.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    SizeType eraseAll(const InQueryKey& key) noexcept
    {
        return eraseAllGuarded(key, this->hashKey(key));
    }

    /// @brief Removes all elements matching @p key using a precomputed hash.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to erase all occurrences of.
    /// @return Number of elements removed.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    SizeType eraseAllByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMultiSet::eraseAllByHash() hash mismatch.");
        return eraseAllGuarded(key, precomputedHash);
    }

    /// @brief Engine-style alias for `eraseAll`.
    /// @param[in] key Key to remove all occurrences of.
    /// @return Number of elements removed.
    SizeType removeAll(const InKeyType& key) noexcept
    {
        return eraseAllGuarded(key, this->hashKey(key));
    }

    /// @brief Heterogeneous engine-style alias for `eraseAll`.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Number of elements removed.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    SizeType removeAll(const InQueryKey& key) noexcept
    {
        return eraseAllGuarded(key, this->hashKey(key));
    }

    /// @brief Moves all elements from @p source into `*this` (leaving @p source empty).
    /// @param[in,out] source Source compact multi-set to drain.
    void merge(CompactMultiSet& source) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 hash = this->hashKey(*it);
            const Iterator inserted = this->appendNewEntryWithAliasingGuard(hash, std::move(it.m_slot->mutableValue));
            if (inserted == this->end())
            {
                return;
            }
            it = source.erase(it);
        }
    }

    /// @brief Exchanges contents with @p other.
    /// @param[in,out] other Peer compact multi-set.
    void swap(CompactMultiSet& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent multiset equality comparison.
    /// @param[in] other Peer compact multi-set.
    /// @return True if both contain identical elements with matching multiplicities.
    [[nodiscard]] bool operator==(const CompactMultiSet& other) const noexcept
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
            const InKeyType& elem = this->m_entries[i].value;
            if (countImpl(elem) != other.countImpl(elem))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Order-independent multiset inequality comparison.
    /// @param[in] other Peer compact multi-set.
    /// @return True if the multi-sets differ.
    [[nodiscard]] bool operator!=(const CompactMultiSet& other) const noexcept
    {
        return !(*this == other);
    }

private:
    template <typename InArg>
    Iterator emplaceSingleArg(InArg&& arg) noexcept
    {
        using DecayedArg = std::remove_cvref_t<InArg>;
        if constexpr (
            gp::concepts::IsSameAs<DecayedArg, InKeyType> ||
            container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InArg>
        )
        {
            const gp::UInt64 hash = this->hashKey(arg);
            return this->appendNewEntryWithAliasingGuard(hash, std::forward<InArg>(arg));
        }
        else
        {
            InKeyType candidate(std::forward<InArg>(arg));
            const gp::UInt64 hash = this->hashKey(candidate);
            return this->appendNewEntryWithAliasingGuard(hash, std::move(candidate));
        }
    }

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
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtrImpl(const InQueryKey& key) const noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        return idxSlot != Base::kInvalidSlot ? &this->m_entries[this->m_indices[idxSlot]].value : nullptr;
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
                if (this->m_equal(this->m_entries[denseIdx].mutableValue, key))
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
                if (this->m_equal(this->m_entries[denseIdx].mutableValue, key))
                {
                    callback(this->m_entries[denseIdx].value);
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
    bool eraseOneImpl(const InQueryKey& key, const gp::UInt64 hash) noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, hash);
        if (idxSlot == Base::kInvalidSlot)
        {
            return false;
        }
        this->eraseAtIndexSlot(idxSlot, this->m_indices[idxSlot]);
        return true;
    }

    template <typename InQueryKey>
    SizeType eraseAllGuarded(const InQueryKey& key, const gp::UInt64 hash) noexcept
    {
        if (this->m_size == 0u)
        {
            return 0u;
        }
        if constexpr (gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>)
        {
            if (this->isArgumentAliasingEntries(key)) [[unlikely]]
            {
                const InKeyType keyCopy(key);
                return eraseAllImpl(keyCopy, hash);
            }
        }
        return eraseAllImpl(key, hash);
    }

    template <typename InQueryKey>
    SizeType eraseAllImpl(const InQueryKey& key, const gp::UInt64 hash) noexcept
    {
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
                if (this->m_equal(this->m_entries[denseIdx].mutableValue, key))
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

/// @brief ADL-discoverable swap overload for `gp::CompactMultiSet`.
/// @tparam InKeyType Set element type.
/// @tparam InHash Hasher functor type.
/// @tparam InEqual Equality comparator type.
/// @tparam InAllocator Allocator type.
/// @param[in,out] lhs Left-hand compact multi-set.
/// @param[in,out] rhs Right-hand compact multi-set.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    CompactMultiSet<InKeyType, InHash, InEqual, InAllocator>& lhs,
    CompactMultiSet<InKeyType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::CompactMultiSet` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::CompactMultiSet<InKeyType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
