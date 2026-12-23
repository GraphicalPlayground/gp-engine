// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "algorithms/Reverse.hpp"
#include "CoreMinimal.hpp"

namespace gp::algorithm
{

/// @brief Handles ranges that are already sorted, or sorted in strictly descending order.
/// @note Stable: a strictly descending range holds no equivalent elements to keep in order.
/// @note Gives up at the first element breaking the order, which is after two or three elements on random input.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range (at least two).
/// @param[in] compare Comparator functor.
/// @return True if the range is now sorted, false if it was left untouched.
template <typename InT, typename InCompare>
constexpr bool sortIfMonotonic(InT* const data, const gp::USize count, InCompare& compare) noexcept
{
    const bool isDescending = compare(data[1u], data[0u]);
    for (gp::USize i = 2u; i < count; ++i)
    {
        if (static_cast<bool>(compare(data[i], data[i - 1u])) != isDescending)
        {
            return false;
        }
    }
    if (isDescending)
    {
        algorithm::reverse(data, count);
    }
    return true;
}

}   // namespace gp::algorithm
