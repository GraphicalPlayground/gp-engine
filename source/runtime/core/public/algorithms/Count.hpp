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

/// @brief Counts the elements satisfying `predicate`.
/// @note Adds the result instead of branching on it, so simple predicates vectorize.
/// @tparam InT Element type.
/// @tparam InPredicate Unary predicate `(const InT&) -> bool`.
/// @param[in] data Range to scan.
/// @param[in] count Number of elements in the range.
/// @param[in] predicate Condition to count.
/// @return Number of matching elements.
template <typename InT, typename InPredicate>
[[nodiscard]] constexpr gp::USize countIf(InT* const data, const gp::USize count, InPredicate&& predicate) noexcept
{
    gp::USize matches = 0u;
    for (gp::USize i = 0u; i < count; ++i)
    {
        matches += predicate(data[i]) ? 1u : 0u;
    }
    return matches;
}

/// @brief Counts the elements equal to `value`.
/// @details For builtin types, accumulates in counters as wide as the elements and widens them once per chunk. Adding
///          straight into a 64-bit counter would leave a SIMD register room for 2 elements instead of 16 bytes.
/// @tparam InT Element type.
/// @param[in] data Range to scan.
/// @param[in] count Number of elements in the range.
/// @param[in] value Value to count.
/// @return Number of matching elements.
template <typename InT>
[[nodiscard]] constexpr gp::USize count(const InT* const data, const gp::USize count, const InT& value) noexcept
{
    if constexpr (IsWordComparable<InT>)
    {
        if (!std::is_constant_evaluated() && simd::g_isAvx2Available &&
            count * sizeof(InT) >= simd::avx2::kMinSizeInBytes)
        {
            return simd::avx2::count(data, count, std::bit_cast<WordOf<InT>>(value));
        }
    }

    gp::USize matches = 0u;
    gp::USize i = 0u;
    if constexpr (IsBlockComparable<InT> && sizeof(InT) < sizeof(gp::USize))
    {
        using CounterType = std::
            conditional_t<sizeof(InT) == 1u, gp::UInt8, std::conditional_t<sizeof(InT) == 2u, gp::UInt16, gp::UInt32>>;
        // Three cache lines of bytes: the longest whole number of lines a UInt8 counter cannot overflow on.
        constexpr gp::USize kChunkCount = 192u;

        const InT localValue = value;
        for (; count - i >= kChunkCount; i += kChunkCount)
        {
            CounterType chunkMatches = 0u;
            for (gp::USize j = 0u; j < kChunkCount; ++j)
            {
                chunkMatches = static_cast<CounterType>(chunkMatches + ((data[i + j] == localValue) ? 1u : 0u));
            }
            matches += chunkMatches;
        }
    }

    for (; i < count; ++i)
    {
        matches += (data[i] == value) ? 1u : 0u;
    }
    return matches;
}

}   // namespace gp::algorithm
