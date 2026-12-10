// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/streaming/PageDependencyTracker.hpp"
#include "geometry/ClusterPage.hpp"
#include "geometry/ClusterPageDependencies.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Makes a virtual page range as `GeometryPagePool::registerMeshPages` would return it.
[[nodiscard]] VirtualPageRange makeRange(const UInt32 base, const UInt32 pageCount)
{
    VirtualPageRange range{};
    range.baseVirtualPageId = base;
    range.pageCount = pageCount;
    range.allocation.offset = base;
    range.allocation.metadata = 0u;
    return range;
}

/// @brief Three pages: page 0 holds root group 0, group 1 is split in two parts across pages 1 and 2.
struct SplitGroupMesh
{
    rendercore::ClusterPageDependencyRange ranges[3]{
        rendercore::ClusterPageDependencyRange{ 0u, 0u, 0u },
        rendercore::ClusterPageDependencyRange{ 0u, 1u, 1u }, // Parent 0, part 2.
        rendercore::ClusterPageDependencyRange{ 2u, 1u, 1u }, // Parent 0, part 1.
    };
    UInt32 pages[4]{ 0u, 2u, 0u, 1u };
    rendercore::ClusterPageFixupEntry fixups[5]{
        rendercore::ClusterPageFixupEntry{ 0u, 0u, 0u, rendercore::kClusterPageInvalidIndex },
        rendercore::ClusterPageFixupEntry{ 1u, 0u, 1u,                                   0u },
        rendercore::ClusterPageFixupEntry{ 1u, 1u, 1u,                                   0u },
        rendercore::ClusterPageFixupEntry{ 2u, 0u, 1u,                                   0u },
        rendercore::ClusterPageFixupEntry{ 2u, 1u, 1u,                                   0u },
    };

    [[nodiscard]] PageDependencyDesc makeDesc() const
    {
        PageDependencyDesc desc{};
        desc.ranges = gp::ConstVectorView<rendercore::ClusterPageDependencyRange>(ranges, 3u);
        desc.pages = gp::ConstVectorView<UInt32>(pages, 4u);
        desc.fixups = gp::ConstVectorView<rendercore::ClusterPageFixupEntry>(fixups, 5u);
        return desc;
    }
};

}   // namespace

TEST(PageDependencyTrackerTest, TwoPartGroupNeverReportsLoadedWithOnePartResident)
{
    constexpr UInt32 kBase = 4u;
    PageDependencyTracker tracker(16u);
    const SplitGroupMesh mesh{};
    ASSERT_TRUE(tracker.registerMesh(makeRange(kBase, 3u), mesh.makeDesc()));

    EXPECT_FALSE(tracker.isGroupLoaded(kBase, 0u));
    tracker.onPageResident(kBase + 0u);
    EXPECT_TRUE(tracker.isGroupLoaded(kBase, 0u));

    tracker.onPageResident(kBase + 1u);
    EXPECT_FALSE(tracker.isGroupLoaded(kBase, 1u));
    tracker.onPageResident(kBase + 1u);   // A repeated notification must not count the part twice.
    EXPECT_FALSE(tracker.isGroupLoaded(kBase, 1u));

    tracker.onPageResident(kBase + 2u);
    EXPECT_TRUE(tracker.isGroupLoaded(kBase, 1u));

    // Releasing either part clears the bit before the slot is reused.
    tracker.onPageReleased(kBase + 1u);
    EXPECT_FALSE(tracker.isGroupLoaded(kBase, 1u));
    EXPECT_TRUE(tracker.isGroupLoaded(kBase, 0u));
    EXPECT_FALSE(tracker.isGroupLoaded(kBase, 7u));
}

