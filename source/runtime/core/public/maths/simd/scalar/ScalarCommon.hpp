// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdConstants.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdMemory.hpp"
#include "maths/simd/SimdTypes.hpp"
#include <cmath>   // IWYU pragma: keep
#include <limits>

namespace gp::simd
{

namespace detail
{

// Cephes float32 exp/log polynomial constants
inline constexpr gp::Float32 kExpF32MinInput = -104.0f;
inline constexpr gp::Float32 kExpF32MaxInput = 89.0f;
inline constexpr gp::Float32 kExpF32Log2E = 1.44269504088896341f;
inline constexpr gp::Float32 kExpF32RoundBias = 12582912.0f;   // 1.5 * 2^23
inline constexpr gp::Int32 kExpF32RoundBiasBits = 0x4B400000;
inline constexpr gp::Float32 kF32Ln2Hi = 0.693359375f;
inline constexpr gp::Float32 kF32Ln2Lo = -2.12194440e-4f;
inline constexpr gp::Float32 kExpF32C0 = 1.9875691500e-4f;
inline constexpr gp::Float32 kExpF32C1 = 1.3981999507e-3f;
inline constexpr gp::Float32 kExpF32C2 = 8.3334519073e-3f;
inline constexpr gp::Float32 kExpF32C3 = 4.1665795894e-2f;
inline constexpr gp::Float32 kExpF32C4 = 1.6666665459e-1f;
inline constexpr gp::Float32 kExpF32C5 = 5.0000001201e-1f;

inline constexpr gp::Float32 kLogF32DenormalScale = 8388608.0f;   // 2^23
inline constexpr gp::Float32 kLogF32SqrtHalf = 0.707106781186547524f;
inline constexpr gp::Float32 kLogF32C0 = 7.0376836292e-2f;
inline constexpr gp::Float32 kLogF32C1 = -1.1514610310e-1f;
inline constexpr gp::Float32 kLogF32C2 = 1.1676998740e-1f;
inline constexpr gp::Float32 kLogF32C3 = -1.2420140846e-1f;
inline constexpr gp::Float32 kLogF32C4 = 1.4249322787e-1f;
inline constexpr gp::Float32 kLogF32C5 = -1.6668057665e-1f;
inline constexpr gp::Float32 kLogF32C6 = 2.0000714765e-1f;
inline constexpr gp::Float32 kLogF32C7 = -2.4999993993e-1f;
inline constexpr gp::Float32 kLogF32C8 = 3.3333331174e-1f;

// Cephes float64 exp/log rational constants
inline constexpr gp::Float64 kExpF64MinInput = -746.0;
inline constexpr gp::Float64 kExpF64MaxInput = 710.0;
inline constexpr gp::Float64 kExpF64Log2E = 1.4426950408889634073599;
inline constexpr gp::Float64 kExpF64RoundBias = 6755399441055744.0;   // 1.5 * 2^52
inline constexpr gp::Int64 kExpF64RoundBiasBits = 0x4338000000000000ll;
inline constexpr gp::Float64 kExpF64Ln2Hi = 6.93145751953125e-1;
inline constexpr gp::Float64 kExpF64Ln2Lo = 1.42860682030941723212e-6;
inline constexpr gp::Float64 kExpF64P0 = 1.26177193074810590878e-4;
inline constexpr gp::Float64 kExpF64P1 = 3.02994407707441961300e-2;
inline constexpr gp::Float64 kExpF64P2 = 9.99999999999999999910e-1;
inline constexpr gp::Float64 kExpF64Q0 = 3.00198505138664455042e-6;
inline constexpr gp::Float64 kExpF64Q1 = 2.52448340349684104192e-3;
inline constexpr gp::Float64 kExpF64Q2 = 2.27265548208155028766e-1;
inline constexpr gp::Float64 kExpF64Q3 = 2.00000000000000000009e0;

inline constexpr gp::Float64 kLogF64DenormalScale = 18014398509481984.0;   // 2^54
inline constexpr gp::Float64 kLogF64SqrtHalf = 0.70710678118654752440;
inline constexpr gp::Float64 kLogF64Ln2Hi = 0.693359375;
inline constexpr gp::Float64 kLogF64Ln2Lo = -2.121944400546905827679e-4;
inline constexpr gp::Float64 kLogF64ExponentBias = 4503599627370496.0;   // 2^52
inline constexpr gp::Float64 kLogF64R0 = -7.89580278884799154124e-1;
inline constexpr gp::Float64 kLogF64R1 = 1.63866645699558079767e1;
inline constexpr gp::Float64 kLogF64R2 = -6.41409952958715622951e1;
inline constexpr gp::Float64 kLogF64S0 = -3.56722798256324312549e1;
inline constexpr gp::Float64 kLogF64S1 = 3.12093766372244180303e2;
inline constexpr gp::Float64 kLogF64S2 = -7.69691943550460008604e2;

#if GP_SSE2_INTRINSICS

[[nodiscard]] GP_FORCEINLINE
    __m128 GP_SIMD_CALL selectF32x4(const __m128 mask, const __m128 ifTrue, const __m128 ifFalse) noexcept
{
    #if GP_SSE4_INTRINSICS
    return _mm_blendv_ps(ifFalse, ifTrue, mask);
    #else
    return _mm_or_ps(_mm_and_ps(mask, ifTrue), _mm_andnot_ps(mask, ifFalse));
    #endif
}

[[nodiscard]] GP_FORCEINLINE __m128d GP_SIMD_CALL
    selectF64x2(const __m128d mask, const __m128d ifTrue, const __m128d ifFalse) noexcept
{
    #if GP_SSE4_INTRINSICS
    return _mm_blendv_pd(ifFalse, ifTrue, mask);
    #else
    return _mm_or_pd(_mm_and_pd(mask, ifTrue), _mm_andnot_pd(mask, ifFalse));
    #endif
}

#elif GP_WASM128_INTRINSICS

[[nodiscard]] GP_FORCEINLINE
    v128_t GP_SIMD_CALL selectF32x4(const v128_t mask, const v128_t ifTrue, const v128_t ifFalse) noexcept
{
    return wasm_v128_bitselect(ifTrue, ifFalse, mask);
}

[[nodiscard]] GP_FORCEINLINE v128_t GP_SIMD_CALL
    selectF64x2(const v128_t mask, const v128_t ifTrue, const v128_t ifFalse) noexcept
{
    return wasm_v128_bitselect(ifTrue, ifFalse, mask);
}

#elif GP_NEON_INTRINSICS

[[nodiscard]] GP_FORCEINLINE float32x4_t GP_SIMD_CALL
    selectF32x4(const uint32x4_t mask, const float32x4_t ifTrue, const float32x4_t ifFalse) noexcept
{
    return vbslq_f32(mask, ifTrue, ifFalse);
}

[[nodiscard]] GP_FORCEINLINE float32x4_t GP_SIMD_CALL
    mulAddF32x4(const float32x4_t a, const float32x4_t b, const float32x4_t c) noexcept
{
    #if GP_NEON64_INTRINSICS
    return vfmaq_f32(c, a, b);
    #else
    return vmlaq_f32(c, a, b);
    #endif
}

