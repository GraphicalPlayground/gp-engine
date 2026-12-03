// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/sets/SparseMultiSet.hpp"
#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include <gtest/gtest.h>

namespace gp::tests
{

namespace
{

struct SparseMultiLifecycle
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void resetCounts() noexcept
    {
        s_constructCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 id{ 0 };

    explicit SparseMultiLifecycle(const gp::Int32 inId = 0) noexcept
        : id(inId)
    {
        ++s_constructCount;
    }

    SparseMultiLifecycle(const SparseMultiLifecycle& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
    }

    SparseMultiLifecycle(SparseMultiLifecycle&& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
        other.id = -1;
    }

    ~SparseMultiLifecycle() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const SparseMultiLifecycle& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

struct SparseMultiConstantHash
{
    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return 0x7777777777777777ULL;
    }
};

static_assert(gp::concepts::IsRelocatable<gp::SparseMultiSet<gp::Int32>>, "SparseMultiSet must be relocatable.");
static_assert(
    !gp::concepts::IsRelocatable<gp::FixedSparseMultiSet<gp::Int32, 256u>>, "FixedSparseMultiSet not relocatable."
);

}   // namespace

TEST(SparseMultiSetTest, DefaultConstructionAndInvalidHandles)
{
    gp::SparseMultiSet<gp::Int32> sms;
    EXPECT_TRUE(sms.isEmpty());
    EXPECT_EQ(sms.size(), 0u);
    EXPECT_EQ(sms.getAllocatedSize(), 0u);
    EXPECT_EQ(sms.count(1), 0u);
    EXPECT_EQ(sms.findId(1), gp::SetSlotId::invalid());
    EXPECT_FALSE(sms.eraseOne(1));
    EXPECT_EQ(sms.eraseAll(1), 0u);
}

TEST(SparseMultiSetTest, StableDuplicateHandlesFindAllIdsAndSelfAliasingEraseAll)
{
    gp::SparseMultiSet<gp::Int32, SparseMultiConstantHash> sms;
    const gp::SetSlotId idA1 = sms.insertWithId(10);
    const gp::SetSlotId idB = sms.insertWithId(20);
    const gp::SetSlotId idA2 = sms.insertWithId(10);
    const gp::SetSlotId idA3 = sms.insertWithId(10);

    ASSERT_TRUE(idA1.isValid());
    ASSERT_TRUE(idB.isValid());
    ASSERT_TRUE(idA2.isValid());
    ASSERT_TRUE(idA3.isValid());
    EXPECT_NE(idA1, idA2);
    EXPECT_NE(idA2, idA3);

    EXPECT_EQ(sms.count(10), 3u);
    EXPECT_EQ(sms.count(20), 1u);

    // findAllIds returns all 3 distinct handles for key 10
    gp::Vector<gp::SetSlotId> ids10;
    EXPECT_EQ(sms.findAllIds(10, ids10), 3u);
    ASSERT_EQ(ids10.size(), 3u);

    // Erase middle duplicate by handle -> idB and remaining 10s stay valid
    ASSERT_TRUE(sms.eraseById(idA2));
    EXPECT_FALSE(sms.isValidId(idA2));
    EXPECT_TRUE(sms.isValidId(idA1));
    EXPECT_TRUE(sms.isValidId(idA3));
    EXPECT_TRUE(sms.isValidId(idB));
    EXPECT_EQ(sms.count(10), 2u);

    // Self-aliasing eraseAll referencing stored slot payload
    EXPECT_EQ(sms.eraseAll(sms.getById(idA1)), 2u);
    EXPECT_FALSE(sms.isValidId(idA1));
    EXPECT_FALSE(sms.isValidId(idA3));
    EXPECT_TRUE(sms.isValidId(idB));
    EXPECT_EQ(sms.getById(idB), 20);
    EXPECT_EQ(sms.size(), 1u);
}

TEST(SparseMultiSetTest, HeterogeneousInsertUniquePrecomputedHashMergeCompactAndLifecycle)
{
    gp::SparseMultiSet<gp::String> sms;
    (void)sms.insert("layer_ui");
    (void)sms.insert(gp::StringView("layer_ui"));
    (void)sms.insert(gp::String("layer_world"));

    const gp::StringView uiView("layer_ui");
    const gp::UInt64 h = sms.getHash()(uiView);

    EXPECT_TRUE(sms.containsByHash(h, uiView));
    EXPECT_TRUE(sms.findIdByHash(h, uiView).isValid());
    EXPECT_FALSE(sms.insertUnique(uiView).second);
    EXPECT_TRUE(sms.insertUnique("layer_sky").second);

    (void)sms.insertByHash(h, uiView);
    EXPECT_EQ(sms.count(uiView), 3u);

    gp::Vector<gp::String> allUi;
    EXPECT_EQ(sms.findAll(uiView, allUi), 3u);
    EXPECT_EQ(allUi.size(), 3u);

    EXPECT_TRUE(sms.eraseOneByHash(h, uiView));
    EXPECT_EQ(sms.eraseAllByHash(h, uiView), 2u);
    EXPECT_EQ(sms.count(uiView), 0u);

    sms.compactStable();
    EXPECT_EQ(sms.holeCount(), 0u);
    EXPECT_EQ(sms.size(), 2u);

    gp::SparseMultiSet<gp::Int32> a{ 1, 1, 2 };
    gp::SparseMultiSet<gp::Int32> b{ 2, 1, 1 };
    EXPECT_EQ(a, b);
    gp::SparseMultiSet<gp::Int32> src{ 2, 3 };
    a.merge(src);
    EXPECT_TRUE(src.isEmpty());
    EXPECT_EQ(a.count(2), 2u);
    EXPECT_EQ(a.count(3), 1u);

    SparseMultiLifecycle::resetCounts();
    {
        gp::SparseMultiSet<SparseMultiLifecycle> tracked;
        for (gp::Int32 i = 0; i < 40; ++i)
        {
            (void)tracked.emplaceWithId(i % 6);
        }
        (void)tracked.eraseAll(SparseMultiLifecycle(1));
        tracked.compact();
        (void)tracked.shrinkToFit();
        tracked.reset();
    }
    EXPECT_EQ(SparseMultiLifecycle::s_constructCount, SparseMultiLifecycle::s_destructCount);

    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchSparseMultiSet<gp::Int32> scratch{ 7, 7 };
        EXPECT_EQ(scratch.count(7), 2u);
    }

    {
        gp::memory::LinearAllocator arena(16384u);
        gp::PolymorphicSparseMultiSet<gp::Int32> poly{ gp::memory::PolymorphicAllocator(arena) };
        (void)poly.insert(4);
        (void)poly.insert(4);
        EXPECT_EQ(poly.count(4), 2u);
    }
}

}   // namespace gp::tests
