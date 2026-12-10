// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/mask/Mask4F.hpp"   // IWYU pragma: keep
#include "maths/simd/quat/QuatCommon.hpp"
#include "maths/simd/scalar/ScalarF.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdConstants.hpp"
#include "maths/simd/SimdMemory.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "templates/NumericLimits.hpp"

namespace gp::simd
{

/// @brief Loads an unaligned `QuatF` from four contiguous `Float32` values `[x, y, z, w]`.
/// @param[in] input Pointer to 4 readable `Float32` values.
/// @return Loaded `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatLoad(const gp::Float32* const input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_loadu_ps(input);
#elif GP_WASM128_INTRINSICS
    return wasm_v128_load(input);
#elif GP_NEON_INTRINSICS
    return vld1q_f32(input);
#else
    return quatSet(input[0], input[1], input[2], input[3]);
#endif
}

/// @brief Loads an unaligned `QuatF` from a packed `Float4F`.
/// @param[in] input Pointer to source `Float4F`.
/// @return Loaded `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatLoad(const Float4F* const input) noexcept
{
    return quatLoad(&input->x);
}

/// @brief Reinterprets a `Vector4F` as a `QuatF` with zero instruction cost.
/// @param[in] input Source vector.
/// @return `QuatF` sharing the same lane values.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL vectorToQuat(Vector4FArg input) noexcept
{
#if GP_SSE2_INTRINSICS || GP_NEON_INTRINSICS || GP_WASM128_INTRINSICS
    return input;
#else
    return QuatF{ input.x, input.y, input.z, input.w };
#endif
}

/// @brief Narrowing cast from `QuatD` to `QuatF`.
/// @param[in] input Double-precision quaternion.
/// @return Single-precision quaternion.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatCast(QuatDArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    // Avoid _mm_shuffle_ps here due to MSVC 19.34-19.44 constant-folding bug when xy == zw.
    return _mm_movelh_ps(_mm_cvtpd_ps(input.xy), _mm_cvtpd_ps(input.zw));
#elif GP_WASM128_INTRINSICS
    return wasm_i32x4_shuffle(
        wasm_f32x4_demote_f64x2_zero(input.xy), wasm_f32x4_demote_f64x2_zero(input.zw), 0, 1, 4, 5
    );
#elif GP_NEON64_INTRINSICS
    return vcvt_high_f32_f64(vcvt_f32_f64(input.xy), input.zw);
#else
    return quatSet(
        static_cast<gp::Float32>(input.x),
        static_cast<gp::Float32>(input.y),
        static_cast<gp::Float32>(input.z),
        static_cast<gp::Float32>(input.w)
    );
#endif
}

/// @brief Stores all four lanes of a `QuatF` to unaligned memory `[x, y, z, w]`.
/// @param[in] input Source quaternion.
/// @param[out] output Pointer to 4 writable `Float32` slots.
GP_FORCEINLINE void GP_SIMD_CALL quatStore(QuatFArg input, gp::Float32* const output) noexcept
{
#if GP_SSE2_INTRINSICS
    _mm_storeu_ps(output, input);
#elif GP_WASM128_INTRINSICS
    wasm_v128_store(output, input);
#elif GP_NEON_INTRINSICS
    vst1q_f32(output, input);
#else
    output[0] = input.x;
    output[1] = input.y;
    output[2] = input.z;
    output[3] = input.w;
#endif
}

/// @brief Stores all four lanes of a `QuatF` into a packed `Float4F`.
/// @param[in] input Source quaternion.
/// @param[out] output Destination `Float4F`.
GP_FORCEINLINE void GP_SIMD_CALL quatStore(QuatFArg input, Float4F* const output) noexcept
{
    quatStore(input, &output->x);
}

/// @brief Returns the `[x]` imaginary component of a `QuatF`.
/// @param[in] input Source quaternion.
/// @return `[x]` lane value.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL quatGetX(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(input);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_extract_lane(input, 0);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_f32(input, 0);
#else
    return input.x;
#endif
}

/// @brief Returns the `[x]` imaginary component as a `ScalarF`.
/// @param[in] input Source quaternion.
/// @return `[x]` lane as `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL quatGetXAsScalar(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarF{ input };
#else
    return quatGetX(input);
#endif
}

/// @brief Returns the `[y]` imaginary component of a `QuatF`.
/// @param[in] input Source quaternion.
/// @return `[y]` lane value.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL quatGetY(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(_mm_shuffle_ps(input, input, _MM_SHUFFLE(1, 1, 1, 1)));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_extract_lane(input, 1);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_f32(input, 1);
#else
    return input.y;
#endif
}

/// @brief Returns the `[y]` imaginary component as a `ScalarF`.
/// @param[in] input Source quaternion.
/// @return `[y]` lane as `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL quatGetYAsScalar(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarF{ _mm_shuffle_ps(input, input, _MM_SHUFFLE(1, 1, 1, 1)) };
#else
    return quatGetY(input);
#endif
}

/// @brief Returns the `[z]` imaginary component of a `QuatF`.
/// @param[in] input Source quaternion.
/// @return `[z]` lane value.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL quatGetZ(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(_mm_shuffle_ps(input, input, _MM_SHUFFLE(2, 2, 2, 2)));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_extract_lane(input, 2);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_f32(input, 2);
#else
    return input.z;
#endif
}

/// @brief Returns the `[z]` imaginary component as a `ScalarF`.
/// @param[in] input Source quaternion.
/// @return `[z]` lane as `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL quatGetZAsScalar(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarF{ _mm_shuffle_ps(input, input, _MM_SHUFFLE(2, 2, 2, 2)) };
#else
    return quatGetZ(input);
#endif
}

/// @brief Returns the `[w]` real (scalar) component of a `QuatF`.
/// @param[in] input Source quaternion.
/// @return `[w]` lane value.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL quatGetW(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_cvtss_f32(_mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 3, 3, 3)));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_extract_lane(input, 3);
#elif GP_NEON_INTRINSICS
    return vgetq_lane_f32(input, 3);
#else
    return input.w;
#endif
}

/// @brief Returns the `[w]` real (scalar) component as a `ScalarF`.
/// @param[in] input Source quaternion.
/// @return `[w]` lane as `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL quatGetWAsScalar(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return ScalarF{ _mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 3, 3, 3)) };
#else
    return quatGetW(input);
#endif
}

/// @brief Sets the `[x]` imaginary component and returns the modified `QuatF`.
/// @param[in] input Source quaternion.
/// @param[in] laneValue Replacement `[x]` value.
/// @return Modified `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatSetX(QuatFArg input, const gp::Float32 laneValue) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_move_ss(input, _mm_set_ss(laneValue));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_replace_lane(input, 0, laneValue);
#elif GP_NEON_INTRINSICS
    return vsetq_lane_f32(laneValue, input, 0);