    #if GP_NEON64_INTRINSICS
[[nodiscard]] GP_FORCEINLINE float64x2_t GP_SIMD_CALL
    selectF64x2(const uint64x2_t mask, const float64x2_t ifTrue, const float64x2_t ifFalse) noexcept
{
    return vbslq_f64(mask, ifTrue, ifFalse);
}
    #endif

#endif

/// @brief Computes `e^input` for a scalar `Float32` using the Cephes polynomial approximation.
/// @param[in] input Exponent value.
/// @return Natural exponential `e^input`.
[[nodiscard]] inline gp::Float32 expF32(const gp::Float32 input) noexcept
{
    if (input != input)
    {
        return input;
    }

    gp::Float32 x = input < kExpF32MinInput ? kExpF32MinInput : input;
    x = x > kExpF32MaxInput ? kExpF32MaxInput : x;

    gp::Float32 biasedN = x * kExpF32Log2E;
    biasedN = biasedN + kExpF32RoundBias;
    const gp::Int32 nI = static_cast<gp::Int32>(bitCast<gp::UInt32>(biasedN)) - kExpF32RoundBiasBits;
    const gp::Float32 n = static_cast<gp::Float32>(nI);

    gp::Float32 t = n * kF32Ln2Hi;
    gp::Float32 r = x - t;
    t = n * kF32Ln2Lo;
    r = r - t;

    const gp::Float32 r2 = r * r;
    gp::Float32 result = r * kExpF32C0;
    result = result + kExpF32C1;
    result = result * r;
    result = result + kExpF32C2;
    result = result * r;
    result = result + kExpF32C3;
    result = result * r;
    result = result + kExpF32C4;
    result = result * r;
    result = result + kExpF32C5;
    result = result * r2;
    result = result + r;
    result = result + 1.0f;

    const gp::Int32 n0 = nI >> 1;
    const gp::Int32 n1 = nI - n0;
    const gp::Float32 pow2N0 = bitCast<gp::Float32>(static_cast<gp::UInt32>(n0 + 127) << 23u);
    const gp::Float32 pow2N1 = bitCast<gp::Float32>(static_cast<gp::UInt32>(n1 + 127) << 23u);
    result = result * pow2N0;
    result = result * pow2N1;
    return result;
}

/// @brief Computes `ln(input)` for a scalar `Float32` using the Cephes polynomial approximation.
/// @param[in] input Input value.
/// @return Natural logarithm (`-inf` for `0`, `NaN` for negative inputs).
[[nodiscard]] inline gp::Float32 logF32(const gp::Float32 input) noexcept
{
    if (input != input)
    {
        return input;
    }
    if (input < 0.0f)
    {
        return std::numeric_limits<gp::Float32>::quiet_NaN();
    }
    if (input == 0.0f)
    {
        return -std::numeric_limits<gp::Float32>::infinity();
    }
    if (input == std::numeric_limits<gp::Float32>::infinity())
    {
        return input;
    }

    const bool isDenormal = input < (std::numeric_limits<gp::Float32>::min)();
    const gp::Float32 x = isDenormal ? (input * kLogF32DenormalScale) : input;
    const gp::Float32 exponentOffset = isDenormal ? 23.0f : 0.0f;

    const gp::UInt32 xBits = bitCast<gp::UInt32>(x);
    gp::Float32 exponent = static_cast<gp::Float32>(static_cast<gp::Int32>(xBits >> 23u) - 126);
    exponent = exponent - exponentOffset;
    const gp::Float32 mantissa = bitCast<gp::Float32>((xBits & 0x007FFFFFu) | 0x3F000000u);

    gp::Float32 m = mantissa - 1.0f;
    if (mantissa < kLogF32SqrtHalf)
    {
        exponent = exponent - 1.0f;
        m = m + mantissa;
    }

    const gp::Float32 m2 = m * m;
    gp::Float32 result = m * kLogF32C0;
    result = result + kLogF32C1;
    result = result * m;
    result = result + kLogF32C2;
    result = result * m;
    result = result + kLogF32C3;
    result = result * m;
    result = result + kLogF32C4;
    result = result * m;
    result = result + kLogF32C5;
    result = result * m;
    result = result + kLogF32C6;
    result = result * m;
    result = result + kLogF32C7;
    result = result * m;
    result = result + kLogF32C8;
    result = result * m;
    result = result * m2;

    gp::Float32 t = exponent * kF32Ln2Lo;
    result = result + t;
    t = m2 * 0.5f;
    result = result - t;
    result = result + m;
    t = exponent * kF32Ln2Hi;
    result = result + t;
    return result;
}

/// @brief Computes `e^input` for a scalar `Float64` using the Cephes rational approximation.
/// @param[in] input Exponent value.
/// @return Natural exponential `e^input`.
[[nodiscard]] inline gp::Float64 expF64(const gp::Float64 input) noexcept
{
    if (input != input)
    {
        return input;
    }

    gp::Float64 x = input < kExpF64MinInput ? kExpF64MinInput : input;
    x = x > kExpF64MaxInput ? kExpF64MaxInput : x;

    gp::Float64 biasedN = x * kExpF64Log2E;
    biasedN = biasedN + kExpF64RoundBias;
    const gp::Int64 nI = static_cast<gp::Int64>(bitCast<gp::UInt64>(biasedN)) - kExpF64RoundBiasBits;
    const gp::Float64 n = static_cast<gp::Float64>(nI);

    gp::Float64 t = n * kExpF64Ln2Hi;
    gp::Float64 r = x - t;
    t = n * kExpF64Ln2Lo;
    r = r - t;

    const gp::Float64 r2 = r * r;
    gp::Float64 p = r2 * kExpF64P0;
    p = p + kExpF64P1;
    p = p * r2;
    p = p + kExpF64P2;
    p = p * r;

    gp::Float64 q = r2 * kExpF64Q0;
    q = q + kExpF64Q1;
    q = q * r2;
    q = q + kExpF64Q2;
    q = q * r2;
    q = q + kExpF64Q3;
    q = q - p;

    gp::Float64 result = p / q;
    result = result * 2.0;
    result = result + 1.0;

    const gp::Int64 n0 = nI >> 1;
    const gp::Int64 n1 = nI - n0;
    const gp::Float64 pow2N0 = bitCast<gp::Float64>(static_cast<gp::UInt64>(n0 + 1023) << 52u);
    const gp::Float64 pow2N1 = bitCast<gp::Float64>(static_cast<gp::UInt64>(n1 + 1023) << 52u);
    result = result * pow2N0;
    result = result * pow2N1;
    return result;
}

/// @brief Computes `ln(input)` for a scalar `Float64` using the Cephes rational approximation.
/// @param[in] input Input value.
/// @return Natural logarithm (`-inf` for `0`, `NaN` for negative inputs).
[[nodiscard]] inline gp::Float64 logF64(const gp::Float64 input) noexcept
{
    if (input != input)
    {
        return input;
    }
    if (input < 0.0)
    {
        return std::numeric_limits<gp::Float64>::quiet_NaN();
    }
    if (input == 0.0)
    {
        return -std::numeric_limits<gp::Float64>::infinity();
    }
    if (input == std::numeric_limits<gp::Float64>::infinity())
    {
        return input;
    }

    const bool isDenormal = input < (std::numeric_limits<gp::Float64>::min)();
    const gp::Float64 x = isDenormal ? (input * kLogF64DenormalScale) : input;
    const gp::Float64 exponentOffset = isDenormal ? 54.0 : 0.0;

    const gp::UInt64 xBits = bitCast<gp::UInt64>(x);
    gp::Float64 exponent = bitCast<gp::Float64>((xBits >> 52u) | 0x4330000000000000ull);
    exponent = exponent - kLogF64ExponentBias;
    exponent = exponent - 1022.0;
    exponent = exponent - exponentOffset;
    const gp::Float64 mantissa = bitCast<gp::Float64>((xBits & 0x000FFFFFFFFFFFFFull) | 0x3FE0000000000000ull);

    gp::Float64 z = 0.0;
    gp::Float64 y = 0.0;
    if (mantissa < kLogF64SqrtHalf)
    {
        exponent = exponent - 1.0;
        z = mantissa - 0.5;
        y = z * 0.5;
        y = y + 0.5;
    }
    else
    {
        z = mantissa - 0.5;
        z = z - 0.5;
        y = mantissa * 0.5;
        y = y + 0.5;
    }

    const gp::Float64 s = z / y;
    const gp::Float64 s2 = s * s;
    gp::Float64 r = s2 * kLogF64R0;
    r = r + kLogF64R1;
    r = r * s2;
    r = r + kLogF64R2;

    gp::Float64 q = s2 + kLogF64S0;
    q = q * s2;
    q = q + kLogF64S1;
    q = q * s2;
    q = q + kLogF64S2;

    gp::Float64 result = s2 * r;
    result = result / q;
    result = result * s;

    gp::Float64 t = exponent * kLogF64Ln2Lo;
    result = result + t;
    result = result + s;
    t = exponent * kLogF64Ln2Hi;
    result = result + t;
    return result;
}

#if GP_SSE2_INTRINSICS

/// @brief Computes `e^input` for each lane of a 4x32-bit SSE2 register.
[[nodiscard]] inline __m128 GP_SIMD_CALL expF32x4(const __m128 input) noexcept
{
    const __m128 x = _mm_min_ps(_mm_max_ps(input, _mm_set_ps1(kExpF32MinInput)), _mm_set_ps1(kExpF32MaxInput));

    const __m128 roundBias = _mm_set_ps1(kExpF32RoundBias);
    const __m128 biasedN = _mm_add_ps(_mm_mul_ps(x, _mm_set_ps1(kExpF32Log2E)), roundBias);
    const __m128 n = _mm_sub_ps(biasedN, roundBias);
    const __m128i nI = _mm_sub_epi32(_mm_castps_si128(biasedN), _mm_set1_epi32(kExpF32RoundBiasBits));

    __m128 r = _mm_sub_ps(x, _mm_mul_ps(n, _mm_set_ps1(kF32Ln2Hi)));
    r = _mm_sub_ps(r, _mm_mul_ps(n, _mm_set_ps1(kF32Ln2Lo)));

    const __m128 r2 = _mm_mul_ps(r, r);
    __m128 result = _mm_add_ps(_mm_mul_ps(r, _mm_set_ps1(kExpF32C0)), _mm_set_ps1(kExpF32C1));
    result = _mm_add_ps(_mm_mul_ps(result, r), _mm_set_ps1(kExpF32C2));
    result = _mm_add_ps(_mm_mul_ps(result, r), _mm_set_ps1(kExpF32C3));
    result = _mm_add_ps(_mm_mul_ps(result, r), _mm_set_ps1(kExpF32C4));
    result = _mm_add_ps(_mm_mul_ps(result, r), _mm_set_ps1(kExpF32C5));
    result = _mm_add_ps(_mm_add_ps(_mm_mul_ps(result, r2), r), _mm_set_ps1(1.0f));

    const __m128i n0 = _mm_srai_epi32(nI, 1);
    const __m128i n1 = _mm_sub_epi32(nI, n0);
    const __m128i exponentBias = _mm_set1_epi32(127);
    const __m128 pow2N0 = _mm_castsi128_ps(_mm_slli_epi32(_mm_add_epi32(n0, exponentBias), 23));
    const __m128 pow2N1 = _mm_castsi128_ps(_mm_slli_epi32(_mm_add_epi32(n1, exponentBias), 23));
    result = _mm_mul_ps(_mm_mul_ps(result, pow2N0), pow2N1);

    return selectF32x4(_mm_cmpunord_ps(input, input), input, result);
}

/// @brief Computes `ln(input)` for each lane of a 4x32-bit SSE2 register.
[[nodiscard]] inline __m128 GP_SIMD_CALL logF32x4(const __m128 input) noexcept
{
    const __m128 isDenormal = _mm_cmplt_ps(input, _mm_set_ps1((std::numeric_limits<gp::Float32>::min)()));
    const __m128 x = selectF32x4(isDenormal, _mm_mul_ps(input, _mm_set_ps1(kLogF32DenormalScale)), input);
    const __m128 exponentOffset = _mm_and_ps(isDenormal, _mm_set_ps1(23.0f));

    const __m128i xI = _mm_castps_si128(x);
    __m128 exponent = _mm_cvtepi32_ps(_mm_sub_epi32(_mm_srli_epi32(xI, 23), _mm_set1_epi32(126)));
    exponent = _mm_sub_ps(exponent, exponentOffset);
    const __m128 mantissa =
        _mm_castsi128_ps(_mm_or_si128(_mm_and_si128(xI, _mm_set1_epi32(0x007FFFFF)), _mm_set1_epi32(0x3F000000)));

    const __m128 isMantissaSmall = _mm_cmplt_ps(mantissa, _mm_set_ps1(kLogF32SqrtHalf));
    exponent = _mm_sub_ps(exponent, _mm_and_ps(isMantissaSmall, _mm_set_ps1(1.0f)));
    const __m128 m = _mm_add_ps(_mm_sub_ps(mantissa, _mm_set_ps1(1.0f)), _mm_and_ps(isMantissaSmall, mantissa));

    const __m128 m2 = _mm_mul_ps(m, m);
    __m128 result = _mm_add_ps(_mm_mul_ps(m, _mm_set_ps1(kLogF32C0)), _mm_set_ps1(kLogF32C1));
    result = _mm_add_ps(_mm_mul_ps(result, m), _mm_set_ps1(kLogF32C2));
    result = _mm_add_ps(_mm_mul_ps(result, m), _mm_set_ps1(kLogF32C3));
    result = _mm_add_ps(_mm_mul_ps(result, m), _mm_set_ps1(kLogF32C4));
    result = _mm_add_ps(_mm_mul_ps(result, m), _mm_set_ps1(kLogF32C5));
    result = _mm_add_ps(_mm_mul_ps(result, m), _mm_set_ps1(kLogF32C6));
    result = _mm_add_ps(_mm_mul_ps(result, m), _mm_set_ps1(kLogF32C7));
    result = _mm_add_ps(_mm_mul_ps(result, m), _mm_set_ps1(kLogF32C8));
    result = _mm_mul_ps(_mm_mul_ps(result, m), m2);

    result = _mm_add_ps(result, _mm_mul_ps(exponent, _mm_set_ps1(kF32Ln2Lo)));
    result = _mm_sub_ps(result, _mm_mul_ps(m2, _mm_set_ps1(0.5f)));
    result = _mm_add_ps(result, m);
    result = _mm_add_ps(result, _mm_mul_ps(exponent, _mm_set_ps1(kF32Ln2Hi)));

    const __m128 infinity = _mm_set_ps1(std::numeric_limits<gp::Float32>::infinity());
    const __m128 zero = _mm_setzero_ps();
    result = selectF32x4(_mm_cmpeq_ps(input, infinity), infinity, result);
    result = selectF32x4(_mm_cmpeq_ps(input, zero), _mm_set_ps1(-std::numeric_limits<gp::Float32>::infinity()), result);
    result = selectF32x4(_mm_cmplt_ps(input, zero), _mm_set_ps1(std::numeric_limits<gp::Float32>::quiet_NaN()), result);
    return selectF32x4(_mm_cmpunord_ps(input, input), input, result);
}

/// @brief Computes `e^input` for each lane of a 2x64-bit SSE2 register.
[[nodiscard]] inline __m128d GP_SIMD_CALL expF64x2(const __m128d input) noexcept
{
    const __m128d x = _mm_min_pd(_mm_max_pd(input, _mm_set1_pd(kExpF64MinInput)), _mm_set1_pd(kExpF64MaxInput));

    const __m128d roundBias = _mm_set1_pd(kExpF64RoundBias);
    const __m128d biasedN = _mm_add_pd(_mm_mul_pd(x, _mm_set1_pd(kExpF64Log2E)), roundBias);
    const __m128d n = _mm_sub_pd(biasedN, roundBias);
    const __m128i nI = _mm_sub_epi64(_mm_castpd_si128(biasedN), _mm_castpd_si128(roundBias));

    __m128d r = _mm_sub_pd(x, _mm_mul_pd(n, _mm_set1_pd(kExpF64Ln2Hi)));
    r = _mm_sub_pd(r, _mm_mul_pd(n, _mm_set1_pd(kExpF64Ln2Lo)));

    const __m128d r2 = _mm_mul_pd(r, r);
    __m128d p = _mm_add_pd(_mm_mul_pd(r2, _mm_set1_pd(kExpF64P0)), _mm_set1_pd(kExpF64P1));
    p = _mm_add_pd(_mm_mul_pd(p, r2), _mm_set1_pd(kExpF64P2));
    p = _mm_mul_pd(p, r);

    __m128d q = _mm_add_pd(_mm_mul_pd(r2, _mm_set1_pd(kExpF64Q0)), _mm_set1_pd(kExpF64Q1));
    q = _mm_add_pd(_mm_mul_pd(q, r2), _mm_set1_pd(kExpF64Q2));
    q = _mm_add_pd(_mm_mul_pd(q, r2), _mm_set1_pd(kExpF64Q3));
    q = _mm_sub_pd(q, p);

    __m128d result = _mm_div_pd(p, q);
    result = _mm_add_pd(_mm_mul_pd(result, _mm_set1_pd(2.0)), _mm_set1_pd(1.0));

    const __m128i n0 = _mm_srai_epi32(nI, 1);
    const __m128i n1 = _mm_sub_epi64(nI, n0);
    const __m128i exponentBias = _mm_set_epi32(0, 1023, 0, 1023);
    const __m128d pow2N0 = _mm_castsi128_pd(_mm_slli_epi64(_mm_add_epi64(n0, exponentBias), 52));
    const __m128d pow2N1 = _mm_castsi128_pd(_mm_slli_epi64(_mm_add_epi64(n1, exponentBias), 52));
    result = _mm_mul_pd(_mm_mul_pd(result, pow2N0), pow2N1);

    return selectF64x2(_mm_cmpunord_pd(input, input), input, result);
}

/// @brief Computes `ln(input)` for each lane of a 2x64-bit SSE2 register.
[[nodiscard]] inline __m128d GP_SIMD_CALL logF64x2(const __m128d input) noexcept
{
    const __m128d isDenormal = _mm_cmplt_pd(input, _mm_set1_pd((std::numeric_limits<gp::Float64>::min)()));
    const __m128d x = selectF64x2(isDenormal, _mm_mul_pd(input, _mm_set1_pd(kLogF64DenormalScale)), input);
    const __m128d exponentOffset = _mm_and_pd(isDenormal, _mm_set1_pd(54.0));

    const __m128i xI = _mm_castpd_si128(x);
    const __m128i exponentBits = _mm_or_si128(_mm_srli_epi64(xI, 52), _mm_set_epi32(0x43300000, 0, 0x43300000, 0));
    __m128d exponent = _mm_sub_pd(_mm_castsi128_pd(exponentBits), _mm_set1_pd(kLogF64ExponentBias));
    exponent = _mm_sub_pd(exponent, _mm_set1_pd(1022.0));
    exponent = _mm_sub_pd(exponent, exponentOffset);
    const __m128i mantissaMask = _mm_set_epi32(0x000FFFFF, -1, 0x000FFFFF, -1);
    const __m128i mantissaExponent = _mm_set_epi32(0x3FE00000, 0, 0x3FE00000, 0);
    const __m128d mantissa = _mm_castsi128_pd(_mm_or_si128(_mm_and_si128(xI, mantissaMask), mantissaExponent));

    const __m128d half = _mm_set1_pd(0.5);
    const __m128d isMantissaSmall = _mm_cmplt_pd(mantissa, _mm_set1_pd(kLogF64SqrtHalf));
    exponent = _mm_sub_pd(exponent, _mm_and_pd(isMantissaSmall, _mm_set1_pd(1.0)));
    const __m128d zSmall = _mm_sub_pd(mantissa, half);
    const __m128d ySmall = _mm_add_pd(_mm_mul_pd(zSmall, half), half);
    const __m128d zLarge = _mm_sub_pd(_mm_sub_pd(mantissa, half), half);
    const __m128d yLarge = _mm_add_pd(_mm_mul_pd(mantissa, half), half);
    const __m128d z = selectF64x2(isMantissaSmall, zSmall, zLarge);
    const __m128d y = selectF64x2(isMantissaSmall, ySmall, yLarge);

    const __m128d s = _mm_div_pd(z, y);
    const __m128d s2 = _mm_mul_pd(s, s);
    __m128d r = _mm_add_pd(_mm_mul_pd(s2, _mm_set1_pd(kLogF64R0)), _mm_set1_pd(kLogF64R1));
    r = _mm_add_pd(_mm_mul_pd(r, s2), _mm_set1_pd(kLogF64R2));
    __m128d q = _mm_add_pd(s2, _mm_set1_pd(kLogF64S0));
    q = _mm_add_pd(_mm_mul_pd(q, s2), _mm_set1_pd(kLogF64S1));
    q = _mm_add_pd(_mm_mul_pd(q, s2), _mm_set1_pd(kLogF64S2));
    __m128d result = _mm_mul_pd(_mm_div_pd(_mm_mul_pd(s2, r), q), s);

    result = _mm_add_pd(result, _mm_mul_pd(exponent, _mm_set1_pd(kLogF64Ln2Lo)));
    result = _mm_add_pd(result, s);
    result = _mm_add_pd(result, _mm_mul_pd(exponent, _mm_set1_pd(kLogF64Ln2Hi)));

    const __m128d infinity = _mm_set1_pd(std::numeric_limits<gp::Float64>::infinity());
    const __m128d zero = _mm_setzero_pd();
    result = selectF64x2(_mm_cmpeq_pd(input, infinity), infinity, result);
    result = selectF64x2(_mm_cmpeq_pd(input, zero), _mm_set1_pd(-std::numeric_limits<gp::Float64>::infinity()), result);
    result = selectF64x2(_mm_cmplt_pd(input, zero), _mm_set1_pd(std::numeric_limits<gp::Float64>::quiet_NaN()), result);
    return selectF64x2(_mm_cmpunord_pd(input, input), input, result);
}

#elif GP_WASM128_INTRINSICS

[[nodiscard]] inline v128_t GP_SIMD_CALL expF32x4(const v128_t input) noexcept
{
    const v128_t x =
        wasm_f32x4_pmin(wasm_f32x4_pmax(input, wasm_f32x4_splat(kExpF32MinInput)), wasm_f32x4_splat(kExpF32MaxInput));

    const v128_t roundBias = wasm_f32x4_splat(kExpF32RoundBias);
    const v128_t biasedN = wasm_f32x4_add(wasm_f32x4_mul(x, wasm_f32x4_splat(kExpF32Log2E)), roundBias);
    const v128_t n = wasm_f32x4_sub(biasedN, roundBias);
    const v128_t nI = wasm_i32x4_sub(biasedN, wasm_i32x4_splat(kExpF32RoundBiasBits));

    v128_t r = wasm_f32x4_sub(x, wasm_f32x4_mul(n, wasm_f32x4_splat(kF32Ln2Hi)));
    r = wasm_f32x4_sub(r, wasm_f32x4_mul(n, wasm_f32x4_splat(kF32Ln2Lo)));

    const v128_t r2 = wasm_f32x4_mul(r, r);
    v128_t result = wasm_f32x4_add(wasm_f32x4_mul(r, wasm_f32x4_splat(kExpF32C0)), wasm_f32x4_splat(kExpF32C1));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, r), wasm_f32x4_splat(kExpF32C2));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, r), wasm_f32x4_splat(kExpF32C3));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, r), wasm_f32x4_splat(kExpF32C4));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, r), wasm_f32x4_splat(kExpF32C5));
    result = wasm_f32x4_add(wasm_f32x4_add(wasm_f32x4_mul(result, r2), r), wasm_f32x4_splat(1.0f));

    const v128_t n0 = wasm_i32x4_shr(nI, 1);
    const v128_t n1 = wasm_i32x4_sub(nI, n0);
    const v128_t exponentBias = wasm_i32x4_splat(127);
    const v128_t pow2N0 = wasm_i32x4_shl(wasm_i32x4_add(n0, exponentBias), 23);
    const v128_t pow2N1 = wasm_i32x4_shl(wasm_i32x4_add(n1, exponentBias), 23);
    result = wasm_f32x4_mul(wasm_f32x4_mul(result, pow2N0), pow2N1);

    return selectF32x4(wasm_f32x4_ne(input, input), input, result);
}

