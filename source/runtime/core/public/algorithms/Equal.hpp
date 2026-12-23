// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "memory/Memory.hpp"
#include <type_traits>

namespace gp::algorithm
{

/// @brief Checks whether two ranges of `count` elements are equal.
/// @details A single `compareMemory` for types whose bytes define equality, otherwise an element-wise comparison.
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

    for (gp::USize i = 0u; i < count; ++i)
    {
        if (!(lhs[i] == rhs[i]))
        {
            return false;
        }
    }
    return true;
}

}   // namespace gp::algorithm
