// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/sets/SparseSet.hpp"
#include "containers/arrays/Vector.hpp"         // IWYU pragma: keep
#include "containers/strings/FixedString.hpp"   // IWYU pragma: keep
#include "containers/strings/String.hpp"        // IWYU pragma: keep
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include <gtest/gtest.h>

namespace gp::tests
{

namespace
{

struct SparseSetLifecycle
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void resetCounts() noexcept
    {
        s_constructCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 id{ 0 };
    gp::Int32 meta{ 0 };

    SparseSetLifecycle(const gp::Int32 inId = 0, const gp::Int32 inMeta = 0) noexcept
        : id(inId)
        , meta(inMeta)
    {
        ++s_constructCount;
    }

    SparseSetLifecycle(const SparseSetLifecycle& other) noexcept
        : id(other.id)
        , meta(other.meta)
    {
        ++s_constructCount;
    }

    SparseSetLifecycle(SparseSetLifecycle&& other) noexcept
        : id(other.id)
        , meta(other.meta)
    {
        ++s_constructCount;
        other.id = -1;
    }

    ~SparseSetLifecycle() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const SparseSetLifecycle& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

struct SparseSetMoveOnly
{
    static inline gp::Int32 s_liveCount{ 0 };
    gp::Int32 val{ 0 };

    explicit SparseSetMoveOnly(const gp::Int32 inVal) noexcept
        : val(inVal)
    {
        ++s_liveCount;
    }

    SparseSetMoveOnly(const SparseSetMoveOnly&) = delete;
    SparseSetMoveOnly& operator=(const SparseSetMoveOnly&) = delete;
    SparseSetMoveOnly& operator=(SparseSetMoveOnly&&) = delete;

    SparseSetMoveOnly(SparseSetMoveOnly&& other) noexcept
        : val(other.val)
    {
        other.val = -1;
        ++s_liveCount;
    }

    ~SparseSetMoveOnly() noexcept
    {
        --s_liveCount;
    }

    [[nodiscard]] bool operator==(const SparseSetMoveOnly& other) const noexcept
    {
        return val == other.val;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(val);
    }
};

struct SparseSetConstantHash
{
    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return 0xDEADBEEFDEADBEEFULL;
    }
};

static_assert(gp::concepts::IsRelocatable<gp::SparseSet<gp::Int32>>, "gp::SparseSet must be relocatable.");
static_assert(!gp::concepts::IsRelocatable<gp::FixedSparseSet<gp::Int32, 256u>>, "FixedSparseSet not relocatable.");

}   // namespace

TEST(SparseSetTest, DefaultConstruction_ZeroAllocationAndInvalidHandleSafety)
{
    gp::SparseSet<gp::Int32> set;
    EXPECT_TRUE(set.isEmpty());
    EXPECT_EQ(set.size(), 0u);
    EXPECT_EQ(set.capacity(), 0u);
    EXPECT_EQ(set.bucketCount(), 0u);
    EXPECT_EQ(set.maxSlotIndex(), 0u);
    EXPECT_EQ(set.holeCount(), 0u);
    EXPECT_EQ(set.getAllocatedSize(), 0u);
    EXPECT_FALSE(set.isValidId(gp::SetSlotId::invalid()));
    EXPECT_FALSE(set.isValidId(gp::SetSlotId(0u)));
    EXPECT_EQ(set.findPtrById(gp::SetSlotId(0u)), nullptr);
    EXPECT_EQ(set.findById(gp::SetSlotId(0u)), set.end());
    EXPECT_FALSE(set.eraseById(gp::SetSlotId(0u)));
    EXPECT_EQ(set.findId(1), gp::SetSlotId::invalid());
}

TEST(SparseSetTest, StableSetSlotIdsAcrossInsertionsRehashesAndErasures)
{
    gp::SparseSet<gp::Int32> set;
    gp::Vector<gp::SetSlotId> ids;

    for (gp::Int32 i = 0; i < 128; ++i)
    {
        const gp::SparseSet<gp::Int32>::InsertIdResult res = set.insertWithId(i * 10);
        ASSERT_TRUE(res.second);
        ASSERT_TRUE(res.first.isValid());
        ids.pushBack(res.first);
    }

    // Erase odd elements -> even SetSlotIds MUST stay 100% valid and unchanged
    for (gp::USize i = 1u; i < ids.size(); i += 2u)
    {
        ASSERT_TRUE(set.eraseById(ids[i]));
        EXPECT_FALSE(set.isValidId(ids[i]));
    }
    EXPECT_EQ(set.size(), 64u);
    EXPECT_EQ(set.holeCount(), 64u);

    for (gp::USize i = 0u; i < ids.size(); i += 2u)
    {
        ASSERT_TRUE(set.isValidId(ids[i]));
        EXPECT_EQ(set.getById(ids[i]), static_cast<gp::Int32>(i) * 10);
        EXPECT_EQ(set.keyById(ids[i]), static_cast<gp::Int32>(i) * 10);
        ASSERT_NE(set.findPtrById(ids[i]), nullptr);
        EXPECT_EQ(*set.findPtrById(ids[i]), static_cast<gp::Int32>(i) * 10);
        EXPECT_EQ(set.findById(ids[i]).id(), ids[i]);
    }

    // Rehash buckets -> SetSlotIds MUST remain valid!
    ASSERT_TRUE(set.rehash(512u));
    for (gp::USize i = 0u; i < ids.size(); i += 2u)
    {
        EXPECT_TRUE(set.isValidId(ids[i]));
        EXPECT_EQ(set.getById(ids[i]), static_cast<gp::Int32>(i) * 10);
    }

    // Insert new elements -> reuses free list without expanding maxSlotIndex
    const gp::USize hwmBefore = set.maxSlotIndex();
    for (gp::Int32 i = 0; i < 32; ++i)
    {
        ASSERT_TRUE(set.insertWithId(10000 + i).second);
    }
    EXPECT_EQ(set.maxSlotIndex(), hwmBefore);
    EXPECT_EQ(set.holeCount(), 32u);
}

TEST(SparseSetTest, CompactAndCompactStable_EliminateHolesAndPreserveOrder)
{
    gp::SparseSet<gp::Int32> set;
    for (gp::Int32 i = 0; i < 10; ++i)
    {
        (void)set.insert(i);
    }
    EXPECT_TRUE(set.erase(1));
    EXPECT_TRUE(set.erase(3));
    EXPECT_TRUE(set.erase(5));
    EXPECT_TRUE(set.erase(7));
    EXPECT_EQ(set.holeCount(), 4u);

    // compactStable preserves relative slot order: 0, 2, 4, 6, 8, 9
    set.compactStable();
    EXPECT_EQ(set.holeCount(), 0u);
    EXPECT_EQ(set.maxSlotIndex(), 6u);
    gp::Vector<gp::Int32> stableOrder;
    for (gp::SparseSet<gp::Int32>::ConstIterator it = set.begin(); it != set.end(); ++it)
    {
        stableOrder.pushBack(*it);
    }
    ASSERT_EQ(stableOrder.size(), 6u);
    EXPECT_EQ(stableOrder[0], 0);
    EXPECT_EQ(stableOrder[1], 2);
    EXPECT_EQ(stableOrder[2], 4);
    EXPECT_EQ(stableOrder[3], 6);
    EXPECT_EQ(stableOrder[4], 8);
    EXPECT_EQ(stableOrder[5], 9);

    // compact eliminates holes via tail relocation and rebuilds buckets
    EXPECT_TRUE(set.erase(0));
    EXPECT_TRUE(set.erase(4));
    EXPECT_EQ(set.holeCount(), 2u);
    set.compact();
    EXPECT_EQ(set.holeCount(), 0u);
    EXPECT_EQ(set.maxSlotIndex(), 4u);
    EXPECT_TRUE(set.contains(2));
    EXPECT_TRUE(set.contains(6));
    EXPECT_TRUE(set.contains(8));
    EXPECT_TRUE(set.contains(9));

    ASSERT_TRUE(set.shrinkToFit());
    EXPECT_EQ(set.capacity(), 4u);
}

TEST(SparseSetTest, HeterogeneousLookupPrecomputedHashInsertOrReplaceAndCollisions)
{
    gp::SparseSet<gp::String> set;
    const gp::String longKey("engine://assets/audio/ambience_rainforest_loop_48khz.wav");
    const gp::SparseSet<gp::String>::InsertIdResult inserted = set.insertWithId(longKey);
    ASSERT_TRUE(inserted.second);

    // Self-aliasing heap-string insertOrReplace preserves SetSlotId (heapView dangles once the old buffer is freed)
    const gp::String* const ptr = set.findPtrById(inserted.first);
    ASSERT_NE(ptr, nullptr);
    const gp::StringView heapView(ptr->data(), ptr->size());
    const gp::SparseSet<gp::String>::InsertResult replaced = set.insertOrReplace(heapView);
    EXPECT_FALSE(replaced.second);
    ASSERT_NE(replaced.first, set.end());
    EXPECT_EQ(replaced.first.id(), inserted.first);
    EXPECT_EQ(*replaced.first, longKey);
    EXPECT_EQ(set.findId(longKey.view()), inserted.first);
    EXPECT_EQ(set.getById(inserted.first), longKey);

    const gp::StringView keyView("sound_footstep");
    const gp::UInt64 h = set.getHash()(keyView);
    ASSERT_TRUE(set.insertByHash(h, keyView).second);
    EXPECT_TRUE(set.containsByHash(h, keyView));
    EXPECT_TRUE(set.findIdByHash(h, keyView).isValid());

    gp::String extracted;
    ASSERT_TRUE(set.removeAndCopyValue(keyView, extracted));
    EXPECT_EQ(extracted, "sound_footstep");
    EXPECT_FALSE(set.eraseByHash(h, keyView));

    // Bucket-chain collision stress
    gp::SparseSet<gp::Int32, SparseSetConstantHash> colliding;
    for (gp::Int32 i = 0; i < 100; ++i)
    {
        ASSERT_TRUE(colliding.insert(i).second);
    }
    for (gp::Int32 i = 0; i < 100; i += 2)
    {
        ASSERT_TRUE(colliding.erase(i));
    }
    for (gp::Int32 i = 0; i < 100; ++i)
    {
        EXPECT_EQ(colliding.contains(i), (i % 2) != 0);
    }
}

TEST(SparseSetTest, SetAlgebraMergeLifecycleMoveOnlyAndAllocatorAliases)
{
    const gp::SparseSet<gp::Int32> a{ 1, 2, 3, 4 };
    const gp::SparseSet<gp::Int32> b{ 3, 4, 5, 6 };
    const gp::SparseSet<gp::Int32> disjoint{ 90, 91 };

    EXPECT_TRUE((gp::SparseSet<gp::Int32>{ 1, 4 }).isSubsetOf(a));
    EXPECT_TRUE(a.isSupersetOf(gp::SparseSet<gp::Int32>{ 1, 4 }));
    EXPECT_TRUE(a.isDisjointFrom(disjoint));
    // clang-format off
    EXPECT_EQ(a.unionWith(b), (gp::SparseSet<gp::Int32>{ 1, 2, 3, 4, 5, 6 }));
    EXPECT_EQ(a.intersectWith(b), (gp::SparseSet<gp::Int32>{ 3, 4 }));
    EXPECT_EQ(a.differenceWith(b), (gp::SparseSet<gp::Int32>{ 1, 2 }));
    EXPECT_EQ(a.symmetricDifferenceWith(b), (gp::SparseSet<gp::Int32>{ 1, 2, 5, 6 }));
    // clang-format on
    EXPECT_EQ(a.intersectWith(disjoint).getAllocatedSize(), 0u);

    gp::SparseSet<gp::Int32> mut = a;
    mut.unionInPlace(b);
    mut.intersectInPlace(a);
    mut.differenceInPlace(b);
    mut.symmetricDifferenceInPlace(a);
    // clang-format off
    EXPECT_EQ(mut, (gp::SparseSet<gp::Int32>{ 3, 4 }));

    gp::SparseSet<gp::Int32> src{ 4, 9 };
    mut.merge(src);
    EXPECT_EQ(mut, (gp::SparseSet<gp::Int32>{ 3, 4, 9 }));
    EXPECT_EQ(src, (gp::SparseSet<gp::Int32>{ 4 }));
    // clang-format on

    SparseSetLifecycle::resetCounts();
    {
        gp::SparseSet<SparseSetLifecycle> tracked;
        for (gp::Int32 i = 0; i < 32; ++i)
        {
            (void)tracked.emplaceWithId(i, i * 2);
        }
        (void)tracked.eraseIf(
            [](const SparseSetLifecycle& item) noexcept -> bool
        {
            return (item.id % 3) == 0;
        }
        );
        tracked.compact();
        tracked.clear();
        tracked.reset();
    }
    EXPECT_EQ(SparseSetLifecycle::s_constructCount, SparseSetLifecycle::s_destructCount);

    SparseSetMoveOnly::s_liveCount = 0;
    {
        gp::SparseSet<SparseSetMoveOnly> moveSet;
        for (gp::Int32 i = 0; i < 40; ++i)
        {
            ASSERT_TRUE(moveSet.insert(SparseSetMoveOnly(i)).second);
        }
        for (gp::Int32 i = 0; i < 20; ++i)
        {
            ASSERT_TRUE(moveSet.erase(SparseSetMoveOnly(i)));
        }
        moveSet.compactStable();
        EXPECT_EQ(SparseSetMoveOnly::s_liveCount, 20);
    }
    EXPECT_EQ(SparseSetMoveOnly::s_liveCount, 0);

    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchSparseSet<gp::Int32> scratch{ 10, 20 };
        EXPECT_EQ(scratch.size(), 2u);
    }

    {
        gp::FixedSparseSet<gp::Int32, 512u> fixed;
        gp::USize count = 0u;
        for (gp::Int32 i = 0; i < 300; ++i)
        {
            if (!fixed.insert(i).second)
            {
                break;
            }
            ++count;
        }
        EXPECT_GT(count, 0u);
        EXPECT_EQ(fixed.size(), count);
    }

    {
        gp::memory::LinearAllocator arenaA(16384u);
        gp::memory::LinearAllocator arenaB(16384u);
        gp::PolymorphicSparseSet<gp::Int32> pa{ gp::memory::PolymorphicAllocator(arenaA) };
        gp::PolymorphicSparseSet<gp::Int32> pb{ gp::memory::PolymorphicAllocator(arenaB) };
        (void)pa.insert(1);
        (void)pb.insert(2);
        pa.swap(pb);
        EXPECT_TRUE(pa.contains(2));
        EXPECT_TRUE(pb.contains(1));
    }
}

}   // namespace gp::tests
