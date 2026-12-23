// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <utility>

namespace gp::algorithm
{

/// @brief Sorts a small range in place, keeping equivalent elements in order (stable).
/// @note O(n^2): the fastest choice up to a few dozen elements, and the leaf case of `sort` and `stableSort`.
/// @tparam InT Element type.
/// @tparam InCompare Strict weak ordering `(const InT&, const InT&) -> bool`.
/// @param[in,out] data Range to sort.
/// @param[in] count Number of elements in the range.
/// @param[in] compare Comparator functor.
template <typename InT, typename InCompare>
constexpr void insertionSort(InT* const data, const gp::USize count, InCompare&& compare) noexcept
{
    for (gp::USize i = 1u; i < count; ++i)
    {
        if (!compare(data[i], data[i - 1u]))
        {
            continue;
        }

        InT value(std::move(data[i]));
        gp::USize hole = i;
        do
        {
            data[hole] = std::move(data[hole - 1u]);
            --hole;
        }
        while (hole > 0u && compare(value, data[hole - 1u]));
        data[hole] = std::move(value);
    }
}

}   // namespace gp::algorithm
