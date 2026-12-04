// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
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
#include <new>   // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp
{

/// @brief Handle-stable sparse hash set backed by a contiguous slot pool, `BitWord` occupancy mask, and zero-tombstone
///        bucket chaining (ADR-0062).
/// @details Modeled after Unreal Engine 5's `TSet` / `TSparseArray`. Erasing an element unlinks it from its hash
///          bucket in O(1) without leaving tombstones or moving any other element, keeping `SetSlotId` handles valid
///          across insertions, rehashes, and erasures until explicit `compact()` or `compactStable()`.
/// @tparam InKeyType Set element type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
class SparseSet : public container::detail::SparseSetBase<InKeyType, InHash, InEqual, InAllocator, false>
{
    using Base = container::detail::SparseSetBase<InKeyType, InHash, InEqual, InAllocator, false>;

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
    using InsertResult = Pair<Iterator, bool>;
    using InsertIdResult = Pair<SetSlotId, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a sparse set from an initializer list (first occurrence wins on duplicates).
    /// @param[in] init Initializer list of elements.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] SparseSet(
        const std::initializer_list<InKeyType> init, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a sparse set from an initializer list using an explicit allocator.
    /// @param[in] init Initializer list of elements.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] SparseSet(const std::initializer_list<InKeyType> init, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a sparse set from `[first, last)`.
    /// @tparam InInputIt Input iterator type.
    /// @param[in] first Start of range.
    /// @param[in] last Past-the-end sentinel.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] SparseSet(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Replaces contents with elements from @p init.
    /// @param[in] init Initializer list of elements.
    /// @return Reference to `*this`.
    SparseSet& operator=(const std::initializer_list<InKeyType> init) noexcept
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
    /// @brief Finds the stable `SetSlotId` for @p key, or `SetSlotId::invalid()` if absent.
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseSet::findIdByHash() hash mismatch.");
        return SetSlotId(this->findFirstSlot(key, precomputedHash));
    }

    /// @brief Precomputed-hash iterator lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Iterator to matching element, or `end()`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseSet::findByHash() hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidSetSlotIndex ? makeIter(slotIdx) : this->end();
    }

    /// @brief Const precomputed-hash iterator lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Const iterator to matching element, or `end()`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseSet::findByHash() const hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidSetSlotIndex ? makeConstIter(slotIdx) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Const pointer to matching element, or `nullptr`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseSet::findPtrByHash() hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidSetSlotIndex ? &this->m_slots[slotIdx].storage.value : nullptr;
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

    /// @brief Finds the element matching @p key.
    /// @param[in] key Key to search for.
    /// @return Iterator to matching element, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Const `find` overload.
    /// @param[in] key Key to search for.
    /// @return Const iterator to matching element, or `end()`.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous `find` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Iterator to matching element, or `end()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous const `find` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Const iterator to matching element, or `end()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Returns a const pointer to the stored element matching @p key, or `nullptr`.
    /// @param[in] key Key to search for.
    /// @return Pointer to matching element, or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtr(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous `findPtr` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Pointer to matching element, or `nullptr`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtr(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Checks whether @p key exists in the sparse set.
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

    /// @brief Counts matching elements (`0` or `1`).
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

