// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "maths/simd/SimdConfig.hpp"   // IWYU pragma: keep
#include <numbers>

namespace gp::simd::constants
{

/// @brief Mathematical constant pi ($\pi$).
template <concepts::IsFloatingPoint InRealType>
inline constexpr InRealType kPi = std::numbers::pi_v<InRealType>;

/// @brief Mathematical constant $\pi / 2$.
template <concepts::IsFloatingPoint InRealType>
inline constexpr InRealType kHalfPi = std::numbers::pi_v<InRealType> / static_cast<InRealType>(2.0);

/// @brief Mathematical constant $2\pi$.
template <concepts::IsFloatingPoint InRealType>
inline constexpr InRealType kTwoPi = std::numbers::pi_v<InRealType> * static_cast<InRealType>(2.0);

/// @brief Reciprocal of $2\pi$ ($1 / (2\pi)$).
template <concepts::IsFloatingPoint InRealType>
inline constexpr InRealType kOneDivTwoPi = static_cast<InRealType>(1.0) / kTwoPi<InRealType>;

/// @brief Conversion factor from degrees to radians ($\pi / 180$).
template <concepts::IsFloatingPoint InRealType>
inline constexpr InRealType kPiDivOneEighty = std::numbers::pi_v<InRealType> / static_cast<InRealType>(180.0);

/// @brief Conversion factor from radians to degrees ($180 / \pi$).
template <concepts::IsFloatingPoint InRealType>
inline constexpr InRealType kOneEightyDivPi = static_cast<InRealType>(180.0) / std::numbers::pi_v<InRealType>;

/// @brief Default floating-point comparison tolerance used by SIMD `nearEqual` routines.
template <concepts::IsFloatingPoint InRealType>
inline constexpr InRealType kDefaultThreshold = static_cast<InRealType>(0.00001);

/// @brief IEEE-754 single-precision bit pattern for the sign bit (`-0.0f`).
inline constexpr gp::UInt32 kSignBitF = 0x80000000u;

/// @brief IEEE-754 single-precision bit mask clearing the sign bit (`abs`).
inline constexpr gp::UInt32 kAbsMaskF = 0x7FFFFFFFu;

/// @brief All-ones 32-bit lane mask (`true` lane in `Mask4F` / `Mask4I`).
inline constexpr gp::UInt32 kTrueMask32 = 0xFFFFFFFFu;

/// @brief All-zeros 32-bit lane mask (`false` lane in `Mask4F` / `Mask4I`).
inline constexpr gp::UInt32 kFalseMask32 = 0x00000000u;

/// @brief IEEE-754 single-precision positive infinity bit pattern.
inline constexpr gp::UInt32 kInfinityBitsF = 0x7F800000u;

/// @brief IEEE-754 single-precision quiet NaN bit pattern.
inline constexpr gp::UInt32 kQuietNaNBitsF = 0x7FC00000u;

/// @brief IEEE-754 single-precision exponent mask (`0x7F800000u`).
inline constexpr gp::UInt32 kExponentMaskF = 0x7F800000u;

/// @brief Single-precision boundary above which floats have no fractional part ($2^{23}$).
inline constexpr gp::Float32 kNoFractionLimitF = 8388608.0f;

/// @brief IEEE-754 double-precision bit pattern for the sign bit (`-0.0`).
inline constexpr gp::UInt64 kSignBitD = 0x8000000000000000ull;

/// @brief IEEE-754 double-precision bit mask clearing the sign bit (`abs`).
inline constexpr gp::UInt64 kAbsMaskD = 0x7FFFFFFFFFFFFFFFull;

/// @brief All-ones 64-bit lane mask (`true` lane in `Mask4D` / `Mask4Q`).
inline constexpr gp::UInt64 kTrueMask64 = 0xFFFFFFFFFFFFFFFFull;

/// @brief All-zeros 64-bit lane mask (`false` lane in `Mask4D` / `Mask4Q`).
inline constexpr gp::UInt64 kFalseMask64 = 0x0000000000000000ull;

/// @brief IEEE-754 double-precision positive infinity bit pattern.
inline constexpr gp::UInt64 kInfinityBitsD = 0x7FF0000000000000ull;

/// @brief IEEE-754 double-precision quiet NaN bit pattern.
inline constexpr gp::UInt64 kQuietNaNBitsD = 0x7FF8000000000000ull;

/// @brief IEEE-754 double-precision exponent mask (`0x7FF0000000000000ull`).
inline constexpr gp::UInt64 kExponentMaskD = 0x7FF0000000000000ull;

/// @brief Double-precision boundary above which doubles have no fractional part ($2^{52}$).
inline constexpr gp::Float64 kNoFractionLimitD = 4503599627370496.0;

}   // namespace gp::simd::constants
