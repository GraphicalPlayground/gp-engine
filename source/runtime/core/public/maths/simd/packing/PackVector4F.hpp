// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdMemory.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4F.hpp"   // IWYU pragma: keep

namespace gp::simd
{

namespace detail
{

/// @brief Converts a `Float32` to IEEE-754 binary16 (round to nearest, ties to even).
[[nodiscard]] inline gp::UInt16 halfFromFloat(const gp::Float32 input) noexcept
{
    const gp::UInt32 inputU32 = bitCast<gp::UInt32>(input);
    const gp::UInt32 sign = (inputU32 >> 16) & 0x8000u;
    const gp::UInt32 absU32 = inputU32 & 0x7FFFFFFFu;

    gp::UInt32 result = 0u;
    if (absU32 >= 0x47800000u)
    {
        result = absU32 > 0x7F800000u ? (0x7E00u | ((absU32 >> 13) & 0x03FFu)) : 0x7C00u;
    }
    else if (absU32 < 0x38800000u)
    {
        const gp::UInt32 exponent = absU32 >> 23;
        if (exponent < 102u)
        {
            result = 0u;
        }
        else
        {
            const gp::UInt32 mantissa = (absU32 & 0x007FFFFFu) | 0x00800000u;
            const gp::UInt32 shift = 126u - exponent;
            const gp::UInt32 remainder = mantissa & ((1u << shift) - 1u);
            const gp::UInt32 halfway = 1u << (shift - 1u);

            result = mantissa >> shift;
            if (remainder > halfway || (remainder == halfway && (result & 1u) != 0u))
            {
                ++result;
            }
        }
    }
    else
    {
        const gp::UInt32 mantissaOdd = (absU32 >> 13) & 1u;
        result = (absU32 + 0xC8000FFFu + mantissaOdd) >> 13;
    }

    return static_cast<gp::UInt16>(sign | result);
}

/// @brief Converts an IEEE-754 binary16 value to `Float32` exactly.
[[nodiscard]] inline gp::Float32 halfToFloat(const gp::UInt16 input) noexcept
{
    const gp::UInt32 inputU32 = input;
    const gp::UInt32 sign = (inputU32 & 0x8000u) << 16;
    const gp::UInt32 exponent = (inputU32 >> 10) & 0x1Fu;
    const gp::UInt32 mantissa = inputU32 & 0x03FFu;

    gp::UInt32 resultU32 = 0u;
    if (exponent == 0x1Fu)
    {
        const gp::UInt32 quietBit = mantissa != 0u ? 0x00400000u : 0u;
        resultU32 = sign | 0x7F800000u | quietBit | (mantissa << 13);
    }
    else if (exponent == 0u)
    {
        const gp::Float32 absResult = static_cast<gp::Float32>(mantissa) * 5.9604644775390625e-8f;
        resultU32 = bitCast<gp::UInt32>(absResult) | sign;
    }
    else
    {
        resultU32 = sign | ((exponent + 112u) << 23) | (mantissa << 13);
    }

    return bitCast<gp::Float32>(resultU32);
}

}   // namespace detail

/// @brief Packs all four lanes of a `Vector4F` into four IEEE-754 binary16 (`UInt16`) half-floats.
/// @param[in] input Source `Vector4F`.
/// @param[out] output Pointer to 4 writable `UInt16` slots.
GP_FORCEINLINE void GP_SIMD_CALL vectorPackHalf(Vector4FArg input, gp::UInt16* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128i inputU32 = _mm_castps_si128(input);
    const __m128i sign = _mm_and_si128(inputU32, _mm_set1_epi32(static_cast<gp::Int32>(0x80000000u)));
    const __m128i absU32 = _mm_xor_si128(inputU32, sign);

    const __m128i mantissaOdd = _mm_and_si128(_mm_srli_epi32(absU32, 13), _mm_set1_epi32(1));
    const __m128i normal = _mm_srli_epi32(
        _mm_add_epi32(_mm_add_epi32(absU32, _mm_set1_epi32(static_cast<gp::Int32>(0xC8000FFFu))), mantissaOdd), 13
    );

    const __m128i subnormal = _mm_sub_epi32(
        _mm_castps_si128(_mm_add_ps(_mm_castsi128_ps(absU32), _mm_set1_ps(0.5f))), _mm_set1_epi32(0x3F000000)
    );

    const __m128i isNan = _mm_cmpgt_epi32(absU32, _mm_set1_epi32(0x7F800000));
    const __m128i nanPayload =
        _mm_or_si128(_mm_set1_epi32(0x0200), _mm_and_si128(_mm_srli_epi32(absU32, 13), _mm_set1_epi32(0x03FF)));
    const __m128i infNan = _mm_or_si128(_mm_set1_epi32(0x7C00), _mm_and_si128(isNan, nanPayload));

    const __m128i isInfNan = _mm_cmpgt_epi32(absU32, _mm_set1_epi32(0x477FFFFF));
    const __m128i isSubnormal = _mm_cmplt_epi32(absU32, _mm_set1_epi32(0x38800000));

    __m128i result = _mm_or_si128(_mm_and_si128(isSubnormal, subnormal), _mm_andnot_si128(isSubnormal, normal));
    result = _mm_or_si128(_mm_and_si128(isInfNan, infNan), _mm_andnot_si128(isInfNan, result));
    result = _mm_or_si128(result, _mm_srli_epi32(sign, 16));

    result = _mm_srai_epi32(_mm_slli_epi32(result, 16), 16);
    result = _mm_packs_epi32(result, result);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(output), result);
#else
    output[0] = detail::halfFromFloat(vectorGetX(input));
    output[1] = detail::halfFromFloat(vectorGetY(input));
    output[2] = detail::halfFromFloat(vectorGetZ(input));
    output[3] = detail::halfFromFloat(vectorGetW(input));
#endif
}

