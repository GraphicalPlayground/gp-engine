// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Reverse.hpp"
#include "CoreMinimal.hpp"
#include <gtest/gtest.h>
#include <type_traits>

namespace gp::algorithm::tests
{

/// @brief Element of 16 bytes, the largest size with a vector path.
struct WideItem
{
    gp::UInt64 key;
    gp::UInt64 payload;

    bool operator==(const WideItem& other) const noexcept = default;
};

/// @brief Element whose size has no vector path.
struct OddItem
{
    gp::UInt8 bytes[3];

    bool operator==(const OddItem& other) const noexcept = default;
};

/// @brief Creates the distinct element of an index.
template <typename InT>
constexpr InT makeItem(const gp::USize index) noexcept
{
    if constexpr (std::is_same_v<InT, WideItem>)
    {
        return WideItem{ index, ~index };
    }
    else if constexpr (std::is_same_v<InT, OddItem>)
    {
        return OddItem{
            { static_cast<gp::UInt8>(index), 1u, static_cast<gp::UInt8>(~index) }
        };
    }
    else
    {
        return static_cast<InT>(index);
    }
}

template <typename T>
class ReverseTest : public ::testing::Test
{};

using ReverseTestTypes = ::testing::Types<gp::UInt8, gp::UInt16, gp::UInt32, gp::Float64, WideItem, OddItem>;
TYPED_TEST_SUITE(ReverseTest, ReverseTestTypes);

/// @brief Covers every way a length splits into registers, between two guard elements that must not change.
TYPED_TEST(ReverseTest, ReversesEveryLengthWithoutTouchingNeighbors)
{
    constexpr gp::USize kMaxCount = 200u;
    const TypeParam guard = makeItem<TypeParam>(250u);
    for (gp::USize count = 0u; count <= kMaxCount; ++count)
    {
        TypeParam items[kMaxCount + 2u]{};
        items[0] = guard;
        items[count + 1u] = guard;
        for (gp::USize i = 0u; i < count; ++i)
        {
            items[i + 1u] = makeItem<TypeParam>(i);
        }

        reverse(items + 1, count);

        ASSERT_TRUE(items[0] == guard && items[count + 1u] == guard) << "count " << count;
        for (gp::USize i = 0u; i < count; ++i)
        {
            ASSERT_TRUE(items[i + 1u] == makeItem<TypeParam>(count - 1u - i)) << "count " << count << ", index " << i;
        }
    }
}

}   // namespace gp::algorithm::tests
