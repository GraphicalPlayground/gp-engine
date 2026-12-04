// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/MapTraits.hpp"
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

/// @brief Flat SIMD-probed open-addressed hash set modeled after Google Abseil SwissTable (ADR-0062).
/// @details Allocates a single contiguous block through `InAllocator` containing a 16-byte-aligned control-byte array
///          (`ctrl[0 .. capacity-1]`, sentinel, and mirrored tail) immediately followed by flat key slots of exact
///          `sizeof(InKeyType)`. Matches 16 tags per SIMD instruction on x86-64 SSE2 (8 on ARM64 NEON / portable
///          SWAR) and maintains up to an 87.5% (`7/8`) load factor with triangular probing and in-place tombstone
///          reclamation.
/// @tparam InKeyType Set element type (cannot be `const` or a reference).
/// @tparam InHash Hasher functor satisfying `gp::container::IsMapHasher<InHash, InKeyType>`.
/// @tparam InEqual Equality comparator satisfying `gp::container::IsMapKeyEqual<InEqual, InKeyType>`.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
class Set : public container::detail::SwissSetBase<InKeyType, InHash, InEqual, InAllocator, false>
{
    using Base = container::detail::SwissSetBase<InKeyType, InHash, InEqual, InAllocator, false>;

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
    using InsertResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a set populated from an initializer list (first occurrence wins on duplicates).
    /// @param[in] init Initializer list of elements.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    [[nodiscard]] Set(
        const std::initializer_list<InKeyType> init, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a set from an initializer list using an explicit allocator.
    /// @param[in] init Initializer list of elements.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] Set(const std::initializer_list<InKeyType> init, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a set from an iterator range `[first, last)`.
    /// @tparam InInputIt Input iterator yielding elements constructible into `InKeyType`.
    /// @param[in] first Start of range.
    /// @param[in] last Past-the-end sentinel.
    /// @param[in] hash Hasher functor instance.
    /// @param[in] equal Equality comparator instance.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] Set(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Replaces contents with elements from @p init.
    /// @param[in] init Initializer list of elements.
    /// @return Reference to `*this`.
    Set& operator=(const std::initializer_list<InKeyType> init) noexcept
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
    /// @return Iterator to the matching element, or `end()` if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Const `find` overload.
    /// @param[in] key Key to search for.
    /// @return Const iterator to the matching element, or `end()` if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous zero-allocation lookup for transparent hashers and comparators.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Iterator to the matching element, or `end()` if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous zero-allocation const lookup.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Const iterator to the matching element, or `end()` if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Returns a const pointer to the stored element matching @p key, or `nullptr` if absent.
    /// @param[in] key Key to search for.
    /// @return Pointer to the stored element, or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtr(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous zero-allocation `findPtr` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key.
    /// @return Pointer to the stored element, or `nullptr`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType* findPtr(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Checks whether @p key exists in the set.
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

    /// @brief Looks up @p key using a caller-precomputed 64-bit @p precomputedHash.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Iterator to the matching element, or `end()` if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(
            precomputedHash == this->hashKey(key),
            "gp::Set::findByHash() precomputedHash does not match getHash()(key)."
        );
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
    /// @return Const iterator to the matching element, or `end()` if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(
            precomputedHash == this->hashKey(key),
            "gp::Set::findByHash() const precomputedHash does not match getHash()(key)."
        );
        if (this->m_size == 0u)
        {
            return this->end();
        }
        const SizeType index = this->findFirstSlotIndex(key, precomputedHash);
        return index != Base::kInvalidSlot ? ConstIterator(this->m_ctrl + index, this->m_slots + index) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to search for.
    /// @return Const pointer to the matching element, or `nullptr` if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT const InKeyType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(
            precomputedHash == this->hashKey(key),
            "gp::Set::findPtrByHash() precomputedHash does not match getHash()(key)."
        );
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
    /// @details Useful in batched lookup loops to hide L3/DRAM latency before calling `findByHash()` or `contains()`.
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

