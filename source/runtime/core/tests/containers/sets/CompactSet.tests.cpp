// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/sets/CompactSet.hpp"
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

struct CompactSetLifecycle
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void resetCounts() noexcept
    {
        s_constructCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 id{ 0 };
    gp::Int32 tag{ 0 };

    CompactSetLifecycle(const gp::Int32 inId = 0, const gp::Int32 inTag = 0) noexcept
        : id(inId)
        , tag(inTag)
    {
        ++s_constructCount;
    }

    CompactSetLifecycle(const CompactSetLifecycle& other) noexcept
        : id(other.id)
        , tag(other.tag)
    {
        ++s_constructCount;
    }

    CompactSetLifecycle(CompactSetLifecycle&& other) noexcept
        : id(other.id)
        , tag(other.tag)
    {
        ++s_constructCount;
        other.id = -1;
    }

    ~CompactSetLifecycle() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const CompactSetLifecycle& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] bool operator<(const CompactSetLifecycle& other) const noexcept
    {
        return id < other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

struct CompactSetMoveOnly
{
    static inline gp::Int32 s_liveCount{ 0 };
    gp::Int32 val{ 0 };

    explicit CompactSetMoveOnly(const gp::Int32 inVal) noexcept
        : val(inVal)
    {
        ++s_liveCount;
    }

    CompactSetMoveOnly(const CompactSetMoveOnly&) = delete;
    CompactSetMoveOnly& operator=(const CompactSetMoveOnly&) = delete;
    CompactSetMoveOnly& operator=(CompactSetMoveOnly&&) = delete;

    CompactSetMoveOnly(CompactSetMoveOnly&& other) noexcept
        : val(other.val)
    {
        other.val = -1;
        ++s_liveCount;
    }

    ~CompactSetMoveOnly() noexcept
    {
        --s_liveCount;
    }

    [[nodiscard]] bool operator==(const CompactSetMoveOnly& other) const noexcept
    {
        return val == other.val;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(val);
    }
};

struct CompactSetConstantHash
{
    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return 0xCAFEBABECAFEBABEULL;
    }
};

static_assert(gp::concepts::IsRelocatable<gp::CompactSet<gp::Int32>>, "gp::CompactSet must be relocatable.");
static_assert(!gp::concepts::IsRelocatable<gp::FixedCompactSet<gp::Int32, 256u>>, "FixedCompactSet not relocatable.");

}   // namespace

TEST(CompactSetTest, DefaultConstruction_ZeroAllocationAndEmptyView)
{
    gp::CompactSet<gp::Int32> set;
    EXPECT_TRUE(set.isEmpty());
    EXPECT_EQ(set.size(), 0u);
    EXPECT_EQ(set.capacity(), 0u);
    EXPECT_EQ(set.indexCapacity(), 0u);
    EXPECT_EQ(set.getAllocatedSize(), 0u);
    EXPECT_EQ(set.data(), nullptr);
    EXPECT_TRUE(set.asView().isEmpty());
    EXPECT_EQ(set.begin(), set.end());
    EXPECT_EQ(set.rbegin(), set.rend());
    EXPECT_FALSE(set.contains(1));
}

TEST(CompactSetTest, DenseContiguousStorageRandomAccessIteratorsViewAndSort)
{
    gp::CompactSet<gp::Int32> set{ 40, 10, 30, 20, 10 };
    EXPECT_EQ(set.size(), 4u);
    EXPECT_EQ(set.front(), 40);
    EXPECT_EQ(set.back(), 20);
    EXPECT_EQ(set.entryAt(1u), 10);

    // Random-access iterator arithmetic
    const gp::CompactSet<gp::Int32>::Iterator it = set.begin();
    EXPECT_EQ(it[2], 30);
    EXPECT_EQ(*(2 + it), 30);
    EXPECT_EQ(set.end() - set.begin(), 4);
    EXPECT_LT(it, set.end());

    // Zero-copy ConstVectorView interop
    const gp::ConstVectorView<gp::Int32> view = set.asView();
    ASSERT_EQ(view.size(), 4u);
    EXPECT_EQ(view.data(), set.data());
    EXPECT_EQ(view[0], 40);
    EXPECT_EQ(view[3], 20);

    // Reverse iteration
    gp::Vector<gp::Int32> reversed;
    for (gp::CompactSet<gp::Int32>::ConstReverseIterator rit = set.crbegin(); rit != set.crend(); ++rit)
    {
        reversed.pushBack(*rit);
    }
    ASSERT_EQ(reversed.size(), 4u);
    EXPECT_EQ(reversed[0], 20);
    EXPECT_EQ(reversed[3], 40);

    // Sort ascending & verify lookup index was rebuilt accurately
    set.sort();
    EXPECT_EQ(set.entryAt(0u), 10);
    EXPECT_EQ(set.entryAt(1u), 20);
    EXPECT_EQ(set.entryAt(2u), 30);
    EXPECT_EQ(set.entryAt(3u), 40);
    EXPECT_TRUE(set.contains(10));
    EXPECT_TRUE(set.contains(40));

    // Sort descending via custom comparator
    set.sort(
        [](const gp::Int32 a, const gp::Int32 b) noexcept -> bool
    {
        return a > b;
    }
    );
    EXPECT_EQ(set.front(), 40);
    EXPECT_EQ(set.back(), 10);
    EXPECT_EQ(*set.find(30), 30);
}

