// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/scalar/ScalarD.hpp"   // IWYU pragma: keep
#include "maths/simd/scalar/ScalarF.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdConstants.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdMemory.hpp"
#include "maths/simd/SimdTypes.hpp"
#include <cstring>   // IWYU pragma: keep
#include <utility>

namespace gp::simd
{

/// @brief Creates a `Vector4F` from four single-precision components.
/// @param[in] x The `[x]` component.
/// @param[in] y The `[y]` component.
/// @param[in] z The `[z]` component.
/// @param[in] w The `[w]` component.
/// @return Constructed `Vector4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorSet(const gp::Float32 x, const gp::Float32 y, const gp::Float32 z, const gp::Float32 w) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_set_ps(w, z, y, x);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_make(x, y, z, w);
#elif GP_NEON_INTRINSICS
    const float32x2_t v0 = vset_lane_f32(y, vmov_n_f32(x), 1);
    const float32x2_t v1 = vset_lane_f32(w, vmov_n_f32(z), 1);
    return vcombine_f32(v0, v1);
#else
    return Vector4F{ x, y, z, w };
#endif
}

/// @brief Creates a `Vector4F` from `[x, y, z]` with `[w]` set to `0.0f`.
/// @param[in] x The `[x]` component.
/// @param[in] y The `[y]` component.
/// @param[in] z The `[z]` component.
/// @return Constructed `Vector4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorSet(const gp::Float32 x, const gp::Float32 y, const gp::Float32 z) noexcept
{
    return vectorSet(x, y, z, 0.0f);
}

/// @brief Splat-broadcasts a single `Float32` into all four lanes of a `Vector4F`.
/// @param[in] xyzw Value replicated across `[x, y, z, w]`.
/// @return Constructed `Vector4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSet(const gp::Float32 xyzw) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_set_ps1(xyzw);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_splat(xyzw);
#elif GP_NEON_INTRINSICS
    return vdupq_n_f32(xyzw);
#else
    return Vector4F{ xyzw, xyzw, xyzw, xyzw };
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Creates a `Vector4F` from four `ScalarF` lanes.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL
    vectorSet(ScalarFArg x, ScalarFArg y, ScalarFArg z, ScalarFArg w) noexcept
{
    const __m128 xy = _mm_unpacklo_ps(x.value, y.value);
    const __m128 zw = _mm_unpacklo_ps(z.value, w.value);
    return _mm_shuffle_ps(xy, zw, _MM_SHUFFLE(1, 0, 1, 0));
}

/// @brief Creates a `Vector4F` from three `ScalarF` lanes with `[w] = 0.0f`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSet(ScalarFArg x, ScalarFArg y, ScalarFArg z) noexcept
{
    const __m128 xy = _mm_unpacklo_ps(x.value, y.value);
    const __m128 zw = _mm_unpacklo_ps(z.value, _mm_setzero_ps());
    return _mm_shuffle_ps(xy, zw, _MM_SHUFFLE(1, 0, 1, 0));
}

/// @brief Broadcasts a `ScalarF` across all four lanes of a `Vector4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorSet(ScalarFArg xyzw) noexcept
{
    return _mm_shuffle_ps(xyzw.value, xyzw.value, _MM_SHUFFLE(0, 0, 0, 0));
}
#endif

/// @brief Creates a `Vector4D` from four double-precision components.
/// @param[in] x The `[x]` component.
/// @param[in] y The `[y]` component.
/// @param[in] z The `[z]` component.
/// @param[in] w The `[w]` component.
/// @return Constructed `Vector4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorSet(const gp::Float64 x, const gp::Float64 y, const gp::Float64 z, const gp::Float64 w) noexcept
{
#if GP_SSE2_INTRINSICS
    return Vector4D{ _mm_set_pd(y, x), _mm_set_pd(w, z) };
#elif GP_WASM128_INTRINSICS
    return Vector4D{ wasm_f64x2_make(x, y), wasm_f64x2_make(z, w) };
#elif GP_NEON64_INTRINSICS
    return Vector4D{ vcombine_f64(vdup_n_f64(x), vdup_n_f64(y)), vcombine_f64(vdup_n_f64(z), vdup_n_f64(w)) };
#else
    return Vector4D{ x, y, z, w };
#endif
}

