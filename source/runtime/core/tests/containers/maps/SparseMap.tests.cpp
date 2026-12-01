// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/maps/SparseMap.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/String.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::tests
{

namespace
{

struct SparseLifecycleTracker
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void resetCounts() noexcept
    {
        s_constructCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 id{ 0 };

    SparseLifecycleTracker() noexcept
        : id(0)
    {
        ++s_constructCount;
    }

    explicit SparseLifecycleTracker(const gp::Int32 inId) noexcept
        : id(inId)
    {
        ++s_constructCount;
    }

    SparseLifecycleTracker(const SparseLifecycleTracker& other) noexcept
        : id(other.id)
    {
        ++s_constructCount;
    }

    SparseLifecycleTracker(SparseLifecycleTracker&& other) noexcept
        : id(other.id)
    {
        other.id = -1;
        ++s_constructCount;
    }

    SparseLifecycleTracker& operator=(const SparseLifecycleTracker& other) noexcept = default;
    SparseLifecycleTracker& operator=(SparseLifecycleTracker&& other) noexcept = default;

    ~SparseLifecycleTracker() noexcept
    {
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const SparseLifecycleTracker& other) const noexcept
    {
        return id == other.id;
    }

    [[nodiscard]] gp::UInt64 hash() const noexcept
    {
        return gp::hashing::hashOf(id);
    }
};

struct SparseConstantHash
{
    template <typename InKey>
    [[nodiscard]] gp::UInt64 operator()(const InKey&) const noexcept
    {
        return 0xDEADBEEF00000001ULL;
    }
};

}   // namespace

// =====================================================================================================================
// 1. gp::SparseMap Tests
// =====================================================================================================================

TEST(SparseMapTest, StableSlotIdsFreeListReuseAndCompaction)
{
    gp::SparseMap<gp::Int32, gp::Int32> smap;
    EXPECT_TRUE(smap.isEmpty());
    EXPECT_EQ(smap.size(), 0u);
    EXPECT_EQ(smap.holeCount(), 0u);
    EXPECT_EQ(smap.getAllocatedSize(), 0u);
    EXPECT_FALSE(smap.isValidId(gp::MapSlotId::invalid()));

    gp::Vector<gp::MapSlotId> ids;
    for (gp::Int32 i = 0; i < 160; ++i)
    {
        const gp::Pair<gp::MapSlotId, bool> res = smap.insertWithId(i, i * 10);
        EXPECT_TRUE(res.second);
        EXPECT_TRUE(res.first.isValid());
        ids.pushBack(res.first);
    }
    EXPECT_EQ(smap.size(), 160u);
    EXPECT_EQ(smap.holeCount(), 0u);

    // Erase 120 middle entries, creating > 64 contiguous holes (exercises multi-word BitWord iteration!).
    for (gp::Int32 i = 10; i < 130; ++i)
    {
        EXPECT_TRUE(smap.eraseById(ids[static_cast<gp::USize>(i)]));
        EXPECT_FALSE(smap.isValidId(ids[static_cast<gp::USize>(i)]));
    }
    EXPECT_EQ(smap.size(), 40u);
    EXPECT_EQ(smap.holeCount(), 120u);

    // All surviving MapSlotIds MUST remain valid and untouched across erasures AND bucket rehash!
    EXPECT_TRUE(smap.rehash(256u));
    for (gp::Int32 i = 0; i < 10; ++i)
    {
        const gp::MapSlotId id = ids[static_cast<gp::USize>(i)];
        ASSERT_TRUE(smap.isValidId(id));
        EXPECT_EQ(smap.keyById(id), i);
        EXPECT_EQ(smap.valueById(id), i * 10);
    }
    for (gp::Int32 i = 130; i < 160; ++i)
    {
        const gp::MapSlotId id = ids[static_cast<gp::USize>(i)];
        ASSERT_TRUE(smap.isValidId(id));
        EXPECT_EQ(smap.keyById(id), i);
        EXPECT_EQ(smap.valueById(id), i * 10);
    }

    // Word-accelerated iterator must skip all 120 holes and yield exactly 40 entries in slot order.
    gp::Int32 prevKey = -1;
    gp::USize count = 0u;
    for (gp::SparseMap<gp::Int32, gp::Int32>::ConstIterator it = smap.cbegin(); it != smap.cend(); ++it)
    {
        EXPECT_GT(it.key(), prevKey);
        EXPECT_TRUE(smap.isValidId(it.id()));
        prevKey = it.key();
        ++count;
    }
    EXPECT_EQ(count, 40u);

    // New insertion must reuse a free-list hole rather than increasing maxSlotIndex()!
    const gp::USize highWaterBefore = smap.maxSlotIndex();
    const gp::Pair<gp::MapSlotId, bool> reused = smap.insertWithId(9999, 99990);
    EXPECT_TRUE(reused.second);
    EXPECT_EQ(smap.maxSlotIndex(), highWaterBefore);
    EXPECT_EQ(smap.holeCount(), 119u);
    EXPECT_EQ(smap.valueById(reused.first), 99990);

    // Erase reused key and test compactStable() preserves exact relative key order!
    EXPECT_TRUE(smap.eraseById(reused.first));
    smap.compactStable();
    EXPECT_EQ(smap.size(), 40u);
    EXPECT_EQ(smap.holeCount(), 0u);
    EXPECT_EQ(smap.maxSlotIndex(), 40u);

    prevKey = -1;
    for (gp::USize i = 0u; i < 40u; ++i)
    {
        const gp::MapSlotId id(static_cast<gp::UInt32>(i));
        ASSERT_TRUE(smap.isValidId(id));
        EXPECT_GT(smap.keyById(id), prevKey);
        EXPECT_EQ(smap.at(smap.keyById(id)), smap.valueById(id));
        prevKey = smap.keyById(id);
    }

    // Create holes again and test unstable compact() + shrinkToFit()!
    for (gp::Int32 i = 0; i < 10; ++i)
    {
        EXPECT_TRUE(smap.erase(i));
    }
    EXPECT_EQ(smap.holeCount(), 10u);
    smap.compact();
    EXPECT_EQ(smap.holeCount(), 0u);
    EXPECT_EQ(smap.maxSlotIndex(), 30u);
    for (gp::Int32 i = 130; i < 160; ++i)
    {
        EXPECT_EQ(smap.at(i), i * 10);
    }

    EXPECT_TRUE(smap.shrinkToFit());
    EXPECT_EQ(smap.capacity(), 30u);
}

TEST(SparseMapTest, ModifiersHeterogeneousLookupMergeEqualityAndSsoAliasing)
{
    gp::SparseMap<gp::String, gp::Int32> smap(
        {
          {  gp::String("bone_root"), 0 },
          { gp::String("bone_spine"), 1 }
    }
    );
    EXPECT_TRUE(smap.contains(gp::StringView("bone_root")));
    EXPECT_TRUE(smap.contains("bone_spine"));
    EXPECT_EQ(smap.at("bone_spine"), 1);
    EXPECT_EQ(smap.findOrDefault(gp::String("missing"), -1), -1);

    const gp::UInt64 h = smap.getHash()(gp::StringView("bone_spine"));
    const gp::MapSlotId spineId = smap.findIdByHash(h, gp::StringView("bone_spine"));
    ASSERT_TRUE(smap.isValidId(spineId));
    EXPECT_EQ(smap.valueById(spineId), 1);

    EXPECT_FALSE(smap.insertOrAssign(gp::StringView("bone_spine"), 11).second);
    EXPECT_EQ(smap.valueById(spineId), 11);
    EXPECT_TRUE(smap.insertOrAssign(gp::StringView("bone_head"), 2).second);
    smap[gp::StringView("bone_arm")] = 3;
    EXPECT_EQ(smap.at("bone_arm"), 3);

    gp::Int32 extracted = 0;
    EXPECT_TRUE(smap.removeAndCopyValue(gp::StringView("bone_head"), extracted));
    EXPECT_EQ(extracted, 2);

    gp::SparseMap<gp::String, gp::Int32> other(
        {
          { gp::String("bone_spine"), 99 },
          {   gp::String("bone_leg"),  4 }
    }
    );
    smap.merge(other);
    EXPECT_EQ(smap.at("bone_spine"), 11);
    EXPECT_EQ(smap.at("bone_leg"), 4);
    EXPECT_EQ(other.size(), 1u);

    const gp::SparseMap<gp::String, gp::Int32> copy(smap);
    EXPECT_EQ(smap, copy);

    // SSO self-aliasing during slot-block growth!
    gp::SparseMap<gp::String, gp::Int32> aliasMap;
    (void)aliasMap.reserve(8u);
    for (gp::Int32 i = 0; i < 8; ++i)
    {
        gp::String k("joint_");
        k.append(1u, static_cast<char>('a' + i));
        (void)aliasMap.insert(std::move(k), i);
    }
    const gp::StringView aliasedPrefix = aliasMap.find("joint_a").key().view().substr(0u, 5u);
    const gp::Pair<gp::SparseMap<gp::String, gp::Int32>::Iterator, bool> res = aliasMap.tryEmplace(aliasedPrefix, 555);
    EXPECT_TRUE(res.second);
    EXPECT_EQ(res.first.key(), gp::StringView("joint"));
    EXPECT_EQ(res.first.value(), 555);
}

TEST(SparseMapTest, LifecycleMoveOnlyAllocatorsAndRelocatability)
{
    static_assert(gp::concepts::IsRelocatable<gp::SparseMap<gp::Int32, gp::Int32>>);
    static_assert(!gp::concepts::IsRelocatable<gp::InlineSparseMap<gp::Int32, gp::Int32, 256u>>);

    SparseLifecycleTracker::resetCounts();
    {
        gp::SparseMap<SparseLifecycleTracker, SparseLifecycleTracker> smap;
        for (gp::Int32 i = 0; i < 64; ++i)
        {
            (void)smap.emplace(SparseLifecycleTracker(i), i * 2);
        }
        for (gp::Int32 i = 0; i < 32; ++i)
        {
            EXPECT_TRUE(smap.erase(SparseLifecycleTracker(i)));
        }
        smap.compact();
        EXPECT_EQ(smap.size(), 32u);
        smap.clear();
        EXPECT_TRUE(smap.isEmpty());
    }
    EXPECT_EQ(SparseLifecycleTracker::s_constructCount, SparseLifecycleTracker::s_destructCount);

    gp::SparseMap<gp::UniquePtr<gp::Int32>, gp::UniquePtr<gp::Int32>> umap;
    const gp::Pair<gp::MapSlotId, bool> uRes =
        umap.emplaceWithId(gp::makeUnique<gp::Int32>(1), gp::makeUnique<gp::Int32>(100));
    EXPECT_TRUE(uRes.second);
    EXPECT_EQ(*umap.valueById(uRes.first), 100);

    // Engine allocators
    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchSparseMap<gp::Int32, gp::Int32> sm;
        for (gp::Int32 i = 0; i < 32; ++i)
        {
            (void)sm.insert(i, i * 4);
        }
        EXPECT_EQ(sm.at(12), 48);
    }
    {
        gp::memory::LinearAllocator arena(32u * 1024u);
        gp::memory::PolymorphicAllocator poly(&arena);
        gp::PolymorphicSparseMap<gp::Int32, gp::Int32> pm(poly);
        for (gp::Int32 i = 0; i < 32; ++i)
        {
            (void)pm.insert(i, i * 5);
        }
        EXPECT_EQ(pm.at(31), 155);
    }
    {
        gp::InlineSparseMap<gp::Int32, gp::Int32, 512u> im;
        for (gp::Int32 i = 0; i < 64; ++i)
        {
            (void)im.insert(i, i + 7);
        }
        EXPECT_EQ(im.size(), 64u);
        EXPECT_EQ(im.at(63), 70);
    }
    {
        gp::FixedSparseMap<gp::Int32, gp::Int32, 512u> fm;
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

TEST(SparseMapTest, SelfCritiqueSafeIdLookupsByHashParityOverAlignedOverflowAndWordScan)
{
    struct alignas(64) AlignedNode
    {
        gp::UInt64 x{ 0u };
        gp::UInt64 y{ 0u };
    };

    gp::SparseMap<gp::Int32, AlignedNode> alignedMap;
    const gp::Pair<gp::MapSlotId, bool> r1 = alignedMap.insertWithId(1, AlignedNode{ 11u, 22u });
    ASSERT_TRUE(r1.second);
    EXPECT_EQ(reinterpret_cast<gp::UIntPtr>(alignedMap.findPtrById(r1.first)) % 64u, 0u);

    // Safe non-asserting findPtrById / findById for valid, invalid, and erased IDs.
    gp::SparseMap<gp::String, gp::Int32> smap;
    EXPECT_FLOAT_EQ(smap.maxLoadFactor(), 1.0f);
    EXPECT_GT(smap.maxSize(), 0u);
    EXPECT_EQ(smap.findPtrById(gp::MapSlotId::invalid()), nullptr);
    EXPECT_EQ(smap.findById(gp::MapSlotId::invalid()), smap.end());

    const gp::Pair<gp::MapSlotId, bool> idA = smap.insertWithId(gp::String("node_a"), 100);
    const gp::Pair<gp::MapSlotId, bool> idB = smap.insertWithId(gp::String("node_b"), 200);
    ASSERT_NE(smap.findPtrById(idA.first), nullptr);
    EXPECT_EQ(*smap.findPtrById(idA.first), 100);
    EXPECT_EQ(smap.findById(idB.first).value(), 200);

    EXPECT_TRUE(smap.eraseById(idA.first));
    EXPECT_EQ(smap.findPtrById(idA.first), nullptr);
    EXPECT_EQ(smap.findById(idA.first), smap.end());

    // Precomputed-hash findByHash / findPtrByHash / containsByHash parity.
    const gp::UInt64 hB = smap.getHash()(gp::StringView("node_b"));
    const gp::UInt64 hMiss = smap.getHash()(gp::StringView("node_a"));
    EXPECT_EQ(smap.findByHash(hB, gp::StringView("node_b")).value(), 200);
    ASSERT_NE(smap.findPtrByHash(hB, gp::StringView("node_b")), nullptr);
    EXPECT_TRUE(smap.containsByHash(hB, gp::StringView("node_b")));
    EXPECT_FALSE(smap.containsByHash(hMiss, gp::StringView("node_a")));

    // Overflow reserve/rehash must fail cleanly.
    EXPECT_FALSE(smap.reserve(gp::NumericLimits<gp::USize>::max()));
    EXPECT_FALSE(smap.rehash(gp::NumericLimits<gp::USize>::max()));
    EXPECT_EQ(smap.size(), 1u);

    // Word-accelerated rebuildBucketsInPlace + destroyAllLiveSlots over > 256 sparse holes!
    SparseLifecycleTracker::resetCounts();
    {
        gp::SparseMap<gp::Int32, SparseLifecycleTracker> sparseHoles;
        for (gp::Int32 i = 0; i < 300; ++i)
        {
            (void)sparseHoles.emplace(i, i);
        }
        for (gp::Int32 i = 0; i < 300; ++i)
        {
            if ((i % 50) != 0)
            {
                EXPECT_TRUE(sparseHoles.erase(i));
            }
        }
        EXPECT_EQ(sparseHoles.size(), 6u);
        EXPECT_EQ(sparseHoles.holeCount(), 294u);
        EXPECT_TRUE(sparseHoles.rehash(64u));
        for (gp::Int32 i = 0; i < 300; i += 50)
        {
            EXPECT_EQ(sparseHoles.at(i).id, i);
        }
    }
    EXPECT_EQ(SparseLifecycleTracker::s_constructCount, SparseLifecycleTracker::s_destructCount);

    // Undersized FixedSparseMap rollback on initial reserve failure leaves clean empty state.
    gp::FixedSparseMap<gp::Int32, gp::Int32, 64u> tiny;
    EXPECT_FALSE(tiny.reserve(100u));
    EXPECT_EQ(tiny.size(), 0u);
    EXPECT_EQ(tiny.getAllocatedSize(), 0u);
}

}   // namespace gp::tests
