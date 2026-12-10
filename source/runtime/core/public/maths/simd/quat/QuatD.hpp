// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/mask/Mask4D.hpp"   // IWYU pragma: keep
#include "maths/simd/quat/QuatCommon.hpp"
#include "maths/simd/scalar/ScalarD.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdConstants.hpp"
#include "maths/simd/SimdMemory.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4D.hpp"
#include "templates/NumericLimits.hpp"

namespace gp::simd
{

/// @brief Loads an unaligned `QuatD` from four contiguous `Float64` values `[x, y, z, w]`.
/// @param[in] input Pointer to 4 readable `Float64` values.
/// @return Loaded `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatLoad(const gp::Float64* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    return QuatD{ _mm_loadu_pd(input), _mm_loadu_pd(input + 2) };
#elif GP_WASM128_INTRINSICS
    return QuatD{ wasm_v128_load(input), wasm_v128_load(input + 2) };
#elif GP_NEON64_INTRINSICS
    return QuatD{ vld1q_f64(input), vld1q_f64(input + 2) };
#else
    return quatSet(input[0], input[1], input[2], input[3]);
#endif
}

/// @brief Loads an unaligned `QuatD` from a packed `Float4D`.
/// @param[in] input Pointer to source `Float4D`.
/// @return Loaded `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatLoad(const Float4D* const input) noexcept
{
    return quatLoad(&input->x);
}

/// @brief Reinterprets a `Vector4D` as a `QuatD` with zero instruction cost.
/// @param[in] input Source vector.
/// @return `QuatD` sharing the same lane values.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL vectorToQuat(Vector4DArg input) noexcept
{
#if GP_SSE2_INTRINSICS || GP_NEON64_INTRINSICS || GP_WASM128_INTRINSICS
    return QuatD{ input.xy, input.zw };
#else
    return QuatD{ input.x, input.y, input.z, input.w };
#endif
}

/// @brief Widening cast from `QuatF` to `QuatD`.
/// @param[in] input Single-precision quaternion.
/// @return Double-precision quaternion.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatCast(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return QuatD{ _mm_cvtps_pd(input), _mm_cvtps_pd(_mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 2, 3, 2))) };
#elif GP_WASM128_INTRINSICS
    return QuatD{ wasm_f64x2_promote_low_f32x4(input),
                  wasm_f64x2_promote_low_f32x4(wasm_i32x4_shuffle(input, input, 2, 3, 2, 3)) };
#elif GP_NEON64_INTRINSICS
    return QuatD{ vcvt_f64_f32(vget_low_f32(input)), vcvt_high_f64_f32(input) };
#elif GP_NEON_INTRINSICS
    return QuatD{ static_cast<gp::Float64>(vgetq_lane_f32(input, 0)),
                  static_cast<gp::Float64>(vgetq_lane_f32(input, 1)),
                  static_cast<gp::Float64>(vgetq_lane_f32(input, 2)),
                  static_cast<gp::Float64>(vgetq_lane_f32(input, 3)) };
#else
    return QuatD{ static_cast<gp::Float64>(input.x),
                  static_cast<gp::Float64>(input.y),
                  static_cast<gp::Float64>(input.z),
                  static_cast<gp::Float64>(input.w) };
#endif
}

/// @brief Stores all four lanes of a `QuatD` to unaligned memory `[x, y, z, w]`.
/// @param[in] input Source quaternion.
/// @param[out] output Pointer to 4 writable `Float64` slots.
GP_FORCEINLINE void GP_SIMD_CALL quatStore(QuatDArg input, gp::Float64* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_storeu_pd(output, input.xy);
    _mm_storeu_pd(output + 2, input.zw);
#elif GP_WASM128_INTRINSICS
    wasm_v128_store(output, input.xy);
    wasm_v128_store(output + 2, input.zw);
#elif GP_NEON64_INTRINSICS
    vst1q_f64(output, input.xy);
    vst1q_f64(output + 2, input.zw);
#else
    output[0] = input.x;
    output[1] = input.y;
    output[2] = input.z;
    output[3] = input.w;
#endif
}

/// @brief Stores all four lanes of a `QuatD` into a packed `Float4D`.
/// @param[in] input Source quaternion.
/// @param[out] output Destination `Float4D`.
GP_FORCEINLINE void GP_SIMD_CALL quatStore(QuatDArg input, Float4D* const output) noexcept
{
    quatStore(input, &output->x);
}

/// @brief Returns the `[x]` imaginary component of a `QuatD`.
/// @param[in] input Source quaternion.
/// @return `[x]` lane value.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL quatGetX(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(input.xy);
#elif GP_WASM128_INTRINSICS
    return wasm_f64x2_extract_lane(input.xy, 0);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(input.xy, 0);
#else
    return input.x;
#endif
}

/// @brief Returns the `[x]` imaginary component as a `ScalarD`.
/// @param[in] input Source quaternion.
/// @return `[x]` lane as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL quatGetXAsScalar(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarD{ input.xy };
#else
    return quatGetX(input);
#endif
}

/// @brief Returns the `[y]` imaginary component of a `QuatD`.
/// @param[in] input Source quaternion.
/// @return `[y]` lane value.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL quatGetY(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(_mm_shuffle_pd(input.xy, input.xy, _MM_SHUFFLE2(0, 1)));
#elif GP_WASM128_INTRINSICS
    return wasm_f64x2_extract_lane(input.xy, 1);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(input.xy, 1);
#else
    return input.y;
#endif
}

/// @brief Returns the `[y]` imaginary component as a `ScalarD`.
/// @param[in] input Source quaternion.
/// @return `[y]` lane as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL quatGetYAsScalar(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarD{ _mm_shuffle_pd(input.xy, input.xy, _MM_SHUFFLE2(0, 1)) };
#else
    return quatGetY(input);
#endif
}

/// @brief Returns the `[z]` imaginary component of a `QuatD`.
/// @param[in] input Source quaternion.
/// @return `[z]` lane value.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL quatGetZ(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(input.zw);
#elif GP_WASM128_INTRINSICS
    return wasm_f64x2_extract_lane(input.zw, 0);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(input.zw, 0);
#else
    return input.z;
#endif
}

