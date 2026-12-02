// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/matrix/Matrix3x3F.hpp"
#include "maths/simd/matrix/Matrix3x4F.hpp"   // IWYU pragma: keep
#include "maths/simd/quat/QuatF.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/transform/TransformCommon.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include <limits>   // IWYU pragma: keep

namespace gp::simd
{

namespace detail
{

[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vqmGetTranslationM22(const VQMF& input) noexcept
{
    return vqmHasIdentityScaleShear(input) ? vectorSetW(input.translationM22, 1.0f) : input.translationM22;
}

[[nodiscard]] GP_FORCEINLINE VQMF GP_SIMD_CALL
    vqmSetNoFlag(QuatFArg rotation, Vector4FArg translation, Matrix3x3FArg scaleShear) noexcept
{
    return VQMF{ rotation,
                 vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::C>(translation, scaleShear.zAxis),
                 vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::A>(scaleShear.xAxis, scaleShear.zAxis),
                 vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::B>(scaleShear.yAxis, scaleShear.zAxis) };
}

[[nodiscard]] GP_FORCEINLINE VQMF GP_SIMD_CALL
    vqmSetIdentityScaleShear(QuatFArg rotation, Vector4FArg translation) noexcept
{
    return VQMF{ rotation,
                 vectorSetW(translation, vqmIdentityScaleShearFlag<gp::Float32>()),
                 vectorSet(1.0f, 0.0f, 0.0f, 0.0f),
                 vectorSet(0.0f, 1.0f, 0.0f, 0.0f) };
}

[[nodiscard]] GP_FORCEINLINE Matrix3x3F GP_SIMD_CALL vqmGetScaleShearNoFlag(const VQMF& input) noexcept
{
    const Vector4F m20m21 = vectorMix<Mix4::W, Mix4::W, Mix4::D, Mix4::D>(input.xAxisM20, input.yAxisM21);
    const Vector4F zAxis = vectorMix<Mix4::X, Mix4::Z, Mix4::D, Mix4::D>(m20m21, input.translationM22);
    return Matrix3x3F{ input.xAxisM20, input.yAxisM21, zAxis };
}

[[nodiscard]] GP_FORCEINLINE VQMF GP_SIMD_CALL vqmSetFlagIfIdentity(const VQMF& input) noexcept
{
    const bool isId = vectorAllEqual(input.xAxisM20, vectorSet(1.0f, 0.0f, 0.0f, 0.0f)) &&
                      vectorAllEqual(input.yAxisM21, vectorSet(0.0f, 1.0f, 0.0f, 0.0f)) &&
                      vectorGetW(input.translationM22) == 1.0f;
    if (!isId)
    {
        return input;
    }

    VQMF result = input;
    result.translationM22 = vectorSetW(input.translationM22, vqmIdentityScaleShearFlag<gp::Float32>());
    return result;
}

}   // namespace detail

/// @brief Narrowing cast from `VQMD` to `VQMF`.
[[nodiscard]] GP_FORCEINLINE VQMF GP_SIMD_CALL vqmCast(VQMDArg input) noexcept
{
    VQMF result{ quatCast(input.rotation),
                 vectorCast(input.translationM22),
                 vectorCast(input.xAxisM20),
                 vectorCast(input.yAxisM21) };
    if (detail::vqmHasIdentityScaleShear(input))
    {
        result.translationM22 = vectorSetW(result.translationM22, detail::vqmIdentityScaleShearFlag<gp::Float32>());
    }
    return result;
}

/// @brief Creates a `VQMF` from rotation, translation, and 3x3 scale/shear matrix (`p' = p * M * R + t`).
[[nodiscard]] GP_FORCEINLINE VQMF GP_SIMD_CALL
    vqmSet(QuatFArg rotation, Vector4FArg translation, Matrix3x3FArg scaleShear) noexcept
{
    return detail::vqmSetFlagIfIdentity(detail::vqmSetNoFlag(rotation, translation, scaleShear));
}

/// @brief Creates a `VQMF` from rotation, translation, and 3D diagonal scale.
[[nodiscard]] GP_FORCEINLINE VQMF GP_SIMD_CALL
    vqmSet(QuatFArg rotation, Vector4FArg translation, Vector4FArg scale) noexcept
{
    if (vectorAllEqual3(scale, vectorSet(1.0f)))
    {
        return detail::vqmSetIdentityScaleShear(rotation, translation);
    }

    const Vector4F zero = vectorZeroF();
    return VQMF{ rotation,
                 vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::C>(translation, scale),
                 vectorMix<Mix4::A, Mix4::Y, Mix4::Z, Mix4::W>(zero, scale),
                 vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::W>(zero, scale) };
}

/// @brief Returns the rotation quaternion of a `VQMF`.
[[nodiscard]] GP_FORCEINLINE QuatF GP_SIMD_CALL vqmGetRotation(VQMFArg input) noexcept
{
    return input.rotation;
}

/// @brief Returns a copy of `input` with the rotation replaced.
[[nodiscard]] GP_FORCEINLINE VQMF GP_SIMD_CALL vqmSetRotation(VQMFArg input, QuatFArg rotation) noexcept
{
    VQMF result = input;
    result.rotation = rotation;
    return result;
}

/// @brief Returns the translation vector (`[xyz]`; `[w]` is internal) of a `VQMF`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vqmGetTranslation(VQMFArg input) noexcept
{
    return input.translationM22;
}

/// @brief Returns a copy of `input` with the translation `[xyz]` replaced.
[[nodiscard]] GP_FORCEINLINE VQMF GP_SIMD_CALL vqmSetTranslation(VQMFArg input, Vector4FArg translation) noexcept
{
    VQMF result = input;
    result.translationM22 = vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(translation, input.translationM22);
    return result;
}

/// @brief Returns the 3x3 scale/shear matrix `M` of a `VQMF`.
[[nodiscard]] GP_FORCEINLINE Matrix3x3F GP_SIMD_CALL vqmGetScaleShear(VQMFArg input) noexcept
{
    if (detail::vqmHasIdentityScaleShear(input))
    {
        return matrixIdentity();
    }
    return detail::vqmGetScaleShearNoFlag(input);
}

/// @brief Returns the diagonal scale `[m00, m11, m22]` of a `VQMF`.
[[nodiscard]] GP_FORCEINLINE Vector4F GP_SIMD_CALL vqmGetScale(VQMFArg input) noexcept
{
    const Vector4F m00m11 = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::W>(input.xAxisM20, input.yAxisM21);
    return vectorMix<Mix4::X, Mix4::Y, Mix4::D, Mix4::D>(m00m11, detail::vqmGetTranslationM22(input));
}

/// @brief Replaces the 3x3 scale/shear matrix of a `VQMF`.
[[nodiscard]] GP_FORCEINLINE VQMF GP_SIMD_CALL vqmSetScaleShear(VQMFArg input, Matrix3x3FArg scaleShear) noexcept
{
    return vqmSet(input.rotation, input.translationM22, scaleShear);
}

/// @brief Converts a `VQMF` into an affine `Matrix3x4F`: `A = [M * R, t]`.
[[nodiscard]] inline Matrix3x4F GP_SIMD_CALL matrixFromVQM(VQMFArg input) noexcept
{
    const Matrix3x3F rot = matrixFromQuat(input.rotation);
    if (detail::vqmHasIdentityScaleShear(input))
    {
        return Matrix3x4F{ rot.xAxis, rot.yAxis, rot.zAxis, input.translationM22 };
    }
    const Matrix3x3F lin = matrixMul(detail::vqmGetScaleShearNoFlag(input), rot);
    return Matrix3x4F{ lin.xAxis, lin.yAxis, lin.zAxis, input.translationM22 };
}

/// @brief Decomposes a `Matrix3x3F` into `VQMF` (`A = M * R`, translation = 0).
[[nodiscard]] inline VQMF GP_SIMD_CALL vqmFromMatrix(Matrix3x3FArg input) noexcept
{
    // Build an orthonormal right-handed rotation R via Gram-Schmidt, then M = A * R^T.
    const gp::Float32 lx = vectorLength3(input.xAxis);
    const gp::Float32 ly = vectorLength3(input.yAxis);
    const gp::Float32 lz = vectorLength3(input.zAxis);
    if (lx < 1.0e-8f && ly < 1.0e-8f && lz < 1.0e-8f)
    {
        return vqmSet(quatIdentityF(), vectorZeroF(), input);
    }

    Vector4F r0 = lx >= 1.0e-8f ? vectorDiv(input.xAxis, vectorSet(lx)) : vectorSet(1.0f, 0.0f, 0.0f, 0.0f);
    Vector4F r1 = vectorSub(input.yAxis, vectorMul(r0, vectorSet(vectorDot3(input.yAxis, r0))));
    const gp::Float32 r1Len = vectorLength3(r1);
    if (r1Len >= 1.0e-8f)
    {
        r1 = vectorDiv(r1, vectorSet(r1Len));
    }
    else
    {
        const Vector4F alt =
            scalarAbs(vectorGetY(r0)) < 0.9f ? vectorSet(0.0f, 1.0f, 0.0f, 0.0f) : vectorSet(0.0f, 0.0f, 1.0f, 0.0f);
        r1 = vectorNormalize3(vectorCross3(r0, alt));
    }
    const Vector4F r2 = vectorCross3(r0, r1);
    const Matrix3x3F rot{ r0, r1, r2 };
    const Matrix3x3F scaleShear = matrixMul(input, matrixTranspose(rot));
    return vqmSet(quatFromMatrix(rot), vectorZeroF(), scaleShear);
}

/// @brief Decomposes a `Matrix3x4F` into `VQMF`.
[[nodiscard]] inline VQMF GP_SIMD_CALL vqmFromMatrix(Matrix3x4FArg input) noexcept
{
    VQMF result = vqmFromMatrix(Matrix3x3F{ input.xAxis, input.yAxis, input.zAxis });
    result.translationM22 = vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(input.wAxis, result.translationM22);
    return result;
}

/// @brief Composes two affine VQM transforms (associative group operation): `localToWorld = vqmMul(lhs, rhs)`.
[[nodiscard]] inline VQMF GP_SIMD_CALL vqmMul(VQMFArg lhs, VQMFArg rhs) noexcept
{
    const QuatF rotation = quatMul(lhs.rotation, rhs.rotation);
    if (detail::vqmHasIdentityScaleShear(rhs))
    {
        const Vector4F translation = vectorAdd(quatMulVector3(lhs.translationM22, rhs.rotation), rhs.translationM22);
        return VQMF{ rotation,
                     vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(translation, lhs.translationM22),
                     lhs.xAxisM20,
                     lhs.yAxisM21 };
    }

    const Matrix3x3F lhsM = vqmGetScaleShear(lhs);
    const Matrix3x3F rhsM = detail::vqmGetScaleShearNoFlag(rhs);
    const Vector4F translation =
        vectorAdd(quatMulVector3(matrixMulVector3(lhs.translationM22, rhsM), rhs.rotation), rhs.translationM22);

    const Matrix3x3F lhsR = matrixFromQuat(lhs.rotation);
    const Matrix3x3F scaleShear = matrixMul(matrixMul(lhsM, lhsR), matrixMul(rhsM, matrixTranspose(lhsR)));
    return detail::vqmSetNoFlag(rotation, translation, scaleShear);
}

/// @brief Transforms a 3D point by a `VQMF`: `p' = p * M * R + t`.
[[nodiscard]] inline Vector4F GP_SIMD_CALL vqmMulPoint3(Vector4FArg point, VQMFArg vqm) noexcept
{
    if (detail::vqmHasIdentityScaleShear(vqm))
    {
        return vectorAdd(quatMulVector3(point, vqm.rotation), vqm.translationM22);
    }
    const Vector4F scaled = matrixMulVector3(point, detail::vqmGetScaleShearNoFlag(vqm));
    return vectorAdd(quatMulVector3(scaled, vqm.rotation), vqm.translationM22);
}

/// @brief Transforms a 3D direction vector by a `VQMF`: `v' = v * M * R`.
[[nodiscard]] inline Vector4F GP_SIMD_CALL vqmMulVector3(Vector4FArg vec3, VQMFArg vqm) noexcept
{
    if (detail::vqmHasIdentityScaleShear(vqm))
    {
        return quatMulVector3(vec3, vqm.rotation);
    }
    return quatMulVector3(matrixMulVector3(vec3, detail::vqmGetScaleShearNoFlag(vqm)), vqm.rotation);
}

/// @brief Returns the exact inverse of a `VQMF` (undefined if `M` is singular).
[[nodiscard]] inline VQMF GP_SIMD_CALL vqmInverse(VQMFArg input) noexcept
{
    const QuatF invRot = quatConjugate(input.rotation);
    if (detail::vqmHasIdentityScaleShear(input))
    {
        const Vector4F invTrans = vectorNeg(quatMulVector3(input.translationM22, invRot));
        return detail::vqmSetIdentityScaleShear(invRot, invTrans);
    }

    const Matrix3x3F invM = matrixInverse(detail::vqmGetScaleShearNoFlag(input));
    const Matrix3x3F rot = matrixFromQuat(input.rotation);
    const Matrix3x3F invScaleShear = matrixMul(matrixTranspose(rot), matrixMul(invM, rot));
    const Vector4F invTrans = vectorNeg(matrixMulVector3(quatMulVector3(input.translationM22, invRot), invM));
    return detail::vqmSetNoFlag(invRot, invTrans, invScaleShear);
}

/// @brief Normalizes the rotation quaternion of a `VQMF`.
[[nodiscard]] GP_FORCEINLINE VQMF GP_SIMD_CALL vqmNormalize(VQMFArg input) noexcept
{
    VQMF result = input;
    result.rotation = quatNormalize(input.rotation);
    return result;
}

/// @brief Component-wise linear interpolation (NLERP rotation + LERP translation & scale/shear).
[[nodiscard]] inline VQMF GP_SIMD_CALL vqmLerp(VQMFArg start, VQMFArg end, const gp::Float32 alpha) noexcept
{
    const QuatF rot = quatLerp(start.rotation, end.rotation, alpha);
    if (detail::vqmHasIdentityScaleShear(start) && detail::vqmHasIdentityScaleShear(end))
    {
        return detail::vqmSetIdentityScaleShear(rot, vectorLerp(start.translationM22, end.translationM22, alpha));
    }
    return VQMF{ rot,
                 vectorLerp(detail::vqmGetTranslationM22(start), detail::vqmGetTranslationM22(end), alpha),
                 vectorLerp(start.xAxisM20, end.xAxisM20, alpha),
                 vectorLerp(start.yAxisM21, end.yAxisM21, alpha) };
}

/// @brief Returns `true` if `lhs` and `rhs` are within `threshold` component-wise.
[[nodiscard]] inline bool GP_SIMD_CALL
    vqmNearEqual(VQMFArg lhs, VQMFArg rhs, const gp::Float32 threshold = 1.0e-5f) noexcept
{
    return quatNearEqual(lhs.rotation, rhs.rotation, threshold) &&
           vectorAllNearEqual(detail::vqmGetTranslationM22(lhs), detail::vqmGetTranslationM22(rhs), threshold) &&
           vectorAllNearEqual(lhs.xAxisM20, rhs.xAxisM20, threshold) &&
           vectorAllNearEqual(lhs.yAxisM21, rhs.yAxisM21, threshold);
}

/// @brief Returns `true` if `input` is finite (ignoring the internal identity scale/shear NaN flag).
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vqmIsFinite(VQMFArg input) noexcept
{
    return quatIsFinite(input.rotation) && vectorIsFinite(detail::vqmGetTranslationM22(input)) &&
           vectorIsFinite(input.xAxisM20) && vectorIsFinite(input.yAxisM21);
}

}   // namespace gp::simd
