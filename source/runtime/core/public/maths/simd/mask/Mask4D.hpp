// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/mask/MaskCommon.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdConstants.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdTypes.hpp"

namespace gp::simd
{

/// @brief Returns the `[x]` (lane 0) 64-bit bitmask of a `Mask4D`.
/// @param[in] input Input mask.
/// @return Lane 0 value (`~0ull` if true, `0ull` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt64 GP_SIMD_CALL maskGetX(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    #if GP_ARCHITECTURE_X64
    return static_cast<gp::UInt64>(_mm_cvtsi128_si64(_mm_castpd_si128(input.xy)));
    #else
    return static_cast<gp::UInt64>(static_cast<gp::Int64>(_mm_cvtsi128_si32(_mm_castpd_si128(input.xy))));
    #endif
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(input.xy, 0);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_u64(input.xy, 0);
#else
    return input.x;
#endif
}

/// @brief Returns the `[y]` (lane 1) 64-bit bitmask of a `Mask4D`.
/// @param[in] input Input mask.
/// @return Lane 1 value (`~0ull` if true, `0ull` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt64 GP_SIMD_CALL maskGetY(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    #if GP_ARCHITECTURE_X64
    return static_cast<gp::UInt64>(_mm_cvtsi128_si64(_mm_castpd_si128(_mm_shuffle_pd(input.xy, input.xy, 1))));
    #else
    return static_cast<gp::UInt64>(
        static_cast<gp::Int64>(_mm_cvtsi128_si32(_mm_castpd_si128(_mm_shuffle_pd(input.xy, input.xy, 1))))
    );
    #endif
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(input.xy, 1);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_u64(input.xy, 1);
#else
    return input.y;
#endif
}

/// @brief Returns the `[z]` (lane 2) 64-bit bitmask of a `Mask4D`.
/// @param[in] input Input mask.
/// @return Lane 2 value (`~0ull` if true, `0ull` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt64 GP_SIMD_CALL maskGetZ(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    #if GP_ARCHITECTURE_X64
    return static_cast<gp::UInt64>(_mm_cvtsi128_si64(_mm_castpd_si128(input.zw)));
    #else
    return static_cast<gp::UInt64>(static_cast<gp::Int64>(_mm_cvtsi128_si32(_mm_castpd_si128(input.zw))));
    #endif
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(input.zw, 0);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_u64(input.zw, 0);
#else
    return input.z;
#endif
}

/// @brief Returns the `[w]` (lane 3) 64-bit bitmask of a `Mask4D`.
/// @param[in] input Input mask.
/// @return Lane 3 value (`~0ull` if true, `0ull` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt64 GP_SIMD_CALL maskGetW(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    #if GP_ARCHITECTURE_X64
    return static_cast<gp::UInt64>(_mm_cvtsi128_si64(_mm_castpd_si128(_mm_shuffle_pd(input.zw, input.zw, 1))));
    #else
    return static_cast<gp::UInt64>(
        static_cast<gp::Int64>(_mm_cvtsi128_si32(_mm_castpd_si128(_mm_shuffle_pd(input.zw, input.zw, 1))))
    );
    #endif
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(input.zw, 1);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_u64(input.zw, 1);
#else
    return input.w;
#endif
}

/// @brief Extracts a compile-time selected lane from a `Mask4D`.
/// @tparam InComponent Compile-time lane selector (`Component4::X` through `Component4::W`).
/// @param[in] input Input mask.
/// @return Selected 64-bit lane mask.
template <Component4 InComponent>
[[nodiscard]] GP_FORCEINLINE gp::UInt64 GP_SIMD_CALL maskGet(Mask4DArg input) noexcept
{
    if constexpr (InComponent == Component4::X)
    {
        return maskGetX(input);
    }
    else if constexpr (InComponent == Component4::Y)
    {
        return maskGetY(input);
    }
    else if constexpr (InComponent == Component4::Z)
    {
        return maskGetZ(input);
    }
    else
    {
        return maskGetW(input);
    }
}

/// @brief Returns true if all four `[xyzw]` lanes of a `Mask4D` are true (`~0ull`).
/// @param[in] input Input mask.
/// @return True if all four lanes are non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllTrue(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_pd(input.xy) & _mm_movemask_pd(input.zw)) == 0x03;
#elif GP_WASM128_INTRINSICS || GP_NEON64_INTRINSICS
    return detail::mask4qAllTrue(input.xy, input.zw);
