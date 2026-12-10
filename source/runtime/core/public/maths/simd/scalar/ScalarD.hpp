// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "maths/base/Arithmetic.hpp"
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

/// @brief Creates a `ScalarD` from a double-precision floating-point value.
/// @param[in] value Input `Float64` value.
/// @return Constructed `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarSet(const gp::Float64 value) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarD{ _mm_set1_pd(value) };
#else
    return value;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Stores a `ScalarD` into memory.
/// @param[in] input Source SIMD scalar.
/// @param[out] output Destination pointer.
GP_FORCEINLINE void GP_SIMD_CALL scalarStore(ScalarDArg input, gp::Float64* const output) noexcept
{
    _mm_store_sd(output, input.value);
}
#endif

/// @brief Stores a `Float64` scalar into memory.
/// @param[in] input Source scalar.
/// @param[out] output Destination pointer.
GP_FORCEINLINE void GP_SIMD_CALL scalarStore(const gp::Float64 input, gp::Float64* const output) noexcept
{
    *output = input;
}

/// @brief Extracts the underlying `Float64` value from a `ScalarD`.
/// @param[in] input Source SIMD scalar.
/// @return Extracted `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarCast(ScalarDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(input.value);
#else
    return input;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the largest integer value not greater than `input` (floor).
/// @param[in] input Source SIMD scalar.
/// @return Floored `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarFloor(ScalarDArg input) noexcept
{
    #if GP_SSE4_INTRINSICS
    return ScalarD{ _mm_round_sd(input.value, input.value, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC) };
    #else
    const __m128d absMask = _mm_castsi128_pd(_mm_set1_epi64x(static_cast<gp::Int64>(constants::kAbsMaskD)));
    const __m128d fractionalLimit = _mm_set1_pd(constants::kNoFractionLimitD);

    const __m128d absInput = _mm_and_pd(input.value, absMask);
    const __m128d isInputLarge = _mm_cmpge_sd(absInput, fractionalLimit);
    const __m128d isNaN = _mm_cmpneq_sd(input.value, input.value);
    const __m128d useOriginal = _mm_or_pd(isInputLarge, isNaN);

    const __m128d signMask = _mm_set1_pd(-0.0);
    const __m128d sign = _mm_and_pd(input.value, signMask);
    const __m128d truncatingOffset = _mm_or_pd(sign, fractionalLimit);
    const __m128d rounded = _mm_sub_sd(_mm_add_sd(input.value, truncatingOffset), truncatingOffset);

    const __m128d isGreater = _mm_cmpgt_sd(rounded, input.value);
    __m128d integerPart = _mm_sub_sd(rounded, _mm_and_pd(isGreater, _mm_set1_pd(1.0)));
    integerPart = _mm_or_pd(integerPart, sign);

    return ScalarD{ detail::selectF64x2(useOriginal, input.value, integerPart) };
    #endif
}
#endif

/// @brief Returns the largest integer value not greater than `input` (floor).
/// @param[in] input Source `Float64`.
/// @return Floored `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarFloor(const gp::Float64 input) noexcept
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
/// @return Ceiled `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarCeil(ScalarDArg input) noexcept
{
    #if GP_SSE4_INTRINSICS
    return ScalarD{ _mm_round_sd(input.value, input.value, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC) };
    #else
    const __m128d absMask = _mm_castsi128_pd(_mm_set1_epi64x(static_cast<gp::Int64>(constants::kAbsMaskD)));
    const __m128d fractionalLimit = _mm_set1_pd(constants::kNoFractionLimitD);

    const __m128d absInput = _mm_and_pd(input.value, absMask);
    const __m128d isInputLarge = _mm_cmpge_sd(absInput, fractionalLimit);
    const __m128d isNaN = _mm_cmpneq_sd(input.value, input.value);
    const __m128d useOriginal = _mm_or_pd(isInputLarge, isNaN);

    const __m128d signMask = _mm_set1_pd(-0.0);
    const __m128d sign = _mm_and_pd(input.value, signMask);
    const __m128d truncatingOffset = _mm_or_pd(sign, fractionalLimit);
    const __m128d rounded = _mm_sub_sd(_mm_add_sd(input.value, truncatingOffset), truncatingOffset);

    const __m128d isSmaller = _mm_cmplt_sd(rounded, input.value);
    __m128d integerPart = _mm_add_sd(rounded, _mm_and_pd(isSmaller, _mm_set1_pd(1.0)));
    integerPart = _mm_or_pd(integerPart, sign);

    return ScalarD{ detail::selectF64x2(useOriginal, input.value, integerPart) };
    #endif
}
#endif

