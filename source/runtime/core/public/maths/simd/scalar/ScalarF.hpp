// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "maths/base/Arithmetic.hpp"   // IWYU pragma: keep
#include "maths/base/FloatingPoint.hpp"
#include "maths/simd/scalar/ScalarCommon.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdConstants.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "templates/NumericLimits.hpp"
#include <algorithm>   // IWYU pragma: keep
#include <cmath>

namespace gp::simd
{

/// @brief Creates a `ScalarF` from a single-precision floating-point value.
/// @param[in] value Input `Float32` value.
/// @return Constructed `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarSet(const gp::Float32 value) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarF{ _mm_set_ps1(value) };
#else
    return value;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Stores a `ScalarF` into memory.
/// @param[in] input Source SIMD scalar.
/// @param[out] output Destination pointer.
GP_FORCEINLINE void GP_SIMD_CALL scalarStore(ScalarFArg input, gp::Float32* const output) noexcept
{
    _mm_store_ss(output, input.value);
}
#endif

/// @brief Stores a `Float32` scalar into memory.
/// @param[in] input Source scalar.
/// @param[out] output Destination pointer.
GP_FORCEINLINE void scalarStore(const gp::Float32 input, gp::Float32* const output) noexcept
{
    *output = input;
}

/// @brief Extracts the underlying `Float32` value from a `ScalarF`.
/// @param[in] input Source SIMD scalar.
/// @return Extracted `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL scalarCast(ScalarFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(input.value);
#else
    return input;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the largest integer value not greater than `input` (floor).
/// @param[in] input Source SIMD scalar.
/// @return Floored `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarFloor(ScalarFArg input) noexcept
{
    #if GP_SSE4_INTRINSICS
    return ScalarF{ _mm_round_ss(input.value, input.value, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC) };
    #else
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 fractionalLimit = _mm_set_ps1(constants::kNoFractionLimitF);

    const __m128 absInput = _mm_and_ps(input.value, absMask);
    const __m128 isInputLarge = _mm_cmpge_ss(absInput, fractionalLimit);
    const __m128 isNaN = _mm_cmpneq_ss(input.value, input.value);
    const __m128 useOriginal = _mm_or_ps(isInputLarge, isNaN);

    __m128 integerPart = _mm_cvtepi32_ps(_mm_cvtps_epi32(input.value));
    const __m128 isGreater = _mm_cmpgt_ss(integerPart, input.value);
    const __m128 bias = _mm_cvtepi32_ps(_mm_castps_si128(isGreater));
    integerPart = _mm_add_ss(integerPart, bias);

    const __m128 signMask = _mm_set_ps1(-0.0f);
    integerPart = _mm_or_ps(integerPart, _mm_and_ps(input.value, signMask));
    return ScalarF{ detail::selectF32x4(useOriginal, input.value, integerPart) };
    #endif
}
#endif

/// @brief Returns the largest integer value not greater than `input` (floor).
/// @param[in] input Source `Float32`.
/// @return Floored `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 scalarFloor(const gp::Float32 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarFloor(scalarSet(input)));
#else
    return gp::math::floor(input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the smallest integer value not less than `input` (ceil).
/// @param[in] input Source SIMD scalar.
/// @return Ceiled `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarCeil(ScalarFArg input) noexcept
{
    #if GP_SSE4_INTRINSICS
    return ScalarF{ _mm_round_ss(input.value, input.value, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC) };
    #else
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 fractionalLimit = _mm_set_ps1(constants::kNoFractionLimitF);

    const __m128 absInput = _mm_and_ps(input.value, absMask);
    const __m128 isInputLarge = _mm_cmpge_ss(absInput, fractionalLimit);
    const __m128 isNaN = _mm_cmpneq_ss(input.value, input.value);
    const __m128 useOriginal = _mm_or_ps(isInputLarge, isNaN);

    __m128 integerPart = _mm_cvtepi32_ps(_mm_cvtps_epi32(input.value));
    const __m128 isSmaller = _mm_cmplt_ss(integerPart, input.value);
    const __m128 bias = _mm_cvtepi32_ps(_mm_castps_si128(isSmaller));
    integerPart = _mm_sub_ss(integerPart, bias);

    const __m128 signMask = _mm_set_ps1(-0.0f);
    integerPart = _mm_or_ps(integerPart, _mm_and_ps(input.value, signMask));
    return ScalarF{ detail::selectF32x4(useOriginal, input.value, integerPart) };
    #endif
}
#endif

/// @brief Returns the smallest integer value not less than `input` (ceil).
/// @param[in] input Source `Float32`.
/// @return Ceiled `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 scalarCeil(const gp::Float32 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarCeil(scalarSet(input)));
#else
    return std::ceil(input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Clamps `input` to `[minVal, maxVal]`.
/// @param[in] input Value to clamp.
/// @param[in] minVal Lower bound.
/// @param[in] maxVal Upper bound.
/// @return Clamped `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL
    scalarClamp(ScalarFArg input, ScalarFArg minVal, ScalarFArg maxVal) noexcept
{
    return ScalarF{ _mm_min_ss(maxVal.value, _mm_max_ss(minVal.value, input.value)) };
}
#endif

/// @brief Clamps `input` to `[minVal, maxVal]`.
/// @param[in] input Value to clamp.
/// @param[in] minVal Lower bound.
/// @param[in] maxVal Upper bound.
/// @return Clamped `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32
    scalarClamp(const gp::Float32 input, const gp::Float32 minVal, const gp::Float32 maxVal) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(_mm_min_ss(_mm_set_ps1(maxVal), _mm_max_ss(_mm_set_ps1(minVal), _mm_set_ps1(input))));
#else
    return gp::math::min(gp::math::max(input, minVal), maxVal);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Negates a `ScalarF`.
/// @param[in] input Source SIMD scalar.
/// @return Negated `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarNeg(ScalarFArg input) noexcept
{
    return ScalarF{ _mm_xor_ps(input.value, _mm_set_ps1(-0.0f)) };
}
#endif

/// @brief Negates a `Float32`.
/// @param[in] input Source `Float32`.
/// @return Negated `Float32`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32 scalarNeg(const gp::Float32 input) noexcept
{
    return -input;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the absolute value of a `ScalarF`.
/// @param[in] input Source SIMD scalar.
/// @return Non-negative `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarAbs(ScalarFArg input) noexcept
{
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    return ScalarF{ _mm_and_ps(input.value, absMask) };
}
#endif

/// @brief Returns the absolute value of a `Float32`.
/// @param[in] input Source `Float32`.
/// @return Non-negative `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 scalarAbs(const gp::Float32 input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    return _mm_cvtss_f32(_mm_and_ps(_mm_set_ps1(input), absMask));
#else
    return gp::math::abs(input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the square root of a `ScalarF`.
/// @param[in] input Source SIMD scalar.
/// @return Square root `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarSqrt(ScalarFArg input) noexcept
{
    return ScalarF{ _mm_sqrt_ss(input.value) };
}
#endif

/// @brief Returns the square root of a `Float32`.
/// @param[in] input Source `Float32`.
/// @return Square root `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL scalarSqrt(const gp::Float32 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ps1(input)));
#else
    return gp::math::sqrt(input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the reciprocal square root (`1 / sqrt(input)`) of a `ScalarF`.
/// @param[in] input Source SIMD scalar.
/// @return Reciprocal square root `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarSqrtReciprocal(ScalarFArg input) noexcept
{
    return ScalarF{ _mm_div_ss(_mm_set_ps1(1.0f), _mm_sqrt_ss(input.value)) };
}
#endif

/// @brief Returns the reciprocal square root (`1 / sqrt(input)`) of a `Float32`.
/// @param[in] input Source `Float32`.
/// @return Reciprocal square root `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL scalarSqrtReciprocal(const gp::Float32 input) noexcept
{
    return 1.0f / scalarSqrt(input);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the reciprocal (`1 / input`) of a `ScalarF`.
/// @param[in] input Source SIMD scalar.
/// @return Reciprocal `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarReciprocal(ScalarFArg input) noexcept
{
    return ScalarF{ _mm_div_ss(_mm_set_ps1(1.0f), input.value) };
}
#endif

/// @brief Returns the reciprocal (`1 / input`) of a `Float32`.
/// @param[in] input Source `Float32`.
/// @return Reciprocal `Float32`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32 GP_SIMD_CALL scalarReciprocal(const gp::Float32 input) noexcept
{
    return 1.0f / input;
}

#if GP_SSE2_INTRINSICS
/// @brief Adds two `ScalarF` values.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Sum `lhs + rhs`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarAdd(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return ScalarF{ _mm_add_ss(lhs.value, rhs.value) };
}
#endif

/// @brief Adds two `Float32` values.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Sum `lhs + rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32 scalarAdd(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
    return lhs + rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Subtracts two `ScalarF` values (`lhs - rhs`).
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Difference `lhs - rhs`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarSub(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return ScalarF{ _mm_sub_ss(lhs.value, rhs.value) };
}
#endif

/// @brief Subtracts two `Float32` values (`lhs - rhs`).
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Difference `lhs - rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32 scalarSub(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
    return lhs - rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Multiplies two `ScalarF` values.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Product `lhs * rhs`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarMul(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return ScalarF{ _mm_mul_ss(lhs.value, rhs.value) };
}
#endif

/// @brief Multiplies two `Float32` values.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Product `lhs * rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32 scalarMul(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
    return lhs * rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Divides two `ScalarF` values (`lhs / rhs`).
/// @param[in] lhs Numerator.
/// @param[in] rhs Denominator.
/// @return Quotient `lhs / rhs`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarDiv(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return ScalarF{ _mm_div_ss(lhs.value, rhs.value) };
}
#endif

/// @brief Divides two `Float32` values (`lhs / rhs`).
/// @param[in] lhs Numerator.
/// @param[in] rhs Denominator.
/// @return Quotient `lhs / rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32 scalarDiv(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
    return lhs / rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Computes multiply-add: `(s0 * s1) + s2`.
/// @param[in] s0 First multiplicand.
/// @param[in] s1 Second multiplicand.
/// @param[in] s2 Addend.
/// @return `(s0 * s1) + s2`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarMulAdd(ScalarFArg s0, ScalarFArg s1, ScalarFArg s2) noexcept
{
    #if GP_FMA_INTRINSICS
    return ScalarF{ _mm_fmadd_ss(s0.value, s1.value, s2.value) };
    #else
    return ScalarF{ _mm_add_ss(_mm_mul_ss(s0.value, s1.value), s2.value) };
    #endif
}
#endif

/// @brief Computes multiply-add: `(s0 * s1) + s2`.
/// @param[in] s0 First multiplicand.
/// @param[in] s1 Second multiplicand.
/// @param[in] s2 Addend.
/// @return `(s0 * s1) + s2`.
[[nodiscard]] GP_FORCEINLINE gp::Float32
    scalarMulAdd(const gp::Float32 s0, const gp::Float32 s1, const gp::Float32 s2) noexcept
{
#if GP_NEON_INTRINSICS
    return std::fma(s0, s1, s2);
#else
    return (s0 * s1) + s2;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Computes negative multiply-subtract: `s2 - (s0 * s1)`.
/// @param[in] s0 First multiplicand.
/// @param[in] s1 Second multiplicand.
/// @param[in] s2 Minuend.
/// @return `s2 - (s0 * s1)`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarNegMulSub(ScalarFArg s0, ScalarFArg s1, ScalarFArg s2) noexcept
{
    #if GP_FMA_INTRINSICS
    return ScalarF{ _mm_fnmadd_ss(s0.value, s1.value, s2.value) };
    #else
    return ScalarF{ _mm_sub_ss(s2.value, _mm_mul_ss(s0.value, s1.value)) };
    #endif
}
#endif

/// @brief Computes negative multiply-subtract: `s2 - (s0 * s1)`.
/// @param[in] s0 First multiplicand.
/// @param[in] s1 Second multiplicand.
/// @param[in] s2 Minuend.
/// @return `s2 - (s0 * s1)`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32
    scalarNegMulSub(const gp::Float32 s0, const gp::Float32 s1, const gp::Float32 s2) noexcept
{
    return s2 - (s0 * s1);
}

#if GP_SSE2_INTRINSICS
/// @brief Linearly interpolates between `start` and `end` at `alpha`: `((1 - alpha) * start) + (alpha * end)`.
/// @param[in] start Start value (returned exactly when `alpha == 0`).
/// @param[in] end End value (returned exactly when `alpha == 1`).
/// @param[in] alpha Interpolation factor.
/// @return Interpolated `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL
    scalarLerp(ScalarFArg start, ScalarFArg end, ScalarFArg alpha) noexcept
{
    return scalarMulAdd(end, alpha, scalarNegMulSub(start, alpha, start));
}
#endif

/// @brief Linearly interpolates between `start` and `end` at `alpha`: `((1 - alpha) * start) + (alpha * end)`.
/// @param[in] start Start value.
/// @param[in] end End value.
/// @param[in] alpha Interpolation factor.
/// @return Interpolated `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32
    scalarLerp(const gp::Float32 start, const gp::Float32 end, const gp::Float32 alpha) noexcept
{
    return scalarMulAdd(end, alpha, scalarNegMulSub(start, alpha, start));
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the natural exponential `e^input` using the same Cephes algorithm as `vectorExp`.
/// @param[in] input Exponent.
/// @return `e^input`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarExp(ScalarFArg input) noexcept
{
    return ScalarF{ detail::expF32x4(input.value) };
}
#endif

/// @brief Returns the natural exponential `e^input` using the same Cephes algorithm as `vectorExp`.
/// @param[in] input Exponent.
/// @return `e^input`.
[[nodiscard]] inline gp::Float32 GP_SIMD_CALL scalarExp(const gp::Float32 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(detail::expF32x4(_mm_set_ps1(input)));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_extract_lane(detail::expF32x4(wasm_f32x4_splat(input)), 0);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_f32(detail::expF32x4(vdupq_n_f32(input)), 0);
#else
    return detail::expF32(input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the natural logarithm `ln(input)` using the same Cephes algorithm as `vectorLog`.
/// @param[in] input Input value.
/// @return `ln(input)` (`-inf` for `0`, `NaN` for negative inputs).
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarLog(ScalarFArg input) noexcept
{
    return ScalarF{ detail::logF32x4(input.value) };
}
#endif

/// @brief Returns the natural logarithm `ln(input)` using the same Cephes algorithm as `vectorLog`.
/// @param[in] input Input value.
/// @return `ln(input)` (`-inf` for `0`, `NaN` for negative inputs).
[[nodiscard]] inline gp::Float32 GP_SIMD_CALL scalarLog(const gp::Float32 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(detail::logF32x4(_mm_set_ps1(input)));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_extract_lane(detail::logF32x4(wasm_f32x4_splat(input)), 0);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_f32(detail::logF32x4(vdupq_n_f32(input)), 0);
#else
    return detail::logF32(input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Computes `base^exponent` for positive `base` via `exp(exponent * log(base))`.
/// @param[in] base Positive base value.
/// @param[in] exponent Exponent value.
/// @return `base^exponent`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarPow(ScalarFArg base, ScalarFArg exponent) noexcept
{
    return scalarExp(scalarMul(scalarLog(base), exponent));
}
#endif

/// @brief Computes `base^exponent` for positive `base` via `exp(exponent * log(base))`.
/// @param[in] base Positive base value.
/// @param[in] exponent Exponent value.
/// @return `base^exponent`.
[[nodiscard]] inline gp::Float32 GP_SIMD_CALL scalarPow(const gp::Float32 base, const gp::Float32 exponent) noexcept
{
    return scalarExp(scalarLog(base) * exponent);
}

#if GP_SSE2_INTRINSICS
/// @brief Exponentially interpolates between `start` and `end`: `start * (end / start)^alpha`.
/// @param[in] start Non-zero start value (same sign as `end`).
/// @param[in] end Non-zero end value (same sign as `start`).
/// @param[in] alpha Interpolation factor.
/// @return Exponentially interpolated `ScalarF`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarEerp(ScalarFArg start, ScalarFArg end, ScalarFArg alpha) noexcept
{
    return scalarMul(start, scalarExp(scalarMul(scalarLog(scalarDiv(end, start)), alpha)));
}
#endif

/// @brief Exponentially interpolates between `start` and `end`: `start * (end / start)^alpha`.
/// @param[in] start Non-zero start value (same sign as `end`).
/// @param[in] end Non-zero end value (same sign as `start`).
/// @param[in] alpha Interpolation factor.
/// @return Exponentially interpolated `Float32`.
[[nodiscard]] inline gp::Float32 GP_SIMD_CALL
    scalarEerp(const gp::Float32 start, const gp::Float32 end, const gp::Float32 alpha) noexcept
{
    return start * scalarExp(scalarLog(end / start) * alpha);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the smaller of two `ScalarF` values (`rhs < lhs ? rhs : lhs`).
/// @param[in] lhs Left operand (returned on equality or NaN).
/// @param[in] rhs Right operand.
/// @return Minimum `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarMin(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return ScalarF{ _mm_min_ss(rhs.value, lhs.value) };
}
#endif

/// @brief Returns the smaller of two `Float32` values (`rhs < lhs ? rhs : lhs`).
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Minimum `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 scalarMin(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(_mm_min_ss(_mm_set_ps1(rhs), _mm_set_ps1(lhs)));
#else
    return gp::math::min(lhs, rhs);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the larger of two `ScalarF` values (`lhs < rhs ? rhs : lhs`).
/// @param[in] lhs Left operand (returned on equality or NaN).
/// @param[in] rhs Right operand.
/// @return Maximum `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarMax(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return ScalarF{ _mm_max_ss(rhs.value, lhs.value) };
}
#endif

/// @brief Returns the larger of two `Float32` values (`lhs < rhs ? rhs : lhs`).
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return Maximum `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 scalarMax(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(_mm_max_ss(_mm_set_ps1(rhs), _mm_set_ps1(lhs)));
#else
    return gp::math::max(lhs, rhs);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Selects between `ifTrue` and `ifFalse` based on a boolean condition.
/// @param[in] condition Selection predicate.
/// @param[in] ifTrue Returned when `condition` is true.
/// @param[in] ifFalse Returned when `condition` is false.
/// @return Selected `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL
    scalarSelect(const bool condition, ScalarFArg ifTrue, ScalarFArg ifFalse) noexcept
{
    return condition ? ifTrue : ifFalse;
}
#endif

/// @brief Selects between `ifTrue` and `ifFalse` based on a boolean condition.
/// @param[in] condition Selection predicate.
/// @param[in] ifTrue Returned when `condition` is true.
/// @param[in] ifFalse Returned when `condition` is false.
/// @return Selected `Float32`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32
    scalarSelect(const bool condition, const gp::Float32 ifTrue, const gp::Float32 ifFalse) noexcept
{
    return condition ? ifTrue : ifFalse;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `lhs == rhs`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarEqual(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return _mm_comieq_ss(lhs.value, rhs.value) != 0;
}
#endif

/// @brief Returns true if `lhs == rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr bool scalarEqual(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
    return lhs == rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `lhs < rhs`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarLessThan(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return _mm_comilt_ss(lhs.value, rhs.value) != 0;
}
#endif

/// @brief Returns true if `lhs < rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr bool scalarLessThan(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
    return lhs < rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `lhs <= rhs`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarLessEqual(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return _mm_comile_ss(lhs.value, rhs.value) != 0;
}
#endif

/// @brief Returns true if `lhs <= rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr bool scalarLessEqual(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
    return lhs <= rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `lhs > rhs`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarGreaterThan(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return _mm_comigt_ss(lhs.value, rhs.value) != 0;
}
#endif

/// @brief Returns true if `lhs > rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr bool scalarGreaterThan(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
    return lhs > rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `lhs >= rhs`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarGreaterEqual(ScalarFArg lhs, ScalarFArg rhs) noexcept
{
    return _mm_comige_ss(lhs.value, rhs.value) != 0;
}
#endif

/// @brief Returns true if `lhs >= rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr bool scalarGreaterEqual(const gp::Float32 lhs, const gp::Float32 rhs) noexcept
{
    return lhs >= rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `abs(lhs - rhs) <= threshold`.
/// @param[in] lhs First scalar.
/// @param[in] rhs Second scalar.
/// @param[in] threshold Maximum allowed difference.
/// @return True if within threshold; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    scalarNearEqual(ScalarFArg lhs, ScalarFArg rhs, ScalarFArg threshold) noexcept
{
    return scalarLessEqual(scalarAbs(scalarSub(lhs, rhs)), threshold);
}
#endif

/// @brief Returns true if `abs(lhs - rhs) <= threshold`.
/// @param[in] lhs First scalar.
/// @param[in] rhs Second scalar.
/// @param[in] threshold Maximum allowed difference.
/// @return True if within threshold; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool scalarNearEqual(
    const gp::Float32 lhs,
    const gp::Float32 rhs,
    const gp::Float32 threshold = constants::kDefaultThreshold<gp::Float32>
) noexcept
{
    return scalarAbs(lhs - rhs) <= threshold;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `input` is neither NaN nor infinite.
/// @param[in] input Source SIMD scalar.
/// @return True if finite; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarIsFinite(ScalarFArg input) noexcept
{
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 absInput = _mm_and_ps(input.value, absMask);
    const __m128 infinity = _mm_set_ps1(gp::NumericLimits<gp::Float32>::infinity());
    const __m128 isInf = _mm_cmpeq_ss(absInput, infinity);
    const __m128 isNaN = _mm_cmpneq_ss(input.value, input.value);
    const __m128 isNotFinite = _mm_or_ps(isInf, isNaN);
    return (_mm_movemask_ps(isNotFinite) & 0x01) == 0;
}
#endif

/// @brief Returns true if `input` is neither NaN nor infinite.
/// @param[in] input Source `Float32`.
/// @return True if finite; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool scalarIsFinite(const gp::Float32 input) noexcept
{
    return gp::math::isFinite(input);
}

#if GP_SSE2_INTRINSICS
/// @brief Rounds `input` to the nearest integer, ties away from zero (symmetric rounding).
/// @param[in] input Source SIMD scalar.
/// @return Symmetrically rounded `ScalarF`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarRoundSymmetric(ScalarFArg input) noexcept
{
    #if GP_SSE4_INTRINSICS
    const __m128 signMask = _mm_set_ps1(-0.0f);
    const __m128 sign = _mm_and_ps(input.value, signMask);
    const __m128 integerPart = _mm_round_ss(input.value, input.value, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
    const __m128 absFraction = _mm_andnot_ps(signMask, _mm_sub_ss(input.value, integerPart));
    const __m128 isHalfOrMore = _mm_cmpge_ss(absFraction, _mm_set_ps1(0.5f));
    const __m128 bias = _mm_and_ps(isHalfOrMore, _mm_or_ps(sign, _mm_set_ps1(1.0f)));
    const __m128 result = _mm_or_ps(_mm_add_ss(integerPart, bias), sign);
    return ScalarF{ result };
    #else
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 fractionalLimit = _mm_set_ps1(constants::kNoFractionLimitF);
    const __m128 absInput = _mm_and_ps(input.value, absMask);
    const __m128 isInputSmall = _mm_cmplt_ss(absInput, fractionalLimit);

    const __m128 signMask = _mm_set_ps1(-0.0f);
    const __m128 sign = _mm_and_ps(input.value, signMask);

    __m128 integerPart = _mm_cvtepi32_ps(_mm_cvttps_epi32(input.value));
    const __m128 absFraction = _mm_and_ps(_mm_sub_ss(input.value, integerPart), absMask);
    const __m128 isHalfOrMore = _mm_cmpge_ss(absFraction, _mm_set_ps1(0.5f));
    const __m128 bias = _mm_and_ps(isHalfOrMore, _mm_or_ps(sign, _mm_set_ps1(1.0f)));
    integerPart = _mm_or_ps(_mm_add_ss(integerPart, bias), sign);

    return ScalarF{ detail::selectF32x4(isInputSmall, integerPart, input.value) };
    #endif
}
#endif

/// @brief Rounds `input` to the nearest integer, ties away from zero (symmetric rounding).
/// @param[in] input Source `Float32`.
/// @return Symmetrically rounded `Float32`.
[[nodiscard]] inline gp::Float32 scalarRoundSymmetric(const gp::Float32 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarRoundSymmetric(scalarSet(input)));
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f32(vrndaq_f32(vdupq_n_f32(input)), 0);
#else
    if (!(scalarAbs(input) < constants::kNoFractionLimitF))
    {
        return input;
    }

    gp::Float32 integerPart = static_cast<gp::Float32>(static_cast<gp::Int32>(input));
    const gp::Float32 absFraction = scalarAbs(input - integerPart);
    if (absFraction >= 0.5f)
    {
        integerPart += std::copysign(1.0f, input);
    }
    return std::copysign(integerPart, input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Rounds `input` to the nearest integer, ties to even (banker's rounding).
/// @param[in] input Source SIMD scalar.
/// @return Rounded `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarRoundBankers(ScalarFArg input) noexcept
{
    #if GP_SSE4_INTRINSICS
    return ScalarF{ _mm_round_ss(input.value, input.value, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC) };
    #else
    const __m128 signMask = _mm_set_ps1(-0.0f);
    const __m128 sign = _mm_and_ps(input.value, signMask);
    const __m128 fractionalLimit = _mm_set_ps1(constants::kNoFractionLimitF);
    const __m128 truncatingOffset = _mm_or_ps(sign, fractionalLimit);
    __m128 integerPart = _mm_sub_ss(_mm_add_ss(input.value, truncatingOffset), truncatingOffset);
    integerPart = _mm_or_ps(integerPart, sign);

    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 absInput = _mm_and_ps(input.value, absMask);
    const __m128 isInputLarge = _mm_cmpge_ss(absInput, fractionalLimit);
    return ScalarF{ detail::selectF32x4(isInputLarge, input.value, integerPart) };
    #endif
}
#endif

/// @brief Rounds `input` to the nearest integer, ties to even (banker's rounding).
/// @param[in] input Source `Float32`.
/// @return Rounded `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 scalarRoundBankers(const gp::Float32 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarRoundBankers(scalarSet(input)));
#elif GP_WASM128_INTRINSICS
    return std::nearbyint(input);
#else
    if (!scalarIsFinite(input) || scalarAbs(input) >= constants::kNoFractionLimitF)
    {
        return input;
    }

    const gp::Int32 whole = static_cast<gp::Int32>(input);
    const gp::Float32 wholeF = static_cast<gp::Float32>(whole);
    const gp::Float32 remainder = scalarAbs(input - wholeF);

    gp::Float32 result = wholeF;
    if (remainder > 0.5f || (remainder == 0.5f && (whole % 2) != 0))
    {
        result = input >= 0.0f ? (wholeF + 1.0f) : (wholeF - 1.0f);
    }
    return std::copysign(result, input);
#endif
}

/// @brief Returns the fractional part of `value` (`value - floor(value)`).
/// @param[in] value Input `Float32`.
/// @return Fractional part in `[0, 1)`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 scalarFraction(const gp::Float32 value) noexcept
{
    return value - scalarFloor(value);
}

/// @brief Safely converts an integral value to `Float32`, asserting zero precision loss in debug builds.
/// @tparam InIntegralType Source integral type.
/// @param[in] input Source integral value.
/// @return Converted `Float32`.
template <concepts::IsIntegral InIntegralType>
[[nodiscard]] GP_FORCEINLINE gp::Float32 scalarSafeToFloat(const InIntegralType input) noexcept
{
    const gp::Float32 inputF = static_cast<gp::Float32>(input);
    GP_ASSERT(static_cast<InIntegralType>(inputF) == input, "Conversion to Float32 resulted in precision loss.");
    return inputF;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the sine of `angle` (radians) using a degree-11 minimax polynomial.
/// @param[in] angle Angle in radians.
/// @return `sin(angle)`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarSin(ScalarFArg angle) noexcept
{
    __m128 quotient = _mm_mul_ss(angle.value, _mm_set_ps1(constants::kOneDivTwoPi<gp::Float32>));
    quotient = scalarRoundBankers(ScalarF{ quotient }).value;
    quotient = _mm_mul_ss(quotient, _mm_set_ps1(constants::kTwoPi<gp::Float32>));
    __m128 x = _mm_sub_ss(angle.value, quotient);

    const __m128 signMask = _mm_set_ps1(-0.0f);
    const __m128 sign = _mm_and_ps(x, signMask);
    const __m128 reference = _mm_or_ps(sign, _mm_set_ps1(constants::kPi<gp::Float32>));
    const __m128 reflection = _mm_sub_ss(reference, x);

    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 xAbs = _mm_and_ps(x, absMask);
    const __m128 isLessEqualHalfPi = _mm_cmple_ss(xAbs, _mm_set_ps1(constants::kHalfPi<gp::Float32>));
    x = detail::selectF32x4(isLessEqualHalfPi, x, reflection);

    const gp::Float32 x2 = _mm_cvtss_f32(_mm_mul_ss(x, x));
    gp::Float32 result = (x2 * -2.3828544692960918e-8f) + 2.7521557770526783e-6f;
    result = (result * x2) - 1.9840782426250314e-4f;
    result = (result * x2) + 8.3333303183525942e-3f;
    result = (result * x2) - 1.6666666601721269e-1f;
    result = (result * x2) + 1.0f;
    result = result * _mm_cvtss_f32(x);
    return scalarSet(result);
}
#endif

/// @brief Returns the sine of `angle` (radians).
/// @param[in] angle Angle in radians.
/// @return `sin(angle)`.
[[nodiscard]] inline gp::Float32 GP_SIMD_CALL scalarSin(const gp::Float32 angle) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarSin(scalarSet(angle)));
#elif GP_NEON_INTRINSICS
    return std::sin(angle);
#else
    gp::Float32 quotient = angle * constants::kOneDivTwoPi<gp::Float32>;
    quotient = scalarRoundBankers(quotient);
    quotient = quotient * constants::kTwoPi<gp::Float32>;
    gp::Float32 x = angle - quotient;

    const gp::Float32 reference = std::copysign(constants::kPi<gp::Float32>, x);
    const gp::Float32 reflection = reference - x;
    const gp::Float32 xAbs = scalarAbs(x);
    x = xAbs <= constants::kHalfPi<gp::Float32> ? x : reflection;

    const gp::Float32 x2 = x * x;
    gp::Float32 result = (x2 * -2.3828544692960918e-8f) + 2.7521557770526783e-6f;
    result = (result * x2) - 1.9840782426250314e-4f;
    result = (result * x2) + 8.3333303183525942e-3f;
    result = (result * x2) - 1.6666666601721269e-1f;
    result = (result * x2) + 1.0f;
    return result * x;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the cosine of `angle` (radians) using a degree-10 minimax polynomial.
/// @param[in] angle Angle in radians.
/// @return `cos(angle)`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarCos(ScalarFArg angle) noexcept
{
    __m128 quotient = _mm_mul_ss(angle.value, _mm_set_ps1(constants::kOneDivTwoPi<gp::Float32>));
    quotient = scalarRoundBankers(ScalarF{ quotient }).value;
    quotient = _mm_mul_ss(quotient, _mm_set_ps1(constants::kTwoPi<gp::Float32>));
    __m128 x = _mm_sub_ss(angle.value, quotient);

    const __m128 signMask = _mm_set_ps1(-0.0f);
    const __m128 xSign = _mm_and_ps(x, signMask);
    const __m128 reference = _mm_or_ps(xSign, _mm_set_ps1(constants::kPi<gp::Float32>));
    const __m128 reflection = _mm_sub_ss(reference, x);

    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 xAbs = _mm_and_ps(x, absMask);
    const __m128 isLessEqualHalfPi = _mm_cmple_ss(xAbs, _mm_set_ps1(constants::kHalfPi<gp::Float32>));
    x = detail::selectF32x4(isLessEqualHalfPi, x, reflection);

    const gp::Float32 x2 = _mm_cvtss_f32(_mm_mul_ss(x, x));
    gp::Float32 result = (x2 * -2.6051615464872668e-7f) + 2.4760495088926859e-5f;
    result = (result * x2) - 1.3888377661039897e-3f;
    result = (result * x2) + 4.1666638865338612e-2f;
    result = (result * x2) - 4.9999999508695869e-1f;
    result = (result * x2) + 1.0f;

    const __m128 resultV = _mm_set_ps1(result);
    const __m128 cosine = _mm_or_ps(resultV, _mm_andnot_ps(isLessEqualHalfPi, signMask));
    return ScalarF{ cosine };
}
#endif

/// @brief Returns the cosine of `angle` (radians).
/// @param[in] angle Angle in radians.
/// @return `cos(angle)`.
[[nodiscard]] inline gp::Float32 GP_SIMD_CALL scalarCos(const gp::Float32 angle) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarCos(scalarSet(angle)));
#elif GP_NEON_INTRINSICS
    return std::cos(angle);
#else
    gp::Float32 quotient = angle * constants::kOneDivTwoPi<gp::Float32>;
    quotient = scalarRoundBankers(quotient);
    quotient = quotient * constants::kTwoPi<gp::Float32>;
    gp::Float32 x = angle - quotient;

    const gp::Float32 reference = std::copysign(constants::kPi<gp::Float32>, x);
    const gp::Float32 reflection = reference - x;
    const gp::Float32 xAbs = scalarAbs(x);
    x = xAbs <= constants::kHalfPi<gp::Float32> ? x : reflection;

    const gp::Float32 x2 = x * x;
    gp::Float32 result = (x2 * -2.6051615464872668e-7f) + 2.4760495088926859e-5f;
    result = (result * x2) - 1.3888377661039897e-3f;
    result = (result * x2) + 4.1666638865338612e-2f;
    result = (result * x2) - 4.9999999508695869e-1f;
    result = (result * x2) + 1.0f;

    return xAbs <= constants::kHalfPi<gp::Float32> ? result : -result;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Computes both sine and cosine of `angle`, returning `[sin(angle), cos(angle), ?, ?]`.
/// @param[in] angle Angle in radians.
/// @return `Vector4F` with `[x] = sin`, `[y] = cos`, `[zw]` undefined.
[[nodiscard]] inline Vector4F GP_SIMD_CALL scalarSinCos(ScalarFArg angle) noexcept
{
    const ScalarF s = scalarSin(angle);
    const ScalarF c = scalarCos(angle);
    return _mm_unpacklo_ps(s.value, c.value);
}
#endif

/// @brief Computes both sine and cosine of `angle`, returning `[sin(angle), cos(angle), ?, ?]`.
/// @param[in] angle Angle in radians.
/// @return `Vector4F` with `[x] = sin`, `[y] = cos`, `[zw]` undefined.
[[nodiscard]] inline Vector4F GP_SIMD_CALL scalarSinCos(const gp::Float32 angle) noexcept
{
    const ScalarF angleS = scalarSet(angle);
    const ScalarF s = scalarSin(angleS);
    const ScalarF c = scalarCos(angleS);

#if GP_SSE2_INTRINSICS
    return _mm_unpacklo_ps(s.value, c.value);
#elif GP_NEON_INTRINSICS
    return vsetq_lane_f32(c, vmovq_n_f32(s), 1);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_replace_lane(wasm_f32x4_splat(s), 1, c);
#else
    return Vector4F{ s, c, s, c };
#endif
}

/// @brief Computes both sine and cosine of `angle` into output parameters.
/// @param[in] angle Angle in radians.
/// @param[out] outSin Receives `sin(angle)`.
/// @param[out] outCos Receives `cos(angle)`.
inline void scalarSinCos(const gp::Float32 angle, gp::Float32& outSin, gp::Float32& outCos) noexcept
{
    outSin = scalarSin(angle);
    outCos = scalarCos(angle);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the arc-sine of `value` (`value` in `[-1, 1]`).
/// @param[in] value Input value in `[-1, 1]`.
/// @return Angle in radians in `[-pi/2, pi/2]`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarAsin(ScalarFArg value) noexcept
{
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 absValue = _mm_and_ps(value.value, absMask);

    const gp::Float32 x = _mm_cvtss_f32(absValue);
    gp::Float32 result = (x * -1.2690614339589956e-3f) + 6.7072304676685235e-3f;
    result = (result * x) - 1.7162031184398074e-2f;
    result = (result * x) + 3.0961594977611639e-2f;
    result = (result * x) - 5.0207843052845647e-2f;
    result = (result * x) + 8.8986946573346160e-2f;
    result = (result * x) - 2.1459960076929829e-1f;
    result = (result * x) + 1.5707963267948966f;

    const __m128 scale = _mm_sqrt_ss(_mm_sub_ss(_mm_set_ps1(1.0f), absValue));
    result = result * _mm_cvtss_f32(scale);

    if (_mm_cvtss_f32(value.value) < 0.0f)
    {
        result = constants::kPi<gp::Float32> - result;
    }

    return scalarSet(constants::kHalfPi<gp::Float32> - result);
}
#endif

/// @brief Returns the arc-sine of `value` (`value` in `[-1, 1]`).
/// @param[in] value Input value in `[-1, 1]`.
/// @return Angle in radians in `[-pi/2, pi/2]`.
[[nodiscard]] inline gp::Float32 scalarAsin(const gp::Float32 value) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarAsin(scalarSet(value)));
#elif GP_NEON_INTRINSICS
    return std::asin(value);
#else
    const gp::Float32 absValue = scalarAbs(value);
    gp::Float32 result = (absValue * -1.2690614339589956e-3f) + 6.7072304676685235e-3f;
    result = (result * absValue) - 1.7162031184398074e-2f;
    result = (result * absValue) + 3.0961594977611639e-2f;
    result = (result * absValue) - 5.0207843052845647e-2f;
    result = (result * absValue) + 8.8986946573346160e-2f;
    result = (result * absValue) - 2.1459960076929829e-1f;
    result = (result * absValue) + 1.5707963267948966f;

    result = result * scalarSqrt(1.0f - absValue);
    if (value < 0.0f)
    {
        result = constants::kPi<gp::Float32> - result;
    }
    return constants::kHalfPi<gp::Float32> - result;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the arc-cosine of `value` (`value` in `[-1, 1]`).
/// @param[in] value Input value in `[-1, 1]`.
/// @return Angle in radians in `[0, pi]`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarAcos(ScalarFArg value) noexcept
{
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 absValue = _mm_and_ps(value.value, absMask);

    const gp::Float32 x = _mm_cvtss_f32(absValue);
    gp::Float32 result = (x * -1.2690614339589956e-3f) + 6.7072304676685235e-3f;
    result = (result * x) - 1.7162031184398074e-2f;
    result = (result * x) + 3.0961594977611639e-2f;
    result = (result * x) - 5.0207843052845647e-2f;
    result = (result * x) + 8.8986946573346160e-2f;
    result = (result * x) - 2.1459960076929829e-1f;
    result = (result * x) + 1.5707963267948966f;

    const __m128 scale = _mm_sqrt_ss(_mm_sub_ss(_mm_set_ps1(1.0f), absValue));
    result = result * _mm_cvtss_f32(scale);

    if (_mm_cvtss_f32(value.value) < 0.0f)
    {
        result = constants::kPi<gp::Float32> - result;
    }

    return scalarSet(result);
}
#endif

/// @brief Returns the arc-cosine of `value` (`value` in `[-1, 1]`).
/// @param[in] value Input value in `[-1, 1]`.
/// @return Angle in radians in `[0, pi]`.
[[nodiscard]] inline gp::Float32 scalarAcos(const gp::Float32 value) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarAcos(scalarSet(value)));
#elif GP_NEON_INTRINSICS
    return std::acos(value);
#else
    const gp::Float32 absValue = scalarAbs(value);
    gp::Float32 result = (absValue * -1.2690614339589956e-3f) + 6.7072304676685235e-3f;
    result = (result * absValue) - 1.7162031184398074e-2f;
    result = (result * absValue) + 3.0961594977611639e-2f;
    result = (result * absValue) - 5.0207843052845647e-2f;
    result = (result * absValue) + 8.8986946573346160e-2f;
    result = (result * absValue) - 2.1459960076929829e-1f;
    result = (result * absValue) + 1.5707963267948966f;

    result = result * scalarSqrt(1.0f - absValue);
    if (value < 0.0f)
    {
        result = constants::kPi<gp::Float32> - result;
    }
    return result;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the tangent of `angle` (radians).
/// @param[in] angle Angle in radians.
/// @return `tan(angle)`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarTan(ScalarFArg angle) noexcept
{
    const ScalarF s = scalarSin(angle);
    const ScalarF c = scalarCos(angle);
    if (scalarCast(c) == 0.0f)
    {
        return scalarSet(std::copysign(gp::NumericLimits<gp::Float32>::infinity(), scalarCast(angle)));
    }
    return scalarDiv(s, c);
}
#endif

/// @brief Returns the tangent of `angle` (radians).
/// @param[in] angle Angle in radians.
/// @return `tan(angle)`.
[[nodiscard]] inline gp::Float32 scalarTan(const gp::Float32 angle) noexcept
{
#if GP_NEON_INTRINSICS
    return std::tan(angle);
#else
    const ScalarF angleS = scalarSet(angle);
    const ScalarF s = scalarSin(angleS);
    const ScalarF c = scalarCos(angleS);
    if (scalarCast(c) == 0.0f)
    {
        return std::copysign(gp::NumericLimits<gp::Float32>::infinity(), angle);
    }
    return scalarCast(scalarDiv(s, c));
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the arc-tangent of `value` using a degree-13 minimax polynomial.
/// @param[in] value Input tangent value.
/// @return Angle in radians in `[-pi/2, pi/2]`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarAtan(ScalarFArg value) noexcept
{
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 absValue = _mm_and_ps(value.value, absMask);

    const __m128 one = _mm_set_ps1(1.0f);
    const __m128 isLargerThanOne = _mm_cmpgt_ss(absValue, one);
    const __m128 reciprocal = _mm_div_ss(one, absValue);
    const __m128 x = detail::selectF32x4(isLargerThanOne, reciprocal, absValue);

    const gp::Float32 xS = _mm_cvtss_f32(x);
    const gp::Float32 x2 = xS * xS;

    gp::Float32 result = (x2 * 7.2128853633444123e-3f) - 3.5059680836411644e-2f;
    result = (result * x2) + 8.1675882859940430e-2f;
    result = (result * x2) - 1.3374657325451267e-1f;
    result = (result * x2) + 1.9856563505717162e-1f;
    result = (result * x2) - 3.3324998579202170e-1f;
    result = (result * x2) + 1.0f;
    result = result * xS;

    __m128 resultS = _mm_set_ps1(result);
    const __m128 remapped = _mm_sub_ss(_mm_set_ps1(constants::kHalfPi<gp::Float32>), resultS);
    resultS = detail::selectF32x4(isLargerThanOne, remapped, resultS);
    resultS = _mm_or_ps(resultS, _mm_and_ps(value.value, _mm_set_ps1(-0.0f)));
    return ScalarF{ resultS };
}
#endif

/// @brief Returns the arc-tangent of `value`.
/// @param[in] value Input tangent value.
/// @return Angle in radians in `[-pi/2, pi/2]`.
[[nodiscard]] inline gp::Float32 GP_SIMD_CALL scalarAtan(const gp::Float32 value) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarAtan(scalarSet(value)));
#elif GP_NEON_INTRINSICS
    return std::atan(value);
#else
    const gp::Float32 absValue = scalarAbs(value);
    const gp::Float32 x = absValue > 1.0f ? scalarReciprocal(absValue) : absValue;
    const gp::Float32 x2 = x * x;

    gp::Float32 result = (x2 * 7.2128853633444123e-3f) - 3.5059680836411644e-2f;
    result = (result * x2) + 8.1675882859940430e-2f;
    result = (result * x2) - 1.3374657325451267e-1f;
    result = (result * x2) + 1.9856563505717162e-1f;
    result = (result * x2) - 3.3324998579202170e-1f;
    result = (result * x2) + 1.0f;
    result = result * x;

    if (absValue > 1.0f)
    {
        result = constants::kHalfPi<gp::Float32> - result;
    }
    return value >= 0.0f ? result : -result;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the quadrant-aware arc-tangent of `y / x`.
/// @param[in] y Y coordinate.
/// @param[in] x X coordinate.
/// @return Angle in radians in `[-pi, pi]`.
[[nodiscard]] inline ScalarF GP_SIMD_CALL scalarAtan2(ScalarFArg y, ScalarFArg x) noexcept
{
    const __m128 zero = _mm_setzero_ps();
    const __m128 isXZero = _mm_cmpeq_ss(x.value, zero);
    const __m128 isYZero = _mm_cmpeq_ss(y.value, zero);
    const __m128 inputsAreZero = _mm_and_ps(isXZero, isYZero);
    const __m128 isXPositive = _mm_cmpgt_ss(x.value, zero);

    const __m128 signMask = _mm_set_ps1(-0.0f);
    const __m128 ySign = _mm_and_ps(y.value, signMask);

    const __m128 halfPi = _mm_set_ps1(constants::kHalfPi<gp::Float32>);
    const __m128 pi = _mm_set_ps1(constants::kPi<gp::Float32>);
    __m128 offset = _mm_or_ps(detail::selectF32x4(isXZero, halfPi, pi), ySign);
    offset = _mm_andnot_ps(isXPositive, offset);
    offset = _mm_andnot_ps(inputsAreZero, offset);

    const __m128 angle = _mm_div_ss(y.value, x.value);
    __m128 value = scalarAtan(ScalarF{ angle }).value;
    value = _mm_andnot_ps(isXZero, value);
    value = _mm_andnot_ps(inputsAreZero, value);

    return ScalarF{ _mm_add_ss(value, offset) };
}
#endif

/// @brief Returns the quadrant-aware arc-tangent of `y / x`.
/// @param[in] y Y coordinate.
/// @param[in] x X coordinate.
/// @return Angle in radians in `[-pi, pi]`.
[[nodiscard]] inline gp::Float32 scalarAtan2(const gp::Float32 y, const gp::Float32 x) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarAtan2(scalarSet(y), scalarSet(x)));
#elif GP_NEON_INTRINSICS
    return std::atan2(y, x);
#else
    if (x == 0.0f)
    {
        if (y == 0.0f)
        {
            return 0.0f;
        }
        return std::copysign(constants::kHalfPi<gp::Float32>, y);
    }

    const gp::Float32 value = scalarAtan(y / x);
    if (x > 0.0f)
    {
        return value;
    }
    return value + std::copysign(constants::kPi<gp::Float32>, y);
#endif
}

/// @brief Converts degrees to radians.
/// @param[in] deg Angle in degrees.
/// @return Angle in radians.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32 scalarDegToRad(const gp::Float32 deg) noexcept
{
    return deg * constants::kPiDivOneEighty<gp::Float32>;
}

/// @brief Converts radians to degrees.
/// @param[in] rad Angle in radians.
/// @return Angle in degrees.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32 scalarRadToDeg(const gp::Float32 rad) noexcept
{
    return rad * constants::kOneEightyDivPi<gp::Float32>;
}

}   // namespace gp::simd