#else
    return QuatF{ laneValue, input.y, input.z, input.w };
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Sets the `[x]` imaginary component from a `ScalarF` and returns the modified `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatSetX(QuatFArg input, ScalarFArg laneValue) noexcept
{
    return _mm_move_ss(input, laneValue.value);
}
#endif

/// @brief Sets the `[y]` imaginary component and returns the modified `QuatF`.
/// @param[in] input Source quaternion.
/// @param[in] laneValue Replacement `[y]` value.
/// @return Modified `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatSetY(QuatFArg input, const gp::Float32 laneValue) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_insert_ps(input, _mm_set_ss(laneValue), 0x10);
#elif GP_SSE2_INTRINSICS
    const __m128 yxzw = _mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 2, 0, 1));
    const __m128 vxzw = _mm_move_ss(yxzw, _mm_set_ss(laneValue));
    return _mm_shuffle_ps(vxzw, vxzw, _MM_SHUFFLE(3, 2, 0, 1));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_replace_lane(input, 1, laneValue);
#elif GP_NEON_INTRINSICS
    return vsetq_lane_f32(laneValue, input, 1);
#else
    return QuatF{ input.x, laneValue, input.z, input.w };
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Sets the `[y]` imaginary component from a `ScalarF` and returns the modified `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatSetY(QuatFArg input, ScalarFArg laneValue) noexcept
{
    #if GP_SSE4_INTRINSICS
    return _mm_insert_ps(input, laneValue.value, 0x10);
    #else
    const __m128 yxzw = _mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 2, 0, 1));
    const __m128 vxzw = _mm_move_ss(yxzw, laneValue.value);
    return _mm_shuffle_ps(vxzw, vxzw, _MM_SHUFFLE(3, 2, 0, 1));
    #endif
}
#endif

/// @brief Sets the `[z]` imaginary component and returns the modified `QuatF`.
/// @param[in] input Source quaternion.
/// @param[in] laneValue Replacement `[z]` value.
/// @return Modified `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatSetZ(QuatFArg input, const gp::Float32 laneValue) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_insert_ps(input, _mm_set_ss(laneValue), 0x20);
#elif GP_SSE2_INTRINSICS
    const __m128 zyxw = _mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 0, 1, 2));
    const __m128 vyxw = _mm_move_ss(zyxw, _mm_set_ss(laneValue));
    return _mm_shuffle_ps(vyxw, vyxw, _MM_SHUFFLE(3, 0, 1, 2));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_replace_lane(input, 2, laneValue);
#elif GP_NEON_INTRINSICS
    return vsetq_lane_f32(laneValue, input, 2);
#else
    return QuatF{ input.x, input.y, laneValue, input.w };
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Sets the `[z]` imaginary component from a `ScalarF` and returns the modified `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatSetZ(QuatFArg input, ScalarFArg laneValue) noexcept
{
    #if GP_SSE4_INTRINSICS
    return _mm_insert_ps(input, laneValue.value, 0x20);
    #else
    const __m128 zyxw = _mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 0, 1, 2));
    const __m128 vyxw = _mm_move_ss(zyxw, laneValue.value);
    return _mm_shuffle_ps(vyxw, vyxw, _MM_SHUFFLE(3, 0, 1, 2));
    #endif
}
#endif

/// @brief Sets the `[w]` real component and returns the modified `QuatF`.
/// @param[in] input Source quaternion.
/// @param[in] laneValue Replacement `[w]` value.
/// @return Modified `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatSetW(QuatFArg input, const gp::Float32 laneValue) noexcept
{
#if GP_SSE4_INTRINSICS
    return _mm_insert_ps(input, _mm_set_ss(laneValue), 0x30);
#elif GP_SSE2_INTRINSICS
    const __m128 wyzx = _mm_shuffle_ps(input, input, _MM_SHUFFLE(0, 2, 1, 3));
    const __m128 vyzx = _mm_move_ss(wyzx, _mm_set_ss(laneValue));
    return _mm_shuffle_ps(vyzx, vyzx, _MM_SHUFFLE(0, 2, 1, 3));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_replace_lane(input, 3, laneValue);
#elif GP_NEON_INTRINSICS
    return vsetq_lane_f32(laneValue, input, 3);
#else
    return QuatF{ input.x, input.y, input.z, laneValue };
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Sets the `[w]` real component from a `ScalarF` and returns the modified `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatSetW(QuatFArg input, ScalarFArg laneValue) noexcept
{
    #if GP_SSE4_INTRINSICS
    return _mm_insert_ps(input, laneValue.value, 0x30);
    #else
    const __m128 wyzx = _mm_shuffle_ps(input, input, _MM_SHUFFLE(0, 2, 1, 3));
    const __m128 vyzx = _mm_move_ss(wyzx, laneValue.value);
    return _mm_shuffle_ps(vyzx, vyzx, _MM_SHUFFLE(0, 2, 1, 3));
    #endif
}
#endif

/// @brief Returns the quaternion conjugate `[-x, -y, -z, w]` (inverse for unit quaternions).
/// @param[in] input Source quaternion.
/// @return Conjugated `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatConjugate(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 signs = _mm_set_ps(0.0f, -0.0f, -0.0f, -0.0f);
    return _mm_xor_ps(input, signs);
#elif GP_WASM128_INTRINSICS
    const v128_t signs = wasm_f32x4_const(-0.0f, -0.0f, -0.0f, 0.0f);
    return wasm_v128_xor(input, signs);
#else
    return quatSet(-quatGetX(input), -quatGetY(input), -quatGetZ(input), quatGetW(input));
#endif
}

/// @brief Returns the component-wise negated quaternion `[-x, -y, -z, -w]`.
/// @param[in] input Source quaternion.
/// @return Negated `QuatF` representing the same 3D rotation on the opposite hemisphere.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatNeg(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_xor_ps(input, _mm_set_ps1(-0.0f));
#elif GP_WASM128_INTRINSICS
    return wasm_v128_xor(input, wasm_f32x4_const(-0.0f, -0.0f, -0.0f, -0.0f));
#elif GP_NEON_INTRINSICS
    return vnegq_f32(input);
#else
    return quatSet(-input.x, -input.y, -input.z, -input.w);
#endif
}

/// @brief Ensures the real component `[w]` is non-negative by negating all four lanes if `w < 0`.
/// @param[in] input Source quaternion.
/// @return Equivalent rotation quaternion with `w >= 0`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatEnsurePositiveW(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 wBroadcast = _mm_shuffle_ps(input, input, _MM_SHUFFLE(3, 3, 3, 3));
    const __m128 signMask = _mm_and_ps(wBroadcast, _mm_set_ps1(-0.0f));
    return _mm_xor_ps(input, signMask);
#elif GP_WASM128_INTRINSICS
    const v128_t wBroadcast = wasm_i32x4_shuffle(input, input, 3, 3, 3, 3);
    const v128_t signMask = wasm_v128_and(wBroadcast, wasm_f32x4_splat(-0.0f));
    return wasm_v128_xor(input, signMask);
#else
    return quatGetW(input) >= 0.0f ? input : quatNeg(input);
#endif
}

/// @brief Component-wise addition of two quaternions.
/// @param[in] lhs Left operand.
/// @param[in] rhs Right operand.
/// @return `lhs + rhs`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatAdd(QuatFArg lhs, QuatFArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_add_ps(lhs, rhs);
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_add(lhs, rhs);
#elif GP_NEON_INTRINSICS
    return vaddq_f32(lhs, rhs);
#else
    return quatSet(lhs.x + rhs.x, lhs.y + rhs.y, lhs.z + rhs.z, lhs.w + rhs.w);
