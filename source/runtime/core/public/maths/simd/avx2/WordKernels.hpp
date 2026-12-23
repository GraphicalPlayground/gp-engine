// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreAPI.hpp"
#include "CoreMinimal.hpp"

namespace gp::simd::avx2
{

/// @brief Smallest range, in bytes, worth a call to a kernel. The kernels do not accept less.
/// @note The kernels also require `simd::g_isAvx2Available`. `gp::algorithm` checks both: prefer it to calling them.
inline constexpr gp::USize kMinSizeInBytes = 32u;

/// @brief Finds the first word equal to `value`.
/// @tparam InWord Unsigned integer as wide as the elements (8, 16, 32 or 64 bits).
/// @param[in] data Range to search, of at least `kMinSizeInBytes`.
/// @param[in] count Number of words in the range.
/// @param[in] value Bits to search for.
/// @return Index of the first match, or `count` if there is none.
template <typename InWord>
[[nodiscard]] GP_CORE_API gp::USize find(const void* data, gp::USize count, InWord value) noexcept;

/// @brief Counts the words equal to `value`.
/// @tparam InWord Unsigned integer as wide as the elements (8, 16, 32 or 64 bits).
/// @param[in] data Range to scan, of at least `kMinSizeInBytes`.
/// @param[in] count Number of words in the range.
/// @param[in] value Bits to count.
/// @return Number of matching words.
template <typename InWord>
[[nodiscard]] GP_CORE_API gp::USize count(const void* data, gp::USize count, InWord value) noexcept;

/// @brief Reverses the order of the elements in place.
/// @tparam InElementSize Size of an element in bytes (1, 2, 4, 8 or 16).
/// @param[in,out] data Range to reverse, of at least `kMinSizeInBytes`.
/// @param[in] count Number of elements in the range.
template <gp::USize InElementSize>
GP_CORE_API void reverse(void* data, gp::USize count) noexcept;

/// @brief Moves the first word of every run of equal neighbors to the front, preserving order.
/// @tparam InWord Unsigned integer as wide as the elements (8, 16, 32 or 64 bits).
/// @param[in,out] data Range to compact, of at least `kMinSizeInBytes`.
/// @param[in] count Number of words in the range.
/// @return Number of words kept.
template <typename InWord>
[[nodiscard]] GP_CORE_API gp::USize unique(void* data, gp::USize count) noexcept;

}   // namespace gp::simd::avx2