/// @brief Creates a `Vector4D` from `[x, y, z]` with `[w]` set to `0.0`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorSet(const gp::Float64 x, const gp::Float64 y, const gp::Float64 z) noexcept
{
    return vectorSet(x, y, z, 0.0);
}

/// @brief Splat-broadcasts a single `Float64` into all four lanes of a `Vector4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSet(const gp::Float64 xyzw) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d splat = _mm_set1_pd(xyzw);
    return Vector4D{ splat, splat };
#elif GP_WASM128_INTRINSICS
    const v128_t splat = wasm_f64x2_splat(xyzw);
    return Vector4D{ splat, splat };
#elif GP_NEON64_INTRINSICS
    const float64x2_t splat = vdupq_n_f64(xyzw);
    return Vector4D{ splat, splat };
#else
    return Vector4D{ xyzw, xyzw, xyzw, xyzw };
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Creates a `Vector4D` from four `ScalarD` lanes.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL
    vectorSet(ScalarDArg x, ScalarDArg y, ScalarDArg z, ScalarDArg w) noexcept
{
    return Vector4D{ _mm_unpacklo_pd(x.value, y.value), _mm_unpacklo_pd(z.value, w.value) };
}

/// @brief Creates a `Vector4D` from three `ScalarD` lanes with `[w] = 0.0`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSet(ScalarDArg x, ScalarDArg y, ScalarDArg z) noexcept
{
    return Vector4D{ _mm_unpacklo_pd(x.value, y.value), _mm_unpacklo_pd(z.value, _mm_setzero_pd()) };
}

/// @brief Broadcasts a `ScalarD` across all four lanes of a `Vector4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorSet(ScalarDArg xyzw) noexcept
{
    const __m128d splat = _mm_shuffle_pd(xyzw.value, xyzw.value, 0);
    return Vector4D{ splat, splat };
}
#endif