#endif
}

/// @brief Composes two quaternions in left-to-right RTM order: `localToWorld = quatMul(localToObject, objectToWorld)`.
/// @param[in] lhs First rotation applied.
/// @param[in] rhs Second rotation applied.
/// @return Composed `QuatF`.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatMul(QuatFArg lhs, QuatFArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 controlWzyx = _mm_set_ps(-0.0f, 0.0f, -0.0f, 0.0f);
    const __m128 controlZwxy = _mm_set_ps(-0.0f, -0.0f, 0.0f, 0.0f);
    const __m128 controlYxwz = _mm_set_ps(-0.0f, 0.0f, 0.0f, -0.0f);

    const __m128 rXxxx = _mm_shuffle_ps(rhs, rhs, _MM_SHUFFLE(0, 0, 0, 0));
    const __m128 rYyyy = _mm_shuffle_ps(rhs, rhs, _MM_SHUFFLE(1, 1, 1, 1));
    const __m128 rZzzz = _mm_shuffle_ps(rhs, rhs, _MM_SHUFFLE(2, 2, 2, 2));
    const __m128 rWwww = _mm_shuffle_ps(rhs, rhs, _MM_SHUFFLE(3, 3, 3, 3));

    const __m128 lxrw = _mm_mul_ps(rWwww, lhs);
    const __m128 lWzyx = _mm_shuffle_ps(lhs, lhs, _MM_SHUFFLE(0, 1, 2, 3));

    const __m128 lwrx = _mm_xor_ps(_mm_mul_ps(rXxxx, lWzyx), controlWzyx);
    const __m128 lZwxy = _mm_shuffle_ps(lWzyx, lWzyx, _MM_SHUFFLE(2, 3, 0, 1));

    const __m128 lzry = _mm_xor_ps(_mm_mul_ps(rYyyy, lZwxy), controlZwxy);
    const __m128 lYxwz = _mm_shuffle_ps(lZwxy, lZwxy, _MM_SHUFFLE(0, 1, 2, 3));

    const __m128 lyrz = _mm_xor_ps(_mm_mul_ps(rZzzz, lYxwz), controlYxwz);

    const __m128 result0 = _mm_add_ps(lxrw, lwrx);
    const __m128 result1 = _mm_add_ps(lzry, lyrz);
    return _mm_add_ps(result0, result1);
#elif GP_WASM128_INTRINSICS
    const v128_t controlWzyx = wasm_f32x4_const(0.0f, -0.0f, 0.0f, -0.0f);
    const v128_t controlZwxy = wasm_f32x4_const(0.0f, 0.0f, -0.0f, -0.0f);
    const v128_t controlYxwz = wasm_f32x4_const(-0.0f, 0.0f, 0.0f, -0.0f);

    const v128_t rXxxx = wasm_i32x4_shuffle(rhs, rhs, 0, 0, 0, 0);
    const v128_t rYyyy = wasm_i32x4_shuffle(rhs, rhs, 1, 1, 1, 1);
    const v128_t rZzzz = wasm_i32x4_shuffle(rhs, rhs, 2, 2, 2, 2);
    const v128_t rWwww = wasm_i32x4_shuffle(rhs, rhs, 3, 3, 3, 3);

    const v128_t lxrw = wasm_f32x4_mul(rWwww, lhs);
    const v128_t lWzyx = wasm_i32x4_shuffle(lhs, lhs, 3, 2, 1, 0);

    const v128_t lwrx = wasm_v128_xor(wasm_f32x4_mul(rXxxx, lWzyx), controlWzyx);
    const v128_t lZwxy = wasm_i32x4_shuffle(lWzyx, lWzyx, 1, 0, 3, 2);

    const v128_t lzry = wasm_v128_xor(wasm_f32x4_mul(rYyyy, lZwxy), controlZwxy);
    const v128_t lYxwz = wasm_i32x4_shuffle(lZwxy, lZwxy, 3, 2, 1, 0);

    const v128_t lyrz = wasm_v128_xor(wasm_f32x4_mul(rZzzz, lYxwz), controlYxwz);

    return wasm_f32x4_add(wasm_f32x4_add(lxrw, lwrx), wasm_f32x4_add(lzry, lyrz));
#elif GP_NEON64_INTRINSICS
    const float32x4_t yxwz = vrev64q_f32(lhs);
    const float32x4_t negLhs = vnegq_f32(lhs);
    const float32x4x2_t trn = vtrnq_f32(yxwz, negLhs);
    const float32x4_t lWzyx = vcombine_f32(vget_high_f32(trn.val[0]), vget_low_f32(trn.val[0]));
    const float32x4_t lZwxy = vcombine_f32(vget_high_f32(lhs), vget_low_f32(negLhs));
    const float32x4_t negWzyx = vnegq_f32(lWzyx);
    const float32x4_t lYxwz = vcombine_f32(vget_high_f32(negWzyx), vget_low_f32(lWzyx));

    const float32x2_t rXy = vget_low_f32(rhs);
    const float32x2_t rZw = vget_high_f32(rhs);

    const float32x4_t r0 = vmulq_lane_f32(lhs, rZw, 1);
    const float32x4_t r1 = vfmaq_lane_f32(r0, lWzyx, rXy, 0);
    const float32x4_t r2 = vfmaq_lane_f32(r1, lZwxy, rXy, 1);
    return vfmaq_lane_f32(r2, lYxwz, rZw, 0);
#else
    const gp::Float32 lx = quatGetX(lhs);
    const gp::Float32 ly = quatGetY(lhs);
    const gp::Float32 lz = quatGetZ(lhs);
    const gp::Float32 lw = quatGetW(lhs);

    const gp::Float32 rx = quatGetX(rhs);
    const gp::Float32 ry = quatGetY(rhs);
    const gp::Float32 rz = quatGetZ(rhs);
    const gp::Float32 rw = quatGetW(rhs);

    const gp::Float32 x = (rw * lx) + (rx * lw) + (ry * lz) - (rz * ly);
    const gp::Float32 y = (rw * ly) - (rx * lz) + (ry * lw) + (rz * lx);
    const gp::Float32 z = (rw * lz) + (rx * ly) - (ry * lx) + (rz * lw);
    const gp::Float32 w = (rw * lw) - (rx * lx) - (ry * ly) - (rz * lz);
    return quatSet(x, y, z, w);
#endif
}

/// @brief Multiplies all four components of a quaternion by a scalar.
/// @param[in] quat Source quaternion.
/// @param[in] scalar Scalar multiplier.
/// @return Scaled `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatMul(QuatFArg quat, const gp::Float32 scalar) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_mul_ps(quat, _mm_set_ps1(scalar));
#elif GP_WASM128_INTRINSICS
    return wasm_f32x4_mul(quat, wasm_f32x4_splat(scalar));
#elif GP_NEON_INTRINSICS
    return vmulq_n_f32(quat, scalar);
