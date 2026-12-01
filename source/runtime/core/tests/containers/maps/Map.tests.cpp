// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/maps/Map.hpp"
#include "containers/arrays/Vector.hpp"
#include "containers/strings/FixedString.hpp"
#include "containers/strings/Name.hpp"
#include "containers/strings/String.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::tests
{

namespace
{

/// @brief Tracks constructor, copy, move, and destructor counts for verifying RAII invariants.
struct MapLifecycleTracker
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

    MapLifecycleTracker() noexcept
        : id(0)
    {
        ++s_constructCount;
    }

    explicit MapLifecycleTracker(const gp::Int32 inId) noexcept
        : id(inId)
    {
        ++s_constructCount;
    }

    MapLifecycleTracker(const MapLifecycleTracker& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
        ++s_copyCount;
    }

    MapLifecycleTracker(MapLifecycleTracker&& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
        ++s_moveCount;
        other.id = -1;
    }

    MapLifecycleTracker& operator=(const MapLifecycleTracker& other) noexcept
    {
        id = other.id;
        ++s_copyCount;
        return *this;
    }

    MapLifecycleTracker& operator=(MapLifecycleTracker&& other) noexcept
    {
        id = other.id;
        other.id = -1;
        ++s_moveCount;
        return *this;
    }

    ~MapLifecycleTracker() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const MapLifecycleTracker& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

/// @brief Move-only, non-copyable, non-assignable key/value type to stress slot relocation and in-place rehash swaps.
struct MoveOnlyNonAssignable
{
    static inline gp::Int32 s_liveCount{ 0 };

    gp::Int32 value{ 0 };

    explicit MoveOnlyNonAssignable(const gp::Int32 inValue) noexcept
        : value(inValue)
    {
        ++s_liveCount;
    }

    MoveOnlyNonAssignable(const MoveOnlyNonAssignable&) = delete;
    MoveOnlyNonAssignable& operator=(const MoveOnlyNonAssignable&) = delete;
    MoveOnlyNonAssignable& operator=(MoveOnlyNonAssignable&&) = delete;

    MoveOnlyNonAssignable(MoveOnlyNonAssignable&& other) noexcept
        : value(other.value)
    {
        other.value = -999;
        ++s_liveCount;
    }

    ~MoveOnlyNonAssignable() noexcept
    {
        --s_liveCount;
    }

    [[nodiscard]] bool operator==(const MoveOnlyNonAssignable& other) const noexcept
    {
        return value == other.value;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(value);
    }
};

/// @brief Pathological constant hasher forcing every key into the same bucket and H2 tag.
struct ConstantCollisionHash
{
    gp::UInt64 constantDigest{ 0x123456789ABCDEF0ULL };

    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return constantDigest;
    }
};

/// @brief Over-aligned payload to verify single-allocation slot alignment guarantees.
struct alignas(64) CacheLineAlignedValue
{
    gp::UInt64 a{ 0u };
    gp::UInt64 b{ 0u };

    [[nodiscard]] bool operator==(const CacheLineAlignedValue& other) const noexcept
    {
        return a == other.a && b == other.b;
    }
};

/// @brief Custom transparent key/query pair to verify user-defined `IsTransparent` hashers/comparators.
struct CustomEntityKey
{
    gp::UInt32 id{ 0u };
};

struct CustomEntityHash
{
    using IsTransparent = void;

    [[nodiscard]] gp::UInt64 operator()(const CustomEntityKey& key) const noexcept
    {
        return gp::hashing::hashOf(key.id);
    }

    [[nodiscard]] gp::UInt64 operator()(const gp::UInt32 rawId) const noexcept
    {
        return gp::hashing::hashOf(rawId);
    }
};

struct CustomEntityEqual
{
    using IsTransparent = void;

    [[nodiscard]] bool operator()(const CustomEntityKey& lhs, const CustomEntityKey& rhs) const noexcept
    {
        return lhs.id == rhs.id;
    }

    [[nodiscard]] bool operator()(const CustomEntityKey& lhs, const gp::UInt32 rhs) const noexcept
    {
        return lhs.id == rhs;
    }
};

}   // namespace

// =====================================================================================================================
// 1. SwissGroup SIMD & Portable SWAR Kernel Tests
// =====================================================================================================================

