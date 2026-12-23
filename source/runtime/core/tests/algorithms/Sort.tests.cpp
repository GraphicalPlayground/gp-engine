// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Sort.hpp"
#include "algorithms/HeapSort.hpp"
#include "algorithms/InsertionSort.hpp"   // IWYU pragma: keep
#include "algorithms/StableSort.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "templates/NumericLimits.hpp"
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
    for (gp::UInt8 pattern = 0u; pattern < static_cast<gp::UInt8>(Pattern::Count); ++pattern)
    {
        // Every size around the small-sort limits (each one takes a different merge tree), then a large one.
        for (gp::UInt32 count = 0u; count <= 5000u; count += (count == 70u) ? 4930u : 1u)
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

/// @brief Plays the worst possible input against a sort, and counts comparisons to detect quadratic behavior.
/// @details The comparator decides the values while the sort runs (McIlroy, "A Killer Adversary for Quicksort"): every
///          element starts undecided and is fixed, as small as possible, only when it has to be. Every pivot is then
///          among the smallest elements, which only the heap sort fallback survives.
template <typename InSortFunction>
void checkAdversary(const InSortFunction& sortFunction)
{
    constexpr gp::UInt32 kCount = 4096u;
    constexpr gp::UInt32 kUndecided = kCount;
    gp::Vector<gp::UInt32> values;
    gp::Vector<gp::UInt32> items;
    for (gp::UInt32 i = 0u; i < kCount; ++i)
    {
        values.pushBack(kUndecided);
        items.pushBack(i);
    }

    // Neither ascending nor descending: `sort` must not take its shortcut for monotonic input.
    values[0] = 1u;
    values[1] = 0u;
    values[2] = 2u;

    gp::UInt32 decidedCount = 3u;
    gp::UInt32 candidate = 0u;
    gp::UInt64 compareCount = 0u;
    sortFunction(
        items.data(),
        items.size(),
        [&values, &decidedCount, &candidate, &compareCount](const gp::UInt32& lhs, const gp::UInt32& rhs) -> bool
    {
        ++compareCount;
        if (values[lhs] == kUndecided && values[rhs] == kUndecided)
        {
            values[lhs == candidate ? lhs : rhs] = decidedCount++;
        }
        if (values[lhs] == kUndecided)
        {
            candidate = lhs;
        }
        else if (values[rhs] == kUndecided)
        {
            candidate = rhs;
        }
        return values[lhs] < values[rhs];
    }
    );

    // n * log2(n) is 49152; without the fallback this input costs more than a million comparisons.
    EXPECT_LT(compareCount, 49152u * 6u);
    for (gp::USize i = 1u; i < items.size(); ++i)
    {
        ASSERT_LE(values[items[i - 1u]], values[items[i]]);
    }
}

TEST(SortTest, StaysLinearithmicAgainstAnAdversary)
{
    checkAdversary(
        [](gp::UInt32* const data, const gp::USize count, const auto& compare) -> void
    {
        sort(data, count, compare);
    }
    );
}

TEST(StableSortTest, StaysLinearithmicAgainstAnAdversary)
{
    checkAdversary(
        [](gp::UInt32* const data, const gp::USize count, const auto& compare) -> void
    {
        gp::Vector<gp::UInt32> scratch(getStableSortScratchCount<gp::UInt32>(count));
        stableSort(data, count, scratch.data(), compare);
    }
    );
}

/// @brief Element with a floating-point key, too large for the branchless paths.
struct WideFloat
{
    gp::Float32 key;
    gp::Float32 payload[7];
};

/// @brief Sorts keys mixed with `NaN`, between two guard elements that must never be touched.
template <typename InItem, typename InSortFunction>
void checkBrokenOrder(const InSortFunction& sortFunction)
{
    constexpr gp::USize kMaxCount = 500u;
    constexpr gp::Float32 kGuard = -1.0f;
    for (gp::USize count = 0u; count <= kMaxCount; count += (count < 40u) ? 1u : 23u)
    {
        SCOPED_TRACE(::testing::Message() << "count " << count);
        InItem items[kMaxCount + 2u]{};
        gp::UInt32 state = 1u;
        gp::USize expectedNaNs = 0u;
        gp::Float64 expectedSum = 0.0;
        items[0] = InItem{ kGuard };
        for (gp::USize i = 1u; i <= count; ++i)
        {
            state = state * 1664525u + 1013904223u;
            const bool isNaN = (state >> 16u) % 4u == 0u;
            const gp::Float32 key = static_cast<gp::Float32>(state >> 20u);
            items[i] = InItem{ isNaN ? gp::NumericLimits<gp::Float32>::quietNaN() : key };
            expectedNaNs += isNaN ? 1u : 0u;
            expectedSum += isNaN ? 0.0 : static_cast<gp::Float64>(key);
        }
        items[count + 1u] = InItem{ kGuard };

        const auto keyOf = [](const InItem& item) -> gp::Float32
        {
            if constexpr (requires { item.key; })
            {
                return item.key;
            }
            else
            {
                return item;
            }
        };
        bool hasReadOutside = false;
        sortFunction(
            items + 1,
            count,
            [&hasReadOutside, &keyOf](const InItem& lhs, const InItem& rhs) -> bool
        {
            hasReadOutside |= (keyOf(lhs) == kGuard) || (keyOf(rhs) == kGuard);
            // The negation makes `NaN` both before and after everything: scans must rely on their bounds to stop.
            return !(keyOf(lhs) >= keyOf(rhs));
        }
        );

        gp::USize foundNaNs = 0u;
        gp::Float64 sum = 0.0;
        for (gp::USize i = 1u; i <= count; ++i)
        {
            const gp::Float32 key = keyOf(items[i]);
            foundNaNs += (key != key) ? 1u : 0u;
            sum += (key != key) ? 0.0 : static_cast<gp::Float64>(key);
        }
        EXPECT_FALSE(hasReadOutside);
        EXPECT_EQ(foundNaNs, expectedNaNs);
        EXPECT_DOUBLE_EQ(sum, expectedSum);
    }
}

/// @brief `NaN` breaks strict weak ordering: the order is then unspecified, but no element may be lost or read outside.
TEST(SortTest, KeepsEveryElementWhenTheOrderIsBroken)
{
    const auto run = [](auto* const data, const gp::USize count, const auto& compare) -> void
    {
        sort(data, count, compare);
    };
    checkBrokenOrder<gp::Float32>(run);
    checkBrokenOrder<WideFloat>(run);
}

TEST(StableSortTest, KeepsEveryElementWhenTheOrderIsBroken)
{
    const auto run = []<typename InItem>(InItem* const data, const gp::USize count, const auto& compare) -> void
    {
        gp::Vector<InItem> scratch(getStableSortScratchCount<InItem>(count));
        stableSort(data, count, scratch.data(), compare);
    };
    checkBrokenOrder<gp::Float32>(run);
    checkBrokenOrder<WideFloat>(run);
}

/// @brief Checks the shortcuts by counting comparisons: one pass when monotonic, O(n log k) with k distinct keys.
TEST(SortTest, IsLinearOnMonotonicAndLowCardinalityInput)
{
    constexpr gp::UInt32 kCount = 20000u;
    const auto countComparisons = [](const Pattern pattern) -> gp::UInt64
    {
        gp::UInt32 state = 1u;
        gp::Vector<gp::UInt32> items;
        for (gp::UInt32 i = 0u; i < kCount; ++i)
        {
            items.pushBack(makeKey(pattern, i, kCount, state));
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
        return compareCount;
    };

    EXPECT_LE(countComparisons(Pattern::Ascending), kCount);
    EXPECT_LE(countComparisons(Pattern::Descending), kCount);
    EXPECT_LE(countComparisons(Pattern::FewKeys), kCount * 8u);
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
