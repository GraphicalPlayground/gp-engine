// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/sets/MultiSet.hpp"
#include "containers/arrays/Vector.hpp"            // IWYU pragma: keep
#include "containers/strings/FixedString.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"           // IWYU pragma: keep
#include "memory/allocators/LinearAllocator.hpp"   // IWYU pragma: keep
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include <gtest/gtest.h>

namespace gp::tests
{

namespace
{

struct MultiSetLifecycleTracker
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void resetCounts() noexcept
    {
        s_constructCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 id{ 0 };

    explicit MultiSetLifecycleTracker(const gp::Int32 inId = 0) noexcept
        : id(inId)
    {
        ++s_constructCount;
    }

    MultiSetLifecycleTracker(const MultiSetLifecycleTracker& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
    }

    MultiSetLifecycleTracker(MultiSetLifecycleTracker&& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
        other.id = -1;
    }

    ~MultiSetLifecycleTracker() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const MultiSetLifecycleTracker& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

struct MultiSetConstantHash
{
    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return 0x55AA55AA55AA55AAULL;
    }
};

static_assert(gp::concepts::IsRelocatable<gp::MultiSet<gp::Int32>>, "gp::MultiSet must be relocatable.");
static_assert(!gp::concepts::IsRelocatable<gp::FixedMultiSet<gp::Int32, 256u>>, "FixedMultiSet is not relocatable.");

}   // namespace

TEST(MultiSetTest, DefaultConstruction_ZeroAllocationAndEmptyState)
{
    gp::MultiSet<gp::Int32> ms;
    EXPECT_TRUE(ms.isEmpty());
    EXPECT_EQ(ms.size(), 0u);
    EXPECT_EQ(ms.capacity(), 0u);
    EXPECT_EQ(ms.getAllocatedSize(), 0u);
    EXPECT_EQ(ms.begin(), ms.end());
    EXPECT_EQ(ms.find(1), ms.end());
    EXPECT_EQ(ms.findPtr(1), nullptr);
    EXPECT_FALSE(ms.contains(1));
    EXPECT_EQ(ms.count(1), 0u);
    EXPECT_FALSE(ms.eraseOne(1));
    EXPECT_EQ(ms.eraseAll(1), 0u);
}

TEST(MultiSetTest, DuplicatesInsertUniqueEmplaceForEachKeyAndFindAll)
{
    gp::MultiSet<gp::Int32> ms{ 10, 20, 10, 30, 10 };
    EXPECT_EQ(ms.size(), 5u);
    EXPECT_EQ(ms.count(10), 3u);
    EXPECT_EQ(ms.count(20), 1u);
    EXPECT_EQ(ms.count(99), 0u);

    const gp::MultiSet<gp::Int32>::InsertUniqueResult dupUnique = ms.insertUnique(10);
    EXPECT_FALSE(dupUnique.second);
    EXPECT_EQ(ms.count(10), 3u);

    const gp::MultiSet<gp::Int32>::InsertUniqueResult freshUnique = ms.insertUnique(40);
    EXPECT_TRUE(freshUnique.second);
    EXPECT_EQ(ms.count(40), 1u);

    (void)ms.emplace(20);
    EXPECT_EQ(ms.count(20), 2u);

    gp::Int32 visitedSum = 0;
    const gp::USize visited = ms.forEachKey(
        10,
        [&visitedSum](const gp::Int32 val) noexcept -> void
    {
        visitedSum += val;
    }
    );
    EXPECT_EQ(visited, 3u);
    EXPECT_EQ(visitedSum, 30);

    gp::Vector<gp::Int32> allTens;
    EXPECT_EQ(ms.findAll(10, allTens), 3u);
    ASSERT_EQ(allTens.size(), 3u);
    EXPECT_EQ(allTens[0], 10);
    EXPECT_EQ(allTens[1], 10);
    EXPECT_EQ(allTens[2], 10);
}

TEST(MultiSetTest, EraseOneEraseAllEraseIfAndSelfAliasingEraseAll)
{
    gp::MultiSet<gp::Int32> ms{ 1, 1, 1, 2, 2, 3, 4 };

    EXPECT_TRUE(ms.eraseOne(1));
    EXPECT_EQ(ms.count(1), 2u);
    EXPECT_TRUE(ms.removeOne(2));
    EXPECT_EQ(ms.count(2), 1u);

    // Self-aliasing eraseAll referencing an element stored inside the container
    const gp::MultiSet<gp::Int32>::Iterator itOne = ms.find(1);
    ASSERT_NE(itOne, ms.end());
    EXPECT_EQ(ms.eraseAll(*itOne), 2u);
    EXPECT_FALSE(ms.contains(1));

    (void)ms.insert(7);
    (void)ms.insert(7);
    EXPECT_EQ(ms.removeAll(7), 2u);
    EXPECT_EQ(ms.count(7), 0u);

    const gp::USize removedEven = ms.eraseIf(
        [](const gp::Int32 v) noexcept -> bool
    {
        return (v % 2) == 0;
    }
    );
    EXPECT_EQ(removedEven, 2u);
    EXPECT_EQ(ms.size(), 1u);
    EXPECT_TRUE(ms.contains(3));
}

TEST(MultiSetTest, HeterogeneousLookupPrecomputedHashAndPrefetch)
{
    gp::MultiSet<gp::String> ms;
    (void)ms.insert(gp::String("tag_solid"));
    (void)ms.insert(gp::StringView("tag_solid"));
    (void)ms.insert("tag_transparent");

    const gp::StringView solidView("tag_solid");
    const gp::UInt64 solidHash = ms.getHash()(solidView);

    ms.prefetch(solidView);
    ms.prefetchByHash(solidHash);

    EXPECT_EQ(ms.count(solidView), 2u);
    EXPECT_TRUE(ms.containsByHash(solidHash, solidView));
    ASSERT_NE(ms.findByHash(solidHash, solidView), ms.end());
    ASSERT_NE(ms.findPtrByHash(solidHash, solidView), nullptr);

    (void)ms.insertByHash(solidHash, solidView);
    EXPECT_EQ(ms.count(solidView), 3u);

    EXPECT_TRUE(ms.eraseOneByHash(solidHash, solidView));
    EXPECT_EQ(ms.count(solidView), 2u);

    EXPECT_EQ(ms.eraseAllByHash(solidHash, solidView), 2u);
    EXPECT_EQ(ms.count(solidView), 0u);
    EXPECT_EQ(ms.size(), 1u);
}

TEST(MultiSetTest, MergeEqualityCopyMoveSwapAndCollisions)
{
    gp::MultiSet<gp::Int32, MultiSetConstantHash> a{ 1, 1, 2 };
    gp::MultiSet<gp::Int32, MultiSetConstantHash> b{ 2, 1, 1 };
    gp::MultiSet<gp::Int32, MultiSetConstantHash> c{ 1, 2, 2 };

    EXPECT_EQ(a, b);
    EXPECT_NE(a, c);

    gp::MultiSet<gp::Int32, MultiSetConstantHash> src{ 2, 3, 3 };
    a.merge(src);
    EXPECT_TRUE(src.isEmpty());
    EXPECT_EQ(a.size(), 6u);
    EXPECT_EQ(a.count(1), 2u);
    EXPECT_EQ(a.count(2), 2u);
    EXPECT_EQ(a.count(3), 2u);

    gp::MultiSet<gp::Int32, MultiSetConstantHash> copy(a);
    EXPECT_EQ(copy, a);

    gp::MultiSet<gp::Int32, MultiSetConstantHash> moved(std::move(copy));
    EXPECT_EQ(moved, a);
    EXPECT_TRUE(copy.isEmpty());

    moved.swap(c);
    EXPECT_EQ(moved.size(), 3u);
    EXPECT_EQ(c.size(), 6u);
}

TEST(MultiSetTest, LifecycleAndAllocatorAliases)
{
    MultiSetLifecycleTracker::resetCounts();
    {
        gp::MultiSet<MultiSetLifecycleTracker> ms;
        for (gp::Int32 i = 0; i < 40; ++i)
        {
            (void)ms.emplace(i % 7);
        }
        EXPECT_EQ(ms.size(), 40u);
        EXPECT_GT(ms.eraseAll(MultiSetLifecycleTracker(0)), 0u);
        ms.clear();
        ms.reset();
    }
    EXPECT_EQ(MultiSetLifecycleTracker::s_constructCount, MultiSetLifecycleTracker::s_destructCount);

    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchMultiSet<gp::Int32> scratch{ 5, 5, 6 };
        EXPECT_EQ(scratch.count(5), 2u);
    }

    {
        gp::InlineMultiSet<gp::Int32, 128u> inlineMs;
        for (gp::Int32 i = 0; i < 50; ++i)
        {
            (void)inlineMs.insert(i % 5);
        }
        EXPECT_EQ(inlineMs.size(), 50u);
        EXPECT_EQ(inlineMs.count(3), 10u);
    }

    {
        gp::FixedMultiSet<gp::Int32, 256u> fixedMs;
        gp::USize count = 0u;
        for (gp::Int32 i = 0; i < 300; ++i)
        {
            if (fixedMs.insert(i % 4) == fixedMs.end())
            {
                break;
            }
            ++count;
        }
        EXPECT_GT(count, 0u);
        EXPECT_EQ(fixedMs.size(), count);
    }

    {
        gp::memory::LinearAllocator arena(16384u);
        gp::PolymorphicMultiSet<gp::Int32> polyMs{ gp::memory::PolymorphicAllocator(arena) };
        (void)polyMs.insert(9);
        (void)polyMs.insert(9);
        EXPECT_EQ(polyMs.count(9), 2u);
    }
}

}   // namespace gp::tests