/// @brief Returns the `[z]` imaginary component as a `ScalarD`.
/// @param[in] input Source quaternion.
/// @return `[z]` lane as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL quatGetZAsScalar(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarD{ input.zw };
#else
    return quatGetZ(input);
#endif
}

/// @brief Returns the `[w]` real (scalar) component of a `QuatD`.
/// @param[in] input Source quaternion.
/// @return `[w]` lane value.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL quatGetW(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtsd_f64(_mm_shuffle_pd(input.zw, input.zw, _MM_SHUFFLE2(0, 1)));
#elif GP_WASM128_INTRINSICS
    return wasm_f64x2_extract_lane(input.zw, 1);
#elif GP_NEON64_INTRINSICS
    return vgetq_lane_f64(input.zw, 1);
#else
    return input.w;
#endif
}

/// @brief Returns the `[w]` real (scalar) component as a `ScalarD`.
/// @param[in] input Source quaternion.
/// @return `[w]` lane as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL quatGetWAsScalar(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarD{ _mm_shuffle_pd(input.zw, input.zw, _MM_SHUFFLE2(0, 1)) };
#else
    return quatGetW(input);
#endif
}

/// @brief Sets the `[x]` imaginary component and returns the modified `QuatD`.
/// @param[in] input Source quaternion.
/// @param[in] laneValue Replacement `[x]` value.
/// @return Modified `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatSetX(QuatDArg input, const gp::Float64 laneValue) noexcept
{
#if GP_SSE2_INTRINSICS
    return QuatD{ _mm_move_sd(input.xy, _mm_set_sd(laneValue)), input.zw };
#elif GP_WASM128_INTRINSICS
    return QuatD{ wasm_f64x2_replace_lane(input.xy, 0, laneValue), input.zw };
#elif GP_NEON64_INTRINSICS
    return QuatD{ vsetq_lane_f64(laneValue, input.xy, 0), input.zw };
#else
    return QuatD{ laneValue, input.y, input.z, input.w };
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Sets the `[x]` imaginary component from a `ScalarD` and returns the modified `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatSetX(QuatDArg input, ScalarDArg laneValue) noexcept
{
    return QuatD{ _mm_move_sd(input.xy, laneValue.value), input.zw };
}
#endif

/// @brief Sets the `[y]` imaginary component and returns the modified `QuatD`.
/// @param[in] input Source quaternion.
/// @param[in] laneValue Replacement `[y]` value.
/// @return Modified `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatSetY(QuatDArg input, const gp::Float64 laneValue) noexcept
{
#if GP_SSE2_INTRINSICS
    return QuatD{ _mm_shuffle_pd(input.xy, _mm_set_sd(laneValue), _MM_SHUFFLE2(0, 0)), input.zw };
#elif GP_WASM128_INTRINSICS
    return QuatD{ wasm_f64x2_replace_lane(input.xy, 1, laneValue), input.zw };
#elif GP_NEON64_INTRINSICS
    return QuatD{ vsetq_lane_f64(laneValue, input.xy, 1), input.zw };
#else
    return QuatD{ input.x, laneValue, input.z, input.w };
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Sets the `[y]` imaginary component from a `ScalarD` and returns the modified `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatSetY(QuatDArg input, ScalarDArg laneValue) noexcept
{
    return QuatD{ _mm_shuffle_pd(input.xy, laneValue.value, _MM_SHUFFLE2(0, 0)), input.zw };
}
#endif

/// @brief Sets the `[z]` imaginary component and returns the modified `QuatD`.
/// @param[in] input Source quaternion.
/// @param[in] laneValue Replacement `[z]` value.
/// @return Modified `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatSetZ(QuatDArg input, const gp::Float64 laneValue) noexcept
{
#if GP_SSE2_INTRINSICS
    return QuatD{ input.xy, _mm_move_sd(input.zw, _mm_set_sd(laneValue)) };
#elif GP_WASM128_INTRINSICS
    return QuatD{ input.xy, wasm_f64x2_replace_lane(input.zw, 0, laneValue) };
#elif GP_NEON64_INTRINSICS
    return QuatD{ input.xy, vsetq_lane_f64(laneValue, input.zw, 0) };
#else
    return QuatD{ input.x, input.y, laneValue, input.w };
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Sets the `[z]` imaginary component from a `ScalarD` and returns the modified `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatSetZ(QuatDArg input, ScalarDArg laneValue) noexcept
{
    return QuatD{ input.xy, _mm_move_sd(input.zw, laneValue.value) };
}
#endif

/// @brief Sets the `[w]` real component and returns the modified `QuatD`.
/// @param[in] input Source quaternion.
/// @param[in] laneValue Replacement `[w]` value.
/// @return Modified `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatSetW(QuatDArg input, const gp::Float64 laneValue) noexcept
{
#if GP_SSE2_INTRINSICS
    return QuatD{ input.xy, _mm_shuffle_pd(input.zw, _mm_set_sd(laneValue), _MM_SHUFFLE2(0, 0)) };
#elif GP_WASM128_INTRINSICS
    return QuatD{ input.xy, wasm_f64x2_replace_lane(input.zw, 1, laneValue) };
#elif GP_NEON64_INTRINSICS
    return QuatD{ input.xy, vcombine_f64(vget_low_f64(input.zw), vdup_n_f64(laneValue)) };
#else
    return QuatD{ input.x, input.y, input.z, laneValue };
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Sets the `[w]` real component from a `ScalarD` and returns the modified `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatSetW(QuatDArg input, ScalarDArg laneValue) noexcept
{
    return QuatD{ input.xy, _mm_shuffle_pd(input.zw, laneValue.value, _MM_SHUFFLE2(0, 0)) };
}
#endif

/// @brief Returns the quaternion conjugate `[-x, -y, -z, w]` (inverse for unit quaternions).
/// @param[in] input Source quaternion.
/// @return Conjugated `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatConjugate(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d signsXy = _mm_set1_pd(-0.0);
    const __m128d signsZw = _mm_set_pd(0.0, -0.0);
    return QuatD{ _mm_xor_pd(input.xy, signsXy), _mm_xor_pd(input.zw, signsZw) };
#elif GP_WASM128_INTRINSICS
    return QuatD{ wasm_f64x2_neg(input.xy), wasm_v128_xor(input.zw, wasm_f64x2_const(-0.0, 0.0)) };
#elif GP_NEON64_INTRINSICS
    return QuatD{ vnegq_f64(input.xy), vcombine_f64(vneg_f64(vget_low_f64(input.zw)), vget_high_f64(input.zw)) };
#else
    return quatSet(-quatGetX(input), -quatGetY(input), -quatGetZ(input), quatGetW(input));
#endif
}

/// @brief Returns the component-wise negated quaternion `[-x, -y, -z, -w]`.
/// @param[in] input Source quaternion.
/// @return Negated `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatNeg(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d signs = _mm_set1_pd(-0.0);
    return QuatD{ _mm_xor_pd(input.xy, signs), _mm_xor_pd(input.zw, signs) };
#elif GP_WASM128_INTRINSICS
    return QuatD{ wasm_f64x2_neg(input.xy), wasm_f64x2_neg(input.zw) };
#elif GP_NEON64_INTRINSICS
    return QuatD{ vnegq_f64(input.xy), vnegq_f64(input.zw) };
#else
    return quatSet(-input.x, -input.y, -input.z, -input.w);
#endif
}

/// @brief Ensures the real component `[w]` is non-negative by negating all four lanes if `w < 0`.
/// @param[in] input Source quaternion.
/// @return Equivalent rotation quaternion with `w >= 0`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatEnsurePositiveW(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d wBroadcast = _mm_shuffle_pd(input.zw, input.zw, _MM_SHUFFLE2(1, 1));
    const __m128d signMask = _mm_and_pd(wBroadcast, _mm_set1_pd(-0.0));
    return QuatD{ _mm_xor_pd(input.xy, signMask), _mm_xor_pd(input.zw, signMask) };
#elif GP_WASM128_INTRINSICS
    const v128_t wBroadcast = wasm_i64x2_shuffle(input.zw, input.zw, 1, 1);
    const v128_t signMask = wasm_v128_and(wBroadcast, wasm_f64x2_splat(-0.0));
    return QuatD{ wasm_v128_xor(input.xy, signMask), wasm_v128_xor(input.zw, signMask) };
#else
    return quatGetW(input) >= 0.0 ? input : quatNeg(input);
#endif
}

/// @brief Component-wise addition of two quaternions.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return `lhs + rhs`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatAdd(QuatDArg lhs, QuatDArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return QuatD{ _mm_add_pd(lhs.xy, rhs.xy), _mm_add_pd(lhs.zw, rhs.zw) };
#elif GP_WASM128_INTRINSICS
    return QuatD{ wasm_f64x2_add(lhs.xy, rhs.xy), wasm_f64x2_add(lhs.zw, rhs.zw) };
#elif GP_NEON64_INTRINSICS
    return QuatD{ vaddq_f64(lhs.xy, rhs.xy), vaddq_f64(lhs.zw, rhs.zw) };
#else
    return quatSet(lhs.x + rhs.x, lhs.y + rhs.y, lhs.z + rhs.z, lhs.w + rhs.w);
#endif
}

/// @brief Composes two quaternions in left-to-right RTM order: `localToWorld = quatMul(localToObject, objectToWorld)`.
/// @param[in] lhs First rotation applied.
/// @param[in] rhs Second rotation applied.
/// @return Composed `QuatD`.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatMul(QuatDArg lhs, QuatDArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d signsPosNeg = _mm_set_pd(-0.0, 0.0);
    const __m128d signsNegNeg = _mm_set1_pd(-0.0);
    const __m128d signsNegPos = _mm_set_pd(0.0, -0.0);

    const __m128d rXx = _mm_shuffle_pd(rhs.xy, rhs.xy, _MM_SHUFFLE2(0, 0));
    const __m128d rYy = _mm_shuffle_pd(rhs.xy, rhs.xy, _MM_SHUFFLE2(1, 1));
    const __m128d rZz = _mm_shuffle_pd(rhs.zw, rhs.zw, _MM_SHUFFLE2(0, 0));
    const __m128d rWw = _mm_shuffle_pd(rhs.zw, rhs.zw, _MM_SHUFFLE2(1, 1));

    const __m128d lxrwLyrw = _mm_mul_pd(rWw, lhs.xy);
    const __m128d lzrwLwrw = _mm_mul_pd(rWw, lhs.zw);
    const __m128d lWz = _mm_shuffle_pd(lhs.zw, lhs.zw, _MM_SHUFFLE2(0, 1));
    const __m128d lYx = _mm_shuffle_pd(lhs.xy, lhs.xy, _MM_SHUFFLE2(0, 1));

    const __m128d lwrxNlzrx = _mm_xor_pd(_mm_mul_pd(rXx, lWz), signsPosNeg);
    const __m128d lyrxNlxrx = _mm_xor_pd(_mm_mul_pd(rXx, lYx), signsPosNeg);

    const __m128d lzryLwry = _mm_mul_pd(rYy, lhs.zw);
    const __m128d nlxryNlyry = _mm_xor_pd(_mm_mul_pd(rYy, lhs.xy), signsNegNeg);

    const __m128d nlyrzLxrz = _mm_xor_pd(_mm_mul_pd(rZz, lYx), signsNegPos);
    const __m128d lwrzNlzrz = _mm_xor_pd(_mm_mul_pd(rZz, lWz), signsPosNeg);

    const __m128d res0Xy = _mm_add_pd(lxrwLyrw, lwrxNlzrx);
    const __m128d res0Zw = _mm_add_pd(lzrwLwrw, lyrxNlxrx);
    const __m128d res1Xy = _mm_add_pd(lzryLwry, nlyrzLxrz);
    const __m128d res1Zw = _mm_add_pd(nlxryNlyry, lwrzNlzrz);

    return QuatD{ _mm_add_pd(res0Xy, res1Xy), _mm_add_pd(res0Zw, res1Zw) };
#elif GP_WASM128_INTRINSICS
    const v128_t lNxNy = wasm_f64x2_neg(lhs.xy);
    const v128_t lNzNw = wasm_f64x2_neg(lhs.zw);
    const v128_t lWNz = wasm_i64x2_shuffle(lhs.zw, lNzNw, 1, 2);
    const v128_t lYNx = wasm_i64x2_shuffle(lhs.xy, lNxNy, 1, 2);
    const v128_t lNyX = wasm_i64x2_shuffle(lNxNy, lhs.xy, 1, 2);

    const v128_t r0Xy = wasm_f64x2_mul(lhs.xy, wasm_i64x2_shuffle(rhs.zw, rhs.zw, 1, 1));
    const v128_t r0Zw = wasm_f64x2_mul(lhs.zw, wasm_i64x2_shuffle(rhs.zw, rhs.zw, 1, 1));

    const v128_t r1Xy = wasm_f64x2_add(r0Xy, wasm_f64x2_mul(lWNz, wasm_i64x2_shuffle(rhs.xy, rhs.xy, 0, 0)));
    const v128_t r1Zw = wasm_f64x2_add(r0Zw, wasm_f64x2_mul(lYNx, wasm_i64x2_shuffle(rhs.xy, rhs.xy, 0, 0)));

    const v128_t r2Xy = wasm_f64x2_add(r1Xy, wasm_f64x2_mul(lhs.zw, wasm_i64x2_shuffle(rhs.xy, rhs.xy, 1, 1)));
    const v128_t r2Zw = wasm_f64x2_add(r1Zw, wasm_f64x2_mul(lNxNy, wasm_i64x2_shuffle(rhs.xy, rhs.xy, 1, 1)));

    const v128_t resXy = wasm_f64x2_add(r2Xy, wasm_f64x2_mul(lNyX, wasm_i64x2_shuffle(rhs.zw, rhs.zw, 0, 0)));
    const v128_t resZw = wasm_f64x2_add(r2Zw, wasm_f64x2_mul(lWNz, wasm_i64x2_shuffle(rhs.zw, rhs.zw, 0, 0)));
    return QuatD{ resXy, resZw };
#elif GP_NEON64_INTRINSICS
    const float64x2_t lNxNy = vnegq_f64(lhs.xy);
    const float64x2_t lNzNw = vnegq_f64(lhs.zw);
    const float64x2_t lWNz = vextq_f64(lhs.zw, lNzNw, 1);
    const float64x2_t lYNx = vextq_f64(lhs.xy, lNxNy, 1);
    const float64x2_t lNyX = vextq_f64(lNxNy, lhs.xy, 1);

    const float64x2_t r0Xy = vmulq_laneq_f64(lhs.xy, rhs.zw, 1);
    const float64x2_t r0Zw = vmulq_laneq_f64(lhs.zw, rhs.zw, 1);
    const float64x2_t r1Xy = vfmaq_laneq_f64(r0Xy, lWNz, rhs.xy, 0);
    const float64x2_t r1Zw = vfmaq_laneq_f64(r0Zw, lYNx, rhs.xy, 0);
    const float64x2_t r2Xy = vfmaq_laneq_f64(r1Xy, lhs.zw, rhs.xy, 1);
    const float64x2_t r2Zw = vfmaq_laneq_f64(r1Zw, lNxNy, rhs.xy, 1);
    return QuatD{ vfmaq_laneq_f64(r2Xy, lNyX, rhs.zw, 0), vfmaq_laneq_f64(r2Zw, lWNz, rhs.zw, 0) };
#else
    const gp::Float64 lx = quatGetX(lhs);
    const gp::Float64 ly = quatGetY(lhs);
    const gp::Float64 lz = quatGetZ(lhs);
    const gp::Float64 lw = quatGetW(lhs);

    const gp::Float64 rx = quatGetX(rhs);
    const gp::Float64 ry = quatGetY(rhs);
    const gp::Float64 rz = quatGetZ(rhs);
    const gp::Float64 rw = quatGetW(rhs);

    const gp::Float64 x = (rw * lx) + (rx * lw) + (ry * lz) - (rz * ly);
    const gp::Float64 y = (rw * ly) - (rx * lz) + (ry * lw) + (rz * lx);
    const gp::Float64 z = (rw * lz) + (rx * ly) - (ry * lx) + (rz * lw);
    const gp::Float64 w = (rw * lw) - (rx * lx) - (ry * ly) - (rz * lz);
    return quatSet(x, y, z, w);
#endif
}

