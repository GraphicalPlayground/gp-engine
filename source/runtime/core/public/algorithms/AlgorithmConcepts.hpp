// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include <type_traits>

namespace gp::algorithm
{

/// @brief Types whose `operator==` is a single machine comparison, so whole blocks can be compared without branching.
template <typename InT>
concept IsBlockComparable = concepts::IsBitwiseComparable<InT> || std::is_floating_point_v<InT>;

/// @brief Types that compare like an unsigned integer of the same size, which the vector kernels handle as raw words.
template <typename InT>
concept IsWordComparable = concepts::IsBitwiseComparable<InT> &&
                           (sizeof(InT) == 1u || sizeof(InT) == 2u || sizeof(InT) == 4u || sizeof(InT) == 8u);

/// @brief Unsigned integer of the same size as a word-comparable type.
/// @tparam InT Element type.
template <typename InT>
using WordOf = std::conditional_t<
    sizeof(InT) == 1u,
    gp::UInt8,
    std::conditional_t<sizeof(InT) == 2u, gp::UInt16, std::conditional_t<sizeof(InT) == 4u, gp::UInt32, gp::UInt64>>>;

/// @brief Types so cheap to copy that copying unconditionally beats a mispredicted branch.
/// @note 16 bytes is two general-purpose registers or one SSE register: a key plus an index or a pointer.
template <typename InT>
concept IsCheapToCopy = concepts::IsBitwiseCopyable<InT> && (sizeof(InT) <= 16u);

/// @brief Number of elements tested per branch by the block scans: one 64-byte cache line.
/// @tparam InT Element type.
template <typename InT>
inline constexpr gp::USize kBlockCount = 64u / sizeof(InT);

/// @brief Checks whether any element of one block equals `value`, without branching so that it vectorizes.
/// @tparam InT Element type.
/// @param[in] block Pointer to `kBlockCount<InT>` elements.
/// @param[in] value Value to search for, passed by copy so it cannot alias the block.
/// @return True if at least one element matches.
template <IsBlockComparable InT>
[[nodiscard]] GP_FORCEINLINE_HINT constexpr bool blockContains(const InT* const block, const InT value) noexcept
{
    bool hasMatch = false;
    for (gp::USize i = 0u; i < kBlockCount<InT>; ++i)
    {
        hasMatch |= (block[i] == value);
    }
    return hasMatch;
}

}   // namespace gp::algorithm