/// @brief Returns the smallest integer value not less than `input` (ceil).
/// @param[in] input Source `Float64`.
/// @return Ceiled `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarCeil(const gp::Float64 input) noexcept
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
/// @return Clamped `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL
    scalarClamp(ScalarDArg input, ScalarDArg minVal, ScalarDArg maxVal) noexcept
{
    return ScalarD{ _mm_min_sd(maxVal.value, _mm_max_sd(minVal.value, input.value)) };
}
#endif

/// @brief Clamps `input` to `[minVal, maxVal]`.
/// @param[in] input Value to clamp.
/// @param[in] minVal Lower bound.
/// @param[in] maxVal Upper bound.
/// @return Clamped `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL
    scalarClamp(const gp::Float64 input, const gp::Float64 minVal, const gp::Float64 maxVal) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(_mm_min_sd(_mm_set1_pd(maxVal), _mm_max_sd(_mm_set1_pd(minVal), _mm_set1_pd(input))));
#else
    return gp::math::min(gp::math::max(input, minVal), maxVal);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Negates a `ScalarD`.
/// @param[in] input Source SIMD scalar.
/// @return Negated `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarNeg(ScalarDArg input) noexcept
{
    return ScalarD{ _mm_xor_pd(input.value, _mm_set1_pd(-0.0)) };
}
#endif