public:
    /// @brief Inserts a copy of @p key and returns `{ SetSlotId, inserted }`.
    /// @param[in] key Element to insert.
    /// @return Pair of stable slot handle (or invalid on OOM) and insertion flag.
    InsertIdResult insertWithId(const InKeyType& key) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        return insertWithIdImpl(this->hashKey(key), key);
    }

    /// @brief Move-inserts @p key and returns `{ SetSlotId, inserted }`.
    /// @param[in,out] key Element to move-insert.
    /// @return Pair of stable slot handle and insertion flag.
    InsertIdResult insertWithId(InKeyType&& key) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        return insertWithIdImpl(this->hashKey(key), std::move(key));
    }

    /// @brief Heterogeneous `insertWithId` overload.
    /// @tparam InQueryKey Transparent query key constructible into `InKeyType`.
    /// @param[in] key Transparent key to insert.
    /// @return Pair of stable slot handle and insertion flag.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>
    )
    InsertIdResult insertWithId(const InQueryKey& key) noexcept
    {
        return insertWithIdImpl(this->hashKey(key), key);
    }

    /// @brief Emplaces an element in-place if absent and returns `{ SetSlotId, inserted }`.
    /// @tparam InArgs Constructor argument types for `InKeyType`.
    /// @param[in] args Arguments forwarded to `InKeyType`'s constructor.
    /// @return Pair of stable slot handle and insertion flag.
    template <typename... InArgs>
    requires gp::concepts::IsConstructibleWith<InKeyType, InArgs&&...>
    InsertIdResult emplaceWithId(InArgs&&... args) noexcept
    {
        if constexpr (sizeof...(InArgs) == 1u)
        {
            return emplaceWithIdSingleArg(std::forward<InArgs>(args)...);
        }
        else
        {
            InKeyType candidate(std::forward<InArgs>(args)...);
            return insertWithIdImpl(this->hashKey(candidate), std::move(candidate));
        }
    }

    /// @brief Inserts a copy of @p key if absent.
    /// @param[in] key Element to insert.
    /// @return Pair of iterator and insertion flag.
    InsertResult insert(const InKeyType& key) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const InsertIdResult res = insertWithIdImpl(this->hashKey(key), key);
        return InsertResult(res.first.isValid() ? makeIter(res.first.index) : this->end(), res.second);
    }

    /// @brief Move-inserts @p key if absent.
    /// @param[in,out] key Element to move-insert.
    /// @return Pair of iterator and insertion flag.
    InsertResult insert(InKeyType&& key) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        const InsertIdResult res = insertWithIdImpl(this->hashKey(key), std::move(key));
        return InsertResult(res.first.isValid() ? makeIter(res.first.index) : this->end(), res.second);
    }

    /// @brief Heterogeneous insert probing before constructing `InKeyType`.
    /// @tparam InQueryKey Transparent query key constructible into `InKeyType`.
    /// @param[in] key Transparent key to insert.
    /// @return Pair of iterator and insertion flag.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>
    )
    InsertResult insert(const InQueryKey& key) noexcept
    {
        const InsertIdResult res = insertWithIdImpl(this->hashKey(key), key);
        return InsertResult(res.first.isValid() ? makeIter(res.first.index) : this->end(), res.second);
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseSet::insertByHash() hash mismatch.");
        const InsertIdResult res = insertWithIdImpl(precomputedHash, std::forward<InKeyArg>(key));
        return InsertResult(res.first.isValid() ? makeIter(res.first.index) : this->end(), res.second);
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

    /// @brief Emplaces an element in-place if absent.
    /// @tparam InArgs Constructor argument types for `InKeyType`.
    /// @param[in] args Arguments forwarded to `InKeyType`'s constructor.
    /// @return Pair of iterator and insertion flag.
    template <typename... InArgs>
    requires gp::concepts::IsConstructibleWith<InKeyType, InArgs&&...> InsertResult emplace(InArgs&&... args) noexcept
    {
        const InsertIdResult res = emplaceWithId(std::forward<InArgs>(args)...);
        return InsertResult(res.first.isValid() ? makeIter(res.first.index) : this->end(), res.second);
    }

    /// @brief Inserts @p key if absent, or replaces the existing equivalent element in-place (preserving its
    ///        `SetSlotId`).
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
        GP_ASSERT(result.first != this->end(), "gp::SparseSet::findOrAdd() failed to allocate storage.");
        return *result.first;
    }

    /// @brief Move overload of `findOrAdd`.
    /// @param[in,out] key Element to locate or move-insert.
    /// @return Const reference to the stored element.
    [[nodiscard]] const InKeyType& findOrAdd(InKeyType&& key) noexcept
        requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        const InsertResult result = insert(std::move(key));
        GP_ASSERT(result.first != this->end(), "gp::SparseSet::findOrAdd() failed to allocate storage.");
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
        GP_ASSERT(result.first != this->end(), "gp::SparseSet::findOrAdd() heterogeneous failed to allocate storage.");
        return *result.first;
    }

    /// @brief Removes the element matching @p key in O(1) without moving any other slot.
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

    /// @brief Removes the element matching @p key using a precomputed 64-bit hash.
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseSet::eraseByHash() hash mismatch.");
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
    /// @param[in,out] source Source sparse set.
    void merge(SparseSet& source) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 hash = this->hashKey(*it);
            if (this->findFirstSlot(*it, hash) == kInvalidSetSlotIndex)
            {
                const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(
                    hash, std::move(source.m_slots[it.m_index].storage.mutableValue)
                );
                if (slotIdx == kInvalidSetSlotIndex)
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
    [[nodiscard]] bool isSubsetOf(const SparseSet& other) const noexcept
    {
        if (this == &other)
        {
            return true;
        }
        if (this->m_size > other.m_size)
        {
            return false;
        }
        for (ConstIterator it = this->begin(); it != this->end(); ++it)
        {
            if (!other.contains(*it))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Checks whether every element in @p other also exists in `*this`.
    /// @param[in] other Candidate subset.
    /// @return True if `*this` is a superset of @p other.
    [[nodiscard]] bool isSupersetOf(const SparseSet& other) const noexcept
    {
        return other.isSubsetOf(*this);
    }

    /// @brief Checks whether `*this` and @p other share zero common elements.
    /// @param[in] other Peer sparse set.
    /// @return True if disjoint.
    [[nodiscard]] bool isDisjointFrom(const SparseSet& other) const noexcept
    {
        if (this->isEmpty() || other.isEmpty())
        {
            return true;
        }
        if (this == &other)
        {
            return false;
        }
        const SparseSet& smaller = this->m_size <= other.m_size ? *this : other;
        const SparseSet& larger = this->m_size <= other.m_size ? other : *this;
        for (ConstIterator it = smaller.begin(); it != smaller.end(); ++it)
        {
            if (larger.contains(*it))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Computes set union (`*this` U @p other) into a new `SparseSet`.
    /// @param[in] other Right-hand set.
    /// @return Union set.
    [[nodiscard]] SparseSet unionWith(const SparseSet& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const SizeType lowerBound = this->m_size >= other.m_size ? this->m_size : other.m_size;
        SparseSet result = makeAlgebraResult(lowerBound);
        for (ConstIterator it = this->begin(); it != this->end(); ++it)
        {
            (void)result.insert(*it);
        }
        for (ConstIterator it = other.begin(); it != other.end(); ++it)
        {
            (void)result.insert(*it);
        }
        return result;
    }

    /// @brief Computes set intersection (`*this` ∩ @p other) into a new `SparseSet` (zero allocs if disjoint).
    /// @param[in] other Right-hand set.
    /// @return Intersection set.
    [[nodiscard]] SparseSet intersectWith(const SparseSet& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const SparseSet& smaller = this->m_size <= other.m_size ? *this : other;
        const SparseSet& larger = this->m_size <= other.m_size ? other : *this;
        SparseSet result = makeAlgebraResult(0u);
        for (ConstIterator it = smaller.begin(); it != smaller.end(); ++it)
        {
            if (larger.contains(*it))
            {
                (void)result.insert(*it);
            }
        }
        return result;
    }

    /// @brief Computes set difference (`*this` \ @p other) into a new `SparseSet` (zero allocs if subset).
    /// @param[in] other Elements to exclude.
    /// @return Difference set.
    [[nodiscard]] SparseSet differenceWith(const SparseSet& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        SparseSet result = makeAlgebraResult(0u);
        if (this == &other)
        {
            return result;
        }
        for (ConstIterator it = this->begin(); it != this->end(); ++it)
        {
            if (!other.contains(*it))
            {
                (void)result.insert(*it);
            }
        }
        return result;
    }

    /// @brief Computes symmetric difference (`*this` Δ @p other) into a new `SparseSet` (zero allocs if equal).
    /// @param[in] other Right-hand set.
    /// @return Symmetric difference set.
    [[nodiscard]] SparseSet symmetricDifferenceWith(const SparseSet& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        SparseSet result = makeAlgebraResult(0u);
        if (this == &other)
        {
            return result;
        }
        for (ConstIterator it = this->begin(); it != this->end(); ++it)
        {
            if (!other.contains(*it))
            {
                (void)result.insert(*it);
            }
        }
        for (ConstIterator it = other.begin(); it != other.end(); ++it)
        {
            if (!this->contains(*it))
            {
                (void)result.insert(*it);
            }
        }
        return result;
    }

    /// @brief Adds all elements of @p other into `*this` in place.
    /// @param[in] other Source set.
    void unionInPlace(const SparseSet& other) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        if (this == &other || other.isEmpty())
        {
            return;
        }
        for (ConstIterator it = other.begin(); it != other.end(); ++it)
        {
            (void)insert(*it);
        }
    }

    /// @brief Retains only elements of `*this` that also exist in @p other.
    /// @param[in] other Filter set.
    void intersectInPlace(const SparseSet& other) noexcept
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
    void differenceInPlace(const SparseSet& other) noexcept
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
            for (ConstIterator it = other.begin(); it != other.end(); ++it)
            {
                (void)erase(*it);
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
    void symmetricDifferenceInPlace(const SparseSet& other) noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        if (this == &other)
        {
            this->clear();
            return;
        }
        for (ConstIterator it = other.begin(); it != other.end(); ++it)
        {
            const gp::UInt64 hash = this->hashKey(*it);
            const gp::UInt32 existing = this->findFirstSlot(*it, hash);
            if (existing != kInvalidSetSlotIndex)
            {
                this->unlinkAndFreeSlot(existing, hash);
            }
            else
            {
                (void)this->insertNewSlotWithAliasingGuard(hash, *it);
            }
        }
    }

public:
    /// @brief Exchanges contents with @p other.
    /// @param[in,out] other Peer sparse set.
    void swap(SparseSet& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent set equality comparison.
    /// @param[in] other Peer sparse set.
    /// @return True if both contain identical elements.
    [[nodiscard]] bool operator==(const SparseSet& other) const noexcept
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
            if (!other.contains(*it))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Order-independent set inequality comparison.
    /// @param[in] other Peer sparse set.
    /// @return True if the sets differ.
    [[nodiscard]] bool operator!=(const SparseSet& other) const noexcept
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

    [[nodiscard]] SparseSet makeAlgebraResult(const SizeType reserveHint) const noexcept
    {
        if constexpr (gp::concepts::IsCopyConstructible<InAllocator>)
        {
            return SparseSet(reserveHint, this->m_hash, this->m_equal, this->m_allocator);
        }
        else
        {
            return SparseSet(reserveHint, this->m_hash, this->m_equal);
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

    template <typename InKeyArg>
    InsertIdResult insertWithIdImpl(const gp::UInt64 hash, InKeyArg&& key) noexcept
    {
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidSetSlotIndex)
        {
            return InsertIdResult(SetSlotId(existing), false);
        }
        const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(hash, std::forward<InKeyArg>(key));
        return InsertIdResult(SetSlotId(slotIdx), slotIdx != kInvalidSetSlotIndex);
    }

    template <typename InArg>
    InsertIdResult emplaceWithIdSingleArg(InArg&& arg) noexcept
    {
        using DecayedArg = std::remove_cvref_t<InArg>;
        if constexpr (
            gp::concepts::IsSameAs<DecayedArg, InKeyType> ||
            container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InArg>
        )
        {
            return insertWithIdImpl(this->hashKey(arg), std::forward<InArg>(arg));
        }
        else
        {
            InKeyType candidate(std::forward<InArg>(arg));
            return insertWithIdImpl(this->hashKey(candidate), std::move(candidate));
        }
    }

    template <typename InKeyArg>
    InsertResult insertOrReplaceImpl(InKeyArg&& key) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidSetSlotIndex)
        {
            if constexpr (gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType>)
            {
                if (&key == &this->m_slots[existing].storage.value) [[unlikely]]
                {
                    return InsertResult(makeIter(existing), false);
                }
            }
            InKeyType replacement(std::forward<InKeyArg>(key));
            gp::memory::destructItem(&this->m_slots[existing].storage.mutableValue);
            ::new (static_cast<void*>(&this->m_slots[existing].storage.mutableValue)) InKeyType(std::move(replacement));
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(hash, std::forward<InKeyArg>(key));
        return InsertResult(
            slotIdx != kInvalidSetSlotIndex ? makeIter(slotIdx) : this->end(), slotIdx != kInvalidSetSlotIndex
        );
    }

    template <typename InQueryKey>
    bool eraseImpl(const InQueryKey& key, const gp::UInt64 hash) noexcept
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
    bool removeAndCopyValueImpl(const InQueryKey& key, InKeyType& outValue) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 slotIdx = this->findFirstSlot(key, hash);
        if (slotIdx == kInvalidSetSlotIndex)
        {
            return false;
        }
        outValue = std::move(this->m_slots[slotIdx].storage.mutableValue);
        this->unlinkAndFreeSlot(slotIdx, hash);
        return true;
    }
};

/// @brief ADL-discoverable swap overload for `gp::SparseSet`.
/// @tparam InKeyType Set element type.
/// @tparam InHash Hasher functor type.
/// @tparam InEqual Equality comparator type.
/// @tparam InAllocator Allocator type.
/// @param[in,out] lhs Left-hand sparse set.
/// @param[in,out] rhs Right-hand sparse set.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    SparseSet<InKeyType, InHash, InEqual, InAllocator>& lhs, SparseSet<InKeyType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::SparseSet` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::SparseSet<InKeyType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