TEST(MapSwissGroupTest, PortableSwarMatchesTagsWithoutFalsePositives)
{
    using namespace gp::container::detail;

    alignas(8) SwissCtrl ctrls[8] = {
        static_cast<SwissCtrl>(0x05),   // lane 0: matches 0x05
        static_cast<SwissCtrl>(0x04),   // lane 1: 0x04 ^ 0x05 == 0x01 (classic naive SWAR borrow trap!)
        kSwissCtrlEmpty,                // lane 2: Empty
        kSwissCtrlDeleted,              // lane 3: Deleted
        static_cast<SwissCtrl>(0x05),   // lane 4: matches 0x05
        kSwissCtrlSentinel,             // lane 5: Sentinel
        static_cast<SwissCtrl>(0x7F),   // lane 6: max H2 tag
        static_cast<SwissCtrl>(0x00)    // lane 7: min H2 tag
    };

    const SwissGroupPortable group(ctrls);

    SwissGroupPortable::BitMaskType tagMatches = group.match(static_cast<SwissCtrl>(0x05));
    ASSERT_TRUE(static_cast<bool>(tagMatches));
    EXPECT_EQ(tagMatches.popLowestBit(), 0u);
    ASSERT_TRUE(static_cast<bool>(tagMatches));
    EXPECT_EQ(tagMatches.popLowestBit(), 4u);
    EXPECT_FALSE(static_cast<bool>(tagMatches));

    SwissGroupPortable::BitMaskType emptyMatches = group.matchEmpty();
    ASSERT_TRUE(static_cast<bool>(emptyMatches));
    EXPECT_EQ(emptyMatches.popLowestBit(), 2u);
    EXPECT_FALSE(static_cast<bool>(emptyMatches));

    SwissGroupPortable::BitMaskType availMatches = group.matchEmptyOrDeleted();
    ASSERT_TRUE(static_cast<bool>(availMatches));
    EXPECT_EQ(availMatches.popLowestBit(), 2u);
    ASSERT_TRUE(static_cast<bool>(availMatches));
    EXPECT_EQ(availMatches.popLowestBit(), 3u);
    EXPECT_FALSE(static_cast<bool>(availMatches));

    SwissGroupPortable::BitMaskType fullMatches = group.matchFull();
    EXPECT_EQ(fullMatches.popLowestBit(), 0u);
    EXPECT_EQ(fullMatches.popLowestBit(), 1u);
    EXPECT_EQ(fullMatches.popLowestBit(), 4u);
    EXPECT_EQ(fullMatches.popLowestBit(), 6u);
    EXPECT_EQ(fullMatches.popLowestBit(), 7u);
    EXPECT_FALSE(static_cast<bool>(fullMatches));

    alignas(8) SwissCtrl converted[8]{};
    group.convertSpecialToEmptyAndFullToDeleted(converted);
    EXPECT_EQ(converted[0], kSwissCtrlDeleted);
    EXPECT_EQ(converted[1], kSwissCtrlDeleted);
    EXPECT_EQ(converted[2], kSwissCtrlEmpty);
    EXPECT_EQ(converted[3], kSwissCtrlEmpty);
    EXPECT_EQ(converted[4], kSwissCtrlDeleted);
    EXPECT_EQ(converted[5], kSwissCtrlEmpty);
    EXPECT_EQ(converted[6], kSwissCtrlDeleted);
    EXPECT_EQ(converted[7], kSwissCtrlDeleted);
}

TEST(MapSwissGroupTest, ActiveSimdGroupLeadingAndTrailingCounts)
{
    using namespace gp::container::detail;

    alignas(SwissGroup::kWidth) SwissCtrl ctrls[SwissGroup::kWidth]{};
    for (gp::USize i = 0u; i < SwissGroup::kWidth; ++i)
    {
        ctrls[i] = kSwissCtrlEmpty;
    }
    ctrls[3] = static_cast<SwissCtrl>(0x2A);
    ctrls[5] = kSwissCtrlDeleted;
    ctrls[SwissGroup::kWidth - 1u] = kSwissCtrlSentinel;

    const SwissGroup group(ctrls);
    EXPECT_EQ(group.countLeadingEmptyOrDeleted(), 3u);

    const SwissGroup::BitMaskType emptyMask = group.matchEmpty();
    ASSERT_TRUE(static_cast<bool>(emptyMask));
    EXPECT_EQ(emptyMask.trailingZeros(), 0u);
    EXPECT_EQ(emptyMask.leadingZeros(), 1u);   // last lane is Sentinel, so 1 non-empty at high end

    const SwissGroup::BitMaskType tagMask = group.match(static_cast<SwissCtrl>(0x2A));
    ASSERT_TRUE(static_cast<bool>(tagMask));
    EXPECT_EQ(tagMask.lowestBitSet(), 3u);
}

// =====================================================================================================================
// 2. Construction, Capacity, & Empty State Invariants
// =====================================================================================================================

TEST(MapConstructionTest, DefaultConstructorAllocatesZeroBytes)
{
    gp::Map<gp::Int32, gp::Int32> map;

    EXPECT_TRUE(map.isEmpty());
    EXPECT_EQ(map.size(), 0u);
    EXPECT_EQ(map.capacity(), 0u);
    EXPECT_EQ(map.bucketCount(), 0u);
    EXPECT_EQ(map.growthLeft(), 0u);
    EXPECT_EQ(map.getAllocatedSize(), 0u);
    EXPECT_FLOAT_EQ(map.loadFactor(), 0.0f);
    EXPECT_FLOAT_EQ(map.maxLoadFactor(), 0.875f);
    EXPECT_EQ(map.begin(), map.end());
    EXPECT_EQ(map.cbegin(), map.cend());
    EXPECT_FALSE(map.contains(42));
    EXPECT_EQ(map.find(42), map.end());
    EXPECT_EQ(map.findPtr(42), nullptr);
    EXPECT_EQ(map.count(42), 0u);
    EXPECT_FALSE(map.erase(42));
}

TEST(MapConstructionTest, ReservedInitializerListAndRangeConstructors)
{
    gp::Map<gp::Int32, gp::Int32> reserved(100u);
    EXPECT_TRUE(reserved.isEmpty());
    EXPECT_GE(reserved.maxElementsBeforeRehash(), 100u);
    EXPECT_GT(reserved.getAllocatedSize(), 0u);

    gp::Map<gp::Int32, gp::Int32> initMap(
        {
          { 1, 10 },
          { 2, 20 },
          { 1, 99 },
          { 3, 30 }
    }
    );
    EXPECT_EQ(initMap.size(), 3u);
    EXPECT_EQ(initMap.at(1), 10);
    EXPECT_EQ(initMap.at(2), 20);
    EXPECT_EQ(initMap.at(3), 30);

    gp::Vector<gp::Pair<gp::Int32, gp::Int32>> pairs;
    pairs.pushBack(gp::makePair(10, 100));
    pairs.pushBack(gp::makePair(20, 200));
    pairs.pushBack(gp::makePair(30, 300));

    gp::Map<gp::Int32, gp::Int32> rangeMap(pairs.begin(), pairs.end());
    EXPECT_EQ(rangeMap.size(), 3u);
    EXPECT_EQ(rangeMap.at(10), 100);
    EXPECT_EQ(rangeMap.at(20), 200);
    EXPECT_EQ(rangeMap.at(30), 300);

    initMap = {
        { 7, 70 },
        { 8, 80 }
    };
    EXPECT_EQ(initMap.size(), 2u);
    EXPECT_FALSE(initMap.contains(1));
    EXPECT_EQ(initMap.at(7), 70);
    EXPECT_EQ(initMap.at(8), 80);
}

