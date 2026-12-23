// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "algorithms/AlgorithmConcepts.hpp"
#include "CoreMinimal.hpp"

namespace gp::algorithm
{

/// @brief Finds the last element equal to `value`.
/// @details Mirror of `find`: walks backwards one cache line per branch for builtin types.
/// @tparam InT Element type.
/// @param[in] data Range to search.
/// @param[in] count Number of elements in the range.
/// @param[in] value Value to search for.
/// @return Index of the last match, or `count` if there is none.
template <typename InT>
[[nodiscard]] constexpr gp::USize findLast(const InT* const data, const gp::USize count, const InT& value) noexcept
{
    gp::USize end = count;
    if constexpr (IsBlockComparable<InT>)
    {
        while (end >= kBlockCount<InT> && !blockContains(data + (end - kBlockCount<InT>), value))
        {
            end -= kBlockCount<InT>;
        }
    }

    for (; end > 0u; --end)
    {
        if (data[end - 1u] == value)
        {
            return end - 1u;
        }
    }
    return count;
}

/// @brief Finds the last element satisfying `predicate`.
/// @tparam InT Element type.
/// @tparam InPredicate Unary predicate `(const InT&) -> bool`.
/// @param[in] data Range to search.
/// @param[in] count Number of elements in the range.
/// @param[in] predicate Search condition.
/// @return Index of the last match, or `count` if there is none.
template <typename InT, typename InPredicate>
[[nodiscard]] constexpr gp::USize findLastIf(InT* const data, const gp::USize count, InPredicate&& predicate) noexcept
{
    for (gp::USize end = count; end > 0u; --end)
    {
        if (predicate(data[end - 1u]))
        {
            return end - 1u;
        }
    }
    return count;
}

}   // namespace gp::algorithm