/// @brief Multiplies all four components of a quaternion by a scalar.
/// @param[in] quat Source quaternion.
/// @param[in] scalar Scalar multiplier.
/// @return Scaled `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatMul(QuatDArg quat, const gp::Float64 scalar) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d scalarV = _mm_set1_pd(scalar);
    return QuatD{ _mm_mul_pd(quat.xy, scalarV), _mm_mul_pd(quat.zw, scalarV) };
#elif GP_WASM128_INTRINSICS
    const v128_t scalarV = wasm_f64x2_splat(scalar);
    return QuatD{ wasm_f64x2_mul(quat.xy, scalarV), wasm_f64x2_mul(quat.zw, scalarV) };
#elif GP_NEON64_INTRINSICS
    const float64x2_t scalarV = vdupq_n_f64(scalar);
    return QuatD{ vmulq_f64(quat.xy, scalarV), vmulq_f64(quat.zw, scalarV) };
#else
    return quatSet(quat.x * scalar, quat.y * scalar, quat.z * scalar, quat.w * scalar);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Multiplies all four components of a quaternion by a `ScalarD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatMul(QuatDArg quat, ScalarDArg scalar) noexcept
{
    const __m128d scalarXx = _mm_shuffle_pd(scalar.value, scalar.value, _MM_SHUFFLE2(0, 0));
    return QuatD{ _mm_mul_pd(quat.xy, scalarXx), _mm_mul_pd(quat.zw, scalarXx) };
}
#endif

/// @brief Rotates a 3D vector by a quaternion: `worldPosition = quatMulVector3(localVector, localToWorld)`.
/// @param[in] vector Input 3D vector (`[w]` is ignored; output `[w]` is undefined).
/// @param[in] rotation Rotation quaternion.
/// @return Rotated 3D vector.
[[nodiscard]] inline Vector4D GP_SIMD_CALL quatMulVector3(Vector4DArg vector, QuatDArg rotation) noexcept
{
    const QuatD vectorQuat = quatSetW(vectorToQuat(vector), 0.0);
    const QuatD invRotation = quatConjugate(rotation);
    return quatToVector(quatMul(quatMul(invRotation, vectorQuat), rotation));
}

/// @brief Rotates a 3D vector by a unit quaternion using Rodrigues' double-cross identity.
/// @param[in] vector Input 3D vector.
/// @param[in] rotation Unit rotation quaternion.
/// @return Rotated 3D vector.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL quatMulVector3NoScale(Vector4DArg vector, QuatDArg rotation) noexcept
{
    const Vector4D qVec = quatToVector(rotation);
    const Vector4D qW = vectorDupW(qVec);
    const Vector4D t = vectorMul(vectorCross3(qVec, vector), 2.0);
    return vectorAdd(vector, vectorMulAdd(qW, t, vectorCross3(qVec, t)));
}

/// @brief Computes the 4D quaternion dot product `lhs . rhs`.
/// @param[in] lhs First quaternion.
/// @param[in] rhs Second quaternion.
/// @return Dot product as `Float64`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL quatDot(QuatDArg lhs, QuatDArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d x2y2 = _mm_mul_pd(lhs.xy, rhs.xy);
    const __m128d z2w2 = _mm_mul_pd(lhs.zw, rhs.zw);
    const __m128d sum0 = _mm_add_pd(x2y2, z2w2);
    const __m128d sum1 = _mm_add_pd(sum0, _mm_shuffle_pd(sum0, sum0, _MM_SHUFFLE2(1, 1)));
    return _mm_cvtsd_f64(sum1);
#elif GP_WASM128_INTRINSICS
    const v128_t sum0 = wasm_f64x2_add(wasm_f64x2_mul(lhs.xy, rhs.xy), wasm_f64x2_mul(lhs.zw, rhs.zw));
    return wasm_f64x2_extract_lane(sum0, 0) + wasm_f64x2_extract_lane(sum0, 1);
#elif GP_NEON64_INTRINSICS
    const float64x2_t sum0 = vaddq_f64(vmulq_f64(lhs.xy, rhs.xy), vmulq_f64(lhs.zw, rhs.zw));
    return vgetq_lane_f64(sum0, 0) + vgetq_lane_f64(sum0, 1);
#else
    return (quatGetX(lhs) * quatGetX(rhs)) + (quatGetY(lhs) * quatGetY(rhs)) + (quatGetZ(lhs) * quatGetZ(rhs)) +
           (quatGetW(lhs) * quatGetW(rhs));
#endif
}

/// @brief Computes the 4D quaternion dot product as a `ScalarD`.
/// @param[in] lhs First quaternion.
/// @param[in] rhs Second quaternion.
/// @return Dot product as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL quatDotAsScalar(QuatDArg lhs, QuatDArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d x2y2 = _mm_mul_pd(lhs.xy, rhs.xy);
    const __m128d z2w2 = _mm_mul_pd(lhs.zw, rhs.zw);
    const __m128d sum0 = _mm_add_pd(x2y2, z2w2);
    const __m128d sum1 = _mm_add_pd(sum0, _mm_shuffle_pd(sum0, sum0, _MM_SHUFFLE2(1, 1)));
    return ScalarD{ sum1 };
#else
    return quatDot(lhs, rhs);
#endif
}

/// @brief Returns the squared norm of a quaternion.
/// @param[in] input Source quaternion.
/// @return `||input||^2`.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL quatLengthSquared(QuatDArg input) noexcept
{
    return quatDot(input, input);
}

/// @brief Returns the squared norm of a quaternion as a `ScalarD`.
/// @param[in] input Source quaternion.
/// @return `||input||^2` as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL quatLengthSquaredAsScalar(QuatDArg input) noexcept
{
    return quatDotAsScalar(input, input);
}

/// @brief Returns the Euclidean norm `||input||` of a quaternion.
/// @param[in] input Source quaternion.
/// @return Quaternion norm.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL quatLength(QuatDArg input) noexcept
{
    return scalarCast(scalarSqrt(quatLengthSquaredAsScalar(input)));
}

/// @brief Returns the Euclidean norm `||input||` as a `ScalarD`.
/// @param[in] input Source quaternion.
/// @return Quaternion norm as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL quatLengthAsScalar(QuatDArg input) noexcept
{
    return scalarSqrt(quatLengthSquaredAsScalar(input));
}

/// @brief Returns the reciprocal norm `1 / ||input||` of a quaternion.
/// @param[in] input Source quaternion.
/// @return Reciprocal norm.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL quatLengthReciprocal(QuatDArg input) noexcept
{
    return scalarCast(scalarSqrtReciprocal(quatLengthSquaredAsScalar(input)));
}

/// @brief Returns the reciprocal norm `1 / ||input||` as a `ScalarD`.
/// @param[in] input Source quaternion.
/// @return Reciprocal norm as `ScalarD`.
[[nodiscard]] GP_FORCEINLINE ScalarD GP_SIMD_CALL quatLengthReciprocalAsScalar(QuatDArg input) noexcept
{
    return scalarSqrtReciprocal(quatLengthSquaredAsScalar(input));
}

/// @brief Returns a unit-length normalized quaternion.
/// @note Result is undefined if `input` is zero or non-finite.
/// @param[in] input Source quaternion.
/// @return Normalized `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatNormalize(QuatDArg input) noexcept
{
    const ScalarD lenSq = quatLengthSquaredAsScalar(input);
    return vectorToQuat(vectorMul(quatToVector(input), scalarSqrtReciprocal(lenSq)));
}

