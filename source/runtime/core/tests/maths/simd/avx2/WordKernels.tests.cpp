// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/avx2/WordKernels.hpp"   // IWYU pragma: keep
#include "algorithms/Count.hpp"
#include "algorithms/Find.hpp"
#include "algorithms/Reverse.hpp"
#include "algorithms/Unique.hpp"
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>

namespace gp::simd::tests
{

/// @brief Digest of what the dispatched algorithms return and write for one input.
struct Results
{
    gp::USize found{ 0u };
    gp::USize counted{ 0u };
    gp::USize kept{ 0u };
    gp::UInt64 checksum{ 0u };

    bool operator==(const Results& other) const noexcept = default;
};

/// @brief Runs the dispatched algorithms on `InCount` pseudo-random elements.
template <typename InT, gp::USize InCount>
constexpr Results runAll() noexcept
{
    InT items[InCount]{};
    gp::UInt32 state = 1u;
    for (InT& item: items)
    {
        state = state * 1664525u + 1013904223u;
        item = static_cast<InT>((state >> 16u) % 3u);
    }
    items[InCount - 2u] = InT{ 9u };

    Results results;
    results.found = algorithm::find(items, InCount, InT{ 9u });
    results.counted = algorithm::count(items, InCount, InT{ 1u });
    algorithm::reverse(items, InCount);
    results.kept = algorithm::unique(items, InCount);
    for (gp::USize i = 0u; i < results.kept; ++i)
    {
        results.checksum = results.checksum * 31u + items[i];
    }
    return results;
}

/// @brief The compiler evaluates the portable code, the test the kernels when the CPU has them: both must agree.
/// @note This is also the only coverage of the portable code on a CPU with AVX2.
template <typename InT>
void checkPathsAgree()
{
    static constexpr Results kPortableShort = runAll<InT, 37u>();
    static constexpr Results kPortableLong = runAll<InT, 333u>();
    EXPECT_TRUE((runAll<InT, 37u>() == kPortableShort));
    EXPECT_TRUE((runAll<InT, 333u>() == kPortableLong));
}

TEST(WordKernelsTest, AgreeWithThePortablePaths)
{
    checkPathsAgree<gp::UInt8>();
    checkPathsAgree<gp::UInt16>();
    checkPathsAgree<gp::UInt32>();
    checkPathsAgree<gp::UInt64>();
}

}   // namespace gp::simd::tests
