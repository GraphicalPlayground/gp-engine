// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdConstants.hpp"
#include "maths/simd/SimdTypes.hpp"

namespace gp::simd
{

namespace detail
{

#if GP_NEON_INTRINSICS

[[nodiscard]] GP_FORCEINLINE uint32x4_t GP_SIMD_CALL castToU32(const uint32x4_t value) noexcept
{
    return value;
}

[[nodiscard]] GP_FORCEINLINE uint32x2_t GP_SIMD_CALL castToU32(const uint32x2_t value) noexcept
{
    return value;
}

    #if !GP_COMPILER_MSVC
[[nodiscard]] GP_FORCEINLINE uint32x4_t GP_SIMD_CALL castToU32(const float32x4_t value) noexcept
{
    return vreinterpretq_u32_f32(value);
}

[[nodiscard]] GP_FORCEINLINE uint32x2_t GP_SIMD_CALL castToU32(const float32x2_t value) noexcept
{
    return vreinterpret_u32_f32(value);
}
    #endif

#endif

#if GP_NEON64_INTRINSICS

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask2qAllTrue(const uint64x2_t mask) noexcept
{
    return vget_lane_u64(vreinterpret_u64_u32(vmovn_u64(mask)), 0) == constants::kTrueMask64;
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask2qAnyTrue(const uint64x2_t mask) noexcept
{
    return vget_lane_u64(vreinterpret_u64_u32(vmovn_u64(mask)), 0) != 0ull;
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask4qAllTrue(const uint64x2_t maskXY, const uint64x2_t maskZW) noexcept
{
    return mask2qAllTrue(vandq_u64(maskXY, maskZW));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask4qAllTrue3(const uint64x2_t maskXY, const uint64x2_t maskZW) noexcept
{
    return mask2qAllTrue(vandq_u64(maskXY, vdupq_laneq_u64(maskZW, 0)));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask4qAnyTrue(const uint64x2_t maskXY, const uint64x2_t maskZW) noexcept
{
    return mask2qAnyTrue(vorrq_u64(maskXY, maskZW));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask4qAnyTrue3(const uint64x2_t maskXY, const uint64x2_t maskZW) noexcept
{
    return mask2qAnyTrue(vorrq_u64(maskXY, vdupq_laneq_u64(maskZW, 0)));
}

#elif GP_WASM128_INTRINSICS

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask2qAllTrue(const v128_t mask) noexcept
{
    return wasm_i64x2_all_true(mask);
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask2qAnyTrue(const v128_t mask) noexcept
{
    return wasm_v128_any_true(mask);
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask4qAllTrue(const v128_t maskXY, const v128_t maskZW) noexcept
{
    return mask2qAllTrue(wasm_v128_and(maskXY, maskZW));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask4qAllTrue3(const v128_t maskXY, const v128_t maskZW) noexcept
{
    return mask2qAllTrue(wasm_v128_and(maskXY, wasm_i64x2_shuffle(maskZW, maskZW, 0, 0)));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask4qAnyTrue(const v128_t maskXY, const v128_t maskZW) noexcept
{
    return mask2qAnyTrue(wasm_v128_or(maskXY, maskZW));
}

[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL mask4qAnyTrue3(const v128_t maskXY, const v128_t maskZW) noexcept
{
    return mask2qAnyTrue(wasm_v128_or(maskXY, wasm_i64x2_shuffle(maskZW, maskZW, 0, 0)));
}

#endif

/// @brief Builds a `Mask4F` from four 32-bit lane masks.
/// @param[in] x Lane 0 mask.
/// @param[in] y Lane 1 mask.
/// @param[in] z Lane 2 mask.
/// @param[in] w Lane 3 mask.
/// @return Constructed `Mask4F`.
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL
    makeMask4F(const gp::UInt32 x, const gp::UInt32 y, const gp::UInt32 z, const gp::UInt32 w) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_castsi128_ps(_mm_set_epi32(
        static_cast<gp::Int32>(w), static_cast<gp::Int32>(z), static_cast<gp::Int32>(y), static_cast<gp::Int32>(x)
    ));
#elif GP_NEON_INTRINSICS
    const uint32x2_t v0 = vcreate_u32(static_cast<gp::UInt64>(x) | (static_cast<gp::UInt64>(y) << 32u));
    const uint32x2_t v1 = vcreate_u32(static_cast<gp::UInt64>(z) | (static_cast<gp::UInt64>(w) << 32u));
    return vcombine_u32(v0, v1);
#elif GP_WASM128_INTRINSICS
    return wasm_u32x4_make(x, y, z, w);
#else
    return Mask4F{ x, y, z, w };
#endif
}

/// @brief Builds a `Mask4I` from four 32-bit lane masks.
/// @param[in] x Lane 0 mask.
/// @param[in] y Lane 1 mask.
/// @param[in] z Lane 2 mask.
/// @param[in] w Lane 3 mask.
/// @return Constructed `Mask4I`.
[[nodiscard]] GP_FORCEINLINE Mask4I GP_SIMD_CALL
    makeMask4I(const gp::UInt32 x, const gp::UInt32 y, const gp::UInt32 z, const gp::UInt32 w) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_set_epi32(
        static_cast<gp::Int32>(w), static_cast<gp::Int32>(z), static_cast<gp::Int32>(y), static_cast<gp::Int32>(x)
    );
#elif GP_NEON_INTRINSICS
    const uint32x2_t v0 = vcreate_u32(static_cast<gp::UInt64>(x) | (static_cast<gp::UInt64>(y) << 32u));
    const uint32x2_t v1 = vcreate_u32(static_cast<gp::UInt64>(z) | (static_cast<gp::UInt64>(w) << 32u));
    return wrapMask4I(vcombine_u32(v0, v1));
#elif GP_WASM128_INTRINSICS
    return wrapMask4I(wasm_u32x4_make(x, y, z, w));
#else
    return Mask4I{ x, y, z, w };
#endif
}

/// @brief Builds a `Mask4D` from four 64-bit lane masks.
/// @param[in] x Lane 0 mask.
/// @param[in] y Lane 1 mask.
/// @param[in] z Lane 2 mask.
/// @param[in] w Lane 3 mask.
/// @return Constructed `Mask4D`.
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL
    makeMask4D(const gp::UInt64 x, const gp::UInt64 y, const gp::UInt64 z, const gp::UInt64 w) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_castsi128_pd(_mm_set_epi64x(static_cast<gp::Int64>(y), static_cast<gp::Int64>(x))),
                   _mm_castsi128_pd(_mm_set_epi64x(static_cast<gp::Int64>(w), static_cast<gp::Int64>(z))) };
#elif GP_NEON64_INTRINSICS
    return Mask4D{ vcombine_u64(vcreate_u64(x), vcreate_u64(y)), vcombine_u64(vcreate_u64(z), vcreate_u64(w)) };
#elif GP_WASM128_INTRINSICS
    return Mask4D{ wasm_u64x2_make(x, y), wasm_u64x2_make(z, w) };
#else
    return Mask4D{ x, y, z, w };
#endif
}

/// @brief Builds a `Mask4Q` from four 64-bit lane masks.
/// @param[in] x Lane 0 mask.
/// @param[in] y Lane 1 mask.
/// @param[in] z Lane 2 mask.
/// @param[in] w Lane 3 mask.
/// @return Constructed `Mask4Q`.
[[nodiscard]] GP_FORCEINLINE Mask4Q GP_SIMD_CALL
    makeMask4Q(const gp::UInt64 x, const gp::UInt64 y, const gp::UInt64 z, const gp::UInt64 w) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4Q{ _mm_set_epi64x(static_cast<gp::Int64>(y), static_cast<gp::Int64>(x)),
                   _mm_set_epi64x(static_cast<gp::Int64>(w), static_cast<gp::Int64>(z)) };
#elif GP_NEON64_INTRINSICS
    return Mask4Q{ vcombine_u64(vcreate_u64(x), vcreate_u64(y)), vcombine_u64(vcreate_u64(z), vcreate_u64(w)) };
#elif GP_WASM128_INTRINSICS
    return Mask4Q{ wasm_u64x2_make(x, y), wasm_u64x2_make(z, w) };
#else
    return Mask4Q{ x, y, z, w };
#endif
}

/// @brief Coercion proxy allowing `maskSet(bool, bool, bool, bool)` to materialize any `Mask4*` type.
struct Mask4BoolSet
{
    bool x;
    bool y;
    bool z;
    bool w;

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mask4F() const noexcept
    {
        return makeMask4F(
            x ? constants::kTrueMask32 : constants::kFalseMask32,
            y ? constants::kTrueMask32 : constants::kFalseMask32,
            z ? constants::kTrueMask32 : constants::kFalseMask32,
            w ? constants::kTrueMask32 : constants::kFalseMask32
        );
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mask4I() const noexcept
    {
        return makeMask4I(
            x ? constants::kTrueMask32 : constants::kFalseMask32,
            y ? constants::kTrueMask32 : constants::kFalseMask32,
            z ? constants::kTrueMask32 : constants::kFalseMask32,
            w ? constants::kTrueMask32 : constants::kFalseMask32
        );
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mask4D() const noexcept
    {
        return makeMask4D(
            x ? constants::kTrueMask64 : constants::kFalseMask64,
            y ? constants::kTrueMask64 : constants::kFalseMask64,
            z ? constants::kTrueMask64 : constants::kFalseMask64,
            w ? constants::kTrueMask64 : constants::kFalseMask64
        );
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mask4Q() const noexcept
    {
        return makeMask4Q(
            x ? constants::kTrueMask64 : constants::kFalseMask64,
            y ? constants::kTrueMask64 : constants::kFalseMask64,
            z ? constants::kTrueMask64 : constants::kFalseMask64,
            w ? constants::kTrueMask64 : constants::kFalseMask64
        );
    }
};

/// @brief Coercion proxy allowing `maskSet(UInt32, UInt32, UInt32, UInt32)` to materialize `Mask4F` or `Mask4I`.
struct Mask4UInt32Set
{
    gp::UInt32 x;
    gp::UInt32 y;
    gp::UInt32 z;
    gp::UInt32 w;

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mask4F() const noexcept
    {
        return makeMask4F(x, y, z, w);
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mask4I() const noexcept
    {
        return makeMask4I(x, y, z, w);
    }
};

/// @brief Coercion proxy allowing `maskSet(UInt64, UInt64, UInt64, UInt64)` to materialize `Mask4D` or `Mask4Q`.
struct Mask4UInt64Set
{
    gp::UInt64 x;
    gp::UInt64 y;
    gp::UInt64 z;
    gp::UInt64 w;

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mask4D() const noexcept
    {
        return makeMask4D(x, y, z, w);
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mask4Q() const noexcept
    {
        return makeMask4Q(x, y, z, w);
    }
};

}   // namespace detail

/// @brief Creates a 4-lane SIMD mask from four boolean values (coerces to `Mask4F`, `Mask4D`, `Mask4I`, or `Mask4Q`).
/// @param[in] x Lane 0 boolean state.
/// @param[in] y Lane 1 boolean state.
/// @param[in] z Lane 2 boolean state.
/// @param[in] w Lane 3 boolean state.
/// @return Coercion proxy convertible to any `Mask4*` type.
[[nodiscard]] GP_FORCEINLINE constexpr detail::Mask4BoolSet GP_SIMD_CALL
    maskSet(const bool x, const bool y, const bool z, const bool w) noexcept
{
    return detail::Mask4BoolSet{ x, y, z, w };
}

/// @brief Creates a 4x32-bit SIMD mask from four unsigned 32-bit values (coerces to `Mask4F` or `Mask4I`).
/// @param[in] x Lane 0 bit pattern (`~0u` or `0u`).
/// @param[in] y Lane 1 bit pattern (`~0u` or `0u`).
/// @param[in] z Lane 2 bit pattern (`~0u` or `0u`).
/// @param[in] w Lane 3 bit pattern (`~0u` or `0u`).
/// @return Coercion proxy convertible to `Mask4F` or `Mask4I`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::Mask4UInt32Set GP_SIMD_CALL
    maskSet(const gp::UInt32 x, const gp::UInt32 y, const gp::UInt32 z, const gp::UInt32 w) noexcept
{
    return detail::Mask4UInt32Set{ x, y, z, w };
}

/// @brief Creates a 4x64-bit SIMD mask from four unsigned 64-bit values (coerces to `Mask4D` or `Mask4Q`).
/// @param[in] x Lane 0 bit pattern (`~0ull` or `0ull`).
/// @param[in] y Lane 1 bit pattern (`~0ull` or `0ull`).
/// @param[in] z Lane 2 bit pattern (`~0ull` or `0ull`).
/// @param[in] w Lane 3 bit pattern (`~0ull` or `0ull`).
/// @return Coercion proxy convertible to `Mask4D` or `Mask4Q`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::Mask4UInt64Set GP_SIMD_CALL
    maskSet(const gp::UInt64 x, const gp::UInt64 y, const gp::UInt64 z, const gp::UInt64 w) noexcept
{
    return detail::Mask4UInt64Set{ x, y, z, w };
}

/// @brief Creates a 4-lane SIMD mask with all four lanes set to true (`~0`).
/// @return Coercion proxy convertible to any `Mask4*` type.
[[nodiscard]] GP_FORCEINLINE constexpr detail::Mask4BoolSet GP_SIMD_CALL maskTrue() noexcept
{
    return detail::Mask4BoolSet{ true, true, true, true };
}

/// @brief Creates a 4-lane SIMD mask with all four lanes set to false (`0`).
/// @return Coercion proxy convertible to any `Mask4*` type.
[[nodiscard]] GP_FORCEINLINE constexpr detail::Mask4BoolSet GP_SIMD_CALL maskFalse() noexcept
{
    return detail::Mask4BoolSet{ false, false, false, false };
}

/// @brief Reinterprets a `Mask4F` bit pattern as a `Mask4I` with zero instruction cost.
/// @param[in] input Source single-precision float mask.
/// @return Equivalent 4x32-bit integer mask.
[[nodiscard]] GP_FORCEINLINE Mask4I GP_SIMD_CALL maskToMask4I(Mask4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_castps_si128(input);
#elif GP_NEON_INTRINSICS
    return detail::wrapMask4I(input);
#elif GP_WASM128_INTRINSICS
    return detail::wrapMask4I(input);
#else
    return Mask4I{ input.x, input.y, input.z, input.w };
#endif
}

/// @brief Reinterprets a `Mask4I` bit pattern as a `Mask4F` with zero instruction cost.
/// @param[in] input Source 4x32-bit integer mask.
/// @return Equivalent single-precision float mask.
[[nodiscard]] GP_FORCEINLINE Mask4F GP_SIMD_CALL maskToMask4F(Mask4IArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_castsi128_ps(input);
#elif GP_NEON_INTRINSICS
    return detail::unwrapMask4I(input);
#elif GP_WASM128_INTRINSICS
    return detail::unwrapMask4I(input);
#else
    return Mask4F{ input.x, input.y, input.z, input.w };
#endif
}

/// @brief Reinterprets a `Mask4D` bit pattern as a `Mask4Q` with zero instruction cost.
/// @param[in] input Source double-precision float mask.
/// @return Equivalent 4x64-bit integer mask.
[[nodiscard]] GP_FORCEINLINE Mask4Q GP_SIMD_CALL maskToMask4Q(Mask4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4Q{ _mm_castpd_si128(input.xy), _mm_castpd_si128(input.zw) };
#elif GP_NEON64_INTRINSICS || GP_WASM128_INTRINSICS
    return Mask4Q{ input.xy, input.zw };
#else
    return Mask4Q{ input.x, input.y, input.z, input.w };
#endif
}

/// @brief Reinterprets a `Mask4Q` bit pattern as a `Mask4D` with zero instruction cost.
/// @param[in] input Source 4x64-bit integer mask.
/// @return Equivalent double-precision float mask.
[[nodiscard]] GP_FORCEINLINE Mask4D GP_SIMD_CALL maskToMask4D(Mask4QArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return Mask4D{ _mm_castsi128_pd(input.xy), _mm_castsi128_pd(input.zw) };
#elif GP_NEON64_INTRINSICS || GP_WASM128_INTRINSICS
    return Mask4D{ input.xy, input.zw };
#else
    return Mask4D{ input.x, input.y, input.z, input.w };
#endif
}

}   // namespace gp::simd
