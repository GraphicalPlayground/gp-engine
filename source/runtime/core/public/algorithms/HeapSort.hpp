// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <concepts>
#include <utility>

namespace gp::algorithm
{

/// @brief Restores the max-heap property below `root`.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering `(const InT&, const InT&) -> bool`.
/// @param[in,out] data Heap storage.
/// @param[in] count Number of elements in the heap.
/// @param[in] root Index of the element that may be smaller than its children.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void heapSiftDown(InT* const data, const gp::USize count, gp::USize root, InCompare&& compare) noexcept
{
    InT value(std::move(data[root]));
    for (gp::USize child = 2u * root + 1u; child < count; child = 2u * root + 1u)
    {
        if (child + 1u < count && compare(data[child], data[child + 1u]))
        {
            ++child;
        }
        if (!compare(value, data[child]))
        {
            break;
        }
        data[root] = std::move(data[child]);
        root = child;
    }
    data[root] = std::move(value);
}

/// @brief Sorts in place in O(n log n) worst case (not stable).
/// @note Slower than `sort` on average because it jumps across memory. `sort` falls back to it on adversarial input.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering `(const InT&, const InT&) -> bool`.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void heapSort(InT* const data, const gp::USize count, InCompare&& compare) noexcept
{
    for (gp::USize root = count / 2u; root > 0u; --root)
    {
        algorithm::heapSiftDown(data, count, root - 1u, compare);
    }
    for (gp::USize end = count; end > 1u; --end)
    {
        std::ranges::swap(data[0u], data[end - 1u]);
        algorithm::heapSiftDown(data, end - 1u, 0u, compare);
    }
}

}   // namespace gp::algorithm
