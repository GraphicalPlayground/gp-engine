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

/// @brief Returns the `[x]` (lane 0) 32-bit bitmask of a `Mask4I`.
/// @param[in] input Input integer mask.
/// @return Lane 0 value (`~0u` if true, `0u` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL maskGetX(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return static_cast<gp::UInt32>(_mm_cvtsi128_si32(input));
#elif GP_WASM128_INTRINSICS
    return wasm_u32x4_extract_lane(detail::unwrapMask4I(input), 0);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u32(detail::unwrapMask4I(input), 0);
#else
    return input.x;
#endif
}

/// @brief Returns the `[y]` (lane 1) 32-bit bitmask of a `Mask4I`.
/// @param[in] input Input integer mask.
/// @return Lane 1 value (`~0u` if true, `0u` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL maskGetY(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return static_cast<gp::UInt32>(_mm_cvtsi128_si32(_mm_shuffle_epi32(input, _MM_SHUFFLE(1, 1, 1, 1))));
#elif GP_WASM128_INTRINSICS
    return wasm_u32x4_extract_lane(detail::unwrapMask4I(input), 1);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u32(detail::unwrapMask4I(input), 1);
#else
    return input.y;
#endif
}

/// @brief Returns the `[z]` (lane 2) 32-bit bitmask of a `Mask4I`.
/// @param[in] input Input integer mask.
/// @return Lane 2 value (`~0u` if true, `0u` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL maskGetZ(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return static_cast<gp::UInt32>(_mm_cvtsi128_si32(_mm_shuffle_epi32(input, _MM_SHUFFLE(2, 2, 2, 2))));
#elif GP_WASM128_INTRINSICS
    return wasm_u32x4_extract_lane(detail::unwrapMask4I(input), 2);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u32(detail::unwrapMask4I(input), 2);
#else
    return input.z;
#endif
}

/// @brief Returns the `[w]` (lane 3) 32-bit bitmask of a `Mask4I`.
/// @param[in] input Input integer mask.
/// @return Lane 3 value (`~0u` if true, `0u` if false).
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL maskGetW(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return static_cast<gp::UInt32>(_mm_cvtsi128_si32(_mm_shuffle_epi32(input, _MM_SHUFFLE(3, 3, 3, 3))));
#elif GP_WASM128_INTRINSICS
    return wasm_u32x4_extract_lane(detail::unwrapMask4I(input), 3);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u32(detail::unwrapMask4I(input), 3);
#else
    return input.w;
#endif
}

/// @brief Extracts a compile-time selected lane from a `Mask4I`.
/// @tparam InComponent Compile-time lane selector (`Component4::X` through `Component4::W`).
/// @param[in] input Input integer mask.
/// @return Selected 32-bit lane mask.
template <Component4 InComponent>
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL maskGet(Mask4IArg input) noexcept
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

/// @brief Returns true if all four `[xyzw]` lanes of a `Mask4I` are true (`~0u`).
/// @param[in] input Input integer mask.
/// @return True if all four lanes are non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllTrue(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_epi8(input) == 0xFFFF;
#elif GP_WASM128_INTRINSICS
    return wasm_i32x4_all_true(detail::unwrapMask4I(input));
#elif GP_NEON_INTRINSICS
    return vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(detail::unwrapMask4I(input))), 0) == constants::kTrueMask64;
#else
    return input.x != 0u && input.y != 0u && input.z != 0u && input.w != 0u;
#endif
}

/// @brief Returns true if both `[xy]` lanes of a `Mask4I` are true (`~0u`).
/// @param[in] input Input integer mask.
/// @return True if lanes 0 and 1 are non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllTrue2(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_epi8(input) & 0x00FF) == 0x00FF;
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(detail::unwrapMask4I(input), 0) == constants::kTrueMask64;
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u64(vreinterpretq_u64_u32(detail::unwrapMask4I(input)), 0) == constants::kTrueMask64;
#else
    return input.x != 0u && input.y != 0u;
#endif
}

/// @brief Returns true if all three `[xyz]` lanes of a `Mask4I` are true (`~0u`).
/// @param[in] input Input integer mask.
/// @return True if lanes 0, 1, and 2 are non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllTrue3(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_epi8(input) & 0x0FFF) == 0x0FFF;
#elif GP_WASM128_INTRINSICS
    return (wasm_i32x4_bitmask(detail::unwrapMask4I(input)) & 0x07) == 0x07;
#elif GP_NEON_INTRINSICS
    return (vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(detail::unwrapMask4I(input))), 0) & 0x0000FFFFFFFFFFFFull) ==
           0x0000FFFFFFFFFFFFull;
#else
    return input.x != 0u && input.y != 0u && input.z != 0u;
#endif
}

/// @brief Returns true if any `[xyzw]` lane of a `Mask4I` is true (`~0u`).
/// @param[in] input Input integer mask.
/// @return True if at least one lane is non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyTrue(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_epi8(input) != 0;
#elif GP_WASM128_INTRINSICS
    return wasm_v128_any_true(detail::unwrapMask4I(input));