#else
    return quatSet(quat.x * scalar, quat.y * scalar, quat.z * scalar, quat.w * scalar);
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Multiplies all four components of a quaternion by a `ScalarF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatMul(QuatFArg quat, ScalarFArg scalar) noexcept
{
    return _mm_mul_ps(quat, _mm_shuffle_ps(scalar.value, scalar.value, _MM_SHUFFLE(0, 0, 0, 0)));
}
#endif

/// @brief Rotates a 3D vector by a quaternion: `worldPosition = quatMulVector3(localVector, localToWorld)`.
/// @param[in] vector Input 3D vector (`[w]` is ignored; output `[w]` is undefined).
/// @param[in] rotation Rotation quaternion.
/// @return Rotated 3D vector.
[[nodiscard]] inline Vector4F GP_SIMD_CALL quatMulVector3(Vector4FArg vector, QuatFArg rotation) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 invRotation = quatConjugate(rotation);

    __m128 temp;
    {
        const __m128 rotTmp0 = _mm_shuffle_ps(rotation, invRotation, _MM_SHUFFLE(3, 0, 2, 1));
        const __m128 rotTmp1 = _mm_shuffle_ps(rotation, invRotation, _MM_SHUFFLE(3, 1, 2, 0));

        const __m128 vXxxx = _mm_shuffle_ps(vector, vector, _MM_SHUFFLE(0, 0, 0, 0));
        const __m128 vYyyy = _mm_shuffle_ps(vector, vector, _MM_SHUFFLE(1, 1, 1, 1));
        const __m128 vZzzz = _mm_shuffle_ps(vector, vector, _MM_SHUFFLE(2, 2, 2, 2));

        const __m128 rotTmp2 = _mm_shuffle_ps(rotTmp0, rotTmp1, _MM_SHUFFLE(0, 2, 1, 3));
        const __m128 lwrx = _mm_mul_ps(vXxxx, rotTmp2);

        const __m128 rotTmp3 = _mm_shuffle_ps(invRotation, rotation, _MM_SHUFFLE(1, 0, 3, 2));
        const __m128 lzry = _mm_mul_ps(vYyyy, rotTmp3);

        const __m128 rotTmp4 = _mm_shuffle_ps(rotTmp0, rotTmp1, _MM_SHUFFLE(1, 3, 2, 0));
        const __m128 lyrz = _mm_mul_ps(vZzzz, rotTmp4);

        temp = _mm_add_ps(_mm_add_ps(lwrx, lzry), lyrz);
    }

    {
        const __m128 rotTmp0 = _mm_shuffle_ps(rotation, invRotation, _MM_SHUFFLE(2, 0, 2, 0));

        const __m128 rXxxx = _mm_shuffle_ps(rotTmp0, rotTmp0, _MM_SHUFFLE(2, 0, 2, 0));
        const __m128 rYyyy = _mm_shuffle_ps(rotation, invRotation, _MM_SHUFFLE(1, 1, 1, 1));
        const __m128 rZzzz = _mm_shuffle_ps(rotTmp0, rotTmp0, _MM_SHUFFLE(3, 1, 1, 3));
        const __m128 rWwww = _mm_shuffle_ps(rotation, rotation, _MM_SHUFFLE(3, 3, 3, 3));

        const __m128 lxrw = _mm_mul_ps(rWwww, temp);

        const __m128 tWzyx = _mm_shuffle_ps(temp, temp, _MM_SHUFFLE(0, 1, 2, 3));
        const __m128 lwrx = _mm_mul_ps(rXxxx, tWzyx);

        const __m128 tZwxy = _mm_shuffle_ps(tWzyx, tWzyx, _MM_SHUFFLE(2, 3, 0, 1));
        const __m128 lzry = _mm_mul_ps(rYyyy, tZwxy);

        const __m128 tYxwz = _mm_shuffle_ps(tZwxy, tZwxy, _MM_SHUFFLE(0, 1, 2, 3));
        const __m128 lyrz = _mm_mul_ps(rZzzz, tYxwz);

        return _mm_add_ps(_mm_add_ps(lxrw, lwrx), _mm_add_ps(lzry, lyrz));
    }
#elif GP_WASM128_INTRINSICS
    const v128_t invRotation = quatConjugate(rotation);

    v128_t temp;
    {
        const v128_t rotTmp0 = wasm_i32x4_shuffle(rotation, invRotation, 1, 2, 4, 7);
        const v128_t rotTmp1 = wasm_i32x4_shuffle(rotation, invRotation, 0, 2, 5, 7);

        const v128_t vXxxx = wasm_i32x4_shuffle(vector, vector, 0, 0, 0, 0);
        const v128_t vYyyy = wasm_i32x4_shuffle(vector, vector, 1, 1, 1, 1);
        const v128_t vZzzz = wasm_i32x4_shuffle(vector, vector, 2, 2, 2, 2);

        const v128_t rotTmp2 = wasm_i32x4_shuffle(rotTmp0, rotTmp1, 3, 1, 6, 4);
        const v128_t lwrx = wasm_f32x4_mul(vXxxx, rotTmp2);

        const v128_t rotTmp3 = wasm_i32x4_shuffle(invRotation, rotation, 2, 3, 4, 5);
        const v128_t lzry = wasm_f32x4_mul(vYyyy, rotTmp3);

        const v128_t rotTmp4 = wasm_i32x4_shuffle(rotTmp0, rotTmp1, 0, 2, 7, 5);
        const v128_t lyrz = wasm_f32x4_mul(vZzzz, rotTmp4);

        temp = wasm_f32x4_add(wasm_f32x4_add(lwrx, lzry), lyrz);
    }

    {
        const v128_t rotTmp0 = wasm_i32x4_shuffle(rotation, invRotation, 0, 2, 4, 6);

        const v128_t rXxxx = wasm_i32x4_shuffle(rotTmp0, rotTmp0, 0, 2, 0, 2);
        const v128_t rYyyy = wasm_i32x4_shuffle(rotation, invRotation, 1, 1, 5, 5);
        const v128_t rZzzz = wasm_i32x4_shuffle(rotTmp0, rotTmp0, 3, 1, 1, 3);
        const v128_t rWwww = wasm_i32x4_shuffle(rotation, rotation, 3, 3, 3, 3);

        const v128_t lxrw = wasm_f32x4_mul(rWwww, temp);

        const v128_t tWzyx = wasm_i32x4_shuffle(temp, temp, 3, 2, 1, 0);
        const v128_t lwrx = wasm_f32x4_mul(rXxxx, tWzyx);

        const v128_t tZwxy = wasm_i32x4_shuffle(tWzyx, tWzyx, 1, 0, 3, 2);
        const v128_t lzry = wasm_f32x4_mul(rYyyy, tZwxy);

        const v128_t tYxwz = wasm_i32x4_shuffle(tZwxy, tZwxy, 3, 2, 1, 0);
        const v128_t lyrz = wasm_f32x4_mul(rZzzz, tYxwz);

        return wasm_f32x4_add(wasm_f32x4_add(lxrw, lwrx), wasm_f32x4_add(lzry, lyrz));
    }
#else
    const QuatF vectorQuat = quatSetW(vectorToQuat(vector), 0.0f);
    const QuatF invRotation = quatConjugate(rotation);
    return quatToVector(quatMul(quatMul(invRotation, vectorQuat), rotation));
#endif
}

/// @brief Rotates a 3D vector by a unit quaternion using Rodrigues' double-cross identity.
/// @details Assumes `rotation` is normalized (`||rotation|| == 1`). Computes
///          `v + 2 * cross(q.xyz, cross(q.xyz, v) + q.w * v)`.
/// @param[in] vector Input 3D vector.
/// @param[in] rotation Unit rotation quaternion.
/// @return Rotated 3D vector (`[w]` preserved from `vector`).
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL quatMulVector3NoScale(Vector4FArg vector, QuatFArg rotation) noexcept
{
    const Vector4F qVec = quatToVector(rotation);
    const Vector4F qW = vectorDupW(qVec);
    const Vector4F t = vectorMul(vectorCross3(qVec, vector), 2.0f);
    return vectorAdd(vector, vectorMulAdd(qW, t, vectorCross3(qVec, t)));
}

/// @brief Computes the 4D quaternion dot product `lhs . rhs`.
/// @param[in] lhs First quaternion.
/// @param[in] rhs Second quaternion.
/// @return Dot product as `Float32`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL quatDot(QuatFArg lhs, QuatFArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 prod = _mm_mul_ps(lhs, rhs);
    const __m128 shuf = _mm_shuffle_ps(prod, prod, _MM_SHUFFLE(0, 0, 3, 2));
    const __m128 sum0 = _mm_add_ps(prod, shuf);
    const __m128 sum1 = _mm_add_ps(sum0, _mm_shuffle_ps(sum0, sum0, _MM_SHUFFLE(0, 0, 0, 1)));
    return _mm_cvtss_f32(sum1);
#elif GP_WASM128_INTRINSICS
    const v128_t prod = wasm_f32x4_mul(lhs, rhs);
    const v128_t sum0 = wasm_f32x4_add(prod, wasm_i32x4_shuffle(prod, prod, 2, 3, 0, 1));
    const v128_t sum1 = wasm_f32x4_add(sum0, wasm_i32x4_shuffle(sum0, sum0, 1, 0, 3, 2));
    return wasm_f32x4_extract_lane(sum1, 0);
#else
    return (quatGetX(lhs) * quatGetX(rhs)) + (quatGetY(lhs) * quatGetY(rhs)) + (quatGetZ(lhs) * quatGetZ(rhs)) +
           (quatGetW(lhs) * quatGetW(rhs));
#endif
}

/// @brief Computes the 4D quaternion dot product as a `ScalarF`.
/// @param[in] lhs First quaternion.
/// @param[in] rhs Second quaternion.
/// @return Dot product as `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL quatDotAsScalar(QuatFArg lhs, QuatFArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 prod = _mm_mul_ps(lhs, rhs);
    const __m128 shuf = _mm_shuffle_ps(prod, prod, _MM_SHUFFLE(0, 0, 3, 2));
    const __m128 sum0 = _mm_add_ps(prod, shuf);
    const __m128 sum1 = _mm_add_ps(sum0, _mm_shuffle_ps(sum0, sum0, _MM_SHUFFLE(0, 0, 0, 1)));
    return ScalarF{ sum1 };
#else
    return quatDot(lhs, rhs);
#endif
}

