// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/maps/MultiMap.hpp"
#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::tests
{

namespace
{

struct MultiMapLifecycleTracker
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void resetCounts() noexcept
    {
        s_constructCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 id{ 0 };

    MultiMapLifecycleTracker() noexcept
        : id(0)
    {
        ++s_constructCount;
    }

    explicit MultiMapLifecycleTracker(const gp::Int32 inId) noexcept
        : id(inId)
    {
        ++s_constructCount;
    }

    MultiMapLifecycleTracker(const MultiMapLifecycleTracker& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
    }

    MultiMapLifecycleTracker(MultiMapLifecycleTracker&& other) noexcept
        : id(other.id)
    {
        other.id = -1;
        ++s_constructCount;
    }

    MultiMapLifecycleTracker& operator=(const MultiMapLifecycleTracker& other) noexcept = default;
    MultiMapLifecycleTracker& operator=(MultiMapLifecycleTracker&& other) noexcept = default;

    ~MultiMapLifecycleTracker() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const MultiMapLifecycleTracker& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

struct MultiConstantHash
{
    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return 0x5555555555555555ULL;
    }
};

}   // namespace

TEST(MultiMapTest, DefaultStateDuplicateInsertionCountFindAllAndForEachKey)
{
    gp::MultiMap<gp::String, gp::Int32> mmap;
    EXPECT_TRUE(mmap.isEmpty());
    EXPECT_EQ(mmap.size(), 0u);
    EXPECT_EQ(mmap.getAllocatedSize(), 0u);
    EXPECT_EQ(mmap.count("missing"), 0u);
    EXPECT_FALSE(mmap.contains("missing"));

    (void)mmap.insert(gp::String("tag"), 10);
    (void)mmap.insert(gp::String("tag"), 20);
    (void)mmap.insert(gp::String("tag"), 30);
    (void)mmap.insert(gp::String("other"), 99);

    EXPECT_EQ(mmap.size(), 4u);
    EXPECT_EQ(mmap.count(gp::StringView("tag")), 3u);
    EXPECT_EQ(mmap.count("other"), 1u);
    EXPECT_TRUE(mmap.contains("tag"));
    ASSERT_NE(mmap.findPtr("other"), nullptr);
    EXPECT_EQ(*mmap.findPtr("other"), 99);

    gp::Vector<gp::Int32> foundValues;
    const gp::USize foundCount = mmap.findAll(gp::StringView("tag"), foundValues);
    EXPECT_EQ(foundCount, 3u);
    EXPECT_EQ(foundValues.size(), 3u);

    gp::Int32 sum = 0;
    const gp::USize visited = mmap.forEachKey(
        gp::StringView("tag"),
        [&sum](gp::Int32& val) -> void
    {
        val += 1;
        sum += val;
    }
    );
    EXPECT_EQ(visited, 3u);
    EXPECT_EQ(sum, 63);   // 11 + 21 + 31

    // insertUnique rejects exact (key, value) duplicate, accepts distinct value.
    const gp::Pair<gp::MultiMap<gp::String, gp::Int32>::Iterator, bool> dupRes =
        mmap.insertUnique(gp::String("tag"), 11);
    EXPECT_FALSE(dupRes.second);
    const gp::Pair<gp::MultiMap<gp::String, gp::Int32>::Iterator, bool> uniqRes =
        mmap.insertUnique(gp::String("tag"), 40);
    EXPECT_TRUE(uniqRes.second);
    EXPECT_EQ(mmap.count("tag"), 4u);

    // Precomputed hash lookup.
    const gp::UInt64 preHash = mmap.getHash()(gp::StringView("other"));
    EXPECT_EQ(mmap.findByHash(preHash, gp::StringView("other")).value(), 99);
}

TEST(MultiMapTest, EraseOneEraseSingleEraseAllEraseIteratorAndEraseIf)
{
    gp::MultiMap<gp::Int32, gp::Int32> mmap(
        {
          { 1,  10 },
          { 1,  20 },
          { 1,  20 },
          { 1,  30 },
          { 2, 100 },
          { 3, 200 }
    }
    );
    EXPECT_EQ(mmap.size(), 6u);
    EXPECT_EQ(mmap.count(1), 4u);

    EXPECT_TRUE(mmap.eraseSingle(1, 20));
    EXPECT_EQ(mmap.count(1), 3u);
    EXPECT_FALSE(mmap.eraseSingle(1, 999));

    EXPECT_TRUE(mmap.eraseOne(1));
    EXPECT_EQ(mmap.count(1), 2u);

    EXPECT_EQ(mmap.eraseAll(1), 2u);
    EXPECT_EQ(mmap.count(1), 0u);
    EXPECT_FALSE(mmap.contains(1));

    const gp::USize erased = mmap.eraseIf(
        [](const gp::Int32& k, const gp::Int32&) -> bool
    {
        return k == 2;
    }
    );
    EXPECT_EQ(erased, 1u);
    EXPECT_EQ(mmap.size(), 1u);

    const gp::MultiMap<gp::Int32, gp::Int32>::Iterator after = mmap.erase(mmap.begin());
    EXPECT_EQ(after, mmap.end());
    EXPECT_TRUE(mmap.isEmpty());
}

TEST(MultiMapTest, MultisetEqualityMergeSwapCopyMoveAndCollisionChurn)
{
    gp::MultiMap<gp::Int32, gp::Int32> a(
        {
          { 1, 10 },
          { 1, 20 },
          { 2, 30 }
    }
    );
    gp::MultiMap<gp::Int32, gp::Int32> b(
        {
          { 2, 30 },
          { 1, 20 },
          { 1, 10 }
    }
    );
    gp::MultiMap<gp::Int32, gp::Int32> c(
        {
          { 1, 10 },
          { 1, 10 },
          { 2, 30 }
    }
    );

    EXPECT_EQ(a, b);
    EXPECT_NE(a, c);

    gp::MultiMap<gp::Int32, gp::Int32> d(
        {
          { 1, 50 },
          { 3, 60 }
    }
    );
    a.merge(d);
    EXPECT_EQ(a.size(), 5u);
    EXPECT_EQ(a.count(1), 3u);
    EXPECT_TRUE(d.isEmpty());

    gp::swap(a, b);
    EXPECT_EQ(b.size(), 5u);
    EXPECT_EQ(a.size(), 3u);

    // Collision stress + tombstone reclamation.
    gp::MultiMap<gp::Int32, gp::Int32, MultiConstantHash> collided;
    for (gp::Int32 i = 0; i < 60; ++i)
    {
        (void)collided.insert(i % 5, i);
    }
    EXPECT_EQ(collided.size(), 60u);
    EXPECT_EQ(collided.count(0), 12u);
    EXPECT_EQ(collided.eraseAll(0), 12u);
    EXPECT_EQ(collided.eraseAll(2), 12u);
    EXPECT_EQ(collided.size(), 36u);
    EXPECT_TRUE(collided.shrinkToFit());
    EXPECT_EQ(collided.count(1), 12u);
    EXPECT_EQ(collided.count(3), 12u);
    EXPECT_EQ(collided.count(4), 12u);
}

TEST(MultiMapTest, LifecycleAllocatorsAndRelocatability)
{
    static_assert(gp::concepts::IsRelocatable<gp::MultiMap<gp::Int32, gp::Int32>>);
    static_assert(!gp::concepts::IsRelocatable<gp::InlineMultiMap<gp::Int32, gp::Int32, 256u>>);

    MultiMapLifecycleTracker::resetCounts();
    {
        gp::MultiMap<MultiMapLifecycleTracker, MultiMapLifecycleTracker> mmap;
        for (gp::Int32 i = 0; i < 40; ++i)
        {
            (void)mmap.emplace(MultiMapLifecycleTracker(i % 8), i * 2);
        }
        gp::MultiMap<MultiMapLifecycleTracker, MultiMapLifecycleTracker> copy(mmap);
        gp::MultiMap<MultiMapLifecycleTracker, MultiMapLifecycleTracker> moved(std::move(copy));
        EXPECT_EQ(moved.size(), 40u);
        EXPECT_EQ(moved.eraseAll(MultiMapLifecycleTracker(3)), 5u);
        moved.clear();
        EXPECT_TRUE(moved.isEmpty());
    }
    EXPECT_EQ(MultiMapLifecycleTracker::s_constructCount, MultiMapLifecycleTracker::s_destructCount);

    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchMultiMap<gp::Int32, gp::Int32> sm;
        (void)sm.insert(1, 1);
        (void)sm.insert(1, 2);
        EXPECT_EQ(sm.count(1), 2u);
    }

    {
        gp::memory::LinearAllocator arena(32u * 1024u);
        gp::memory::PolymorphicAllocator poly(&arena);
        gp::PolymorphicMultiMap<gp::Int32, gp::Int32> pm(poly);
        (void)pm.insert(5, 10);
        (void)pm.insert(5, 20);
        EXPECT_EQ(pm.count(5), 2u);
    }

    {
        gp::InlineMultiMap<gp::Int32, gp::Int32, 512u> im;
        for (gp::Int32 i = 0; i < 64; ++i)
        {
            (void)im.insert(i % 4, i);
        }
        EXPECT_EQ(im.size(), 64u);
        EXPECT_EQ(im.count(2), 16u);
    }

    {
        gp::FixedMultiMap<gp::Int32, gp::Int32, 256u> fm;
        gp::USize count = 0u;
        for (gp::Int32 i = 0; i < 64; ++i)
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

TEST(MultiMapTest, PrecomputedHashParityOverflowReserveMoveOnlyAndSsoAliasing)
{
    gp::MultiMap<gp::String, gp::Int32> mmap;
    (void)mmap.insert(gp::String("alpha"), 1);
    (void)mmap.insert(gp::String("alpha"), 2);

    const gp::UInt64 alphaHash = mmap.getHash()(gp::StringView("alpha"));
    const gp::UInt64 missHash = mmap.getHash()(gp::StringView("missing"));
    ASSERT_NE(mmap.findPtrByHash(alphaHash, gp::StringView("alpha")), nullptr);
    EXPECT_TRUE(mmap.containsByHash(alphaHash, gp::StringView("alpha")));
    EXPECT_FALSE(mmap.containsByHash(missHash, gp::StringView("missing")));
    EXPECT_EQ(mmap.findPtrByHash(missHash, gp::StringView("missing")), nullptr);

    const gp::MultiMap<gp::String, gp::Int32>& cMmap = mmap;
    ASSERT_NE(cMmap.findPtrByHash(alphaHash, gp::StringView("alpha")), nullptr);
    EXPECT_NE(cMmap.findByHash(alphaHash, gp::StringView("alpha")), cMmap.end());

    // Overflow reserve fails cleanly while preserving existing entries.
    EXPECT_FALSE(mmap.reserve(gp::NumericLimits<gp::USize>::max()));
    EXPECT_EQ(mmap.count("alpha"), 2u);

    // Move-only values in MultiMap.
    gp::MultiMap<gp::Int32, gp::UniquePtr<gp::Int32>> umap;
    (void)umap.emplace(7, gp::makeUnique<gp::Int32>(11));
    (void)umap.emplace(7, gp::makeUnique<gp::Int32>(22));
    EXPECT_EQ(umap.count(7), 2u);
    gp::Int32 total = 0;
    EXPECT_EQ(
        umap.forEachKey(
            7,
            [&total](const gp::UniquePtr<gp::Int32>& p) -> void
    {
        total += *p;
    }
        ),
        2u
    );
    EXPECT_EQ(total, 33);

    // SSO self-aliasing during rehash.
    gp::MultiMap<gp::String, gp::Int32> aliasMap;
    (void)aliasMap.reserve(14u);
    for (gp::Int32 i = 0; i < 14; ++i)
    {
        gp::String k("tag_");
        k.append(1u, static_cast<char>('a' + i));
        (void)aliasMap.insert(std::move(k), i);
    }
    const gp::StringView aliasedPrefix = aliasMap.find("tag_a").key().view().substr(0u, 3u);
    const gp::MultiMap<gp::String, gp::Int32>::Iterator inserted = aliasMap.emplace(aliasedPrefix, 555);
    EXPECT_NE(inserted, aliasMap.end());
    EXPECT_EQ(inserted.key(), gp::StringView("tag"));
    EXPECT_EQ(inserted.value(), 555);
}

}   // namespace gp::tests
