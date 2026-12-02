// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/handles/SlotMap.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/handles/Handle.hpp"
#include "containers/maps/Map.hpp"
#include "hashing/HashOf.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/PolymorphicAllocator.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include <gtest/gtest.h>
#include <type_traits>
#include <utility>

namespace gp::tests
{

namespace
{

struct ShaderTag
{};

struct PipelineTag
{};

struct SlotLifecycleTracker
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_copyCount{ 0 };
    static inline gp::Int32 s_moveCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void reset() noexcept
    {
        s_constructCount = 0;
        s_copyCount = 0;
        s_moveCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 id{ 0 };

    SlotLifecycleTracker() noexcept
        : id(0)
    {
        ++s_constructCount;
    }

    explicit SlotLifecycleTracker(const gp::Int32 inId) noexcept
        : id(inId)
    {
        ++s_constructCount;
    }

    SlotLifecycleTracker(const SlotLifecycleTracker& other) noexcept
        : id(other.id)
    {
        ++s_copyCount;
    }

    SlotLifecycleTracker(SlotLifecycleTracker&& other) noexcept
        : id(other.id)
    {
        other.id = -1;
        ++s_moveCount;
    }

    SlotLifecycleTracker& operator=(const SlotLifecycleTracker& other) noexcept
    {
        id = other.id;
        ++s_copyCount;
        return *this;
    }

    SlotLifecycleTracker& operator=(SlotLifecycleTracker&& other) noexcept
    {
        id = other.id;
        other.id = -1;
        ++s_moveCount;
        return *this;
    }

    ~SlotLifecycleTracker() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const SlotLifecycleTracker& other) const noexcept
    {
        return id == other.id;
    }
};

constexpr bool testConstexprHandleOps() noexcept
{
    const Handle<ShaderTag> invalidHandle{};
    if (invalidHandle.isValid() || static_cast<bool>(invalidHandle))
    {
        return false;
    }

    Handle<ShaderTag> validHandle{ 42u, 7u };
    if (!validHandle.isValid() || !static_cast<bool>(validHandle))
    {
        return false;
    }

    const gp::UInt64 packed = validHandle.pack();
    const Handle<ShaderTag> unpacked = Handle<ShaderTag>::unpack(packed);
    if (unpacked != validHandle)
    {
        return false;
    }

    validHandle.invalidate();
    return !validHandle.isValid() && validHandle == Handle<ShaderTag>::invalid();
}

static_assert(testConstexprHandleOps(), "gp::Handle constexpr operations failed.");
static_assert(!std::is_same_v<Handle<ShaderTag>, Handle<PipelineTag>>, "Distinct handle tags must be distinct types.");
static_assert(
    !std::is_convertible_v<Handle<ShaderTag>, Handle<PipelineTag>>, "Distinct handle tags must not be convertible."
);

}   // namespace

TEST(SlotMapHandleTest, PackUnpackHashAndMapKey)
{
    const Handle<ShaderTag> handleA{ 3u, 1u };
    const Handle<ShaderTag> handleB{ 3u, 3u };
    const Handle<ShaderTag> handleC{ 4u, 1u };

    EXPECT_TRUE(handleA.isValid());
    EXPECT_EQ(Handle<ShaderTag>::unpack(handleA.pack()), handleA);
    EXPECT_NE(handleA, handleB);
    EXPECT_LT(handleA, handleB);
    EXPECT_LT(handleB, handleC);
    EXPECT_NE(handleA.hash(), handleB.hash());
    EXPECT_NE(gp::hashing::hashOf(handleA), gp::hashing::hashOf(handleC));

    gp::Map<Handle<ShaderTag>, gp::Int32> lookup;
    lookup.insert(handleA, 100);
    lookup.insert(handleB, 200);

    const auto itA = lookup.find(handleA);
    const auto itB = lookup.find(handleB);
    ASSERT_NE(itA, lookup.end());
    ASSERT_NE(itB, lookup.end());
    EXPECT_EQ(itA->second, 100);
    EXPECT_EQ(itB->second, 200);
    EXPECT_EQ(lookup.find(handleC), lookup.end());
}