[[nodiscard]] inline v128_t GP_SIMD_CALL logF32x4(const v128_t input) noexcept
{
    const v128_t isDenormal = wasm_f32x4_lt(input, wasm_f32x4_splat((std::numeric_limits<gp::Float32>::min)()));
    const v128_t x = selectF32x4(isDenormal, wasm_f32x4_mul(input, wasm_f32x4_splat(kLogF32DenormalScale)), input);
    const v128_t exponentOffset = wasm_v128_and(isDenormal, wasm_f32x4_splat(23.0f));

    v128_t exponent = wasm_f32x4_convert_i32x4(wasm_i32x4_sub(wasm_u32x4_shr(x, 23), wasm_i32x4_splat(126)));
    exponent = wasm_f32x4_sub(exponent, exponentOffset);
    const v128_t mantissa = wasm_v128_or(wasm_v128_and(x, wasm_i32x4_splat(0x007FFFFF)), wasm_i32x4_splat(0x3F000000));

    const v128_t isMantissaSmall = wasm_f32x4_lt(mantissa, wasm_f32x4_splat(kLogF32SqrtHalf));
    exponent = wasm_f32x4_sub(exponent, wasm_v128_and(isMantissaSmall, wasm_f32x4_splat(1.0f)));
    const v128_t m =
        wasm_f32x4_add(wasm_f32x4_sub(mantissa, wasm_f32x4_splat(1.0f)), wasm_v128_and(isMantissaSmall, mantissa));

    const v128_t m2 = wasm_f32x4_mul(m, m);
    v128_t result = wasm_f32x4_add(wasm_f32x4_mul(m, wasm_f32x4_splat(kLogF32C0)), wasm_f32x4_splat(kLogF32C1));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, m), wasm_f32x4_splat(kLogF32C2));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, m), wasm_f32x4_splat(kLogF32C3));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, m), wasm_f32x4_splat(kLogF32C4));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, m), wasm_f32x4_splat(kLogF32C5));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, m), wasm_f32x4_splat(kLogF32C6));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, m), wasm_f32x4_splat(kLogF32C7));
    result = wasm_f32x4_add(wasm_f32x4_mul(result, m), wasm_f32x4_splat(kLogF32C8));
    result = wasm_f32x4_mul(wasm_f32x4_mul(result, m), m2);

    result = wasm_f32x4_add(result, wasm_f32x4_mul(exponent, wasm_f32x4_splat(kF32Ln2Lo)));
    result = wasm_f32x4_sub(result, wasm_f32x4_mul(m2, wasm_f32x4_splat(0.5f)));
    result = wasm_f32x4_add(result, m);
    result = wasm_f32x4_add(result, wasm_f32x4_mul(exponent, wasm_f32x4_splat(kF32Ln2Hi)));

    const v128_t infinity = wasm_f32x4_splat(std::numeric_limits<gp::Float32>::infinity());
    const v128_t zero = wasm_f32x4_splat(0.0f);
    result = selectF32x4(wasm_f32x4_eq(input, infinity), infinity, result);
    result = selectF32x4(
        wasm_f32x4_eq(input, zero), wasm_f32x4_splat(-std::numeric_limits<gp::Float32>::infinity()), result
    );
    result = selectF32x4(
        wasm_f32x4_lt(input, zero), wasm_f32x4_splat(std::numeric_limits<gp::Float32>::quiet_NaN()), result
    );
    return selectF32x4(wasm_f32x4_ne(input, input), input, result);
}

