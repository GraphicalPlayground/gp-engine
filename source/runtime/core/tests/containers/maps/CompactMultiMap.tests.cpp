// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/maps/CompactMultiMap.hpp"
#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include "memory/pointers/UniquePtr.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::tests
{

namespace
{

struct CompactMultiConstantHash
{
    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return 0xCAFEBABE12345678ULL;
    }
};

}   // namespace

TEST(CompactMultiMapTest, DuplicatesTailSwapEraseAllCollisionsAndEquality)
{
    static_assert(gp::concepts::IsRelocatable<gp::CompactMultiMap<gp::Int32, gp::Int32>>);
    static_assert(!gp::concepts::IsRelocatable<gp::InlineCompactMultiMap<gp::Int32, gp::Int32, 256u>>);

    gp::CompactMultiMap<gp::String, gp::Int32> cmmap;
    (void)cmmap.insert(gp::String("mesh"), 1);
    (void)cmmap.insert(gp::String("mesh"), 2);
    (void)cmmap.insert(gp::String("mesh"), 3);
    (void)cmmap.insert(gp::String("light"), 10);
    (void)cmmap.insert(gp::String("light"), 20);

    EXPECT_EQ(cmmap.size(), 5u);
    EXPECT_EQ(cmmap.count(gp::StringView("mesh")), 3u);
    EXPECT_EQ(cmmap.count("light"), 2u);

    EXPECT_FALSE(cmmap.insertUnique(gp::String("mesh"), 2).second);
    EXPECT_TRUE(cmmap.insertUnique(gp::String("mesh"), 4).second);
    EXPECT_EQ(cmmap.count("mesh"), 4u);

    gp::Vector<gp::Int32> vals;
    EXPECT_EQ(cmmap.findAll(gp::StringView("mesh"), vals), 4u);
    EXPECT_EQ(vals.size(), 4u);

    EXPECT_TRUE(cmmap.eraseSingle(gp::StringView("mesh"), 2));
    EXPECT_EQ(cmmap.count("mesh"), 3u);
    EXPECT_TRUE(cmmap.eraseOne(gp::StringView("mesh")));
    EXPECT_EQ(cmmap.count("mesh"), 2u);
    EXPECT_EQ(cmmap.eraseAll(gp::StringView("mesh")), 2u);
    EXPECT_EQ(cmmap.count("mesh"), 0u);
    EXPECT_EQ(cmmap.size(), 2u);

    // Verify dense array remained 100% packed and intact!
    EXPECT_EQ(cmmap.end() - cmmap.begin(), 2);
    EXPECT_EQ(cmmap.count("light"), 2u);

    // Collision stress on CompactMultiMap::eraseAll with tail-swapping duplicate entries!
    gp::CompactMultiMap<gp::Int32, gp::Int32, CompactMultiConstantHash> collided;
    for (gp::Int32 i = 0; i < 80; ++i)
    {
        (void)collided.insert(i % 4, i);
    }
    EXPECT_EQ(collided.eraseAll(0), 20u);
    EXPECT_EQ(collided.eraseAll(2), 20u);
    EXPECT_EQ(collided.size(), 40u);
    EXPECT_EQ(collided.count(1), 20u);
    EXPECT_EQ(collided.count(3), 20u);

    gp::CompactMultiMap<gp::Int32, gp::Int32> m1(
        {
          { 1, 10 },
          { 1, 20 },
          { 2, 30 }
    }
    );
    gp::CompactMultiMap<gp::Int32, gp::Int32> m2(
        {
          { 2, 30 },
          { 1, 20 },
          { 1, 10 }
    }
    );
    gp::CompactMultiMap<gp::Int32, gp::Int32> m3(
        {
          { 1, 10 },
          { 1, 10 },
          { 2, 30 }
    }
    );
    EXPECT_EQ(m1, m2);
    EXPECT_NE(m1, m3);
}

TEST(CompactMultiMapTest, ByHashParityDodAccessCustomSortMergeAndAllocators)
{
    gp::CompactMultiMap<gp::String, gp::Int32> cmmap;
    (void)cmmap.insert(gp::String("mesh"), 30);
    (void)cmmap.insert(gp::String("mesh"), 10);
    (void)cmmap.insert(gp::String("audio"), 20);

    const gp::UInt64 meshHash = cmmap.getHash()(gp::StringView("mesh"));
    const gp::UInt64 missHash = cmmap.getHash()(gp::StringView("none"));
    ASSERT_NE(cmmap.findPtrByHash(meshHash, gp::StringView("mesh")), nullptr);
    EXPECT_TRUE(cmmap.containsByHash(meshHash, gp::StringView("mesh")));
    EXPECT_FALSE(cmmap.containsByHash(missHash, gp::StringView("none")));

    const gp::CompactMultiMap<gp::String, gp::Int32>& cRef = cmmap;
    EXPECT_NE(cRef.findByHash(meshHash, gp::StringView("mesh")), cRef.end());
    ASSERT_NE(cRef.findPtrByHash(meshHash, gp::StringView("mesh")), nullptr);

    cmmap.sortByValue(
        [](const gp::Int32 a, const gp::Int32 b) -> bool
    {
        return a < b;
    }
    );
    ASSERT_NE(cmmap.data(), nullptr);
    EXPECT_EQ(cmmap.front().second, 10);
    EXPECT_EQ(cmmap.back().second, 30);
    EXPECT_EQ(cmmap.count("mesh"), 2u);

    gp::CompactMultiMap<gp::String, gp::Int32> src;
    (void)src.insert(gp::String("mesh"), 40);
    (void)src.insert(gp::String("vfx"), 50);
    cmmap.merge(src);
    EXPECT_TRUE(src.isEmpty());
    EXPECT_EQ(cmmap.size(), 5u);
    EXPECT_EQ(cmmap.count("mesh"), 3u);

    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchCompactMultiMap<gp::Int32, gp::Int32> sm;
        (void)sm.insert(1, 10);
        (void)sm.insert(1, 20);
        EXPECT_EQ(sm.count(1), 2u);
    }
    {
        gp::memory::LinearAllocator arena(32u * 1024u);
        gp::memory::PolymorphicAllocator poly(&arena);
        gp::PolymorphicCompactMultiMap<gp::Int32, gp::Int32> pm(poly);
        (void)pm.insert(2, 10);
        (void)pm.insert(2, 20);
        EXPECT_EQ(pm.count(2), 2u);
    }
    {
        gp::InlineCompactMultiMap<gp::Int32, gp::Int32, 512u> im;
        for (gp::Int32 i = 0; i < 40; ++i)
        {
            (void)im.insert(i % 4, i);
        }
        EXPECT_EQ(im.size(), 40u);
        EXPECT_EQ(im.count(1), 10u);
    }
    {
        gp::FixedCompactMultiMap<gp::Int32, gp::Int32, 512u> fm;
        gp::USize count = 0u;
        for (gp::Int32 i = 0; i < 100; ++i)
        {
            if (fm.insert(1, i) == fm.end())
            {
                break;
            }
            ++count;
        }
        EXPECT_GT(count, 0u);
        EXPECT_EQ(fm.count(1), count);
    }
}

}   // namespace gp::tests
