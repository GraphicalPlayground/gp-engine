// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/maps/CompactMap.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/String.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include <gtest/gtest.h>

namespace gp::tests
{

namespace
{

struct CompactLifecycleTracker
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void resetCounts() noexcept
    {
        s_constructCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 id{ 0 };

    CompactLifecycleTracker() noexcept
        : id(0)
    {
        ++s_constructCount;
    }

    explicit CompactLifecycleTracker(const gp::Int32 inId) noexcept
        : id(inId)
    {
        ++s_constructCount;
    }

    CompactLifecycleTracker(const CompactLifecycleTracker& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
    }

    CompactLifecycleTracker(CompactLifecycleTracker&& other) noexcept
        : id(other.id)
    {
        other.id = -1;
        ++s_constructCount;
    }

    CompactLifecycleTracker& operator=(const CompactLifecycleTracker& other) noexcept = default;
    CompactLifecycleTracker& operator=(CompactLifecycleTracker&& other) noexcept = default;

    ~CompactLifecycleTracker() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const CompactLifecycleTracker& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] bool operator<(const CompactLifecycleTracker& other) const noexcept
    {
        return id < other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

struct CompactConstantHash
{
    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return 0xCAFEBABE12345678ULL;
    }
};

}   // namespace

// =====================================================================================================================
// 1. gp::CompactMap Tests
// =====================================================================================================================

TEST(CompactMapTest, DenseRandomAccessIterationTailSwapEraseAndSort)
{
    gp::CompactMap<gp::Int32, gp::Int32> cmap;
    EXPECT_TRUE(cmap.isEmpty());
    EXPECT_EQ(cmap.size(), 0u);
    EXPECT_EQ(cmap.getAllocatedSize(), 0u);
    EXPECT_EQ(cmap.begin(), cmap.end());

    for (gp::Int32 i = 0; i < 32; ++i)
    {
        const gp::Pair<gp::CompactMap<gp::Int32, gp::Int32>::Iterator, bool> res = cmap.insert(i, (32 - i) * 10);
        EXPECT_TRUE(res.second);
    }
    EXPECT_EQ(cmap.size(), 32u);

    // Random-access iterator arithmetic & dense indexing.
    const gp::CompactMap<gp::Int32, gp::Int32>::Iterator itStart = cmap.begin();
    const gp::CompactMap<gp::Int32, gp::Int32>::Iterator itEnd = cmap.end();
    EXPECT_EQ(itEnd - itStart, 32);
    EXPECT_EQ((itStart + 5).key(), cmap.entryAt(5u).first);
    EXPECT_EQ((5 + itStart).value(), cmap.entryAt(5u).second);
    EXPECT_EQ(itStart[10].first, cmap.entryAt(10u).first);

    // Reverse iteration must visit all 32 entries densely.
    gp::USize revCount = 0u;
    for (gp::CompactMap<gp::Int32, gp::Int32>::ConstReverseIterator rit = cmap.rbegin(); rit != cmap.rend(); ++rit)
    {
        ++revCount;
    }
    EXPECT_EQ(revCount, 32u);

    // Erase during iteration must visit swapped tail elements without skipping any!
    gp::USize visited = 0u;
    for (gp::CompactMap<gp::Int32, gp::Int32>::Iterator it = cmap.begin(); it != cmap.end();)
    {
        ++visited;
        if ((it.key() % 2) == 0)
        {
            it = cmap.erase(it);
        }
        else
        {
            ++it;
        }
    }
    EXPECT_EQ(visited, 32u);
    EXPECT_EQ(cmap.size(), 16u);

    for (gp::Int32 i = 0; i < 32; ++i)
    {
        if ((i % 2) == 0)
        {
            EXPECT_FALSE(cmap.contains(i));
        }
        else
        {
            ASSERT_NE(cmap.findPtr(i), nullptr);
            EXPECT_EQ(*cmap.findPtr(i), (32 - i) * 10);
        }
    }

    // Sort by key and verify dense order AND hash index integrity!
    cmap.sortByKey();
    for (gp::USize i = 1u; i < cmap.size(); ++i)
    {
        EXPECT_LT(cmap.entryAt(i - 1u).first, cmap.entryAt(i).first);
    }
    for (gp::Int32 i = 1; i < 32; i += 2)
    {
        EXPECT_EQ(cmap.at(i), (32 - i) * 10);
    }

    // Sort by value and verify dense order AND hash index integrity!
    cmap.sortByValue();
    for (gp::USize i = 1u; i < cmap.size(); ++i)
    {
        EXPECT_LT(cmap.entryAt(i - 1u).second, cmap.entryAt(i).second);
    }
    for (gp::Int32 i = 1; i < 32; i += 2)
    {
        EXPECT_EQ(cmap.at(i), (32 - i) * 10);
    }
}

TEST(CompactMapTest, ModifiersHeterogeneousLookupMergeEqualityAndSsoAliasing)
{
    gp::CompactMap<gp::String, gp::Int32> cmap(
        {
          { gp::String("alpha"), 1 },
          {  gp::String("beta"), 2 }
    }
    );
    EXPECT_EQ(cmap.size(), 2u);
    EXPECT_TRUE(cmap.contains(gp::StringView("alpha")));
    EXPECT_TRUE(cmap.contains("beta"));
    EXPECT_EQ(cmap.at(gp::StringView("alpha")), 1);
    EXPECT_EQ(cmap.findOrDefault(gp::String("missing"), -7), -7);

    const gp::UInt64 h = cmap.getHash()(gp::StringView("beta"));
    EXPECT_EQ(cmap.findByHash(h, gp::StringView("beta")).value(), 2);

    EXPECT_FALSE(cmap.insertOrAssign(gp::StringView("beta"), 22).second);
    EXPECT_EQ(cmap.at("beta"), 22);
    EXPECT_TRUE(cmap.insertOrAssign(gp::StringView("gamma"), 3).second);
    cmap[gp::StringView("delta")] = 4;
    EXPECT_EQ(cmap.at("delta"), 4);

    gp::Int32 extracted = 0;
    EXPECT_TRUE(cmap.removeAndCopyValue(gp::StringView("gamma"), extracted));
    EXPECT_EQ(extracted, 3);
    EXPECT_FALSE(cmap.contains("gamma"));

    gp::CompactMap<gp::String, gp::Int32> other(
        {
          {    gp::String("beta"), 999 },
          { gp::String("epsilon"),   5 }
    }
    );
    cmap.merge(other);
    EXPECT_EQ(cmap.at("beta"), 22);
    EXPECT_EQ(cmap.at("epsilon"), 5);
    EXPECT_EQ(other.size(), 1u);

    gp::CompactMap<gp::String, gp::Int32> copyCmap(cmap);
    EXPECT_EQ(cmap, copyCmap);
    copyCmap["epsilon"] = 55;
    EXPECT_NE(cmap, copyCmap);

    // SSO self-aliasing during dense buffer growth!
    gp::CompactMap<gp::String, gp::Int32> aliasMap;
    (void)aliasMap.reserve(8u);
    for (gp::Int32 i = 0; i < 8; ++i)
    {
        gp::String k("item_");
        k.append(1u, static_cast<char>('a' + i));
        (void)aliasMap.insert(std::move(k), i);
    }
    const gp::StringView aliasedPrefix = aliasMap.find("item_a").key().view().substr(0u, 4u);
    const gp::Pair<gp::CompactMap<gp::String, gp::Int32>::Iterator, bool> aliasRes =
        aliasMap.tryEmplace(aliasedPrefix, 999);
    EXPECT_TRUE(aliasRes.second);
    EXPECT_EQ(aliasRes.first.key(), gp::StringView("item"));
    EXPECT_EQ(aliasRes.first.value(), 999);
}

TEST(CompactMapTest, LifecycleMoveOnlyAllocatorsAndRelocatability)
{
    static_assert(gp::concepts::IsRelocatable<gp::CompactMap<gp::Int32, gp::Int32>>);
    static_assert(!gp::concepts::IsRelocatable<gp::InlineCompactMap<gp::Int32, gp::Int32, 256u>>);

    CompactLifecycleTracker::resetCounts();
    {
        gp::CompactMap<CompactLifecycleTracker, CompactLifecycleTracker> cmap;
        for (gp::Int32 i = 0; i < 50; ++i)
        {
            (void)cmap.emplace(CompactLifecycleTracker(i), i * 3);
        }
        cmap.sortByKey();
        for (gp::Int32 i = 0; i < 25; ++i)
        {
            EXPECT_TRUE(cmap.erase(CompactLifecycleTracker(i)));
        }
        EXPECT_TRUE(cmap.shrinkToFit());
        EXPECT_EQ(cmap.size(), 25u);
    }
    EXPECT_EQ(CompactLifecycleTracker::s_constructCount, CompactLifecycleTracker::s_destructCount);

    // Move-only key and value + sorting!
    gp::CompactMap<gp::UniquePtr<gp::Int32>, gp::UniquePtr<gp::Int32>> umap;
    for (gp::Int32 i = 0; i < 16; ++i)
    {
        (void)umap.tryEmplace(gp::makeUnique<gp::Int32>(i), gp::makeUnique<gp::Int32>(i * 10));
    }
    EXPECT_EQ(umap.size(), 16u);
    (void)umap.erase(umap.begin());
    EXPECT_EQ(umap.size(), 15u);

    // Engine allocators
    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchCompactMap<gp::Int32, gp::Int32> sm;
        for (gp::Int32 i = 0; i < 32; ++i)
        {
            (void)sm.insert(i, i * 2);
        }
        EXPECT_EQ(sm.at(15), 30);
    }
    {
        gp::memory::LinearAllocator arena(32u * 1024u);
        gp::memory::PolymorphicAllocator poly(&arena);
        gp::PolymorphicCompactMap<gp::Int32, gp::Int32> pm(poly);
        for (gp::Int32 i = 0; i < 32; ++i)
        {
            (void)pm.insert(i, i * 3);
        }
        EXPECT_EQ(pm.at(31), 93);
    }
    {
        gp::InlineCompactMap<gp::Int32, gp::Int32, 512u> im;
        for (gp::Int32 i = 0; i < 64; ++i)
        {
            (void)im.insert(i, i + 1);
        }
        EXPECT_EQ(im.size(), 64u);
        EXPECT_EQ(im.at(63), 64);
    }
    {
        gp::FixedCompactMap<gp::Int32, gp::Int32, 512u> fm;
        gp::Int32 inserted = 0;
        for (gp::Int32 i = 0; i < 128; ++i)
        {
            if (!fm.insert(i, i).second)
            {
                break;
            }
            ++inserted;
        }
        EXPECT_GT(inserted, 0);
        EXPECT_LT(inserted, 128);
        EXPECT_EQ(fm.size(), static_cast<gp::USize>(inserted));
    }
}

// =====================================================================================================================
// 2. gp::CompactMultiMap Tests
// =====================================================================================================================

TEST(CompactMultiMapTest, DuplicatesTailSwapEraseAllCollisionsAndEquality)
{
    static_assert(gp::concepts::IsRelocatable<gp::CompactMultiMap<gp::Int32, gp::Int32>>);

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
    gp::CompactMultiMap<gp::Int32, gp::Int32, CompactConstantHash> collided;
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

}   // namespace gp::tests