// =====================================================================================================================
// 3. Insertion, Update, Lookup, and Ergonomic Helpers
// =====================================================================================================================

TEST(MapModifiersTest, InsertEmplaceTryEmplaceInsertOrAssignAndSubscript)
{
    gp::Map<gp::Int32, gp::Int32> map;

    const gp::Pair<gp::Map<gp::Int32, gp::Int32>::Iterator, bool> r1 = map.insert(1, 100);
    EXPECT_TRUE(r1.second);
    EXPECT_EQ(r1.first.key(), 1);
    EXPECT_EQ(r1.first.value(), 100);

    const gp::Pair<gp::Map<gp::Int32, gp::Int32>::Iterator, bool> rDup = map.insert(1, 999);
    EXPECT_FALSE(rDup.second);
    EXPECT_EQ(rDup.first.value(), 100);

    const gp::Pair<gp::Map<gp::Int32, gp::Int32>::Iterator, bool> rAssign = map.insertOrAssign(1, 250);
    EXPECT_FALSE(rAssign.second);
    EXPECT_EQ(rAssign.first.value(), 250);

    const gp::Pair<gp::Map<gp::Int32, gp::Int32>::Iterator, bool> rInsertNew = map.insertOrAssign(2, 500);
    EXPECT_TRUE(rInsertNew.second);
    EXPECT_EQ(map.at(2), 500);

    const gp::Pair<gp::Map<gp::Int32, gp::Int32>::Iterator, bool> rEmplace = map.emplace(3, 750);
    EXPECT_TRUE(rEmplace.second);
    EXPECT_EQ(map.at(3), 750);

    EXPECT_EQ(map[4], 0);
    map[4] = 400;
    EXPECT_EQ(map.at(4), 400);

    gp::Int32& v5 = map.findOrAdd(5, 555);
    EXPECT_EQ(v5, 555);
    gp::Int32& v5Again = map.findOrAdd(5, 999);
    EXPECT_EQ(v5Again, 555);
    EXPECT_EQ(&v5, &v5Again);

    gp::Int32& v6 = map.findOrAdd(6);
    EXPECT_EQ(v6, 0);

    EXPECT_EQ(map.findOrDefault(2, -1), 500);
    EXPECT_EQ(map.findOrDefault(999, -1), -1);
    EXPECT_EQ(map.count(3), 1u);
    EXPECT_EQ(map.count(999), 0u);

    const gp::Map<gp::Int32, gp::Int32>& constRef = map;
    const gp::Int32* const foundPtr = constRef.findPtr(4);
    ASSERT_NE(foundPtr, nullptr);
    EXPECT_EQ(*foundPtr, 400);
    EXPECT_EQ(constRef.findPtr(999), nullptr);
    EXPECT_EQ(constRef.at(4), 400);
}

TEST(MapModifiersTest, TryEmplaceDoesNotMoveKeyOrConstructValueOnCollision)
{
    MapLifecycleTracker::resetCounts();
    {
        gp::Map<gp::String, MapLifecycleTracker> map;
        (void)map.tryEmplace(gp::String("shader_pbr"), 42);

        const gp::Int32 constructsAfterInsert = MapLifecycleTracker::s_constructCount;
        gp::String existingKey("shader_pbr");
        const gp::Pair<gp::Map<gp::String, MapLifecycleTracker>::Iterator, bool> res =
            map.tryEmplace(std::move(existingKey), 99);

        EXPECT_FALSE(res.second);
        EXPECT_EQ(res.first.value().id, 42);
        EXPECT_EQ(MapLifecycleTracker::s_constructCount, constructsAfterInsert);
        EXPECT_EQ(existingKey, gp::StringView("shader_pbr"));
    }
    EXPECT_EQ(MapLifecycleTracker::s_constructCount, MapLifecycleTracker::s_destructCount);
}

// =====================================================================================================================
// 4. Heterogeneous Zero-Allocation Lookup
// =====================================================================================================================

TEST(MapHeterogeneousTest, StringMapLookupWithStringViewFixedStringAndCString)
{
    gp::Map<gp::String, gp::Int32> map;
    (void)map.insert(gp::String("albedo"), 1);
    (void)map.insert(gp::String("normal"), 2);
    (void)map.insert(gp::String("roughness"), 3);

    const gp::StringView sv("normal");
    const gp::FixedString<32> fixed("roughness");

    EXPECT_TRUE(map.contains(sv));
    EXPECT_TRUE(map.contains("albedo"));
    EXPECT_TRUE(map.contains(fixed));
    EXPECT_FALSE(map.contains(gp::StringView("metallic")));

    gp::Int32* const ptr = map.findPtr("normal");
    ASSERT_NE(ptr, nullptr);
    EXPECT_EQ(*ptr, 2);
    *ptr = 22;

    EXPECT_EQ(map.at(sv), 22);
    EXPECT_EQ(map.findOrDefault("roughness", -1), 3);
    EXPECT_EQ(map.findOrDefault("missing", -1), -1);
    EXPECT_EQ(map.count(sv), 1u);

    const gp::Pair<gp::Map<gp::String, gp::Int32>::Iterator, bool> assignRes =
        map.insertOrAssign(gp::StringView("albedo"), 11);
    EXPECT_FALSE(assignRes.second);
    EXPECT_EQ(map.at("albedo"), 11);

    const gp::Pair<gp::Map<gp::String, gp::Int32>::Iterator, bool> newRes =
        map.insertOrAssign(gp::StringView("metallic"), 4);
    EXPECT_TRUE(newRes.second);
    EXPECT_EQ(map.at("metallic"), 4);

    map[gp::StringView("ao")] = 5;
    EXPECT_EQ(map.at("ao"), 5);

    gp::Int32 extracted = 0;
    EXPECT_TRUE(map.removeAndCopyValue(gp::StringView("metallic"), extracted));
    EXPECT_EQ(extracted, 4);
    EXPECT_FALSE(map.contains("metallic"));

    EXPECT_TRUE(map.remove("ao"));
    EXPECT_FALSE(map.erase("ao"));
}

