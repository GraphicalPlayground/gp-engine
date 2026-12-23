// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "algorithms/AlgorithmConcepts.hpp"
#include "algorithms/InsertionSort.hpp"
#include "CoreMinimal.hpp"
#include "platforms/base/Platform.hpp"
#include <memory>
#include <utility>

namespace gp::algorithm
{

/// @brief Range length up to which `stableSort` insertion-sorts and needs no scratch.
inline constexpr gp::USize kStableSortLeafCount = 16u;

/// @brief Sorts according to `compare`, keeping equivalent elements in their original order.
/// @details Top-down merge sort. Only the left half of each merge is moved out, so the scratch is half the input, and
///          halves that are already in order are not merged: sorted input costs O(n).
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering `(const InT&, const InT&) -> bool`.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range.
/// @param[out] scratch Uninitialized storage for `count / 2` elements. Holds no live element on return.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void stableSort(InT* const data, const gp::USize count, InT* const scratch, InCompare&& compare) noexcept
{
    if (count <= kStableSortLeafCount)
    {
        algorithm::insertionSort(data, count, compare);
        return;
    }

    const gp::USize leftCount = count / 2u;
    algorithm::stableSort(data, leftCount, scratch, compare);
    algorithm::stableSort(data + leftCount, count - leftCount, scratch, compare);
    if (!compare(data[leftCount], data[leftCount - 1u]))
    {
        return;
    }

    for (gp::USize i = 0u; i < leftCount; ++i)
    {
        std::construct_at(scratch + i, std::move(data[i]));
    }

    gp::USize left = 0u;
    gp::USize right = leftCount;
    gp::USize out = 0u;
    while (left < leftCount && right < count)
    {
        // Take from the right half only when strictly smaller: ties keep the left (earlier) element first.
        const bool isRightSmaller = compare(data[right], scratch[left]);
        if constexpr (IsCheapToCopy<InT>)
        {
            const InT* const source = GP_UNPREDICTABLE(isRightSmaller) ? data + right : scratch + left;
            data[out] = *source;
            right += static_cast<gp::USize>(isRightSmaller);
            left += static_cast<gp::USize>(!isRightSmaller);
        }
        else if (isRightSmaller)
        {
            data[out] = std::move(data[right]);
            ++right;
        }
        else
        {
            data[out] = std::move(scratch[left]);
            ++left;
        }
        ++out;
    }
    // Leftovers of the right half are already in place.
    for (; left < leftCount; ++left, ++out)
    {
        data[out] = std::move(scratch[left]);
    }

    for (gp::USize i = 0u; i < leftCount; ++i)
    {
        std::destroy_at(scratch + i);
    }
}

}   // namespace gp::algorithm