/// @brief Negates a `Float64`.
/// @param[in] input Source `Float64`.
/// @return Negated `Float64`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64 scalarNeg(const gp::Float64 input) noexcept
{
    return -input;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the absolute value of a `ScalarD`.
/// @param[in] input Source SIMD scalar.
/// @return Non-negative `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarAbs(ScalarDArg input) noexcept
{
    const __m128d absMask = _mm_castsi128_pd(_mm_set1_epi64x(static_cast<gp::Int64>(constants::kAbsMaskD)));
    return ScalarD{ _mm_and_pd(input.value, absMask) };
}
#endif

/// @brief Returns the absolute value of a `Float64`.
/// @param[in] input Source `Float64`.
/// @return Non-negative `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarAbs(const gp::Float64 input) noexcept
{
    return gp::math::abs(input);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the square root of a `ScalarD`.
/// @param[in] input Source SIMD scalar.
/// @return Square root `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarSqrt(ScalarDArg input) noexcept
{
    return ScalarD{ _mm_sqrt_sd(input.value, input.value) };
}
#endif

/// @brief Returns the square root of a `Float64`.
/// @param[in] input Source `Float64`.
/// @return Square root `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarSqrt(const gp::Float64 input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d inputV = _mm_set1_pd(input);
    return _mm_cvtsd_f64(_mm_sqrt_sd(inputV, inputV));
#else
    return gp::math::sqrt(input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the reciprocal square root (`1 / sqrt(input)`) of a `ScalarD`.
/// @param[in] input Source SIMD scalar.
/// @return Reciprocal square root `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarSqrtReciprocal(ScalarDArg input) noexcept
{
    const __m128d inputSqrt = _mm_sqrt_sd(input.value, input.value);
    return ScalarD{ _mm_div_sd(_mm_set_sd(1.0), inputSqrt) };
}
#endif

/// @brief Returns the reciprocal square root (`1 / sqrt(input)`) of a `Float64`.
/// @param[in] input Source `Float64`.
/// @return Reciprocal square root `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarSqrtReciprocal(const gp::Float64 input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d inputV = _mm_set1_pd(input);
    const __m128d inputSqrt = _mm_sqrt_sd(inputV, inputV);
    return _mm_cvtsd_f64(_mm_div_sd(_mm_set_sd(1.0), inputSqrt));
#else
    return 1.0 / scalarSqrt(input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the reciprocal (`1 / input`) of a `ScalarD`.
/// @param[in] input Source SIMD scalar.
/// @return Reciprocal `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarReciprocal(ScalarDArg input) noexcept
{
    return ScalarD{ _mm_div_sd(_mm_set1_pd(1.0), input.value) };
}
#endif

/// @brief Returns the reciprocal (`1 / input`) of a `Float64`.
/// @param[in] input Source `Float64`.
/// @return Reciprocal `Float64`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64 GP_SIMD_CALL scalarReciprocal(const gp::Float64 input) noexcept
{
    return 1.0 / input;
}

#if GP_SSE2_INTRINSICS
/// @brief Adds two `ScalarD` values.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarAdd(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return ScalarD{ _mm_add_sd(lhs.value, rhs.value) };
}
#endif

/// @brief Adds two `Float64` values.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64 GP_SIMD_CALL
    scalarAdd(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
    return lhs + rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Subtracts two `ScalarD` values (`lhs - rhs`).
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarSub(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return ScalarD{ _mm_sub_sd(lhs.value, rhs.value) };
}
#endif

/// @brief Subtracts two `Float64` values (`lhs - rhs`).
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64 GP_SIMD_CALL
    scalarSub(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
    return lhs - rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Multiplies two `ScalarD` values.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarMul(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return ScalarD{ _mm_mul_sd(lhs.value, rhs.value) };
}
#endif

/// @brief Multiplies two `Float64` values.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64 GP_SIMD_CALL
    scalarMul(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
    return lhs * rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Divides two `ScalarD` values (`lhs / rhs`).
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarDiv(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return ScalarD{ _mm_div_sd(lhs.value, rhs.value) };
}
#endif

/// @brief Divides two `Float64` values (`lhs / rhs`).
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64 GP_SIMD_CALL
    scalarDiv(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
    return lhs / rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Computes multiply-add: `(s0 * s1) + s2`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarMulAdd(ScalarDArg s0, ScalarDArg s1, ScalarDArg s2) noexcept
{
    #if GP_FMA_INTRINSICS
    return ScalarD{ _mm_fmadd_sd(s0.value, s1.value, s2.value) };
    #else
    return ScalarD{ _mm_add_sd(_mm_mul_sd(s0.value, s1.value), s2.value) };
    #endif
}
#endif

/// @brief Computes multiply-add: `(s0 * s1) + s2`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL
    scalarMulAdd(const gp::Float64 s0, const gp::Float64 s1, const gp::Float64 s2) noexcept
{
#if GP_NEON_INTRINSICS
    return std::fma(s0, s1, s2);
#else
    return (s0 * s1) + s2;
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Computes negative multiply-subtract: `s2 - (s0 * s1)`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarNegMulSub(ScalarDArg s0, ScalarDArg s1, ScalarDArg s2) noexcept
{
    #if GP_FMA_INTRINSICS
    return ScalarD{ _mm_fnmadd_sd(s0.value, s1.value, s2.value) };
    #else
    return ScalarD{ _mm_sub_sd(s2.value, _mm_mul_sd(s0.value, s1.value)) };
    #endif
}
#endif

/// @brief Computes negative multiply-subtract: `s2 - (s0 * s1)`.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64 GP_SIMD_CALL
    scalarNegMulSub(const gp::Float64 s0, const gp::Float64 s1, const gp::Float64 s2) noexcept
{
    return s2 - (s0 * s1);
}

#if GP_SSE2_INTRINSICS
/// @brief Linearly interpolates between `start` and `end` at `alpha`: `((1 - alpha) * start) + (alpha * end)`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL
    scalarLerp(ScalarDArg start, ScalarDArg end, ScalarDArg alpha) noexcept
{
    return scalarMulAdd(end, alpha, scalarNegMulSub(start, alpha, start));
}
#endif

/// @brief Linearly interpolates between `start` and `end` at `alpha`: `((1 - alpha) * start) + (alpha * end)`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL
    scalarLerp(const gp::Float64 start, const gp::Float64 end, const gp::Float64 alpha) noexcept
{
    return scalarMulAdd(end, alpha, scalarNegMulSub(start, alpha, start));
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the natural exponential `e^input` using the same Cephes algorithm as `vectorExp`.
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarExp(ScalarDArg input) noexcept
{
    return ScalarD{ detail::expF64x2(input.value) };
}
#endif

/// @brief Returns the natural exponential `e^input` using the same Cephes algorithm as `vectorExp`.
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarExp(const gp::Float64 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(detail::expF64x2(_mm_set1_pd(input)));
#elif GP_WASM128_INTRINSICS
    return wasm_f64x2_extract_lane(detail::expF64x2(wasm_f64x2_splat(input)), 0);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(detail::expF64x2(vdupq_n_f64(input)), 0);
#else
    return detail::expF64(input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the natural logarithm `ln(input)` using the same Cephes algorithm as `vectorLog`.
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarLog(ScalarDArg input) noexcept
{
    return ScalarD{ detail::logF64x2(input.value) };
}
#endif

/// @brief Returns the natural logarithm `ln(input)` using the same Cephes algorithm as `vectorLog`.
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarLog(const gp::Float64 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(detail::logF64x2(_mm_set1_pd(input)));
#elif GP_WASM128_INTRINSICS
    return wasm_f64x2_extract_lane(detail::logF64x2(wasm_f64x2_splat(input)), 0);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(detail::logF64x2(vdupq_n_f64(input)), 0);
#else
    return detail::logF64(input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Computes `base^exponent` for positive `base` via `exp(exponent * log(base))`.
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarPow(ScalarDArg base, ScalarDArg exponent) noexcept
{
    return scalarExp(scalarMul(scalarLog(base), exponent));
}
#endif

/// @brief Computes `base^exponent` for positive `base` via `exp(exponent * log(base))`.
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarPow(const gp::Float64 base, const gp::Float64 exponent) noexcept
{
    return scalarExp(scalarLog(base) * exponent);
}

#if GP_SSE2_INTRINSICS
/// @brief Exponentially interpolates between `start` and `end`: `start * (end / start)^alpha`.
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarEerp(ScalarDArg start, ScalarDArg end, ScalarDArg alpha) noexcept
{
    return scalarMul(start, scalarExp(scalarMul(scalarLog(scalarDiv(end, start)), alpha)));
}
#endif

/// @brief Exponentially interpolates between `start` and `end`: `start * (end / start)^alpha`.
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL
    scalarEerp(const gp::Float64 start, const gp::Float64 end, const gp::Float64 alpha) noexcept
{
    return start * scalarExp(scalarLog(end / start) * alpha);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the smaller of two `ScalarD` values (`rhs < lhs ? rhs : lhs`).
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarMin(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return ScalarD{ _mm_min_sd(rhs.value, lhs.value) };
}
#endif

/// @brief Returns the smaller of two `Float64` values (`rhs < lhs ? rhs : lhs`).
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarMin(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(_mm_min_sd(_mm_set1_pd(rhs), _mm_set1_pd(lhs)));
#else
    return gp::math::min(lhs, rhs);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the larger of two `ScalarD` values (`lhs < rhs ? rhs : lhs`).
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarMax(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return ScalarD{ _mm_max_sd(rhs.value, lhs.value) };
}
#endif

/// @brief Returns the larger of two `Float64` values (`lhs < rhs ? rhs : lhs`).
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarMax(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(_mm_max_sd(_mm_set1_pd(rhs), _mm_set1_pd(lhs)));
#else
    return gp::math::max(lhs, rhs);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Selects between `ifTrue` and `ifFalse` based on a boolean condition.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL
    scalarSelect(const bool condition, ScalarDArg ifTrue, ScalarDArg ifFalse) noexcept
{
    return condition ? ifTrue : ifFalse;
}
#endif

/// @brief Selects between `ifTrue` and `ifFalse` based on a boolean condition.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64
    scalarSelect(const bool condition, const gp::Float64 ifTrue, const gp::Float64 ifFalse) noexcept
{
    return condition ? ifTrue : ifFalse;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `lhs == rhs`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarEqual(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return _mm_comieq_sd(lhs.value, rhs.value) != 0;
}
#endif

/// @brief Returns true if `lhs == rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr bool GP_SIMD_CALL
    scalarEqual(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
    return lhs == rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `lhs < rhs`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarLessThan(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return _mm_comilt_sd(lhs.value, rhs.value) != 0;
}
#endif

/// @brief Returns true if `lhs < rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr bool GP_SIMD_CALL
    scalarLessThan(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
    return lhs < rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `lhs <= rhs`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarLessEqual(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return _mm_comile_sd(lhs.value, rhs.value) != 0;
}
#endif

/// @brief Returns true if `lhs <= rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr bool GP_SIMD_CALL
    scalarLessEqual(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
    return lhs <= rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `lhs > rhs`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarGreaterThan(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return _mm_comigt_sd(lhs.value, rhs.value) != 0;
}
#endif

/// @brief Returns true if `lhs > rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr bool GP_SIMD_CALL
    scalarGreaterThan(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
    return lhs > rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `lhs >= rhs`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarGreaterEqual(ScalarDArg lhs, ScalarDArg rhs) noexcept
{
    return _mm_comige_sd(lhs.value, rhs.value) != 0;
}
#endif

/// @brief Returns true if `lhs >= rhs`.
[[nodiscard]] GP_FORCEINLINE constexpr bool GP_SIMD_CALL
    scalarGreaterEqual(const gp::Float64 lhs, const gp::Float64 rhs) noexcept
{
    return lhs >= rhs;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `abs(lhs - rhs) <= threshold`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    scalarNearEqual(ScalarDArg lhs, ScalarDArg rhs, ScalarDArg threshold) noexcept
{
    return scalarLessEqual(scalarAbs(scalarSub(lhs, rhs)), threshold);
}
#endif

/// @brief Returns true if `abs(lhs - rhs) <= threshold`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarNearEqual(
    const gp::Float64 lhs,
    const gp::Float64 rhs,
    const gp::Float64 threshold = constants::kDefaultThreshold<gp::Float64>
) noexcept
{
    return scalarAbs(lhs - rhs) <= threshold;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns true if `input` is neither NaN nor infinite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarIsFinite(ScalarDArg input) noexcept
{
    const __m128d absMask = _mm_castsi128_pd(_mm_set1_epi64x(static_cast<gp::Int64>(constants::kAbsMaskD)));
    const __m128d absInput = _mm_and_pd(input.value, absMask);
    const __m128d infinity = _mm_set1_pd(gp::NumericLimits<gp::Float64>::infinity());
    const __m128d isInf = _mm_cmpeq_sd(absInput, infinity);
    const __m128d isNaN = _mm_cmpneq_sd(input.value, input.value);
    const __m128d isNotFinite = _mm_or_pd(isInf, isNaN);
    return (_mm_movemask_pd(isNotFinite) & 0x01) == 0;
}
#endif

/// @brief Returns true if `input` is neither NaN nor infinite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL scalarIsFinite(const gp::Float64 input) noexcept
{
    return gp::math::isFinite(input);
}

#if GP_SSE2_INTRINSICS
/// @brief Rounds `input` to the nearest integer, ties away from zero (symmetric rounding).
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarRoundSymmetric(ScalarDArg input) noexcept
{
    #if GP_SSE4_INTRINSICS
    const __m128d signMask = _mm_set1_pd(-0.0);
    const __m128d sign = _mm_and_pd(input.value, signMask);
    const __m128d integerPart = _mm_round_sd(input.value, input.value, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
    const __m128d absFraction = _mm_andnot_pd(signMask, _mm_sub_sd(input.value, integerPart));
    const __m128d isHalfOrMore = _mm_cmpge_sd(absFraction, _mm_set1_pd(0.5));
    const __m128d bias = _mm_and_pd(isHalfOrMore, _mm_or_pd(sign, _mm_set1_pd(1.0)));
    const __m128d result = _mm_or_pd(_mm_add_sd(integerPart, bias), sign);
    return ScalarD{ result };
    #else
    const __m128d absMask = _mm_castsi128_pd(_mm_set1_epi64x(static_cast<gp::Int64>(constants::kAbsMaskD)));
    const __m128d fractionalLimit = _mm_set1_pd(constants::kNoFractionLimitD);
    const __m128d absInput = _mm_and_pd(input.value, absMask);
    const __m128d isInputSmall = _mm_cmplt_sd(absInput, fractionalLimit);

    const __m128d signMask = _mm_set1_pd(-0.0);
    const __m128d sign = _mm_and_pd(input.value, signMask);

    __m128d rounded = _mm_sub_sd(_mm_add_sd(absInput, fractionalLimit), fractionalLimit);
    const __m128d isTieRoundedDown = _mm_cmpge_sd(_mm_sub_sd(absInput, rounded), _mm_set1_pd(0.5));
    rounded = _mm_add_sd(rounded, _mm_and_pd(isTieRoundedDown, _mm_set1_pd(1.0)));
    const __m128d integerPart = _mm_or_pd(rounded, sign);

    return ScalarD{ detail::selectF64x2(isInputSmall, integerPart, input.value) };
    #endif
}
#endif

/// @brief Rounds `input` to the nearest integer, ties away from zero (symmetric rounding).
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarRoundSymmetric(const gp::Float64 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarRoundSymmetric(scalarSet(input)));
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(vrndaq_f64(vdupq_n_f64(input)), 0);
#else
    if (!(scalarAbs(input) < constants::kNoFractionLimitD))
    {
        return input;
    }

    gp::Float64 integerPart = static_cast<gp::Float64>(static_cast<gp::Int64>(input));
    const gp::Float64 absFraction = scalarAbs(input - integerPart);
    if (absFraction >= 0.5)
    {
        integerPart += std::copysign(1.0, input);
    }
    return std::copysign(integerPart, input);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Rounds `input` to the nearest integer, ties to even (banker's rounding).
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarRoundBankers(ScalarDArg input) noexcept
{
    #if GP_SSE4_INTRINSICS
    return ScalarD{ _mm_round_sd(input.value, input.value, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC) };
    #else
    const __m128d absMask = _mm_castsi128_pd(_mm_set1_epi64x(static_cast<gp::Int64>(constants::kAbsMaskD)));
    const __m128d signMask = _mm_set1_pd(-0.0);
    const __m128d sign = _mm_and_pd(input.value, signMask);
    const __m128d fractionalLimit = _mm_set1_pd(constants::kNoFractionLimitD);
    const __m128d truncatingOffset = _mm_or_pd(sign, fractionalLimit);
    __m128d integerPart = _mm_sub_sd(_mm_add_sd(input.value, truncatingOffset), truncatingOffset);
    integerPart = _mm_or_pd(integerPart, sign);

    const __m128d absInput = _mm_and_pd(input.value, absMask);
    const __m128d isInputLarge = _mm_cmpge_sd(absInput, fractionalLimit);
    return ScalarD{ detail::selectF64x2(isInputLarge, input.value, integerPart) };
    #endif
}
#endif

/// @brief Rounds `input` to the nearest integer, ties to even (banker's rounding).
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarRoundBankers(const gp::Float64 input) noexcept
{
#if GP_SSE2_INTRINSICS
    return scalarCast(scalarRoundBankers(scalarSet(input)));
#elif GP_WASM128_INTRINSICS
    return std::nearbyint(input);
#else
    if (!scalarIsFinite(input) || scalarAbs(input) >= constants::kNoFractionLimitD)
    {
        return input;
    }

    const gp::Int64 whole = static_cast<gp::Int64>(input);
    const gp::Float64 wholeF = static_cast<gp::Float64>(whole);
    const gp::Float64 remainder = scalarAbs(input - wholeF);

    gp::Float64 result = wholeF;
    if (remainder > 0.5 || (remainder == 0.5 && (whole % 2) != 0))
    {
        result = input >= 0.0 ? (wholeF + 1.0) : (wholeF - 1.0);
    }
    return std::copysign(result, input);
#endif
}

/// @brief Returns the fractional part of `value` (`value - floor(value)`).
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarFraction(const gp::Float64 value) noexcept
{
    return value - scalarFloor(value);
}

/// @brief Safely converts an integral value to `Float64`, asserting zero precision loss in debug builds.
template <concepts::IsIntegral InIntegralType>
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL scalarSafeToDouble(const InIntegralType input) noexcept
{
    const gp::Float64 inputF = static_cast<gp::Float64>(input);
    GP_ASSERT(static_cast<InIntegralType>(inputF) == input, "Conversion to Float64 resulted in precision loss.");
    return inputF;
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the sine of `angle` (radians).
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarSin(ScalarDArg angle) noexcept
{
    return scalarSet(std::sin(scalarCast(angle)));
}
#endif

/// @brief Returns the sine of `angle` (radians).
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarSin(const gp::Float64 angle) noexcept
{
    return std::sin(angle);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the cosine of `angle` (radians).
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarCos(ScalarDArg angle) noexcept
{
    return scalarSet(std::cos(scalarCast(angle)));
}
#endif

/// @brief Returns the cosine of `angle` (radians).
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarCos(const gp::Float64 angle) noexcept
{
    return std::cos(angle);
}

#if GP_SSE2_INTRINSICS
/// @brief Computes both sine and cosine of `angle`, returning `[sin(angle), cos(angle), ?, ?]`.
[[nodiscard]] inline Vector4D GP_SIMD_CALL scalarSinCos(ScalarDArg angle) noexcept
{
    const ScalarD s = scalarSin(angle);
    const ScalarD c = scalarCos(angle);
    const __m128d xy = _mm_unpacklo_pd(s.value, c.value);
    return Vector4D{ xy, xy };
}
#endif

/// @brief Computes both sine and cosine of `angle`, returning `[sin(angle), cos(angle), ?, ?]`.
[[nodiscard]] inline Vector4D GP_SIMD_CALL scalarSinCos(const gp::Float64 angle) noexcept
{
    const ScalarD angleS = scalarSet(angle);
    const ScalarD s = scalarSin(angleS);
    const ScalarD c = scalarCos(angleS);

#if GP_SSE2_INTRINSICS
    const __m128d xy = _mm_unpacklo_pd(s.value, c.value);
    return Vector4D{ xy, xy };
#elif GP_NEON64_INTRINSICS
    const float64x2_t xy = vcombine_f64(vdup_n_f64(s), vdup_n_f64(c));
    return Vector4D{ xy, xy };
#elif GP_WASM128_INTRINSICS
    const v128_t xy = wasm_f64x2_make(s, c);
    return Vector4D{ xy, xy };
#else
    return Vector4D{ s, c, s, c };
#endif
}

/// @brief Computes both sine and cosine of `angle` into output parameters.
inline void GP_SIMD_CALL scalarSinCos(const gp::Float64 angle, gp::Float64& outSin, gp::Float64& outCos) noexcept
{
    outSin = scalarSin(angle);
    outCos = scalarCos(angle);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the arc-sine of `value` (`value` in `[-1, 1]`).
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarAsin(ScalarDArg value) noexcept
{
    return scalarSet(std::asin(scalarCast(value)));
}
#endif

/// @brief Returns the arc-sine of `value` (`value` in `[-1, 1]`).
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarAsin(const gp::Float64 value) noexcept
{
    return std::asin(value);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the arc-cosine of `value` (`value` in `[-1, 1]`).
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarAcos(ScalarDArg value) noexcept
{
    return scalarSet(std::acos(scalarCast(value)));
}
#endif

/// @brief Returns the arc-cosine of `value` (`value` in `[-1, 1]`).
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarAcos(const gp::Float64 value) noexcept
{
    return std::acos(value);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the tangent of `angle` (radians).
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarTan(ScalarDArg angle) noexcept
{
    return scalarSet(std::tan(scalarCast(angle)));
}
#endif

/// @brief Returns the tangent of `angle` (radians).
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarTan(const gp::Float64 angle) noexcept
{
    return std::tan(angle);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the arc-tangent of `value`.
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarAtan(ScalarDArg value) noexcept
{
    return scalarSet(std::atan(scalarCast(value)));
}
#endif

/// @brief Returns the arc-tangent of `value`.
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarAtan(const gp::Float64 value) noexcept
{
    return std::atan(value);
}

#if GP_SSE2_INTRINSICS
/// @brief Returns the quadrant-aware arc-tangent of `y / x`.
[[nodiscard]] inline ScalarD GP_SIMD_CALL scalarAtan2(ScalarDArg y, ScalarDArg x) noexcept
{
    const __m128d zero = _mm_setzero_pd();
    const __m128d isXZero = _mm_cmpeq_sd(x.value, zero);
    const __m128d isYZero = _mm_cmpeq_sd(y.value, zero);
    const __m128d inputsAreZero = _mm_and_pd(isXZero, isYZero);
    const __m128d isXPositive = _mm_cmpgt_sd(x.value, zero);

    const __m128d signMask = _mm_set1_pd(-0.0);
    const __m128d ySign = _mm_and_pd(y.value, signMask);

    const __m128d halfPi = _mm_set1_pd(constants::kHalfPi<gp::Float64>);
    const __m128d pi = _mm_set1_pd(constants::kPi<gp::Float64>);
    __m128d offset = _mm_or_pd(detail::selectF64x2(isXZero, halfPi, pi), ySign);
    offset = _mm_andnot_pd(isXPositive, offset);
    offset = _mm_andnot_pd(inputsAreZero, offset);

    const __m128d angle = _mm_div_sd(y.value, x.value);
    __m128d value = scalarAtan(ScalarD{ angle }).value;
    value = _mm_andnot_pd(isXZero, value);
    value = _mm_andnot_pd(inputsAreZero, value);

    return ScalarD{ _mm_add_sd(value, offset) };
}
#endif

/// @brief Returns the quadrant-aware arc-tangent of `y / x`.
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL scalarAtan2(const gp::Float64 y, const gp::Float64 x) noexcept
{
    if (x == 0.0)
    {
        if (y == 0.0)
        {
            return 0.0;
        }
        return std::copysign(constants::kHalfPi<gp::Float64>, y);
    }

    const gp::Float64 value = scalarAtan(y / x);
    if (x > 0.0)
    {
        return value;
    }
    return value + std::copysign(constants::kPi<gp::Float64>, y);
}

/// @brief Converts degrees to radians.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64 GP_SIMD_CALL scalarDegToRad(const gp::Float64 deg) noexcept
{
    return deg * constants::kPiDivOneEighty<gp::Float64>;
}

/// @brief Converts radians to degrees.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64 GP_SIMD_CALL scalarRadToDeg(const gp::Float64 rad) noexcept
{
    return rad * constants::kOneEightyDivPi<gp::Float64>;
}

}   // namespace gp::simd
