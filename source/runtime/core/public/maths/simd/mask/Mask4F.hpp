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

/// @brief Returns the `[x]` (lane 0) 32-bit bitmask of a `Mask4F`.
/// @param[in] input Input mask.
/// @return Lane 0 value (`~0u` if true, `0u` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL maskGetX(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return static_cast<gp::UInt32>(_mm_cvtsi128_si32(_mm_castps_si128(input)));
#elif GP_WASM128_INTRINSICS
    return wasm_u32x4_extract_lane(input, 0);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u32(input, 0);
#else
    return input.x;
#endif
}

/// @brief Returns the `[y]` (lane 1) 32-bit bitmask of a `Mask4F`.
/// @param[in] input Input mask.
/// @return Lane 1 value (`~0u` if true, `0u` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL maskGetY(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return static_cast<gp::UInt32>(
        _mm_cvtsi128_si32(_mm_castps_si128(_mm_shuffle_ps(input, input, _MM_SHUFFLE(1, 1, 1, 1))))
    );
#elif GP_WASM128_INTRINSICS
    return wasm_u32x4_extract_lane(input, 1);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u32(input, 1);
#else
    return input.y;
#endif
}

/// @brief Returns the `[z]` (lane 2) 32-bit bitmask of a `Mask4F`.
/// @param[in] input Input mask.
/// @return Lane 2 value (`~0u` if true, `0u` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL maskGetZ(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return static_cast<gp::UInt32>(
        _mm_cvtsi128_si32(_mm_castps_si128(_mm_shuffle_ps(input, input, _MM_SHUFFLE(2, 2, 2, 2))))
    );
#elif GP_WASM128_INTRINSICS
    return wasm_u32x4_extract_lane(input, 2);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u32(input, 2);
#else
    return input.z;
#endif
}

/// @brief Returns the `[w]` (lane 3) 32-bit bitmask of a `Mask4F`.
/// @param[in] input Input mask.
/// @return Lane 3 value (`~0u` if true, `0u` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL maskGetW(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return static_cast<gp::UInt32>(
        _mm_cvtsi128_si32(_mm_castps_si128(_mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 3, 3, 3))))
    );
#elif GP_WASM128_INTRINSICS
    return wasm_u32x4_extract_lane(input, 3);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u32(input, 3);
#else
    return input.w;
#endif
}

/// @brief Extracts a compile-time selected lane from a `Mask4F`.
/// @tparam InComponent Compile-time lane selector (`Component4::X` through `Component4::W`).
/// @param[in] input Input mask.
/// @return Selected 32-bit lane mask.
template <Component4 InComponent>
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL maskGet(Mask4FArg input) noexcept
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

/// @brief Returns true if all four `[xyzw]` lanes of a `Mask4F` are true (`~0u`).
/// @param[in] input Input mask.
/// @return True if all four lanes are non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllTrue(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_ps(input) == 0x0F;
#elif GP_WASM128_INTRINSICS
    return wasm_i32x4_all_true(input);
#elif GP_NEON_INTRINSICS
    return vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(detail::castToU32(input))), 0) == constants::kTrueMask64;
#else
    return input.x != 0u && input.y != 0u && input.z != 0u && input.w != 0u;
#endif
}

/// @brief Returns true if both `[xy]` lanes of a `Mask4F` are true (`~0u`).
/// @param[in] input Input mask.
/// @return True if lanes 0 and 1 are non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllTrue2(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_ps(input) & 0x03) == 0x03;
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(input, 0) == constants::kTrueMask64;
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u64(vreinterpretq_u64_u32(detail::castToU32(input)), 0) == constants::kTrueMask64;
#else
    return input.x != 0u && input.y != 0u;
#endif
}

/// @brief Returns true if all three `[xyz]` lanes of a `Mask4F` are true (`~0u`).
/// @param[in] input Input mask.
/// @return True if lanes 0, 1, and 2 are non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllTrue3(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_ps(input) & 0x07) == 0x07;
#elif GP_WASM128_INTRINSICS
    return (wasm_i32x4_bitmask(input) & 0x07) == 0x07;
#elif GP_NEON_INTRINSICS
    return (vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(detail::castToU32(input))), 0) & 0x0000FFFFFFFFFFFFull) ==
           0x0000FFFFFFFFFFFFull;
