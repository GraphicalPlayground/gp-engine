// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/sets/Set.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/FixedString.hpp"
#include "containers/strings/Name.hpp"
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::tests
{

namespace
{

/// @brief Tracks constructor, copy, move, and destructor counts for verifying RAII invariants.
struct SetLifecycleTracker
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_copyCount{ 0 };
    static inline gp::Int32 s_moveCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void resetCounts() noexcept
    {
        s_constructCount = 0;
        s_copyCount = 0;
        s_moveCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 id{ 0 };

    SetLifecycleTracker() noexcept
        : id(0)
    {
        ++s_constructCount;
    }

    explicit SetLifecycleTracker(const gp::Int32 inId) noexcept
        : id(inId)
    {
        ++s_constructCount;
    }

    SetLifecycleTracker(const SetLifecycleTracker& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
        ++s_copyCount;
    }

    SetLifecycleTracker(SetLifecycleTracker&& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
        ++s_moveCount;
        other.id = -1;
    }

    SetLifecycleTracker& operator=(const SetLifecycleTracker& other) noexcept
    {
        id = other.id;
        ++s_copyCount;
        return *this;
    }

    SetLifecycleTracker& operator=(SetLifecycleTracker&& other) noexcept
    {
        id = other.id;
        other.id = -1;
        ++s_moveCount;
        return *this;
    }

    ~SetLifecycleTracker() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const SetLifecycleTracker& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

/// @brief Move-only, non-copyable, non-assignable key type to stress slot relocation and in-place rehash swaps.
struct SetMoveOnlyKey
{
    static inline gp::Int32 s_liveCount{ 0 };

    gp::Int32 value{ 0 };

    explicit SetMoveOnlyKey(const gp::Int32 inValue) noexcept
        : value(inValue)
    {
        ++s_liveCount;
    }

    SetMoveOnlyKey(const SetMoveOnlyKey&) = delete;
    SetMoveOnlyKey& operator=(const SetMoveOnlyKey&) = delete;
    SetMoveOnlyKey& operator=(SetMoveOnlyKey&&) = delete;

    SetMoveOnlyKey(SetMoveOnlyKey&& other) noexcept
        : value(other.value)
    {
        other.value = -999;
        ++s_liveCount;
    }

    ~SetMoveOnlyKey() noexcept
    {
        --s_liveCount;
    }

    [[nodiscard]] bool operator==(const SetMoveOnlyKey& other) const noexcept
    {
        return value == other.value;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(value);
    }
};

/// @brief Keyed record whose equality/hash compare only `id`, allowing `insertOrReplace` payload updates.
struct IdMetadataRecord
{
    gp::Int32 id{ 0 };
    gp::Int32 revision{ 0 };

    IdMetadataRecord() noexcept = default;

    IdMetadataRecord(const gp::Int32 inId, const gp::Int32 inRevision) noexcept
        : id(inId)
        , revision(inRevision)
    {}

    [[nodiscard]] bool operator==(const IdMetadataRecord& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

/// @brief Pathological constant hasher forcing every element into the same H1 bucket and H2 tag.
struct SetConstantCollisionHash
{
    gp::UInt64 digest{ 0x0F1E2D3C4B5A6978ULL };

    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return digest;
    }
};

/// @brief Stateful custom hasher with configurable seed and modulus matching `ModuloIntEqual`.
struct SeededIntHash
{
    gp::UInt64 seed{ 0ULL };
    gp::Int32 modulus{ 1000 };

    [[nodiscard]] gp::UInt64 operator()(const gp::Int32 key) const noexcept
    {
        return gp::hashing::hashOf(static_cast<gp::UInt64>(key % modulus) ^ seed);
    }
};

/// @brief Stateful custom equality comparator comparing keys modulo a runtime modulus.
struct ModuloIntEqual
{
    gp::Int32 modulus{ 1000 };

    [[nodiscard]] bool operator()(const gp::Int32 lhs, const gp::Int32 rhs) const noexcept
    {
        return (lhs % modulus) == (rhs % modulus);
    }
};

/// @brief Over-aligned 64-byte key to verify single-allocation slot alignment guarantees.
struct alignas(64) CacheLineAlignedKey
{
    gp::UInt64 id{ 0u };
    gp::UInt64 tag{ 0u };

    [[nodiscard]] bool operator==(const CacheLineAlignedKey& other) const noexcept
    {
        return id == other.id && tag == other.tag;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id ^ (tag * 0x9E3779B97F4A7C15ULL));
    }
};

static_assert(
    sizeof(gp::container::detail::SwissSetSlot<gp::UInt32>) == sizeof(gp::UInt32),
    "SwissSetSlot<UInt32> must have zero padding overhead."
);
static_assert(
    sizeof(gp::container::detail::SwissSetSlot<gp::UInt64>) == sizeof(gp::UInt64),
    "SwissSetSlot<UInt64> must have zero padding overhead."
);
static_assert(
    gp::concepts::IsRelocatable<gp::Set<gp::Int32>>,
    "gp::Set with stateless allocator and functors must be relocatable."
);
static_assert(
    !gp::concepts::IsRelocatable<gp::FixedSet<gp::Int32, 256u>>, "gp::FixedSet must not be trivially relocatable."
);
static_assert(!gp::SetSlotId::invalid().isValid(), "Invalid SetSlotId must report isValid() == false.");
static_assert(gp::SetSlotId(7u).isValid() && gp::SetSlotId(7u).index == 7u, "Valid SetSlotId must preserve index.");

}   // namespace

TEST(SetTest, DefaultConstruction_ZeroAllocationAndEmptyState)
{
    gp::Set<gp::Int32> set;

    EXPECT_TRUE(set.isEmpty());
    EXPECT_EQ(set.size(), 0u);
    EXPECT_EQ(set.capacity(), 0u);
    EXPECT_EQ(set.bucketCount(), 0u);
    EXPECT_EQ(set.maxElementsBeforeRehash(), 0u);
    EXPECT_EQ(set.growthLeft(), 0u);
    EXPECT_EQ(set.getAllocatedSize(), 0u);
    EXPECT_GT(set.maxSize(), 0u);
    EXPECT_FLOAT_EQ(set.loadFactor(), 0.0f);
    EXPECT_FLOAT_EQ(set.maxLoadFactor(), 0.875f);

    EXPECT_EQ(set.begin(), set.end());
    EXPECT_EQ(set.cbegin(), set.cend());
    EXPECT_EQ(set.find(42), set.end());
    EXPECT_EQ(set.findPtr(42), nullptr);
    EXPECT_FALSE(set.contains(42));
    EXPECT_EQ(set.count(42), 0u);
    EXPECT_FALSE(set.erase(42));
    EXPECT_FALSE(set.remove(42));

    gp::Int32 extracted = -1;
    EXPECT_FALSE(set.removeAndCopyValue(42, extracted));
    EXPECT_EQ(extracted, -1);
}

TEST(SetTest, Constructors_ReservedInitializerListRangeAndAssignment)
{
    gp::Set<gp::Int32> reserved(50u);
    EXPECT_TRUE(reserved.isEmpty());
    EXPECT_GE(reserved.maxElementsBeforeRehash(), 50u);
    EXPECT_GT(reserved.getAllocatedSize(), 0u);

    gp::Set<gp::Int32> fromInit{ 10, 20, 30, 20, 10 };
    EXPECT_EQ(fromInit.size(), 3u);
    EXPECT_TRUE(fromInit.contains(10));
    EXPECT_TRUE(fromInit.contains(20));
    EXPECT_TRUE(fromInit.contains(30));

    gp::Vector<gp::Int32> source;
    source.pushBack(1);
    source.pushBack(2);
    source.pushBack(3);
    source.pushBack(2);

    gp::Set<gp::Int32> fromRange(source.begin(), source.end());
    EXPECT_EQ(fromRange.size(), 3u);
    EXPECT_TRUE(fromRange.contains(1));
    EXPECT_TRUE(fromRange.contains(2));
    EXPECT_TRUE(fromRange.contains(3));

    fromRange = { 100, 200, 100 };
    EXPECT_EQ(fromRange.size(), 2u);
    EXPECT_FALSE(fromRange.contains(1));
    EXPECT_TRUE(fromRange.contains(100));
    EXPECT_TRUE(fromRange.contains(200));

    gp::memory::HeapAllocator heapAlloc;
    gp::Set<gp::Int32> fromAllocInit({ 7, 8, 9 }, heapAlloc);
    EXPECT_EQ(fromAllocInit.size(), 3u);
    EXPECT_TRUE(fromAllocInit.contains(8));
}

TEST(SetTest, InsertEmplaceAndFindOrAdd_RejectsDuplicatesAndSupportsMultiArgEmplace)
{
    gp::Set<IdMetadataRecord> set;

    const gp::Set<IdMetadataRecord>::InsertResult first = set.insert(IdMetadataRecord(1, 10));
    ASSERT_TRUE(first.second);
    ASSERT_NE(first.first, set.end());
    EXPECT_EQ(first.first->id, 1);
    EXPECT_EQ(first.first->revision, 10);

    const IdMetadataRecord dupLvalue(1, 99);
    const gp::Set<IdMetadataRecord>::InsertResult duplicate = set.insert(dupLvalue);
    EXPECT_FALSE(duplicate.second);
    EXPECT_EQ(duplicate.first, first.first);
    EXPECT_EQ(duplicate.first->revision, 10);

    const gp::Set<IdMetadataRecord>::InsertResult emplaced = set.emplace(2, 20);
    ASSERT_TRUE(emplaced.second);
    EXPECT_EQ(emplaced.first->id, 2);
    EXPECT_EQ(emplaced.first->revision, 20);

    const gp::Set<IdMetadataRecord>::InsertResult dupEmplace = set.emplace(2, 55);
    EXPECT_FALSE(dupEmplace.second);
    EXPECT_EQ(dupEmplace.first->revision, 20);

    const IdMetadataRecord& existing = set.findOrAdd(IdMetadataRecord(2, 77));
    EXPECT_EQ(existing.revision, 20);

    const IdMetadataRecord& added = set.findOrAdd(IdMetadataRecord(3, 30));
    EXPECT_EQ(added.id, 3);
    EXPECT_EQ(added.revision, 30);
    EXPECT_EQ(set.size(), 3u);
}

TEST(SetTest, InsertOrReplace_UpdatesExistingEquivalentEntry)
{
    gp::Set<IdMetadataRecord> set;

    const gp::Set<IdMetadataRecord>::InsertResult inserted = set.insertOrReplace(IdMetadataRecord(42, 1));
    EXPECT_TRUE(inserted.second);
    ASSERT_NE(inserted.first, set.end());
    EXPECT_EQ(inserted.first->revision, 1);

    const IdMetadataRecord updatedLvalue(42, 2);
    const gp::Set<IdMetadataRecord>::InsertResult replaced = set.insertOrReplace(updatedLvalue);
    EXPECT_FALSE(replaced.second);
    ASSERT_NE(replaced.first, set.end());
    EXPECT_EQ(replaced.first->revision, 2);
    EXPECT_EQ(set.size(), 1u);

    // Self-aliasing replacement with an existing slot reference
    const IdMetadataRecord& selfRef = *set.find(42 ? IdMetadataRecord(42, 0) : IdMetadataRecord(0, 0));
    const gp::Set<IdMetadataRecord>::InsertResult selfReplaced = set.insertOrReplace(selfRef);
    EXPECT_FALSE(selfReplaced.second);
    EXPECT_EQ(selfReplaced.first->revision, 2);
}

TEST(SetTest, LookupAndPrecomputedHash_AllOverloadsAndIteratorAccessors)
{
    gp::Set<gp::Int32> set{ 10, 20, 30 };
    const gp::Set<gp::Int32>& constSet = set;

    const gp::UInt64 hash20 = set.getHash()(20);
    const gp::UInt64 hash99 = set.getHash()(99);

    const gp::Set<gp::Int32>::Iterator it = set.find(20);
    ASSERT_NE(it, set.end());
    EXPECT_EQ(*it, 20);
    EXPECT_EQ(it.key(), 20);
    EXPECT_EQ(it.value(), 20);

    const gp::Set<gp::Int32>::ConstIterator cit = constSet.find(20);
    ASSERT_NE(cit, constSet.end());
    EXPECT_EQ(*cit, 20);

    const gp::Int32* const ptr = set.findPtr(20);
    ASSERT_NE(ptr, nullptr);
    EXPECT_EQ(*ptr, 20);
    EXPECT_EQ(set.findPtr(99), nullptr);

    EXPECT_EQ(set.count(20), 1u);
    EXPECT_EQ(set.count(99), 0u);

    EXPECT_EQ(set.findByHash(hash20, 20), it);
    EXPECT_EQ(constSet.findByHash(hash20, 20), cit);
    EXPECT_EQ(set.findByHash(hash99, 99), set.end());

    ASSERT_NE(set.findPtrByHash(hash20, 20), nullptr);
    EXPECT_EQ(*set.findPtrByHash(hash20, 20), 20);
    EXPECT_EQ(set.findPtrByHash(hash99, 99), nullptr);

    EXPECT_TRUE(set.containsByHash(hash20, 20));
    EXPECT_FALSE(set.containsByHash(hash99, 99));

    gp::Int32 sum = 0;
    gp::USize visited = 0u;
    for (gp::Set<gp::Int32>::Iterator walk = set.begin(); walk != set.end();)
    {
        const gp::Set<gp::Int32>::Iterator prev = walk++;
        sum += *prev;
        ++visited;
    }
    EXPECT_EQ(visited, 3u);
    EXPECT_EQ(sum, 60);
}

TEST(SetTest, HeterogeneousLookup_StringKeysWithViewsFixedStringsAndCStrings)
{
    gp::Set<gp::String> set;
    (void)set.insert(gp::String("shader_pbr"));
    (void)set.insert(gp::StringView("mesh_character"));
    (void)set.insert("texture_albedo");

    EXPECT_EQ(set.size(), 3u);

    const gp::StringView view("shader_pbr");
    const gp::FixedString<32> fixed("mesh_character");

    EXPECT_TRUE(set.contains(view));
    EXPECT_TRUE(set.contains(fixed));
    EXPECT_TRUE(set.contains("texture_albedo"));
    EXPECT_FALSE(set.contains("missing_asset"));
    EXPECT_EQ(set.count(view), 1u);
    EXPECT_EQ(set.count("missing_asset"), 0u);

    const gp::String* const foundPtr = set.findPtr(view);
    ASSERT_NE(foundPtr, nullptr);
    EXPECT_EQ(*foundPtr, "shader_pbr");

    const gp::UInt64 viewHash = set.getHash()(view);
    EXPECT_TRUE(set.containsByHash(viewHash, view));
    ASSERT_NE(set.findByHash(viewHash, view), set.end());

    // Duplicate heterogeneous insert must hit existing entry without overwriting
    const gp::Set<gp::String>::InsertResult dup = set.insert(view);
    EXPECT_FALSE(dup.second);
    EXPECT_EQ(*dup.first, "shader_pbr");

    // Heterogeneous findOrAdd and insertOrReplace
    const gp::String& addedRef = set.findOrAdd("audio_ambient");
    EXPECT_EQ(addedRef, "audio_ambient");
    EXPECT_EQ(set.size(), 4u);

    const gp::Set<gp::String>::InsertResult rep = set.insertOrReplace(gp::StringView("audio_ambient"));
    EXPECT_FALSE(rep.second);
    EXPECT_EQ(*rep.first, "audio_ambient");

    // Heterogeneous removeAndCopyValue and erase/remove
    gp::String extracted;
    ASSERT_TRUE(set.removeAndCopyValue(gp::StringView("mesh_character"), extracted));
    EXPECT_EQ(extracted, "mesh_character");
    EXPECT_FALSE(set.contains(fixed));

    EXPECT_TRUE(set.erase("texture_albedo"));
    EXPECT_TRUE(set.remove(view));
    EXPECT_FALSE(set.remove("nonexistent"));
    EXPECT_EQ(set.size(), 1u);
}

TEST(SetTest, EraseRemoveEraseIfAndForEach_UpdateSizeAndSkipHoles)
{
    gp::Set<gp::Int32> set;
    for (gp::Int32 i = 0; i < 40; ++i)
    {
        (void)set.insert(i);
    }
    EXPECT_EQ(set.size(), 40u);

    const gp::Set<gp::Int32>::Iterator it10 = set.find(10);
    ASSERT_NE(it10, set.end());
    (void)set.erase(it10);
    EXPECT_FALSE(set.contains(10));
    EXPECT_EQ(set.size(), 39u);

    EXPECT_TRUE(set.erase(20));
    EXPECT_FALSE(set.erase(20));
    EXPECT_TRUE(set.remove(30));

    gp::Int32 extracted = -1;
    ASSERT_TRUE(set.removeAndCopyValue(15, extracted));
    EXPECT_EQ(extracted, 15);
    EXPECT_FALSE(set.contains(15));

    const gp::USize removedOdd = set.eraseIf(
        [](const gp::Int32 value) noexcept -> bool
    {
        return (value % 2) != 0;
    }
    );
    EXPECT_EQ(removedOdd, 19u);

    gp::USize visited = 0u;
    set.forEach(
        [&visited](const gp::Int32 value) noexcept -> void
    {
        EXPECT_EQ(value % 2, 0);
        ++visited;
    }
    );
    EXPECT_EQ(visited, set.size());
}

TEST(SetTest, LifecycleTracker_ExactConstructAndDestructBalance)
{
    SetLifecycleTracker::resetCounts();
    {
        gp::Set<SetLifecycleTracker> set;
        for (gp::Int32 i = 0; i < 64; ++i)
        {
            (void)set.emplace(i);
        }
        // Duplicate insertions must not leak
        for (gp::Int32 i = 0; i < 32; ++i)
        {
            const gp::Set<SetLifecycleTracker>::InsertResult res = set.emplace(i);
            EXPECT_FALSE(res.second);
        }

        gp::Set<SetLifecycleTracker> copy(set);
        EXPECT_EQ(copy.size(), 64u);

        gp::Set<SetLifecycleTracker> moved(std::move(copy));
        EXPECT_EQ(moved.size(), 64u);
        EXPECT_TRUE(copy.isEmpty());

        for (gp::Int32 i = 0; i < 32; ++i)
        {
            EXPECT_TRUE(moved.erase(SetLifecycleTracker(i)));
        }
        moved.clear();
        EXPECT_TRUE(moved.isEmpty());
        set.reset();
        EXPECT_EQ(set.capacity(), 0u);
    }
    EXPECT_EQ(SetLifecycleTracker::s_constructCount, SetLifecycleTracker::s_destructCount);
}

TEST(SetTest, MoveOnlyNonAssignableKey_RehashAndInPlaceTombstoneReclaim)
{
    SetMoveOnlyKey::s_liveCount = 0;
    {
        gp::Set<SetMoveOnlyKey> set;
        for (gp::Int32 i = 0; i < 80; ++i)
        {
            const gp::Set<SetMoveOnlyKey>::InsertResult res = set.insert(SetMoveOnlyKey(i));
            ASSERT_TRUE(res.second);
        }
        EXPECT_EQ(SetMoveOnlyKey::s_liveCount, 80);

        // Erase and re-insert to force in-place tombstone drops (swapSlots on move-only non-assignable keys)
        for (gp::Int32 round = 0; round < 6; ++round)
        {
            const gp::Int32 base = round * 1000;
            for (gp::Int32 i = 0; i < 40; ++i)
            {
                (void)set.insert(SetMoveOnlyKey(base + 200 + i));
            }
            for (gp::Int32 i = 0; i < 40; ++i)
            {
                EXPECT_TRUE(set.erase(SetMoveOnlyKey(base + 200 + i)));
            }
        }
        EXPECT_EQ(set.size(), 80u);
        EXPECT_EQ(SetMoveOnlyKey::s_liveCount, 80);

        for (gp::Int32 i = 0; i < 80; ++i)
        {
            EXPECT_TRUE(set.contains(SetMoveOnlyKey(i)));
        }
    }
    EXPECT_EQ(SetMoveOnlyKey::s_liveCount, 0);
}

TEST(SetTest, PathologicalHashCollisions_ProbingErasureAndRehash)
{
    gp::Set<gp::Int32, SetConstantCollisionHash> set;
    constexpr gp::Int32 kCount = 200;

    for (gp::Int32 i = 0; i < kCount; ++i)
    {
        const gp::Set<gp::Int32, SetConstantCollisionHash>::InsertResult res = set.insert(i);
        ASSERT_TRUE(res.second);
    }
    EXPECT_EQ(set.size(), static_cast<gp::USize>(kCount));

    for (gp::Int32 i = 1; i < kCount; i += 2)
    {
        EXPECT_TRUE(set.erase(i));
    }
    EXPECT_EQ(set.size(), static_cast<gp::USize>(kCount / 2));

    for (gp::Int32 i = 0; i < kCount; ++i)
    {
        EXPECT_EQ(set.contains(i), (i % 2) == 0);
    }

    for (gp::Int32 i = 1; i < kCount; i += 2)
    {
        EXPECT_TRUE(set.insert(i).second);
    }
    EXPECT_EQ(set.size(), static_cast<gp::USize>(kCount));
}

TEST(SetTest, TombstoneChurn_ReclaimsInPlaceWithoutGrowingCapacity)
{
    gp::Set<gp::Int32> set;
    ASSERT_TRUE(set.reserve(64u));
    const gp::USize initialCapacity = set.capacity();

    for (gp::Int32 round = 0; round < 30; ++round)
    {
        const gp::Int32 base = round * 100;
        for (gp::Int32 i = 0; i < 20; ++i)
        {
            ASSERT_TRUE(set.insert(base + i).second);
        }
        for (gp::Int32 i = 0; i < 20; ++i)
        {
            ASSERT_TRUE(set.erase(base + i));
        }
    }

    EXPECT_TRUE(set.isEmpty());
    EXPECT_EQ(set.capacity(), initialCapacity);
}

TEST(SetTest, ReserveRehashShrinkToFitClearAndReset_CapacityContracts)
{
    gp::Set<gp::Int32> set;

    EXPECT_FALSE(set.reserve(gp::NumericLimits<gp::USize>::max()));
    EXPECT_FALSE(set.rehash(gp::NumericLimits<gp::USize>::max()));
    EXPECT_TRUE(set.isEmpty());

    ASSERT_TRUE(set.reserve(100u));
    const gp::USize cap100 = set.capacity();
    EXPECT_GE(set.maxElementsBeforeRehash(), 100u);

    for (gp::Int32 i = 0; i < 5; ++i)
    {
        (void)set.insert(i);
    }

    ASSERT_TRUE(set.shrinkToFit());
    EXPECT_LT(set.capacity(), cap100);
    EXPECT_EQ(set.size(), 5u);
    for (gp::Int32 i = 0; i < 5; ++i)
    {
        EXPECT_TRUE(set.contains(i));
    }

    ASSERT_TRUE(set.rehash(127u));
    EXPECT_GE(set.capacity(), 127u);

    const gp::USize capBeforeClear = set.capacity();
    set.clear();
    EXPECT_TRUE(set.isEmpty());
    EXPECT_EQ(set.capacity(), capBeforeClear);
    EXPECT_EQ(set.growthLeft(), set.maxElementsBeforeRehash());

    ASSERT_TRUE(set.shrinkToFit());
    EXPECT_EQ(set.capacity(), 0u);
    EXPECT_EQ(set.getAllocatedSize(), 0u);

    (void)set.insert(77);
    ASSERT_TRUE(set.rehash(0u));
    EXPECT_TRUE(set.contains(77));
    set.reset();
    EXPECT_EQ(set.capacity(), 0u);
    EXPECT_EQ(set.size(), 0u);
}

TEST(SetTest, CopyMoveAndSwapSemantics_SelfAssignmentAndValueIndependence)
{
    gp::Set<gp::Int32> original{ 1, 2, 3, 4, 5 };

    gp::Set<gp::Int32> copy(original);
    EXPECT_EQ(copy, original);
    (void)copy.insert(6);
    EXPECT_NE(copy, original);
    EXPECT_FALSE(original.contains(6));

    // Self copy assignment
    gp::Set<gp::Int32>& selfRef = copy;
    copy = selfRef;
    EXPECT_EQ(copy.size(), 6u);
    EXPECT_TRUE(copy.contains(6));

    // Copy assignment from smaller and empty sets
    copy = original;
    EXPECT_EQ(copy, original);
    gp::Set<gp::Int32> empty;
    copy = empty;
    EXPECT_TRUE(copy.isEmpty());

    // Move construction and self move assignment
    gp::Set<gp::Int32> moved(std::move(original));
    EXPECT_EQ(moved.size(), 5u);
    EXPECT_TRUE(original.isEmpty());

    gp::Set<gp::Int32>& movedSelf = moved;
    moved = std::move(movedSelf);
    EXPECT_EQ(moved.size(), 5u);

    // Swap and ADL swap
    gp::Set<gp::Int32> other{ 100, 200 };
    moved.swap(other);
    EXPECT_EQ(moved.size(), 2u);
    EXPECT_TRUE(moved.contains(100));
    EXPECT_EQ(other.size(), 5u);
    EXPECT_TRUE(other.contains(3));

    using std::swap;
    swap(moved, other);
    EXPECT_EQ(moved.size(), 5u);
    EXPECT_EQ(other.size(), 2u);
}

TEST(SetTest, SelfAliasingInsert_ElementFromOwnStorageAcrossRehash)
{
    gp::Set<gp::String> set;
    ASSERT_TRUE(set.reserve(1u));
    const gp::USize maxBeforeGrow = set.maxElementsBeforeRehash();

    for (gp::USize i = 0u; i < maxBeforeGrow; ++i)
    {
        gp::String key("item_");
        key.pushBack(static_cast<char>('a' + (i % 26u)));
        key.pushBack(static_cast<char>('0' + (i / 26u)));
        ASSERT_TRUE(set.insert(std::move(key)).second);
    }
    EXPECT_EQ(set.growthLeft(), 0u);

    // Aliasing view into an existing slot's SSO buffer while triggering growth on a distinct slice
    // (prefixSlice dangles once rehash frees the old slot array)
    const gp::String& existingElem = *set.begin();
    const gp::String expectedPrefix(existingElem.data(), existingElem.size() - 1u);
    const gp::StringView prefixSlice(existingElem.data(), existingElem.size() - 1u);
    const gp::Set<gp::String>::InsertResult inserted = set.insert(prefixSlice);
    ASSERT_TRUE(inserted.second);
    ASSERT_NE(inserted.first, set.end());
    EXPECT_EQ(*inserted.first, expectedPrefix);
    EXPECT_EQ(set.size(), maxBeforeGrow + 1u);
}

TEST(SetTest, Merge_TransfersUniqueElementsAndRetainsDuplicates)
{
    gp::Set<gp::Int32> dst{ 1, 2, 3 };
    gp::Set<gp::Int32> src{ 2, 3, 4, 5 };

    dst.merge(dst);
    EXPECT_EQ(dst.size(), 3u);

    gp::Set<gp::Int32> empty;
    dst.merge(empty);
    EXPECT_EQ(dst.size(), 3u);

    dst.merge(src);
    EXPECT_EQ(dst.size(), 5u);
    EXPECT_TRUE(dst.contains(1));
    EXPECT_TRUE(dst.contains(2));
    EXPECT_TRUE(dst.contains(3));
    EXPECT_TRUE(dst.contains(4));
    EXPECT_TRUE(dst.contains(5));

    EXPECT_EQ(src.size(), 2u);
    EXPECT_TRUE(src.contains(2));
    EXPECT_TRUE(src.contains(3));
    EXPECT_FALSE(src.contains(4));
    EXPECT_FALSE(src.contains(5));
}

TEST(SetTest, SetAlgebra_PredicatesConstructiveAndInPlaceOperations)
{
    const gp::Set<gp::Int32> a{ 1, 2, 3, 4 };
    const gp::Set<gp::Int32> b{ 3, 4, 5, 6 };
    const gp::Set<gp::Int32> sub{ 2, 3 };
    const gp::Set<gp::Int32> disjoint{ 10, 20 };
    const gp::Set<gp::Int32> empty;

    EXPECT_TRUE(sub.isSubsetOf(a));
    EXPECT_TRUE(a.isSupersetOf(sub));
    EXPECT_FALSE(a.isSubsetOf(sub));
    EXPECT_TRUE(empty.isSubsetOf(a));
    EXPECT_TRUE(a.isSubsetOf(a));

    EXPECT_TRUE(a.isDisjointFrom(disjoint));
    EXPECT_TRUE(a.isDisjointFrom(empty));
    EXPECT_FALSE(a.isDisjointFrom(b));
    EXPECT_FALSE(a.isDisjointFrom(a));
    EXPECT_TRUE(empty.isDisjointFrom(empty));

    // clang-format off
    const gp::Set<gp::Int32> united = a.unionWith(b);
    EXPECT_EQ(united, (gp::Set<gp::Int32>{ 1, 2, 3, 4, 5, 6 }));

    const gp::Set<gp::Int32> intersected = a.intersectWith(b);
    EXPECT_EQ(intersected, (gp::Set<gp::Int32>{ 3, 4 }));

    const gp::Set<gp::Int32> diff = a.differenceWith(b);
    EXPECT_EQ(diff, (gp::Set<gp::Int32>{ 1, 2 }));
    EXPECT_TRUE(a.differenceWith(a).isEmpty());

    const gp::Set<gp::Int32> symDiff = a.symmetricDifferenceWith(b);
    EXPECT_EQ(symDiff, (gp::Set<gp::Int32>{ 1, 2, 5, 6 }));
    // clang-format on
    EXPECT_TRUE(a.symmetricDifferenceWith(a).isEmpty());

    gp::Set<gp::Int32> mut = a;
    mut.unionInPlace(b);
    EXPECT_EQ(mut, united);
    mut.unionInPlace(mut);
    EXPECT_EQ(mut, united);

    mut.intersectInPlace(a);
    EXPECT_EQ(mut, a);
    mut.intersectInPlace(mut);
    EXPECT_EQ(mut, a);

    mut.differenceInPlace(b);
    EXPECT_EQ(mut, diff);
    mut.differenceInPlace(mut);
    EXPECT_TRUE(mut.isEmpty());
}

TEST(SetTest, AllocatorAliases_ScratchInlineFixedPolymorphicAndOOM)
{
    // ThreadScratchAllocator
    {
        gp::memory::ScopedScratchMark scratchMark;
        gp::ScratchSet<gp::Int32> scratchSet;
        for (gp::Int32 i = 0; i < 32; ++i)
        {
            ASSERT_TRUE(scratchSet.insert(i * 3).second);
        }
        EXPECT_EQ(scratchSet.size(), 32u);
        EXPECT_TRUE(scratchSet.contains(30));
    }

    // InlineSet spilling from inline storage to heap fallback
    {
        gp::InlineSet<gp::Int32, 256u> inlineSet;
        for (gp::Int32 i = 0; i < 100; ++i)
        {
            ASSERT_TRUE(inlineSet.insert(i).second);
        }
        EXPECT_EQ(inlineSet.size(), 100u);
        gp::InlineSet<gp::Int32, 256u> movedInline(std::move(inlineSet));
        EXPECT_EQ(movedInline.size(), 100u);
        EXPECT_TRUE(movedInline.contains(99));
    }

    // FixedSet graceful OOM without crash or corruption
    {
        gp::FixedSet<gp::Int32, 256u> fixedSet;
        gp::USize insertedCount = 0u;
        for (gp::Int32 i = 0; i < 500; ++i)
        {
            const gp::FixedSet<gp::Int32, 256u>::InsertResult res = fixedSet.insert(i);
            if (!res.second)
            {
                EXPECT_EQ(res.first, fixedSet.end());
                break;
            }
            ++insertedCount;
        }
        EXPECT_GT(insertedCount, 0u);
        EXPECT_LT(insertedCount, 500u);
        EXPECT_EQ(fixedSet.size(), insertedCount);
        for (gp::USize i = 0u; i < insertedCount; ++i)
        {
            EXPECT_TRUE(fixedSet.contains(static_cast<gp::Int32>(i)));
        }
    }

    // PolymorphicSet across two distinct LinearAllocator arenas
    {
        gp::memory::LinearAllocator arenaA(16384u);
        gp::memory::LinearAllocator arenaB(16384u);

        gp::PolymorphicSet<gp::Int32> setA{ gp::memory::PolymorphicAllocator(arenaA) };
        gp::PolymorphicSet<gp::Int32> setB{ gp::memory::PolymorphicAllocator(arenaB) };

        for (gp::Int32 i = 0; i < 20; ++i)
        {
            (void)setA.insert(i);
            (void)setB.insert(i + 100);
        }

        // Cross-allocator move construction and swap
        gp::PolymorphicSet<gp::Int32> copyB(setA, gp::memory::PolymorphicAllocator(arenaB));
        EXPECT_EQ(copyB, setA);

        setA.swap(setB);
        EXPECT_TRUE(setA.contains(100));
        EXPECT_TRUE(setB.contains(0));
    }
}

TEST(SetTest, OverAlignedKey_Preserves64ByteSlotAlignment)
{
    gp::Set<CacheLineAlignedKey> set;
    for (gp::UInt64 i = 0u; i < 64u; ++i)
    {
        ASSERT_TRUE(set.insert(CacheLineAlignedKey{ i, i * 7u }).second);
    }
    for (gp::UInt64 i = 0u; i < 64u; ++i)
    {
        const CacheLineAlignedKey* const ptr = set.findPtr(CacheLineAlignedKey{ i, i * 7u });
        ASSERT_NE(ptr, nullptr);
        EXPECT_EQ(reinterpret_cast<gp::UIntPtr>(ptr) % 64u, 0u);
    }
}

TEST(SetTest, EngineKeyTypes_NameAndNameHash)
{
    gp::Set<gp::Name> names;
    const gp::Name albedo("Texture_Albedo_0");
    const gp::Name normal("Texture_Normal_1");

    ASSERT_TRUE(names.insert(albedo).second);
    ASSERT_TRUE(names.insert(normal).second);
    EXPECT_FALSE(names.insert(albedo).second);
    EXPECT_TRUE(names.contains(albedo));
    EXPECT_TRUE(names.contains(normal));

    using namespace gp::literals;
    gp::Set<gp::NameHash> hashes{ "RenderPass_Shadow"_nh, "RenderPass_GBuffer"_nh };
    EXPECT_EQ(hashes.size(), 2u);
    EXPECT_TRUE(hashes.contains("RenderPass_Shadow"_nh));
    EXPECT_FALSE(hashes.contains("RenderPass_PostProcess"_nh));
}

TEST(SetTest, StatefulCustomHashAndEqual_PreservedAcrossCopyMoveAndSwap)
{
    using CustomSet = gp::Set<gp::Int32, SeededIntHash, ModuloIntEqual>;

    CustomSet a(8u, SeededIntHash{ 0xABCDULL, 10 }, ModuloIntEqual{ 10 });
    ASSERT_TRUE(a.insert(3).second);
    EXPECT_FALSE(a.insert(13).second);   // 3 % 10 == 13 % 10
    EXPECT_TRUE(a.contains(23));

    CustomSet b(a);
    EXPECT_EQ(b.getHash().seed, 0xABCDULL);
    EXPECT_EQ(b.getEqual().modulus, 10);
    EXPECT_TRUE(b.contains(33));

    CustomSet c(8u, SeededIntHash{ 0x1234ULL, 100 }, ModuloIntEqual{ 100 });
    ASSERT_TRUE(c.insert(3).second);
    ASSERT_TRUE(c.insert(13).second);
    EXPECT_EQ(c.size(), 2u);

    a.swap(c);
    EXPECT_EQ(a.getEqual().modulus, 100);
    EXPECT_EQ(a.size(), 2u);
    EXPECT_EQ(c.getEqual().modulus, 10);
    EXPECT_EQ(c.size(), 1u);
}

TEST(SetTest, SelfCritiqueRegressions_HeapAliasingReplaceZeroAllocAlgebraPrecomputedAndPrefetch)
{
    // 1. Long heap-allocated gp::String (>22 bytes) replaced using a gp::StringView pointing into its own heap buffer.
    gp::Set<gp::String> strSet;
    const gp::String longKey("engine://assets/materials/characters/hero_armor_pbr_albedo_4k.tex");
    ASSERT_TRUE(strSet.insert(longKey).second);

    const gp::String* const storedPtr = strSet.findPtr(longKey);
    ASSERT_NE(storedPtr, nullptr);
    const gp::StringView heapAliasingView(storedPtr->data(), storedPtr->size());

    const gp::Set<gp::String>::InsertResult replaced = strSet.insertOrReplace(heapAliasingView);
    EXPECT_FALSE(replaced.second);
    ASSERT_NE(replaced.first, strSet.end());
    EXPECT_EQ(*replaced.first, longKey);

    // 2. Zero heap allocation on empty constructive algebra results
    const gp::Set<gp::Int32> lhs{ 1, 2, 3 };
    const gp::Set<gp::Int32> disjoint{ 10, 20, 30 };
    const gp::Set<gp::Int32> emptyInter = lhs.intersectWith(disjoint);
    EXPECT_TRUE(emptyInter.isEmpty());
    EXPECT_EQ(emptyInter.getAllocatedSize(), 0u);

    const gp::Set<gp::Int32> emptyDiff = lhs.differenceWith(lhs);
    EXPECT_TRUE(emptyDiff.isEmpty());
    EXPECT_EQ(emptyDiff.getAllocatedSize(), 0u);

    const gp::Set<gp::Int32> emptySym = lhs.symmetricDifferenceWith(lhs);
    EXPECT_TRUE(emptySym.isEmpty());
    EXPECT_EQ(emptySym.getAllocatedSize(), 0u);

    // 3. symmetricDifferenceInPlace
    gp::Set<gp::Int32> symMut{ 1, 2, 3, 4 };
    const gp::Set<gp::Int32> symOther{ 3, 4, 5, 6 };
    symMut.symmetricDifferenceInPlace(symOther);
    // clang-format off
    EXPECT_EQ(symMut, (gp::Set<gp::Int32>{ 1, 2, 5, 6 }));
    // clang-format on
    symMut.symmetricDifferenceInPlace(symMut);
    EXPECT_TRUE(symMut.isEmpty());

    // 4. insertByHash, eraseByHash, prefetch, prefetchByHash
    gp::Set<gp::String> hashSet;
    hashSet.prefetch("absent_on_empty");
    hashSet.prefetchByHash(0ULL);

    const gp::StringView keyView("mesh_terrain_chunk_01");
    const gp::UInt64 keyHash = hashSet.getHash()(keyView);
    const gp::Set<gp::String>::InsertResult byHashIns = hashSet.insertByHash(keyHash, keyView);
    ASSERT_TRUE(byHashIns.second);
    EXPECT_EQ(*byHashIns.first, keyView);

    const gp::Set<gp::String>::InsertResult byHashDup = hashSet.insertByHash(keyHash, keyView);
    EXPECT_FALSE(byHashDup.second);

    hashSet.prefetch(keyView);
    hashSet.prefetch(*byHashIns.first);
    hashSet.prefetchByHash(keyHash);

    EXPECT_TRUE(hashSet.eraseByHash(keyHash, keyView));
    EXPECT_FALSE(hashSet.eraseByHash(keyHash, keyView));
    EXPECT_TRUE(hashSet.isEmpty());

    // 5. Zero-arg emplace() and move-only insertOrReplace()
    gp::Set<gp::Int32> defaultEmplaceSet;
    const gp::Set<gp::Int32>::InsertResult zeroRes = defaultEmplaceSet.emplace();
    ASSERT_TRUE(zeroRes.second);
    EXPECT_EQ(*zeroRes.first, 0);

    SetMoveOnlyKey::s_liveCount = 0;
    {
        gp::Set<SetMoveOnlyKey> moveSet;
        ASSERT_TRUE(moveSet.insertOrReplace(SetMoveOnlyKey(7)).second);
        EXPECT_FALSE(moveSet.insertOrReplace(SetMoveOnlyKey(7)).second);
        EXPECT_EQ(moveSet.size(), 1u);
    }
    EXPECT_EQ(SetMoveOnlyKey::s_liveCount, 0);
}

}   // namespace gp::tests
