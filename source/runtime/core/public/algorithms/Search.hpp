// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "algorithms/AlgorithmConcepts.hpp"
#include "algorithms/Equal.hpp"
#include "CoreMinimal.hpp"

namespace gp::algorithm
{

/// @brief Finds the first occurrence of a sequence inside a range.
/// @details For builtin types, tests one cache line of start positions per branch, keeping those where both the first
/// and
///          the last element of the needle match. Checking two elements far apart rejects nearly every false start,
///          even when the first one is very common in the range (a space, an `e`).
/// @tparam InT Element type.
/// @param[in] data Range to search.
/// @param[in] count Number of elements in the range.
/// @param[in] needle Sequence to look for.
/// @param[in] needleCount Number of elements in the sequence (at least one).
/// @return Index of the first occurrence, or `count` if there is none.
template <typename InT>
[[nodiscard]] constexpr gp::USize
    search(const InT* const data, const gp::USize count, const InT* const needle, const gp::USize needleCount) noexcept
{
    GP_ASSERT(needleCount > 0u, "algorithm::search needs a non-empty needle.");
    if (needleCount > count)
    {
        return count;
    }

    const gp::USize startCount = count - needleCount + 1u;
    gp::USize i = 0u;
    if constexpr (IsBlockComparable<InT>)
    {
        const InT first = needle[0u];
        const InT last = needle[needleCount - 1u];
        for (; startCount - i >= kBlockCount<InT>; i += kBlockCount<InT>)
        {
            const InT* const firsts = data + i;
            const InT* const lasts = firsts + (needleCount - 1u);
            bool hasCandidate = false;
            for (gp::USize j = 0u; j < kBlockCount<InT>; ++j)
            {
                // Bitwise `&`: `&&` would add a branch and prevent vectorization.
                hasCandidate |= static_cast<bool>(
                    static_cast<gp::UInt32>(firsts[j] == first) & static_cast<gp::UInt32>(lasts[j] == last)
                );
            }
            for (gp::USize j = 0u; hasCandidate && j < kBlockCount<InT>; ++j)
            {
                if (firsts[j] == first && algorithm::equal(firsts + j, needle, needleCount))
                {
                    return i + j;
                }
            }
        }
    }

    for (; i < startCount; ++i)
    {
        if (data[i] == needle[0u] && algorithm::equal(data + i, needle, needleCount))
        {
            return i;
        }
    }
    return count;
}

}   // namespace gp::algorithm