TEST(SlotMapTest, DefaultConstructedIsEmpty)
{
    SlotMap<gp::Int32, ShaderTag> map;

    EXPECT_TRUE(map.isEmpty());
    EXPECT_EQ(map.size(), 0u);
    EXPECT_EQ(map.capacity(), 0u);
    EXPECT_EQ(map.slotCapacity(), 0u);
    EXPECT_EQ(map.data(), nullptr);
    EXPECT_FALSE(map.isValid(Handle<ShaderTag>::invalid()));
    EXPECT_EQ(map.get(Handle<ShaderTag>::invalid()), nullptr);
    EXPECT_FALSE(map.erase(Handle<ShaderTag>::invalid()));
}

TEST(SlotMapTest, InsertLookupAndMutate)
{
    SlotMap<gp::Int32, ShaderTag> map;

    const Handle<ShaderTag> h0 = map.insert(10);
    const Handle<ShaderTag> h1 = map.emplace(20);
    const Handle<ShaderTag> h2 = map.insert(30);

    ASSERT_TRUE(h0.isValid());
    ASSERT_TRUE(h1.isValid());
    ASSERT_TRUE(h2.isValid());
    EXPECT_EQ(map.size(), 3u);
    EXPECT_FALSE(map.isEmpty());

    ASSERT_NE(map.get(h0), nullptr);
    ASSERT_NE(map.get(h1), nullptr);
    ASSERT_NE(map.get(h2), nullptr);
    EXPECT_EQ(*map.get(h0), 10);
    EXPECT_EQ(*map.get(h1), 20);
    EXPECT_EQ(*map.get(h2), 30);

    map[h1] = 200;
    EXPECT_EQ(*map.get(h1), 200);

    const SlotMap<gp::Int32, ShaderTag>& constMap = map;
    ASSERT_NE(constMap.get(h1), nullptr);
    EXPECT_EQ(constMap[h1], 200);
    EXPECT_TRUE(constMap.contains(h1));
}

TEST(SlotMapTest, EraseRejectsStaleAndDoubleErase)
{
    SlotMap<gp::Int32, ShaderTag> map;

    const Handle<ShaderTag> h0 = map.insert(11);
    const Handle<ShaderTag> h1 = map.insert(22);
    const Handle<ShaderTag> h2 = map.insert(33);

    EXPECT_TRUE(map.erase(h1));
    EXPECT_EQ(map.size(), 2u);
    EXPECT_FALSE(map.isValid(h1));
    EXPECT_FALSE(map.contains(h1));
    EXPECT_EQ(map.get(h1), nullptr);
    EXPECT_FALSE(map.erase(h1));

    // Surviving handles remain intact after swap-erase.
    ASSERT_NE(map.get(h0), nullptr);
    ASSERT_NE(map.get(h2), nullptr);
    EXPECT_EQ(*map.get(h0), 11);
    EXPECT_EQ(*map.get(h2), 33);

    // Crafted handles with even generation or out-of-range indices are rejected.
    const Handle<ShaderTag> bogusEvenGen{ h1.index, h1.generation + 1u };
    const Handle<ShaderTag> outOfBounds{ 9999u, 1u };
    EXPECT_FALSE(map.isValid(bogusEvenGen));
    EXPECT_FALSE(map.isValid(outOfBounds));
    EXPECT_EQ(map.get(bogusEvenGen), nullptr);
    EXPECT_EQ(map.get(outOfBounds), nullptr);
}

TEST(SlotMapTest, ReuseBumpsGenerationAndRejectsOldHandle)
{
    SlotMap<gp::Int32, ShaderTag> map;

    const Handle<ShaderTag> firstHandle = map.insert(101);
    const gp::UInt32 originalIndex = firstHandle.index;
    const gp::UInt32 originalGeneration = firstHandle.generation;

    ASSERT_TRUE(map.erase(firstHandle));
    EXPECT_FALSE(map.isValid(firstHandle));

    const Handle<ShaderTag> reusedHandle = map.insert(202);
    ASSERT_TRUE(reusedHandle.isValid());
    EXPECT_EQ(reusedHandle.index, originalIndex);
    EXPECT_GT(reusedHandle.generation, originalGeneration);
    EXPECT_NE(reusedHandle, firstHandle);

    // Old handle pointing to the same slot index must remain rejected.
    EXPECT_FALSE(map.isValid(firstHandle));
    EXPECT_EQ(map.get(firstHandle), nullptr);
    EXPECT_FALSE(map.erase(firstHandle));

    // New handle resolves cleanly to the newly inserted value.
    ASSERT_NE(map.get(reusedHandle), nullptr);
    EXPECT_EQ(*map.get(reusedHandle), 202);
}