#else
    return input.x != 0u && input.y != 0u && input.z != 0u;
#endif
}

/// @brief Returns true if any `[xyzw]` lane of a `Mask4F` is true (`~0u`).
/// @param[in] input Input mask.
/// @return True if at least one lane is non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyTrue(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_ps(input) != 0;
#elif GP_WASM128_INTRINSICS
    return wasm_v128_any_true(input);
#elif GP_NEON_INTRINSICS
    return vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(detail::castToU32(input))), 0) != 0ull;
#else
    return input.x != 0u || input.y != 0u || input.z != 0u || input.w != 0u;
#endif
}

/// @brief Returns true if either `[xy]` lane of a `Mask4F` is true (`~0u`).
/// @param[in] input Input mask.
/// @return True if lane 0 or lane 1 is non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyTrue2(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_ps(input) & 0x03) != 0;
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(input, 0) != 0ull;
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u64(vreinterpretq_u64_u32(detail::castToU32(input)), 0) != 0ull;
#else
    return input.x != 0u || input.y != 0u;
#endif
}

/// @brief Returns true if any `[xyz]` lane of a `Mask4F` is true (`~0u`).
/// @param[in] input Input mask.
/// @return True if lane 0, 1, or 2 is non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyTrue3(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_ps(input) & 0x07) != 0;
#elif GP_WASM128_INTRINSICS
    return (wasm_i32x4_bitmask(input) & 0x07) != 0;
#elif GP_NEON_INTRINSICS
    return (vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(detail::castToU32(input))), 0) & 0x0000FFFFFFFFFFFFull) !=
           0ull;
#else
    return input.x != 0u || input.y != 0u || input.z != 0u;
#endif
}

/// @brief Returns true if all four `[xyzw]` lanes of two `Mask4F` values are equal.
/// @details Uses bitwise XOR rather than floating-point equality because `~0u` encodes a quiet NaN.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if all four lanes match; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllEqual(Mask4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_ps(_mm_xor_ps(lhs, rhs)) == 0;
#elif GP_WASM128_INTRINSICS
    return !wasm_v128_any_true(wasm_v128_xor(lhs, rhs));
#elif GP_NEON_INTRINSICS
    const uint32x4_t diff = veorq_u32(lhs, rhs);
    const uint16x4_t truncated = vmovn_u32(diff);
    return vget_lane_u64(vreinterpret_u64_u16(truncated), 0) == 0ull;
#else
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z && lhs.w == rhs.w;
#endif
}

/// @brief Returns true if both `[xy]` lanes of two `Mask4F` values are equal.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if lanes 0 and 1 match; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllEqual2(Mask4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_ps(_mm_xor_ps(lhs, rhs)) & 0x03) == 0;
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(wasm_v128_xor(lhs, rhs), 0) == 0ull;
#elif GP_NEON_INTRINSICS
    const uint32x2_t diff = veor_u32(vget_low_u32(lhs), vget_low_u32(rhs));
    return vget_lane_u64(vreinterpret_u64_u32(diff), 0) == 0ull;
#else
    return lhs.x == rhs.x && lhs.y == rhs.y;
#endif
}

/// @brief Returns true if all three `[xyz]` lanes of two `Mask4F` values are equal.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if lanes 0, 1, and 2 match; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllEqual3(Mask4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_ps(_mm_xor_ps(lhs, rhs)) & 0x07) == 0;
#elif GP_WASM128_INTRINSICS
    return (wasm_i32x4_bitmask(wasm_v128_xor(lhs, rhs)) & 0x07) == 0;
#elif GP_NEON_INTRINSICS
    const uint32x4_t diff = veorq_u32(lhs, rhs);
    const uint16x4_t truncated = vmovn_u32(diff);
    return (vget_lane_u64(vreinterpret_u64_u16(truncated), 0) & 0x0000FFFFFFFFFFFFull) == 0ull;
#else
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z;
#endif
}

/// @brief Returns true if any `[xyzw]` lane of two `Mask4F` values is equal.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if at least one lane matches; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyEqual(Mask4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_ps(_mm_xor_ps(lhs, rhs)) != 0x0F;
#elif GP_WASM128_INTRINSICS
    return !wasm_i32x4_all_true(wasm_v128_xor(lhs, rhs));