[[nodiscard]] inline v128_t GP_SIMD_CALL expF64x2(const v128_t input) noexcept
{
    const v128_t x =
        wasm_f64x2_pmin(wasm_f64x2_pmax(input, wasm_f64x2_splat(kExpF64MinInput)), wasm_f64x2_splat(kExpF64MaxInput));

    const v128_t roundBias = wasm_f64x2_splat(kExpF64RoundBias);
    const v128_t biasedN = wasm_f64x2_add(wasm_f64x2_mul(x, wasm_f64x2_splat(kExpF64Log2E)), roundBias);
    const v128_t n = wasm_f64x2_sub(biasedN, roundBias);
    const v128_t nI = wasm_i64x2_sub(biasedN, wasm_i64x2_splat(kExpF64RoundBiasBits));

    v128_t r = wasm_f64x2_sub(x, wasm_f64x2_mul(n, wasm_f64x2_splat(kExpF64Ln2Hi)));
    r = wasm_f64x2_sub(r, wasm_f64x2_mul(n, wasm_f64x2_splat(kExpF64Ln2Lo)));

    const v128_t r2 = wasm_f64x2_mul(r, r);
    v128_t p = wasm_f64x2_add(wasm_f64x2_mul(r2, wasm_f64x2_splat(kExpF64P0)), wasm_f64x2_splat(kExpF64P1));
    p = wasm_f64x2_add(wasm_f64x2_mul(p, r2), wasm_f64x2_splat(kExpF64P2));
    p = wasm_f64x2_mul(p, r);

    v128_t q = wasm_f64x2_add(wasm_f64x2_mul(r2, wasm_f64x2_splat(kExpF64Q0)), wasm_f64x2_splat(kExpF64Q1));
    q = wasm_f64x2_add(wasm_f64x2_mul(q, r2), wasm_f64x2_splat(kExpF64Q2));
    q = wasm_f64x2_add(wasm_f64x2_mul(q, r2), wasm_f64x2_splat(kExpF64Q3));
    q = wasm_f64x2_sub(q, p);

    v128_t result = wasm_f64x2_div(p, q);
    result = wasm_f64x2_add(wasm_f64x2_mul(result, wasm_f64x2_splat(2.0)), wasm_f64x2_splat(1.0));

    const v128_t n0 = wasm_i64x2_shr(nI, 1);
    const v128_t n1 = wasm_i64x2_sub(nI, n0);
    const v128_t exponentBias = wasm_i64x2_splat(1023);
    const v128_t pow2N0 = wasm_i64x2_shl(wasm_i64x2_add(n0, exponentBias), 52);
    const v128_t pow2N1 = wasm_i64x2_shl(wasm_i64x2_add(n1, exponentBias), 52);
    result = wasm_f64x2_mul(wasm_f64x2_mul(result, pow2N0), pow2N1);

    return selectF64x2(wasm_f64x2_ne(input, input), input, result);
}

