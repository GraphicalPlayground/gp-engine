// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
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
#include "templates/Pair.hpp"
#include <initializer_list>
#include <type_traits>
#include <utility>

namespace gp
{

/// @brief Handle-stable sparse hash map backed by a contiguous slot pool, `BitWord` occupancy mask, and zero-tombstone
///        bucket chaining (ADR-0062).
/// @details Modeled after Unreal Engine 5's `TMap` / `TSparseArray`. Erasing an entry unlinks it from its hash bucket
///          in O(1) without leaving tombstones or moving any other element, keeping `MapSlotId` handles valid across
///          insertions, rehashes, and erasures until explicit `compact()` or `compactStable()`.
/// @tparam InKeyType Map key type.
/// @tparam InValueType Mapped value type.
/// @tparam InHash Hasher functor.
/// @tparam InEqual Equality comparator.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
class SparseMap
    : public container::detail::SparseMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, false>
{
    using Base = container::detail::SparseMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, false>;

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
    using InsertResult = Pair<Iterator, bool>;
    using InsertIdResult = Pair<MapSlotId, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a sparse map from an initializer list (first value wins on duplicates).
    [[nodiscard]] SparseMap(
        const std::initializer_list<MutableValueType> init,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a sparse map from an initializer list using an explicit allocator.
    [[nodiscard]] SparseMap(const std::initializer_list<MutableValueType> init, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a sparse map from `[first, last)`.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>)
    [[nodiscard]] SparseMap(
        InInputIt first,
        InInputIt last,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Replaces contents with pairs from @p init.
    SparseMap& operator=(const std::initializer_list<MutableValueType> init) noexcept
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
    /// @brief Finds the stable `MapSlotId` for @p key, or `MapSlotId::invalid()` if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT MapSlotId findId(const InKeyType& key) const noexcept
    {
        return MapSlotId(this->findFirstSlot(key, this->hashKey(key)));
    }

    /// @brief Heterogeneous `findId` overload.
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
    )
    [[nodiscard]] GP_FORCEINLINE_HINT MapSlotId
        findIdByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMap::findIdByHash() hash mismatch.");
        return MapSlotId(this->findFirstSlot(key, precomputedHash));
    }

    /// @brief Precomputed-hash iterator lookup.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMap::findByHash() hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidMapSlotIndex ? makeIter(slotIdx) : this->end();
    }

