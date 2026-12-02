// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/base/Bitwise.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdMemory.hpp"   // IWYU pragma: keep

namespace gp::simd
{

#if GP_SSE2_INTRINSICS

/// @brief 16-lane signed byte SIMD group register (SSE2).
using ByteGroup = __m128i;

/// @brief Compact lane bitmask type for `ByteGroup` (1 bit per lane in bits `[0..15]`).
using ByteGroupMaskType = gp::UInt32;

/// @brief Number of byte lanes processed in parallel by `ByteGroup`.
inline constexpr gp::USize kByteGroupWidth = 16u;

/// @brief Log2 bit stride per lane inside `ByteGroupMaskType` (`0` = 1 bit per lane).
inline constexpr gp::UInt32 kByteGroupMaskShift = 0u;

#elif GP_WASM128_INTRINSICS

/// @brief 16-lane signed byte SIMD group register (WASM SIMD128).
using ByteGroup = v128_t;

/// @brief Compact lane bitmask type for `ByteGroup` (1 bit per lane in bits `[0..15]`).
using ByteGroupMaskType = gp::UInt32;

/// @brief Number of byte lanes processed in parallel by `ByteGroup`.
inline constexpr gp::USize kByteGroupWidth = 16u;

/// @brief Log2 bit stride per lane inside `ByteGroupMaskType` (`0` = 1 bit per lane).
inline constexpr gp::UInt32 kByteGroupMaskShift = 0u;

#elif GP_NEON_INTRINSICS

/// @brief 8-lane signed byte SIMD group register (ARM NEON).
using ByteGroup = int8x8_t;

/// @brief Compact lane bitmask type for `ByteGroup` (8 bits per lane, MSB of each byte).
using ByteGroupMaskType = gp::UInt64;

/// @brief Number of byte lanes processed in parallel by `ByteGroup`.
inline constexpr gp::USize kByteGroupWidth = 8u;

/// @brief Log2 bit stride per lane inside `ByteGroupMaskType` (`3` = 8 bits per lane).
inline constexpr gp::UInt32 kByteGroupMaskShift = 3u;

#else

/// @brief 8-lane signed byte SWAR register (portable scalar fallback).
using ByteGroup = gp::UInt64;

/// @brief Compact lane bitmask type for `ByteGroup` (8 bits per lane, MSB of each byte).
using ByteGroupMaskType = gp::UInt64;

/// @brief Number of byte lanes processed in parallel by `ByteGroup`.
inline constexpr gp::USize kByteGroupWidth = 8u;

/// @brief Log2 bit stride per lane inside `ByteGroupMaskType` (`3` = 8 bits per lane).
inline constexpr gp::UInt32 kByteGroupMaskShift = 3u;

#endif

namespace detail
{

inline constexpr gp::UInt64 kByteGroupMsbs64 = 0x8080808080808080ULL;
inline constexpr gp::UInt64 kByteGroupLow764 = 0x7F7F7F7F7F7F7F7FULL;
inline constexpr gp::UInt64 kByteGroupLsbs64 = 0x0101010101010101ULL;

}   // namespace detail

/// @brief Unaligned load of `kByteGroupWidth` consecutive signed bytes into a `ByteGroup`.
/// @param[in] ptr Pointer to at least `kByteGroupWidth` readable `gp::Int8` bytes.
/// @return Loaded SIMD `ByteGroup`.
[[nodiscard]] GP_FORCEINLINE ByteGroup GP_SIMD_CALL byteGroupLoad(const gp::Int8* const ptr) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr));
#elif GP_WASM128_INTRINSICS
    return wasm_v128_load(ptr);
#elif GP_NEON_INTRINSICS
    return vld1_s8(ptr);
#else
    return unalignedLoad<gp::UInt64>(ptr);
#endif
}

/// @brief Unaligned store of `kByteGroupWidth` signed bytes from a `ByteGroup` to memory.
/// @param[in] group Source SIMD `ByteGroup`.
/// @param[out] dst Destination pointer to at least `kByteGroupWidth` writable `gp::Int8` bytes.
GP_FORCEINLINE void GP_SIMD_CALL byteGroupStore(const ByteGroup group, gp::Int8* const dst) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst), group);
#elif GP_WASM128_INTRINSICS
    wasm_v128_store(dst, group);