[[nodiscard]] inline v128_t GP_SIMD_CALL logF64x2(const v128_t input) noexcept
{
    const v128_t isDenormal = wasm_f64x2_lt(input, wasm_f64x2_splat((std::numeric_limits<gp::Float64>::min)()));
    const v128_t x = selectF64x2(isDenormal, wasm_f64x2_mul(input, wasm_f64x2_splat(kLogF64DenormalScale)), input);
    const v128_t exponentOffset = wasm_v128_and(isDenormal, wasm_f64x2_splat(54.0));

    const v128_t exponentBits = wasm_v128_or(wasm_u64x2_shr(x, 52), wasm_i64x2_splat(0x4330000000000000ll));
    v128_t exponent = wasm_f64x2_sub(exponentBits, wasm_f64x2_splat(kLogF64ExponentBias));
    exponent = wasm_f64x2_sub(exponent, wasm_f64x2_splat(1022.0));
    exponent = wasm_f64x2_sub(exponent, exponentOffset);
    const v128_t mantissa =
        wasm_v128_or(wasm_v128_and(x, wasm_i64x2_splat(0x000FFFFFFFFFFFFFll)), wasm_i64x2_splat(0x3FE0000000000000ll));

    const v128_t half = wasm_f64x2_splat(0.5);
    const v128_t isMantissaSmall = wasm_f64x2_lt(mantissa, wasm_f64x2_splat(kLogF64SqrtHalf));
    exponent = wasm_f64x2_sub(exponent, wasm_v128_and(isMantissaSmall, wasm_f64x2_splat(1.0)));
    const v128_t zSmall = wasm_f64x2_sub(mantissa, half);
    const v128_t ySmall = wasm_f64x2_add(wasm_f64x2_mul(zSmall, half), half);
    const v128_t zLarge = wasm_f64x2_sub(wasm_f64x2_sub(mantissa, half), half);
    const v128_t yLarge = wasm_f64x2_add(wasm_f64x2_mul(mantissa, half), half);
    const v128_t z = selectF64x2(isMantissaSmall, zSmall, zLarge);
    const v128_t y = selectF64x2(isMantissaSmall, ySmall, yLarge);

    const v128_t s = wasm_f64x2_div(z, y);
    const v128_t s2 = wasm_f64x2_mul(s, s);
    v128_t r = wasm_f64x2_add(wasm_f64x2_mul(s2, wasm_f64x2_splat(kLogF64R0)), wasm_f64x2_splat(kLogF64R1));
    r = wasm_f64x2_add(wasm_f64x2_mul(r, s2), wasm_f64x2_splat(kLogF64R2));
    v128_t q = wasm_f64x2_add(s2, wasm_f64x2_splat(kLogF64S0));
    q = wasm_f64x2_add(wasm_f64x2_mul(q, s2), wasm_f64x2_splat(kLogF64S1));
    q = wasm_f64x2_add(wasm_f64x2_mul(q, s2), wasm_f64x2_splat(kLogF64S2));
    v128_t result = wasm_f64x2_mul(wasm_f64x2_div(wasm_f64x2_mul(s2, r), q), s);

    result = wasm_f64x2_add(result, wasm_f64x2_mul(exponent, wasm_f64x2_splat(kLogF64Ln2Lo)));
    result = wasm_f64x2_add(result, s);
    result = wasm_f64x2_add(result, wasm_f64x2_mul(exponent, wasm_f64x2_splat(kLogF64Ln2Hi)));

    const v128_t infinity = wasm_f64x2_splat(std::numeric_limits<gp::Float64>::infinity());
    const v128_t zero = wasm_f64x2_splat(0.0);
    result = selectF64x2(wasm_f64x2_eq(input, infinity), infinity, result);
    result = selectF64x2(
        wasm_f64x2_eq(input, zero), wasm_f64x2_splat(-std::numeric_limits<gp::Float64>::infinity()), result
    );
    result = selectF64x2(
        wasm_f64x2_lt(input, zero), wasm_f64x2_splat(std::numeric_limits<gp::Float64>::quiet_NaN()), result
    );
    return selectF64x2(wasm_f64x2_ne(input, input), input, result);
}

