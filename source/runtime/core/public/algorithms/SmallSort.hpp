// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "algorithms/AlgorithmConcepts.hpp"
#include "algorithms/InsertionSort.hpp"
#include "algorithms/Select.hpp"
#include "CoreMinimal.hpp"
#include <type_traits>

namespace gp::algorithm
{

/// @brief Types `smallSort` sorts without branching, through a buffer on the stack.
template <typename InT>
concept IsBranchlessSortable = IsCheapToCopy<InT> && std::is_default_constructible_v<InT>;

/// @brief Largest range `smallSort` accepts: the length up to which it beats partitioning or merging.
/// @tparam InT Element type.
template <typename InT>
inline constexpr gp::USize kSmallSortMaxCount = IsBranchlessSortable<InT> ? 32u : 16u;

namespace detail
{

/// @brief Writes four elements in sorted order, keeping equivalent elements in order.
/// @details Sorting network of five comparisons that selects pointers instead of branching.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering.
/// @param[in] source Four elements.
/// @param[out] destination Receives the sorted elements. Must not overlap `source`.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void smallSortFour(const InT* const source, InT* const destination, InCompare& compare) noexcept
{
    // Order each pair: a <= b and c <= d.
    const bool isFirstSwapped = compare(source[1u], source[0u]);
    const bool isSecondSwapped = compare(source[3u], source[2u]);
    const InT* const a = source + static_cast<gp::USize>(isFirstSwapped);
    const InT* const b = source + static_cast<gp::USize>(!isFirstSwapped);
    const InT* const c = source + 2u + static_cast<gp::USize>(isSecondSwapped);
    const InT* const d = source + 2u + static_cast<gp::USize>(!isSecondSwapped);

    // The smaller head is the minimum and the larger tail the maximum: only the two others remain to be ordered.
    const bool isMinimumC = compare(*c, *a);
    const bool isMaximumB = compare(*d, *b);
    const InT* const minimum = algorithm::select(isMinimumC, c, a);
    const InT* const maximum = algorithm::select(isMaximumB, b, d);
    const InT* const left = algorithm::select(isMinimumC, a, algorithm::select(isMaximumB, c, b));
    const InT* const right = algorithm::select(isMaximumB, d, algorithm::select(isMinimumC, b, c));

    const bool isMiddleSwapped = compare(*right, *left);
    destination[0u] = *minimum;
    destination[1u] = *algorithm::select(isMiddleSwapped, right, left);
    destination[2u] = *algorithm::select(isMiddleSwapped, left, right);
    destination[3u] = *maximum;
}

/// @brief Merges two adjacent sorted halves from both ends at once.
/// @details Each end emits exactly `count / 2` elements, so neither half can run out: the loop needs no bounds check
/// and
///          its trip count is known, which leaves the CPU no branch to mispredict. The two ends are independent, so
///          they also execute in parallel.
/// @note With an inconsistent comparator the order is unspecified, but reads stay inside `source` and no element is
/// lost.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering.
/// @param[in] source Range whose halves `[0, count / 2)` and `[count / 2, count)` are sorted.
/// @param[in] count Number of elements in the range.
/// @param[out] destination Receives the merged elements. Must not overlap `source`.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void
    smallSortMerge(const InT* const source, const gp::USize count, InT* const destination, InCompare& compare) noexcept
{
    const gp::USize half = count / 2u;
    gp::USize left = 0u;
    gp::USize right = half;
    gp::USize leftEnd = half;
    gp::USize rightEnd = count;
    for (gp::USize i = 0u; i < half; ++i)
    {
        const bool isRightSmaller = compare(source[right], source[left]);
        destination[i] = source[algorithm::select(isRightSmaller, right, left)];
        right += static_cast<gp::USize>(isRightSmaller);
        left += static_cast<gp::USize>(!isRightSmaller);

        const bool isLeftLarger = compare(source[rightEnd - 1u], source[leftEnd - 1u]);
        destination[count - 1u - i] = source[algorithm::select(isLeftLarger, leftEnd, rightEnd) - 1u];
        leftEnd -= static_cast<gp::USize>(isLeftLarger);
        rightEnd -= static_cast<gp::USize>(!isLeftLarger);
    }
    if (count % 2u != 0u)
    {
        const bool isLeftRemaining = left < leftEnd;
        destination[half] = source[isLeftRemaining ? left : right];
        left += static_cast<gp::USize>(isLeftRemaining);
    }

    if (left != leftEnd) [[unlikely]]
    {
        // The comparator is inconsistent (`NaN` keys, for example): the two ends crossed, so some elements were written
        // twice and others lost. Keep them all, in unspecified order.
        for (gp::USize i = 0u; i < count; ++i)
        {
            destination[i] = source[i];
        }
    }
}

/// @brief Recursive step of `smallSort`, alternating between the two buffers to avoid copying back after each merge.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering.
/// @param[in,out] data Range to sort.
/// @param[in,out] scratch Buffer of `count` elements.
/// @param[in] count Number of elements in the range.
/// @param[in] isResultInScratch Selects the buffer that receives the sorted elements.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void smallSortRange(
    InT* const data, InT* const scratch, const gp::USize count, const bool isResultInScratch, InCompare& compare
) noexcept
{
    if (count < 8u)
    {
        InT* const result = isResultInScratch ? scratch : data;
        gp::USize sortedCount = 0u;
        if (count >= 4u)
        {
            smallSortFour(data, scratch, compare);
            sortedCount = 4u;
        }
        for (gp::USize i = isResultInScratch ? sortedCount : 0u; i < (isResultInScratch ? count : sortedCount); ++i)
        {
            result[i] = isResultInScratch ? data[i] : scratch[i];
        }
        algorithm::insertionSort(result, count, compare);
        return;
    }

    const gp::USize half = count / 2u;
    smallSortRange(data, scratch, half, !isResultInScratch, compare);
    smallSortRange(data + half, scratch + half, count - half, !isResultInScratch, compare);
    smallSortMerge(isResultInScratch ? data : scratch, count, isResultInScratch ? scratch : data, compare);
}

}   // namespace detail

/// @brief Sorts at most `kSmallSortMaxCount<InT>` elements, keeping equivalent elements in order (stable).
/// @details Branchless merge sort through a buffer on the stack for types that are cheap to copy, `insertionSort` for
///          the others. Leaf case of `sort` and `stableSort`, where most of their time is spent.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering `(const InT&, const InT&) -> bool`.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range, at most `kSmallSortMaxCount<InT>`.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void smallSort(InT* const data, const gp::USize count, InCompare&& compare) noexcept
{
    GP_ASSERT(count <= kSmallSortMaxCount<InT>, "algorithm::smallSort is limited to kSmallSortMaxCount elements.");
    if constexpr (IsBranchlessSortable<InT>)
    {
        if (count >= 8u)
        {
            InT scratch[kSmallSortMaxCount<InT>];
            detail::smallSortRange(data, scratch, count, false, compare);
            return;
        }
    }
    algorithm::insertionSort(data, count, compare);
}

}   // namespace gp::algorithm