#elif GP_NEON_INTRINSICS
    const uint32x4_t diff = veorq_u32(lhs, rhs);
    const uint16x4_t truncated = vmovn_u32(diff);
    return vget_lane_u64(vreinterpret_u64_u16(truncated), 0) != constants::kTrueMask64;
#else
    return lhs.x == rhs.x || lhs.y == rhs.y || lhs.z == rhs.z || lhs.w == rhs.w;
#endif
}

/// @brief Returns true if either `[xy]` lane of two `Mask4F` values is equal.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if lane 0 or lane 1 matches; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyEqual2(Mask4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_ps(_mm_xor_ps(lhs, rhs)) & 0x03) != 0x03;
#elif GP_WASM128_INTRINSICS
    return (wasm_i32x4_bitmask(wasm_v128_xor(lhs, rhs)) & 0x03) != 0x03;
#elif GP_NEON_INTRINSICS
    const uint32x2_t diff = veor_u32(vget_low_u32(lhs), vget_low_u32(rhs));
    return vget_lane_u64(vreinterpret_u64_u32(diff), 0) != constants::kTrueMask64;
#else
    return lhs.x == rhs.x || lhs.y == rhs.y;
#endif
}

/// @brief Returns true if any `[xyz]` lane of two `Mask4F` values is equal.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return True if lane 0, 1, or 2 matches; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyEqual3(Mask4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_ps(_mm_xor_ps(lhs, rhs)) & 0x07) != 0x07;
#elif GP_WASM128_INTRINSICS
    return (wasm_i32x4_bitmask(wasm_v128_xor(lhs, rhs)) & 0x07) != 0x07;
#elif GP_NEON_INTRINSICS
    const uint32x4_t diff = veorq_u32(lhs, rhs);
    const uint16x4_t truncated = vmovn_u32(diff);
    return (vget_lane_u64(vreinterpret_u64_u16(truncated), 0) & 0x0000FFFFFFFFFFFFull) != 0x0000FFFFFFFFFFFFull;
#else
    return lhs.x == rhs.x || lhs.y == rhs.y || lhs.z == rhs.z;
#endif
}

/// @brief Computes per-lane bitwise AND (`lhs & rhs`) of two `Mask4F` masks.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return Bitwise AND mask.
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL maskAnd(Mask4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_and_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_v128_and(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vandq_u32(lhs, rhs);
#else
    return Mask4F{ lhs.x & rhs.x, lhs.y & rhs.y, lhs.z & rhs.z, lhs.w & rhs.w };
#endif
}

/// @brief Computes per-lane bitwise OR (`lhs | rhs`) of two `Mask4F` masks.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return Bitwise OR mask.
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL maskOr(Mask4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_or_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_v128_or(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vorrq_u32(lhs, rhs);
#else
    return Mask4F{ lhs.x | rhs.x, lhs.y | rhs.y, lhs.z | rhs.z, lhs.w | rhs.w };
#endif
}

/// @brief Computes per-lane bitwise XOR (`lhs ^ rhs`) of two `Mask4F` masks.
/// @param[in] lhs First mask.
/// @param[in] rhs Second mask.
/// @return Bitwise XOR mask.
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL maskXor(Mask4FArg lhs, Mask4FArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_xor_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_v128_xor(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return veorq_u32(lhs, rhs);
#else
    return Mask4F{ lhs.x ^ rhs.x, lhs.y ^ rhs.y, lhs.z ^ rhs.z, lhs.w ^ rhs.w };
#endif
}

/// @brief Computes per-lane bitwise NOT (`~input`) of a `Mask4F` mask.
/// @param[in] input Input mask.
/// @return Bitwise inverted mask.
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL maskNot(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128i allOnes = _mm_set1_epi32(-1);
    return _mm_andnot_ps(input, _mm_castsi128_ps(allOnes));
#elif GP_WASM128_INTRINSICS
    return wasm_v128_not(input);
#elif GP_NEON_INTRINSICS
    return vmvnq_u32(input);
#else
    return Mask4F{ ~input.x, ~input.y, ~input.z, ~input.w };
#endif
}

}   // namespace gp::simd
