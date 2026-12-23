// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

namespace gp::algorithm
{

/// @brief Counts the elements satisfying `predicate`.
/// @note Adds the result instead of branching on it, so simple predicates vectorize.
/// @tparam InT Element type.
/// @tparam InPredicate Unary predicate `(const InT&) -> bool`.
/// @param[in] data Range to scan.
/// @param[in] count Number of elements in the range.
/// @param[in] predicate Condition to count.
/// @return Number of matching elements.
template <typename InT, typename InPredicate>
[[nodiscard]] constexpr gp::USize countIf(InT* const data, const gp::USize count, InPredicate&& predicate) noexcept
{
    gp::USize matches = 0u;
    for (gp::USize i = 0u; i < count; ++i)
    {
        matches += predicate(data[i]) ? 1u : 0u;
    }
    return matches;
}

/// @brief Counts the elements equal to `value`.
/// @tparam InT Element type.
/// @param[in] data Range to scan.
/// @param[in] count Number of elements in the range.
/// @param[in] value Value to count.
/// @return Number of matching elements.
template <typename InT>
[[nodiscard]] constexpr gp::USize count(const InT* const data, const gp::USize count, const InT& value) noexcept
{
    return algorithm::countIf(
        data,
        count,
        [&value](const InT& element) -> bool
    {
        return element == value;
    }
    );
}

}   // namespace gp::algorithm