#else
    return input.x != 0ull && input.y != 0ull && input.z != 0ull && input.w != 0ull;
#endif
}

/// @brief Returns true if both `[xy]` lanes of a `Mask4D` are true (`~0ull`).
/// @param[in] input Input mask.
/// @return True if lanes 0 and 1 are non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllTrue2(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_pd(input.xy) == 0x03;
#elif GP_WASM128_INTRINSICS || GP_NEON64_INTRINSICS
    return detail::mask2qAllTrue(input.xy);
#else
    return input.x != 0ull && input.y != 0ull;
#endif
}

/// @brief Returns true if all three `[xyz]` lanes of a `Mask4D` are true (`~0ull`).
/// @param[in] input Input mask.
/// @return True if lanes 0, 1, and 2 are non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllTrue3(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_pd(input.xy) == 0x03 && (_mm_movemask_pd(input.zw) & 0x01) != 0;
#elif GP_WASM128_INTRINSICS || GP_NEON64_INTRINSICS
    return detail::mask4qAllTrue3(input.xy, input.zw);
#else
    return input.x != 0ull && input.y != 0ull && input.z != 0ull;
#endif
}

/// @brief Returns true if any `[xyzw]` lane of a `Mask4D` is true (`~0ull`).
/// @param[in] input Input mask.
/// @return True if at least one lane is non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyTrue(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_pd(input.xy) | _mm_movemask_pd(input.zw)) != 0;
#elif GP_WASM128_INTRINSICS || GP_NEON64_INTRINSICS
    return detail::mask4qAnyTrue(input.xy, input.zw);
#else
    return input.x != 0ull || input.y != 0ull || input.z != 0ull || input.w != 0ull;
#endif
}

/// @brief Returns true if either `[xy]` lane of a `Mask4D` is true (`~0ull`).
/// @param[in] input Input mask.
/// @return True if lane 0 or lane 1 is non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyTrue2(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_pd(input.xy) != 0;
#elif GP_WASM128_INTRINSICS || GP_NEON64_INTRINSICS
    return detail::mask2qAnyTrue(input.xy);
#else
    return input.x != 0ull || input.y != 0ull;
#endif
}

/// @brief Returns true if any `[xyz]` lane of a `Mask4D` is true (`~0ull`).
/// @param[in] input Input mask.
/// @return True if lane 0, 1, or 2 is non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyTrue3(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_pd(input.xy) != 0 || (_mm_movemask_pd(input.zw) & 0x01) != 0;
#elif GP_WASM128_INTRINSICS || GP_NEON64_INTRINSICS
    return detail::mask4qAnyTrue3(input.xy, input.zw);
#else
    return input.x != 0ull || input.y != 0ull || input.z != 0ull;
#endif
}

/// @brief Returns true if all four `[xyzw]` lanes of two `Mask4D` values are equal.
/// @note Assumes canonical SIMD masks (`0ull` or `~0ull` per lane) on SSE2 baselines without SSE4.1.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if all four lanes match; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllEqual(Mask4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE4_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi64(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    const __m128i zwEq = _mm_cmpeq_epi64(_mm_castpd_si128(lhs.zw), _mm_castpd_si128(rhs.zw));
    return (_mm_movemask_epi8(xyEq) & _mm_movemask_epi8(zwEq)) == 0xFFFF;
#elif GP_SSE2_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi32(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    const __m128i zwEq = _mm_cmpeq_epi32(_mm_castpd_si128(lhs.zw), _mm_castpd_si128(rhs.zw));
    return (_mm_movemask_epi8(xyEq) & _mm_movemask_epi8(zwEq)) == 0xFFFF;
#elif GP_WASM128_INTRINSICS
    return detail::mask4qAllTrue(wasm_i64x2_eq(lhs.xy, rhs.xy), wasm_i64x2_eq(lhs.zw, rhs.zw));
#elif GP_NEON64_INTRINSICS
    return detail::mask4qAllTrue(vceqq_u64(lhs.xy, rhs.xy), vceqq_u64(lhs.zw, rhs.zw));
#else
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z && lhs.w == rhs.w;
#endif
}