#elif GP_NEON_INTRINSICS
    return vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(detail::unwrapMask4I(input))), 0) != 0ull;
#else
    return input.x != 0u || input.y != 0u || input.z != 0u || input.w != 0u;
#endif
}

/// @brief Returns true if either `[xy]` lane of a `Mask4I` is true (`~0u`).
/// @param[in] input Input integer mask.
/// @return True if lane 0 or lane 1 is non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyTrue2(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_epi8(input) & 0x00FF) != 0;
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(detail::unwrapMask4I(input), 0) != 0ull;
#elif GP_NEON_INTRINSICS
    return vgetq_lane_u64(vreinterpretq_u64_u32(detail::unwrapMask4I(input)), 0) != 0ull;
#else
    return input.x != 0u || input.y != 0u;
#endif
}

/// @brief Returns true if any `[xyz]` lane of a `Mask4I` is true (`~0u`).
/// @param[in] input Input integer mask.
/// @return True if lane 0, 1, or 2 is non-zero; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyTrue3(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_epi8(input) & 0x0FFF) != 0;
#elif GP_WASM128_INTRINSICS
    return (wasm_i32x4_bitmask(detail::unwrapMask4I(input)) & 0x07) != 0;
#elif GP_NEON_INTRINSICS
    return (vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(detail::unwrapMask4I(input))), 0) & 0x0000FFFFFFFFFFFFull) !=
           0ull;
#else
    return input.x != 0u || input.y != 0u || input.z != 0u;
#endif
}

/// @brief Returns true if all four `[xyzw]` lanes of two `Mask4I` values are equal.
/// @param[in] lhs First integer mask.
/// @param[in] rhs Second integer mask.
/// @return True if all four lanes match; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllEqual(Mask4IArg lhs, Mask4IArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_epi8(_mm_cmpeq_epi32(lhs, rhs)) == 0xFFFF;
#elif GP_WASM128_INTRINSICS
    return wasm_i32x4_all_true(wasm_i32x4_eq(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs)));
#elif GP_NEON_INTRINSICS
    const uint32x4_t eq = vceqq_u32(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs));
    return vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(eq)), 0) == constants::kTrueMask64;
#else
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z && lhs.w == rhs.w;
#endif
}

/// @brief Returns true if both `[xy]` lanes of two `Mask4I` values are equal.
/// @param[in] lhs First integer mask.
/// @param[in] rhs Second integer mask.
/// @return True if lanes 0 and 1 match; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllEqual2(Mask4IArg lhs, Mask4IArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_epi8(_mm_cmpeq_epi32(lhs, rhs)) & 0x00FF) == 0x00FF;
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(wasm_i32x4_eq(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs)), 0) ==
           constants::kTrueMask64;
#elif GP_NEON_INTRINSICS
    const uint32x2_t eq = vceq_u32(vget_low_u32(detail::unwrapMask4I(lhs)), vget_low_u32(detail::unwrapMask4I(rhs)));
    return vget_lane_u64(vreinterpret_u64_u32(eq), 0) == constants::kTrueMask64;
#else
    return lhs.x == rhs.x && lhs.y == rhs.y;
#endif
}

/// @brief Returns true if all three `[xyz]` lanes of two `Mask4I` values are equal.
/// @param[in] lhs First integer mask.
/// @param[in] rhs Second integer mask.
/// @return True if lanes 0, 1, and 2 match; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAllEqual3(Mask4IArg lhs, Mask4IArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_epi8(_mm_cmpeq_epi32(lhs, rhs)) & 0x0FFF) == 0x0FFF;
#elif GP_WASM128_INTRINSICS
    return (wasm_i32x4_bitmask(wasm_i32x4_eq(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs))) & 0x07) == 0x07;
#elif GP_NEON_INTRINSICS
    const uint32x4_t eq = vceqq_u32(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs));
    return (vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(eq)), 0) & 0x0000FFFFFFFFFFFFull) == 0x0000FFFFFFFFFFFFull;
#else
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z;
#endif
}

/// @brief Returns true if any `[xyzw]` lane of two `Mask4I` values is equal.
/// @param[in] lhs First integer mask.
/// @param[in] rhs Second integer mask.
/// @return True if at least one lane matches; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyEqual(Mask4IArg lhs, Mask4IArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_epi8(_mm_cmpeq_epi32(lhs, rhs)) != 0;
#elif GP_WASM128_INTRINSICS
    return wasm_v128_any_true(wasm_i32x4_eq(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs)));
#elif GP_NEON_INTRINSICS
    const uint32x4_t eq = vceqq_u32(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs));
    return vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(eq)), 0) != 0ull;
#else
    return lhs.x == rhs.x || lhs.y == rhs.y || lhs.z == rhs.z || lhs.w == rhs.w;
#endif
}