/// @brief Returns the squared norm of a quaternion.
/// @param[in] input Source quaternion.
/// @return `||input||^2`.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL quatLengthSquared(QuatFArg input) noexcept
{
    return quatDot(input, input);
}

/// @brief Returns the squared norm of a quaternion as a `ScalarF`.
/// @param[in] input Source quaternion.
/// @return `||input||^2` as `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL quatLengthSquaredAsScalar(QuatFArg input) noexcept
{
    return quatDotAsScalar(input, input);
}

/// @brief Returns the Euclidean norm `||input||` of a quaternion.
/// @param[in] input Source quaternion.
/// @return Quaternion norm.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL quatLength(QuatFArg input) noexcept
{
    return scalarCast(scalarSqrt(quatLengthSquaredAsScalar(input)));
}

/// @brief Returns the Euclidean norm `||input||` as a `ScalarF`.
/// @param[in] input Source quaternion.
/// @return Quaternion norm as `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL quatLengthAsScalar(QuatFArg input) noexcept
{
    return scalarSqrt(quatLengthSquaredAsScalar(input));
}

/// @brief Returns the reciprocal norm `1 / ||input||` of a quaternion.
/// @param[in] input Source quaternion.
/// @return Reciprocal norm.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL quatLengthReciprocal(QuatFArg input) noexcept
{
    return scalarCast(scalarSqrtReciprocal(quatLengthSquaredAsScalar(input)));
}

/// @brief Returns the reciprocal norm `1 / ||input||` as a `ScalarF`.
/// @param[in] input Source quaternion.
/// @return Reciprocal norm as `ScalarF`.
[[nodiscard]] GP_FORCEINLINE ScalarF GP_SIMD_CALL quatLengthReciprocalAsScalar(QuatFArg input) noexcept
{
    return scalarSqrtReciprocal(quatLengthSquaredAsScalar(input));
}

/// @brief Returns a unit-length normalized quaternion.
/// @note Result is undefined if `input` is zero or non-finite.
/// @param[in] input Source quaternion.
/// @return Normalized `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatNormalize(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 prod = _mm_mul_ps(input, input);
    const __m128 shuf = _mm_shuffle_ps(prod, prod, _MM_SHUFFLE(0, 0, 3, 2));
    const __m128 sum0 = _mm_add_ps(prod, shuf);
    const __m128 dot = _mm_add_ps(sum0, _mm_shuffle_ps(sum0, sum0, _MM_SHUFFLE(0, 0, 0, 1)));
    const __m128 lenS = _mm_sqrt_ss(dot);
    const __m128 len = _mm_shuffle_ps(lenS, lenS, _MM_SHUFFLE(0, 0, 0, 0));
    return _mm_div_ps(input, len);
#elif GP_WASM128_INTRINSICS
    const v128_t prod = wasm_f32x4_mul(input, input);
    const v128_t sum0 = wasm_f32x4_add(prod, wasm_i32x4_shuffle(prod, prod, 2, 3, 0, 1));
    const v128_t dot = wasm_f32x4_add(sum0, wasm_i32x4_shuffle(sum0, sum0, 1, 0, 3, 2));
    return wasm_f32x4_div(input, wasm_f32x4_sqrt(dot));
#elif GP_NEON_INTRINSICS
    const gp::Float32 invLen = 1.0f / scalarSqrt(quatLengthSquared(input));
    return quatMul(input, invLen);
#else
    const gp::Float32 invLen = quatLengthReciprocal(input);
    return quatMul(input, invLen);
#endif
}

/// @brief Returns a normalized quaternion using a cross-platform bit-deterministic IEEE-754 path.
/// @param[in] input Source quaternion.
/// @return Deterministically normalized `QuatF`.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatNormalizeDeterministic(QuatFArg input) noexcept
{
    const Vector4F inputV = quatToVector(input);
    const Vector4F inputSq = vectorMul(inputV, inputV);
    volatile gp::Float32 xSq = vectorGetX(inputSq);
    volatile gp::Float32 ySq = vectorGetY(inputSq);
    volatile gp::Float32 zSq = vectorGetZ(inputSq);
    volatile gp::Float32 wSq = vectorGetW(inputSq);
    volatile gp::Float32 sumXy = xSq + ySq;
    volatile gp::Float32 sumZw = zSq + wSq;
    const gp::Float32 lenSq = sumXy + sumZw;

    volatile gp::Float64 len = scalarSqrt(static_cast<gp::Float64>(lenSq));
    return vectorToQuat(vectorDiv(inputV, vectorSet(static_cast<gp::Float32>(len))));
}

