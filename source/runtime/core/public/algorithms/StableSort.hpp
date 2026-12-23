// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "algorithms/AlgorithmConcepts.hpp"
#include "algorithms/Select.hpp"
#include "algorithms/SmallSort.hpp"
#include "algorithms/SortIfMonotonic.hpp"
#include "CoreMinimal.hpp"
#include "memory/Memory.hpp"
#include <bit>
#include <memory>
#include <type_traits>
#include <utility>

namespace gp::algorithm
{

namespace detail
{

/// @brief Input length up to which `stableSort` merges: too short to pay for partitioning.
inline constexpr gp::USize kStableMergeMaxCount = 128u;

/// @brief Merge sort step of `stableSort`: every type that is not cheap to copy, and the worst case of the others.
/// @details Top-down merge sort. Only the left half of each merge is moved out, so the scratch is half the input, and
///          halves that are already in order are not merged: sorted input costs O(n).
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering `(const InT&, const InT&) -> bool`.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range.
/// @param[out] scratch Uninitialized storage for `count / 2` elements. Holds no live element on return.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void stableMergeSort(InT* const data, const gp::USize count, InT* const scratch, InCompare& compare) noexcept
{
    if (count <= kSmallSortMaxCount<InT>)
    {
        algorithm::smallSort(data, count, compare);
        return;
    }

    const gp::USize leftCount = count / 2u;
    stableMergeSort(data, leftCount, scratch, compare);
    stableMergeSort(data + leftCount, count - leftCount, scratch, compare);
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
            const InT* const source = algorithm::select<const InT*>(isRightSmaller, data + right, scratch + left);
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

/// @brief Moves the elements satisfying `isBefore` to the front, keeping both groups in their original order.
/// @details Branchless: every element is copied to the scratch, at the front or at the back depending on the condition.
///          The back group ends up reversed, which copying it back undoes.
/// @tparam InT Element type.
/// @tparam InPredicate Unary predicate `(const InT&) -> bool`.
/// @param[in,out] data Range to partition.
/// @param[in] count Number of elements in the range.
/// @param[out] scratch Storage for `count` elements.
/// @param[in] isBefore Partitioning condition.
/// @return Number of elements in the first group.
template <typename InT, typename InPredicate>
gp::USize
    stablePartition(InT* const data, const gp::USize count, InT* const scratch, const InPredicate& isBefore) noexcept
{
    gp::USize beforeCount = 0u;
    for (gp::USize i = 0u; i < count; ++i)
    {
        const InT element(data[i]);
        const bool isFirstGroup = isBefore(element);
        const gp::USize backSlot = count - 1u - (i - beforeCount);
        scratch[algorithm::select(isFirstGroup, beforeCount, backSlot)] = element;
        beforeCount += static_cast<gp::USize>(isFirstGroup);
    }

    gp::memory::copyMemory(data, scratch, beforeCount * sizeof(InT));
    for (gp::USize i = beforeCount; i < count; ++i)
    {
        data[i] = scratch[count - 1u - (i - beforeCount)];
    }
    return beforeCount;
}

/// @brief Quicksort step of `stableSort` for cheap types.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range.
/// @param[out] scratch Storage for `count` elements.
/// @param[in] compare Comparator functor.
/// @param[in] depthLimit Partitioning steps left before falling back to the merge sort.
/// @param[in] lowerPivot Pivot no element of the range is ordered before, or null if there is none yet.
template <typename InT, typename InCompare>
void stableQuickSort(
    InT* data, gp::USize count, InT* const scratch, InCompare& compare, gp::UInt32 depthLimit, const InT* lowerPivot
) noexcept
{
    while (count > kSmallSortMaxCount<InT>)
    {
        if (depthLimit == 0u)
        {
            stableMergeSort(data, count, scratch, compare);
            return;
        }
        --depthLimit;

        // Median of three, read without moving anything: swapping would break stability.
        const InT* const first = data + count / 4u;
        const InT* const middle = data + count / 2u;
        const InT* const last = data + (count - count / 4u);
        const bool isMiddleBeforeFirst = compare(*middle, *first);
        const InT* const lower = algorithm::select(isMiddleBeforeFirst, middle, first);
        const InT* const upper = algorithm::select(isMiddleBeforeFirst, first, middle);
        const InT pivot(compare(*last, *lower) ? *lower : (compare(*last, *upper) ? *last : *upper));

        gp::USize beforeCount = 0u;
        if (lowerPivot == nullptr || compare(*lowerPivot, pivot))
        {
            beforeCount = stablePartition(
                data,
                count,
                scratch,
                [&compare, &pivot](const InT& element) -> bool
            {
                return compare(element, pivot);
            }
            );
        }
        if (beforeCount == 0u)
        {
            // The pivot is the minimum. Its equivalents go first, in their final place: with k distinct keys, the sort
            // costs O(n log k).
            const gp::USize equivalentCount = stablePartition(
                data,
                count,
                scratch,
                [&compare, &pivot](const InT& element) -> bool
            {
                return !compare(pivot, element);
            }
            );
            data += equivalentCount;
            count -= equivalentCount;
            lowerPivot = nullptr;
            continue;
        }

        stableQuickSort(data + beforeCount, count - beforeCount, scratch, compare, depthLimit, &pivot);
        count = beforeCount;
    }
    algorithm::smallSort(data, count, compare);
}

}   // namespace detail

/// @brief Returns the scratch size `stableSort` needs.
/// @tparam InT Element type.
/// @param[in] count Number of elements to sort.
/// @return Number of elements of uninitialized storage to provide, 0 for small ranges.
template <typename InT>
[[nodiscard]] constexpr gp::USize getStableSortScratchCount(const gp::USize count) noexcept
{
    if (count <= kSmallSortMaxCount<InT>)
    {
        return 0u;
    }
    return IsCheapToCopy<InT> ? count : count / 2u;
}

/// @brief Sorts according to `compare`, keeping equivalent elements in their original order.
/// @details Quicksort with a stable branchless partition for types that are cheap to copy, merge sort for the others,
///          which it moves less. O(n) on sorted or strictly descending input, O(n log n) in the worst case.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering `(const InT&, const InT&) -> bool`.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range.
/// @param[out] scratch Uninitialized storage for `getStableSortScratchCount<InT>(count)` elements. Holds no live
/// element
///                     on return.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void stableSort(InT* const data, const gp::USize count, InT* const scratch, InCompare&& compare) noexcept
{
    if (count <= kSmallSortMaxCount<InT>)
    {
        algorithm::smallSort(data, count, compare);
        return;
    }
    if (algorithm::sortIfMonotonic(data, count, compare))
    {
        return;
    }

    if constexpr (IsCheapToCopy<InT>)
    {
        // The partition writes straight into uninitialized storage, which constant evaluation rejects.
        if (!std::is_constant_evaluated() && count > detail::kStableMergeMaxCount)
        {
            const gp::UInt32 depthLimit = 2u * static_cast<gp::UInt32>(std::bit_width(count));
            const InT* const noLowerPivot = nullptr;
            detail::stableQuickSort(data, count, scratch, compare, depthLimit, noLowerPivot);
            return;
        }
    }
    detail::stableMergeSort(data, count, scratch, compare);
}

}   // namespace gp::algorithm