/// @brief Returns a normalized quaternion using a cross-platform bit-deterministic IEEE-754 path.
/// @param[in] input Source quaternion.
/// @return Deterministically normalized `QuatD`.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatNormalizeDeterministic(QuatDArg input) noexcept
{
    const Vector4D inputV = quatToVector(input);
    const Vector4D inputSq = vectorMul(inputV, inputV);
    volatile gp::Float64 xSq = vectorGetX(inputSq);
    volatile gp::Float64 ySq = vectorGetY(inputSq);
    volatile gp::Float64 zSq = vectorGetZ(inputSq);
    volatile gp::Float64 wSq = vectorGetW(inputSq);
    volatile gp::Float64 sumXy = xSq + ySq;
    volatile gp::Float64 sumZw = zSq + wSq;
    const gp::Float64 lenSq = sumXy + sumZw;

    volatile gp::Float64 len = scalarSqrt(lenSq);
    return vectorToQuat(vectorDiv(inputV, vectorSet(len)));
}

/// @brief Shortest-path normalized linear interpolation (NLERP) between `start` and `end`.
/// @param[in] start Start unit quaternion.
/// @param[in] end End unit quaternion (flipped if `dot(start, end) < 0`).
/// @param[in] alpha Interpolation factor in `[0, 1]`.
/// @return Normalized interpolated `QuatD`.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatLerp(QuatDArg start, QuatDArg end, const gp::Float64 alpha) noexcept
{
    const Vector4D startV = quatToVector(start);
    const Vector4D endV = quatToVector(end);
    const gp::Float64 dot = vectorDot(startV, endV);
    const gp::Float64 bias = dot >= 0.0 ? 1.0 : -1.0;
    const Vector4D interp = vectorMulAdd(vectorMul(endV, bias), alpha, vectorNegMulSub(startV, alpha, startV));
    return quatNormalize(vectorToQuat(interp));
}

