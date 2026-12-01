// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissMapBase.hpp"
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
#include <new>
#include <type_traits>
#include <utility>

namespace gp
{

/// @brief Flat SIMD-probed open-addressed hash map modeled after Google Abseil SwissTable (ADR-0062).
/// @details Allocates a single contiguous block through `InAllocator` containing a 16-byte-aligned control-byte array
///          (`ctrl[0 .. capacity-1]`, sentinel, and mirrored tail) immediately followed by flat key-value slots.
///          Matches 16 tags per SIMD instruction on x86-64 SSE2 (8 on ARM64 NEON / portable SWAR) and maintains up to
///          an 87.5% (`7/8`) load factor with triangular group probing and zero-allocation tombstone reclamation.
/// @tparam InKeyType Map key type (cannot be `const` or a reference).
/// @tparam InValueType Mapped value type (cannot be `const` or a reference).
/// @tparam InHash Hasher functor satisfying `gp::container::IsMapHasher<InHash, InKeyType>`.
/// @tparam InEqual Equality functor satisfying `gp::container::IsMapKeyEqual<InEqual, InKeyType>`.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
class Map : public container::detail::SwissMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, false>
{
    using Base = container::detail::SwissMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, false>;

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
    using typename Base::ValueType;
    using InsertResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a map populated from an initializer list (first value wins on duplicate keys).
    [[nodiscard]] Map(
        const std::initializer_list<MutableValueType> init,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a map from an initializer list using an explicit allocator.
    [[nodiscard]] Map(const std::initializer_list<MutableValueType> init, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a map from an iterator range `[first, last)` yielding pair-like elements.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>)
    [[nodiscard]] Map(
        InInputIt first,
        InInputIt last,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Replaces contents with entries from @p init.
    Map& operator=(const std::initializer_list<MutableValueType> init) noexcept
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

    /// @brief Heterogeneous zero-allocation lookup for transparent hashers/comparators.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator find(const InQueryKey& key) noexcept
    {
        return findImpl(key);
    }

    /// @brief Heterogeneous zero-allocation const lookup.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator find(const InQueryKey& key) const noexcept
    {
        return findImpl(key);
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

    /// @brief Heterogeneous zero-allocation `findPtr` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtr(const InQueryKey& key) noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Heterogeneous zero-allocation const `findPtr` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtr(const InQueryKey& key) const noexcept
    {
        return findPtrImpl(key);
    }

    /// @brief Returns a reference to the mapped value for @p key; asserts that @p key exists.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InKeyType& key) noexcept
    {
        MappedType* const valuePtr = findPtrImpl(key);
        GP_ASSERT(valuePtr != nullptr, "gp::Map::at() key not found.");
        return *valuePtr;
    }

    /// @brief Const `at()` overload.
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InKeyType& key) const noexcept
    {
        const MappedType* const valuePtr = findPtrImpl(key);
        GP_ASSERT(valuePtr != nullptr, "gp::Map::at() const key not found.");
        return *valuePtr;
    }

    /// @brief Heterogeneous `at()` lookup; asserts that @p key exists.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType& at(const InQueryKey& key) noexcept
    {
        MappedType* const valuePtr = findPtrImpl(key);
        GP_ASSERT(valuePtr != nullptr, "gp::Map::at() heterogeneous key not found.");
        return *valuePtr;
    }

    /// @brief Heterogeneous const `at()` lookup.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType& at(const InQueryKey& key) const noexcept
    {
        const MappedType* const valuePtr = findPtrImpl(key);
        GP_ASSERT(valuePtr != nullptr, "gp::Map::at() const heterogeneous key not found.");
        return *valuePtr;
    }

    /// @brief Returns a copy of the mapped value for @p key, or @p fallback if absent.
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType
        findOrDefault(const InKeyType& key, const MappedType& fallback = MappedType()) const noexcept
        requires gp::concepts::IsCopyConstructible<MappedType>
    {
        const MappedType* const valuePtr = findPtrImpl(key);
        return valuePtr != nullptr ? *valuePtr : fallback;
    }

    /// @brief Heterogeneous `findOrDefault` overload.
    template <typename InQueryKey>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsCopyConstructible<MappedType>
    )
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType
        findOrDefault(const InQueryKey& key, const MappedType& fallback = MappedType()) const noexcept
    {
        const MappedType* const valuePtr = findPtrImpl(key);
        return valuePtr != nullptr ? *valuePtr : fallback;
    }

    /// @brief Checks whether @p key exists in the map.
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

    /// @brief Counts entries matching @p key (`0` or `1`).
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

    /// @brief Looks up @p key using a caller-precomputed 64-bit @p precomputedHash.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(
            precomputedHash == this->hashKey(key),
            "gp::Map::findByHash() precomputedHash does not match getHash()(key)."
        );
        if (this->m_size == 0u)
        {
            return this->end();
        }
        const SizeType index = this->findFirstSlotIndex(key, precomputedHash);
        return index != Base::kInvalidSlot ? Iterator(this->m_ctrl + index, this->m_slots + index) : this->end();
    }