#elif GP_NEON_INTRINSICS

[[nodiscard]] inline float32x4_t GP_SIMD_CALL expF32x4(const float32x4_t input) noexcept
{
    const float32x4_t x = vminq_f32(vmaxq_f32(input, vdupq_n_f32(kExpF32MinInput)), vdupq_n_f32(kExpF32MaxInput));

    const float32x4_t roundBias = vdupq_n_f32(kExpF32RoundBias);
    const float32x4_t biasedN = vaddq_f32(vmulq_n_f32(x, kExpF32Log2E), roundBias);
    const float32x4_t n = vsubq_f32(biasedN, roundBias);
    const int32x4_t nI = vsubq_s32(vreinterpretq_s32_f32(biasedN), vdupq_n_s32(kExpF32RoundBiasBits));

    float32x4_t r = vsubq_f32(x, vmulq_n_f32(n, kF32Ln2Hi));
    r = vsubq_f32(r, vmulq_n_f32(n, kF32Ln2Lo));

    const float32x4_t r2 = vmulq_f32(r, r);
    float32x4_t result = mulAddF32x4(r, vdupq_n_f32(kExpF32C0), vdupq_n_f32(kExpF32C1));
    result = mulAddF32x4(result, r, vdupq_n_f32(kExpF32C2));
    result = mulAddF32x4(result, r, vdupq_n_f32(kExpF32C3));
    result = mulAddF32x4(result, r, vdupq_n_f32(kExpF32C4));
    result = mulAddF32x4(result, r, vdupq_n_f32(kExpF32C5));
    result = vaddq_f32(mulAddF32x4(result, r2, r), vdupq_n_f32(1.0f));

    const int32x4_t n0 = vshrq_n_s32(nI, 1);
    const int32x4_t n1 = vsubq_s32(nI, n0);
    const int32x4_t exponentBias = vdupq_n_s32(127);
    const float32x4_t pow2N0 = vreinterpretq_f32_s32(vshlq_n_s32(vaddq_s32(n0, exponentBias), 23));
    const float32x4_t pow2N1 = vreinterpretq_f32_s32(vshlq_n_s32(vaddq_s32(n1, exponentBias), 23));
    result = vmulq_f32(vmulq_f32(result, pow2N0), pow2N1);

    return vbslq_f32(vceqq_f32(input, input), result, input);
}