#if GP_SSE2_INTRINSICS
/// @brief Shortest-path normalized linear interpolation (NLERP) with a `ScalarD` alpha.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatLerp(QuatDArg start, QuatDArg end, ScalarDArg alpha) noexcept
{
    return quatLerp(start, end, scalarCast(alpha));
}
#endif

/// @brief Shortest-path spherical linear interpolation (SLERP) between `start` and `end`.
/// @details Falls back to linear weights `(1 - alpha, alpha)` when `sin(halfAngle) < 1e-8`.
/// @param[in] start Start unit quaternion.
/// @param[in] end End unit quaternion.
/// @param[in] alpha Interpolation factor in `[0, 1]`.
/// @return Spherically interpolated `QuatD`.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatSlerp(QuatDArg start, QuatDArg end, const gp::Float64 alpha) noexcept
{
    const Vector4D startV = quatToVector(start);
    Vector4D endV = quatToVector(end);
    const ScalarD alphaS = scalarSet(alpha);

    Vector4D cosHalfAngleV = vectorDotAsVector(startV, endV);
    const Mask4D isAngleNegative = vectorLessThan(cosHalfAngleV, vectorZeroD());

    endV = vectorSelect(isAngleNegative, vectorNeg(endV), endV);
    cosHalfAngleV = vectorSelect(isAngleNegative, vectorNeg(cosHalfAngleV), cosHalfAngleV);
    cosHalfAngleV = vectorClamp(cosHalfAngleV, vectorSet(-1.0), vectorSet(1.0));

    const ScalarD cosHalfAngle = vectorGetXAsScalar(cosHalfAngleV);
    const ScalarD halfAngle = scalarAcos(cosHalfAngle);
    const ScalarD one = scalarSet(1.0);
    const ScalarD sinHalfAngle = scalarSqrt(scalarMul(scalarSub(one, cosHalfAngle), scalarAdd(one, cosHalfAngle)));
    const ScalarD invSinHalfAngle = scalarReciprocal(sinHalfAngle);

    const ScalarD startWeight = scalarSub(one, alphaS);
    const ScalarD startAngle = scalarMul(startWeight, halfAngle);
    const ScalarD endAngle = scalarMul(alphaS, halfAngle);
    const Vector4D contributionAngles = vectorSet(startAngle, endAngle, startAngle, endAngle);
    Vector4D contributions = vectorMul(vectorSin(contributionAngles), invSinHalfAngle);

    const Vector4D linearContributions = vectorSet(startWeight, alphaS, startWeight, alphaS);
    const Mask4D isAngleSmall = vectorLessThan(vectorSet(sinHalfAngle), vectorSet(1.0e-8));
    contributions = vectorSelect(isAngleSmall, linearContributions, contributions);

    const Vector4D startContrib = vectorDupX(contributions);
    const Vector4D endContrib = vectorDupY(contributions);
    return vectorToQuat(vectorAdd(vectorMul(startV, startContrib), vectorMul(endV, endContrib)));
}

