// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/CompactMapBase.hpp"
#include "containers/details/MapTraits.hpp"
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

/// @brief Dense-array hash map with zero-hole random-access iteration and O(1) tail-swap erasure (ADR-0062).
/// @details Inspired by decoupled hash-index arrays (as in Bitsquid's data-oriented containers).
///          Stores active `Pair<const Key, Value>` entries contiguously in `[0 .. size() - 1]` and indexes them
///          through a lightweight 5-byte/slot SwissTable index table, keeping iteration at 100% cache-line efficiency
///          even after heavy erasures or with large mapped payloads.
/// @tparam InKeyType Map key type.
/// @tparam InValueType Mapped value type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
class CompactMap : public container::detail::CompactMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, false>
{
    using Base = container::detail::CompactMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, false>;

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
    using InsertResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a compact map from an initializer list (first value wins on duplicate keys).
    [[nodiscard]] CompactMap(
        const std::initializer_list<MutableValueType> init,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a compact map from an initializer list using an explicit allocator.
    [[nodiscard]] CompactMap(const std::initializer_list<MutableValueType> init, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a compact map from an iterator range `[first, last)`.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] CompactMap(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Assigns entries from @p init.
    CompactMap& operator=(const std::initializer_list<MutableValueType> init) noexcept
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
    /// @brief Finds the entry matching @p key.
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InKeyType& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Const `find` overload.
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InKeyType& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous `find` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous const `find` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
    }

    /// @brief Precomputed-hash lookup returning an iterator.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMap::findByHash() hash mismatch.");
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMap::findByHash() const hash mismatch.");
        const SizeType idxSlot = this->findFirstIndexSlot(key, precomputedHash);
        return idxSlot != Base::kInvalidSlot ? ConstIterator(this->m_entries + this->m_indices[idxSlot]) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMap::findPtrByHash() hash mismatch.");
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
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::CompactMap::findPtrByHash() const hash mismatch.");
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

    /// @brief Returns a pointer to the mapped value for @p key, or `nullptr` if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InKeyType& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Const `findPtr` overload.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous `findPtr` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InQueryKey& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous const `findPtr` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Returns a mutable reference to the mapped value for @p key; asserts that @p key exists.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InKeyType& key) noexcept
    {
        MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::CompactMap::at() key not found.");
        return *ptr;
    }

    /// @brief Const `at()` overload.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InKeyType& key) const noexcept
    {
        const MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::CompactMap::at() const key not found.");
        return *ptr;
    }

    /// @brief Heterogeneous `at()` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InQueryKey& key) noexcept
    {
        MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::CompactMap::at() heterogeneous key not found.");
        return *ptr;
    }

    /// @brief Heterogeneous const `at()` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InQueryKey& key) const noexcept
    {
        const MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::CompactMap::at() const heterogeneous key not found.");
        return *ptr;
    }

    /// @brief Returns a copy of the mapped value for @p key, or @p fallback if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType
        findOrDefault(const InKeyType& key, const MappedType& fallback = MappedType()) const noexcept
        requires gp::concepts::IsCopyConstructible<MappedType>
    {
        const MappedType* const ptr = findPtrImpl(key);
        return ptr != nullptr ? *ptr : fallback;
    }

    /// @brief Heterogeneous `findOrDefault` overload.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsCopyConstructible<MappedType>
    ) [[nodiscard]] GP_FORCEINLINE_HINT MappedType
        findOrDefault(const InQueryKey& key, const MappedType& fallback = MappedType()) const noexcept
    {
        const MappedType* const ptr = findPtrImpl(key);
        return ptr != nullptr ? *ptr : fallback;
    }

    /// @brief Checks whether @p key is present.
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InKeyType& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Heterogeneous `contains` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT bool contains(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key) != nullptr;
    }

    /// @brief Counts occurrences of @p key (`0` or `1`).
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType count(const InKeyType& key) const noexcept
    {
        return contains(key) ? 1u : 0u;
    }

    /// @brief Heterogeneous `count` overload (`0` or `1`).
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType count(const InQueryKey& key) const noexcept
    {
        return contains(key) ? 1u : 0u;
    }

