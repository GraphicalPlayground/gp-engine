// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissGroup.hpp"
#include "containers/details/SwissSetBase.hpp"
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
#include <new>   // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp
{

/// @brief Flat SIMD-probed open-addressed multi-set permitting duplicate elements (ADR-0062).
/// @details Shares the single-allocation SwissTable control-byte layout and SIMD probing engine of `gp::Set`.
///          Insertions always claim the first empty or deleted slot along the triangular probe sequence without
///          rejecting duplicates, while `count()`, `forEachKey()`, `findAll()`, and `eraseAll()` probe until a group
///          contains `kSwissCtrlEmpty`.
/// @tparam InKeyType Set element type (cannot be `const` or a reference).
/// @tparam InHash Hasher functor satisfying `gp::container::IsMapHasher<InHash, InKeyType>`.
/// @tparam InEqual Equality comparator satisfying `gp::container::IsMapKeyEqual<InEqual, InKeyType>`.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
class MultiSet : public container::detail::SwissSetBase<InKeyType, InHash, InEqual, InAllocator, true>
{
    using Base = container::detail::SwissSetBase<InKeyType, InHash, InEqual, InAllocator, true>;
    using CtrlType = typename Base::CtrlType;
    using GroupType = typename Base::GroupType;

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
    using typename Base::ValueType;
    using InsertUniqueResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a multi-set from an initializer list, preserving all duplicates.
    /// @param[in] init Initializer list of elements.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] MultiSet(
        const std::initializer_list<InKeyType> init, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a multi-set from an initializer list using an explicit allocator.
    /// @param[in] init Initializer list of elements.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] MultiSet(const std::initializer_list<InKeyType> init, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a multi-set from an iterator range `[first, last)`.
    /// @tparam InInputIt Input iterator yielding elements constructible into `InKeyType`.
    /// @param[in] first Start of range.
    /// @param[in] last Past-the-end sentinel.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] MultiSet(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Replaces contents with all elements from @p init.
    /// @param[in] init Initializer list of elements.
    /// @return Reference to `*this`.
    MultiSet& operator=(const std::initializer_list<InKeyType> init) noexcept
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
    /// @return Iterator to the first matching element, or `end()` if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Const `find` overload.
    /// @param[in] key Key to search for.
    /// @return Const iterator to the first matching element, or `end()` if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous `find` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Iterator to the first matching element, or `end()` if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous const `find` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Const iterator to the first matching element, or `end()` if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Returns a const pointer to the first element matching @p key, or `nullptr`.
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
    /// @return True if at least one match exists, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Heterogeneous `contains` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to test.
    /// @return True if at least one match exists, false otherwise.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Counts all elements comparing equal to @p key.
    /// @param[in] key Key to count.
    /// @return Number of stored occurrences matching @p key.
    [[nodiscard]] SizeType count(const InKeyType& key) const noexcept
    {
        return countImpl(key);
    }

    /// @brief Heterogeneous `count` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to count.
    /// @return Number of stored occurrences matching @p key.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] SizeType count(const InQueryKey& key) const noexcept
    {
        return countImpl(key);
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::MultiSet::findByHash() hash mismatch.");
        if (this->m_size == 0u)
        {
            return this->end();
        }
        const SizeType index = this->findFirstSlotIndex(key, precomputedHash);
        return index != Base::kInvalidSlot ? Iterator(this->m_ctrl + index, this->m_slots + index) : this->end();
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::MultiSet::findByHash() const hash mismatch.");
        if (this->m_size == 0u)
        {
            return this->end();
        }
        const SizeType index = this->findFirstSlotIndex(key, precomputedHash);
        return index != Base::kInvalidSlot ? ConstIterator(this->m_ctrl + index, this->m_slots + index) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup returning the first matching element, or `nullptr`.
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::MultiSet::findPtrByHash() hash mismatch.");
        if (this->m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = this->findFirstSlotIndex(key, precomputedHash);
        return index != Base::kInvalidSlot ? &this->m_slots[index].value : nullptr;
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

    /// @brief Prefetches the control group and candidate slot cache line for @p precomputedHash.
    /// @param[in] precomputedHash Caller-computed 64-bit hash.
    GP_FORCEINLINE_HINT void prefetchByHash(const gp::UInt64 precomputedHash) const noexcept
    {
        if (this->m_capacity == 0u)
        {
            return;
        }
        const SizeType offset = this->saltedH1(precomputedHash) & this->m_capacity;
        container::detail::swissPrefetchRead(this->m_ctrl + offset);
        container::detail::swissPrefetchRead(this->m_slots + offset);
    }

    /// @brief Prefetches the control group and candidate slot cache line for @p key.
    /// @param[in] key Key whose probe group will be prefetched.
    GP_FORCEINLINE_HINT void prefetch(const InKeyType& key) const noexcept
    {
        prefetchByHash(this->hashKey(key));
    }

    /// @brief Heterogeneous `prefetch` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key whose probe group will be prefetched.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    GP_FORCEINLINE_HINT void prefetch(const InQueryKey& key) const noexcept
    {
        prefetchByHash(this->hashKey(key));
    }

    /// @brief Invokes @p callback for every stored element comparing equal to @p key.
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

    /// @brief Appends copies of all elements comparing equal to @p key into @p outValues via `pushBack()`.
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
    /// @brief Inserts a copy of @p key (duplicates permitted).
    /// @param[in] key Element to insert.
    /// @return Iterator to the newly inserted element, or `end()` on allocation failure.
    Iterator insert(const InKeyType& key) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const gp::UInt64 hash = this->hashKey(key);
        return this->emplaceSlotWithAliasingGuard(hash, key);
    }

    /// @brief Move-inserts @p key (duplicates permitted).
    /// @param[in,out] key Element to move-insert.
    /// @return Iterator to the newly inserted element, or `end()` on allocation failure.
    Iterator insert(InKeyType&& key) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        const gp::UInt64 hash = this->hashKey(key);
        return this->emplaceSlotWithAliasingGuard(hash, std::move(key));
    }

    /// @brief Heterogeneous insert (duplicates permitted).
    /// @tparam InQueryKey Transparent query key constructible into `InKeyType`.
    /// @param[in] key Transparent key to insert.
    /// @return Iterator to the newly inserted element, or `end()` on allocation failure.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>
    )
    Iterator insert(const InQueryKey& key) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        return this->emplaceSlotWithAliasingGuard(hash, key);
    }

    /// @brief Inserts @p key using a caller-precomputed 64-bit hash (duplicates permitted).
    /// @tparam InKeyArg Homogeneous or transparent query key constructible into `InKeyType`.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Element to insert.
    /// @return Iterator to the newly inserted element, or `end()` on allocation failure.
    template <typename InKeyArg>
    requires(
        (gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType> ||
         container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InKeyArg>) &&
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&>
    )
    Iterator insertByHash(const gp::UInt64 precomputedHash, InKeyArg&& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::MultiSet::insertByHash() hash mismatch.");
        return this->emplaceSlotWithAliasingGuard(precomputedHash, std::forward<InKeyArg>(key));
    }

    /// @brief Inserts all elements from @p init (preserving duplicates).
    /// @param[in] init Initializer list of elements.
    void insert(const std::initializer_list<InKeyType> init) noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        for (const InKeyType& element: init)
        {
            (void)insert(element);
        }
    }

    /// @brief Inserts all elements from `[first, last)` (preserving duplicates).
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

    /// @brief Inserts @p key only if no equivalent element already exists in the multi-set.
    /// @tparam InKeyArg Homogeneous or transparent key constructible into `InKeyType`.
    /// @param[in] key Element to insert uniquely.
    /// @return Pair of iterator to the element (or `end()` on allocation failure) and insertion flag.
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
            const SizeType existing = this->findFirstSlotIndex(key, hash);
            if (existing != Base::kInvalidSlot)
            {
                return InsertUniqueResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
            }
            const Iterator inserted = this->emplaceSlotWithAliasingGuard(hash, std::forward<InKeyArg>(key));
            return InsertUniqueResult(inserted, inserted != this->end());
        }
        else
        {
            InKeyType materialized(std::forward<InKeyArg>(key));
            return insertUnique(std::move(materialized));
        }
    }

    /// @brief Constructs a new element in-place (duplicates permitted).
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
            return this->emplaceSlotWithAliasingGuard(hash, std::move(candidate));
        }
    }

    /// @brief Removes one element matching @p key.
    /// @param[in] key Key to erase one occurrence of.
    /// @return True if an occurrence was removed, false if absent.
    bool eraseOne(const InKeyType& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Heterogeneous `eraseOne` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return True if an occurrence was removed, false if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool eraseOne(const InQueryKey& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Removes one element matching @p key using a precomputed hash.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to erase one occurrence of.
    /// @return True if an occurrence was removed, false if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    bool eraseOneByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::MultiSet::eraseOneByHash() hash mismatch.");
        if (this->m_size == 0u)
        {
            return false;
        }
        const SizeType index = this->findFirstSlotIndex(key, precomputedHash);
        if (index == Base::kInvalidSlot)
        {
            return false;
        }
        this->eraseAtSlot(index);
        return true;
    }

    /// @brief Engine-style alias for `eraseOne`.
    /// @param[in] key Key to remove one occurrence of.
    /// @return True if an occurrence was removed, false if absent.
    bool removeOne(const InKeyType& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Heterogeneous engine-style alias for `eraseOne`.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return True if an occurrence was removed, false if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool removeOne(const InQueryKey& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Removes all elements comparing equal to @p key.
    /// @param[in] key Key to remove all occurrences of.
    /// @return Number of elements removed.
    SizeType eraseAll(const InKeyType& key) noexcept
    {
        return eraseAllImpl(key, this->hashKey(key));
    }

    /// @brief Heterogeneous `eraseAll` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Number of elements removed.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    SizeType eraseAll(const InQueryKey& key) noexcept
    {
        return eraseAllImpl(key, this->hashKey(key));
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::MultiSet::eraseAllByHash() hash mismatch.");
        return eraseAllImpl(key, precomputedHash);
    }

    /// @brief Engine-style alias for `eraseAll`.
    /// @param[in] key Key to remove all occurrences of.
    /// @return Number of elements removed.
    SizeType removeAll(const InKeyType& key) noexcept
    {
        return eraseAllImpl(key, this->hashKey(key));
    }

    /// @brief Heterogeneous engine-style alias for `eraseAll`.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Number of elements removed.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    SizeType removeAll(const InQueryKey& key) noexcept
    {
        return eraseAllImpl(key, this->hashKey(key));
    }

    /// @brief Moves all elements from @p source into `*this` (leaving @p source empty).
    /// @param[in,out] source Source multi-set to drain.
    void merge(MultiSet& source) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 hash = this->hashKey(*it);
            const SizeType target = this->prepareInsertSlot(hash);
            if (target == Base::kInvalidSlot)
            {
                return;
            }
            ::new (static_cast<void*>(&this->m_slots[target].mutableValue))
                InKeyType(std::move(it.m_slot->mutableValue));
            this->commitInsertSlot(target, hash);
            it = source.erase(it);
        }
    }

    /// @brief Exchanges contents with @p other.
    /// @param[in,out] other Peer multi-set.
    void swap(MultiSet& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent multiset equality comparison (matching element multiplicities).
    /// @param[in] other Peer multi-set to compare against.
    /// @return True if both multi-sets contain identical elements with identical counts.
    [[nodiscard]] bool operator==(const MultiSet& other) const noexcept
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
    /// @param[in] other Peer multi-set to compare against.
    /// @return True if the multi-sets differ.
    [[nodiscard]] bool operator!=(const MultiSet& other) const noexcept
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
            return this->emplaceSlotWithAliasingGuard(hash, std::forward<InArg>(arg));
        }
        else
        {
            InKeyType candidate(std::forward<InArg>(arg));
            const gp::UInt64 hash = this->hashKey(candidate);
            return this->emplaceSlotWithAliasingGuard(hash, std::move(candidate));
        }
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator findImpl(const InQueryKey& key) noexcept
    {
        if (this->m_size == 0u)
        {
            return this->end();
        }
        const SizeType index = this->findFirstSlotIndex(key, this->hashKey(key));
        return index != Base::kInvalidSlot ? Iterator(this->m_ctrl + index, this->m_slots + index) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator findImpl(const InQueryKey& key) const noexcept
    {
        if (this->m_size == 0u)
        {
            return this->end();
        }
        const SizeType index = this->findFirstSlotIndex(key, this->hashKey(key));
        return index != Base::kInvalidSlot ? ConstIterator(this->m_ctrl + index, this->m_slots + index) : this->end();
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtrImpl(const InQueryKey& key) const noexcept
    {
        if (this->m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = this->findFirstSlotIndex(key, this->hashKey(key));
        return index != Base::kInvalidSlot ? &this->m_slots[index].value : nullptr;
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
        SizeType offset = this->saltedH1(hash) & this->m_capacity;
        SizeType step = 0u;
        SizeType total = 0u;
        while (true)
        {
            const GroupType group(this->m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType candidate = (offset + lane) & this->m_capacity;
                if (this->m_equal(this->m_slots[candidate].mutableValue, key))
                {
                    ++total;
                }
            }
            if (group.matchEmpty())
            {
                return total;
            }
            step += Base::kGroupWidth;
            offset = (offset + step) & this->m_capacity;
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
        SizeType offset = this->saltedH1(hash) & this->m_capacity;
        SizeType step = 0u;
        SizeType visited = 0u;
        while (true)
        {
            const GroupType group(this->m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType candidate = (offset + lane) & this->m_capacity;
                if (this->m_equal(this->m_slots[candidate].mutableValue, key))
                {
                    callback(this->m_slots[candidate].value);
                    ++visited;
                }
            }
            if (group.matchEmpty())
            {
                return visited;
            }
            step += Base::kGroupWidth;
            offset = (offset + step) & this->m_capacity;
        }
    }

    template <typename InQueryKey>
    bool eraseOneImpl(const InQueryKey& key) noexcept
    {
        if (this->m_size == 0u)
        {
            return false;
        }
        const SizeType index = this->findFirstSlotIndex(key, this->hashKey(key));
        if (index == Base::kInvalidSlot)
        {
            return false;
        }
        this->eraseAtSlot(index);
        return true;
    }

    template <typename InQueryKey>
    SizeType eraseAllImpl(const InQueryKey& key, const gp::UInt64 hash) noexcept
    {
        if (this->m_size == 0u)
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
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = this->saltedH1(hash) & this->m_capacity;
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
                const SizeType candidate = (offset + lane) & this->m_capacity;
                if (!container::detail::isSwissCtrlFull(this->m_ctrl[candidate]))
                {
                    continue;
                }
                if (this->m_equal(this->m_slots[candidate].mutableValue, key))
                {
                    this->eraseAtSlot(candidate);
                    ++removed;
                }
            }
            if (sawEmpty)
            {
                return removed;
            }
            step += Base::kGroupWidth;
            offset = (offset + step) & this->m_capacity;
        }
    }
};

/// @brief ADL-discoverable swap overload for `gp::MultiSet`.
/// @tparam InKeyType Set element type.
/// @tparam InHash Hasher functor type.
/// @tparam InEqual Equality comparator type.
/// @tparam InAllocator Allocator type.
/// @param[in,out] lhs Left-hand multi-set.
/// @param[in,out] rhs Right-hand multi-set.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    MultiSet<InKeyType, InHash, InEqual, InAllocator>& lhs, MultiSet<InKeyType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::MultiSet` into bitwise relocation when its allocator is stateless and functors are relocatable.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::MultiSet<InKeyType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
