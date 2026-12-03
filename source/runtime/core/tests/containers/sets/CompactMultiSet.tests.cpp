// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/sets/CompactMultiSet.hpp"
#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include <gtest/gtest.h>

namespace gp::tests
{

namespace
{

struct CompactMultiSetLifecycle
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void resetCounts() noexcept
    {
        s_constructCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 id{ 0 };

    explicit CompactMultiSetLifecycle(const gp::Int32 inId = 0) noexcept
        : id(inId)
    {
        ++s_constructCount;
    }

    CompactMultiSetLifecycle(const CompactMultiSetLifecycle& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
    }

    CompactMultiSetLifecycle(CompactMultiSetLifecycle&& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
        other.id = -1;
    }

    ~CompactMultiSetLifecycle() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const CompactMultiSetLifecycle& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

struct CompactMultiConstantHash
{
    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return 0x1122334455667788ULL;
    }
};

static_assert(gp::concepts::IsRelocatable<gp::CompactMultiSet<gp::Int32>>, "CompactMultiSet must be relocatable.");
static_assert(
    !gp::concepts::IsRelocatable<gp::FixedCompactMultiSet<gp::Int32, 256u>>, "FixedCompactMultiSet not relocatable."
);

}   // namespace

TEST(CompactMultiSetTest, DefaultConstructionAndDenseView)
{
    gp::CompactMultiSet<gp::Int32> cms;
    EXPECT_TRUE(cms.isEmpty());
    EXPECT_EQ(cms.size(), 0u);
    EXPECT_EQ(cms.getAllocatedSize(), 0u);
    EXPECT_TRUE(cms.asView().isEmpty());
    EXPECT_EQ(cms.count(5), 0u);
    EXPECT_FALSE(cms.eraseOne(5));
    EXPECT_EQ(cms.eraseAll(5), 0u);
}

TEST(CompactMultiSetTest, DuplicatesTailSwapErasureSortAndSelfAliasingEraseAll)
{
    gp::CompactMultiSet<gp::Int32, CompactMultiConstantHash> cms{ 3, 1, 2, 1, 3, 1, 4 };
    EXPECT_EQ(cms.size(), 7u);
    EXPECT_EQ(cms.count(1), 3u);
    EXPECT_EQ(cms.count(3), 2u);

    // Dense view contains all 7 packed elements
    EXPECT_EQ(cms.asView().size(), 7u);

    // insertUnique
    EXPECT_FALSE(cms.insertUnique(1).second);
    EXPECT_TRUE(cms.insertUnique(9).second);
    EXPECT_EQ(cms.size(), 8u);

    // Sort dense array and verify index stays accurate for duplicates
    cms.sort();
    EXPECT_EQ(cms.front(), 1);
    EXPECT_EQ(cms.back(), 9);
    EXPECT_EQ(cms.count(1), 3u);

    // eraseOne removes exactly one duplicate and patches tail-swapped index slot
    EXPECT_TRUE(cms.eraseOne(1));
    EXPECT_EQ(cms.count(1), 2u);
    EXPECT_EQ(cms.size(), 7u);

    // Self-aliasing eraseAll referencing dense element inside m_entries
    const gp::CompactMultiSet<gp::Int32, CompactMultiConstantHash>::Iterator itOne = cms.find(1);
    ASSERT_NE(itOne, cms.end());
    EXPECT_EQ(cms.eraseAll(*itOne), 2u);
    EXPECT_EQ(cms.count(1), 0u);
    EXPECT_EQ(cms.size(), 5u);

    gp::Vector<gp::Int32> threes;
    EXPECT_EQ(cms.findAll(3, threes), 2u);
    EXPECT_EQ(threes.size(), 2u);
}

TEST(CompactMultiSetTest, HeterogeneousPrecomputedHashMergeEqualityAndLifecycle)
{
    gp::CompactMultiSet<gp::String> cms;
    (void)cms.insert("mesh_lod0");
    (void)cms.insert(gp::StringView("mesh_lod0"));
    (void)cms.insert(gp::String("mesh_lod1"));

    const gp::StringView view("mesh_lod0");
    const gp::UInt64 h = cms.getHash()(view);
    cms.prefetch(view);
    cms.prefetchByHash(h);

    EXPECT_TRUE(cms.containsByHash(h, view));
    EXPECT_EQ(cms.count(view), 2u);
    (void)cms.insertByHash(h, view);
    EXPECT_EQ(cms.count(view), 3u);
    EXPECT_TRUE(cms.eraseOneByHash(h, view));
    EXPECT_EQ(cms.eraseAllByHash(h, view), 2u);
    EXPECT_EQ(cms.size(), 1u);

    gp::CompactMultiSet<gp::Int32> a{ 1, 1, 2 };
    gp::CompactMultiSet<gp::Int32> b{ 2, 1, 1 };
    EXPECT_EQ(a, b);
    gp::CompactMultiSet<gp::Int32> src{ 2, 5 };
    a.merge(src);
    EXPECT_TRUE(src.isEmpty());
    EXPECT_EQ(a.count(2), 2u);
    EXPECT_EQ(a.count(5), 1u);

    CompactMultiSetLifecycle::resetCounts();
    {
        gp::CompactMultiSet<CompactMultiSetLifecycle> tracked;
        for (gp::Int32 i = 0; i < 30; ++i)
        {
            (void)tracked.emplace(i % 5);
        }
        (void)tracked.eraseAll(CompactMultiSetLifecycle(2));
        (void)tracked.shrinkToFit();
        tracked.reset();
    }
    EXPECT_EQ(CompactMultiSetLifecycle::s_constructCount, CompactMultiSetLifecycle::s_destructCount);

    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchCompactMultiSet<gp::Int32> scratch{ 4, 4 };
        EXPECT_EQ(scratch.count(4), 2u);
    }

    {
        gp::memory::LinearAllocator arena(16384u);
        gp::PolymorphicCompactMultiSet<gp::Int32> poly{ gp::memory::PolymorphicAllocator(arena) };
        (void)poly.insert(8);
        (void)poly.insert(8);
        EXPECT_EQ(poly.count(8), 2u);
    }
}

}   // namespace gp::tests
