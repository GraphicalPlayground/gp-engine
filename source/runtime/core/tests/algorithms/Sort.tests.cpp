// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Sort.hpp"
#include "algorithms/HeapSort.hpp"
#include "algorithms/InsertionSort.hpp"   // IWYU pragma: keep
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>
#include <utility>   // IWYU pragma: keep

namespace gp::algorithm::tests
{

namespace
{

/// @brief Move-only element, wide enough to take the few-swaps partition instead of the branchless one.
struct MoveOnlyItem
{
    gp::UInt32 key{ 0u };
    gp::UInt64 payload[3]{};

    explicit MoveOnlyItem(const gp::UInt32 inKey) noexcept
        : key(inKey)
        , payload{ inKey, inKey, inKey }
    {}

    MoveOnlyItem(MoveOnlyItem&& other) noexcept = default;
    MoveOnlyItem& operator=(MoveOnlyItem&& other) noexcept = default;
};

/// @brief Input orders known to break naive quicksorts.
enum class Pattern : gp::UInt8
{
    Random,
    Ascending,
    Descending,
    AllEqual,
    FewKeys,
    OrganPipe,
    Count
};

/// @brief Builds the key at `index` for a pattern.
gp::UInt32 makeKey(const Pattern pattern, const gp::UInt32 index, const gp::UInt32 count, gp::UInt32& state)
{
    state = state * 1664525u + 1013904223u;
    switch (pattern)
    {
    case Pattern::Ascending:
        return index;
    case Pattern::Descending:
        return count - index;
    case Pattern::AllEqual:
        return 5u;
    case Pattern::FewKeys:
        return (state >> 16u) % 4u;
    case Pattern::OrganPipe:
        return index < count / 2u ? index : count - index;
    default:
        return state >> 4u;
    }
}

/// @brief Runs `sortFunction` on every pattern and size, and checks order and content.
template <typename InItem, typename InSortFunction>
void checkAllPatterns(const InSortFunction& sortFunction)
{
    const gp::UInt32 counts[]{ 0u, 1u, 2u, 3u, 24u, 25u, 26u, 100u, 5000u };
    for (gp::UInt8 pattern = 0u; pattern < static_cast<gp::UInt8>(Pattern::Count); ++pattern)
    {
        for (const gp::UInt32 count: counts)
        {
            SCOPED_TRACE(::testing::Message() << "pattern " << static_cast<int>(pattern) << ", count " << count);
            gp::UInt32 state = 1u;
            gp::UInt64 expectedSum = 0u;
            gp::UInt64 expectedSquares = 0u;
            gp::Vector<InItem> items;
            for (gp::UInt32 i = 0u; i < count; ++i)
            {
                const gp::UInt32 key = makeKey(static_cast<Pattern>(pattern), i, count, state);
                items.emplaceBack(key);
                expectedSum += key;
                expectedSquares += static_cast<gp::UInt64>(key) * key;
            }

            sortFunction(items.data(), items.size());

            gp::UInt64 sum = 0u;
            gp::UInt64 squares = 0u;
            for (gp::USize i = 0u; i < items.size(); ++i)
            {
                gp::UInt32 key = 0u;
                if constexpr (requires { items[i].key; })
                {
                    key = items[i].key;
                    ASSERT_EQ(items[i].payload[2], key);
                    ASSERT_TRUE(i == 0u || items[i - 1u].key <= key);
                }
                else
                {
                    key = items[i];
                    ASSERT_TRUE(i == 0u || items[i - 1u] <= key);
                }
                sum += key;
                squares += static_cast<gp::UInt64>(key) * key;
            }
            EXPECT_EQ(sum, expectedSum);
            EXPECT_EQ(squares, expectedSquares);
        }
    }
}

/// @brief Orders both element types by key.
struct KeyLess
{
    bool operator()(const gp::UInt32& lhs, const gp::UInt32& rhs) const noexcept
    {
        return lhs < rhs;
    }

    bool operator()(const MoveOnlyItem& lhs, const MoveOnlyItem& rhs) const noexcept
    {
        return lhs.key < rhs.key;
    }
};

}   // namespace

TEST(SortTest, SortsEveryPatternForCheapAndMoveOnlyTypes)
{
    const auto run = [](auto* const data, const gp::USize count) -> void
    {
        sort(data, count, KeyLess{});
    };
    checkAllPatterns<gp::UInt32>(run);
    checkAllPatterns<MoveOnlyItem>(run);
}

TEST(HeapSortTest, SortsEveryPatternForCheapAndMoveOnlyTypes)
{
    const auto run = [](auto* const data, const gp::USize count) -> void
    {
        heapSort(data, count, KeyLess{});
    };
    checkAllPatterns<gp::UInt32>(run);
    checkAllPatterns<MoveOnlyItem>(run);
}

/// @brief Counts comparisons, so quadratic behavior fails deterministically instead of only being slow.
TEST(SortTest, NeverDegeneratesToQuadratic)
{
    constexpr gp::UInt32 kCount = 20000u;
    for (gp::UInt8 pattern = 0u; pattern < static_cast<gp::UInt8>(Pattern::Count); ++pattern)
    {
        gp::UInt32 state = 1u;
        gp::Vector<gp::UInt32> items;
        for (gp::UInt32 i = 0u; i < kCount; ++i)
        {
            items.pushBack(makeKey(static_cast<Pattern>(pattern), i, kCount, state));
        }

        gp::UInt64 compareCount = 0u;
        sort(
            items.data(),
            items.size(),
            [&compareCount](const gp::UInt32& lhs, const gp::UInt32& rhs) -> bool
        {
            ++compareCount;
            return lhs < rhs;
        }
        );
        // n * log2(n) is about 286000 here, and n^2 is 400 million.
        EXPECT_LT(compareCount, 2000000u) << "pattern " << static_cast<int>(pattern);
    }
}

consteval bool testConstexprSort()
{
    gp::Int32 items[64]{};
    for (gp::Int32 i = 0; i < 64; ++i)
    {
        items[i] = (i * 37) % 64;
    }
    sort(
        items,
        64u,
        [](const gp::Int32& lhs, const gp::Int32& rhs) -> bool
    {
        return lhs < rhs;
    }
    );
    for (gp::Int32 i = 0; i < 64; ++i)
    {
        if (items[i] != i)
        {
            return false;
        }
    }
    return true;
}

static_assert(testConstexprSort(), "sort must be usable at compile time.");

}   // namespace gp::algorithm::tests
