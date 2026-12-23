// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <utility>

namespace gp::algorithm
{

/// @brief Moves the first element of every run of equal neighbors to the front, preserving order.
/// @note Elements past the returned count are left in a moved-from state: the caller must destruct or overwrite them.
/// @tparam InT Element type.
/// @param[in,out] data Range to compact (sort it first to remove every duplicate).
/// @param[in] count Number of elements in the range.
/// @return Number of elements kept.
template <typename InT>
[[nodiscard]] constexpr gp::USize unique(InT* const data, const gp::USize count) noexcept
{
    if (count == 0u)
    {
        return 0u;
    }

    gp::USize keptCount = 1u;
    for (gp::USize i = 1u; i < count; ++i)
    {
        if (!(data[i] == data[keptCount - 1u]))
        {
            if (keptCount != i)
            {
                data[keptCount] = std::move(data[i]);
            }
            ++keptCount;
        }
    }
    return keptCount;
}

}   // namespace gp::algorithm