TEST(CompactSetTest, TailSwapErasureMaintainsDensePackingAndValidIndex)
{
    gp::CompactSet<gp::Int32, CompactSetConstantHash> set;
    for (gp::Int32 i = 0; i < 64; ++i)
    {
        ASSERT_TRUE(set.insert(i).second);
    }

    // Erase even elements -> triggers tail-swap index patches across all collisions
    for (gp::Int32 i = 0; i < 64; i += 2)
    {
        ASSERT_TRUE(set.erase(i));
    }
    EXPECT_EQ(set.size(), 32u);

    for (gp::Int32 i = 0; i < 64; ++i)
    {
        EXPECT_EQ(set.contains(i), (i % 2) != 0);
    }

    // Verify contiguous view has zero holes and every element is odd
    const gp::ConstVectorView<gp::Int32> view = set.asView();
    ASSERT_EQ(view.size(), 32u);
    for (gp::USize i = 0u; i < view.size(); ++i)
    {
        EXPECT_EQ(view[i] % 2, 1);
    }
}

TEST(CompactSetTest, InsertOrReplaceHeterogeneousPrecomputedHashPrefetchAndExtract)
{
    gp::CompactSet<gp::String> set;
    const gp::String longKey("engine://assets/environments/desert_canyon_rock_cliff_lod0.mesh");
    ASSERT_TRUE(set.insert(longKey).second);

    // Self-aliasing heap-string replacement via StringView (heapView dangles once the old buffer is freed)
    const gp::String* const ptr = set.findPtr(longKey);
    ASSERT_NE(ptr, nullptr);
    const gp::StringView heapView(ptr->data(), ptr->size());
    const gp::CompactSet<gp::String>::InsertResult replaced = set.insertOrReplace(heapView);
    EXPECT_FALSE(replaced.second);
    ASSERT_NE(replaced.first, set.end());
    EXPECT_EQ(*replaced.first, longKey);
    const gp::CompactSet<gp::String>::Iterator foundAfterReplace = set.find(longKey.view());
    ASSERT_NE(foundAfterReplace, set.end());
    EXPECT_EQ(*foundAfterReplace, longKey);

    // Precomputed hash + prefetch
    const gp::StringView sv("mesh_water");
    const gp::UInt64 h = set.getHash()(sv);
    set.prefetch(sv);
    set.prefetchByHash(h);
    ASSERT_TRUE(set.insertByHash(h, sv).second);
    EXPECT_TRUE(set.containsByHash(h, sv));
    ASSERT_NE(set.findByHash(h, sv), set.end());

    gp::String extracted;
    ASSERT_TRUE(set.removeAndCopyValue(sv, extracted));
    EXPECT_EQ(extracted, "mesh_water");
    EXPECT_FALSE(set.eraseByHash(h, sv));
}