public:
    /// @brief Inserts a copy of @p key if not already present.
    /// @param[in] key Element to insert.
    /// @return Pair of iterator to the element (or `end()` on allocation failure) and insertion flag.
    InsertResult insert(const InKeyType& key) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        return insertImpl(key);
    }

    /// @brief Move-inserts @p key if not already present.
    /// @param[in,out] key Element to move-insert.
    /// @return Pair of iterator to the element (or `end()` on allocation failure) and insertion flag.
    InsertResult insert(InKeyType&& key) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        return insertImpl(std::move(key));
    }

    /// @brief Heterogeneous insert that probes before constructing `InKeyType`, avoiding allocations on hits.
    /// @tparam InQueryKey Transparent query key constructible into `InKeyType`.
    /// @param[in] key Transparent key to probe and insert if absent.
    /// @return Pair of iterator to the element (or `end()` on allocation failure) and insertion flag.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>
    )
    InsertResult insert(const InQueryKey& key) noexcept
    {
        return insertImpl(key);
    }

    /// @brief Inserts @p key using a caller-precomputed 64-bit hash, avoiding redundant hashing.
    /// @tparam InKeyArg Homogeneous or transparent query key constructible into `InKeyType`.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Element or transparent key to insert if absent.
    /// @return Pair of iterator to the element (or `end()` on allocation failure) and insertion flag.
    template <typename InKeyArg>
    requires(
        (gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType> ||
         container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InKeyArg>) &&
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg &&>
    )
    InsertResult insertByHash(const gp::UInt64 precomputedHash, InKeyArg&& key) noexcept
    {
        GP_ASSERT(
            precomputedHash == this->hashKey(key),
            "gp::Set::insertByHash() precomputedHash does not match getHash()(key)."
        );
        return insertWithHashImpl(precomputedHash, std::forward<InKeyArg>(key));
    }

    /// @brief Inserts all elements from an initializer list.
    /// @param[in] init Initializer list of elements.
    void insert(const std::initializer_list<InKeyType> init) noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        for (const InKeyType& element: init)
        {
            (void)insert(element);
        }
    }

    /// @brief Inserts all elements from iterator range `[first, last)`.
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

    /// @brief Constructs an element in-place if an equivalent element is not already present.
    /// @details Avoids constructing a temporary `InKeyType` when called with a single `InKeyType` or transparent
    ///          query argument. For multi-argument construction, constructs a temporary key on the stack to compute
    ///          its hash and moves it into the slot only if absent.
    /// @tparam InArgs Constructor argument types for `InKeyType`.
    /// @param[in] args Arguments forwarded to `InKeyType`'s constructor.
    /// @return Pair of iterator to the element (or `end()` on allocation failure) and insertion flag.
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
            return insertImpl(std::move(candidate));
        }
    }

    /// @brief Inserts @p key if absent, or replaces the existing equivalent element in-place.
    /// @details Useful when equality compares an identifier field while non-key metadata fields should be updated.
    /// @param[in] key Element to insert or replace with.
    /// @return Pair of iterator to the element (or `end()` on allocation failure) and true if newly inserted.
    InsertResult insertOrReplace(const InKeyType& key) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        return insertOrReplaceImpl(key);
    }

    /// @brief Move overload of `insertOrReplace`.
    /// @param[in,out] key Element to move-insert or move-replace with.
    /// @return Pair of iterator to the element (or `end()` on allocation failure) and true if newly inserted.
    InsertResult insertOrReplace(InKeyType&& key) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        return insertOrReplaceImpl(std::move(key));
    }

    /// @brief Heterogeneous overload of `insertOrReplace`.
    /// @tparam InQueryKey Transparent query key constructible into `InKeyType`.
    /// @param[in] key Transparent key to insert or replace with.
    /// @return Pair of iterator to the element (or `end()` on allocation failure) and true if newly inserted.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&>
    )
    InsertResult insertOrReplace(const InQueryKey& key) noexcept
    {
        return insertOrReplaceImpl(key);
    }

    /// @brief Finds an existing element matching @p key or inserts @p key and returns a reference to the stored entry.
    /// @param[in] key Element to locate or insert.
    /// @return Const reference to the stored element.
    [[nodiscard]] const InKeyType& findOrAdd(const InKeyType& key) noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const InsertResult result = insert(key);
        GP_ASSERT(result.first != this->end(), "gp::Set::findOrAdd() failed to allocate storage.");
        return *result.first;
    }

    /// @brief Move overload of `findOrAdd`.
    /// @param[in,out] key Element to locate or move-insert.
    /// @return Const reference to the stored element.
    [[nodiscard]] const InKeyType& findOrAdd(InKeyType&& key) noexcept
        requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        const InsertResult result = insert(std::move(key));
        GP_ASSERT(result.first != this->end(), "gp::Set::findOrAdd() failed to allocate storage.");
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
        GP_ASSERT(result.first != this->end(), "gp::Set::findOrAdd() heterogeneous failed to allocate storage.");
        return *result.first;
    }

    /// @brief Removes the element matching @p key if present.
    /// @param[in] key Key to erase.
    /// @return True if an element was removed, false if absent.
    bool erase(const InKeyType& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Heterogeneous `erase` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to erase.
    /// @return True if an element was removed, false if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool erase(const InQueryKey& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Removes the element matching @p key using a caller-precomputed 64-bit hash.
    /// @tparam InQueryKey Homogeneous or transparent query key type.
    /// @param[in] precomputedHash Caller-computed hash matching `getHash()(key)`.
    /// @param[in] key Key to erase.
    /// @return True if an element was removed, false if absent.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    bool eraseByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(
            precomputedHash == this->hashKey(key),
            "gp::Set::eraseByHash() precomputedHash does not match getHash()(key)."
        );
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

    /// @brief Engine-style alias for `erase(key)`.
    /// @param[in] key Key to remove.
    /// @return True if an element was removed, false if absent.
    bool remove(const InKeyType& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Heterogeneous alias for `erase(key)`.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to remove.
    /// @return True if an element was removed, false if absent.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool remove(const InQueryKey& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Moves the stored element matching @p key into @p outValue and erases it from the set.
    /// @param[in] key Key to extract.
    /// @param[out] outValue Receives the moved element when found.
    /// @return True if found and extracted, false if absent.
    bool removeAndCopyValue(const InKeyType& key, InKeyType& outValue) noexcept
        requires gp::concepts::IsMoveAssignable<InKeyType>
    {
        return removeAndCopyValueImpl(key, outValue);
    }

    /// @brief Heterogeneous `removeAndCopyValue` overload.
    /// @tparam InQueryKey Transparent query key type.
    /// @param[in] key Query key to extract.
    /// @param[out] outValue Receives the moved element when found.
    /// @return True if found and extracted, false if absent.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsMoveAssignable<InKeyType>
    )
    bool removeAndCopyValue(const InQueryKey& key, InKeyType& outValue) noexcept
    {
        return removeAndCopyValueImpl(key, outValue);
    }

    /// @brief Transfers non-conflicting elements from @p source into `*this` by moving them out of @p source.
    /// @param[in,out] source Source set whose unique elements are moved into `*this`.
    void merge(Set& source) noexcept requires gp::concepts::IsMoveConstructible<InKeyType>
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 hash = this->hashKey(*it);
            if (this->findFirstSlotIndex(*it, hash) == Base::kInvalidSlot)
            {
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
    [[nodiscard]] bool isSubsetOf(const Set& other) const noexcept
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
    [[nodiscard]] bool isSupersetOf(const Set& other) const noexcept
    {
        return other.isSubsetOf(*this);
    }

    /// @brief Checks whether `*this` and @p other share zero common elements.
    /// @param[in] other Peer set to test disjointness against.
    /// @return True if `*this` and @p other have an empty intersection.
    [[nodiscard]] bool isDisjointFrom(const Set& other) const noexcept
    {
        if (this->isEmpty() || other.isEmpty())
        {
            return true;
        }
        if (this == &other)
        {
            return false;
        }
        const Set& smaller = this->m_size <= other.m_size ? *this : other;
        const Set& larger = this->m_size <= other.m_size ? other : *this;
        for (ConstIterator it = smaller.begin(); it != smaller.end(); ++it)
        {
            if (larger.contains(*it))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Computes the set union (`*this` U @p other) into a new `Set`.
    /// @param[in] other Right-hand set.
    /// @return New set containing all elements present in either `*this` or @p other.
    [[nodiscard]] Set unionWith(const Set& other) const noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const SizeType lowerBound = this->m_size >= other.m_size ? this->m_size : other.m_size;
        Set result = makeAlgebraResult(lowerBound);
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

    /// @brief Computes the set intersection (`*this` ∩ @p other) into a new `Set`.
    /// @details Allocates zero bytes when `*this` and @p other are disjoint.
    /// @param[in] other Right-hand set.
    /// @return New set containing elements present in both `*this` and @p other.
    [[nodiscard]] Set intersectWith(const Set& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        const Set& smaller = this->m_size <= other.m_size ? *this : other;
        const Set& larger = this->m_size <= other.m_size ? other : *this;
        Set result = makeAlgebraResult(0u);
        for (ConstIterator it = smaller.begin(); it != smaller.end(); ++it)
        {
            if (larger.contains(*it))
            {
                (void)result.insert(*it);
            }
        }
        return result;
    }

    /// @brief Computes the set difference (`*this` \ @p other) into a new `Set`.
    /// @details Allocates zero bytes when `*this` is a subset of @p other.
    /// @param[in] other Elements to exclude.
    /// @return New set containing elements in `*this` that are absent from @p other.
    [[nodiscard]] Set differenceWith(const Set& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        Set result = makeAlgebraResult(0u);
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

    /// @brief Computes the symmetric difference (`*this` Δ @p other) into a new `Set`.
    /// @details Allocates zero bytes when `*this` and @p other are equal.
    /// @param[in] other Right-hand set.
    /// @return New set containing elements present in exactly one of `*this` or @p other.
    [[nodiscard]] Set symmetricDifferenceWith(const Set& other) const noexcept
        requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        Set result = makeAlgebraResult(0u);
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

    /// @brief Adds all elements of @p other into `*this` in place (`*this |= other`).
    /// @param[in] other Source set whose elements are copied into `*this`.
    void unionInPlace(const Set& other) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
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

    /// @brief Retains only elements of `*this` that also exist in @p other (`*this &= other`).
    /// @param[in] other Filter set.
    void intersectInPlace(const Set& other) noexcept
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

    /// @brief Removes all elements from `*this` that exist in @p other (`*this -= other`).
    /// @param[in] other Elements to remove.
    void differenceInPlace(const Set& other) noexcept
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

    /// @brief Replaces `*this` with the symmetric difference (`*this` Δ @p other) in place (`*this ^= other`).
    /// @param[in] other Peer set.
    void symmetricDifferenceInPlace(const Set& other) noexcept requires gp::concepts::IsCopyConstructible<InKeyType>
    {
        if (this == &other)
        {
            this->clear();
            return;
        }
        for (ConstIterator it = other.begin(); it != other.end(); ++it)
        {
            const gp::UInt64 hash = this->hashKey(*it);
            const SizeType existing = this->findFirstSlotIndex(*it, hash);
            if (existing != Base::kInvalidSlot)
            {
                this->eraseAtSlot(existing);
            }
            else
            {
                (void)this->emplaceSlotWithAliasingGuard(hash, *it);
            }
        }
    }

public:
    /// @brief Exchanges contents with @p other.
    /// @param[in,out] other Peer set to swap with.
    void swap(Set& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent set equality comparison.
    /// @param[in] other Peer set to compare against.
    /// @return True if both sets contain the exact same elements.
    [[nodiscard]] bool operator==(const Set& other) const noexcept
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
    /// @param[in] other Peer set to compare against.
    /// @return True if the sets differ.
    [[nodiscard]] bool operator!=(const Set& other) const noexcept
    {
        return !(*this == other);
    }

private:
    /// @brief Constructs an empty result set inheriting `*this`'s hash, equal, and allocator policy.
    /// @param[in] reserveHint Initial reservation hint.
    /// @return Empty pre-reserved set.
    [[nodiscard]] Set makeAlgebraResult(const SizeType reserveHint) const noexcept
    {
        if constexpr (gp::concepts::IsCopyConstructible<InAllocator>)
        {
            return Set(reserveHint, this->m_hash, this->m_equal, this->m_allocator);
        }
        else
        {
            return Set(reserveHint, this->m_hash, this->m_equal);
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

    template <typename InKeyArg>
    InsertResult insertWithHashImpl(const gp::UInt64 hash, InKeyArg&& key) noexcept
    {
        const SizeType existing = this->findFirstSlotIndex(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
        }
        const Iterator inserted = this->emplaceSlotWithAliasingGuard(hash, std::forward<InKeyArg>(key));
        return InsertResult(inserted, inserted != this->end());
    }

    template <typename InKeyArg>
    InsertResult insertImpl(InKeyArg&& key) noexcept
    {
        return insertWithHashImpl(this->hashKey(key), std::forward<InKeyArg>(key));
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
            return insertImpl(std::forward<InArg>(arg));
        }
        else
        {
            InKeyType candidate(std::forward<InArg>(arg));
            return insertImpl(std::move(candidate));
        }
    }

    template <typename InKeyArg>
    InsertResult insertOrReplaceImpl(InKeyArg&& key) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstSlotIndex(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            if constexpr (gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType>)
            {
                if (&key == &this->m_slots[existing].value) [[unlikely]]
                {
                    return InsertResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
                }
            }
            // Construct the replacement BEFORE destroying the existing slot so views referencing heap memory owned
            // by the existing slot (e.g. gp::StringView into a heap-allocated gp::String) stay valid.
            InKeyType replacement(std::forward<InKeyArg>(key));
            gp::memory::destructItem(&this->m_slots[existing].mutableValue);
            ::new (static_cast<void*>(&this->m_slots[existing].mutableValue)) InKeyType(std::move(replacement));
            return InsertResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
        }
        const Iterator inserted = this->emplaceSlotWithAliasingGuard(hash, std::forward<InKeyArg>(key));
        return InsertResult(inserted, inserted != this->end());
    }

    template <typename InQueryKey>
    bool eraseImpl(const InQueryKey& key) noexcept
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
    bool removeAndCopyValueImpl(const InQueryKey& key, InKeyType& outValue) noexcept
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
        outValue = std::move(this->m_slots[index].mutableValue);
        this->eraseAtSlot(index);
        return true;
    }
};

/// @brief ADL-discoverable swap overload for `gp::Set`.
/// @tparam InKeyType Set element type.
/// @tparam InHash Hasher functor type.
/// @tparam InEqual Equality comparator type.
/// @tparam InAllocator Allocator type.
/// @param[in,out] lhs Left-hand set.
/// @param[in,out] rhs Right-hand set.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
void swap(Set<InKeyType, InHash, InEqual, InAllocator>& lhs, Set<InKeyType, InHash, InEqual, InAllocator>& rhs) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::Set` into bitwise relocation when its allocator is stateless and functors are relocatable.
template <typename InKeyType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::Set<InKeyType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
