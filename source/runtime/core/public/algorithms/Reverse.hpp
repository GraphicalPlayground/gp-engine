// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <concepts>

namespace gp::algorithm
{

/// @brief Reverses the order of the elements in place.
/// @tparam InT Element type.
/// @param[in,out] data Range to reverse.
/// @param[in] count Number of elements in the range.
template <typename InT>
constexpr void reverse(InT* const data, const gp::USize count) noexcept
{
    for (gp::USize i = 0u; i < count / 2u; ++i)
    {
        std::ranges::swap(data[i], data[count - 1u - i]);
    }
}

}   // namespace gp::algorithm
