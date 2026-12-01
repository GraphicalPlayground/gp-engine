// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/maps/SparseMultiMap.hpp"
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

struct SparseMultiConstantHash
{
    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return 0xDEADBEEF00000001ULL;
    }
};

}   // namespace

TEST(SparseMultiMapTest, BucketChainedDuplicatesStableIdsEraseAllAndCompaction)
{
    static_assert(gp::concepts::IsRelocatable<gp::SparseMultiMap<gp::Int32, gp::Int32>>);
    static_assert(!gp::concepts::IsRelocatable<gp::InlineSparseMultiMap<gp::Int32, gp::Int32, 256u>>);

    gp::SparseMultiMap<gp::String, gp::Int32> smmap;
    const gp::MapSlotId id1 = smmap.insertWithId(gp::String("event"), 10);
    const gp::MapSlotId id2 = smmap.insertWithId(gp::String("event"), 20);
    const gp::MapSlotId id3 = smmap.insertWithId(gp::String("event"), 30);
    const gp::MapSlotId idOther = smmap.insertWithId(gp::String("other"), 99);

    EXPECT_EQ(smmap.size(), 4u);
    EXPECT_EQ(smmap.count(gp::StringView("event")), 3u);
    EXPECT_EQ(smmap.valueById(id2), 20);

    EXPECT_FALSE(smmap.insertUnique(gp::String("event"), 20).second);
    EXPECT_TRUE(smmap.insertUnique(gp::String("event"), 40).second);
    EXPECT_EQ(smmap.count("event"), 4u);

    gp::Vector<gp::Int32> vals;
    EXPECT_EQ(smmap.findAll(gp::StringView("event"), vals), 4u);
    EXPECT_EQ(vals.size(), 4u);

    // Erase by stable MapSlotId leaves all other ids valid.
    EXPECT_TRUE(smmap.eraseById(id2));
    EXPECT_FALSE(smmap.isValidId(id2));
    EXPECT_TRUE(smmap.isValidId(id1));
    EXPECT_TRUE(smmap.isValidId(id3));
    EXPECT_TRUE(smmap.isValidId(idOther));
    EXPECT_EQ(smmap.count("event"), 3u);

    EXPECT_TRUE(smmap.eraseSingle(gp::StringView("event"), 30));
    EXPECT_EQ(smmap.count("event"), 2u);
    EXPECT_EQ(smmap.eraseAll(gp::StringView("event")), 2u);
    EXPECT_EQ(smmap.count("event"), 0u);
    EXPECT_EQ(smmap.size(), 1u);
    EXPECT_TRUE(smmap.isValidId(idOther));
    EXPECT_EQ(smmap.valueById(idOther), 99);

    smmap.compact();
    EXPECT_EQ(smmap.holeCount(), 0u);
    EXPECT_EQ(smmap.size(), 1u);
    EXPECT_EQ(*smmap.findPtr("other"), 99);

    // Heavy bucket collision chain stress.
    gp::SparseMultiMap<gp::Int32, gp::Int32, SparseMultiConstantHash> collided;
    for (gp::Int32 i = 0; i < 100; ++i)
    {
        (void)collided.insert(i % 5, i);
    }
    EXPECT_EQ(collided.eraseAll(1), 20u);
    EXPECT_EQ(collided.eraseAll(3), 20u);
    EXPECT_EQ(collided.size(), 60u);
    EXPECT_EQ(collided.count(0), 20u);
    EXPECT_EQ(collided.count(2), 20u);
    EXPECT_EQ(collided.count(4), 20u);

    gp::SparseMultiMap<gp::Int32, gp::Int32> m1(
        {
          { 1, 10 },
          { 1, 20 },
          { 2, 30 }
    }
    );
    gp::SparseMultiMap<gp::Int32, gp::Int32> m2(
        {
          { 2, 30 },
          { 1, 20 },
          { 1, 10 }
    }
    );
    gp::SparseMultiMap<gp::Int32, gp::Int32> m3(
        {
          { 1, 10 },
          { 1, 10 },
          { 2, 30 }
    }
    );
    EXPECT_EQ(m1, m2);
    EXPECT_NE(m1, m3);
}

TEST(SparseMultiMapTest, SafeIdLookupsByHashParityMergeCompactStableAndAllocators)
{
    gp::SparseMultiMap<gp::String, gp::Int32> smmap;
    const gp::MapSlotId id1 = smmap.insertWithId(gp::String("sig"), 10);
    const gp::MapSlotId id2 = smmap.insertWithId(gp::String("sig"), 20);
    const gp::MapSlotId id3 = smmap.insertWithId(gp::String("other"), 30);

    ASSERT_NE(smmap.findPtrById(id2), nullptr);
    EXPECT_EQ(*smmap.findPtrById(id2), 20);
    EXPECT_EQ(smmap.findById(id3).value(), 30);

    const gp::UInt64 sigHash = smmap.getHash()(gp::StringView("sig"));
    const gp::UInt64 missHash = smmap.getHash()(gp::StringView("missing"));
    ASSERT_NE(smmap.findPtrByHash(sigHash, gp::StringView("sig")), nullptr);
    EXPECT_TRUE(smmap.containsByHash(sigHash, gp::StringView("sig")));
    EXPECT_FALSE(smmap.containsByHash(missHash, gp::StringView("missing")));
    EXPECT_NE(smmap.findByHash(sigHash, gp::StringView("sig")), smmap.end());

    EXPECT_TRUE(smmap.eraseById(id1));
    EXPECT_EQ(smmap.findPtrById(id1), nullptr);

    smmap.compactStable();
    EXPECT_EQ(smmap.holeCount(), 0u);
    EXPECT_EQ(smmap.size(), 2u);
    EXPECT_EQ(smmap.valueById(gp::MapSlotId(0u)), 20);
    EXPECT_EQ(smmap.valueById(gp::MapSlotId(1u)), 30);

    gp::SparseMultiMap<gp::String, gp::Int32> src;
    (void)src.insert(gp::String("sig"), 40);
    (void)src.insert(gp::String("net"), 50);
    smmap.merge(src);
    EXPECT_TRUE(src.isEmpty());
    EXPECT_EQ(smmap.size(), 4u);
    EXPECT_EQ(smmap.count("sig"), 2u);

    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchSparseMultiMap<gp::Int32, gp::Int32> sm;
        (void)sm.insert(1, 10);
        (void)sm.insert(1, 20);
        EXPECT_EQ(sm.count(1), 2u);
    }
    {
        gp::memory::LinearAllocator arena(32u * 1024u);
        gp::memory::PolymorphicAllocator poly(&arena);
        gp::PolymorphicSparseMultiMap<gp::Int32, gp::Int32> pm(poly);
        (void)pm.insert(2, 10);
        (void)pm.insert(2, 20);
        EXPECT_EQ(pm.count(2), 2u);
    }
    {
        gp::InlineSparseMultiMap<gp::Int32, gp::Int32, 512u> im;
        for (gp::Int32 i = 0; i < 40; ++i)
        {
            (void)im.insert(i % 4, i);
        }
        EXPECT_EQ(im.size(), 40u);
        EXPECT_EQ(im.count(2), 10u);
    }
    {
        gp::FixedSparseMultiMap<gp::Int32, gp::Int32, 512u> fm;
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