#if GP_SSE2_INTRINSICS
/// @brief Shortest-path spherical linear interpolation (SLERP) with a `ScalarD` alpha.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatSlerp(QuatDArg start, QuatDArg end, ScalarDArg alpha) noexcept
{
    return quatSlerp(start, end, scalarCast(alpha));
}
#endif

/// @brief Computes the quaternion logarithm of a unit 3D rotation quaternion (`w = 0`, `xyz = axis * halfAngle`).
/// @param[in] input Unit rotation quaternion.
/// @return Pure imaginary logarithm quaternion `[axis * halfAngle, 0]`.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatRotationLog(QuatDArg input) noexcept
{
    const Vector4D inputV = quatToVector(input);
    const ScalarD inputW = scalarClamp(quatGetWAsScalar(input), scalarSet(-1.0), scalarSet(1.0));
    const ScalarD halfAngle = scalarAcos(inputW);
    const ScalarD xyzLen = scalarSet(vectorLength3(inputV));
    Vector4D resultXyz = vectorMul(inputV, scalarDiv(halfAngle, xyzLen));

    const Mask4D isNearIdentity = vectorGreaterThan(vectorSet(inputW), vectorSet(1.0 - 1.0e-8));
    resultXyz = vectorSelect(isNearIdentity, inputV, resultXyz);
    return vectorToQuat(vectorSetW(resultXyz, 0.0));
}

/// @brief Alias for `quatRotationLog` on unit rotation quaternions.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatLog(QuatDArg input) noexcept
{
    return quatRotationLog(input);
}

/// @brief Computes the quaternion exponential of a pure imaginary rotation logarithm (`[axis * halfAngle, 0]`).
/// @param[in] input Pure imaginary quaternion (`w` is ignored).
/// @return Unit rotation quaternion `[sin(halfAngle) * axis, cos(halfAngle)]`.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatRotationExp(QuatDArg input) noexcept
{
    const Vector4D inputV = quatToVector(input);
    const ScalarD inputLen = scalarSet(vectorLength3(inputV));
    const Vector4D inputLenV = vectorSet(inputLen);
    const Vector4D inputNorm = vectorDiv(inputV, inputLenV);
    const Vector4D sinCos = scalarSinCos(inputLen);

    Vector4D resultXyz = vectorMul(inputNorm, vectorDupX(sinCos));
    const Mask4D isNearZero = vectorLessThan(inputLenV, vectorSet(1.0e-8));
    resultXyz = vectorSelect(isNearZero, inputV, resultXyz);

    const Vector4D resultW = vectorDupY(sinCos);
    return vectorToQuat(vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(resultXyz, resultW));
}