TEST(PageDependencyTrackerTest, ExposesParentAndPartDependenciesAsVirtualPages)
{
    constexpr UInt32 kBase = 8u;
    PageDependencyTracker tracker(16u);
    const SplitGroupMesh mesh{};
    ASSERT_TRUE(tracker.registerMesh(makeRange(kBase, 3u), mesh.makeDesc()));

    const gp::ConstVectorView<UInt32> parents = tracker.getParentDependencies(kBase + 2u);
    ASSERT_EQ(parents.size(), 1u);
    EXPECT_EQ(parents[0u], kBase + 0u);
    const gp::ConstVectorView<UInt32> parts = tracker.getPartDependencies(kBase + 2u);
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_EQ(parts[0u], kBase + 1u);
    EXPECT_TRUE(tracker.getParentDependencies(kBase + 0u).isEmpty());
    EXPECT_TRUE(tracker.getParentDependencies(3u).isEmpty());   // Unregistered page.

    tracker.unregisterMesh(makeRange(kBase, 3u));
    EXPECT_TRUE(tracker.getParentDependencies(kBase + 2u).isEmpty());
}

TEST(PageDependencyTrackerTest, RejectsCyclicOrOutOfRangeTables)
{
    PageDependencyTracker tracker(16u);
    SplitGroupMesh mesh{};

    // Page 1 naming page 2 (finer) as its parent would let both pages wait on each other.
    mesh.pages[0u] = 2u;
    EXPECT_FALSE(tracker.registerMesh(makeRange(0u, 3u), mesh.makeDesc()));

    mesh.pages[0u] = 0u;
    mesh.pages[1u] = 9u;   // Part page outside the mesh.
    EXPECT_FALSE(tracker.registerMesh(makeRange(0u, 3u), mesh.makeDesc()));

    mesh.pages[1u] = 2u;
    EXPECT_TRUE(tracker.registerMesh(makeRange(0u, 3u), mesh.makeDesc()));
    EXPECT_FALSE(tracker.registerMesh(makeRange(0u, 3u), mesh.makeDesc()));   // Already registered.
}

TEST(PageDependencyTrackerTest, PriorityPropagationRanksParentsAboveChildren)
{
    // Chain 0 <- 1 <- 2 (each page's parent is the previous one).
    const rendercore::ClusterPageDependencyRange ranges[3]{
        rendercore::ClusterPageDependencyRange{ 0u, 0u, 0u },
        rendercore::ClusterPageDependencyRange{ 0u, 1u, 0u },
        rendercore::ClusterPageDependencyRange{ 1u, 1u, 0u },
    };
    const UInt32 pages[2]{ 0u, 1u };
    PageDependencyDesc desc{};
    desc.ranges = gp::ConstVectorView<rendercore::ClusterPageDependencyRange>(ranges, 3u);
    desc.pages = gp::ConstVectorView<UInt32>(pages, 2u);

    PageDependencyTracker tracker(8u);
    ASSERT_TRUE(tracker.registerMesh(makeRange(0u, 3u), desc));

    gp::Map<UInt32, UInt32> priorities{};
    tracker.addRequest(2u, 5u, priorities);
    tracker.addRequest(1u, 3u, priorities);   // Lower: must not lower anything.
    ASSERT_NE(priorities.findPtr(0u), nullptr);
    EXPECT_EQ(*priorities.findPtr(2u), 5u);
    EXPECT_EQ(*priorities.findPtr(1u), 6u);
    EXPECT_EQ(*priorities.findPtr(0u), 7u);

    tracker.addRequest(1u, 10u, priorities);
    EXPECT_EQ(*priorities.findPtr(1u), 10u);
    EXPECT_EQ(*priorities.findPtr(0u), 11u);

    // Sibling parts are requested at the same priority.
    PageDependencyTracker splitTracker(8u);
    const SplitGroupMesh mesh{};
    ASSERT_TRUE(splitTracker.registerMesh(makeRange(0u, 3u), mesh.makeDesc()));
    gp::Map<UInt32, UInt32> splitPriorities{};
    splitTracker.addRequest(1u, 4u, splitPriorities);
    ASSERT_NE(splitPriorities.findPtr(2u), nullptr);
    EXPECT_EQ(*splitPriorities.findPtr(2u), 4u);
    EXPECT_EQ(*splitPriorities.findPtr(0u), 5u);
}

}   // namespace gp::renderer::tests
