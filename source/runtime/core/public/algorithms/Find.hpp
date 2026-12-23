// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "algorithms/AlgorithmConcepts.hpp"
#include "CoreMinimal.hpp"
#include "maths/simd/avx2/WordKernels.hpp"
#include "maths/simd/SimdDispatch.hpp"
#include <bit>
#include <type_traits>

namespace gp::algorithm
{

/// @brief Finds the first element equal to `value`.
/// @details A loop that exits on the first match cannot be auto-vectorized. For builtin types this tests one cache line
///          per branch instead, and scans element by element only inside the line that matched.
/// @tparam InT Element type.
/// @param[in] data Range to search.
/// @param[in] count Number of elements in the range.
/// @param[in] value Value to search for.
/// @return Index of the first match, or `count` if there is none.
template <typename InT>
[[nodiscard]] constexpr gp::USize find(const InT* const data, const gp::USize count, const InT& value) noexcept
{
    if constexpr (IsWordComparable<InT>)
    {
        // From 64 to 127 bytes, the blocks below are faster than a function call.
        const gp::USize size = count * sizeof(InT);
        const bool isWorthCalling = (size >= simd::avx2::kMinSizeInBytes) && (size < 64u || size >= 128u);
        if (!std::is_constant_evaluated() && isWorthCalling && simd::g_isAvx2Available)
        {
            return simd::avx2::find(data, count, std::bit_cast<WordOf<InT>>(value));
        }
    }

    gp::USize i = 0u;
    if constexpr (IsBlockComparable<InT>)
    {
        while (count - i >= kBlockCount<InT> && !blockContains(data + i, value))
        {
            i += kBlockCount<InT>;
        }
        // The last block overlaps elements already rejected, instead of leaving a scalar tail.
        if (count >= kBlockCount<InT> && count - i < kBlockCount<InT> &&
            !blockContains(data + (count - kBlockCount<InT>), value))
        {
            return count;
        }
    }

    for (; i < count; ++i)
    {
        if (data[i] == value)
        {
            return i;
        }
    }
    return count;
}

/// @brief Finds the first element satisfying `predicate`.
/// @tparam InT Element type.
/// @tparam InPredicate Unary predicate `(const InT&) -> bool`.
/// @param[in] data Range to search.
/// @param[in] count Number of elements in the range.
/// @param[in] predicate Search condition.
/// @return Index of the first match, or `count` if there is none.
template <typename InT, typename InPredicate>
[[nodiscard]] constexpr gp::USize findIf(InT* const data, const gp::USize count, InPredicate&& predicate) noexcept
{
    for (gp::USize i = 0u; i < count; ++i)
    {
        if (predicate(data[i]))
        {
            return i;
        }
    }
    return count;
}

}   // namespace gp::algorithm