TEST(MapHeterogeneousTest, CustomTransparentHasherAndComparator)
{
    gp::Map<CustomEntityKey, gp::Int32, CustomEntityHash, CustomEntityEqual> map;
    (void)map.insert(CustomEntityKey{ 101u }, 10);
    (void)map.insert(CustomEntityKey{ 202u }, 20);

    EXPECT_TRUE(map.contains(101u));
    EXPECT_FALSE(map.contains(303u));
    ASSERT_NE(map.findPtr(202u), nullptr);
    EXPECT_EQ(*map.findPtr(202u), 20);
    EXPECT_TRUE(map.erase(101u));
    EXPECT_EQ(map.size(), 1u);
}

// =====================================================================================================================
// 5. Removal, Iteration, Erase-During-Iteration, EraseIf, Merge, Swap, Equality
// =====================================================================================================================

TEST(MapRemovalTest, EraseDuringIterationAndEraseIf)
{
    gp::Map<gp::Int32, gp::Int32> map;
    for (gp::Int32 i = 0; i < 64; ++i)
    {
        (void)map.insert(i, i * 10);
    }

    gp::USize visited = 0u;
    for (gp::Map<gp::Int32, gp::Int32>::Iterator it = map.begin(); it != map.end();)
    {
        ++visited;
        if ((it.key() % 2) == 0)
        {
            it = map.erase(it);
        }
        else
        {
            ++it;
        }
    }

    EXPECT_EQ(visited, 64u);
    EXPECT_EQ(map.size(), 32u);

    for (gp::Int32 i = 0; i < 64; ++i)
    {
        if ((i % 2) == 0)
        {
            EXPECT_FALSE(map.contains(i));
        }
        else
        {
            ASSERT_NE(map.findPtr(i), nullptr);
            EXPECT_EQ(*map.findPtr(i), i * 10);
        }
    }

    const gp::USize removedMultiplesOf3 = map.eraseIf(
        [](const gp::Int32& key, const gp::Int32&) -> bool
    {
        return (key % 3) == 0;
    }
    );
    EXPECT_GT(removedMultiplesOf3, 0u);
    EXPECT_EQ(map.size(), 32u - removedMultiplesOf3);

    gp::Int32 extracted = -1;
    EXPECT_TRUE(map.removeAndCopyValue(1, extracted));
    EXPECT_EQ(extracted, 10);
    EXPECT_FALSE(map.removeAndCopyValue(1, extracted));
}

TEST(MapOperationsTest, ClearResetShrinkToFitRehashMergeSwapAndEquality)
{
    gp::Map<gp::Int32, gp::Int32> mapA;
    for (gp::Int32 i = 0; i < 100; ++i)
    {
        (void)mapA.insert(i, i + 1000);
    }
    const gp::USize capBeforeClear = mapA.capacity();
    mapA.clear();
    EXPECT_TRUE(mapA.isEmpty());
    EXPECT_EQ(mapA.capacity(), capBeforeClear);
    EXPECT_EQ(mapA.growthLeft(), mapA.maxElementsBeforeRehash());

    (void)mapA.insert(1, 10);
    (void)mapA.insert(2, 20);
    EXPECT_TRUE(mapA.shrinkToFit());
    EXPECT_LT(mapA.capacity(), capBeforeClear);
    EXPECT_EQ(mapA.at(1), 10);
    EXPECT_EQ(mapA.at(2), 20);

    EXPECT_TRUE(mapA.rehash(120u));
    EXPECT_GE(mapA.capacity(), 120u);
    EXPECT_EQ(mapA.at(1), 10);
    EXPECT_EQ(mapA.at(2), 20);

    gp::Map<gp::Int32, gp::Int32> mapB(
        {
          { 2, 200 },
          { 3,  30 },
          { 4,  40 }
    }
    );
    mapA.merge(mapB);
    EXPECT_EQ(mapA.size(), 4u);
    EXPECT_EQ(mapA.at(2), 20);
    EXPECT_EQ(mapA.at(3), 30);
    EXPECT_EQ(mapA.at(4), 40);
    EXPECT_EQ(mapB.size(), 1u);
    EXPECT_EQ(mapB.at(2), 200);

    gp::Map<gp::Int32, gp::Int32> mapC(
        {
          { 4, 40 },
          { 3, 30 },
          { 2, 20 },
          { 1, 10 }
    }
    );
    EXPECT_EQ(mapA, mapC);
    mapC[4] = 41;
    EXPECT_NE(mapA, mapC);

    gp::swap(mapA, mapC);
    EXPECT_EQ(mapA.at(4), 41);
    EXPECT_EQ(mapC.at(4), 40);

    gp::Int32 sumValues = 0;
    mapC.forEach(
        [&sumValues](const gp::Int32&, const gp::Int32& val) -> void
    {
        sumValues += val;
    }
    );
    EXPECT_EQ(sumValues, 100);

    mapA.reset();
    EXPECT_TRUE(mapA.isEmpty());
    EXPECT_EQ(mapA.capacity(), 0u);
    EXPECT_EQ(mapA.getAllocatedSize(), 0u);
}