/// @brief Shortest-path normalized linear interpolation (NLERP) between `start` and `end`.
/// @param[in] start Start unit quaternion.
/// @param[in] end End unit quaternion (flipped if `dot(start, end) < 0`).
/// @param[in] alpha Interpolation factor in `[0, 1]`.
/// @return Normalized interpolated `QuatF`.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatLerp(QuatFArg start, QuatFArg end, const gp::Float32 alpha) noexcept
{
#if GP_SSE2_INTRINSICS
    __m128 dot;
    #if GP_SSE4_INTRINSICS
    dot = _mm_dp_ps(start, end, 0xFF);
    #else
    {
        const __m128 prod = _mm_mul_ps(start, end);
        const __m128 shuf = _mm_shuffle_ps(prod, prod, _MM_SHUFFLE(0, 0, 3, 2));
        const __m128 sum0 = _mm_add_ps(prod, shuf);
        const __m128 sum1 = _mm_add_ps(sum0, _mm_shuffle_ps(sum0, sum0, _MM_SHUFFLE(0, 0, 0, 1)));
        dot = _mm_shuffle_ps(sum1, sum1, _MM_SHUFFLE(0, 0, 0, 0));
    }
    #endif

    const __m128 bias = _mm_and_ps(dot, _mm_set_ps1(-0.0f));
    const __m128 alphaV = _mm_set_ps1(alpha);
    const __m128 interp =
        _mm_add_ps(_mm_sub_ps(start, _mm_mul_ps(alphaV, start)), _mm_mul_ps(alphaV, _mm_xor_ps(end, bias)));
    return quatNormalize(interp);
#elif GP_WASM128_INTRINSICS
    const v128_t prod = wasm_f32x4_mul(start, end);
    const v128_t sum0 = wasm_f32x4_add(prod, wasm_i32x4_shuffle(prod, prod, 2, 3, 0, 1));
    const v128_t dot = wasm_f32x4_add(sum0, wasm_i32x4_shuffle(sum0, sum0, 1, 0, 3, 2));
    const v128_t bias = wasm_v128_and(dot, wasm_f32x4_splat(-0.0f));
    const v128_t alphaV = wasm_f32x4_splat(alpha);
    const v128_t interp = wasm_f32x4_add(
        wasm_f32x4_sub(start, wasm_f32x4_mul(alphaV, start)), wasm_f32x4_mul(alphaV, wasm_v128_xor(end, bias))
    );
    return quatNormalize(interp);
#else
    const Vector4F startV = quatToVector(start);
    const Vector4F endV = quatToVector(end);
    const gp::Float32 dot = vectorDot(startV, endV);
    const gp::Float32 bias = dot >= 0.0f ? 1.0f : -1.0f;
    const Vector4F interp = vectorMulAdd(vectorMul(endV, bias), alpha, vectorNegMulSub(startV, alpha, startV));
    return quatNormalize(vectorToQuat(interp));
#endif
}

#if GP_SSE2_INTRINSICS
/// @brief Shortest-path normalized linear interpolation (NLERP) with a `ScalarF` alpha.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatLerp(QuatFArg start, QuatFArg end, ScalarFArg alpha) noexcept
{
    __m128 dot;
    #if GP_SSE4_INTRINSICS
    dot = _mm_dp_ps(start, end, 0xFF);
    #else
    {
        const __m128 prod = _mm_mul_ps(start, end);
        const __m128 shuf = _mm_shuffle_ps(prod, prod, _MM_SHUFFLE(0, 0, 3, 2));
        const __m128 sum0 = _mm_add_ps(prod, shuf);
        const __m128 sum1 = _mm_add_ps(sum0, _mm_shuffle_ps(sum0, sum0, _MM_SHUFFLE(0, 0, 0, 1)));
        dot = _mm_shuffle_ps(sum1, sum1, _MM_SHUFFLE(0, 0, 0, 0));
    }
    #endif

    const __m128 bias = _mm_and_ps(dot, _mm_set_ps1(-0.0f));
    const __m128 alphaV = _mm_shuffle_ps(alpha.value, alpha.value, _MM_SHUFFLE(0, 0, 0, 0));
    const __m128 interp =
        _mm_add_ps(_mm_sub_ps(start, _mm_mul_ps(alphaV, start)), _mm_mul_ps(alphaV, _mm_xor_ps(end, bias)));
    return quatNormalize(interp);
}
#endif

/// @brief Shortest-path spherical linear interpolation (SLERP) between `start` and `end`.
/// @details Falls back to linear weights `(1 - alpha, alpha)` when `sin(halfAngle) < 1e-4`.
/// @param[in] start Start unit quaternion.
/// @param[in] end End unit quaternion.
/// @param[in] alpha Interpolation factor in `[0, 1]`.
/// @return Spherically interpolated `QuatF`.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatSlerp(QuatFArg start, QuatFArg end, const gp::Float32 alpha) noexcept
{
    const Vector4F startV = quatToVector(start);
    Vector4F endV = quatToVector(end);
    const ScalarF alphaS = scalarSet(alpha);

    Vector4F cosHalfAngleV = vectorDotAsVector(startV, endV);
    const Mask4F isAngleNegative = vectorLessThan(cosHalfAngleV, vectorZeroF());

    endV = vectorSelect(isAngleNegative, vectorNeg(endV), endV);
    cosHalfAngleV = vectorSelect(isAngleNegative, vectorNeg(cosHalfAngleV), cosHalfAngleV);
    cosHalfAngleV = vectorClamp(cosHalfAngleV, vectorSet(-1.0f), vectorSet(1.0f));

    const ScalarF cosHalfAngle = vectorGetXAsScalar(cosHalfAngleV);
    const ScalarF halfAngle = scalarAcos(cosHalfAngle);
    const ScalarF one = scalarSet(1.0f);
    const ScalarF sinHalfAngle = scalarSqrt(scalarMul(scalarSub(one, cosHalfAngle), scalarAdd(one, cosHalfAngle)));

    const ScalarF startWeight = scalarSub(one, alphaS);
    const ScalarF startAngle = scalarMul(startWeight, halfAngle);
    const ScalarF endAngle = scalarMul(alphaS, halfAngle);
    const Vector4F contributionAngles = vectorSet(startAngle, endAngle, startAngle, endAngle);

#if GP_SSE2_INTRINSICS || GP_WASM128_INTRINSICS
    Vector4F contributions = vectorDiv(vectorSin(contributionAngles), vectorSet(sinHalfAngle));
#else
    Vector4F contributions = vectorMul(vectorSin(contributionAngles), scalarReciprocal(sinHalfAngle));
#endif

    const Vector4F linearContributions = vectorSet(startWeight, alphaS, startWeight, alphaS);
    const Mask4F isAngleSmall = vectorLessThan(vectorSet(sinHalfAngle), vectorSet(1.0e-4f));
    contributions = vectorSelect(isAngleSmall, linearContributions, contributions);

    const Vector4F startContrib = vectorDupX(contributions);
    const Vector4F endContrib = vectorDupY(contributions);
    return vectorToQuat(vectorAdd(vectorMul(startV, startContrib), vectorMul(endV, endContrib)));
}