TEST(CompactSetTest, SetAlgebraMergeAndZeroAllocEmptyResults)
{
    const gp::CompactSet<gp::Int32> a{ 1, 2, 3, 4 };
    const gp::CompactSet<gp::Int32> b{ 3, 4, 5, 6 };
    const gp::CompactSet<gp::Int32> disjoint{ 9, 10 };

    EXPECT_TRUE((gp::CompactSet<gp::Int32>{ 2, 3 }).isSubsetOf(a));
    EXPECT_TRUE(a.isSupersetOf(gp::CompactSet<gp::Int32>{ 2, 3 }));
    EXPECT_TRUE(a.isDisjointFrom(disjoint));
    EXPECT_FALSE(a.isDisjointFrom(b));

    // clang-format off
    EXPECT_EQ(a.unionWith(b), (gp::CompactSet<gp::Int32>{ 1, 2, 3, 4, 5, 6 }));
    EXPECT_EQ(a.intersectWith(b), (gp::CompactSet<gp::Int32>{ 3, 4 }));
    EXPECT_EQ(a.differenceWith(b), (gp::CompactSet<gp::Int32>{ 1, 2 }));
    EXPECT_EQ(a.symmetricDifferenceWith(b), (gp::CompactSet<gp::Int32>{ 1, 2, 5, 6 }));
    // clang-format on

    // Zero heap allocations for empty constructive results
    EXPECT_EQ(a.intersectWith(disjoint).getAllocatedSize(), 0u);
    EXPECT_EQ(a.differenceWith(a).getAllocatedSize(), 0u);
    EXPECT_EQ(a.symmetricDifferenceWith(a).getAllocatedSize(), 0u);

    gp::CompactSet<gp::Int32> mut = a;
    mut.unionInPlace(b);
    EXPECT_EQ(mut.size(), 6u);
    mut.intersectInPlace(a);
    EXPECT_EQ(mut, a);
    mut.differenceInPlace(b);
    // clang-format off
    EXPECT_EQ(mut, (gp::CompactSet<gp::Int32>{ 1, 2 }));
    mut.symmetricDifferenceInPlace(a);
    EXPECT_EQ(mut, (gp::CompactSet<gp::Int32>{ 3, 4 }));

    gp::CompactSet<gp::Int32> src{ 4, 7, 8 };
    mut.merge(src);
    EXPECT_EQ(mut, (gp::CompactSet<gp::Int32>{ 3, 4, 7, 8 }));
    EXPECT_EQ(src, (gp::CompactSet<gp::Int32>{ 4 }));
    // clang-format on
}

TEST(CompactSetTest, LifecycleMoveOnlyShrinkAndAllocatorAliases)
{
    CompactSetLifecycle::resetCounts();
    {
        gp::CompactSet<CompactSetLifecycle> set;
        for (gp::Int32 i = 0; i < 40; ++i)
        {
            (void)set.emplace(i, i * 10);
        }
        EXPECT_FALSE(set.insertOrReplace(CompactSetLifecycle(5, 999)).second);
        EXPECT_EQ(set.find(CompactSetLifecycle(5, 0))->tag, 999);

        (void)set.eraseIf(
            [](const CompactSetLifecycle& rec) noexcept -> bool
        {
            return rec.id >= 10;
        }
        );
        EXPECT_EQ(set.size(), 10u);
        ASSERT_TRUE(set.shrinkToFit());
        EXPECT_EQ(set.capacity(), 10u);
        set.clear();
        ASSERT_TRUE(set.shrinkToFit());
        EXPECT_EQ(set.getAllocatedSize(), 0u);
    }
    EXPECT_EQ(CompactSetLifecycle::s_constructCount, CompactSetLifecycle::s_destructCount);

    CompactSetMoveOnly::s_liveCount = 0;
    {
        gp::CompactSet<CompactSetMoveOnly> moveSet;
        for (gp::Int32 i = 0; i < 30; ++i)
        {
            ASSERT_TRUE(moveSet.insert(CompactSetMoveOnly(i)).second);
        }
        for (gp::Int32 i = 0; i < 15; ++i)
        {
            ASSERT_TRUE(moveSet.erase(CompactSetMoveOnly(i)));
        }
        EXPECT_EQ(CompactSetMoveOnly::s_liveCount, 15);
    }
    EXPECT_EQ(CompactSetMoveOnly::s_liveCount, 0);

    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchCompactSet<gp::Int32> scratch{ 1, 2, 3 };
        EXPECT_EQ(scratch.size(), 3u);
    }

    {
        gp::FixedCompactSet<gp::Int32, 512u> fixed;
        gp::USize inserted = 0u;
        for (gp::Int32 i = 0; i < 400; ++i)
        {
            if (!fixed.insert(i).second)
            {
                break;
            }
            ++inserted;
        }
        EXPECT_GT(inserted, 0u);
        EXPECT_EQ(fixed.size(), inserted);
    }

    {
        gp::memory::LinearAllocator arenaA(16384u);
        gp::memory::LinearAllocator arenaB(16384u);
        gp::PolymorphicCompactSet<gp::Int32> a{ gp::memory::PolymorphicAllocator(arenaA) };
        gp::PolymorphicCompactSet<gp::Int32> b{ gp::memory::PolymorphicAllocator(arenaB) };
        (void)a.insert(1);
        (void)b.insert(2);
        a.swap(b);
        EXPECT_TRUE(a.contains(2));
        EXPECT_TRUE(b.contains(1));
    }
}

}   // namespace gp::tests
