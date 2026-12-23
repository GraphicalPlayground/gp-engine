// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "maths/simd/avx2/WordKernels.hpp"
#include "maths/simd/SimdDispatch.hpp"
#include <bit>
#include <concepts>
#include <type_traits>

namespace gp::algorithm
{

/// @brief Reverses the order of the elements in place.
/// @tparam InT Element type.
/// @param[in,out] data Range to reverse.
/// @param[in] count Number of elements in the range.
template <typename InT>
constexpr void reverse(InT* const data, const gp::USize count) noexcept
{
    if constexpr (concepts::IsBitwiseCopyable<InT> && std::has_single_bit(sizeof(InT)) && (sizeof(InT) <= 16u))
    {
        if (!std::is_constant_evaluated() && simd::g_isAvx2Available &&
            count * sizeof(InT) >= simd::avx2::kMinSizeInBytes)
        {
            simd::avx2::reverse<sizeof(InT)>(data, count);
            return;
        }
    }

    for (gp::USize i = 0u; i < count / 2u; ++i)
    {
        std::ranges::swap(data[i], data[count - 1u - i]);
    }
}

}   // namespace gp::algorithm