    /// @brief Const precomputed-hash iterator lookup.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMap::findByHash() const hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidMapSlotIndex ? makeConstIter(slotIdx) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMap::findPtrByHash() hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidMapSlotIndex ? &this->m_slots[slotIdx].storage.mutableValue.second : nullptr;
    }

    /// @brief Const precomputed-hash pointer lookup.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::SparseMap::findPtrByHash() const hash mismatch.");
        const gp::UInt32 slotIdx = this->findFirstSlot(key, precomputedHash);
        return slotIdx != kInvalidMapSlotIndex ? &this->m_slots[slotIdx].storage.mutableValue.second : nullptr;
    }

    /// @brief Checks membership using a caller-precomputed 64-bit hash.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    [[nodiscard]] GP_FORCEINLINE_HINT bool
        containsByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        return findPtrByHash(precomputedHash, key) != nullptr;
    }

    /// @brief Finds the entry matching @p key.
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

    /// @brief Returns a pointer to the mapped value for @p key, or `nullptr`.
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

    /// @brief Returns a mutable reference to the mapped value for @p key; asserts existence.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InKeyType& key) noexcept
    {
        MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::SparseMap::at() key not found.");
        return *ptr;
    }

    /// @brief Const `at()`.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InKeyType& key) const noexcept
    {
        const MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::SparseMap::at() const key not found.");
        return *ptr;
    }

    /// @brief Heterogeneous `at()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InQueryKey& key) noexcept
    {
        MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::SparseMap::at() heterogeneous key not found.");
        return *ptr;
    }

    /// @brief Heterogeneous const `at()`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InQueryKey& key) const noexcept
    {
        const MappedType* const ptr = findPtrImpl(key);
        GP_ASSERT(ptr != nullptr, "gp::SparseMap::at() const heterogeneous key not found.");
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

    /// @brief Heterogeneous `findOrDefault`.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsCopyConstructible<MappedType>
    )
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType
        findOrDefault(const InQueryKey& key, const MappedType& fallback = MappedType()) const noexcept
    {
        const MappedType* const ptr = findPtrImpl(key);
        return ptr != nullptr ? *ptr : fallback;
    }

    /// @brief Checks whether @p key exists.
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

    /// @brief Counts entries matching @p key (`0` or `1`).
    [[nodiscard]] GP_FORCEINLINE_HINT SizeType count(const InKeyType& key) const noexcept
    {
        return contains(key) ? 1u : 0u;
    }

    /// @brief Heterogeneous `count` (`0` or `1`).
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
        GP_ASSERT(res.first != this->end(), "gp::SparseMap::operator[] allocation failed.");
        return res.first.value();
    }

    /// @brief Move-key `operator[]`.
    [[nodiscard]] MappedType& operator[](InKeyType&& key) noexcept
        requires gp::concepts::IsDefaultConstructible<InValueType>
    {
        const InsertResult res = tryEmplace(std::move(key));
        GP_ASSERT(res.first != this->end(), "gp::SparseMap::operator[] allocation failed.");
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
        GP_ASSERT(res.first != this->end(), "gp::SparseMap::operator[] heterogeneous allocation failed.");
        return res.first.value();
    }

    /// @brief Unreal-style `findOrAdd`.
    [[nodiscard]] MappedType& findOrAdd(const InKeyType& key) noexcept
        requires gp::concepts::IsDefaultConstructible<InValueType>
    {
        return (*this)[key];
    }

    /// @brief Unreal-style `findOrAdd` with explicit fallback value.
    template <typename InValArg>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArg&&>
    [[nodiscard]] MappedType& findOrAdd(const InKeyType& key, InValArg&& defaultValue) noexcept
    {
        const InsertResult res = tryEmplace(key, std::forward<InValArg>(defaultValue));
        GP_ASSERT(res.first != this->end(), "gp::SparseMap::findOrAdd() allocation failed.");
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
        gp::concepts::IsConstructibleWith<InValueType, InValArg&&>
    )
    [[nodiscard]] MappedType& findOrAdd(const InQueryKey& key, InValArg&& defaultValue) noexcept
    {
        const InsertResult res = tryEmplace(key, std::forward<InValArg>(defaultValue));
        GP_ASSERT(res.first != this->end(), "gp::SparseMap::findOrAdd() heterogeneous allocation failed.");
        return res.first.value();
    }

    /// @brief Inserts a pair if absent and returns `{ MapSlotId, inserted }`.
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg&&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    )
    InsertIdResult emplaceWithId(InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        if constexpr (gp::concepts::IsSameAs<std::remove_cvref_t<InKeyArg>, InKeyType> ||
                      container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InKeyArg>)
        {
            const gp::UInt64 hash = this->hashKey(key);
            const gp::UInt32 existing = this->findFirstSlot(key, hash);
            if (existing != kInvalidMapSlotIndex)
            {
                return InsertIdResult(MapSlotId(existing), false);
            }
            const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(
                hash, std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...
            );
            return InsertIdResult(MapSlotId(slotIdx), slotIdx != kInvalidMapSlotIndex);
        }
        else
        {
            InKeyType materializedKey(std::forward<InKeyArg>(key));
            return emplaceWithId(std::move(materializedKey), std::forward<InValArgs>(valueArgs)...);
        }
    }

    /// @brief Inserts a key-value pair if absent and returns `{ MapSlotId, inserted }`.
    template <typename InKeyArg, typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg&&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg&&>
    )
    InsertIdResult insertWithId(InKeyArg&& key, InValArg&& value) noexcept
    {
        return emplaceWithId(std::forward<InKeyArg>(key), std::forward<InValArg>(value));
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
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg&&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg&&>
    )
    InsertResult insert(InKeyArg&& key, InValArg&& value) noexcept
    {
        return tryEmplace(std::forward<InKeyArg>(key), std::forward<InValArg>(value));
    }

    /// @brief Inserts all pairs from @p init.
    void insert(const std::initializer_list<MutableValueType> init) noexcept
    {
        for (const MutableValueType& entry : init)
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

    /// @brief Inserts or assigns the mapped value for @p key.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg&&> &&
        container::detail::IsAssignableValue<InValueType, InValArg&&>
    )
    InsertResult insertOrAssign(const InKeyType& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            this->m_slots[existing].storage.mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(hash, key, std::forward<InValArg>(value));
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
    }

    /// @brief Move-key `insertOrAssign`.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg&&> &&
        container::detail::IsAssignableValue<InValueType, InValArg&&>
    )
    InsertResult insertOrAssign(InKeyType&& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            this->m_slots[existing].storage.mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx =
            this->insertNewSlotWithAliasingGuard(hash, std::move(key), std::forward<InValArg>(value));
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
    }

    /// @brief Heterogeneous `insertOrAssign`.
    template <typename InQueryKey, typename InValArg>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg&&> &&
        container::detail::IsAssignableValue<InValueType, InValArg&&>
    )
    InsertResult insertOrAssign(const InQueryKey& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            this->m_slots[existing].storage.mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx = this->insertNewSlotWithAliasingGuard(hash, key, std::forward<InValArg>(value));
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
    }

    /// @brief Emplaces a new key-value pair if absent.
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg&&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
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
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx =
            this->insertNewSlotWithAliasingGuard(hash, key, std::forward<InValArgs>(valueArgs)...);
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
    }

    /// @brief Move-key `tryEmplace`.
    template <typename... InValArgs>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    InsertResult tryEmplace(InKeyType&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx =
            this->insertNewSlotWithAliasingGuard(hash, std::move(key), std::forward<InValArgs>(valueArgs)...);
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
    }

    /// @brief Heterogeneous `tryEmplace`.
    template <typename InQueryKey, typename... InValArgs>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    )
    InsertResult tryEmplace(const InQueryKey& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 existing = this->findFirstSlot(key, hash);
        if (existing != kInvalidMapSlotIndex)
        {
            return InsertResult(makeIter(existing), false);
        }
        const gp::UInt32 slotIdx =
            this->insertNewSlotWithAliasingGuard(hash, key, std::forward<InValArgs>(valueArgs)...);
        return slotIdx != kInvalidMapSlotIndex ? InsertResult(makeIter(slotIdx), true)
                                               : InsertResult(this->end(), false);
    }

    /// @brief Removes the entry matching @p key in O(1) without moving other slots.
    bool erase(const InKeyType& key) noexcept
    {
        return eraseKeyImpl(key);
    }

    /// @brief Heterogeneous `erase`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool erase(const InQueryKey& key) noexcept
    {
        return eraseKeyImpl(key);
    }

    /// @brief Alias for `erase(key)`.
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
    void merge(SparseMap& source) noexcept
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 dstHash = this->hashKey(it.key());
            if (this->findFirstSlot(it.key(), dstHash) == kInvalidMapSlotIndex)
            {
                const gp::UInt32 srcIdx = it.id().index;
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
            else
            {
                ++it;
            }
        }
    }

    /// @brief Exchanges contents with @p other.
    void swap(SparseMap& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent value equality comparison.
    [[nodiscard]] bool operator==(const SparseMap& other) const noexcept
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
            const MappedType* const otherVal = other.findPtrImpl(it.key());
            if (otherVal == nullptr || !(*otherVal == it.value()))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Value inequality comparison.
    [[nodiscard]] bool operator!=(const SparseMap& other) const noexcept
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
    bool eraseKeyImpl(const InQueryKey& key) noexcept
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
    bool removeAndCopyValueImpl(const InQueryKey& key, MappedType& outValue) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const gp::UInt32 slotIdx = this->findFirstSlot(key, hash);
        if (slotIdx == kInvalidMapSlotIndex)
        {
            return false;
        }
        outValue = std::move(this->m_slots[slotIdx].storage.mutableValue.second);
        this->unlinkAndFreeSlot(slotIdx, hash);
        return true;
    }
};

/// @brief ADL-discoverable swap overload for `gp::SparseMap`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    SparseMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& lhs,
    SparseMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::SparseMap` into bitwise relocation for stateless allocators and relocatable functors.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::SparseMap<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<
          IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