/// @brief Unpacks four IEEE-754 binary16 (`UInt16`) half-floats from memory into a `Vector4F`.
/// @param[in] input Pointer to 4 readable `UInt16` values.
/// @return Exact unpacked `Vector4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorUnpackHalf(const gp::UInt16* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128i inputU32 =
        _mm_unpacklo_epi16(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(input)), _mm_setzero_si128());
    const __m128i sign = _mm_slli_epi32(_mm_and_si128(inputU32, _mm_set1_epi32(0x8000)), 16);
    const __m128i expMantissa = _mm_slli_epi32(_mm_and_si128(inputU32, _mm_set1_epi32(0x7FFF)), 13);
    const __m128i exponent = _mm_and_si128(expMantissa, _mm_set1_epi32(0x0F800000));

    const __m128i isInfNan = _mm_cmpeq_epi32(exponent, _mm_set1_epi32(0x0F800000));
    const __m128i isNan = _mm_cmpgt_epi32(expMantissa, _mm_set1_epi32(0x0F800000));
    const __m128i isSubnormal = _mm_cmpeq_epi32(exponent, _mm_setzero_si128());

    __m128i normal = _mm_add_epi32(expMantissa, _mm_set1_epi32(0x38000000));
    normal = _mm_add_epi32(normal, _mm_and_si128(isInfNan, _mm_set1_epi32(0x38000000)));
    normal = _mm_or_si128(normal, _mm_and_si128(isNan, _mm_set1_epi32(0x00400000)));

    const __m128 subBias = _mm_castsi128_ps(_mm_set1_epi32(0x38800000));
    const __m128 subnormal =
        _mm_sub_ps(_mm_castsi128_ps(_mm_add_epi32(expMantissa, _mm_castps_si128(subBias))), subBias);

    const __m128i result =
        _mm_or_si128(_mm_and_si128(isSubnormal, _mm_castps_si128(subnormal)), _mm_andnot_si128(isSubnormal, normal));
    return _mm_castsi128_ps(_mm_or_si128(result, sign));
#else
    return vectorSet(
        detail::halfToFloat(input[0]),
        detail::halfToFloat(input[1]),
        detail::halfToFloat(input[2]),
        detail::halfToFloat(input[3])
    );
#endif
}

}   // namespace gp::simd
