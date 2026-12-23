// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "algorithms/AlgorithmConcepts.hpp"
#include "algorithms/HeapSort.hpp"
#include "algorithms/InsertionSort.hpp"
#include "algorithms/Reverse.hpp"
#include "CoreMinimal.hpp"
#include <bit>
#include <concepts>
#include <utility>   // IWYU pragma: keep

namespace gp::algorithm
{

namespace detail
{

/// @brief Range length at which `sort` stops partitioning and insertion-sorts.
inline constexpr gp::USize kSortLeafCount = 24u;

/// @brief Moves the median of three elements to `data[0]`.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering.
/// @param[in,out] data Range of at least three elements.
/// @param[in] count Number of elements in the range.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void sortSelectPivot(InT* const data, const gp::USize count, InCompare& compare) noexcept
{
    InT& first = data[0u];
    InT& middle = data[count / 2u];
    InT& last = data[count - 1u];
    if (compare(middle, first))
    {
        std::ranges::swap(middle, first);
    }
    if (compare(last, first))
    {
        std::ranges::swap(last, first);
    }
    // `first` now holds the minimum: the median is the smaller of the two others.
    std::ranges::swap(first, compare(last, middle) ? last : middle);
}

/// @brief Partitions around `data[0]`: elements satisfying `isBefore` first, then the pivot, then the others.
/// @details Branchless Lomuto scheme for cheap types: every element is swapped, and the comparison only decides how far
///          the boundary advances. On random keys a branch would be mispredicted for every other element.
/// @tparam InT Element type.
/// @tparam InPredicate Predicate `(const InT& element, const InT& pivot) -> bool`.
/// @param[in,out] data Range to partition.
/// @param[in] count Number of elements in the range (at least one).
/// @param[in] isBefore Condition placing an element before the pivot.
/// @return Final index of the pivot.
template <typename InT, typename InPredicate>
constexpr gp::USize sortPartitionBranchless(InT* const data, const gp::USize count, InPredicate&& isBefore) noexcept
{
    const InT pivot(data[0u]);
    gp::USize boundary = 0u;
    for (gp::USize i = 1u; i < count; ++i)
    {
        const InT element(data[i]);
        data[i] = data[boundary + 1u];
        data[boundary + 1u] = element;
        boundary += static_cast<gp::USize>(static_cast<bool>(isBefore(element, pivot)));
    }
    data[0u] = data[boundary];
    data[boundary] = pivot;
    return boundary;
}

/// @brief Partitions around `data[0]` with as few swaps as possible (Hoare scheme), for types expensive to move.
/// @note Stops on elements equivalent to the pivot, which keeps both sides balanced when there are many duplicates.
///       Every index is bounds-checked, so an inconsistent comparator gives a wrong order but never reads outside.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering.
/// @param[in,out] data Range to partition.
/// @param[in] count Number of elements in the range (at least two).
/// @param[in] compare Comparator functor.
/// @return Final index of the pivot.
template <typename InT, typename InCompare>
constexpr gp::USize sortPartitionFewSwaps(InT* const data, const gp::USize count, InCompare& compare) noexcept
{
    gp::USize left = 1u;
    gp::USize right = count - 1u;
    while (true)
    {
        while (left <= right && compare(data[left], data[0u]))
        {
            ++left;
        }
        while (left <= right && compare(data[0u], data[right]))
        {
            --right;
        }
        if (left >= right)
        {
            break;
        }
        std::ranges::swap(data[left], data[right]);
        ++left;
        --right;
    }
    if (right != 0u)
    {
        std::ranges::swap(data[0u], data[right]);
    }
    return right;
}

/// @brief Handles ranges that are already sorted, or sorted in strictly descending order.
/// @note Gives up at the first element breaking the order, which is after two or three elements on random input.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range (at least two).
/// @param[in] compare Comparator functor.
/// @return True if the range is now sorted, false if it was left untouched.
template <typename InT, typename InCompare>
constexpr bool sortMonotonic(InT* const data, const gp::USize count, InCompare& compare) noexcept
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

/// @brief Recursive step of `sort`.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range.
/// @param[in] compare Comparator functor.
/// @param[in] depthLimit Partitioning steps left before falling back to `heapSort`.
/// @param[in] hasPredecessor True if `data[-1]` exists and is not ordered after any element of the range.
template <typename InT, typename InCompare>
constexpr void
    sortRange(InT* data, gp::USize count, InCompare& compare, gp::UInt32 depthLimit, bool hasPredecessor) noexcept
{
    while (count > kSortLeafCount)
    {
        if (depthLimit == 0u)
        {
            algorithm::heapSort(data, count, compare);
            return;
        }
        --depthLimit;

        sortSelectPivot(data, count, compare);

        gp::USize pivotIndex = 0u;
        if constexpr (IsCheapToCopy<InT>)
        {
            if (hasPredecessor && !compare(data[-1], data[0u]))
            {
                // The pivot equals its predecessor, so it is the minimum of this range. Gathering its duplicates in
                // front puts them all in their final place, which keeps low-cardinality keys at O(n log k).
                const gp::USize lastDuplicate = sortPartitionBranchless(
                    data,
                    count,
                    [&compare](const InT& element, const InT& pivot) -> bool
                {
                    return !compare(pivot, element);
                }
                );
                data += lastDuplicate + 1u;
                count -= lastDuplicate + 1u;
                continue;
            }
            pivotIndex = sortPartitionBranchless(data, count, compare);
        }
        else
        {
            pivotIndex = sortPartitionFewSwaps(data, count, compare);
        }

        // Recurse into the smaller side only: the stack depth stays below log2(count).
        InT* const right = data + pivotIndex + 1u;
        const gp::USize rightCount = count - pivotIndex - 1u;
        if (pivotIndex < rightCount)
        {
            sortRange(data, pivotIndex, compare, depthLimit, hasPredecessor);
            data = right;
            count = rightCount;
            hasPredecessor = true;
        }
        else
        {
            sortRange(right, rightCount, compare, depthLimit, true);
            count = pivotIndex;
        }
    }
    algorithm::insertionSort(data, count, compare);
}

}   // namespace detail

/// @brief Sorts in place according to `compare` (not stable, no allocation, O(n log n) worst case).
/// @details Introsort: quicksort with insertion-sorted leaves, and `heapSort` when partitioning degenerates.
/// @note Deterministic: equivalent elements end up in the same order on every platform and standard library, which
///       `std::sort` does not guarantee. Use `stableSort` when that order must be the original one.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering `(const InT&, const InT&) -> bool`.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void sort(InT* const data, const gp::USize count, InCompare&& compare) noexcept
{
    if (count > detail::kSortLeafCount && detail::sortMonotonic(data, count, compare))
    {
        return;
    }
    detail::sortRange(data, count, compare, 2u * static_cast<gp::UInt32>(std::bit_width(count)), false);
}

}   // namespace gp::algorithm
