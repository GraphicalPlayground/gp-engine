// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/quat/QuatD.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdTraits.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4D.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include <utility>   // IWYU pragma: keep

namespace gp::simd
{

namespace detail
{

/// @brief Transposes a 3x3 block of `Vector4F` axes (`[w]` lanes are undefined).
/// @param[in] in0 Input parameter `in0`.
/// @param[in] in1 Input parameter `in1`.
/// @param[in] in2 Input parameter `in2`.
/// @param[out] out0 Output parameter `out0`.
/// @param[out] out1 Output parameter `out1`.
/// @param[out] out2 Output parameter `out2`.
GP_FORCEINLINE void GP_SIMD_CALL matrixTranspose3x3(
    Vector4FArg in0, Vector4FArg in1, Vector4FArg in2, Vector4F& out0, Vector4F& out1, Vector4F& out2
) noexcept
{
    Vector4F unusedW;
    vectorTranspose4x4(in0, in1, in2, in2, out0, out1, out2, unusedW);
}

/// @brief Transposes a 3x3 block of `Vector4D` axes (`[w]` lanes are undefined).
/// @param[in] in0 Input parameter `in0`.
/// @param[in] in1 Input parameter `in1`.
/// @param[in] in2 Input parameter `in2`.
/// @param[out] out0 Output parameter `out0`.
/// @param[out] out1 Output parameter `out1`.
/// @param[out] out2 Output parameter `out2`.
GP_FORCEINLINE void GP_SIMD_CALL matrixTranspose3x3(
    Vector4DArg in0, Vector4DArg in1, Vector4DArg in2, Vector4D& out0, Vector4D& out1, Vector4D& out2
) noexcept
{
    Vector4D unusedW;
    vectorTranspose4x4(in0, in1, in2, in2, out0, out1, out2, unusedW);
}

/// @brief Returns the `axis` row of three `Vector4F` basis axes.
/// @param[in] xAxis First row / X-axis SIMD vector.
/// @param[in] yAxis Second row / Y-axis SIMD vector.
/// @param[in] zAxis Third row / Z-axis SIMD vector.
/// @param[in] axis Target matrix row/axis selector.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4F GP_SIMD_CALL
    matrixSelectAxis3(Vector4FArg xAxis, Vector4FArg yAxis, Vector4FArg zAxis, const Axis3 axis) noexcept
{
    return axis == Axis3::X ? xAxis : (axis == Axis3::Y ? yAxis : zAxis);
}

/// @brief Returns the `axis` row of three `Vector4D` basis axes.
/// @param[in] xAxis First row / X-axis SIMD vector.
/// @param[in] yAxis Second row / Y-axis SIMD vector.
/// @param[in] zAxis Third row / Z-axis SIMD vector.
/// @param[in] axis Target matrix row/axis selector.
/// @return Resulting SIMD vector.
[[nodiscard]] GP_FORCEINLINE constexpr Vector4D GP_SIMD_CALL
    matrixSelectAxis3(Vector4DArg xAxis, Vector4DArg yAxis, Vector4DArg zAxis, const Axis3 axis) noexcept
{
    return axis == Axis3::X ? xAxis : (axis == Axis3::Y ? yAxis : zAxis);
}

/// @brief Extracts a runtime component `[0..2]` from a `Vector4F`.
/// @param[in] input Input SIMD matrix.
/// @param[in] index Input parameter `index`.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE gp::Float32 GP_SIMD_CALL
    vectorGetComponent3Runtime(Vector4FArg input, const gp::Int32 index) noexcept
{
    if (index == 0)
    {
        return vectorGetX(input);
    }
    if (index == 1)
    {
        return vectorGetY(input);
    }
    return vectorGetZ(input);
}

/// @brief Extracts a runtime component `[0..2]` from a `Vector4D`.
/// @param[in] input Input SIMD matrix.
/// @param[in] index Input parameter `index`.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE gp::Float64 GP_SIMD_CALL
    vectorGetComponent3Runtime(Vector4DArg input, const gp::Int32 index) noexcept
{
    if (index == 0)
    {
        return vectorGetX(input);
    }
    if (index == 1)
    {
        return vectorGetY(input);
    }
    return vectorGetZ(input);
}

/// @brief Converts three orthonormal 3D basis axes into a unit `QuatF`.
/// @param[in] xAxis First row / X-axis SIMD vector.
/// @param[in] yAxis Second row / Y-axis SIMD vector.
/// @param[in] zAxis Third row / Z-axis SIMD vector.
/// @return Resulting SIMD quaternion.
[[nodiscard]] inline QuatF GP_SIMD_CALL
    quatFromMatrixAxes(Vector4FArg xAxis, Vector4FArg yAxis, Vector4FArg zAxis) noexcept
{
    const Vector4F zero = vectorZeroF();
    if (vectorAllNearEqual3(xAxis, zero) || vectorAllNearEqual3(yAxis, zero) || vectorAllNearEqual3(zAxis, zero))
    {
        return quatIdentityF();
    }

    const gp::Float32 xx = vectorGetX(xAxis);
    const gp::Float32 yy = vectorGetY(yAxis);
    const gp::Float32 zz = vectorGetZ(zAxis);
    const gp::Float32 trace = xx + yy + zz;

    if (trace > 0.0f)
    {
        const gp::Float32 traceSqrt = scalarSqrt(trace + 1.0f);
        const gp::Float32 halfInvTrace = scalarReciprocal(traceSqrt) * 0.5f;

        const gp::Float32 x = (vectorGetZ(yAxis) - vectorGetY(zAxis)) * halfInvTrace;
        const gp::Float32 y = (vectorGetX(zAxis) - vectorGetZ(xAxis)) * halfInvTrace;
        const gp::Float32 z = (vectorGetY(xAxis) - vectorGetX(yAxis)) * halfInvTrace;
        const gp::Float32 w = traceSqrt * 0.5f;
        return quatNormalize(quatSet(x, y, z, w));
    }

    gp::Int32 best = 0;
    if (yy > xx)
    {
        best = 1;
    }
    if (zz > vectorGetComponent3Runtime(matrixSelectAxis3(xAxis, yAxis, zAxis, static_cast<Axis3>(best)), best))
    {
        best = 2;
    }

    const gp::Int32 next = (best + 1) % 3;
    const gp::Int32 nextNext = (next + 1) % 3;

    const Vector4F bestRow = matrixSelectAxis3(xAxis, yAxis, zAxis, static_cast<Axis3>(best));
    const Vector4F nextRow = matrixSelectAxis3(xAxis, yAxis, zAxis, static_cast<Axis3>(next));
    const Vector4F nextNextRow = matrixSelectAxis3(xAxis, yAxis, zAxis, static_cast<Axis3>(nextNext));

    const gp::Float32 pseudoTrace = 1.0f + vectorGetComponent3Runtime(bestRow, best) -
                                    vectorGetComponent3Runtime(nextRow, next) -
                                    vectorGetComponent3Runtime(nextNextRow, nextNext);
    const gp::Float32 pseudoTraceSqrt = scalarSqrt(pseudoTrace);
    const gp::Float32 halfInv = scalarReciprocal(pseudoTraceSqrt) * 0.5f;

    gp::Float32 q[4] = {};
    q[best] = pseudoTraceSqrt * 0.5f;
    q[next] = halfInv * (vectorGetComponent3Runtime(bestRow, next) + vectorGetComponent3Runtime(nextRow, best));
    q[nextNext] =
        halfInv * (vectorGetComponent3Runtime(bestRow, nextNext) + vectorGetComponent3Runtime(nextNextRow, best));
    q[3] = halfInv * (vectorGetComponent3Runtime(nextRow, nextNext) - vectorGetComponent3Runtime(nextNextRow, next));
    return quatNormalize(quatLoad(q));
}

/// @brief Converts three orthonormal 3D basis axes into a unit `QuatD`.
/// @param[in] xAxis First row / X-axis SIMD vector.
/// @param[in] yAxis Second row / Y-axis SIMD vector.
/// @param[in] zAxis Third row / Z-axis SIMD vector.
/// @return Resulting SIMD quaternion.
[[nodiscard]] inline QuatD GP_SIMD_CALL
    quatFromMatrixAxes(Vector4DArg xAxis, Vector4DArg yAxis, Vector4DArg zAxis) noexcept
{
    const Vector4D zero = vectorZeroD();
    if (vectorAllNearEqual3(xAxis, zero) || vectorAllNearEqual3(yAxis, zero) || vectorAllNearEqual3(zAxis, zero))
    {
        return quatIdentityD();
    }

    const gp::Float64 xx = vectorGetX(xAxis);
    const gp::Float64 yy = vectorGetY(yAxis);
    const gp::Float64 zz = vectorGetZ(zAxis);
    const gp::Float64 trace = xx + yy + zz;

    if (trace > 0.0)
    {
        const gp::Float64 traceSqrt = scalarSqrt(trace + 1.0);
        const gp::Float64 halfInvTrace = scalarReciprocal(traceSqrt) * 0.5;

        const gp::Float64 x = (vectorGetZ(yAxis) - vectorGetY(zAxis)) * halfInvTrace;
        const gp::Float64 y = (vectorGetX(zAxis) - vectorGetZ(xAxis)) * halfInvTrace;
        const gp::Float64 z = (vectorGetY(xAxis) - vectorGetX(yAxis)) * halfInvTrace;
        const gp::Float64 w = traceSqrt * 0.5;
        return quatNormalize(quatSet(x, y, z, w));
    }

    gp::Int32 best = 0;
    if (yy > xx)
    {
        best = 1;
    }
    if (zz > vectorGetComponent3Runtime(matrixSelectAxis3(xAxis, yAxis, zAxis, static_cast<Axis3>(best)), best))
    {
        best = 2;
    }

    const gp::Int32 next = (best + 1) % 3;
    const gp::Int32 nextNext = (next + 1) % 3;

    const Vector4D bestRow = matrixSelectAxis3(xAxis, yAxis, zAxis, static_cast<Axis3>(best));
    const Vector4D nextRow = matrixSelectAxis3(xAxis, yAxis, zAxis, static_cast<Axis3>(next));
    const Vector4D nextNextRow = matrixSelectAxis3(xAxis, yAxis, zAxis, static_cast<Axis3>(nextNext));

    const gp::Float64 pseudoTrace = 1.0 + vectorGetComponent3Runtime(bestRow, best) -
                                    vectorGetComponent3Runtime(nextRow, next) -
                                    vectorGetComponent3Runtime(nextNextRow, nextNext);
    const gp::Float64 pseudoTraceSqrt = scalarSqrt(pseudoTrace);
    const gp::Float64 halfInv = scalarReciprocal(pseudoTraceSqrt) * 0.5;

    gp::Float64 q[4] = {};
    q[best] = pseudoTraceSqrt * 0.5;
    q[next] = halfInv * (vectorGetComponent3Runtime(bestRow, next) + vectorGetComponent3Runtime(nextRow, best));
    q[nextNext] =
        halfInv * (vectorGetComponent3Runtime(bestRow, nextNext) + vectorGetComponent3Runtime(nextNextRow, best));
    q[3] = halfInv * (vectorGetComponent3Runtime(nextRow, nextNext) - vectorGetComponent3Runtime(nextNextRow, next));
    return quatNormalize(quatLoad(q));
}

/// @brief Implicitly convertible identity matrix proxy for all `gp::simd::Matrix*` types.
/// @return Resulting SIMD matrix.
struct MatrixIdentityProxy
{
    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix2x2F() const noexcept
    {
        return Matrix2x2F{ vectorSet(1.0f, 0.0f, 0.0f, 1.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix2x2D() const noexcept
    {
        return Matrix2x2D{ vectorSet(1.0, 0.0, 0.0, 1.0) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x3F() const noexcept
    {
        return Matrix3x3F{ vectorSet(1.0f, 0.0f, 0.0f, 0.0f),
                           vectorSet(0.0f, 1.0f, 0.0f, 0.0f),
                           vectorSet(0.0f, 0.0f, 1.0f, 0.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x3D() const noexcept
    {
        return Matrix3x3D{ vectorSet(1.0, 0.0, 0.0, 0.0),
                           vectorSet(0.0, 1.0, 0.0, 0.0),
                           vectorSet(0.0, 0.0, 1.0, 0.0) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x4F() const noexcept
    {
        return Matrix3x4F{ vectorSet(1.0f, 0.0f, 0.0f, 0.0f),
                           vectorSet(0.0f, 1.0f, 0.0f, 0.0f),
                           vectorSet(0.0f, 0.0f, 1.0f, 0.0f),
                           vectorSet(0.0f, 0.0f, 0.0f, 1.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x4D() const noexcept
    {
        return Matrix3x4D{ vectorSet(1.0, 0.0, 0.0, 0.0),
                           vectorSet(0.0, 1.0, 0.0, 0.0),
                           vectorSet(0.0, 0.0, 1.0, 0.0),
                           vectorSet(0.0, 0.0, 0.0, 1.0) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4F() const noexcept
    {
        return Matrix4x4F{ vectorSet(1.0f, 0.0f, 0.0f, 0.0f),
                           vectorSet(0.0f, 1.0f, 0.0f, 0.0f),
                           vectorSet(0.0f, 0.0f, 1.0f, 0.0f),
                           vectorSet(0.0f, 0.0f, 0.0f, 1.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4D() const noexcept
    {
        return Matrix4x4D{ vectorSet(1.0, 0.0, 0.0, 0.0),
                           vectorSet(0.0, 1.0, 0.0, 0.0),
                           vectorSet(0.0, 0.0, 1.0, 0.0),
                           vectorSet(0.0, 0.0, 0.0, 1.0) };
    }
};

/// @brief Helper proxy to construct either `Matrix3x4` or `Matrix4x4` from four basis axes.
/// @return Resulting SIMD vector.
template <typename InFloatType>
struct MatrixSetter4x4
{
    using VectorType = typename SimdTraits<InFloatType>::Vector4;
    using Mat3x4 = typename SimdTraits<InFloatType>::Matrix3x4;
    using Mat4x4 = typename SimdTraits<InFloatType>::Matrix4x4;

    VectorType xAxis;
    VectorType yAxis;
    VectorType zAxis;
    VectorType wAxis;

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Mat3x4() const noexcept
    {
        return Mat3x4{ xAxis, yAxis, zAxis, wAxis };
    }

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Mat4x4() const noexcept
    {
        return Mat4x4{ xAxis, yAxis, zAxis, wAxis };
    }
};

/// @brief Helper proxy converting a unit quaternion to `Matrix3x3`, `Matrix3x4`, or `Matrix4x4`.
/// @return Resulting SIMD vector.
template <typename InFloatType>
struct MatrixFromQuatProxy
{
    using QuatType = typename SimdTraits<InFloatType>::Quat;
    using VectorType = typename SimdTraits<InFloatType>::Vector4;
    using Mat3x3 = typename SimdTraits<InFloatType>::Matrix3x3;
    using Mat3x4 = typename SimdTraits<InFloatType>::Matrix3x4;
    using Mat4x4 = typename SimdTraits<InFloatType>::Matrix4x4;

    QuatType quatInput;

    [[nodiscard]] inline GP_SIMD_CALL operator Mat3x3() const noexcept
    {
        GP_ASSERT(quatIsNormalized(quatInput), "Quaternion is not normalized.");

        const InFloatType qx = quatGetX(quatInput);
        const InFloatType qy = quatGetY(quatInput);
        const InFloatType qz = quatGetZ(quatInput);
        const InFloatType qw = quatGetW(quatInput);

        const InFloatType x2 = qx + qx;
        const InFloatType y2 = qy + qy;
        const InFloatType z2 = qz + qz;
        const InFloatType xx = qx * x2;
        const InFloatType xy = qx * y2;
        const InFloatType xz = qx * z2;
        const InFloatType yy = qy * y2;
        const InFloatType yz = qy * z2;
        const InFloatType zz = qz * z2;
        const InFloatType wx = qw * x2;
        const InFloatType wy = qw * y2;
        const InFloatType wz = qw * z2;

        const VectorType xAxis = vectorSet(InFloatType(1.0) - (yy + zz), xy + wz, xz - wy, InFloatType(0.0));
        const VectorType yAxis = vectorSet(xy - wz, InFloatType(1.0) - (xx + zz), yz + wx, InFloatType(0.0));
        const VectorType zAxis = vectorSet(xz + wy, yz - wx, InFloatType(1.0) - (xx + yy), InFloatType(0.0));
        return Mat3x3{ xAxis, yAxis, zAxis };
    }

    [[nodiscard]] inline GP_SIMD_CALL operator Mat3x4() const noexcept
    {
        const Mat3x3 rot = static_cast<Mat3x3>(*this);
        return Mat3x4{ rot.xAxis,
                       rot.yAxis,
                       rot.zAxis,
                       vectorSet(InFloatType(0.0), InFloatType(0.0), InFloatType(0.0), InFloatType(1.0)) };
    }

    [[nodiscard]] inline GP_SIMD_CALL operator Mat4x4() const noexcept
    {
        const Mat3x3 rot = static_cast<Mat3x3>(*this);
        return Mat4x4{ rot.xAxis,
                       rot.yAxis,
                       rot.zAxis,
                       vectorSet(InFloatType(0.0), InFloatType(0.0), InFloatType(0.0), InFloatType(1.0)) };
    }
};

/// @brief Helper proxy converting a 3D scale vector to `Matrix3x3`, `Matrix3x4`, or `Matrix4x4`.
/// @return Resulting SIMD vector.
template <typename InFloatType>
struct MatrixFromScaleProxy
{
    using VectorType = typename SimdTraits<InFloatType>::Vector4;
    using Mat3x3 = typename SimdTraits<InFloatType>::Matrix3x3;
    using Mat3x4 = typename SimdTraits<InFloatType>::Matrix3x4;
    using Mat4x4 = typename SimdTraits<InFloatType>::Matrix4x4;

    VectorType scale;

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mat3x3() const noexcept
    {
        const VectorType zero = vectorSet(InFloatType(0.0));
        return Mat3x3{ vectorMix<Mix4::X, Mix4::B, Mix4::C, Mix4::D>(scale, zero),
                       vectorMix<Mix4::A, Mix4::Y, Mix4::C, Mix4::D>(scale, zero),
                       vectorMix<Mix4::A, Mix4::B, Mix4::Z, Mix4::D>(scale, zero) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mat3x4() const noexcept
    {
        const Mat3x3 s = static_cast<Mat3x3>(*this);
        return Mat3x4{
            s.xAxis, s.yAxis, s.zAxis, vectorSet(InFloatType(0.0), InFloatType(0.0), InFloatType(0.0), InFloatType(1.0))
        };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mat4x4() const noexcept
    {
        const Mat3x3 s = static_cast<Mat3x3>(*this);
        return Mat4x4{
            s.xAxis, s.yAxis, s.zAxis, vectorSet(InFloatType(0.0), InFloatType(0.0), InFloatType(0.0), InFloatType(1.0))
        };
    }
};

/// @brief Helper proxy converting a 3D translation vector to `Matrix3x4` or `Matrix4x4`.
/// @return Resulting SIMD vector.
template <typename InFloatType>
struct MatrixFromTranslationProxy
{
    using VectorType = typename SimdTraits<InFloatType>::Vector4;
    using Mat3x4 = typename SimdTraits<InFloatType>::Matrix3x4;
    using Mat4x4 = typename SimdTraits<InFloatType>::Matrix4x4;

    VectorType translation;

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mat3x4() const noexcept
    {
        return Mat3x4{ vectorSet(InFloatType(1.0), InFloatType(0.0), InFloatType(0.0), InFloatType(0.0)),
                       vectorSet(InFloatType(0.0), InFloatType(1.0), InFloatType(0.0), InFloatType(0.0)),
                       vectorSet(InFloatType(0.0), InFloatType(0.0), InFloatType(1.0), InFloatType(0.0)),
                       translation };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Mat4x4() const noexcept
    {
        return Mat4x4{ vectorSet(InFloatType(1.0), InFloatType(0.0), InFloatType(0.0), InFloatType(0.0)),
                       vectorSet(InFloatType(0.0), InFloatType(1.0), InFloatType(0.0), InFloatType(0.0)),
                       vectorSet(InFloatType(0.0), InFloatType(0.0), InFloatType(1.0), InFloatType(0.0)),
                       vectorSetW(translation, InFloatType(1.0)) };
    }
};

/// @brief Cross-dimension and cross-precision matrix cast proxy.
/// @return Resulting SIMD matrix.
template <typename InSrcMatrixType>
struct MatrixCaster;

template <>
struct MatrixCaster<Matrix3x3F>
{
    const Matrix3x3F& mtx;

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix3x3F() const noexcept
    {
        return mtx;
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x3D() const noexcept
    {
        return Matrix3x3D{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x4F() const noexcept
    {
        return Matrix3x4F{ mtx.xAxis, mtx.yAxis, mtx.zAxis, vectorZeroF() };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x4D() const noexcept
    {
        return Matrix3x4D{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis), vectorZeroD() };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4F() const noexcept
    {
        return Matrix4x4F{ vectorSetW(mtx.xAxis, 0.0f),
                           vectorSetW(mtx.yAxis, 0.0f),
                           vectorSetW(mtx.zAxis, 0.0f),
                           vectorSet(0.0f, 0.0f, 0.0f, 1.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4D() const noexcept
    {
        return Matrix4x4D{ vectorSetW(vectorCast(mtx.xAxis), 0.0),
                           vectorSetW(vectorCast(mtx.yAxis), 0.0),
                           vectorSetW(vectorCast(mtx.zAxis), 0.0),
                           vectorSet(0.0, 0.0, 0.0, 1.0) };
    }
};

template <>
struct MatrixCaster<Matrix3x3D>
{
    const Matrix3x3D& mtx;

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x3F() const noexcept
    {
        return Matrix3x3F{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix3x3D() const noexcept
    {
        return mtx;
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x4F() const noexcept
    {
        return Matrix3x4F{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis), vectorZeroF() };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x4D() const noexcept
    {
        return Matrix3x4D{ mtx.xAxis, mtx.yAxis, mtx.zAxis, vectorZeroD() };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4F() const noexcept
    {
        return Matrix4x4F{ vectorSetW(vectorCast(mtx.xAxis), 0.0f),
                           vectorSetW(vectorCast(mtx.yAxis), 0.0f),
                           vectorSetW(vectorCast(mtx.zAxis), 0.0f),
                           vectorSet(0.0f, 0.0f, 0.0f, 1.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4D() const noexcept
    {
        return Matrix4x4D{ vectorSetW(mtx.xAxis, 0.0),
                           vectorSetW(mtx.yAxis, 0.0),
                           vectorSetW(mtx.zAxis, 0.0),
                           vectorSet(0.0, 0.0, 0.0, 1.0) };
    }
};

template <>
struct MatrixCaster<Matrix3x4F>
{
    const Matrix3x4F& mtx;

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix3x3F() const noexcept
    {
        return Matrix3x3F{ mtx.xAxis, mtx.yAxis, mtx.zAxis };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x3D() const noexcept
    {
        return Matrix3x3D{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix3x4F() const noexcept
    {
        return mtx;
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x4D() const noexcept
    {
        return Matrix3x4D{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis), vectorCast(mtx.wAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4F() const noexcept
    {
        return Matrix4x4F{ vectorSetW(mtx.xAxis, 0.0f),
                           vectorSetW(mtx.yAxis, 0.0f),
                           vectorSetW(mtx.zAxis, 0.0f),
                           vectorSetW(mtx.wAxis, 1.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4D() const noexcept
    {
        return Matrix4x4D{ vectorSetW(vectorCast(mtx.xAxis), 0.0),
                           vectorSetW(vectorCast(mtx.yAxis), 0.0),
                           vectorSetW(vectorCast(mtx.zAxis), 0.0),
                           vectorSetW(vectorCast(mtx.wAxis), 1.0) };
    }
};

template <>
struct MatrixCaster<Matrix3x4D>
{
    const Matrix3x4D& mtx;

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x3F() const noexcept
    {
        return Matrix3x3F{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix3x3D() const noexcept
    {
        return Matrix3x3D{ mtx.xAxis, mtx.yAxis, mtx.zAxis };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x4F() const noexcept
    {
        return Matrix3x4F{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis), vectorCast(mtx.wAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix3x4D() const noexcept
    {
        return mtx;
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4F() const noexcept
    {
        return Matrix4x4F{ vectorSetW(vectorCast(mtx.xAxis), 0.0f),
                           vectorSetW(vectorCast(mtx.yAxis), 0.0f),
                           vectorSetW(vectorCast(mtx.zAxis), 0.0f),
                           vectorSetW(vectorCast(mtx.wAxis), 1.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4D() const noexcept
    {
        return Matrix4x4D{ vectorSetW(mtx.xAxis, 0.0),
                           vectorSetW(mtx.yAxis, 0.0),
                           vectorSetW(mtx.zAxis, 0.0),
                           vectorSetW(mtx.wAxis, 1.0) };
    }
};

template <>
struct MatrixCaster<Matrix4x4F>
{
    const Matrix4x4F& mtx;

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix3x3F() const noexcept
    {
        return Matrix3x3F{ mtx.xAxis, mtx.yAxis, mtx.zAxis };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x3D() const noexcept
    {
        return Matrix3x3D{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix3x4F() const noexcept
    {
        return Matrix3x4F{ mtx.xAxis, mtx.yAxis, mtx.zAxis, mtx.wAxis };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x4D() const noexcept
    {
        return Matrix3x4D{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis), vectorCast(mtx.wAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix4x4F() const noexcept
    {
        return mtx;
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4D() const noexcept
    {
        return Matrix4x4D{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis), vectorCast(mtx.wAxis) };
    }
};

template <>
struct MatrixCaster<Matrix4x4D>
{
    const Matrix4x4D& mtx;

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x3F() const noexcept
    {
        return Matrix3x3F{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix3x3D() const noexcept
    {
        return Matrix3x3D{ mtx.xAxis, mtx.yAxis, mtx.zAxis };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix3x4F() const noexcept
    {
        return Matrix3x4F{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis), vectorCast(mtx.wAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix3x4D() const noexcept
    {
        return Matrix3x4D{ mtx.xAxis, mtx.yAxis, mtx.zAxis, mtx.wAxis };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator Matrix4x4F() const noexcept
    {
        return Matrix4x4F{ vectorCast(mtx.xAxis), vectorCast(mtx.yAxis), vectorCast(mtx.zAxis), vectorCast(mtx.wAxis) };
    }

    [[nodiscard]] GP_FORCEINLINE constexpr GP_SIMD_CALL operator Matrix4x4D() const noexcept
    {
        return mtx;
    }
};

}   // namespace detail

/// @brief Returns an identity matrix proxy convertible to `Matrix2x2/3x3/3x4/4x4` (`F` or `D`).
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixIdentityProxy GP_SIMD_CALL matrixIdentity() noexcept
{
    return detail::MatrixIdentityProxy{};
}

/// @brief Constructs a `Matrix3x3F` from three basis axes.
/// @param[in] xAxis First row / X-axis SIMD vector.
/// @param[in] yAxis Second row / Y-axis SIMD vector.
/// @param[in] zAxis Third row / Z-axis SIMD vector.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE constexpr Matrix3x3F GP_SIMD_CALL
    matrixSet(Vector4FArg xAxis, Vector4FArg yAxis, Vector4FArg zAxis) noexcept
{
    return Matrix3x3F{ xAxis, yAxis, zAxis };
}

/// @brief Constructs a `Matrix3x3D` from three basis axes.
/// @param[in] xAxis First row / X-axis SIMD vector.
/// @param[in] yAxis Second row / Y-axis SIMD vector.
/// @param[in] zAxis Third row / Z-axis SIMD vector.
/// @return Resulting SIMD matrix.
[[nodiscard]] GP_FORCEINLINE constexpr Matrix3x3D GP_SIMD_CALL
    matrixSet(Vector4DArg xAxis, Vector4DArg yAxis, Vector4DArg zAxis) noexcept
{
    return Matrix3x3D{ xAxis, yAxis, zAxis };
}

/// @brief Constructs a `Matrix3x4F` or `Matrix4x4F` from four basis axes.
/// @param[in] xAxis First row / X-axis SIMD vector.
/// @param[in] yAxis Second row / Y-axis SIMD vector.
/// @param[in] zAxis Third row / Z-axis SIMD vector.
/// @param[in] wAxis Fourth row / W-axis (translation) SIMD vector.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixSetter4x4<gp::Float32>
    GP_SIMD_CALL matrixSet(Vector4FArg xAxis, Vector4FArg yAxis, Vector4FArg zAxis, Vector4FArg wAxis) noexcept
{
    return detail::MatrixSetter4x4<gp::Float32>{ xAxis, yAxis, zAxis, wAxis };
}

/// @brief Constructs a `Matrix3x4D` or `Matrix4x4D` from four basis axes.
/// @param[in] xAxis First row / X-axis SIMD vector.
/// @param[in] yAxis Second row / Y-axis SIMD vector.
/// @param[in] zAxis Third row / Z-axis SIMD vector.
/// @param[in] wAxis Fourth row / W-axis (translation) SIMD vector.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixSetter4x4<gp::Float64>
    GP_SIMD_CALL matrixSet(Vector4DArg xAxis, Vector4DArg yAxis, Vector4DArg zAxis, Vector4DArg wAxis) noexcept
{
    return detail::MatrixSetter4x4<gp::Float64>{ xAxis, yAxis, zAxis, wAxis };
}

/// @brief Casts a SIMD matrix across precision (`F` <-> `D`) and dimensions (`3x3` / `3x4` / `4x4`).
/// @param[in] input Input SIMD matrix.
/// @return Resulting SIMD matrix.
template <typename InMatrixType>
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixCaster<InMatrixType>
    GP_SIMD_CALL matrixCast(const InMatrixType& input) noexcept
{
    return detail::MatrixCaster<InMatrixType>{ input };
}

/// @brief Converts a single-precision unit quaternion to a `Matrix3x3F`, `Matrix3x4F`, or `Matrix4x4F`.
/// @param[in] quat Unit rotation quaternion.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixFromQuatProxy<gp::Float32>
    GP_SIMD_CALL matrixFromQuat(QuatFArg quat) noexcept
{
    return detail::MatrixFromQuatProxy<gp::Float32>{ quat };
}

/// @brief Converts a double-precision unit quaternion to a `Matrix3x3D`, `Matrix3x4D`, or `Matrix4x4D`.
/// @param[in] quat Unit rotation quaternion.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixFromQuatProxy<gp::Float64>
    GP_SIMD_CALL matrixFromQuat(QuatDArg quat) noexcept
{
    return detail::MatrixFromQuatProxy<gp::Float64>{ quat };
}

/// @brief Alias for `matrixFromQuat(QuatFArg)`.
/// @param[in] quat Unit rotation quaternion.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixFromQuatProxy<gp::Float32>
    GP_SIMD_CALL matrixFromRotation(QuatFArg quat) noexcept
{
    return detail::MatrixFromQuatProxy<gp::Float32>{ quat };
}

/// @brief Alias for `matrixFromQuat(QuatDArg)`.
/// @param[in] quat Unit rotation quaternion.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixFromQuatProxy<gp::Float64>
    GP_SIMD_CALL matrixFromRotation(QuatDArg quat) noexcept
{
    return detail::MatrixFromQuatProxy<gp::Float64>{ quat };
}

/// @brief Converts a 3D single-precision scale vector into a `Matrix3x3F`, `Matrix3x4F`, or `Matrix4x4F`.
/// @param[in] scale 3D scale SIMD vector.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixFromScaleProxy<gp::Float32>
    GP_SIMD_CALL matrixFromScale(Vector4FArg scale) noexcept
{
    return detail::MatrixFromScaleProxy<gp::Float32>{ scale };
}

/// @brief Converts a 3D double-precision scale vector into a `Matrix3x3D`, `Matrix3x4D`, or `Matrix4x4D`.
/// @param[in] scale 3D scale SIMD vector.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixFromScaleProxy<gp::Float64>
    GP_SIMD_CALL matrixFromScale(Vector4DArg scale) noexcept
{
    return detail::MatrixFromScaleProxy<gp::Float64>{ scale };
}

/// @brief Converts a 3D single-precision translation vector into a `Matrix3x4F` or `Matrix4x4F`.
/// @param[in] translation 3D translation SIMD vector.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixFromTranslationProxy<gp::Float32>
    GP_SIMD_CALL matrixFromTranslation(Vector4FArg translation) noexcept
{
    return detail::MatrixFromTranslationProxy<gp::Float32>{ translation };
}

/// @brief Converts a 3D double-precision translation vector into a `Matrix3x4D` or `Matrix4x4D`.
/// @param[in] translation 3D translation SIMD vector.
/// @return Computed scalar result.
[[nodiscard]] GP_FORCEINLINE constexpr detail::MatrixFromTranslationProxy<gp::Float64>
    GP_SIMD_CALL matrixFromTranslation(Vector4DArg translation) noexcept
{
    return detail::MatrixFromTranslationProxy<gp::Float64>{ translation };
}

/// @brief Builds a rotation matrix (`Matrix3x3F`/`3x4F`/`4x4F`) from a unit axis and angle (radians).
/// @param[in] axis Target matrix row/axis selector.
/// @param[in] angle Rotation angle in radians.
/// @return Computed scalar result.
[[nodiscard]] inline detail::MatrixFromQuatProxy<gp::Float32>
    GP_SIMD_CALL matrixFromAxisAngle(Vector4FArg axis, const gp::Float32 angle) noexcept
{
    return matrixFromQuat(quatFromAxisAngle(axis, angle));
}

/// @brief Builds a rotation matrix (`Matrix3x3D`/`3x4D`/`4x4D`) from a unit axis and angle (radians).
/// @param[in] axis Target matrix row/axis selector.
/// @param[in] angle Rotation angle in radians.
/// @return Computed scalar result.
[[nodiscard]] inline detail::MatrixFromQuatProxy<gp::Float64>
    GP_SIMD_CALL matrixFromAxisAngle(Vector4DArg axis, const gp::Float64 angle) noexcept
{
    return matrixFromQuat(quatFromAxisAngle(axis, angle));
}

/// @brief Builds a rotation matrix (`Matrix3x3F`/`3x4F`/`4x4F`) from Euler Pitch/Yaw/Roll angles (radians).
/// @param[in] pitch Pitch rotation angle in radians.
/// @param[in] yaw Yaw rotation angle in radians.
/// @param[in] roll Roll rotation angle in radians.
/// @return Computed scalar result.
[[nodiscard]] inline detail::MatrixFromQuatProxy<gp::Float32>
    GP_SIMD_CALL matrixFromEuler(const gp::Float32 pitch, const gp::Float32 yaw, const gp::Float32 roll) noexcept
{
    return matrixFromQuat(quatFromEuler(pitch, yaw, roll));
}

/// @brief Builds a rotation matrix (`Matrix3x3D`/`3x4D`/`4x4D`) from Euler Pitch/Yaw/Roll angles (radians).
/// @param[in] pitch Pitch rotation angle in radians.
/// @param[in] yaw Yaw rotation angle in radians.
/// @param[in] roll Roll rotation angle in radians.
/// @return Computed scalar result.
[[nodiscard]] inline detail::MatrixFromQuatProxy<gp::Float64>
    GP_SIMD_CALL matrixFromEuler(const gp::Float64 pitch, const gp::Float64 yaw, const gp::Float64 roll) noexcept
{
    return matrixFromQuat(quatFromEuler(pitch, yaw, roll));
}

}   // namespace gp::simd