[[nodiscard]] inline float32x4_t GP_SIMD_CALL logF32x4(const float32x4_t input) noexcept
{
    const uint32x4_t isDenormal = vcltq_f32(input, vdupq_n_f32((std::numeric_limits<gp::Float32>::min)()));
    const float32x4_t x = vbslq_f32(isDenormal, vmulq_n_f32(input, kLogF32DenormalScale), input);
    const float32x4_t exponentOffset =
        vreinterpretq_f32_u32(vandq_u32(isDenormal, vreinterpretq_u32_f32(vdupq_n_f32(23.0f))));

    const uint32x4_t xU = vreinterpretq_u32_f32(x);
    float32x4_t exponent = vcvtq_f32_s32(vsubq_s32(vreinterpretq_s32_u32(vshrq_n_u32(xU, 23)), vdupq_n_s32(126)));
    exponent = vsubq_f32(exponent, exponentOffset);
    const float32x4_t mantissa =
        vreinterpretq_f32_u32(vorrq_u32(vandq_u32(xU, vdupq_n_u32(0x007FFFFFu)), vdupq_n_u32(0x3F000000u)));

    const uint32x4_t isMantissaSmall = vcltq_f32(mantissa, vdupq_n_f32(kLogF32SqrtHalf));
    exponent = vsubq_f32(
        exponent, vreinterpretq_f32_u32(vandq_u32(isMantissaSmall, vreinterpretq_u32_f32(vdupq_n_f32(1.0f))))
    );
    const float32x4_t m = vaddq_f32(
        vsubq_f32(mantissa, vdupq_n_f32(1.0f)),
        vreinterpretq_f32_u32(vandq_u32(isMantissaSmall, vreinterpretq_u32_f32(mantissa)))
    );

    const float32x4_t m2 = vmulq_f32(m, m);
    float32x4_t result = mulAddF32x4(m, vdupq_n_f32(kLogF32C0), vdupq_n_f32(kLogF32C1));
    result = mulAddF32x4(result, m, vdupq_n_f32(kLogF32C2));
    result = mulAddF32x4(result, m, vdupq_n_f32(kLogF32C3));
    result = mulAddF32x4(result, m, vdupq_n_f32(kLogF32C4));
    result = mulAddF32x4(result, m, vdupq_n_f32(kLogF32C5));
    result = mulAddF32x4(result, m, vdupq_n_f32(kLogF32C6));
    result = mulAddF32x4(result, m, vdupq_n_f32(kLogF32C7));
    result = mulAddF32x4(result, m, vdupq_n_f32(kLogF32C8));
    result = vmulq_f32(vmulq_f32(result, m), m2);

    result = mulAddF32x4(exponent, vdupq_n_f32(kF32Ln2Lo), result);
    result = mulAddF32x4(m2, vdupq_n_f32(-0.5f), result);
    result = vaddq_f32(result, m);
    result = mulAddF32x4(exponent, vdupq_n_f32(kF32Ln2Hi), result);

    const float32x4_t infinity = vdupq_n_f32(std::numeric_limits<gp::Float32>::infinity());
    const float32x4_t zero = vdupq_n_f32(0.0f);
    result = vbslq_f32(vceqq_f32(input, infinity), infinity, result);
    result = vbslq_f32(vceqq_f32(input, zero), vdupq_n_f32(-std::numeric_limits<gp::Float32>::infinity()), result);
    result = vbslq_f32(vcltq_f32(input, zero), vdupq_n_f32(std::numeric_limits<gp::Float32>::quiet_NaN()), result);
    return vbslq_f32(vceqq_f32(input, input), result, input);
}

    #if GP_NEON64_INTRINSICS