namespace detail
{

/// @brief Returns true if a `Mix4` enumerator selects from the first input vector (`X..W`).
[[nodiscard]] GP_FORCEINLINE constexpr bool isMixXYZW(const Mix4 arg) noexcept
{
    return std::to_underlying(arg) <= std::to_underlying(Mix4::W);
}

/// @brief Returns true if a `Mix4` enumerator selects from the second input vector (`A..D`).
[[nodiscard]] GP_FORCEINLINE constexpr bool isMixABCD(const Mix4 arg) noexcept
{
    return std::to_underlying(arg) >= std::to_underlying(Mix4::A);
}

/// @brief Maps a `Mix4` enumerator to its 0..3 lane index (`Component4`).
[[nodiscard]] GP_FORCEINLINE constexpr Component4 mixToComponent(const Mix4 arg) noexcept
{
    return static_cast<Component4>(std::to_underlying(arg) & 0x03u);
}

/// @brief Maps a `Mix4` enumerator to its 0..3 integer lane index.
[[nodiscard]] GP_FORCEINLINE constexpr gp::UInt32 mixToLaneIndex(const Mix4 arg) noexcept
{
    return static_cast<gp::UInt32>(std::to_underlying(arg) & 0x03u);
}

/// @brief Coercion proxy for `vectorZero()`.
struct VectorZeroProxy
{
    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Vector4F() const noexcept
    {
#if GP_SSE2_INTRINSICS
        return _mm_setzero_ps();
#else
        return vectorSet(0.0f);
#endif
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Vector4D() const noexcept
    {
#if GP_SSE2_INTRINSICS
        const __m128d zero = _mm_setzero_pd();
        return Vector4D{ zero, zero };
#else
        return vectorSet(0.0);
#endif
    }
};

/// @brief Coercion proxy for axis-aligned unit vector constants.
template <gp::UInt32 InX, gp::UInt32 InY, gp::UInt32 InZ, gp::UInt32 InW>
struct VectorUnitConstantProxy
{
    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Vector4F() const noexcept
    {
        return vectorSet(
            static_cast<gp::Float32>(InX),
            static_cast<gp::Float32>(InY),
            static_cast<gp::Float32>(InZ),
            static_cast<gp::Float32>(InW)
        );
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Vector4D() const noexcept
    {
        return vectorSet(
            static_cast<gp::Float64>(InX),
            static_cast<gp::Float64>(InY),
            static_cast<gp::Float64>(InZ),
            static_cast<gp::Float64>(InW)
        );
    }
};

/// @brief Coercion proxy for unaligned byte-pointer vector loads (`1..4` components).
template <gp::USize InComponentCount>
struct VectorByteLoaderProxy
{
    const gp::UInt8* ptr;

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Vector4F() const noexcept
    {
        if constexpr (InComponentCount == 1u)
        {
            const gp::Float32 x = unalignedLoad<gp::Float32>(ptr);
            return vectorSet(x, 0.0f, 0.0f, 0.0f);
        }
        else if constexpr (InComponentCount == 2u)
        {
            const Float2F v = unalignedLoad<Float2F>(ptr);
            return vectorSet(v.x, v.y, 0.0f, 0.0f);
        }
        else if constexpr (InComponentCount == 3u)
        {
            const Float3F v = unalignedLoad<Float3F>(ptr);
            return vectorSet(v.x, v.y, v.z, 0.0f);
        }
        else
        {
#if GP_SSE2_INTRINSICS
            return _mm_loadu_ps(reinterpret_cast<const gp::Float32*>(ptr));
#elif GP_WASM128_INTRINSICS
            return wasm_v128_load(ptr);
#elif GP_NEON_INTRINSICS
            return vreinterpretq_f32_u8(vld1q_u8(ptr));
#else
            return unalignedLoad<Vector4F>(ptr);
#endif
        }
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Vector4D() const noexcept
    {
        if constexpr (InComponentCount == 1u)
        {
            const gp::Float64 x = unalignedLoad<gp::Float64>(ptr);
            return vectorSet(x, 0.0, 0.0, 0.0);
        }
        else if constexpr (InComponentCount == 2u)
        {
            const Float2D v = unalignedLoad<Float2D>(ptr);
            return vectorSet(v.x, v.y, 0.0, 0.0);
        }
        else if constexpr (InComponentCount == 3u)
        {
            const Float3D v = unalignedLoad<Float3D>(ptr);
            return vectorSet(v.x, v.y, v.z, 0.0);
        }
        else
        {
#if GP_SSE2_INTRINSICS
            const gp::Float64* const dPtr = reinterpret_cast<const gp::Float64*>(ptr);
            return Vector4D{ _mm_loadu_pd(dPtr), _mm_loadu_pd(dPtr + 2) };
#else
            return unalignedLoad<Vector4D>(ptr);
#endif
        }
    }
};

}   // namespace detail

/// @brief Returns a zero-initialized SIMD vector (coerces to `Vector4F` or `Vector4D`).
[[nodiscard]] GP_FORCEINLINE constexpr detail::VectorZeroProxy GP_SIMD_CALL vectorZero() noexcept
{
    return detail::VectorZeroProxy{};
}

/// @brief Returns a zero-initialized `Vector4F`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vectorZeroF() noexcept
{
    return static_cast<Vector4F>(vectorZero());
}

/// @brief Returns a zero-initialized `Vector4D`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vectorZeroD() noexcept
{
    return static_cast<Vector4D>(vectorZero());
}

/// @brief Returns the default forward unit vector `(0, 0, 1, 0)`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::VectorUnitConstantProxy<0u, 0u, 1u, 0u>
    GP_SIMD_CALL vectorCoordForward() noexcept
{
    return detail::VectorUnitConstantProxy<0u, 0u, 1u, 0u>{};
}

/// @brief Returns the default up unit vector `(0, 1, 0, 0)`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::VectorUnitConstantProxy<0u, 1u, 0u, 0u>
    GP_SIMD_CALL vectorCoordUp() noexcept
{
    return detail::VectorUnitConstantProxy<0u, 1u, 0u, 0u>{};
}

/// @brief Returns the default cross/right unit vector `(1, 0, 0, 0)`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::VectorUnitConstantProxy<1u, 0u, 0u, 0u>
    GP_SIMD_CALL vectorCoordCross() noexcept
{
    return detail::VectorUnitConstantProxy<1u, 0u, 0u, 0u>{};
}

/// @brief Loads an unaligned 4-component SIMD vector from raw bytes (coerces to `Vector4F` or `Vector4D`).
[[nodiscard]] GP_FORCEINLINE constexpr detail::VectorByteLoaderProxy<4u>
    GP_SIMD_CALL vectorLoad(const gp::UInt8* const input) noexcept
{
    return detail::VectorByteLoaderProxy<4u>{ input };
}

/// @brief Loads 1 unaligned scalar from raw bytes into lane `[x]`, zeroing `[yzw]`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::VectorByteLoaderProxy<1u>
    GP_SIMD_CALL vectorLoad1(const gp::UInt8* const input) noexcept
{
    return detail::VectorByteLoaderProxy<1u>{ input };
}

/// @brief Loads 2 unaligned scalars from raw bytes into `[xy]`, zeroing `[zw]`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::VectorByteLoaderProxy<2u>
    GP_SIMD_CALL vectorLoad2(const gp::UInt8* const input) noexcept
{
    return detail::VectorByteLoaderProxy<2u>{ input };
}

/// @brief Loads 3 unaligned scalars from raw bytes into `[xyz]`, zeroing `[w]`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::VectorByteLoaderProxy<3u>
    GP_SIMD_CALL vectorLoad3(const gp::UInt8* const input) noexcept
{
    return detail::VectorByteLoaderProxy<3u>{ input };
}

/// @brief Transposes a 4x4 block of `Vector4F` registers in place.
/// @param[in] in0 Input row 0.
/// @param[in] in1 Input row 1.
/// @param[in] in2 Input row 2.
/// @param[in] in3 Input row 3.
/// @param[out] out0 Output row 0 (`[in0.x, in1.x, in2.x, in3.x]`).
/// @param[out] out1 Output row 1 (`[in0.y, in1.y, in2.y, in3.y]`).
/// @param[out] out2 Output row 2 (`[in0.z, in1.z, in2.z, in3.z]`).
/// @param[out] out3 Output row 3 (`[in0.w, in1.w, in2.w, in3.w]`).
GP_FORCEINLINE void GP_SIMD_CALL vectorTranspose4x4(
    Vector4FArg in0,
    Vector4FArg in1,
    Vector4FArg in2,
    Vector4FArg in3,
    Vector4F& out0,
    Vector4F& out1,
    Vector4F& out2,
    Vector4F& out3
) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 tmp0 = _mm_unpacklo_ps(in0, in1);
    const __m128 tmp1 = _mm_unpackhi_ps(in0, in1);
    const __m128 tmp2 = _mm_unpacklo_ps(in2, in3);
    const __m128 tmp3 = _mm_unpackhi_ps(in2, in3);
    out0 = _mm_movelh_ps(tmp0, tmp2);
    out1 = _mm_movehl_ps(tmp2, tmp0);
    out2 = _mm_movelh_ps(tmp1, tmp3);
    out3 = _mm_movehl_ps(tmp3, tmp1);
#elif GP_NEON_INTRINSICS
    const float32x4x2_t x0y0 = vtrnq_f32(in0, in1);
    const float32x4x2_t x1y1 = vtrnq_f32(in2, in3);
    out0 = vcombine_f32(vget_low_f32(x0y0.val[0]), vget_low_f32(x1y1.val[0]));
    out1 = vcombine_f32(vget_low_f32(x0y0.val[1]), vget_low_f32(x1y1.val[1]));
    out2 = vcombine_f32(vget_high_f32(x0y0.val[0]), vget_high_f32(x1y1.val[0]));
    out3 = vcombine_f32(vget_high_f32(x0y0.val[1]), vget_high_f32(x1y1.val[1]));
#elif GP_WASM128_INTRINSICS
    const v128_t tmp0 = wasm_i32x4_shuffle(in0, in1, 0, 4, 1, 5);
    const v128_t tmp1 = wasm_i32x4_shuffle(in0, in1, 2, 6, 3, 7);
    const v128_t tmp2 = wasm_i32x4_shuffle(in2, in3, 0, 4, 1, 5);
    const v128_t tmp3 = wasm_i32x4_shuffle(in2, in3, 2, 6, 3, 7);
    out0 = wasm_i32x4_shuffle(tmp0, tmp2, 0, 1, 4, 5);
    out1 = wasm_i32x4_shuffle(tmp0, tmp2, 2, 3, 6, 7);
    out2 = wasm_i32x4_shuffle(tmp1, tmp3, 0, 1, 4, 5);
    out3 = wasm_i32x4_shuffle(tmp1, tmp3, 2, 3, 6, 7);
#else
    const Vector4F r0{ in0.x, in1.x, in2.x, in3.x };
    const Vector4F r1{ in0.y, in1.y, in2.y, in3.y };
    const Vector4F r2{ in0.z, in1.z, in2.z, in3.z };
    const Vector4F r3{ in0.w, in1.w, in2.w, in3.w };
    out0 = r0;
    out1 = r1;
    out2 = r2;
    out3 = r3;
#endif
}

/// @brief Transposes a 4x4 block of `Vector4D` registers.
GP_FORCEINLINE void GP_SIMD_CALL vectorTranspose4x4(
    Vector4DArg in0,
    Vector4DArg in1,
    Vector4DArg in2,
    Vector4DArg in3,
    Vector4D& out0,
    Vector4D& out1,
    Vector4D& out2,
    Vector4D& out3
) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d r0XY = _mm_unpacklo_pd(in0.xy, in1.xy);
    const __m128d r0ZW = _mm_unpacklo_pd(in2.xy, in3.xy);
    const __m128d r1XY = _mm_unpackhi_pd(in0.xy, in1.xy);
    const __m128d r1ZW = _mm_unpackhi_pd(in2.xy, in3.xy);
    const __m128d r2XY = _mm_unpacklo_pd(in0.zw, in1.zw);
    const __m128d r2ZW = _mm_unpacklo_pd(in2.zw, in3.zw);
    const __m128d r3XY = _mm_unpackhi_pd(in0.zw, in1.zw);
    const __m128d r3ZW = _mm_unpackhi_pd(in2.zw, in3.zw);
    out0 = Vector4D{ r0XY, r0ZW };
    out1 = Vector4D{ r1XY, r1ZW };
    out2 = Vector4D{ r2XY, r2ZW };
    out3 = Vector4D{ r3XY, r3ZW };
#elif GP_NEON64_INTRINSICS
    const float64x2_t r0XY = vtrn1q_f64(in0.xy, in1.xy);
    const float64x2_t r0ZW = vtrn1q_f64(in2.xy, in3.xy);
    const float64x2_t r1XY = vtrn2q_f64(in0.xy, in1.xy);
    const float64x2_t r1ZW = vtrn2q_f64(in2.xy, in3.xy);
    const float64x2_t r2XY = vtrn1q_f64(in0.zw, in1.zw);
    const float64x2_t r2ZW = vtrn1q_f64(in2.zw, in3.zw);
    const float64x2_t r3XY = vtrn2q_f64(in0.zw, in1.zw);
    const float64x2_t r3ZW = vtrn2q_f64(in2.zw, in3.zw);
    out0 = Vector4D{ r0XY, r0ZW };
    out1 = Vector4D{ r1XY, r1ZW };
    out2 = Vector4D{ r2XY, r2ZW };
    out3 = Vector4D{ r3XY, r3ZW };
#elif GP_WASM128_INTRINSICS
    const v128_t r0XY = wasm_i64x2_shuffle(in0.xy, in1.xy, 0, 2);
    const v128_t r0ZW = wasm_i64x2_shuffle(in2.xy, in3.xy, 0, 2);
    const v128_t r1XY = wasm_i64x2_shuffle(in0.xy, in1.xy, 1, 3);
    const v128_t r1ZW = wasm_i64x2_shuffle(in2.xy, in3.xy, 1, 3);
    const v128_t r2XY = wasm_i64x2_shuffle(in0.zw, in1.zw, 0, 2);
    const v128_t r2ZW = wasm_i64x2_shuffle(in2.zw, in3.zw, 0, 2);
    const v128_t r3XY = wasm_i64x2_shuffle(in0.zw, in1.zw, 1, 3);
    const v128_t r3ZW = wasm_i64x2_shuffle(in2.zw, in3.zw, 1, 3);
    out0 = Vector4D{ r0XY, r0ZW };
    out1 = Vector4D{ r1XY, r1ZW };
    out2 = Vector4D{ r2XY, r2ZW };
    out3 = Vector4D{ r3XY, r3ZW };
#else
    const Vector4D r0{ in0.x, in1.x, in2.x, in3.x };
    const Vector4D r1{ in0.y, in1.y, in2.y, in3.y };
    const Vector4D r2{ in0.z, in1.z, in2.z, in3.z };
    const Vector4D r3{ in0.w, in1.w, in2.w, in3.w };
    out0 = r0;
    out1 = r1;
    out2 = r2;
    out3 = r3;
#endif
}

}   // namespace gp::simd
