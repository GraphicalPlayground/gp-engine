// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/StableSort.hpp"      // IWYU pragma: keep
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>
#include <utility>   // IWYU pragma: keep

namespace gp::algorithm::tests
{

namespace
{

/// @brief Non-trivial element that counts live instances, to detect leaked or doubly destroyed scratch elements.
struct TrackedItem
{
    static inline gp::Int32 s_liveCount{ 0 };

    gp::UInt32 key{ 0u };
    gp::UInt32 order{ 0u };

    TrackedItem(const gp::UInt32 inKey, const gp::UInt32 inOrder) noexcept
        : key(inKey)
        , order(inOrder)
    {
        ++s_liveCount;
    }

    TrackedItem(TrackedItem&& other) noexcept
        : key(other.key)
        , order(other.order)
    {
        ++s_liveCount;
    }

    TrackedItem& operator=(TrackedItem&& other) noexcept = default;

    ~TrackedItem() noexcept
    {
        --s_liveCount;
    }
};

/// @brief Trivially copyable counterpart, which takes the branchless merge.
struct PlainItem
{
    gp::UInt32 key;
    gp::UInt32 order;
};

template <typename InItem>
void checkStability()
{
    // Every size around the small-sort limits (each one takes a different merge tree), then a large one.
    for (gp::UInt32 count = 0u; count <= 1000u; count += (count == 70u) ? 930u : 1u)
    {
        gp::Vector<InItem> items;
        gp::UInt32 state = 1u;
        for (gp::UInt32 i = 0u; i < count; ++i)
        {
            state = state * 1664525u + 1013904223u;
            items.pushBack(InItem{ (state >> 16u) % 10u, i });
        }

        items.stableSort(
            [](const InItem& lhs, const InItem& rhs) -> bool
        {
            return lhs.key < rhs.key;
        }
        );

        ASSERT_EQ(items.size(), count);
        for (gp::UInt32 i = 1u; i < count; ++i)
        {
            ASSERT_LE(items[i - 1u].key, items[i].key);
            if (items[i - 1u].key == items[i].key)
            {
                ASSERT_LT(items[i - 1u].order, items[i].order);
            }
        }
    }
}

}   // namespace

TEST(StableSortTest, KeepsEquivalentElementsInOrder)
{
    checkStability<PlainItem>();
}

TEST(StableSortTest, DestroysEveryScratchElement)
{
    TrackedItem::s_liveCount = 0;
    checkStability<TrackedItem>();
    EXPECT_EQ(TrackedItem::s_liveCount, 0);
}

consteval bool testConstexprStableSort()
{
    gp::Vector<PlainItem> items;
    for (gp::UInt32 i = 0u; i < 80u; ++i)
    {
        items.pushBack(PlainItem{ (i * 7u) % 5u, i });
    }
    items.stableSort(
        [](const PlainItem& lhs, const PlainItem& rhs) -> bool
    {
        return lhs.key < rhs.key;
    }
    );
    for (gp::USize i = 1u; i < items.size(); ++i)
    {
        const bool isOrdered = items[i - 1u].key < items[i].key ||
                               (items[i - 1u].key == items[i].key && items[i - 1u].order < items[i].order);
        if (!isOrdered)
        {
            return false;
        }
    }
    return true;
}

static_assert(testConstexprStableSort(), "stableSort must be usable at compile time.");

}   // namespace gp::algorithm::tests
