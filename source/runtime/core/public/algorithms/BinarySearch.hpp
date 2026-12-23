// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "platforms/base/Platform.hpp"

namespace gp::algorithm
{

/// @brief Finds the partition point: the first element for which `isBefore` is false.
/// @details Halves the range with a conditional move. The branch of a textbook binary search is a coin flip the CPU
///          mispredicts half the time; here the number of iterations depends on `count` only.
/// @tparam InT Element type.
/// @tparam InPredicate Unary predicate `(const InT&) -> bool`.
/// @param[in] data Range in which every element satisfying `isBefore` precedes every element that does not.
/// @param[in] count Number of elements in the range.
/// @param[in] isBefore Partitioning condition.
/// @return Index of the partition point in `[0, count]`.
template <typename InT, typename InPredicate>
[[nodiscard]] constexpr gp::USize
    partitionPoint(const InT* const data, const gp::USize count, InPredicate&& isBefore) noexcept
{
    gp::USize base = 0u;
    gp::USize remaining = count;
    while (remaining > 1u)
    {
        const gp::USize half = remaining / 2u;
        base = GP_UNPREDICTABLE(isBefore(data[base + half - 1u])) ? base + half : base;
        remaining -= half;
    }
    return base + ((remaining == 1u && isBefore(data[base])) ? 1u : 0u);
}

/// @brief Finds the first element that is not ordered before `value`.
/// @tparam InT Element type.
/// @tparam InValue Searched value type (may be a key type that `compare` accepts).
/// @tparam InCompare Strict weak ordering `(const InT&, const InValue&) -> bool`.
/// @param[in] data Range sorted according to `compare`.
/// @param[in] count Number of elements in the range.
/// @param[in] value Value to search for.
/// @param[in] compare Comparator functor.
/// @return Lower-bound insertion index in `[0, count]`.
template <typename InT, typename InValue, typename InCompare>
[[nodiscard]] constexpr gp::USize
    lowerBound(const InT* const data, const gp::USize count, const InValue& value, InCompare&& compare) noexcept
{
    return algorithm::partitionPoint(
        data,
        count,
        [&value, &compare](const InT& element) -> bool
    {
        return compare(element, value);
    }
    );
}

/// @brief Finds the first element ordered after `value`.
/// @tparam InT Element type.
/// @tparam InValue Searched value type (may be a key type that `compare` accepts).
/// @tparam InCompare Strict weak ordering `(const InValue&, const InT&) -> bool`.
/// @param[in] data Range sorted according to `compare`.
/// @param[in] count Number of elements in the range.
/// @param[in] value Value to search for.
/// @param[in] compare Comparator functor.
/// @return Upper-bound insertion index in `[0, count]`.
template <typename InT, typename InValue, typename InCompare>
[[nodiscard]] constexpr gp::USize
    upperBound(const InT* const data, const gp::USize count, const InValue& value, InCompare&& compare) noexcept
{
    return algorithm::partitionPoint(
        data,
        count,
        [&value, &compare](const InT& element) -> bool
    {
        return !compare(value, element);
    }
    );
}

/// @brief Finds an element equivalent to `value`.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering `(const InT&, const InT&) -> bool`.
/// @param[in] data Range sorted according to `compare`.
/// @param[in] count Number of elements in the range.
/// @param[in] value Value to search for.
/// @param[in] compare Comparator functor.
/// @return Index of the first equivalent element, or `count` if there is none.
template <typename InT, typename InCompare>
[[nodiscard]] constexpr gp::USize
    binarySearch(const InT* const data, const gp::USize count, const InT& value, InCompare&& compare) noexcept
{
    const gp::USize index = algorithm::lowerBound(data, count, value, compare);
    return (index < count && !compare(value, data[index])) ? index : count;
}

}   // namespace gp::algorithm