// =====================================================================================================================
// 6. Pathological Collisions, Tombstone Churn & In-Place DropDeletes
// =====================================================================================================================

TEST(MapStressTest, HeavyHashCollisionsAndTombstoneChurn)
{
    gp::Map<gp::Int32, gp::Int32, ConstantCollisionHash> map;

    constexpr gp::Int32 kCount = 200;
    for (gp::Int32 i = 0; i < kCount; ++i)
    {
        const gp::Pair<gp::Map<gp::Int32, gp::Int32, ConstantCollisionHash>::Iterator, bool> res = map.insert(i, i * 3);
        EXPECT_TRUE(res.second);
    }
    EXPECT_EQ(map.size(), static_cast<gp::USize>(kCount));

    for (gp::Int32 i = 0; i < kCount; ++i)
    {
        ASSERT_NE(map.findPtr(i), nullptr);
        EXPECT_EQ(*map.findPtr(i), i * 3);
    }

    // Remove half and churn keys repeatedly to force tombstone accumulation and dropDeletesWithoutResize().
    for (gp::Int32 i = 0; i < kCount; i += 2)
    {
        EXPECT_TRUE(map.erase(i));
    }

    const gp::USize stableCap = map.capacity();
    for (gp::Int32 round = 0; round < 500; ++round)
    {
        const gp::Int32 k = 10000 + round;
        (void)map.insert(k, round);
        ASSERT_NE(map.findPtr(k), nullptr);
        EXPECT_EQ(*map.findPtr(k), round);
        EXPECT_TRUE(map.erase(k));
    }

    // Table must reclaim tombstones in-place rather than growing unboundedly!
    EXPECT_EQ(map.capacity(), stableCap);

    for (gp::Int32 i = 1; i < kCount; i += 2)
    {
        ASSERT_NE(map.findPtr(i), nullptr);
        EXPECT_EQ(*map.findPtr(i), i * 3);
    }
}

TEST(MapStressTest, LargeScaleRandomInsertLookupEraseIntegrity)
{
    gp::Map<gp::UInt64, gp::UInt64> map;
    constexpr gp::UInt64 kTotal = 4096u;

    for (gp::UInt64 i = 0u; i < kTotal; ++i)
    {
        (void)map.insert(i * 2654435761ULL, i ^ 0xA5A5A5A5ULL);
    }
    EXPECT_EQ(map.size(), kTotal);

    for (gp::UInt64 i = 0u; i < kTotal; ++i)
    {
        const gp::UInt64* const ptr = map.findPtr(i * 2654435761ULL);
        ASSERT_NE(ptr, nullptr);
        EXPECT_EQ(*ptr, i ^ 0xA5A5A5A5ULL);
    }

    for (gp::UInt64 i = 0u; i < kTotal; i += 3u)
    {
        EXPECT_TRUE(map.erase(i * 2654435761ULL));
    }

    for (gp::UInt64 i = 0u; i < kTotal; ++i)
    {
        const gp::UInt64* const ptr = map.findPtr(i * 2654435761ULL);
        if ((i % 3u) == 0u)
        {
            EXPECT_EQ(ptr, nullptr);
        }
        else
        {
            ASSERT_NE(ptr, nullptr);
            EXPECT_EQ(*ptr, i ^ 0xA5A5A5A5ULL);
        }
    }
}

// =====================================================================================================================
// 7. RAII Lifecycle, Move-Only Keys/Values, Copy/Move Semantics, and Self-Aliasing
// =====================================================================================================================

TEST(MapLifecycleTest, ExactConstructorDestructorBalanceAcrossAllOperations)
{
    MapLifecycleTracker::resetCounts();
    {
        gp::Map<MapLifecycleTracker, MapLifecycleTracker> map;
        for (gp::Int32 i = 0; i < 64; ++i)
        {
            (void)map.emplace(MapLifecycleTracker(i), i * 10);
        }

        gp::Map<MapLifecycleTracker, MapLifecycleTracker> copied(map);
        EXPECT_EQ(copied.size(), 64u);

        const gp::Int32 copiesBeforeMove = MapLifecycleTracker::s_copyCount;
        gp::Map<MapLifecycleTracker, MapLifecycleTracker> moved(std::move(copied));
        EXPECT_EQ(MapLifecycleTracker::s_copyCount, copiesBeforeMove);
        EXPECT_TRUE(copied.isEmpty());
        EXPECT_EQ(moved.size(), 64u);

        // Self-assignment must be safe and preserve all elements.
        gp::Map<MapLifecycleTracker, MapLifecycleTracker>& selfRef = moved;
        moved = selfRef;
        EXPECT_EQ(moved.size(), 64u);

        // Trigger tombstone drop with non-trivial keys and values.
        for (gp::Int32 i = 0; i < 40; ++i)
        {
            EXPECT_TRUE(moved.erase(MapLifecycleTracker(i)));
        }
        EXPECT_TRUE(moved.rehash(moved.capacity()));
        EXPECT_EQ(moved.size(), 24u);
    }

    EXPECT_EQ(MapLifecycleTracker::s_constructCount, MapLifecycleTracker::s_destructCount);
}