TEST(SlotMapTest, SwapEraseAcrossManyElementsPreservesAllSurvivors)
{
    constexpr gp::UInt32 kCount = 128u;
    SlotMap<gp::UInt32, ShaderTag> map;
    gp::Vector<Handle<ShaderTag>> handles;
    handles.reserve(kCount);

    for (gp::UInt32 i = 0u; i < kCount; ++i)
    {
        handles.pushBack(map.insert(i * 10u));
    }
    EXPECT_EQ(map.size(), kCount);

    // Erase all even-indexed entries.
    for (gp::UInt32 i = 0u; i < kCount; i += 2u)
    {
        EXPECT_TRUE(map.erase(handles[i]));
    }
    EXPECT_EQ(map.size(), kCount / 2u);

    // Verify every odd entry survived and every even entry is stale.
    for (gp::UInt32 i = 0u; i < kCount; ++i)
    {
        if ((i % 2u) == 0u)
        {
            EXPECT_FALSE(map.isValid(handles[i]));
            EXPECT_EQ(map.get(handles[i]), nullptr);
        }
        else
        {
            ASSERT_NE(map.get(handles[i]), nullptr);
            EXPECT_EQ(*map.get(handles[i]), i * 10u);
        }
    }

    // Re-insert into recycled slots and verify all old even handles remain rejected.
    gp::Vector<Handle<ShaderTag>> reinserted;
    for (gp::UInt32 i = 0u; i < kCount; i += 2u)
    {
        const Handle<ShaderTag> newHandle = map.insert(10000u + i);
        ASSERT_TRUE(newHandle.isValid());
        EXPECT_FALSE(map.isValid(handles[i]));
        reinserted.pushBack(newHandle);
    }

    EXPECT_EQ(map.size(), kCount);
    for (gp::USize idx = 0u; idx < reinserted.size(); ++idx)
    {
        ASSERT_NE(map.get(reinserted[idx]), nullptr);
        EXPECT_EQ(*map.get(reinserted[idx]), 10000u + static_cast<gp::UInt32>(idx * 2u));
    }
}

TEST(SlotMapTest, ClearInvalidatesPriorHandlesAcrossReuse)
{
    SlotMap<gp::Int32, ShaderTag> map;
    const Handle<ShaderTag> h0 = map.insert(1);
    const Handle<ShaderTag> h1 = map.insert(2);
    const gp::USize capBeforeClear = map.capacity();

    map.clear();
    EXPECT_TRUE(map.isEmpty());
    EXPECT_EQ(map.size(), 0u);
    EXPECT_EQ(map.capacity(), capBeforeClear);
    EXPECT_FALSE(map.isValid(h0));
    EXPECT_FALSE(map.isValid(h1));

    const Handle<ShaderTag> h2 = map.insert(3);
    const Handle<ShaderTag> h3 = map.insert(4);
    EXPECT_FALSE(map.isValid(h0));
    EXPECT_FALSE(map.isValid(h1));
    ASSERT_NE(map.get(h2), nullptr);
    ASSERT_NE(map.get(h3), nullptr);
    EXPECT_EQ(*map.get(h2), 3);
    EXPECT_EQ(*map.get(h3), 4);
}

TEST(SlotMapTest, ResetFreesBackingMemoryAndAllowsFreshInserts)
{
    SlotMap<gp::Int32, ShaderTag> map;
    const Handle<ShaderTag> h0 = map.insert(42);
    ASSERT_TRUE(map.isValid(h0));

    map.reset();
    EXPECT_TRUE(map.isEmpty());
    EXPECT_EQ(map.capacity(), 0u);
    EXPECT_EQ(map.slotCapacity(), 0u);
    EXPECT_EQ(map.data(), nullptr);
    EXPECT_FALSE(map.isValid(h0));

    const Handle<ShaderTag> h1 = map.insert(99);
    ASSERT_TRUE(h1.isValid());
    ASSERT_NE(map.get(h1), nullptr);
    EXPECT_EQ(*map.get(h1), 99);
}