/// @brief Returns true if both `[xy]` lanes of two `Mask4D` values are equal.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if lanes 0 and 1 match; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllEqual2(Mask4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE4_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi64(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    return _mm_movemask_epi8(xyEq) == 0xFFFF;
#elif GP_SSE2_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi32(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    return _mm_movemask_epi8(xyEq) == 0xFFFF;
#elif GP_WASM128_INTRINSICS
    return detail::mask2qAllTrue(wasm_i64x2_eq(lhs.xy, rhs.xy));
#elif GP_NEON64_INTRINSICS
    return detail::mask2qAllTrue(vceqq_u64(lhs.xy, rhs.xy));
#else
    return lhs.x == rhs.x && lhs.y == rhs.y;
#endif
}

/// @brief Returns true if all three `[xyz]` lanes of two `Mask4D` values are equal.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if lanes 0, 1, and 2 match; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllEqual3(Mask4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE4_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi64(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    const __m128i zwEq = _mm_cmpeq_epi64(_mm_castpd_si128(lhs.zw), _mm_castpd_si128(rhs.zw));
    return _mm_movemask_epi8(xyEq) == 0xFFFF && (_mm_movemask_epi8(zwEq) & 0x00FF) == 0x00FF;
#elif GP_SSE2_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi32(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    const __m128i zwEq = _mm_cmpeq_epi32(_mm_castpd_si128(lhs.zw), _mm_castpd_si128(rhs.zw));
    return _mm_movemask_epi8(xyEq) == 0xFFFF && (_mm_movemask_epi8(zwEq) & 0x00FF) == 0x00FF;
#elif GP_WASM128_INTRINSICS
    return detail::mask4qAllTrue3(wasm_i64x2_eq(lhs.xy, rhs.xy), wasm_i64x2_eq(lhs.zw, rhs.zw));
#elif GP_NEON64_INTRINSICS
    return detail::mask4qAllTrue3(vceqq_u64(lhs.xy, rhs.xy), vceqq_u64(lhs.zw, rhs.zw));
#else
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z;
#endif
}

/// @brief Returns true if any `[xyzw]` lane of two `Mask4D` values is equal.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if at least one lane matches; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyEqual(Mask4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE4_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi64(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    const __m128i zwEq = _mm_cmpeq_epi64(_mm_castpd_si128(lhs.zw), _mm_castpd_si128(rhs.zw));
    return (_mm_movemask_epi8(xyEq) | _mm_movemask_epi8(zwEq)) != 0;
#elif GP_SSE2_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi32(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    const __m128i zwEq = _mm_cmpeq_epi32(_mm_castpd_si128(lhs.zw), _mm_castpd_si128(rhs.zw));
    return (_mm_movemask_epi8(xyEq) | _mm_movemask_epi8(zwEq)) != 0;
#elif GP_WASM128_INTRINSICS
    return detail::mask4qAnyTrue(wasm_i64x2_eq(lhs.xy, rhs.xy), wasm_i64x2_eq(lhs.zw, rhs.zw));
#elif GP_NEON64_INTRINSICS
    return detail::mask4qAnyTrue(vceqq_u64(lhs.xy, rhs.xy), vceqq_u64(lhs.zw, rhs.zw));
#else
    return lhs.x == rhs.x || lhs.y == rhs.y || lhs.z == rhs.z || lhs.w == rhs.w;
#endif
}

/// @brief Returns true if either `[xy]` lane of two `Mask4D` values is equal.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if lane 0 or lane 1 matches; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyEqual2(Mask4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE4_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi64(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    return _mm_movemask_epi8(xyEq) != 0;
#elif GP_SSE2_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi32(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    return _mm_movemask_epi8(xyEq) != 0;
#elif GP_WASM128_INTRINSICS
    return detail::mask2qAnyTrue(wasm_i64x2_eq(lhs.xy, rhs.xy));
#elif GP_NEON64_INTRINSICS
    return detail::mask2qAnyTrue(vceqq_u64(lhs.xy, rhs.xy));
#else
    return lhs.x == rhs.x || lhs.y == rhs.y;
#endif
}

