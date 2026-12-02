// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/BitWordOps.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/details/SparseSetBase.hpp"
#include "containers/sets/SetTypes.hpp"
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

/// @brief Handle-stable sparse multi-set permitting duplicate elements via O(1) bucket chaining (ADR-0062).
/// @details Duplicate elements chain directly in the same power-of-two bucket via `nextInBucket`, so `count()`,
///          `forEachKey()`, `forEachId()`, `findAll()`, `findAllIds()`, and `eraseAll()` walk only colliding entries
///          in one bucket chain while preserving `SetSlotId` stability across insertions, rehashes, and erasures.
/// @tparam InKeyType Set element type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
class SparseMultiSet : public container::detail::SparseSetBase<InKeyType, InHash, InEqual, InAllocator, true>
{
    using Base = container::detail::SparseSetBase<InKeyType, InHash, InEqual, InAllocator, true>;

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
    using typename Base::Pointer;
    using typename Base::Reference;
    using typename Base::SizeType;
    using typename Base::SlotIdType;
    using typename Base::ValueType;
    using InsertUniqueResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a sparse multi-set from an initializer list (duplicates preserved).
    /// @param[in] init Initializer list of elements.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] SparseMultiSet(
        const std::initializer_list<InKeyType> init, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a sparse multi-set from an initializer list using an explicit allocator.
    /// @param[in] init Initializer list of elements.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] SparseMultiSet(const std::initializer_list<InKeyType> init, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a sparse multi-set from `[first, last)`.
    /// @tparam InInputIt Input iterator type.
    /// @param[in] first Start of range.
    /// @param[in] last Past-the-end sentinel.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] SparseMultiSet(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Replaces contents with elements from @p init.
    /// @param[in] init Initializer list of elements.
    /// @return Reference to `*this`.
    SparseMultiSet& operator=(const std::initializer_list<InKeyType> init) noexcept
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
    /// @brief Finds the stable `SetSlotId` of the first element matching @p key.
    /// @param[in] key Key to search for.
    /// @return Stable slot handle or invalid sentinel.
    [[nodiscard]] GP_FORCEINLINE_HINT SetSlotId findId(const InKeyType& key) const noexcept
    {
        return SetSlotId(this->findFirstSlot(key, this->hashKey(key)));
    }

    /// @brief Heterogeneous `findId` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Stable slot handle or invalid sentinel.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT SetSlotId findId(const InQueryKey& key) const noexcept
    {
        return SetSlotId(this->findFirstSlot(key, this->hashKey(key)));
    }