TEST(SlotMapTest, ReserveAndSelfAliasingInsert)
{
    SlotMap<gp::Int32, ShaderTag> map;
    ASSERT_TRUE(map.reserve(16u));
    EXPECT_GE(map.capacity(), 16u);
    EXPECT_GE(map.slotCapacity(), 16u);

    const Handle<ShaderTag> first = map.insert(777);
    const gp::Int32* const ptrBefore = map.data();

    for (gp::UInt32 i = 1u; i < 16u; ++i)
    {
        const Handle<ShaderTag> h = map.insert(static_cast<gp::Int32>(i));
        ASSERT_TRUE(h.isValid());
    }
    EXPECT_EQ(map.data(), ptrBefore);

    // Trigger growth while inserting a reference into the map's own dense buffer.
    const gp::USize oldCapacity = map.capacity();
    while (map.size() < oldCapacity)
    {
        static_cast<void>(map.insert(1));
    }
    const Handle<ShaderTag> aliased = map.insert(map[first]);
    ASSERT_TRUE(aliased.isValid());
    ASSERT_NE(map.get(aliased), nullptr);
    EXPECT_EQ(*map.get(aliased), 777);
}

TEST(SlotMapTest, NonTrivialLifecycleZeroLeaks)
{
    SlotLifecycleTracker::reset();
    {
        SlotMap<SlotLifecycleTracker, ShaderTag> map;
        const Handle<ShaderTag> h0 = map.emplace(10);
        const Handle<ShaderTag> h1 = map.emplace(20);
        const Handle<ShaderTag> h2 = map.emplace(30);
        const Handle<ShaderTag> h3 = map.emplace(40);
        const Handle<ShaderTag> h4 = map.emplace(50);

        EXPECT_TRUE(map.erase(h1));
        EXPECT_TRUE(map.erase(h3));

        ASSERT_NE(map.get(h0), nullptr);
        ASSERT_NE(map.get(h2), nullptr);
        ASSERT_NE(map.get(h4), nullptr);
        EXPECT_EQ(map.get(h0)->id, 10);
        EXPECT_EQ(map.get(h2)->id, 30);
        EXPECT_EQ(map.get(h4)->id, 50);

        // Exercise copy and move constructors on non-trivial payloads.
        SlotMap<SlotLifecycleTracker, ShaderTag> copied(map);
        EXPECT_EQ(copied.size(), 3u);
        ASSERT_NE(copied.get(h2), nullptr);
        EXPECT_EQ(copied.get(h2)->id, 30);

        SlotMap<SlotLifecycleTracker, ShaderTag> moved(std::move(copied));
        EXPECT_TRUE(copied.isEmpty());
        EXPECT_EQ(moved.size(), 3u);
        ASSERT_NE(moved.get(h4), nullptr);
        EXPECT_EQ(moved.get(h4)->id, 50);

        map.clear();
        EXPECT_TRUE(map.isEmpty());
    }

    const gp::Int32 totalCreated =
        SlotLifecycleTracker::s_constructCount + SlotLifecycleTracker::s_copyCount + SlotLifecycleTracker::s_moveCount;
    EXPECT_EQ(SlotLifecycleTracker::s_destructCount, totalCreated);
}

TEST(SlotMapTest, MoveOnlyValueSupport)
{
    SlotMap<gp::UniquePtr<gp::Int32>, ShaderTag> map;

    const Handle<ShaderTag> h0 = map.insert(gp::makeUnique<gp::Int32>(100));
    const Handle<ShaderTag> h1 = map.insert(gp::makeUnique<gp::Int32>(200));
    const Handle<ShaderTag> h2 = map.insert(gp::makeUnique<gp::Int32>(300));

    ASSERT_TRUE(map.erase(h0));
    EXPECT_EQ(map.size(), 2u);

    ASSERT_NE(map.get(h1), nullptr);
    ASSERT_NE(map.get(h2), nullptr);
    EXPECT_EQ(**map.get(h1), 200);
    EXPECT_EQ(**map.get(h2), 300);
}

TEST(SlotMapTest, DenseIterationAndForEachConsistency)
{
    SlotMap<gp::Int32, ShaderTag> map;
    const Handle<ShaderTag> h0 = map.insert(1);
    const Handle<ShaderTag> h1 = map.insert(2);
    const Handle<ShaderTag> h2 = map.insert(3);
    const Handle<ShaderTag> h3 = map.insert(4);
    ASSERT_TRUE(map.erase(h1));

    const gp::ConstVectorView<gp::Int32> view = map.values();
    EXPECT_EQ(view.size(), 3u);

    gp::Int32 rangeSum = 0;
    for (const gp::Int32 val: map)
    {
        rangeSum += val;
    }
    EXPECT_EQ(rangeSum, 1 + 3 + 4);

    gp::Int32 forEachSum = 0;
    gp::UInt32 visitCount = 0u;
    map.forEach(
        [&map, &forEachSum, &visitCount](const Handle<ShaderTag> handle, const gp::Int32& value) -> void
    {
        ASSERT_TRUE(map.isValid(handle));
        ASSERT_NE(map.get(handle), nullptr);
        EXPECT_EQ(*map.get(handle), value);
        forEachSum += value;
        ++visitCount;
    }
    );
    EXPECT_EQ(visitCount, 3u);
    EXPECT_EQ(forEachSum, 8);

    for (gp::UInt32 denseIdx = 0u; denseIdx < static_cast<gp::UInt32>(map.size()); ++denseIdx)
    {
        const Handle<ShaderTag> h = map.handleAtDenseIndex(denseIdx);
        ASSERT_TRUE(map.isValid(h));
        EXPECT_EQ(*map.get(h), map.data()[denseIdx]);
    }
    EXPECT_FALSE(map.handleAtDenseIndex(99u).isValid());

    static_cast<void>(h0);
    static_cast<void>(h2);
    static_cast<void>(h3);
}