/// @brief Alias for `quatRotationExp` on pure imaginary rotation logarithms.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatExp(QuatDArg input) noexcept
{
    return quatRotationExp(input);
}

/// @brief Raises a unit rotation quaternion to a real power: `exp(exponent * log(input))`.
/// @param[in] input Unit rotation quaternion.
/// @param[in] exponent Scalar power.
/// @return Powered unit `QuatD`.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatPow(QuatDArg input, const gp::Float64 exponent) noexcept
{
    return quatRotationExp(quatMul(quatRotationLog(input), exponent));
}

/// @brief Extracts the rotation axis and angle (radians) from a unit quaternion.
/// @param[in] input Unit rotation quaternion.
/// @param[out] outAxis Unit rotation axis (defaults to `[1, 0, 0]` near identity).
/// @param[out] outAngle Rotation angle in radians in `[0, 2*pi]`.
inline void GP_SIMD_CALL quatToAxisAngle(QuatDArg input, Vector4D& outAxis, gp::Float64& outAngle) noexcept
{
    constexpr gp::Float64 kEpsilon = 1.0e-8;
    constexpr gp::Float64 kEpsilonSq = kEpsilon * kEpsilon;

    const ScalarD inputW = scalarClamp(quatGetWAsScalar(input), scalarSet(-1.0), scalarSet(1.0));
    outAngle = scalarCast(scalarAcos(inputW)) * 2.0;

    const gp::Float64 w = quatGetW(input);
    const gp::Float64 scaleSq = scalarMax(1.0 - (w * w), 0.0);
    if (scaleSq >= kEpsilonSq)
    {
        outAxis = vectorMul(quatToVector(input), scalarSqrtReciprocal(scaleSq));
    }
    else
    {
        outAxis = vectorSet(1.0, 0.0, 0.0, 0.0);
    }
}

/// @brief Returns the rotation axis of a unit quaternion (defaults to `[1, 0, 0]` near identity).
/// @param[in] input Unit rotation quaternion.
/// @return Unit rotation axis.
[[nodiscard]] inline Vector4D GP_SIMD_CALL quatGetAxis(QuatDArg input) noexcept
{
    constexpr gp::Float64 kEpsilon = 1.0e-8;
    constexpr gp::Float64 kEpsilonSq = kEpsilon * kEpsilon;

    const gp::Float64 w = quatGetW(input);
    const gp::Float64 scaleSq = scalarMax(1.0 - (w * w), 0.0);
    if (scaleSq >= kEpsilonSq)
    {
        return vectorMul(quatToVector(input), scalarSqrtReciprocal(scaleSq));
    }
    return vectorSet(1.0, 0.0, 0.0, 0.0);
}

/// @brief Returns the rotation angle (radians) of a unit quaternion.
/// @param[in] input Unit rotation quaternion.
/// @return Rotation angle in radians.
[[nodiscard]] inline gp::Float64 GP_SIMD_CALL quatGetAngle(QuatDArg input) noexcept
{
    const ScalarD inputW = scalarClamp(quatGetWAsScalar(input), scalarSet(-1.0), scalarSet(1.0));
    return scalarCast(scalarAcos(inputW)) * 2.0;
}

/// @brief Constructs a unit quaternion from a unit rotation axis and angle (radians).
/// @param[in] axis Unit rotation axis in `[xyz]`.
/// @param[in] angle Rotation angle in radians.
/// @return Unit `QuatD`.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatFromAxisAngle(Vector4DArg axis, const gp::Float64 angle) noexcept
{
    const Vector4D sinCos = scalarSinCos(0.5 * angle);
    const Vector4D sinV = vectorDupX(sinCos);
    const gp::Float64 cosVal = vectorGetY(sinCos);
    return vectorToQuat(vectorSetW(vectorMul(sinV, axis), cosVal));
}

/// @brief Constructs a unit quaternion from Euler Pitch/Yaw/Roll angles (radians), applied Roll -> Pitch -> Yaw.
/// @param[in] pitch Pitch angle around `-Y` axis in radians.
/// @param[in] yaw Yaw angle around `+Z` axis in radians.
/// @param[in] roll Roll angle around `-X` axis in radians.
/// @return Unit `QuatD`.
[[nodiscard]] inline QuatD GP_SIMD_CALL
    quatFromEuler(const gp::Float64 pitch, const gp::Float64 yaw, const gp::Float64 roll) noexcept
{
    gp::Float64 sp = 0.0;
    gp::Float64 cp = 0.0;
    gp::Float64 sy = 0.0;
    gp::Float64 cy = 0.0;
    gp::Float64 sr = 0.0;
    gp::Float64 cr = 0.0;

    scalarSinCos(pitch * 0.5, sp, cp);
    scalarSinCos(yaw * 0.5, sy, cy);
    scalarSinCos(roll * 0.5, sr, cr);

    return quatSet(
        (cr * sp * sy) - (sr * cp * cy),
        (-cr * sp * cy) - (sr * cp * sy),
        (cr * cp * sy) - (sr * sp * cy),
        (cr * cp * cy) + (sr * sp * sy)
    );
}

/// @brief Reconstructs a unit quaternion with non-negative `[w]` from its `[xyz]` vector part.
/// @param[in] xyz Vector containing `[x, y, z]` with `x^2 + y^2 + z^2 <= 1`.
/// @return Reconstructed `QuatD` with `w = sqrt(max(0, 1 - (x^2 + y^2 + z^2)))`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatFromPositiveW(Vector4DArg xyz) noexcept
{
    const gp::Float64 wSq = scalarMax(1.0 - vectorLengthSquared3(xyz), 0.0);
    return vectorToQuat(vectorSetW(xyz, scalarSqrt(wSq)));
}