    /// @brief Const precomputed-hash lookup.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(
            precomputedHash == this->hashKey(key),
            "gp::Map::findByHash() const precomputedHash does not match getHash()(key)."
        );
        if (this->m_size == 0u)
        {
            return this->end();
        }
        const SizeType index = this->findFirstSlotIndex(key, precomputedHash);
        return index != Base::kInvalidSlot ? ConstIterator(this->m_ctrl + index, this->m_slots + index) : this->end();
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
        GP_ASSERT(
            precomputedHash == this->hashKey(key),
            "gp::Map::findPtrByHash() precomputedHash does not match getHash()(key)."
        );
        if (this->m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = this->findFirstSlotIndex(key, precomputedHash);
        return index != Base::kInvalidSlot ? &this->m_slots[index].mutableValue.second : nullptr;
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
        GP_ASSERT(
            precomputedHash == this->hashKey(key),
            "gp::Map::findPtrByHash() const precomputedHash does not match getHash()(key)."
        );
        if (this->m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = this->findFirstSlotIndex(key, precomputedHash);
        return index != Base::kInvalidSlot ? &this->m_slots[index].mutableValue.second : nullptr;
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

public:
    /// @brief Accesses or default-inserts the mapped value for @p key.
    [[nodiscard]] MappedType& operator[](const InKeyType& key) noexcept
        requires gp::concepts::IsDefaultConstructible<InValueType>
    {
        const InsertResult result = tryEmplace(key);
        GP_ASSERT(result.first != this->end(), "gp::Map::operator[] failed to allocate storage.");
        return result.first.value();
    }

    /// @brief Move-key `operator[]`.
    [[nodiscard]] MappedType& operator[](InKeyType&& key) noexcept
        requires gp::concepts::IsDefaultConstructible<InValueType>
    {
        const InsertResult result = tryEmplace(std::move(key));
        GP_ASSERT(result.first != this->end(), "gp::Map::operator[] failed to allocate storage.");
        return result.first.value();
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
        const InsertResult result = tryEmplace(key);
        GP_ASSERT(result.first != this->end(), "gp::Map::operator[] heterogeneous failed to allocate storage.");
        return result.first.value();
    }

    /// @brief Finds an existing mapped value for @p key or inserts a default-constructed value.
    [[nodiscard]] MappedType& findOrAdd(const InKeyType& key) noexcept
        requires gp::concepts::IsDefaultConstructible<InValueType>
    {
        return (*this)[key];
    }

    /// @brief Finds an existing mapped value for @p key or inserts @p defaultValue if absent.
    template <typename InValArg>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArg&&>
    [[nodiscard]] MappedType& findOrAdd(const InKeyType& key, InValArg&& defaultValue) noexcept
    {
        const InsertResult result = tryEmplace(key, std::forward<InValArg>(defaultValue));
        GP_ASSERT(result.first != this->end(), "gp::Map::findOrAdd() failed to allocate storage.");
        return result.first.value();
    }

    /// @brief Heterogeneous `findOrAdd` overload.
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

    /// @brief Heterogeneous `findOrAdd` overload with explicit fallback value.
    template <typename InQueryKey, typename InValArg>
    requires(
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey> &&
        gp::concepts::IsConstructibleWith<InKeyType, const InQueryKey&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg&&>
    )
    [[nodiscard]] MappedType& findOrAdd(const InQueryKey& key, InValArg&& defaultValue) noexcept
    {
        const InsertResult result = tryEmplace(key, std::forward<InValArg>(defaultValue));
        GP_ASSERT(result.first != this->end(), "gp::Map::findOrAdd() heterogeneous failed to allocate storage.");
        return result.first.value();
    }

    /// @brief Inserts a key-value pair if the key is not already present.
    InsertResult insert(const MutableValueType& entry) noexcept
    {
        return tryEmplace(entry.first, entry.second);
    }

    /// @brief Move-inserts a key-value pair if the key is not already present.
    InsertResult insert(MutableValueType&& entry) noexcept
    {
        return tryEmplace(std::move(entry.first), std::move(entry.second));
    }

    /// @brief Inserts a key and mapped value if the key is not already present.
    template <typename InKeyArg, typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg&&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArg&&>
    )
    InsertResult insert(InKeyArg&& key, InValArg&& value) noexcept
    {
        return tryEmplace(std::forward<InKeyArg>(key), std::forward<InValArg>(value));
    }

    /// @brief Inserts all entries from an initializer list.
    void insert(const std::initializer_list<MutableValueType> init) noexcept
    {
        for (const MutableValueType& entry : init)
        {
            (void)insert(entry);
        }
    }

    /// @brief Inserts all pair-like entries from iterator range `[first, last)`.
    template <typename InInputIt>
    void insertRange(InInputIt first, InInputIt last) noexcept
    {
        for (InInputIt it = first; it != last; ++it)
        {
            (void)tryEmplace((*it).first, (*it).second);
        }
    }

    /// @brief Inserts a new entry if @p key is absent, or assigns @p value to the existing entry.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg&&> &&
        container::detail::IsAssignableValue<InValueType, InValArg&&>
    )
    InsertResult insertOrAssign(const InKeyType& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstSlotIndex(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            this->m_slots[existing].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
        }
        const Iterator inserted = this->emplaceSlotWithAliasingGuard(hash, key, std::forward<InValArg>(value));
        return InsertResult(inserted, inserted != this->end());
    }

    /// @brief Move-key overload of `insertOrAssign`.
    template <typename InValArg>
    requires(
        gp::concepts::IsConstructibleWith<InValueType, InValArg&&> &&
        container::detail::IsAssignableValue<InValueType, InValArg&&>
    )
    InsertResult insertOrAssign(InKeyType&& key, InValArg&& value) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstSlotIndex(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            this->m_slots[existing].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
        }
        const Iterator inserted =
            this->emplaceSlotWithAliasingGuard(hash, std::move(key), std::forward<InValArg>(value));
        return InsertResult(inserted, inserted != this->end());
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
        const SizeType existing = this->findFirstSlotIndex(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            this->m_slots[existing].mutableValue.second = std::forward<InValArg>(value);
            return InsertResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
        }
        const Iterator inserted = this->emplaceSlotWithAliasingGuard(hash, key, std::forward<InValArg>(value));
        return InsertResult(inserted, inserted != this->end());
    }

    /// @brief Emplaces a key-value pair if @p key does not already exist.
    template <typename InKeyArg, typename... InValArgs>
    requires(
        gp::concepts::IsConstructibleWith<InKeyType, InKeyArg&&> &&
        gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    )
    InsertResult emplace(InKeyArg&& key, InValArgs&&... valueArgs) noexcept
    {
        return tryEmplace(std::forward<InKeyArg>(key), std::forward<InValArgs>(valueArgs)...);
    }

    /// @brief Inserts a key-value entry in-place only if @p key is absent.
    template <typename... InValArgs>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    InsertResult tryEmplace(const InKeyType& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstSlotIndex(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
        }
        const Iterator inserted = this->emplaceSlotWithAliasingGuard(hash, key, std::forward<InValArgs>(valueArgs)...);
        return InsertResult(inserted, inserted != this->end());
    }

    /// @brief Move-key overload of `tryEmplace`.
    template <typename... InValArgs>
    requires gp::concepts::IsConstructibleWith<InValueType, InValArgs&&...>
    InsertResult tryEmplace(InKeyType&& key, InValArgs&&... valueArgs) noexcept
    {
        const gp::UInt64 hash = this->hashKey(key);
        const SizeType existing = this->findFirstSlotIndex(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
        }
        const Iterator inserted =
            this->emplaceSlotWithAliasingGuard(hash, std::move(key), std::forward<InValArgs>(valueArgs)...);
        return InsertResult(inserted, inserted != this->end());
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
        const SizeType existing = this->findFirstSlotIndex(key, hash);
        if (existing != Base::kInvalidSlot)
        {
            return InsertResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
        }
        const Iterator inserted = this->emplaceSlotWithAliasingGuard(hash, key, std::forward<InValArgs>(valueArgs)...);
        return InsertResult(inserted, inserted != this->end());
    }

    /// @brief Removes the entry matching @p key if present.
    bool erase(const InKeyType& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Heterogeneous `erase` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool erase(const InQueryKey& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Engine-style alias for `erase(key)`.
    bool remove(const InKeyType& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Heterogeneous alias for `erase(key)`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool remove(const InQueryKey& key) noexcept
    {
        return eraseImpl(key);
    }

    /// @brief Moves the mapped value for @p key into @p outValue and removes the entry if present.
    bool removeAndCopyValue(const InKeyType& key, MappedType& outValue) noexcept
    {
        return removeAndCopyValueImpl(key, outValue);
    }

    /// @brief Heterogeneous `removeAndCopyValue` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool removeAndCopyValue(const InQueryKey& key, MappedType& outValue) noexcept
    {
        return removeAndCopyValueImpl(key, outValue);
    }

    /// @brief Transfers non-conflicting entries from @p source into `*this`.
    void merge(Map& source) noexcept
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 hash = this->hashKey(it.key());
            if (this->findFirstSlotIndex(it.key(), hash) == Base::kInvalidSlot)
            {
                const SizeType target = this->prepareInsertSlot(hash);
                if (target == Base::kInvalidSlot)
                {
                    return;
                }
                ::new (static_cast<void*>(&this->m_slots[target].mutableValue)) MutableValueType(
                    std::move(it.m_slot->mutableValue.first), std::move(it.m_slot->mutableValue.second)
                );
                this->commitInsertSlot(target, hash);
                it = source.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    /// @brief Exchanges contents with @p other.
    void swap(Map& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent value equality comparison.
    [[nodiscard]] bool operator==(const Map& other) const noexcept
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

    /// @brief Order-independent value inequality comparison.
    [[nodiscard]] bool operator!=(const Map& other) const noexcept
        requires gp::concepts::IsEqualityComparable<InValueType>
    {
        return !(*this == other);
    }

private:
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
    [[nodiscard]] GP_FORCEINLINE_HINT MappedType* findPtrImpl(const InQueryKey& key) noexcept
    {
        if (this->m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = this->findFirstSlotIndex(key, this->hashKey(key));
        return index != Base::kInvalidSlot ? &this->m_slots[index].mutableValue.second : nullptr;
    }

    template <typename InQueryKey>
    [[nodiscard]] GP_FORCEINLINE_HINT const MappedType* findPtrImpl(const InQueryKey& key) const noexcept
    {
        if (this->m_size == 0u)
        {
            return nullptr;
        }
        const SizeType index = this->findFirstSlotIndex(key, this->hashKey(key));
        return index != Base::kInvalidSlot ? &this->m_slots[index].mutableValue.second : nullptr;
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
    bool removeAndCopyValueImpl(const InQueryKey& key, MappedType& outValue) noexcept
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
        outValue = std::move(this->m_slots[index].mutableValue.second);
        this->eraseAtSlot(index);
        return true;
    }
};

/// @brief ADL-discoverable swap overload for `gp::Map`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    Map<InKeyType, InValueType, InHash, InEqual, InAllocator>& lhs,
    Map<InKeyType, InValueType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::Map` into bitwise relocation when its allocator is stateless and functors are relocatable.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::Map<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<
          IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
