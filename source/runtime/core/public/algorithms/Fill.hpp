// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"

namespace gp::algorithm
{

/// @brief Assigns `value` to every element of a live range.
/// @details Trivially copyable values are first copied to a local. A `const InT&` may alias the destination, which
///          forces the compiler to reload it after every store and blocks vectorization; a local cannot alias.
/// @note To construct elements in uninitialized memory, use `gp::memory::fillConstructItems`.
/// @tparam InT Element type.
/// @param[out] data Range to fill.
/// @param[in] count Number of elements in the range.
/// @param[in] value Value to assign (may be an element of the range).
template <typename InT>
constexpr void fill(InT* const data, const gp::USize count, const InT& value) noexcept
{
    if constexpr (concepts::IsBitwiseCopyable<InT>)
    {
        const InT localValue(value);
        for (gp::USize i = 0u; i < count; ++i)
        {
            data[i] = localValue;
        }
    }
    else
    {
        for (gp::USize i = 0u; i < count; ++i)
        {
            data[i] = value;
        }
    }
}

}   // namespace gp::algorithm