[[nodiscard]] inline float64x2_t GP_SIMD_CALL expF64x2(const float64x2_t input) noexcept
{
    const float64x2_t x = vminq_f64(vmaxq_f64(input, vdupq_n_f64(kExpF64MinInput)), vdupq_n_f64(kExpF64MaxInput));

    const float64x2_t roundBias = vdupq_n_f64(kExpF64RoundBias);
    const float64x2_t biasedN = vaddq_f64(vmulq_n_f64(x, kExpF64Log2E), roundBias);
    const float64x2_t n = vsubq_f64(biasedN, roundBias);
    const int64x2_t nI = vsubq_s64(vreinterpretq_s64_f64(biasedN), vdupq_n_s64(kExpF64RoundBiasBits));

    float64x2_t r = vsubq_f64(x, vmulq_n_f64(n, kExpF64Ln2Hi));
    r = vsubq_f64(r, vmulq_n_f64(n, kExpF64Ln2Lo));

    const float64x2_t r2 = vmulq_f64(r, r);
    float64x2_t p = vfmaq_f64(vdupq_n_f64(kExpF64P1), r2, vdupq_n_f64(kExpF64P0));
    p = vfmaq_f64(vdupq_n_f64(kExpF64P2), p, r2);
    p = vmulq_f64(p, r);

    float64x2_t q = vfmaq_f64(vdupq_n_f64(kExpF64Q1), r2, vdupq_n_f64(kExpF64Q0));
    q = vfmaq_f64(vdupq_n_f64(kExpF64Q2), q, r2);
    q = vfmaq_f64(vdupq_n_f64(kExpF64Q3), q, r2);
    q = vsubq_f64(q, p);

    float64x2_t result = vdivq_f64(p, q);
    result = vfmaq_f64(vdupq_n_f64(1.0), result, vdupq_n_f64(2.0));

    const int64x2_t n0 = vshrq_n_s64(nI, 1);
    const int64x2_t n1 = vsubq_s64(nI, n0);
    const int64x2_t exponentBias = vdupq_n_s64(1023);
    const float64x2_t pow2N0 = vreinterpretq_f64_s64(vshlq_n_s64(vaddq_s64(n0, exponentBias), 52));
    const float64x2_t pow2N1 = vreinterpretq_f64_s64(vshlq_n_s64(vaddq_s64(n1, exponentBias), 52));
    result = vmulq_f64(vmulq_f64(result, pow2N0), pow2N1);

    return selectF64x2(vceqq_f64(input, input), result, input);
}

[[nodiscard]] inline float64x2_t GP_SIMD_CALL logF64x2(const float64x2_t input) noexcept
{
    const uint64x2_t isDenormal = vcltq_f64(input, vdupq_n_f64((std::numeric_limits<gp::Float64>::min)()));
    const float64x2_t x = selectF64x2(isDenormal, vmulq_n_f64(input, kLogF64DenormalScale), input);
    const float64x2_t exponentOffset =
        vreinterpretq_f64_u64(vandq_u64(isDenormal, vreinterpretq_u64_f64(vdupq_n_f64(54.0))));

    const uint64x2_t xU = vreinterpretq_u64_f64(x);
    const uint64x2_t exponentBits = vorrq_u64(vshrq_n_u64(xU, 52), vdupq_n_u64(0x4330000000000000ull));
    float64x2_t exponent = vsubq_f64(vreinterpretq_f64_u64(exponentBits), vdupq_n_f64(kLogF64ExponentBias));
    exponent = vsubq_f64(exponent, vdupq_n_f64(1022.0));
    exponent = vsubq_f64(exponent, exponentOffset);
    const float64x2_t mantissa = vreinterpretq_f64_u64(
        vorrq_u64(vandq_u64(xU, vdupq_n_u64(0x000FFFFFFFFFFFFFull)), vdupq_n_u64(0x3FE0000000000000ull))
    );

    const float64x2_t half = vdupq_n_f64(0.5);
    const uint64x2_t isMantissaSmall = vcltq_f64(mantissa, vdupq_n_f64(kLogF64SqrtHalf));
    exponent =
        vsubq_f64(exponent, vreinterpretq_f64_u64(vandq_u64(isMantissaSmall, vreinterpretq_u64_f64(vdupq_n_f64(1.0)))));
    const float64x2_t zSmall = vsubq_f64(mantissa, half);
    const float64x2_t ySmall = vfmaq_f64(half, zSmall, half);
    const float64x2_t zLarge = vsubq_f64(vsubq_f64(mantissa, half), half);
    const float64x2_t yLarge = vfmaq_f64(half, mantissa, half);
    const float64x2_t z = selectF64x2(isMantissaSmall, zSmall, zLarge);
    const float64x2_t y = selectF64x2(isMantissaSmall, ySmall, yLarge);

    const float64x2_t s = vdivq_f64(z, y);
    const float64x2_t s2 = vmulq_f64(s, s);
    float64x2_t r = vfmaq_f64(vdupq_n_f64(kLogF64R1), s2, vdupq_n_f64(kLogF64R0));
    r = vfmaq_f64(vdupq_n_f64(kLogF64R2), r, s2);
    float64x2_t q = vaddq_f64(s2, vdupq_n_f64(kLogF64S0));
    q = vfmaq_f64(vdupq_n_f64(kLogF64S1), q, s2);
    q = vfmaq_f64(vdupq_n_f64(kLogF64S2), q, s2);
    float64x2_t result = vmulq_f64(vdivq_f64(vmulq_f64(s2, r), q), s);

    result = vfmaq_f64(result, exponent, vdupq_n_f64(kLogF64Ln2Lo));
    result = vaddq_f64(result, s);
    result = vfmaq_f64(result, exponent, vdupq_n_f64(kLogF64Ln2Hi));

    const float64x2_t infinity = vdupq_n_f64(std::numeric_limits<gp::Float64>::infinity());
    const float64x2_t zero = vdupq_n_f64(0.0);
    result = selectF64x2(vceqq_f64(input, infinity), infinity, result);
    result = selectF64x2(vceqq_f64(input, zero), vdupq_n_f64(-std::numeric_limits<gp::Float64>::infinity()), result);
    result = selectF64x2(vcltq_f64(input, zero), vdupq_n_f64(std::numeric_limits<gp::Float64>::quiet_NaN()), result);
    return selectF64x2(vceqq_f64(input, input), result, input);
}

    #endif

#endif

}   // namespace detail

/// @brief Loads a single-precision floating-point scalar from memory.
/// @param[in] input Pointer to a readable `Float32`.
/// @return Loaded `Float32` value.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float32 scalarLoad(const gp::Float32* const input) noexcept
{
    return *input;
}

/// @brief Loads a single-precision floating-point scalar directly into a SIMD `ScalarF`.
/// @param[in] input Pointer to a readable `Float32`.
/// @return Loaded `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL scalarLoadAsScalar(const gp::Float32* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarF{ _mm_load_ss(input) };
#else
    return *input;
#endif
}

/// @brief Loads a double-precision floating-point scalar from memory.
/// @param[in] input Pointer to a readable `Float64`.
/// @return Loaded `Float64` value.
[[nodiscard]] GP_FORCEINLINE constexpr gp::Float64 scalarLoad(const gp::Float64* const input) noexcept
{
    return *input;
}

/// @brief Loads a double-precision floating-point scalar directly into a SIMD `ScalarD`.
/// @param[in] input Pointer to a readable `Float64`.
/// @return Loaded `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL scalarLoadAsScalar(const gp::Float64* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarD{ _mm_load_sd(input) };
#else
    return *input;
#endif
}

}   // namespace gp::simd
