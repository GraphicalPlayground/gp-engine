// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/MapTraits.hpp"
#include "containers/details/SwissGroup.hpp"
#include "containers/details/SwissMapBase.hpp"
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
#include <new>   // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp
{

/// @brief Flat SIMD-probed open-addressed multi-map permitting duplicate keys (ADR-0062).
/// @details Shares the single-allocation SwissTable control-byte layout and SIMD probing engine of `gp::Map`.
///          Insertions always claim the first empty or deleted slot along the triangular probe sequence without
///          rejecting duplicates, while `count()`, `forEachKey()`, `findAll()`, and `eraseAll()` probe until a group
///          contains `kSwissCtrlEmpty`.
/// @tparam InKeyType Map key type (cannot be `const` or a reference).
/// @tparam InValueType Mapped value type (cannot be `const` or a reference).
/// @tparam InHash Hasher functor satisfying `gp::container::IsMapHasher<InHash, InKeyType>`.
/// @tparam InEqual Equality functor satisfying `gp::container::IsMapKeyEqual<InEqual, InKeyType>`.
/// @tparam InAllocator Engine allocator satisfying `gp::concepts::IsAllocator`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
class MultiMap : public container::detail::SwissMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, true>
{
    using Base = container::detail::SwissMapBase<InKeyType, InValueType, InHash, InEqual, InAllocator, true>;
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
    using typename Base::MappedType;
    using typename Base::MutableValueType;
    using typename Base::Pointer;
    using typename Base::Reference;
    using typename Base::SizeType;
    using typename Base::ValueType;
    using InsertUniqueResult = Pair<Iterator, bool>;

    using Base::Base;
    using Base::erase;

public:
    /// @brief Constructs a multi-map from an initializer list, preserving all duplicate keys.
    [[nodiscard]] MultiMap(
        const std::initializer_list<MutableValueType> init,
        const InHash& hash = InHash(),
        const InEqual& equal = InEqual()
    ) noexcept
        : Base(init.size(), hash, equal)
    {
        insert(init);
    }

    /// @brief Constructs a multi-map from an initializer list using an explicit allocator.
    [[nodiscard]] MultiMap(const std::initializer_list<MutableValueType> init, const InAllocator& allocator) noexcept
        requires gp::concepts::IsCopyConstructible<InAllocator>
        : Base(allocator)
    {
        if (init.size() > 0u)
        {
            (void)this->reserve(init.size());
            insert(init);
        }
    }

    /// @brief Constructs a multi-map from an iterator range `[first, last)`.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) [[nodiscard]] MultiMap(
        InInputIt first, InInputIt last, const InHash& hash = InHash(), const InEqual& equal = InEqual()
    ) noexcept
        : Base(0u, hash, equal)
    {
        insertRange(first, last);
    }

    /// @brief Replaces contents with all pairs from @p init.
    MultiMap& operator=(const std::initializer_list<MutableValueType> init) noexcept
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

    /// @brief Returns a pointer to the mapped value of the first entry matching @p key, or `nullptr`.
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

    /// @brief Checks whether at least one entry matches @p key.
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

    /// @brief Counts all entries whose key compares equal to @p key.
    [[nodiscard]] SizeType count(const InKeyType& key) const noexcept
    {
        return countImpl(key);
    }

    /// @brief Heterogeneous `count` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    [[nodiscard]] SizeType count(const InQueryKey& key) const noexcept
    {
        return countImpl(key);
    }

    /// @brief Precomputed-hash lookup returning the first matching entry.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT Iterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::MultiMap::findByHash() hash mismatch.");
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
    ) [[nodiscard]] GP_FORCEINLINE_HINT ConstIterator
        findByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::MultiMap::findByHash() const hash mismatch.");
        if (this->m_size == 0u)
        {
            return this->end();
        }
        const SizeType index = this->findFirstSlotIndex(key, precomputedHash);
        return index != Base::kInvalidSlot ? ConstIterator(this->m_ctrl + index, this->m_slots + index) : this->end();
    }

    /// @brief Precomputed-hash pointer lookup returning the first matching value, or `nullptr`.
    template <typename InQueryKey>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    ) [[nodiscard]] GP_FORCEINLINE_HINT MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::MultiMap::findPtrByHash() hash mismatch.");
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
    ) [[nodiscard]] GP_FORCEINLINE_HINT const MappedType*
        findPtrByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        GP_ASSERT(precomputedHash == this->hashKey(key), "gp::MultiMap::findPtrByHash() const hash mismatch.");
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
    ) [[nodiscard]] GP_FORCEINLINE_HINT bool
        containsByHash(const gp::UInt64 precomputedHash, const InQueryKey& key) const noexcept
    {
        return findPtrByHash(precomputedHash, key) != nullptr;
    }

    /// @brief Invokes @p callback for every mapped value associated with @p key.
    template <typename InQueryKey, typename InCallback>
    requires(
        gp::concepts::IsSameAs<std::remove_cvref_t<InQueryKey>, InKeyType> ||
        container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    )
    SizeType forEachKey(const InQueryKey& key, InCallback&& callback) noexcept
    {
        return forEachKeyImpl(key, std::forward<InCallback>(callback));
    }

    /// @brief Const `forEachKey` overload.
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
    /// @brief Inserts a new key-value pair (duplicates allowed).
    Iterator insert(const MutableValueType& entry) noexcept
    {
        return emplace(entry.first, entry.second);
    }

    /// @brief Move-inserts a new key-value pair.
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

    /// @brief Inserts all pairs from @p init (preserving duplicates).
    void insert(const std::initializer_list<MutableValueType> init) noexcept
    {
        for (const MutableValueType& entry: init)
        {
            (void)insert(entry);
        }
    }

    /// @brief Inserts all pair-like entries from `[first, last)`.
    template <typename InInputIt>
    void insertRange(InInputIt first, InInputIt last) noexcept
    {
        for (InInputIt it = first; it != last; ++it)
        {
            (void)emplace((*it).first, (*it).second);
        }
    }

    /// @brief Inserts `(key, value)` only if an identical `(key, value)` pair is not already present.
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
            const SizeType existing = findExactPairSlot(key, value, hash);
            if (existing != Base::kInvalidSlot)
            {
                return InsertUniqueResult(Iterator(this->m_ctrl + existing, this->m_slots + existing), false);
            }
            const Iterator inserted =
                this->emplaceSlotWithAliasingGuard(hash, std::forward<InKeyArg>(key), std::forward<InValArg>(value));
            return InsertUniqueResult(inserted, inserted != this->end());
        }
        else
        {
            InKeyType materializedKey(std::forward<InKeyArg>(key));
            return insertUnique(std::move(materializedKey), std::forward<InValArg>(value));
        }
    }

    /// @brief Constructs a new entry in-place (duplicates allowed).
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
            return this->emplaceSlotWithAliasingGuard(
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

    /// @brief Heterogeneous `eraseOne` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    bool eraseOne(const InQueryKey& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Engine-style alias for `eraseOne`.
    bool removeOne(const InKeyType& key) noexcept
    {
        return eraseOneImpl(key);
    }

    /// @brief Heterogeneous engine-style alias for `eraseOne`.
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
        const SizeType slot = findExactPairSlot(key, value, this->hashKey(key));
        if (slot == Base::kInvalidSlot)
        {
            return false;
        }
        this->eraseAtSlot(slot);
        return true;
    }

    /// @brief Engine-style alias for `eraseSingle`.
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

    /// @brief Removes all entries whose key compares equal to @p key.
    SizeType eraseAll(const InKeyType& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Heterogeneous `eraseAll` overload.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    SizeType eraseAll(const InQueryKey& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Engine-style alias for `eraseAll`.
    SizeType removeAll(const InKeyType& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Heterogeneous engine-style alias for `eraseAll`.
    template <typename InQueryKey>
    requires container::IsHeterogeneousMapLookup<InHash, InEqual, InKeyType, InQueryKey>
    SizeType removeAll(const InQueryKey& key) noexcept
    {
        return eraseAllImpl(key);
    }

    /// @brief Moves all entries from @p source into `*this` (leaving @p source empty).
    void merge(MultiMap& source) noexcept
    {
        if (this == &source || source.isEmpty())
        {
            return;
        }
        for (Iterator it = source.begin(); it != source.end();)
        {
            const gp::UInt64 hash = this->hashKey(it.key());
            const SizeType target = this->prepareInsertSlot(hash);
            if (target == Base::kInvalidSlot)
            {
                return;
            }
            ::new (static_cast<void*>(&this->m_slots[target].mutableValue))
                MutableValueType(std::move(it.m_slot->mutableValue.first), std::move(it.m_slot->mutableValue.second));
            this->commitInsertSlot(target, hash);
            it = source.erase(it);
        }
    }

    /// @brief Exchanges contents with @p other.
    void swap(MultiMap& other) noexcept
    {
        this->swapBase(other);
    }

    /// @brief Order-independent multiset value equality comparison.
    [[nodiscard]] bool operator==(const MultiMap& other) const noexcept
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
            if (countExactPair(it.key(), it.value()) != other.countExactPair(it.key(), it.value()))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Order-independent value inequality comparison.
    [[nodiscard]] bool operator!=(const MultiMap& other) const noexcept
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
    [[nodiscard]] SizeType
        findExactPairSlot(const InQueryKey& key, const InValueType& value, const gp::UInt64 hash) const noexcept
    {
        if (this->m_size == 0u)
        {
            return Base::kInvalidSlot;
        }
        const CtrlType h2 = container::detail::swissH2(hash);
        SizeType offset = this->saltedH1(hash) & this->m_capacity;
        SizeType step = 0u;
        while (true)
        {
            const GroupType group(this->m_ctrl + offset);
            typename GroupType::BitMaskType matches = group.match(h2);
            while (matches)
            {
                const gp::UInt32 lane = matches.popLowestBit();
                const SizeType candidate = (offset + lane) & this->m_capacity;
                if (this->m_equal(this->m_slots[candidate].mutableValue.first, key) &&
                    (this->m_slots[candidate].mutableValue.second == value))
                {
                    return candidate;
                }
            }
            if (group.matchEmpty())
            {
                return Base::kInvalidSlot;
            }
            step += Base::kGroupWidth;
            offset = (offset + step) & this->m_capacity;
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
                if (this->m_equal(this->m_slots[candidate].mutableValue.first, key) &&
                    (this->m_slots[candidate].mutableValue.second == value))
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
                if (this->m_equal(this->m_slots[candidate].mutableValue.first, key))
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
    SizeType forEachKeyImpl(const InQueryKey& key, InCallback&& callback) noexcept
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
                if (this->m_equal(this->m_slots[candidate].mutableValue.first, key))
                {
                    callback(this->m_slots[candidate].mutableValue.second);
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
                if (this->m_equal(this->m_slots[candidate].mutableValue.first, key))
                {
                    callback(this->m_slots[candidate].mutableValue.second);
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
    SizeType eraseAllImpl(const InQueryKey& key) noexcept
    {
        if (this->m_size == 0u)
        {
            return 0u;
        }
        const gp::UInt64 hash = this->hashKey(key);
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
                if (this->m_equal(this->m_slots[candidate].mutableValue.first, key))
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

/// @brief ADL-discoverable swap overload for `gp::MultiMap`.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
void swap(
    MultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& lhs,
    MultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>& rhs
) noexcept
{
    lhs.swap(rhs);
}

namespace concepts
{

/// @brief Opts `gp::MultiMap` into bitwise relocation when its allocator is stateless and functors are relocatable.
template <typename InKeyType, typename InValueType, typename InHash, typename InEqual, typename InAllocator>
struct IsRelocatableTrait<gp::MultiMap<InKeyType, InValueType, InHash, InEqual, InAllocator>>
    : std::bool_constant<IsStatelessAllocator<InAllocator> && IsRelocatable<InHash> && IsRelocatable<InEqual>>
{};

}   // namespace concepts

}   // namespace gp