TEST(MapLifecycleTest, MoveOnlyNonAssignableKeysAndValues)
{
    MoveOnlyNonAssignable::s_liveCount = 0;
    {
        gp::Map<MoveOnlyNonAssignable, MoveOnlyNonAssignable> map;
        for (gp::Int32 i = 0; i < 80; ++i)
        {
            const gp::Pair<gp::Map<MoveOnlyNonAssignable, MoveOnlyNonAssignable>::Iterator, bool> res =
                map.tryEmplace(MoveOnlyNonAssignable(i), i * 5);
            EXPECT_TRUE(res.second);
        }
        EXPECT_EQ(map.size(), 80u);

        // Churn to exercise dropDeletesWithoutResize() swapSlots() on non-assignable move-only slots.
        for (gp::Int32 i = 0; i < 50; ++i)
        {
            EXPECT_TRUE(map.erase(MoveOnlyNonAssignable(i)));
        }
        for (gp::Int32 i = 100; i < 200; ++i)
        {
            (void)map.tryEmplace(MoveOnlyNonAssignable(i), i * 5);
            EXPECT_TRUE(map.erase(MoveOnlyNonAssignable(i)));
        }

        for (gp::Int32 i = 50; i < 80; ++i)
        {
            const MoveOnlyNonAssignable* const val = map.findPtr(MoveOnlyNonAssignable(i));
            ASSERT_NE(val, nullptr);
            EXPECT_EQ(val->value, i * 5);
        }

        gp::Map<gp::UniquePtr<gp::Int32>, gp::UniquePtr<gp::Int32>> ptrMap;
        gp::UniquePtr<gp::Int32> keyPtr = gp::makeUnique<gp::Int32>(7);
        const gp::Int32* const rawKey = keyPtr.get();
        (void)ptrMap.tryEmplace(std::move(keyPtr), gp::makeUnique<gp::Int32>(77));
        EXPECT_EQ(ptrMap.size(), 1u);
        EXPECT_EQ(ptrMap.begin().key().get(), rawKey);
        EXPECT_EQ(*ptrMap.begin().value(), 77);
    }
    EXPECT_EQ(MoveOnlyNonAssignable::s_liveCount, 0);
}

TEST(MapLifecycleTest, SelfAliasingInsertDuringRehash)
{
    gp::Map<gp::String, gp::String> map;
    (void)map.reserve(14u);
    for (gp::Int32 i = 0; i < 14; ++i)
    {
        gp::String key("k_");
        key.append(1u, static_cast<char>('a' + i));
        gp::String val("long_heap_allocated_value_string_to_bypass_sso_");
        val.append(1u, static_cast<char>('A' + i));
        (void)map.insert(std::move(key), std::move(val));
    }

    // Next insertion triggers rehash; pass a reference directly inside map's own slot storage.
    ASSERT_EQ(map.growthLeft(), 0u);
    const gp::String& aliasedValue = map.at("k_a");
    const gp::Pair<gp::Map<gp::String, gp::String>::Iterator, bool> res =
        map.insert(gp::String("k_trigger_rehash"), aliasedValue);

    EXPECT_TRUE(res.second);
    EXPECT_EQ(res.first.value(), gp::StringView("long_heap_allocated_value_string_to_bypass_sso_A"));
    EXPECT_EQ(map.at("k_a"), gp::StringView("long_heap_allocated_value_string_to_bypass_sso_A"));
}

// =====================================================================================================================
// 8. Engine Allocators (Scratch, Polymorphic, Inline, Fixed), Alignment & Engine Keys
// =====================================================================================================================

TEST(MapAllocatorTest, ScratchPolymorphicInlineAndFixedMaps)
{
    // 1. ThreadScratchAllocator
    {
        gp::memory::ScopedScratchMark scratchMark;
        gp::ScratchMap<gp::Int32, gp::Int32> scratchMap;
        for (gp::Int32 i = 0; i < 64; ++i)
        {
            (void)scratchMap.insert(i, i * 2);
        }
        EXPECT_EQ(scratchMap.size(), 64u);
        EXPECT_EQ(scratchMap.at(31), 62);
    }

    // 2. PolymorphicAllocator backed by LinearAllocator
    {
        gp::memory::LinearAllocator arena(64u * 1024u);
        gp::memory::PolymorphicAllocator polyAlloc(&arena);
        gp::PolymorphicMap<gp::Int32, gp::Int32> polyMap(polyAlloc);
        for (gp::Int32 i = 0; i < 100; ++i)
        {
            (void)polyMap.insert(i, i * 4);
        }
        EXPECT_EQ(polyMap.size(), 100u);
        EXPECT_EQ(polyMap.at(99), 396);
        EXPECT_GT(arena.getUsedBytes(), 0u);
    }

    // 3. InlineMap: stays inline for small counts, spills to heap on growth, safe move/copy.
    {
        gp::InlineMap<gp::Int32, gp::Int32, 512u> inlineMap;
        for (gp::Int32 i = 0; i < 10; ++i)
        {
            (void)inlineMap.insert(i, i + 10);
        }
        EXPECT_EQ(inlineMap.size(), 10u);

        gp::InlineMap<gp::Int32, gp::Int32, 512u> movedInline(std::move(inlineMap));
        EXPECT_TRUE(inlineMap.isEmpty());
        EXPECT_EQ(movedInline.size(), 10u);
        EXPECT_EQ(movedInline.at(9), 19);

        for (gp::Int32 i = 10; i < 128; ++i)
        {
            (void)movedInline.insert(i, i + 10);
        }
        EXPECT_EQ(movedInline.size(), 128u);
        EXPECT_EQ(movedInline.at(127), 137);
    }

    // 4. FixedMap: never hits heap, gracefully reports failure on overflow without losing data.
    {
        gp::FixedMap<gp::Int32, gp::Int32, 256u> fixedMap;
        gp::Int32 inserted = 0;
        for (gp::Int32 i = 0; i < 64; ++i)
        {
            const gp::Pair<gp::FixedMap<gp::Int32, gp::Int32, 256u>::Iterator, bool> res = fixedMap.insert(i, i * 10);
            if (!res.second)
            {
                break;
            }
            ++inserted;
        }

        EXPECT_GT(inserted, 0);
        EXPECT_LT(inserted, 64);
        EXPECT_EQ(fixedMap.size(), static_cast<gp::USize>(inserted));

        for (gp::Int32 i = 0; i < inserted; ++i)
        {
            ASSERT_NE(fixedMap.findPtr(i), nullptr);
            EXPECT_EQ(*fixedMap.findPtr(i), i * 10);
        }

        // Erasing and reinserting inside full FixedMap must reclaim tombstones in-place!
        EXPECT_TRUE(fixedMap.erase(0));
        const gp::Pair<gp::FixedMap<gp::Int32, gp::Int32, 256u>::Iterator, bool> reuseRes =
            fixedMap.insert(9999, 99990);
        EXPECT_TRUE(reuseRes.second);
        EXPECT_EQ(fixedMap.at(9999), 99990);
    }
}