/// @brief Returns true if any `[xyz]` lane of two `Mask4D` values is equal.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if lane 0, 1, or 2 matches; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyEqual3(Mask4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE4_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi64(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    const __m128i zwEq = _mm_cmpeq_epi64(_mm_castpd_si128(lhs.zw), _mm_castpd_si128(rhs.zw));
    return _mm_movemask_epi8(xyEq) != 0 || (_mm_movemask_epi8(zwEq) & 0x00FF) != 0;
#elif GP_SSE2_INTRINSICS
    const __m128i xyEq = _mm_cmpeq_epi32(_mm_castpd_si128(lhs.xy), _mm_castpd_si128(rhs.xy));
    const __m128i zwEq = _mm_cmpeq_epi32(_mm_castpd_si128(lhs.zw), _mm_castpd_si128(rhs.zw));
    return _mm_movemask_epi8(xyEq) != 0 || (_mm_movemask_epi8(zwEq) & 0x00FF) != 0;
#elif GP_WASM128_INTRINSICS
    return detail::mask4qAnyTrue3(wasm_i64x2_eq(lhs.xy, rhs.xy), wasm_i64x2_eq(lhs.zw, rhs.zw));
#elif GP_NEON64_INTRINSICS
    return detail::mask4qAnyTrue3(vceqq_u64(lhs.xy, rhs.xy), vceqq_u64(lhs.zw, rhs.zw));
#else
    return lhs.x == rhs.x || lhs.y == rhs.y || lhs.z == rhs.z;
#endif
}

/// @brief Computes per-lane bitwise AND (`lhs & rhs`) of two `Mask4D` masks.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return Bitwise AND mask.
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL maskAnd(Mask4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_and_pd(lhs.xy, rhs.xy), _mm_and_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_v128_and(lhs.xy, rhs.xy), wasm_v128_and(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Mask4D{ vandq_u64(lhs.xy, rhs.xy), vandq_u64(lhs.zw, rhs.zw) };
#else
    return Mask4D{ lhs.x & rhs.x, lhs.y & rhs.y, lhs.z & rhs.z, lhs.w & rhs.w };
#endif
}

/// @brief Computes per-lane bitwise OR (`lhs | rhs`) of two `Mask4D` masks.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return Bitwise OR mask.
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL maskOr(Mask4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_or_pd(lhs.xy, rhs.xy), _mm_or_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_v128_or(lhs.xy, rhs.xy), wasm_v128_or(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Mask4D{ vorrq_u64(lhs.xy, rhs.xy), vorrq_u64(lhs.zw, rhs.zw) };
#else
    return Mask4D{ lhs.x | rhs.x, lhs.y | rhs.y, lhs.z | rhs.z, lhs.w | rhs.w };
#endif
}

/// @brief Computes per-lane bitwise XOR (`lhs ^ rhs`) of two `Mask4D` masks.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return Bitwise XOR mask.
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL maskXor(Mask4DArg lhs, Mask4DArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_xor_pd(lhs.xy, rhs.xy), _mm_xor_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_v128_xor(lhs.xy, rhs.xy), wasm_v128_xor(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return Mask4D{ veorq_u64(lhs.xy, rhs.xy), veorq_u64(lhs.zw, rhs.zw) };
#else
    return Mask4D{ lhs.x ^ rhs.x, lhs.y ^ rhs.y, lhs.z ^ rhs.z, lhs.w ^ rhs.w };
#endif
}

/// @brief Computes per-lane bitwise NOT (`~input`) of a `Mask4D` mask.
/// @param[in] input Input mask.
/// @return Bitwise inverted mask.
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL maskNot(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d allOnes = _mm_castsi128_pd(_mm_set1_epi32(-1));
    return Mask4D{ _mm_andnot_pd(input.xy, allOnes), _mm_andnot_pd(input.zw, allOnes) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_v128_not(input.xy), wasm_v128_not(input.zw) };
#elif GP_NEON64_INTRINSICS
    const uint64x2_t xy = vreinterpretq_u64_u32(vmvnq_u32(vreinterpretq_u32_u64(input.xy)));
    const uint64x2_t zw = vreinterpretq_u64_u32(vmvnq_u32(vreinterpretq_u32_u64(input.zw)));
    return Mask4D{ xy, zw };
#else
    return Mask4D{ ~input.x, ~input.y, ~input.z, ~input.w };
#endif
}

}   // namespace gp::simd
