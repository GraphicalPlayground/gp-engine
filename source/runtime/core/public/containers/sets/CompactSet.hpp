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
#include "memory/utils/MemoryOps.hpp"
#include "templates/Pair.hpp"
#include <initializer_list>
#include <new>   // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp
{

/// @brief Dense-array hash set with zero-hole random-access iteration, `ConstVectorView` interop, and O(1) tail-swap
///        erasure (ADR-0062).
/// @details Inspired by id Tech's `idHashIndex`, Bitsquid's decoupled hash arrays, and UE5's `TCompactSet`.
///          Stores active elements contiguously in `[0 .. size() - 1]` and indexes them via a 5-byte/slot SwissTable
///          index table, maintaining 100% cache-line density during iteration even after heavy erasures.
/// @tparam InKeyType Set element type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
class CompactSet : public container::detail::CompactSetBase<InKeyType, InHash, InEqual, InAllocator, false>
{
    using Base = container::detail::CompactSetBase<InKeyType, InHash, InEqual, InAllocator, false>;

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
    using InsertResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a compact set from an initializer list (first occurrence wins on duplicates).
    /// @param[in] init Initializer list of elements.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] CompactSet(
        const std::initializer_list<InKeyType> init, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a compact set from an initializer list using an explicit allocator.
    /// @param[in] init Initializer list of elements.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] CompactSet(const std::initializer_list<InKeyType> init, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a compact set from an iterator range `[first, last)`.
    /// @tparam InInputIt Input iterator type.
    /// @param[in] first Start of range.
    /// @param[in] last Past-the-end sentinel.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] CompactSet(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Replaces contents with elements from @p init.
    /// @param[in] init Initializer list of elements.
    /// @return Reference to `*this`.
    CompactSet& operator=(const std::initializer_list<InKeyType> init) noexcept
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
    /// @brief Finds the element matching @p key.
    /// @param[in] key Key to search for.
    /// @return Iterator to the matching element, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Const `find` overload.
    /// @param[in] key Key to search for.
    /// @return Const iterator to the matching element, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous `find` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Iterator to the matching element, or `end()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous const `find` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Const iterator to the matching element, or `end()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Returns a const pointer to the stored element matching @p key, or `nullptr`.
    /// @param[in] key Key to search for.
    /// @return Pointer to the matching element, or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtr(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous `findPtr` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Pointer to the matching element, or `nullptr`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtr(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Checks whether @p key exists in the compact set.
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

    /// @brief Counts elements matching @p key (`0` or `1`).
    /// @param[in] key Key to count.
    /// @return `1` if present, `0` otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType count(const InKeyType& key) const noexcept
    {
        return contains(key) ? 1u : 0u;
    }

    /// @brief Heterogeneous `count` overload (`0` or `1`).
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to count.
    /// @return `1` if present, `0` otherwise.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType count(const InQueryKey& key) const noexcept
    {
        return contains(key) ? 1u : 0u;
    }

    /// @brief Precomputed-hash lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Iterator to the matching element, or `end()`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactSet::findByHash() hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? Iterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    /// @brief Const precomputed-hash lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Const iterator to the matching element, or `end()`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactSet::findByHash() const hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? ConstIterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Const pointer to the matching element, or `nullptr`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactSet::findPtrByHash() hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? &this->m_entries[this->m_indices[idxSlot]].value : nullptr;
    }

    /// @brief Precomputed-hash membership check.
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

public:
    /// @brief Inserts a copy of @p key if not already present.
    /// @param[in] key Element to insert.
    /// @return Pair of iterator and insertion flag.
    InsertResult insert(const InKeyType& key) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        return insertWithHashImpl(this->hashKey(key), key);
    }

    /// @brief Move-inserts @p key if not already present.
    /// @param[in,out] key Element to move-insert.
    /// @return Pair of iterator and insertion flag.
    InsertResult insert(InKeyType&& key) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        return insertWithHashImpl(this->hashKey(key), std::move(key));
    }

    /// @brief Heterogeneous insert probing before constructing `InKeyType`.
    /// @tparam InQueryKey Transparent query key constructible into `InKeyType`.
    /// @param[in] key Transparent key to insert if absent.
    /// @return Pair of iterator and insertion flag.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>
    )
    InsertResult insert(const InQueryKey& key) noexcept
    {
        return insertWithHashImpl(this->hashKey(key), key);
    }

    /// @brief Inserts @p key using a caller-precomputed 64-bit hash.
    /// @tparam InKeyArg Homogeneous or transparent key constructible into `InKeyType`.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Element to insert.
    /// @return Pair of iterator and insertion flag.
    template <typename InKeyArg>
    requires(
        (gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType> ||
         container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InKeyArg>) &&
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&>
    )
    InsertResult insertByHash(const gp::UInt64 precomputedHash, InKeyArg&& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactSet::insertByHash() hash mismatch.");
        return insertWithHashImpl(precomputedHash, std::forward<InKeyArg>(key));
    }

    /// @brief Inserts all elements from @p init.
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

    /// @brief Constructs an element in-place if absent.
    /// @tparam InArgs Constructor argument types for `InKeyType`.
    /// @param[in] args Arguments forwarded to `InKeyType`'s constructor.
    /// @return Pair of iterator and insertion flag.
    template <typename... InArgs>
    requires gp::concepts::IsConstructibleWith<InKeyType, InArgs&&...> InsertResult emplace(InArgs&&... args) noexcept
    {
        if constexpr (sizeof...(InArgs) == 1u)
        {
            return emplaceSingleArg(std::forward<InArgs>(args)...);
        }
        else
        {
            InKeyType candidate(std::forward<InArgs>(args)...);
            return insertWithHashImpl(this->hashKey(candidate), std::move(candidate));
        }
    }

    /// @brief Inserts @p key if absent, or replaces the existing equivalent element in-place.
    /// @param[in] key Element to insert or replace with.
    /// @return Pair of iterator and true if newly inserted.
    InsertResult insertOrReplace(const InKeyType& key) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        return insertOrReplaceImpl(key);
    }

    /// @brief Move overload of `insertOrReplace`.
    /// @param[in,out] key Element to move-insert or move-replace with.
    /// @return Pair of iterator and true if newly inserted.
    InsertResult insertOrReplace(InKeyType&& key) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        return insertOrReplaceImpl(std::move(key));
    }

    /// @brief Heterogeneous overload of `insertOrReplace`.
    /// @tparam InQueryKey Transparent query key constructible into `InKeyType`.
    /// @param[in] key Transparent key to insert or replace with.
    /// @return Pair of iterator and true if newly inserted.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>
    )
    InsertResult insertOrReplace(const InQueryKey& key) noexcept
    {
        return insertOrReplaceImpl(key);
    }

    /// @brief Finds an existing element matching @p key or inserts @p key and returns a reference to it.
    /// @param[in] key Element to locate or insert.
    /// @return Const reference to the stored element.
    [[nodiscard]] const InKeyType& findOrAdd(const InKeyType& key) noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const InsertResult result = insert(key);
        GP_ASSERT(result.first != this->end(), "gp::CompactSet::findOrAdd() failed to allocate storage.");
        return *result.first;
    }

    /// @brief Move overload of `findOrAdd`.
    /// @param[in,out] key Element to locate or move-insert.
    /// @return Const reference to the stored element.
    [[nodiscard]] const InKeyType& findOrAdd(InKeyType&& key) noexcept
        requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        const InsertResult result = insert(std::move(key));
        GP_ASSERT(result.first != this->end(), "gp::CompactSet::findOrAdd() failed to allocate storage.");
        return *result.first;
    }

    /// @brief Heterogeneous overload of `findOrAdd`.
    /// @tparam InQueryKey Transparent query key constructible into `InKeyType`.
    /// @param[in] key Transparent key to locate or insert.
    /// @return Const reference to the stored element.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>
    )
    [[nodiscard]] const InKeyType& findOrAdd(const InQueryKey& key) noexcept
    {
        const InsertResult result = insert(key);
        GP_ASSERT(result.first != this->end(), "gp::CompactSet::findOrAdd() heterogeneous failed to allocate storage.");
        return *result.first;
    }

    /// @brief Removes the element matching @p key via O(1) tail-swap compaction.
    /// @param[in] key Key to erase.
    /// @return True if removed, false if absent.
    bool erase(const InKeyType& key) noexcept
    {
        return eraseImpl(key, this->hashKey(key));
    }

    /// @brief Heterogeneous `erase` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to erase.
    /// @return True if removed, false if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool erase(const InQueryKey& key) noexcept
    {
        return eraseImpl(key, this->hashKey(key));
    }

    /// @brief Removes the element matching @p key using a caller-precomputed 64-bit hash.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to erase.
    /// @return True if removed, false if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    bool eraseByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactSet::eraseByHash() hash mismatch.");
        return eraseImpl(key, precomputedHash);
    }

    /// @brief Engine-style alias for `erase(key)`.
    /// @param[in] key Key to remove.
    /// @return True if removed, false if absent.
    bool remove(const InKeyType& key) noexcept
    {
        return eraseImpl(key, this->hashKey(key));
    }

    /// @brief Heterogeneous alias for `erase(key)`.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to remove.
    /// @return True if removed, false if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool remove(const InQueryKey& key) noexcept
    {
        return eraseImpl(key, this->hashKey(key));
    }

    /// @brief Moves the stored element matching @p key into @p outValue and erases it.
    /// @param[in] key Key to extract.
    /// @param[out] outValue Receives the moved element when found.
    /// @return True if found and extracted, false otherwise.
    bool removeAndCopyValue(const InKeyType& key, InKeyType& outValue) noexcept
        requires gp::concepts::IsMoveAssignable<InKeyType>
    {
        return removeAndCopyValueImpl(key, outValue);
    }

    /// @brief Heterogeneous `removeAndCopyValue` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to extract.
    /// @param[out] outValue Receives the moved element when found.
    /// @return True if found and extracted, false otherwise.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsMoveAssignable<InKeyType>
    )
    bool removeAndCopyValue(const InQueryKey& key, InKeyType& outValue) noexcept
    {
        return removeAndCopyValueImpl(key, outValue);
    }

    /// @brief Transfers non-conflicting elements from @p source into `*this`.
    /// @param[in,out] source Source compact set.
    void merge(CompactSet& source) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 hash = this->hashKey(*it);
            if (this->findFirstIndexSlot(*it, hash) == Base::kInvalidSlot)
            {
                const Iterator inserted =
                    this->appendNewEntryWithAliasingGuard(hash, std::move(it.m_slot->mutableValue));
                if (inserted == this->end())
                {
                    return;
                }
                it = source.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

public:
    /// @brief Checks whether every element in `*this` also exists in @p other.
    /// @param[in] other Candidate superset.
    /// @return True if `*this` is a subset of @p other.
    [[nodiscard]] bool isSubsetOf(const CompactSet& other) const noexcept
    {
        if (this == &other)
        {
            return true;
        }
        if (this->m_size > other.m_size)
        {
            return false;
        }
        for (SizeType i = 0u; i < this->m_size; ++i)
        {
            if (!other.contains(this->m_entries[i].value))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Checks whether every element in @p other also exists in `*this`.
    /// @param[in] other Candidate subset.
    /// @return True if `*this` is a superset of @p other.
    [[nodiscard]] bool isSupersetOf(const CompactSet& other) const noexcept
    {
        return other.isSubsetOf(*this);
    }

    /// @brief Checks whether `*this` and @p other share zero common elements.
    /// @param[in] other Peer set.
    /// @return True if disjoint.
    [[nodiscard]] bool isDisjointFrom(const CompactSet& other) const noexcept
    {
        if (this->isEmpty() || other.isEmpty())
        {
            return true;
        }
        if (this == &other)
        {
            return false;
        }
        const CompactSet& smaller = this->m_size <= other.m_size ? *this : other;
        const CompactSet& larger = this->m_size <= other.m_size ? other : *this;
        for (SizeType i = 0u; i < smaller.m_size; ++i)
        {
            if (larger.contains(smaller.m_entries[i].value))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Computes set union (`*this` U @p other) into a new `CompactSet`.
    /// @param[in] other Right-hand set.
    /// @return Union set.
    [[nodiscard]] CompactSet unionWith(const CompactSet& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const SizeType lowerBound = this->m_size >= other.m_size ? this->m_size : other.m_size;
        CompactSet result = makeAlgebraResult(lowerBound);
        for (SizeType i = 0u; i < this->m_size; ++i)
        {
            (void)result.insert(this->m_entries[i].value);
        }
        for (SizeType i = 0u; i < other.m_size; ++i)
        {
            (void)result.insert(other.m_entries[i].value);
        }
        return result;
    }

    /// @brief Computes set intersection (`*this` ∩ @p other) into a new `CompactSet` (zero allocs if disjoint).
    /// @param[in] other Right-hand set.
    /// @return Intersection set.
    [[nodiscard]] CompactSet intersectWith(const CompactSet& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const CompactSet& smaller = this->m_size <= other.m_size ? *this : other;
        const CompactSet& larger = this->m_size <= other.m_size ? other : *this;
        CompactSet result = makeAlgebraResult(0u);
        for (SizeType i = 0u; i < smaller.m_size; ++i)
        {
            if (larger.contains(smaller.m_entries[i].value))
            {
                (void)result.insert(smaller.m_entries[i].value);
            }
        }
        return result;
    }

    /// @brief Computes set difference (`*this` \ @p other) into a new `CompactSet` (zero allocs if subset).
    /// @param[in] other Elements to exclude.
    /// @return Difference set.
    [[nodiscard]] CompactSet differenceWith(const CompactSet& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        CompactSet result = makeAlgebraResult(0u);
        if (this == &other)
        {
            return result;
        }
        for (SizeType i = 0u; i < this->m_size; ++i)
        {
            if (!other.contains(this->m_entries[i].value))
            {
                (void)result.insert(this->m_entries[i].value);
            }
        }
        return result;
    }

    /// @brief Computes symmetric difference (`*this` Δ @p other) into a new `CompactSet` (zero allocs if equal).
    /// @param[in] other Right-hand set.
    /// @return Symmetric difference set.
    [[nodiscard]] CompactSet symmetricDifferenceWith(const CompactSet& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        CompactSet result = makeAlgebraResult(0u);
        if (this == &other)
        {
            return result;
        }
        for (SizeType i = 0u; i < this->m_size; ++i)
        {
            if (!other.contains(this->m_entries[i].value))
            {
                (void)result.insert(this->m_entries[i].value);
            }
        }
        for (SizeType i = 0u; i < other.m_size; ++i)
        {
            if (!this->contains(other.m_entries[i].value))
            {
                (void)result.insert(other.m_entries[i].value);
            }
        }
        return result;
    }

    /// @brief Adds all elements of @p other into `*this` in place.
    /// @param[in] other Source set.
    void unionInPlace(const CompactSet& other) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        if (this == &other || other.isEmpty())
        {
            return;
        }
        for (SizeType i = 0u; i < other.m_size; ++i)
        {
            (void)insert(other.m_entries[i].value);
        }
    }

    /// @brief Retains only elements of `*this` that also exist in @p other.
    /// @param[in] other Filter set.
    void intersectInPlace(const CompactSet& other) noexcept
    {
        if (this == &other)
        {
            return;
        }
        if (other.isEmpty())
        {
            this->clear();
            return;
        }
        for (Iterator it = this->begin(); it != this->end();)
        {
            if (!other.contains(*it))
            {
                it = this->erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    /// @brief Removes all elements of `*this` that exist in @p other.
    /// @param[in] other Elements to remove.
    void differenceInPlace(const CompactSet& other) noexcept
    {
        if (this == &other)
        {
            this->clear();
            return;
        }
        if (this->isEmpty() || other.isEmpty())
        {
            return;
        }
        if (other.m_size <= this->m_size)
        {
            for (SizeType i = 0u; i < other.m_size; ++i)
            {
                (void)erase(other.m_entries[i].value);
            }
        }
        else
        {
            for (Iterator it = this->begin(); it != this->end();)
            {
                if (other.contains(*it))
                {
                    it = this->erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }
    }

    /// @brief Replaces `*this` with the symmetric difference (`*this` Δ @p other) in place.
    /// @param[in] other Peer set.
    void symmetricDifferenceInPlace(const CompactSet& other) noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        if (this == &other)
        {
            this->clear();
            return;
        }
        for (SizeType i = 0u; i < other.m_size; ++i)
        {
            const InKeyType& elem = other.m_entries[i].value;
            const gp::UInt64 hash = this->hashKey(elem);
            const SizeType existing = this->findFirstIndexSlot(elem, hash);
            if (existing != Base::kInvalidSlot)
            {
                this->eraseAtIndexSlot(existing, this->m_indices[existing]);
            }
            else
            {
                (void)this->appendNewEntryWithAliasingGuard(hash, elem);
            }
        }
    }

public:
    /// @brief Exchanges contents with @p other.
    /// @param[in,out] other Peer compact set.
    void swap(CompactSet& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent set equality comparison.
    /// @param[in] other Peer compact set.
    /// @return True if both contain identical elements.
    [[nodiscard]] bool operator==(const CompactSet& other) const noexcept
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
            if (!other.contains(this->m_entries[i].value))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Order-independent set inequality comparison.
    /// @param[in] other Peer compact set.
    /// @return True if the sets differ.
    [[nodiscard]] bool operator!=(const CompactSet& other) const noexcept
    {
        return !(*this == other);
    }

private:
    [[nodiscard]] CompactSet makeAlgebraResult(const SizeType reserveHint) const noexcept
    {
        if constexpr (gp::concepts::IsCopyConstructible<InAllocator>)
        {
            return CompactSet(reserveHint, this->m_hash, this->m_equal, this->m_allocator);
        }
        else
        {
            return CompactSet(reserveHint, this->m_hash, this->m_equal);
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

    template <typename InKeyArg>
    InsertResult insertWithHashImpl(const gp::UInt64 hash, InKeyArg&& key) noexcept
    {
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_entries + this->m_indices[existing]), false);
        }
        const Iterator inserted = this->appendNewEntryWithAliasingGuard(hash, std::forward<InKeyArg>(key));
        return InsertResult(inserted, inserted != this->end());
    }

    template <typename InArg>
    InsertResult emplaceSingleArg(InArg&& arg) noexcept
    {
        using DecayedArg = std::remove_cvref_t<InArg>;
        if constexpr (
            gp::concepts::IsSameAs<DecayedArg, InKeyType> ||
            container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InArg>
        )
        {
            return insertWithHashImpl(this->hashKey(arg), std::forward<InArg>(arg));
        }
        else
        {
            InKeyType candidate(std::forward<InArg>(arg));
            return insertWithHashImpl(this->hashKey(candidate), std::move(candidate));
        }
    }

    template <typename InKeyArg>
    InsertResult insertOrReplaceImpl(InKeyArg&& key) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            const gp::UInt32 denseIdx = this->m_indices[existing];
            if constexpr (gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType>)
            {
                if (&key == &this->m_entries[denseIdx].value) [[unlikely]]
                {
                    return InsertResult(Iterator(this->m_entries + denseIdx), false);
                }
            }
            InKeyType replacement(std::forward<InKeyArg>(key));
            gp::memory::destructItem(&this->m_entries[denseIdx].mutableValue);
            ::new (static_cast<void*>(&this->m_entries[denseIdx].mutableValue)) InKeyType(std::move(replacement));
            return InsertResult(Iterator(this->m_entries + denseIdx), false);
        }
        const Iterator inserted = this->appendNewEntryWithAliasingGuard(hash, std::forward<InKeyArg>(key));
        return InsertResult(inserted, inserted != this->end());
    }

    template <typename InQueryKey>
    bool eraseImpl(const InQueryKey& key, const gp::UInt64 hash) noexcept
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
    bool removeAndCopyValueImpl(const InQueryKey& key, InKeyType& outValue) noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        if (idxSlot == Base::kInvalidSlot)
        {
            return false;
        }
        const gp::UInt32 denseIdx = this->m_indices[idxSlot];
        outValue = std::move(this->m_entries[denseIdx].mutableValue);
        this->eraseAtIndexSlot(idxSlot, denseIdx);
        return true;
    }
};

/// @brief ADL-discoverable swap overload for `gp::CompactSet`.
/// @tparam InKeyType Set element type.
/// @tparam InHash Hasher functor type.
/// @tparam InEqual Equality comparator type.
/// @tparam InAllocator Allocator type.
/// @param[in,out] lhs Left-hand compact set.
/// @param[in,out] rhs Right-hand compact set.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    CompactSet<InKeyType, InHash, InEqual, InAllocator>& lhs, CompactSet<InKeyType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::CompactSet` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::CompactSet<InKeyType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