TEST(MapAlignmentAndEngineTypesTest, OverAlignedValuesAndNameKeys)
{
    gp::Map<gp::Name, CacheLineAlignedValue> map;
    const gp::Name heroName("Hero_01");
    const gp::Name bossName("Boss_99");

    (void)map.insert(heroName, CacheLineAlignedValue{ 1u, 2u });
    (void)map.insert(bossName, CacheLineAlignedValue{ 3u, 4u });

    const CacheLineAlignedValue* const heroPtr = map.findPtr(heroName);
    ASSERT_NE(heroPtr, nullptr);
    EXPECT_EQ(reinterpret_cast<gp::UIntPtr>(heroPtr) % 64u, 0u);
    EXPECT_EQ(heroPtr->a, 1u);
    EXPECT_EQ(heroPtr->b, 2u);

    const CacheLineAlignedValue* const bossPtr = map.findPtr(bossName);
    ASSERT_NE(bossPtr, nullptr);
    EXPECT_EQ(reinterpret_cast<gp::UIntPtr>(bossPtr) % 64u, 0u);
    EXPECT_EQ(bossPtr->a, 3u);
    EXPECT_EQ(bossPtr->b, 4u);
}

// =====================================================================================================================
// 9. Self-Critique Regression Tests (SSO Aliasing, Overflow Rehash, Stateful Swap, ByHash, Multi-Arg, Relocatability)
// =====================================================================================================================

namespace
{

struct MultiArgPayload
{
    gp::Int32 x{ 0 };
    gp::Int32 y{ 0 };
    gp::Int32 z{ 0 };

    MultiArgPayload(const gp::Int32 inX, const gp::Int32 inY, const gp::Int32 inZ) noexcept
        : x(inX)
        , y(inY)
        , z(inZ)
    {}
};

struct SeededIntHash
{
    gp::UInt64 seed{ 0ULL };

    [[nodiscard]] gp::UInt64 operator()(const gp::Int32 key) const noexcept
    {
        return gp::hashing::hashOf(static_cast<gp::UInt64>(key) ^ seed);
    }
};

}   // namespace

TEST(MapSelfCritiqueTest, SsoStringViewAliasingDuringRehashIsSafe)
{
    gp::Map<gp::String, gp::Int32> map;
    (void)map.reserve(14u);
    for (gp::Int32 i = 0; i < 14; ++i)
    {
        // Short strings (<= 22 chars) stay inline in SSO inside m_slots!
        gp::String key("sso_key_");
        key.append(1u, static_cast<char>('a' + i));
        (void)map.insert(std::move(key), i);
    }

    ASSERT_EQ(map.growthLeft(), 0u);
    // Create a StringView whose data() points directly inside an SSO buffer inside m_slots.
    const gp::StringView ssoPrefix = map.find("sso_key_a").key().view().substr(0u, 7u);
    const gp::Pair<gp::Map<gp::String, gp::Int32>::Iterator, bool> res = map.tryEmplace(ssoPrefix, 777);

    EXPECT_TRUE(res.second);
    EXPECT_EQ(res.first.key(), gp::StringView("sso_key"));
    EXPECT_EQ(res.first.value(), 777);
    EXPECT_EQ(map.at("sso_key_a"), 0);
}

TEST(MapSelfCritiqueTest, RehashOverflowFailsGracefullyAndPreservesData)
{
    gp::Map<gp::Int32, gp::Int32> map(
        {
          { 1, 10 },
          { 2, 20 }
    }
    );
    EXPECT_FALSE(map.rehash(gp::NumericLimits<gp::USize>::max()));
    EXPECT_EQ(map.size(), 2u);
    EXPECT_EQ(map.at(1), 10);
    EXPECT_EQ(map.at(2), 20);
}

TEST(MapSelfCritiqueTest, StatefulHasherInlineMapSwapDoesNotDoubleSwapHasher)
{
    using SeededInlineMap = gp::InlineMap<gp::Int32, gp::Int32, 512u, SeededIntHash>;
    SeededInlineMap mapA(14u, SeededIntHash{ 0x1111ULL });
    SeededInlineMap mapB(14u, SeededIntHash{ 0x9999ULL });

    (void)mapA.insert(1, 100);
    (void)mapA.insert(2, 200);
    (void)mapB.insert(3, 300);

    mapA.swap(mapB);

    EXPECT_EQ(mapA.getHash().seed, 0x9999ULL);
    EXPECT_EQ(mapB.getHash().seed, 0x1111ULL);
    EXPECT_EQ(mapA.size(), 1u);
    EXPECT_EQ(mapA.at(3), 300);
    EXPECT_EQ(mapB.size(), 2u);
    EXPECT_EQ(mapB.at(1), 100);
    EXPECT_EQ(mapB.at(2), 200);

    // Copy construction of non-copyable SBO allocator maps must also work cleanly.
    const SeededInlineMap copyB(mapB);
    EXPECT_EQ(copyB.size(), 2u);
    EXPECT_EQ(copyB.at(1), 100);
    EXPECT_EQ(copyB.at(2), 200);
}