/// @brief Constructs the shortest-arc unit quaternion rotating unit vector `from` onto unit vector `to`.
/// @param[in] from Normalized source 3D direction.
/// @param[in] to Normalized target 3D direction.
/// @return Unit `QuatD` such that `quatMulVector3(from, result) == to`.
[[nodiscard]] inline QuatD GP_SIMD_CALL quatRotationBetween(Vector4DArg from, Vector4DArg to) noexcept
{
    const gp::Float64 dot = vectorDot3(from, to);
    if (dot >= 1.0 - 1.0e-12)
    {
        return quatIdentityD();
    }

    if (dot <= -1.0 + 1.0e-12)
    {
        Vector4D ortho = vectorCross3(vectorSet(1.0, 0.0, 0.0, 0.0), from);
        if (vectorLengthSquared3(ortho) < 1.0e-12)
        {
            ortho = vectorCross3(vectorSet(0.0, 1.0, 0.0, 0.0), from);
        }
        return vectorToQuat(vectorSetW(vectorNormalize3(ortho), 0.0));
    }

    const Vector4D cross = vectorCross3(from, to);
    return quatNormalize(vectorToQuat(vectorSetW(cross, 1.0 + dot)));
}

/// @brief Returns `true` if no component of `input` is NaN or Inf.
/// @param[in] input Source quaternion.
/// @return `true` if all four components are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL quatIsFinite(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d absMask = _mm_castsi128_pd(_mm_set1_epi64x(static_cast<gp::Int64>(constants::kAbsMaskD)));
    const __m128d absXy = _mm_and_pd(input.xy, absMask);
    const __m128d absZw = _mm_and_pd(input.zw, absMask);
    const __m128d infinity = _mm_set1_pd(gp::NumericLimits<gp::Float64>::infinity());
    const __m128d notFiniteXy = _mm_or_pd(_mm_cmpeq_pd(absXy, infinity), _mm_cmpneq_pd(input.xy, input.xy));
    const __m128d notFiniteZw = _mm_or_pd(_mm_cmpeq_pd(absZw, infinity), _mm_cmpneq_pd(input.zw, input.zw));
    return _mm_movemask_pd(_mm_or_pd(notFiniteXy, notFiniteZw)) == 0;
#elif GP_WASM128_INTRINSICS
    const v128_t infinity = wasm_f64x2_splat(gp::NumericLimits<gp::Float64>::infinity());
    return maskAllTrue(
        Mask4D{ wasm_f64x2_lt(wasm_f64x2_abs(input.xy), infinity), wasm_f64x2_lt(wasm_f64x2_abs(input.zw), infinity) }
    );
#elif GP_NEON64_INTRINSICS
    const float64x2_t infinity = vdupq_n_f64(gp::NumericLimits<gp::Float64>::infinity());
    return maskAllTrue(Mask4D{ vcltq_f64(vabsq_f64(input.xy), infinity), vcltq_f64(vabsq_f64(input.zw), infinity) });
#else
    return scalarIsFinite(quatGetX(input)) && scalarIsFinite(quatGetY(input)) && scalarIsFinite(quatGetZ(input)) &&
           scalarIsFinite(quatGetW(input));
#endif
}

/// @brief Returns `true` if `| ||input||^2 - 1 | <= threshold`.
/// @param[in] input Source quaternion.
/// @param[in] threshold Squared-length tolerance (default `1e-5`).
/// @return `true` if normalized within `threshold`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    quatIsNormalized(QuatDArg input, const gp::Float64 threshold = 1.0e-5) noexcept
{
    return scalarAbs(quatLengthSquared(input) - 1.0) <= threshold;
}

/// @brief Returns `true` if all four components of `lhs` and `rhs` are exactly equal.
/// @param[in] lhs First quaternion.
/// @param[in] rhs Second quaternion.
/// @return `true` if component-wise equal.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL quatAreEqual(QuatDArg lhs, QuatDArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128d xyEq = _mm_cmpeq_pd(lhs.xy, rhs.xy);
    const __m128d zwEq = _mm_cmpeq_pd(lhs.zw, rhs.zw);
    return (_mm_movemask_pd(xyEq) & _mm_movemask_pd(zwEq)) == 3;
#elif GP_WASM128_INTRINSICS
    return maskAllTrue(Mask4D{ wasm_f64x2_eq(lhs.xy, rhs.xy), wasm_f64x2_eq(lhs.zw, rhs.zw) });
#elif GP_NEON64_INTRINSICS
    return maskAllTrue(Mask4D{ vceqq_f64(lhs.xy, rhs.xy), vceqq_f64(lhs.zw, rhs.zw) });
#else
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z && lhs.w == rhs.w;
#endif
}

/// @brief Returns `true` if all four components are within `threshold` of each other.
/// @param[in] lhs First quaternion.
/// @param[in] rhs Second quaternion.
/// @param[in] threshold Per-component tolerance (default `1e-5`).
/// @return `true` if component-wise near equal.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    quatNearEqual(QuatDArg lhs, QuatDArg rhs, const gp::Float64 threshold = 1.0e-5) noexcept
{
    return vectorAllNearEqual(quatToVector(lhs), quatToVector(rhs), threshold);
}

/// @brief Returns `true` if the rotation angle of `input` is within `thresholdAngle` radians of zero.
/// @param[in] input Unit rotation quaternion.
/// @param[in] thresholdAngle Maximum angle in radians (default `2.82729655e-7` = `2 * acos(1 - 1e-14)`).
/// @return `true` if near identity (invariant to quaternion sign `q` vs `-q`).
[[nodiscard]] inline bool GP_SIMD_CALL
    quatNearIdentity(QuatDArg input, const gp::Float64 thresholdAngle = 2.82729655e-7) noexcept
{
    const ScalarD inputW = quatGetWAsScalar(input);
    const ScalarD absW = scalarMin(scalarAbs(inputW), scalarSet(1.0));
    const gp::Float64 positiveWAngle = scalarAcos(scalarCast(absW)) * 2.0;
    return positiveWAngle <= thresholdAngle;
}

/// @brief Per-component selection: `mask != 0 ? ifTrue : ifFalse`.
/// @param[in] mask Lane selection mask.
/// @param[in] ifTrue Lanes selected where mask is true.
/// @param[in] ifFalse Lanes selected where mask is false.
/// @return Selected `QuatD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL quatSelect(Mask4DArg mask, QuatDArg ifTrue, QuatDArg ifFalse) noexcept
{
    return vectorToQuat(vectorSelect(mask, quatToVector(ifTrue), quatToVector(ifFalse)));
}

}   // namespace gp::simd