/// @brief Returns true if either `[xy]` lane of two `Mask4I` values is equal.
/// @param[in] lhs First integer mask.
/// @param[in] rhs Second integer mask.
/// @return True if lane 0 or lane 1 matches; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyEqual2(Mask4IArg lhs, Mask4IArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_epi8(_mm_cmpeq_epi32(lhs, rhs)) & 0x00FF) != 0;
#elif GP_WASM128_INTRINSICS
    return wasm_u64x2_extract_lane(wasm_i32x4_eq(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs)), 0) != 0ull;
#elif GP_NEON_INTRINSICS
    const uint32x2_t eq = vceq_u32(vget_low_u32(detail::unwrapMask4I(lhs)), vget_low_u32(detail::unwrapMask4I(rhs)));
    return vget_lane_u64(vreinterpret_u64_u32(eq), 0) != 0ull;
#else
    return lhs.x == rhs.x || lhs.y == rhs.y;
#endif
}

/// @brief Returns true if any `[xyz]` lane of two `Mask4I` values is equal.
/// @param[in] lhs First integer mask.
/// @param[in] rhs Second integer mask.
/// @return True if lane 0, 1, or 2 matches; false otherwise.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL maskAnyEqual3(Mask4IArg lhs, Mask4IArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return (_mm_movemask_epi8(_mm_cmpeq_epi32(lhs, rhs)) & 0x0FFF) != 0;
#elif GP_WASM128_INTRINSICS
    return (wasm_i32x4_bitmask(wasm_i32x4_eq(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs))) & 0x07) != 0;
#elif GP_NEON_INTRINSICS
    const uint32x4_t eq = vceqq_u32(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs));
    return (vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(eq)), 0) & 0x0000FFFFFFFFFFFFull) != 0ull;
#else
    return lhs.x == rhs.x || lhs.y == rhs.y || lhs.z == rhs.z;
#endif
}

/// @brief Computes per-lane bitwise AND (`lhs & rhs`) of two `Mask4I` masks.
/// @param[in] lhs First integer mask.
/// @param[in] rhs Second integer mask.
/// @return Bitwise AND integer mask.
[[nodiscard]] GP_FORCEINLINE Mask4I GP_SIMD_CALL maskAnd(Mask4IArg lhs, Mask4IArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_and_si128(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return detail::wrapMask4I(wasm_v128_and(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs)));
#elif GP_NEON_INTRINSICS
    return detail::wrapMask4I(vandq_u32(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs)));
#else
    return Mask4I{ lhs.x & rhs.x, lhs.y & rhs.y, lhs.z & rhs.z, lhs.w & rhs.w };
#endif
}

/// @brief Computes per-lane bitwise OR (`lhs | rhs`) of two `Mask4I` masks.
/// @param[in] lhs First integer mask.
/// @param[in] rhs Second integer mask.
/// @return Bitwise OR integer mask.
[[nodiscard]] GP_FORCEINLINE Mask4I GP_SIMD_CALL maskOr(Mask4IArg lhs, Mask4IArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_or_si128(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return detail::wrapMask4I(wasm_v128_or(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs)));
#elif GP_NEON_INTRINSICS
    return detail::wrapMask4I(vorrq_u32(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs)));
#else
    return Mask4I{ lhs.x | rhs.x, lhs.y | rhs.y, lhs.z | rhs.z, lhs.w | rhs.w };
#endif
}

/// @brief Computes per-lane bitwise XOR (`lhs ^ rhs`) of two `Mask4I` masks.
/// @param[in] lhs First integer mask.
/// @param[in] rhs Second integer mask.
/// @return Bitwise XOR integer mask.
[[nodiscard]] GP_FORCEINLINE Mask4I GP_SIMD_CALL maskXor(Mask4IArg lhs, Mask4IArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_xor_si128(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return detail::wrapMask4I(wasm_v128_xor(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs)));
#elif GP_NEON_INTRINSICS
    return detail::wrapMask4I(veorq_u32(detail::unwrapMask4I(lhs), detail::unwrapMask4I(rhs)));
#else
    return Mask4I{ lhs.x ^ rhs.x, lhs.y ^ rhs.y, lhs.z ^ rhs.z, lhs.w ^ rhs.w };
#endif
}

/// @brief Computes per-lane bitwise NOT (`~input`) of a `Mask4I` mask.
/// @param[in] input Input integer mask.
/// @return Bitwise inverted integer mask.
[[nodiscard]] GP_FORCEINLINE Mask4I GP_SIMD_CALL maskNot(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128i allOnes = _mm_set1_epi32(-1);
    return _mm_andnot_si128(input, allOnes);
#elif GP_WASM128_INTRINSICS
    return detail::wrapMask4I(wasm_v128_not(detail::unwrapMask4I(input)));
#elif GP_NEON_INTRINSICS
    return detail::wrapMask4I(vmvnq_u32(detail::unwrapMask4I(input)));
#else
    return Mask4I{ ~input.x, ~input.y, ~input.z, ~input.w };
#endif
}

}   // namespace gp::simd