TEST(MapSelfCritiqueTest, PrecomputedHashLookupHeterogeneousFindOrAddAndMultiArgEmplace)
{
    gp::Map<gp::String, gp::Int32> map;
    (void)map.insert(gp::String("texture_diffuse"), 42);

    const gp::StringView query("texture_diffuse");
    const gp::UInt64 preHash = map.getHash()(query);

    EXPECT_TRUE(map.containsByHash(preHash, query));
    ASSERT_NE(map.findPtrByHash(preHash, query), nullptr);
    EXPECT_EQ(*map.findPtrByHash(preHash, query), 42);
    EXPECT_EQ(map.findByHash(preHash, query).value(), 42);

    const gp::Map<gp::String, gp::Int32>& constMap = map;
    EXPECT_EQ(constMap.findByHash(preHash, query).value(), 42);
    ASSERT_NE(constMap.findPtrByHash(preHash, query), nullptr);

    gp::Int32& addedDefault = map.findOrAdd(gp::StringView("texture_specular"));
    EXPECT_EQ(addedDefault, 0);
    addedDefault = 88;
    EXPECT_EQ(map.at("texture_specular"), 88);

    gp::Int32& addedExplicit = map.findOrAdd(gp::StringView("texture_emissive"), 99);
    EXPECT_EQ(addedExplicit, 99);

    gp::Map<gp::Int32, MultiArgPayload> multiMap;
    const gp::Pair<gp::Map<gp::Int32, MultiArgPayload>::Iterator, bool> empRes = multiMap.tryEmplace(7, 1, 2, 3);
    EXPECT_TRUE(empRes.second);
    EXPECT_EQ(empRes.first.value().x, 1);
    EXPECT_EQ(empRes.first.value().y, 2);
    EXPECT_EQ(empRes.first.value().z, 3);

    // Erasing the sole element via erase(begin()) must return end().
    const gp::Map<gp::Int32, MultiArgPayload>::Iterator afterErase = multiMap.erase(multiMap.begin());
    EXPECT_EQ(afterErase, multiMap.end());
    EXPECT_TRUE(multiMap.isEmpty());
}

TEST(MapSelfCritiqueTest, RelocatabilityTraitsMatchAllocatorStorageSemantics)
{
    static_assert(gp::concepts::IsRelocatable<gp::Map<gp::Int32, gp::Int32>>, "Stateless gp::Map must be relocatable.");
    static_assert(gp::concepts::IsRelocatable<gp::ScratchMap<gp::Int32, gp::Int32>>, "ScratchMap must be relocatable.");
    static_assert(
        !gp::concepts::IsRelocatable<gp::InlineMap<gp::Int32, gp::Int32, 256u>>,
        "InlineMap must NOT be relocatable due to embedded SBO buffer."
    );
    static_assert(
        !gp::concepts::IsRelocatable<gp::FixedMap<gp::Int32, gp::Int32, 256u>>,
        "FixedMap must NOT be relocatable due to embedded fixed buffer."
    );

    // Vector of gp::Map exercises bitwise relocation across Vector growth!
    gp::Vector<gp::Map<gp::Int32, gp::Int32>> buckets;
    for (gp::Int32 i = 0; i < 16; ++i)
    {
        gp::Map<gp::Int32, gp::Int32> m;
        (void)m.insert(i, i * 10);
        buckets.pushBack(std::move(m));
    }
    for (gp::Int32 i = 0; i < 16; ++i)
    {
        EXPECT_EQ(buckets[static_cast<gp::USize>(i)].at(i), i * 10);
    }
}

TEST(MapSelfCritiqueTest, ReserveOverflowFixedCopyPeakMemoryAndCStringHeterogeneous)
{
    gp::Map<gp::String, gp::Int32> map;
    map["hero"] = 10;
    EXPECT_FALSE(map.reserve(gp::NumericLimits<gp::USize>::max()));
    EXPECT_EQ(map.size(), 1u);
    EXPECT_EQ(map.at("hero"), 10);

    EXPECT_TRUE(map.tryEmplace("npc", 20).second);
    EXPECT_FALSE(map.insertOrAssign("npc", 25).second);
    EXPECT_EQ(map.findOrAdd("boss", 99), 99);
    EXPECT_EQ(map.at("npc"), 25);

    // FixedMap copy-assignment resets old buffer before reserving larger target so peak memory stays within budget!
    // 15-slot table = 152 B; 31-slot table = 296 B; 152 + 296 = 448 B > 384 B, so dst=src only fits by resetting first!
    gp::FixedMap<gp::Int32, gp::Int32, 384u> dst;
    (void)dst.insert(1, 100);

    gp::FixedMap<gp::Int32, gp::Int32, 384u> src;
    ASSERT_TRUE(src.reserve(20u));
    for (gp::Int32 i = 0; i < 20; ++i)
    {
        (void)src.insert(i, i * 10);
    }
    const gp::USize srcSize = src.size();
    ASSERT_EQ(srcSize, 20u);

    dst = src;
    EXPECT_EQ(dst.size(), srcSize);
    EXPECT_EQ(dst, src);
}

}   // namespace gp::tests
