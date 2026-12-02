// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/SimdArg.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"

namespace gp::simd
{

/// @brief Creates a `QuatF` from four single-precision components `[x, y, z, w]`.
/// @param[in] x The `[x]` imaginary component.
/// @param[in] y The `[y]` imaginary component.
/// @param[in] z The `[z]` imaginary component.
/// @param[in] w The `[w]` real (scalar) component.
/// @return Constructed `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL
    quatSet(const gp::Float32 x, const gp::Float32 y, const gp::Float32 z, const gp::Float32 w) noexcept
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
    return QuatF{ x, y, z, w };
#endif
}

/// @brief Creates a `QuatD` from four double-precision components `[x, y, z, w]`.
/// @param[in] x The `[x]` imaginary component.
/// @param[in] y The `[y]` imaginary component.
/// @param[in] z The `[z]` imaginary component.
/// @param[in] w The `[w]` real (scalar) component.
/// @return Constructed `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL
    quatSet(const gp::Float64 x, const gp::Float64 y, const gp::Float64 z, const gp::Float64 w) noexcept
{
#if GP_SSE2_INTRINSICS
    return QuatD{ _mm_set_pd(y, x), _mm_set_pd(w, z) };
#elif GP_WASM128_INTRINSICS
    return QuatD{ wasm_f64x2_make(x, y), wasm_f64x2_make(z, w) };
#elif GP_NEON64_INTRINSICS
    return QuatD{ vcombine_f64(vdup_n_f64(x), vdup_n_f64(y)), vcombine_f64(vdup_n_f64(z), vdup_n_f64(w)) };
#else
    return QuatD{ x, y, z, w };
#endif
}

/// @brief Returns the single-precision identity quaternion `[0, 0, 0, 1]`.
/// @return Identity `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatIdentityF() noexcept
{
    return quatSet(0.0f, 0.0f, 0.0f, 1.0f);
}

/// @brief Returns the double-precision identity quaternion `[0, 0, 0, 1]`.
/// @return Identity `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatIdentityD() noexcept
{
    return quatSet(0.0, 0.0, 0.0, 1.0);
}

namespace detail
{

/// @brief Implicitly convertible identity quaternion proxy for `QuatF` and `QuatD`.
struct QuatIdentityProxy
{
    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator QuatF() const noexcept
    {
        return quatIdentityF();
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator QuatD() const noexcept
    {
        return quatIdentityD();
    }
};

}   // namespace detail

/// @brief Returns an identity quaternion proxy convertible to `QuatF` or `QuatD`.
/// @return Identity proxy.
[[nodiscard]] GP_FORCEINLINE constexpr detail::QuatIdentityProxy GP_SIMD_CALL quatIdentity() noexcept
{
    return detail::QuatIdentityProxy{};
}

}   // namespace gp::simd
