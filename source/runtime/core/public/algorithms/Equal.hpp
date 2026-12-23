// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "algorithms/AlgorithmConcepts.hpp"
#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "memory/Memory.hpp"
#include <type_traits>

namespace gp::algorithm
{

/// @brief Checks whether two ranges of `count` elements are equal.
/// @details A single `compareMemory` for types whose bytes define equality, a branch per cache line for
///          floating-point types, and an element-wise comparison for the others.
/// @tparam InT Element type.
/// @param[in] lhs First range.
/// @param[in] rhs Second range.
/// @param[in] count Number of elements in each range.
/// @return True if every pair of elements compares equal (also when `count == 0`).
template <typename InT>
[[nodiscard]] constexpr bool equal(const InT* const lhs, const InT* const rhs, const gp::USize count) noexcept
{
    if constexpr (concepts::IsBitwiseComparable<InT>)
    {
        if (!std::is_constant_evaluated())
        {
            return count == 0u || gp::memory::compareMemory(lhs, rhs, count * sizeof(InT)) == 0;
        }
    }

    gp::USize i = 0u;
    if constexpr (IsBlockComparable<InT>)
    {
        // Floating-point types: bytes do not define equality (-0 == +0, NaN != NaN), but blocks still vectorize.
        for (; count - i >= kBlockCount<InT>; i += kBlockCount<InT>)
        {
            bool hasDifference = false;
            for (gp::USize j = 0u; j < kBlockCount<InT>; ++j)
            {
                hasDifference |= !(lhs[i + j] == rhs[i + j]);
            }
            if (hasDifference)
            {
                return false;
            }
        }
    }

    for (; i < count; ++i)
    {
        if (!(lhs[i] == rhs[i]))
        {
            return false;
        }
    }
    return true;
}

}   // namespace gp::algorithm