#if GP_SSE2_INTRINSICS
/// @brief Shortest-path spherical linear interpolation (SLERP) with a `ScalarF` alpha.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatSlerp(QuatFArg start, QuatFArg end, ScalarFArg alpha) noexcept
{
    return quatSlerp(start, end, scalarCast(alpha));
}
#endif

/// @brief Computes the quaternion logarithm of a unit 3D rotation quaternion (`w = 0`, `xyz = axis * halfAngle`).
/// @param[in] input Unit rotation quaternion.
/// @return Pure imaginary logarithm quaternion `[axis * halfAngle, 0]`.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatRotationLog(QuatFArg input) noexcept
{
    const Vector4F inputV = quatToVector(input);
    const ScalarF inputW = scalarClamp(quatGetWAsScalar(input), scalarSet(-1.0f), scalarSet(1.0f));
    const ScalarF halfAngle = scalarAcos(inputW);
    const ScalarF xyzLen = scalarSet(vectorLength3(inputV));
    Vector4F resultXyz = vectorMul(inputV, scalarDiv(halfAngle, xyzLen));

    const Mask4F isNearIdentity = vectorGreaterThan(vectorSet(inputW), vectorSet(1.0f - 1.0e-6f));
    resultXyz = vectorSelect(isNearIdentity, inputV, resultXyz);
    return vectorToQuat(vectorSetW(resultXyz, 0.0f));
}

/// @brief Alias for `quatRotationLog` on unit rotation quaternions.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatLog(QuatFArg input) noexcept
{
    return quatRotationLog(input);
}

/// @brief Computes the quaternion exponential of a pure imaginary rotation logarithm (`[axis * halfAngle, 0]`).
/// @param[in] input Pure imaginary quaternion (`w` is ignored).
/// @return Unit rotation quaternion `[sin(halfAngle) * axis, cos(halfAngle)]`.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatRotationExp(QuatFArg input) noexcept
{
    const Vector4F inputV = quatToVector(input);
    const ScalarF inputLen = scalarSet(vectorLength3(inputV));
    const Vector4F inputLenV = vectorSet(inputLen);
    const Vector4F inputNorm = vectorDiv(inputV, inputLenV);
    const Vector4F sinCos = scalarSinCos(inputLen);

    Vector4F resultXyz = vectorMul(inputNorm, vectorDupX(sinCos));
    const Mask4F isNearZero = vectorLessThan(inputLenV, vectorSet(1.0e-6f));
    resultXyz = vectorSelect(isNearZero, inputV, resultXyz);

    const Vector4F resultW = vectorDupY(sinCos);
    return vectorToQuat(vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(resultXyz, resultW));
}

/// @brief Alias for `quatRotationExp` on pure imaginary rotation logarithms.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatExp(QuatFArg input) noexcept
{
    return quatRotationExp(input);
}

/// @brief Raises a unit rotation quaternion to a real power: `exp(exponent * log(input))`.
/// @param[in] input Unit rotation quaternion.
/// @param[in] exponent Scalar power (e.g., `0.5f` for half rotation).
/// @return Powered unit `QuatF`.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatPow(QuatFArg input, const gp::Float32 exponent) noexcept
{
    return quatRotationExp(quatMul(quatRotationLog(input), exponent));
}

/// @brief Extracts the rotation axis and angle (radians) from a unit quaternion.
/// @param[in] input Unit rotation quaternion.
/// @param[out] outAxis Unit rotation axis (defaults to `[1, 0, 0]` near identity).
/// @param[out] outAngle Rotation angle in radians in `[0, 2*pi]`.
inline void GP_SIMD_CALL quatToAxisAngle(QuatFArg input, Vector4F& outAxis, gp::Float32& outAngle) noexcept
{
    constexpr gp::Float32 kEpsilon = 1.0e-8f;
    constexpr gp::Float32 kEpsilonSq = kEpsilon * kEpsilon;

    const ScalarF inputW = scalarClamp(quatGetWAsScalar(input), scalarSet(-1.0f), scalarSet(1.0f));
    outAngle = scalarCast(scalarAcos(inputW)) * 2.0f;

    const gp::Float32 w = quatGetW(input);
    const gp::Float32 scaleSq = scalarMax(1.0f - (w * w), 0.0f);
    if (scaleSq >= kEpsilonSq)
    {
        outAxis = vectorMul(quatToVector(input), scalarSqrtReciprocal(scaleSq));
    }
    else
    {
        outAxis = vectorSet(1.0f, 0.0f, 0.0f, 0.0f);
    }
}

/// @brief Returns the rotation axis of a unit quaternion (defaults to `[1, 0, 0]` near identity).
/// @param[in] input Unit rotation quaternion.
/// @return Unit rotation axis.
[[nodiscard]] inline Vector4F GP_SIMD_CALL quatGetAxis(QuatFArg input) noexcept
{
    constexpr gp::Float32 kEpsilon = 1.0e-8f;
    constexpr gp::Float32 kEpsilonSq = kEpsilon * kEpsilon;

    const gp::Float32 w = quatGetW(input);
    const gp::Float32 scaleSq = scalarMax(1.0f - (w * w), 0.0f);
    if (scaleSq >= kEpsilonSq)
    {
        return vectorMul(quatToVector(input), scalarSqrtReciprocal(scaleSq));
    }
    return vectorSet(1.0f, 0.0f, 0.0f, 0.0f);
}

/// @brief Returns the rotation angle (radians) of a unit quaternion.
/// @param[in] input Unit rotation quaternion.
/// @return Rotation angle in radians.
[[nodiscard]] inline gp::Float32 GP_SIMD_CALL quatGetAngle(QuatFArg input) noexcept
{
    const ScalarF inputW = scalarClamp(quatGetWAsScalar(input), scalarSet(-1.0f), scalarSet(1.0f));
    return scalarCast(scalarAcos(inputW)) * 2.0f;
}

/// @brief Constructs a unit quaternion from a unit rotation axis and angle (radians).
/// @param[in] axis Unit rotation axis in `[xyz]`.
/// @param[in] angle Rotation angle in radians.
/// @return Unit `QuatF`.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatFromAxisAngle(Vector4FArg axis, const gp::Float32 angle) noexcept
{
    const Vector4F sinCos = scalarSinCos(0.5f * angle);
    const Vector4F sinV = vectorDupX(sinCos);
    const gp::Float32 cosVal = vectorGetY(sinCos);
    return vectorToQuat(vectorSetW(vectorMul(sinV, axis), cosVal));
}

