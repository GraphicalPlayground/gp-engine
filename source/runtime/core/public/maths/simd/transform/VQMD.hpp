// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/matrix/Matrix3x3D.hpp"
#include "maths/simd/matrix/Matrix3x4D.hpp"   // IWYU pragma: keep
#include "maths/simd/quat/QuatD.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/transform/TransformCommon.hpp"
#include "maths/simd/vector/Vector4D.hpp"
#include <limits>   // IWYU pragma: keep

namespace gp::simd
{

namespace detail
{

[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vqmGetTranslationM22(const VQMD& input) noexcept
{
    return vqmHasIdentityScaleShear(input) ? vectorSetW(input.translationM22, 1.0) : input.translationM22;
}

[[nodiscard]] GP_FORCEINLINE VQMD GP_SIMD_CALL
    vqmSetNoFlag(QuatDArg rotation, Vector4DArg translation, Matrix3x3DArg scaleShear) noexcept
{
    return VQMD{ rotation,
                 vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::C>(translation, scaleShear.zAxis),
                 vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::A>(scaleShear.xAxis, scaleShear.zAxis),
                 vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::B>(scaleShear.yAxis, scaleShear.zAxis) };
}

[[nodiscard]] GP_FORCEINLINE VQMD GP_SIMD_CALL
    vqmSetIdentityScaleShear(QuatDArg rotation, Vector4DArg translation) noexcept
{
    return VQMD{ rotation,
                 vectorSetW(translation, vqmIdentityScaleShearFlag<gp::Float64>()),
                 vectorSet(1.0, 0.0, 0.0, 0.0),
                 vectorSet(0.0, 1.0, 0.0, 0.0) };
}

[[nodiscard]] GP_FORCEINLINE Matrix3x3D GP_SIMD_CALL vqmGetScaleShearNoFlag(const VQMD& input) noexcept
{
    const Vector4D m20m21 = vectorMix<Mix4::W, Mix4::W, Mix4::D, Mix4::D>(input.xAxisM20, input.yAxisM21);
    const Vector4D zAxis = vectorMix<Mix4::X, Mix4::Z, Mix4::D, Mix4::D>(m20m21, input.translationM22);
    return Matrix3x3D{ input.xAxisM20, input.yAxisM21, zAxis };
}

[[nodiscard]] GP_FORCEINLINE VQMD GP_SIMD_CALL vqmSetFlagIfIdentity(const VQMD& input) noexcept
{
    const bool isId = vectorAllEqual(input.xAxisM20, vectorSet(1.0, 0.0, 0.0, 0.0)) &&
                      vectorAllEqual(input.yAxisM21, vectorSet(0.0, 1.0, 0.0, 0.0)) &&
                      vectorGetW(input.translationM22) == 1.0;
    if (!isId)
    {
        return input;
    }

    VQMD result = input;
    result.translationM22 = vectorSetW(input.translationM22, vqmIdentityScaleShearFlag<gp::Float64>());
    return result;
}

}   // namespace detail

/// @brief Widening cast from `VQMF` to `VQMD`.
[[nodiscard]] GP_FORCEINLINE VQMD GP_SIMD_CALL vqmCast(VQMFArg input) noexcept
{
    VQMD result{ quatCast(input.rotation),
                 vectorCast(input.translationM22),
                 vectorCast(input.xAxisM20),
                 vectorCast(input.yAxisM21) };
    if (detail::vqmHasIdentityScaleShear(input))
    {
        result.translationM22 = vectorSetW(result.translationM22, detail::vqmIdentityScaleShearFlag<gp::Float64>());
    }
    return result;
}

/// @brief Creates a `VQMD` from rotation, translation, and 3x3 scale/shear matrix (`p' = p * M * R + t`).
[[nodiscard]] GP_FORCEINLINE VQMD GP_SIMD_CALL
    vqmSet(QuatDArg rotation, Vector4DArg translation, Matrix3x3DArg scaleShear) noexcept
{
    return detail::vqmSetFlagIfIdentity(detail::vqmSetNoFlag(rotation, translation, scaleShear));
}

/// @brief Creates a `VQMD` from rotation, translation, and 3D diagonal scale.
[[nodiscard]] GP_FORCEINLINE VQMD GP_SIMD_CALL
    vqmSet(QuatDArg rotation, Vector4DArg translation, Vector4DArg scale) noexcept
{
    if (vectorAllEqual3(scale, vectorSet(1.0)))
    {
        return detail::vqmSetIdentityScaleShear(rotation, translation);
    }

    const Vector4D zero = vectorZeroD();
    return VQMD{ rotation,
                 vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::C>(translation, scale),
                 vectorMix<Mix4::A, Mix4::Y, Mix4::Z, Mix4::W>(zero, scale),
                 vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::W>(zero, scale) };
}

/// @brief Returns the rotation quaternion of a `VQMD`.
[[nodiscard]] GP_FORCEINLINE QuatD GP_SIMD_CALL vqmGetRotation(VQMDArg input) noexcept
{
    return input.rotation;
}

/// @brief Returns a copy of `input` with the rotation replaced.
[[nodiscard]] GP_FORCEINLINE VQMD GP_SIMD_CALL vqmSetRotation(VQMDArg input, QuatDArg rotation) noexcept
{
    VQMD result = input;
    result.rotation = rotation;
    return result;
}

/// @brief Returns the translation vector (`[xyz]`; `[w]` is internal) of a `VQMD`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vqmGetTranslation(VQMDArg input) noexcept
{
    return input.translationM22;
}

/// @brief Returns a copy of `input` with the translation `[xyz]` replaced.
[[nodiscard]] GP_FORCEINLINE VQMD GP_SIMD_CALL vqmSetTranslation(VQMDArg input, Vector4DArg translation) noexcept
{
    VQMD result = input;
    result.translationM22 = vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(translation, input.translationM22);
    return result;
}

/// @brief Returns the 3x3 scale/shear matrix `M` of a `VQMD`.
[[nodiscard]] GP_FORCEINLINE Matrix3x3D GP_SIMD_CALL vqmGetScaleShear(VQMDArg input) noexcept
{
    if (detail::vqmHasIdentityScaleShear(input))
    {
        return matrixIdentity();
    }
    return detail::vqmGetScaleShearNoFlag(input);
}

/// @brief Returns the diagonal scale `[m00, m11, m22]` of a `VQMD`.
[[nodiscard]] GP_FORCEINLINE Vector4D GP_SIMD_CALL vqmGetScale(VQMDArg input) noexcept
{
    const Vector4D m00m11 = vectorMix<Mix4::X, Mix4::B, Mix4::Z, Mix4::W>(input.xAxisM20, input.yAxisM21);
    return vectorMix<Mix4::X, Mix4::Y, Mix4::D, Mix4::D>(m00m11, detail::vqmGetTranslationM22(input));
}

/// @brief Replaces the 3x3 scale/shear matrix of a `VQMD`.
[[nodiscard]] GP_FORCEINLINE VQMD GP_SIMD_CALL vqmSetScaleShear(VQMDArg input, Matrix3x3DArg scaleShear) noexcept
{
    return vqmSet(input.rotation, input.translationM22, scaleShear);
}

/// @brief Converts a `VQMD` into an affine `Matrix3x4D`: `A = [M * R, t]`.
[[nodiscard]] inline Matrix3x4D GP_SIMD_CALL matrixFromVQM(VQMDArg input) noexcept
{
    const Matrix3x3D rot = matrixFromQuat(input.rotation);
    if (detail::vqmHasIdentityScaleShear(input))
    {
        return Matrix3x4D{ rot.xAxis, rot.yAxis, rot.zAxis, input.translationM22 };
    }
    const Matrix3x3D lin = matrixMul(detail::vqmGetScaleShearNoFlag(input), rot);
    return Matrix3x4D{ lin.xAxis, lin.yAxis, lin.zAxis, input.translationM22 };
}

/// @brief Decomposes a `Matrix3x3D` into `VQMD` (`A = M * R`, translation = 0).
[[nodiscard]] inline VQMD GP_SIMD_CALL vqmFromMatrix(Matrix3x3DArg input) noexcept
{
    const gp::Float64 lx = vectorLength3(input.xAxis);
    const gp::Float64 ly = vectorLength3(input.yAxis);
    const gp::Float64 lz = vectorLength3(input.zAxis);
    if (lx < 1.0e-12 && ly < 1.0e-12 && lz < 1.0e-12)
    {
        return vqmSet(quatIdentityD(), vectorZeroD(), input);
    }

    Vector4D r0 = lx >= 1.0e-12 ? vectorDiv(input.xAxis, vectorSet(lx)) : vectorSet(1.0, 0.0, 0.0, 0.0);
    Vector4D r1 = vectorSub(input.yAxis, vectorMul(r0, vectorSet(vectorDot3(input.yAxis, r0))));
    const gp::Float64 r1Len = vectorLength3(r1);
    if (r1Len >= 1.0e-12)
    {
        r1 = vectorDiv(r1, vectorSet(r1Len));
    }
    else
    {
        const Vector4D alt =
            scalarAbs(vectorGetY(r0)) < 0.9 ? vectorSet(0.0, 1.0, 0.0, 0.0) : vectorSet(0.0, 0.0, 1.0, 0.0);
        r1 = vectorNormalize3(vectorCross3(r0, alt));
    }
    const Vector4D r2 = vectorCross3(r0, r1);
    const Matrix3x3D rot{ r0, r1, r2 };
    const Matrix3x3D scaleShear = matrixMul(input, matrixTranspose(rot));
    return vqmSet(quatFromMatrix(rot), vectorZeroD(), scaleShear);
}

/// @brief Decomposes a `Matrix3x4D` into `VQMD`.
[[nodiscard]] inline VQMD GP_SIMD_CALL vqmFromMatrix(Matrix3x4DArg input) noexcept
{
    VQMD result = vqmFromMatrix(Matrix3x3D{ input.xAxis, input.yAxis, input.zAxis });
    result.translationM22 = vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(input.wAxis, result.translationM22);
    return result;
}

/// @brief Composes two affine VQM transforms (associative group operation): `localToWorld = vqmMul(lhs, rhs)`.
[[nodiscard]] inline VQMD GP_SIMD_CALL vqmMul(VQMDArg lhs, VQMDArg rhs) noexcept
{
    const QuatD rotation = quatMul(lhs.rotation, rhs.rotation);
    if (detail::vqmHasIdentityScaleShear(rhs))
    {
        const Vector4D translation = vectorAdd(quatMulVector3(lhs.translationM22, rhs.rotation), rhs.translationM22);
        return VQMD{ rotation,
                     vectorMix<Mix4::X, Mix4::Y, Mix4::Z, Mix4::D>(translation, lhs.translationM22),
                     lhs.xAxisM20,
                     lhs.yAxisM21 };
    }

    const Matrix3x3D lhsM = vqmGetScaleShear(lhs);
    const Matrix3x3D rhsM = detail::vqmGetScaleShearNoFlag(rhs);
    const Vector4D translation =
        vectorAdd(quatMulVector3(matrixMulVector3(lhs.translationM22, rhsM), rhs.rotation), rhs.translationM22);

    const Matrix3x3D lhsR = matrixFromQuat(lhs.rotation);
    const Matrix3x3D scaleShear = matrixMul(matrixMul(lhsM, lhsR), matrixMul(rhsM, matrixTranspose(lhsR)));
    return detail::vqmSetNoFlag(rotation, translation, scaleShear);
}

/// @brief Transforms a 3D point by a `VQMD`: `p' = p * M * R + t`.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vqmMulPoint3(Vector4DArg point, VQMDArg vqm) noexcept
{
    if (detail::vqmHasIdentityScaleShear(vqm))
    {
        return vectorAdd(quatMulVector3(point, vqm.rotation), vqm.translationM22);
    }
    const Vector4D scaled = matrixMulVector3(point, detail::vqmGetScaleShearNoFlag(vqm));
    return vectorAdd(quatMulVector3(scaled, vqm.rotation), vqm.translationM22);
}

/// @brief Transforms a 3D direction vector by a `VQMD`: `v' = v * M * R`.
[[nodiscard]] inline Vector4D GP_SIMD_CALL vqmMulVector3(Vector4DArg vec3, VQMDArg vqm) noexcept
{
    if (detail::vqmHasIdentityScaleShear(vqm))
    {
        return quatMulVector3(vec3, vqm.rotation);
    }
    return quatMulVector3(matrixMulVector3(vec3, detail::vqmGetScaleShearNoFlag(vqm)), vqm.rotation);
}

/// @brief Returns the exact inverse of a `VQMD` (undefined if `M` is singular).
[[nodiscard]] inline VQMD GP_SIMD_CALL vqmInverse(VQMDArg input) noexcept
{
    const QuatD invRot = quatConjugate(input.rotation);
    if (detail::vqmHasIdentityScaleShear(input))
    {
        const Vector4D invTrans = vectorNeg(quatMulVector3(input.translationM22, invRot));
        return detail::vqmSetIdentityScaleShear(invRot, invTrans);
    }

    const Matrix3x3D invM = matrixInverse(detail::vqmGetScaleShearNoFlag(input));
    const Matrix3x3D rot = matrixFromQuat(input.rotation);
    const Matrix3x3D invScaleShear = matrixMul(matrixTranspose(rot), matrixMul(invM, rot));
    const Vector4D invTrans = vectorNeg(matrixMulVector3(quatMulVector3(input.translationM22, invRot), invM));
    return detail::vqmSetNoFlag(invRot, invTrans, invScaleShear);
}

/// @brief Normalizes the rotation quaternion of a `VQMD`.
[[nodiscard]] GP_FORCEINLINE VQMD GP_SIMD_CALL vqmNormalize(VQMDArg input) noexcept
{
    VQMD result = input;
    result.rotation = quatNormalize(input.rotation);
    return result;
}

/// @brief Component-wise linear interpolation (NLERP rotation + LERP translation & scale/shear).
[[nodiscard]] inline VQMD GP_SIMD_CALL vqmLerp(VQMDArg start, VQMDArg end, const gp::Float64 alpha) noexcept
{
    const QuatD rot = quatLerp(start.rotation, end.rotation, alpha);
    if (detail::vqmHasIdentityScaleShear(start) && detail::vqmHasIdentityScaleShear(end))
    {
        return detail::vqmSetIdentityScaleShear(rot, vectorLerp(start.translationM22, end.translationM22, alpha));
    }
    return VQMD{ rot,
                 vectorLerp(detail::vqmGetTranslationM22(start), detail::vqmGetTranslationM22(end), alpha),
                 vectorLerp(start.xAxisM20, end.xAxisM20, alpha),
                 vectorLerp(start.yAxisM21, end.yAxisM21, alpha) };
}

/// @brief Returns `true` if `lhs` and `rhs` are within `threshold` component-wise.
[[nodiscard]] inline bool GP_SIMD_CALL
    vqmNearEqual(VQMDArg lhs, VQMDArg rhs, const gp::Float64 threshold = 1.0e-5) noexcept
{
    return quatNearEqual(lhs.rotation, rhs.rotation, threshold) &&
           vectorAllNearEqual(detail::vqmGetTranslationM22(lhs), detail::vqmGetTranslationM22(rhs), threshold) &&
           vectorAllNearEqual(lhs.xAxisM20, rhs.xAxisM20, threshold) &&
           vectorAllNearEqual(lhs.yAxisM21, rhs.yAxisM21, threshold);
}

/// @brief Returns `true` if `input` is finite (ignoring the internal identity scale/shear NaN flag).
[[nodiscard]] GP_FORCEINLINE bool GP_SIMD_CALL vqmIsFinite(VQMDArg input) noexcept
{
    return quatIsFinite(input.rotation) && vectorIsFinite(detail::vqmGetTranslationM22(input)) &&
           vectorIsFinite(input.xAxisM20) && vectorIsFinite(input.yAxisM21);
}

}   // namespace gp::simd