#elif GP_NEON_INTRINSICS
    vst1_s8(dst, group);
#else
    unalignedStore<gp::UInt64>(dst, group);
#endif
}

/// @brief Broadcasts a single signed byte `value` across all lanes of a `ByteGroup`.
/// @param[in] value Signed 8-bit value to replicate.
/// @return `ByteGroup` with every lane equal to `value`.
[[nodiscard]] GP_FORCEINLINE ByteGroup GP_SIMD_CALL byteGroupSet1(const gp::Int8 value) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_set1_epi8(static_cast<char>(value));
#elif GP_WASM128_INTRINSICS
    return wasm_i8x16_splat(value);
#elif GP_NEON_INTRINSICS
    return vdup_n_s8(value);
#else
    return detail::kByteGroupLsbs64 * static_cast<gp::UInt8>(value);
#endif
}

/// @brief Matches every lane equal to `value` (`lane == value`).
/// @param[in] group Input SIMD byte group.
/// @param[in] value Target signed byte to compare against.
/// @return Lane bitmask with matched lanes set.
[[nodiscard]] GP_FORCEINLINE ByteGroupMaskType GP_SIMD_CALL
    byteGroupMatchEqual(const ByteGroup group, const gp::Int8 value) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128i target = _mm_set1_epi8(static_cast<char>(value));
    const __m128i cmp = _mm_cmpeq_epi8(group, target);
    return static_cast<gp::UInt32>(_mm_movemask_epi8(cmp));
#elif GP_WASM128_INTRINSICS
    const v128_t cmp = wasm_i8x16_eq(group, wasm_i8x16_splat(value));
    return static_cast<gp::UInt32>(wasm_i8x16_bitmask(cmp));
#elif GP_NEON_INTRINSICS
    const uint8x8_t cmp = vceq_s8(group, vdup_n_s8(value));
    return vget_lane_u64(vreinterpret_u64_u8(cmp), 0) & detail::kByteGroupMsbs64;
#else
    const gp::UInt64 broadcast = detail::kByteGroupLsbs64 * static_cast<gp::UInt8>(value);
    const gp::UInt64 diff = group ^ broadcast;
    const gp::UInt64 low7Sum = (diff & detail::kByteGroupLow764) + detail::kByteGroupLow764;
    return ~(low7Sum | diff | detail::kByteGroupLow764);
#endif
}

/// @brief Matches every lane strictly less than `value` using signed 8-bit comparison (`lane < value`).
/// @param[in] group Input SIMD byte group.
/// @param[in] value Signed 8-bit upper threshold.
/// @return Lane bitmask with matched lanes set.
[[nodiscard]] GP_FORCEINLINE ByteGroupMaskType GP_SIMD_CALL
    byteGroupMatchLessThan(const ByteGroup group, const gp::Int8 value) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128i threshold = _mm_set1_epi8(static_cast<char>(value));
    const __m128i cmp = _mm_cmpgt_epi8(threshold, group);
    return static_cast<gp::UInt32>(_mm_movemask_epi8(cmp));
#elif GP_WASM128_INTRINSICS
    const v128_t cmp = wasm_i8x16_lt(group, wasm_i8x16_splat(value));
    return static_cast<gp::UInt32>(wasm_i8x16_bitmask(cmp));
#elif GP_NEON_INTRINSICS
    const uint8x8_t cmp = vclt_s8(group, vdup_n_s8(value));
    return vget_lane_u64(vreinterpret_u64_u8(cmp), 0) & detail::kByteGroupMsbs64;
#else
    // Signed less-than via bias by 0x80 (maps [-128..127] -> [0..255] unsigned)
    const gp::UInt64 uGroup = group ^ detail::kByteGroupMsbs64;
    const gp::UInt64 uVal = (detail::kByteGroupLsbs64 * static_cast<gp::UInt8>(value)) ^ detail::kByteGroupMsbs64;
    const gp::UInt64 highSet = detail::kByteGroupMsbs64;
    const gp::UInt64 borrow =
        ((~uGroup & uVal) | ((~(uGroup ^ uVal)) & ((uGroup | highSet) - (uVal & detail::kByteGroupLow764))));
    return borrow & detail::kByteGroupMsbs64;
#endif
}