/// @brief Constructs a unit quaternion from Euler Pitch/Yaw/Roll angles (radians), applied Roll -> Pitch -> Yaw.
/// @param[in] pitch Pitch angle around `-Y` axis in radians.
/// @param[in] yaw Yaw angle around `+Z` axis in radians.
/// @param[in] roll Roll angle around `-X` axis in radians.
/// @return Unit `QuatF`.
[[nodiscard]] inline QuatF GP_SIMD_CALL
    quatFromEuler(const gp::Float32 pitch, const gp::Float32 yaw, const gp::Float32 roll) noexcept
{
    gp::Float32 sp = 0.0f;
    gp::Float32 cp = 0.0f;
    gp::Float32 sy = 0.0f;
    gp::Float32 cy = 0.0f;
    gp::Float32 sr = 0.0f;
    gp::Float32 cr = 0.0f;

    scalarSinCos(pitch * 0.5f, sp, cp);
    scalarSinCos(yaw * 0.5f, sy, cy);
    scalarSinCos(roll * 0.5f, sr, cr);

    return quatSet(
        (cr * sp * sy) - (sr * cp * cy),
        (-cr * sp * cy) - (sr * cp * sy),
        (cr * cp * sy) - (sr * sp * cy),
        (cr * cp * cy) + (sr * sp * sy)
    );
}

/// @brief Reconstructs a unit quaternion with non-negative `[w]` from its `[xyz]` vector part.
/// @param[in] xyz Vector containing `[x, y, z]` with `x^2 + y^2 + z^2 <= 1`.
/// @return Reconstructed `QuatF` with `w = sqrt(max(0, 1 - (x^2 + y^2 + z^2)))`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatFromPositiveW(Vector4FArg xyz) noexcept
{
    const gp::Float32 wSq = scalarMax(1.0f - vectorLengthSquared3(xyz), 0.0f);
    return vectorToQuat(vectorSetW(xyz, scalarSqrt(wSq)));
}

/// @brief Constructs the shortest-arc unit quaternion rotating unit vector `from` onto unit vector `to`.
/// @param[in] from Normalized source 3D direction.
/// @param[in] to Normalized target 3D direction.
/// @return Unit `QuatF` such that `quatMulVector3(from, result) == to`.
[[nodiscard]] inline QuatF GP_SIMD_CALL quatRotationBetween(Vector4FArg from, Vector4FArg to) noexcept
{
    const gp::Float32 dot = vectorDot3(from, to);
    if (dot >= 1.0f - 1.0e-6f)
    {
        return quatIdentityF();
    }

    if (dot <= -1.0f + 1.0e-6f)
    {
        // Antiparallel vectors: choose an orthogonal axis for a 180-degree rotation.
        Vector4F ortho = vectorCross3(vectorSet(1.0f, 0.0f, 0.0f, 0.0f), from);
        if (vectorLengthSquared3(ortho) < 1.0e-6f)
        {
            ortho = vectorCross3(vectorSet(0.0f, 1.0f, 0.0f, 0.0f), from);
        }
        return vectorToQuat(vectorSetW(vectorNormalize3(ortho), 0.0f));
    }

    const Vector4F cross = vectorCross3(from, to);
    return quatNormalize(vectorToQuat(vectorSetW(cross, 1.0f + dot)));
}

/// @brief Returns `true` if no component of `input` is NaN or Inf.
/// @param[in] input Source quaternion.
/// @return `true` if all four components are finite.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL quatIsFinite(QuatFArg input) noexcept
{
#if GP_SSE2_INTRINSICS
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(static_cast<gp::Int32>(constants::kAbsMaskF)));
    const __m128 absInput = _mm_and_ps(input, absMask);
    const __m128 infinity = _mm_set_ps1(gp::NumericLimits<gp::Float32>::infinity());
    const __m128 isNotFinite = _mm_or_ps(_mm_cmpeq_ps(absInput, infinity), _mm_cmpneq_ps(input, input));
    return _mm_movemask_ps(isNotFinite) == 0;
#elif GP_WASM128_INTRINSICS
    const v128_t isFinite =
        wasm_f32x4_lt(wasm_f32x4_abs(input), wasm_f32x4_splat(gp::NumericLimits<gp::Float32>::infinity()));
    return maskAllTrue(isFinite);
#else
    return scalarIsFinite(quatGetX(input)) && scalarIsFinite(quatGetY(input)) && scalarIsFinite(quatGetZ(input)) &&
           scalarIsFinite(quatGetW(input));
#endif
}

/// @brief Returns `true` if `| ||input||^2 - 1 | <= threshold`.
/// @param[in] input Source quaternion.
/// @param[in] threshold Squared-length tolerance (default `1e-5f`).
/// @return `true` if normalized within `threshold`.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    quatIsNormalized(QuatFArg input, const gp::Float32 threshold = 1.0e-5f) noexcept
{
    return scalarAbs(quatLengthSquared(input) - 1.0f) <= threshold;
}

/// @brief Returns `true` if all four components of `lhs` and `rhs` are exactly equal.
/// @param[in] lhs First quaternion.
/// @param[in] rhs Second quaternion.
/// @return `true` if component-wise equal.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL quatAreEqual(QuatFArg lhs, QuatFArg rhs) noexcept
{
#if GP_SSE2_INTRINSICS
    return _mm_movemask_ps(_mm_cmpeq_ps(lhs, rhs)) == 0xF;
#elif GP_WASM128_INTRINSICS
    return maskAllTrue(wasm_f32x4_eq(lhs, rhs));
#elif GP_NEON_INTRINSICS
    return maskAllTrue(vceqq_f32(lhs, rhs));
#else
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z && lhs.w == rhs.w;
#endif
}

/// @brief Returns `true` if all four components are within `threshold` of each other.
/// @param[in] lhs First quaternion.
/// @param[in] rhs Second quaternion.
/// @param[in] threshold Per-component tolerance (default `1e-5f`).
/// @return `true` if component-wise near equal.
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL
    quatNearEqual(QuatFArg lhs, QuatFArg rhs, const gp::Float32 threshold = 1.0e-5f) noexcept
{
    return vectorAllNearEqual(quatToVector(lhs), quatToVector(rhs), threshold);
}

/// @brief Returns `true` if the rotation angle of `input` is within `thresholdAngle` radians of zero.
/// @param[in] input Unit rotation quaternion.
/// @param[in] thresholdAngle Maximum angle in radians (default `0.00284714461f` = `2 * acos(1 - 1e-6)`).
/// @return `true` if near identity (invariant to quaternion sign `q` vs `-q`).
[[nodiscard]] inline bool GP_SIMD_CALL
    quatNearIdentity(QuatFArg input, const gp::Float32 thresholdAngle = 0.00284714461f) noexcept
{
    const ScalarF inputW = quatGetWAsScalar(input);
    const ScalarF absW = scalarMin(scalarAbs(inputW), scalarSet(1.0f));
    const gp::Float32 positiveWAngle = scalarAcos(scalarCast(absW)) * 2.0f;
    return positiveWAngle <= thresholdAngle;
}

/// @brief Per-component selection: `mask != 0 ? ifTrue : ifFalse`.
/// @param[in] mask Lane selection mask.
/// @param[in] ifTrue Lanes selected where mask is true.
/// @param[in] ifFalse Lanes selected where mask is false.
/// @return Selected `QuatF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL quatSelect(Mask4FArg mask, QuatFArg ifTrue, QuatFArg ifFalse) noexcept
{
    return vectorToQuat(vectorSelect(mask, quatToVector(ifTrue), quatToVector(ifFalse)));
}

}   // namespace gp::simd