    /// @brief Precomputed-hash `findIdByHash` overload.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Stable slot handle or invalid sentinel.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT SetSlotId
        findIdByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiSet::findIdByHash() hash mismatch.");
        return SetSlotId(this->findFirstSlot(key, precomputedHash));
    }

    /// @brief Precomputed-hash iterator lookup returning the first matching element.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Iterator to first match, or `end()`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiSet::findByHash() hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidSetSlotIndex ? makeIter(slotIdx) : this->end();
    }

    /// @brief Const precomputed-hash iterator lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Const iterator to first match, or `end()`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiSet::findByHash() const hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidSetSlotIndex ? makeConstIter(slotIdx) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Const pointer to first match, or `nullptr`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiSet::findPtrByHash() hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidSetSlotIndex ? &this->m_slots[slotIdx].storage.value : nullptr;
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

    /// @brief Finds the first element matching @p key.
    /// @param[in] key Key to search for.
    /// @return Iterator to first match, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Const `find` overload.
    /// @param[in] key Key to search for.
    /// @return Const iterator to first match, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous `find` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Iterator to first match, or `end()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous const `find` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Const iterator to first match, or `end()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Returns a pointer to the first element matching @p key, or `nullptr`.
    /// @param[in] key Key to search for.
    /// @return Pointer to first match, or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtr(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous `findPtr` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Pointer to first match, or `nullptr`.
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

    /// @brief Counts all elements matching @p key in its hash bucket chain.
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

    /// @brief Invokes @p callback with the stable `SetSlotId` of every element matching @p key.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @tparam InCallback Unary functor invocable with `SetSlotId`.
    /// @param[in] key Key to match.
    /// @param[in] callback Visitor callback receiving each matching `SetSlotId`.
    /// @return Number of matching handles visited.
    template <typename InQueryKey, typename InCallback>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    SizeType forEachId(const InQueryKey& key, InCallback&& callback) const noexcept
    {
        if (this->m_size == 0u || this->m_bucketCount == 0u)
        {
            return 0u;
        }
        const SizeType bucket = static_cast<SizeType>(this->hashKey(key)) & (this->m_bucketCount - 1u);
        gp::UInt32 cur = this->m_buckets[bucket];
        SizeType visited = 0u;
        while (cur != kInvalidSetSlotIndex)
        {
            if (this->m_equal(this->m_slots[cur].storage.mutableValue, key))
            {
                callback(SetSlotId(cur));
                ++visited;
            }
            cur = this->m_slots[cur].nextInBucket;
        }
        return visited;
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

    /// @brief Appends all `SetSlotId` handles matching @p key into @p outIds via `pushBack()`.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @tparam InOutContainer Output sequence container supporting `pushBack(SetSlotId)`.
    /// @param[in] key Key to match.
    /// @param[out] outIds Destination container receiving matching slot handles.
    /// @return Number of handles appended.
    template <typename InQueryKey, typename InOutContainer>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    SizeType findAllIds(const InQueryKey& key, InOutContainer& outIds) const noexcept
    {
        return forEachId(
            key,
            [&outIds](const SetSlotId id) -> void
        {
            outIds.pushBack(id);
        }
        );
    }

public:
    /// @brief Inserts a copy of @p key (duplicates allowed) and returns its stable `SetSlotId`.
    /// @param[in] key Element to insert.
    /// @return Stable slot handle, or `SetSlotId::invalid()` on allocation failure.
    SetSlotId insertWithId(const InKeyType& key) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        return SetSlotId(this->insertNewSlotWithAliasingGuard(this->hashKey(key), key));
    }

    /// @brief Move-inserts @p key (duplicates allowed) and returns its stable `SetSlotId`.
    /// @param[in,out] key Element to move-insert.
    /// @return Stable slot handle, or `SetSlotId::invalid()` on allocation failure.
    SetSlotId insertWithId(InKeyType&& key) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        return SetSlotId(this->insertNewSlotWithAliasingGuard(this->hashKey(key), std::move(key)));
    }

    /// @brief Heterogeneous `insertWithId` (duplicates allowed).
    /// @tparam InQueryKey Transparent query key constructible into `InKeyType`.
    /// @param[in] key Transparent key to insert.
    /// @return Stable slot handle, or `SetSlotId::invalid()` on allocation failure.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>
    )
    SetSlotId insertWithId(const InQueryKey& key) noexcept
    {
        return SetSlotId(this->insertNewSlotWithAliasingGuard(this->hashKey(key), key));
    }

    /// @brief Emplaces a new element (duplicates allowed) and returns its stable `SetSlotId`.
    /// @tparam InArgs Constructor argument types for `InKeyType`.
    /// @param[in] args Arguments forwarded to `InKeyType`'s constructor.
    /// @return Stable slot handle, or `SetSlotId::invalid()` on allocation failure.
    template <typename... InArgs>
    requires gp::concepts::IsConstructibleWith<InKeyType, InArgs&&...>
    SetSlotId emplaceWithId(InArgs&&... args) noexcept
    {
        if constexpr (sizeof...(InArgs) == 1u)
        {
            return emplaceWithIdSingleArg(std::forward<InArgs>(args)...);
        }
        else
        {
            InKeyType candidate(std::forward<InArgs>(args)...);
            const gp::UInt64 hash = this->hashKey(candidate);
            return SetSlotId(this->insertNewSlotWithAliasingGuard(hash, std::move(candidate)));
        }
    }

    /// @brief Inserts a copy of @p key (duplicates allowed).
    /// @param[in] key Element to insert.
    /// @return Iterator to the inserted element, or `end()` on allocation failure.
    Iterator insert(const InKeyType& key) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const SetSlotId id = insertWithId(key);
        return id.isValid() ? makeIter(id.index) : this->end();
    }

    /// @brief Move-inserts @p key (duplicates allowed).
    /// @param[in,out] key Element to move-insert.
    /// @return Iterator to the inserted element, or `end()` on allocation failure.
    Iterator insert(InKeyType&& key) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        const SetSlotId id = insertWithId(std::move(key));
        return id.isValid() ? makeIter(id.index) : this->end();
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
        const SetSlotId id = insertWithId(key);
        return id.isValid() ? makeIter(id.index) : this->end();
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiSet::insertByHash() hash mismatch.");
        const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(precomputedHash, std::forward<InKeyArg>(key));
        return slotIdx != kInvalidSetSlotIndex ? makeIter(slotIdx) : this->end();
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
            const gp::UInt32 existing = this->findFirstSlot(key, hash);
            if (existing != kInvalidSetSlotIndex)
            {
                return InsertUniqueResult(makeIter(existing), false);
            }
            const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(hash, std::forward<InKeyArg>(key));
            return InsertUniqueResult(
                slotIdx != kInvalidSetSlotIndex ? makeIter(slotIdx) : this->end(), slotIdx != kInvalidSetSlotIndex
            );
        }
        else
        {
            InKeyType materialized(std::forward<InKeyArg>(key));
            return insertUnique(std::move(materialized));
        }
    }

    /// @brief Emplaces a new element (duplicates allowed).
    /// @tparam InArgs Constructor argument types for `InKeyType`.
    /// @param[in] args Arguments forwarded to `InKeyType`'s constructor.
    /// @return Iterator to the inserted element, or `end()` on allocation failure.
    template <typename... InArgs>
    requires gp::concepts::IsConstructibleWith<InKeyType, InArgs&&...> Iterator emplace(InArgs&&... args) noexcept
    {
        const SetSlotId id = emplaceWithId(std::forward<InArgs>(args)...);
        return id.isValid() ? makeIter(id.index) : this->end();
    }

    /// @brief Removes one element matching @p key in O(1) without moving other slots.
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiSet::eraseOneByHash() hash mismatch.");
        return eraseOneImpl(key, precomputedHash);
    }

    /// @brief Engine-style alias for `eraseOne`.
    /// @param[in] key Key to remove one occurrence of.
    /// @return True if removed, false if absent.
    bool removeOne(const InKeyType& key) noexcept
    {
        return eraseOneImpl(key, this->hashKey(key));
    }

    /// @brief Heterogeneous alias for `eraseOne`.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return True if removed, false if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool removeOne(const InQueryKey& key) noexcept
    {
        return eraseOneImpl(key, this->hashKey(key));
    }

    /// @brief Removes all elements comparing equal to @p key in its bucket chain.
    /// @param[in] key Key to remove all occurrences of.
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
    /// @param[in] key Key to remove all occurrences of.
    /// @return Number of elements removed.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    SizeType eraseAllByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMultiSet::eraseAllByHash() hash mismatch.");
        return eraseAllGuarded(key, precomputedHash);
    }

    /// @brief Engine-style alias for `eraseAll`.
    /// @param[in] key Key to remove all occurrences of.
    /// @return Number of elements removed.
    SizeType removeAll(const InKeyType& key) noexcept
    {
        return eraseAllGuarded(key, this->hashKey(key));
    }

    /// @brief Heterogeneous alias for `eraseAll`.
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
    /// @param[in,out] source Source sparse multi-set to drain.
    void merge(SparseMultiSet& source) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 hash = this->hashKey(*it);
            const gp::UInt32 slotIdx =
                this->insertNewSlotWithAliasingGuard(hash, std::move(source.m_slots[it.m_index].storage.mutableValue));
            if (slotIdx == kInvalidSetSlotIndex)
            {
                return;
            }
            it = source.erase(it);
        }
    }

    /// @brief Exchanges contents with @p other.
    /// @param[in,out] other Peer sparse multi-set.
    void swap(SparseMultiSet& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent multiset equality comparison.
    /// @param[in] other Peer sparse multi-set.
    /// @return True if both contain identical elements with matching multiplicities.
    [[nodiscard]] bool operator==(const SparseMultiSet& other) const noexcept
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
            if (countImpl(*it) != other.countImpl(*it))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Order-independent multiset inequality comparison.
    /// @param[in] other Peer sparse multi-set.
    /// @return True if the multi-sets differ.
    [[nodiscard]] bool operator!=(const SparseMultiSet& other) const noexcept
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

    template <typename InArg>
    SetSlotId emplaceWithIdSingleArg(InArg&& arg) noexcept
    {
        using DecayedArg = std::remove_cvref_t<InArg>;
        if constexpr (
            gp::concepts::IsSameAs<DecayedArg, InKeyType> ||
            container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InArg>
        )
        {
            const gp::UInt64 hash = this->hashKey(arg);
            return SetSlotId(this->insertNewSlotWithAliasingGuard(hash, std::forward<InArg>(arg)));
        }
        else
        {
            InKeyType candidate(std::forward<InArg>(arg));
            const gp::UInt64 hash = this->hashKey(candidate);
            return SetSlotId(this->insertNewSlotWithAliasingGuard(hash, std::move(candidate)));
        }
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator findImpl(const InQueryKey& key) noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidSetSlotIndex ? makeIter(slotIdx) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator findImpl(const InQueryKey& key) const noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidSetSlotIndex ? makeConstIter(slotIdx) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtrImpl(const InQueryKey& key) const noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, this->hashKey(key));
        return slotIdx != kInvalidSetSlotIndex ? &this->m_slots[slotIdx].storage.value : nullptr;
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
        while (cur != kInvalidSetSlotIndex)
        {
            if (this->m_equal(this->m_slots[cur].storage.mutableValue, key))
            {
                ++total;
            }
            cur = this->m_slots[cur].nextInBucket;
        }
        return total;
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
        while (cur != kInvalidSetSlotIndex)
        {
            if (this->m_equal(this->m_slots[cur].storage.mutableValue, key))
            {
                callback(this->m_slots[cur].storage.value);
                ++visited;
            }
            cur = this->m_slots[cur].nextInBucket;
        }
        return visited;
    }

    template <typename InQueryKey>
    bool eraseOneImpl(const InQueryKey& key, const gp::UInt64 hash) noexcept
    {
        const gp::UInt32 slotIdx = this->findFirstSlot(key, hash);
        if (slotIdx == kInvalidSetSlotIndex)
        {
            return false;
        }
        this->unlinkAndFreeSlot(slotIdx, hash);
        return true;
    }

    template <typename InQueryKey>
    SizeType eraseAllGuarded(const InQueryKey& key, const gp::UInt64 hash) noexcept
    {
        if (this->m_size == 0u || this->m_bucketCount == 0u)
        {
            return 0u;
        }
        if constexpr (gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>)
        {
            if (this->isArgumentAliasingSlots(key)) [[unlikely]]
            {
                const InKeyType keyCopy(key);
                return eraseAllUnaliased(keyCopy, hash);
            }
        }
        return eraseAllUnaliased(key, hash);
    }

    template <typename InQueryKey>
    SizeType eraseAllUnaliased(const InQueryKey& key, const gp::UInt64 hash) noexcept
    {
        const SizeType bucket = static_cast<SizeType>(hash) & (this->m_bucketCount - 1u);
        gp::UInt32* link = &this->m_buckets[bucket];
        SizeType removed = 0u;
        while (*link != kInvalidSetSlotIndex)
        {
            const gp::UInt32 cur = *link;
            if (this->m_equal(this->m_slots[cur].storage.mutableValue, key))
            {
                *link = this->m_slots[cur].nextInBucket;
                gp::memory::destructItem(&this->m_slots[cur].storage.mutableValue);
                container::detail::clearBit(this->m_occupancy, cur);
                this->m_slots[cur].nextInBucket = kInvalidSetSlotIndex;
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

/// @brief ADL-discoverable swap overload for `gp::SparseMultiSet`.
/// @tparam InKeyType Set element type.
/// @tparam InHash Hasher functor type.
/// @tparam InEqual Equality comparator type.
/// @tparam InAllocator Allocator type.
/// @param[in,out] lhs Left-hand sparse multi-set.
/// @param[in,out] rhs Right-hand sparse multi-set.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    SparseMultiSet<InKeyType, InHash, InEqual, InAllocator>& lhs,
    SparseMultiSet<InKeyType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::SparseMultiSet` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::SparseMultiSet<InKeyType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