/// @brief Matches every lane that is non-negative (`lane >= 0`, i.e., sign bit is 0).
/// @param[in] group Input SIMD byte group.
/// @return Lane bitmask with non-negative lanes set.
[[nodiscard]] GP_FORCEINLINE ByteGroupMaskType GP_SIMD_CALL byteGroupMatchNonNegative(const ByteGroup group) noexcept
{
#if GP_SSE2_INTRINSICS
    const gp::UInt32 highBits = static_cast<gp::UInt32>(_mm_movemask_epi8(group));
    return (~highBits) & 0xFFFFu;
#elif GP_WASM128_INTRINSICS
    const gp::UInt32 highBits = static_cast<gp::UInt32>(wasm_i8x16_bitmask(group));
    return (~highBits) & 0xFFFFu;
#elif GP_NEON_INTRINSICS
    const uint8x8_t cmp = vcge_s8(group, vdup_n_s8(0));
    return vget_lane_u64(vreinterpret_u64_u8(cmp), 0) & detail::kByteGroupMsbs64;
#else
    return (~group) & detail::kByteGroupMsbs64;
#endif
}

/// @brief Replaces each negative lane (`lane < 0`) with `ifNegative` and each non-negative lane (`lane >= 0`) with
///        `ifNonNegative`.
/// @param[in] group Input SIMD byte group.
/// @param[in] ifNegative Replacement byte for lanes with sign bit 1 (`lane < 0`).
/// @param[in] ifNonNegative Replacement byte for lanes with sign bit 0 (`lane >= 0`).
/// @return Transformed `ByteGroup`.
[[nodiscard]] GP_FORCEINLINE ByteGroup GP_SIMD_CALL
    byteGroupSelectNegative(const ByteGroup group, const gp::Int8 ifNegative, const gp::Int8 ifNonNegative) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128i zero = _mm_setzero_si128();
    const __m128i isNeg = _mm_cmpgt_epi8(zero, group);
    const __m128i negVec = _mm_set1_epi8(static_cast<char>(ifNegative));
    const __m128i nonNegVec = _mm_set1_epi8(static_cast<char>(ifNonNegative));
    return _mm_or_si128(_mm_and_si128(isNeg, negVec), _mm_andnot_si128(isNeg, nonNegVec));
#elif GP_WASM128_INTRINSICS
    const v128_t isNeg = wasm_i8x16_lt(group, wasm_i8x16_splat(0));
    return wasm_v128_bitselect(wasm_i8x16_splat(ifNegative), wasm_i8x16_splat(ifNonNegative), isNeg);
#elif GP_NEON_INTRINSICS
    const uint8x8_t isNeg = vclt_s8(group, vdup_n_s8(0));
    return vbsl_s8(isNeg, vdup_n_s8(ifNegative), vdup_n_s8(ifNonNegative));
#else
    const gp::UInt64 negMask = ((group & detail::kByteGroupMsbs64) >> 7u) * 0xFFULL;
    const gp::UInt64 negFill = detail::kByteGroupLsbs64 * static_cast<gp::UInt8>(ifNegative);
    const gp::UInt64 nonNegFill = detail::kByteGroupLsbs64 * static_cast<gp::UInt8>(ifNonNegative);
    return (negMask & negFill) | ((~negMask) & nonNegFill);
#endif
}

/// @brief Counts leading consecutive set lanes starting from lane 0 in a `ByteGroupMaskType`.
/// @param[in] mask Lane bitmask produced by `byteGroupMatch*`.
/// @return Count of leading matched lanes in `[0, kByteGroupWidth]`.
[[nodiscard]] GP_FORCEINLINE gp::UInt32 GP_SIMD_CALL byteGroupCountLeadingMatches(const ByteGroupMaskType mask) noexcept
{
#if GP_SSE2_INTRINSICS || GP_WASM128_INTRINSICS
    const gp::UInt32 stopMask = ((~mask) & 0xFFFFu) | 0x10000u;
    return static_cast<gp::UInt32>(gp::math::countTrailingZeros(stopMask));
#else
    const gp::UInt64 stopMask = (~mask) & detail::kByteGroupMsbs64;
    if (stopMask == 0ULL)
    {
        return 8u;
    }
    return static_cast<gp::UInt32>(gp::math::countTrailingZeros(stopMask)) >> 3u;
#endif
}

}   // namespace gp::simd