TEST(SlotMapTest, ZeroHeapArenaModeWithLinearAllocator)
{
    alignas(64) gp::Byte backingBuffer[16384]{};
    gp::memory::LinearAllocator arena(backingBuffer, sizeof(backingBuffer), "SlotMapArenaTest");
    const gp::memory::PolymorphicAllocator polyAlloc(arena);

    {
        PolymorphicSlotMap<gp::UInt64, ShaderTag> arenaMap(polyAlloc);
        ASSERT_TRUE(arenaMap.reserve(64u));

        EXPECT_GT(arena.getUsedBytes(), 0u);
        EXPECT_TRUE(arena.owns(arenaMap.data()));

        gp::Vector<Handle<ShaderTag>> handles;
        for (gp::UInt64 i = 0u; i < 64u; ++i)
        {
            const Handle<ShaderTag> h = arenaMap.insert(i * 3u);
            ASSERT_TRUE(h.isValid());
            handles.pushBack(h);
        }

        // All allocations remained inside the external stack buffer with zero heap fallback.
        EXPECT_TRUE(arena.owns(arenaMap.data()));

        for (gp::USize i = 0u; i < handles.size(); i += 3u)
        {
            EXPECT_TRUE(arenaMap.erase(handles[i]));
        }

        // Reuse freed slots without consuming additional arena bytes.
        const gp::USize bytesBeforeReuse = arena.getUsedBytes();
        for (gp::USize i = 0u; i < handles.size(); i += 3u)
        {
            const Handle<ShaderTag> reused = arenaMap.insert(9000u + static_cast<gp::UInt64>(i));
            ASSERT_TRUE(reused.isValid());
            EXPECT_FALSE(arenaMap.isValid(handles[i]));
        }
        EXPECT_EQ(arena.getUsedBytes(), bytesBeforeReuse);
    }

    // Verify graceful OOM handling when a tiny fixed linear arena is exhausted.
    alignas(64) gp::Byte tinyBuffer[128]{};
    gp::memory::LinearAllocator tinyArena(tinyBuffer, sizeof(tinyBuffer), "TinySlotMapArena");
    PolymorphicSlotMap<gp::UInt64, ShaderTag> boundedMap(gp::memory::PolymorphicAllocator{ tinyArena });

    bool hitArenaLimit = false;
    for (gp::UInt64 i = 0u; i < 64u; ++i)
    {
        const Handle<ShaderTag> h = boundedMap.insert(i);
        if (!h.isValid())
        {
            hitArenaLimit = true;
            break;
        }
    }
    EXPECT_TRUE(hitArenaLimit);
}

TEST(SlotMapTest, SwapExchangesStateCleanly)
{
    SlotMap<gp::Int32, ShaderTag> mapA;
    SlotMap<gp::Int32, ShaderTag> mapB;

    const Handle<ShaderTag> hA = mapA.insert(10);
    const Handle<ShaderTag> hB = mapB.insert(20);
    const Handle<ShaderTag> hB2 = mapB.insert(30);

    mapA.swap(mapB);

    EXPECT_EQ(mapA.size(), 2u);
    EXPECT_EQ(mapB.size(), 1u);
    ASSERT_NE(mapA.get(hB), nullptr);
    ASSERT_NE(mapA.get(hB2), nullptr);
    EXPECT_EQ(*mapA.get(hB), 20);
    EXPECT_EQ(*mapA.get(hB2), 30);
    ASSERT_NE(mapB.get(hA), nullptr);
    EXPECT_EQ(*mapB.get(hA), 10);
}

}   // namespace gp::tests