public:
    /// @brief Accesses or default-inserts the mapped value for @p key.
    [[nodiscard]] MappedType& operator[](const InKeyType& key) noexcept
        requires gp::concepts::IsDefaultConstructible<InValueType>
    {
        const InsertResult res = tryEmplace(key);
        GP_ASSERT(res.first != this->end(), "gp::CompactMap::operator[] allocation failed.");
        return res.first.value();
    }

    /// @brief Rvalue-key `operator[]`.
    [[nodiscard]] MappedType& operator[](InKeyType&& key) noexcept
        requires gp::concepts::IsDefaultConstructible<InValueType>
    {
        const InsertResult res = tryEmplace(std::move(key));
        GP_ASSERT(res.first != this->end(), "gp::CompactMap::operator[] allocation failed.");
        return res.first.value();
    }

    /// @brief Heterogeneous `operator[]`.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsDefaultConstructible<InValueType>
    )
    [[nodiscard]] MappedType& operator[](const InQueryKey& key) noexcept
    {
        const InsertResult res = tryEmplace(key);
        GP_ASSERT(res.first != this->end(), "gp::CompactMap::operator[] heterogeneous allocation failed.");
        return res.first.value();
    }

    /// @brief Returns the value for @p key, default-inserting it when absent.
    [[nodiscard]] MappedType& findOrAdd(const InKeyType& key) noexcept
        requires gp::concepts::IsDefaultConstructible<InValueType>
    {
        return (*this)[key];
    }

    /// @brief Returns the value for the key, inserting the explicit fallback value when absent.
    template <typename InValArg>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArg&&>
    [[nodiscard]] MappedType& findOrAdd(const InKeyType& key, InValArg&& defaultValue) noexcept
    {
        const InsertResult res = tryEmplace(key, std::forward<InValArg>(defaultValue));
        GP_ASSERT(res.first != this->end(), "gp::CompactMap::findOrAdd() allocation failed.");
        return res.first.value();
    }

    /// @brief Heterogeneous `findOrAdd`.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsDefaultConstructible<InValueType>
    )
    [[nodiscard]] MappedType& findOrAdd(const InQueryKey& key) noexcept
    {
        return (*this)[key];
    }

    /// @brief Heterogeneous `findOrAdd` with explicit fallback value.
    template <typename InQueryKey, typename InValArg>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&>
    )
    [[nodiscard]] MappedType& findOrAdd(const InQueryKey& key, InValArg&& defaultValue) noexcept
    {
        const InsertResult res = tryEmplace(key, std::forward<InValArg>(defaultValue));
        GP_ASSERT(res.first != this->end(), "gp::CompactMap::findOrAdd() heterogeneous allocation failed.");
        return res.first.value();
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

    /// @brief Inserts or overwrites the mapped value for @p key.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> &&
        container::detail::IsAssignableValue<InValueType, InValArg &&>
    )
    InsertResult insertOrAssign(const InKeyType& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            const gp::UInt32 denseIdx = this->m_indices[existing];
            this->m_entries[denseIdx].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(this->m_entries + denseIdx), false);
        }
        const Iterator it = this->appendNewEntryWithAliasingGuard(hash, key, std::forward<InValArg>(value));
        return InsertResult(it, it != this->end());
    }

    /// @brief Move-key `insertOrAssign`.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> &&
        container::detail::IsAssignableValue<InValueType, InValArg &&>
    )
    InsertResult insertOrAssign(InKeyType&& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            const gp::UInt32 denseIdx = this->m_indices[existing];
            this->m_entries[denseIdx].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(this->m_entries + denseIdx), false);
        }
        const Iterator it = this->appendNewEntryWithAliasingGuard(hash, std::move(key), std::forward<InValArg>(value));
        return InsertResult(it, it != this->end());
    }

    /// @brief Heterogeneous `insertOrAssign`.
    template <typename InQueryKey, typename InValArg>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg &&> &&
        container::detail::IsAssignableValue<InValueType, InValArg &&>
    )
    InsertResult insertOrAssign(const InQueryKey& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            const gp::UInt32 denseIdx = this->m_indices[existing];
            this->m_entries[denseIdx].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(this->m_entries + denseIdx), false);
        }
        const Iterator it = this->appendNewEntryWithAliasingGuard(hash, key, std::forward<InValArg>(value));
        return InsertResult(it, it != this->end());
    }

    /// @brief Emplaces a new key-value pair if @p key does not exist.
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
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_entries + this->m_indices[existing]), false);
        }
        const Iterator it = this->appendNewEntryWithAliasingGuard(hash, key, std::forward<InValArgs>(valueArgs)...);
        return InsertResult(it, it != this->end());
    }

    /// @brief Move-key `tryEmplace`.
    template <typename... InValArgs>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    InsertResult tryEmplace(InKeyType&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_entries + this->m_indices[existing]), false);
        }
        const Iterator it =
            this->appendNewEntryWithAliasingGuard(hash, std::move(key), std::forward<InValArgs>(valueArgs)...);
        return InsertResult(it, it != this->end());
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
        const SizeType existing = this->findFirstIndexSlot(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_entries + this->m_indices[existing]), false);
        }
        const Iterator it = this->appendNewEntryWithAliasingGuard(hash, key, std::forward<InValArgs>(valueArgs)...);
        return InsertResult(it, it != this->end());
    }

    /// @brief Removes the entry matching @p key in O(1) via tail-swap compaction.
    bool erase(const InKeyType& key) noexcept
    {
        return eraseKeyImpl(key);
    }

    /// @brief Heterogeneous `erase` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool erase(const InQueryKey& key) noexcept
    {
        return eraseKeyImpl(key);
    }

    /// @brief Engine-style alias for `erase(key)`.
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
    void merge(CompactMap& source) noexcept
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 dstHash = this->hashKey(it.key());
            if (this->findFirstIndexSlot(it.key(), dstHash) == Base::kInvalidSlot)
            {
                const gp::UInt32 srcDenseIdx = static_cast<gp::UInt32>(it.m_slot - source.m_entries);
                const gp::UInt64 srcHash = source.hashKey(it.key());
                const SizeType srcIndexSlot = source.findIndexSlotByDenseIdx(srcHash, srcDenseIdx);
                const Iterator ins = this->appendNewEntryWithAliasingGuard(
                    dstHash, std::move(it.m_slot->mutableValue.first), std::move(it.m_slot->mutableValue.second)
                );
                if (ins == this->end())
                {
                    return;
                }
                GP_ASSERT(srcIndexSlot != Base::kInvalidSlot, "CompactMap::merge source index corrupted.");
                source.eraseAtIndexSlot(srcIndexSlot, srcDenseIdx);
                it = Iterator(source.m_entries + srcDenseIdx);
            }
            else
            {
                ++it;
            }
        }
    }

    /// @brief Exchanges contents with @p other.
    void swap(CompactMap& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent value equality comparison.
    [[nodiscard]] bool operator==(const CompactMap& other) const noexcept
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
            const MappedType* const otherVal = other.findPtrImpl(this->m_entries[i].mutableValue.first);
            if (otherVal == nullptr || !(*otherVal == this->m_entries[i].mutableValue.second))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Value inequality comparison.
    [[nodiscard]] bool operator!=(const CompactMap& other) const noexcept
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
    bool eraseKeyImpl(const InQueryKey& key) noexcept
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
    bool removeAndCopyValueImpl(const InQueryKey& key, MappedType& outValue) noexcept
    {
        const SizeType idxSlot = this->findFirstIndexSlot(key, this->hashKey(key));
        if (idxSlot == Base::kInvalidSlot)
        {
            return false;
        }
        const gp::UInt32 denseIdx = this->m_indices[idxSlot];
        outValue = std::move(this->m_entries[denseIdx].mutableValue.second);
        this->eraseAtIndexSlot(idxSlot, denseIdx);
        return true;
    }
};

/// @brief ADL-discoverable swap overload for `gp::CompactMap`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    CompactMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& lhs,
    CompactMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::CompactMap` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::CompactMap<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
