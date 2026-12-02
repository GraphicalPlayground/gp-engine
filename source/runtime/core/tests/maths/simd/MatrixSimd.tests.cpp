// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/matrix/Matrix2x2D.hpp"
#include "maths/simd/matrix/Matrix2x2F.hpp"
#include "maths/simd/matrix/Matrix3x3D.hpp"
#include "maths/simd/matrix/Matrix3x3F.hpp"
#include "maths/simd/matrix/Matrix3x4D.hpp"
#include "maths/simd/matrix/Matrix3x4F.hpp"
#include "maths/simd/matrix/Matrix4x4D.hpp"
#include "maths/simd/matrix/Matrix4x4F.hpp"
#include <gtest/gtest.h>
#include <limits>   // IWYU pragma: keep

namespace gp::simd::tests
{

namespace
{

template <typename InScalarType>
struct MatrixSimdTraits;

template <>
struct MatrixSimdTraits<gp::Float32>
{
    using Scalar = gp::Float32;
    using Vector = Vector4F;
    using Quat = QuatF;
    using Mat2 = Matrix2x2F;
    using Mat3 = Matrix3x3F;
    using Mat3x4 = Matrix3x4F;
    using Mat4 = Matrix4x4F;

    static constexpr gp::Float32 kEps = 1.0e-5f;
    static constexpr gp::Float32 kLooseEps = 1.0e-4f;
};

template <>
struct MatrixSimdTraits<gp::Float64>
{
    using Scalar = gp::Float64;
    using Vector = Vector4D;
    using Quat = QuatD;
    using Mat2 = Matrix2x2D;
    using Mat3 = Matrix3x3D;
    using Mat3x4 = Matrix3x4D;
    using Mat4 = Matrix4x4D;

    static constexpr gp::Float64 kEps = 1.0e-12;
    static constexpr gp::Float64 kLooseEps = 1.0e-9;
};

template <typename InScalarType>
class MatrixSimdTypedTest : public ::testing::Test
{};

using MatrixScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(MatrixSimdTypedTest, MatrixScalarTypes);

}   // namespace

TYPED_TEST(MatrixSimdTypedTest, Matrix2x2Operations)
{
    using Traits = MatrixSimdTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Mat2 = typename Traits::Mat2;

    const Mat2 id = matrixIdentity();
    EXPECT_TRUE(matrix2x2IsFinite(id));
    EXPECT_NEAR(scalarCast(matrix2x2Determinant(id)), Scalar(1.0), Traits::kEps);

    const Mat2 a = matrix2x2Set(Scalar(1.0), Scalar(2.0), Scalar(3.0), Scalar(4.0));
    const Mat2 b = matrix2x2Set(Scalar(2.0), Scalar(-1.0), Scalar(0.5), Scalar(3.0));
    const Mat2 ab = matrix2x2Mul(a, b);

    // det(AB) == det(A) * det(B)
    const Scalar detA = scalarCast(matrix2x2Determinant(a));
    const Scalar detB = scalarCast(matrix2x2Determinant(b));
    const Scalar detAB = scalarCast(matrix2x2Determinant(ab));
    EXPECT_NEAR(detA, Scalar(-2.0), Traits::kEps);
    EXPECT_NEAR(detAB, detA * detB, Traits::kLooseEps);

    // Transpose involutive: (A^T)^T == A
    const Mat2 aT = matrix2x2Transpose(a);
    EXPECT_TRUE(matrix2x2NearEqual(aT, matrix2x2Set(Scalar(1.0), Scalar(3.0), Scalar(2.0), Scalar(4.0)), Traits::kEps));
    EXPECT_TRUE(matrix2x2NearEqual(matrix2x2Transpose(aT), a, Traits::kEps));

    // A * A^-1 == I
    const Mat2 aInv = matrix2x2Inverse(a);
    EXPECT_TRUE(matrix2x2NearEqual(matrix2x2Mul(a, aInv), id, Traits::kLooseEps));
    EXPECT_TRUE(matrix2x2NearEqual(matrix2x2Mul(aInv, a), id, Traits::kLooseEps));

    // Singular fallback
    const Mat2 singular = matrix2x2Set(Scalar(1.0), Scalar(2.0), Scalar(2.0), Scalar(4.0));
    EXPECT_TRUE(matrix2x2NearEqual(matrix2x2Inverse(singular, id), id, Traits::kEps));

    // Row-vector multiplication: [2, 5] * [[1, 2], [3, 4]] = [17, 24]
    const Vector v = vectorSet(Scalar(2.0), Scalar(5.0), Scalar(0.0), Scalar(0.0));
    const Vector vOut = matrix2x2MulVector2(v, a);
    EXPECT_NEAR(vectorGetX(vOut), Scalar(17.0), Traits::kEps);
    EXPECT_NEAR(vectorGetY(vOut), Scalar(24.0), Traits::kEps);

    // Load/Store round-trip
    Scalar buf[4] = {};
    matrix2x2Store(a, buf);
    EXPECT_TRUE(matrix2x2NearEqual(matrix2x2Load(buf), a, Traits::kEps));
}

TYPED_TEST(MatrixSimdTypedTest, Matrix3x3AlgebraAndQuatRoundTrip)
{
    using Traits = MatrixSimdTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Quat = typename Traits::Quat;
    using Mat3 = typename Traits::Mat3;

    const Mat3 id = matrixIdentity();
    EXPECT_TRUE(matrixIsFinite(id));
    EXPECT_NEAR(scalarCast(matrixDeterminant(id)), Scalar(1.0), Traits::kEps);

    const Mat3 a = matrixSet(
        vectorSet(Scalar(2.0), Scalar(1.0), Scalar(0.0), Scalar(0.0)),
        vectorSet(Scalar(-1.0), Scalar(3.0), Scalar(2.0), Scalar(0.0)),
        vectorSet(Scalar(0.5), Scalar(-2.0), Scalar(4.0), Scalar(0.0))
    );
    const Mat3 b = matrixSet(
        vectorSet(Scalar(1.0), Scalar(-1.0), Scalar(2.0), Scalar(0.0)),
        vectorSet(Scalar(0.0), Scalar(2.0), Scalar(1.0), Scalar(0.0)),
        vectorSet(Scalar(3.0), Scalar(0.5), Scalar(-1.0), Scalar(0.0))
    );

    // det(AB) == det(A) * det(B)
    const Scalar detA = scalarCast(matrixDeterminant(a));
    const Scalar detB = scalarCast(matrixDeterminant(b));
    EXPECT_NEAR(scalarCast(matrixDeterminant(matrixMul(a, b))), detA * detB, Traits::kLooseEps * Scalar(10.0));

    // A * A^-1 == I
    const Mat3 aInv = matrixInverse(a);
    EXPECT_TRUE(matrixNearEqual(matrixMul(a, aInv), id, Traits::kLooseEps));
    EXPECT_TRUE(matrixNearEqual(matrixMul(aInv, a), id, Traits::kLooseEps));

    // Transpose involutive
    EXPECT_TRUE(matrixNearEqual(matrixTranspose(matrixTranspose(a)), a, Traits::kEps));

    // Quat <-> Matrix3x3 equivalence (both trace > 0 and trace <= 0 / 180-deg rotations)
    const Vector axis = vectorNormalize3(vectorSet(Scalar(1.0), Scalar(2.0), Scalar(-1.5), Scalar(0.0)));
    const Quat qSmall = quatFromAxisAngle(axis, Scalar(0.7));
    const Quat qLarge = quatFromAxisAngle(axis, constants::kPi<Scalar>);

    const Mat3 mSmall = matrixFromQuat(qSmall);
    const Mat3 mLarge = matrixFromQuat(qLarge);
    const Vector testVec = vectorSet(Scalar(3.0), Scalar(-4.0), Scalar(2.5), Scalar(0.0));

    EXPECT_TRUE(
        vectorAllNearEqual3(matrixMulVector3(testVec, mSmall), quatMulVector3(testVec, qSmall), Traits::kLooseEps)
    );
    EXPECT_TRUE(
        vectorAllNearEqual3(matrixMulVector3(testVec, mLarge), quatMulVector3(testVec, qLarge), Traits::kLooseEps)
    );

    const Quat qSmallBack = quatFromMatrix(mSmall);
    const Quat qLargeBack = quatFromMatrix(mLarge);
    EXPECT_TRUE(quatNearEqual(quatEnsurePositiveW(qSmallBack), quatEnsurePositiveW(qSmall), Traits::kLooseEps));
    EXPECT_TRUE(
        vectorAllNearEqual3(quatMulVector3(testVec, qLargeBack), quatMulVector3(testVec, qLarge), Traits::kLooseEps)
    );

    // Remove scale restores unit axes
    const Mat3 scaled =
        matrixMul(matrixFromScale(vectorSet(Scalar(2.0), Scalar(3.0), Scalar(4.0), Scalar(0.0))), mSmall);
    const Mat3 unscaled = matrixRemoveScale(scaled);
    EXPECT_TRUE(matrixNearEqual(unscaled, mSmall, Traits::kLooseEps));
}

TYPED_TEST(MatrixSimdTypedTest, Matrix3x4AffineOperations)
{
    using Traits = MatrixSimdTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Quat = typename Traits::Quat;
    using Mat3x4 = typename Traits::Mat3x4;

    const Mat3x4 id = matrixIdentity();
    EXPECT_TRUE(matrixIsFinite(id));

    const Vector axis = vectorNormalize3(vectorSet(Scalar(0.0), Scalar(1.0), Scalar(1.0), Scalar(0.0)));
    const Quat rot = quatFromAxisAngle(axis, Scalar(1.1));
    const Vector trans = vectorSet(Scalar(10.0), Scalar(-5.0), Scalar(3.25), Scalar(0.0));
    const Vector scale = vectorSet(Scalar(2.0), Scalar(0.5), Scalar(3.0), Scalar(0.0));

    const Mat3x4 m = matrixFromQuatTranslationScale(rot, trans, scale);
    const Mat3x4 mInv = matrixInverseAffine(m);

    EXPECT_TRUE(matrixNearEqual(matrixMulAffine(m, mInv), id, Traits::kLooseEps));
    EXPECT_TRUE(matrixNearEqual(matrixMulAffine(mInv, m), id, Traits::kLooseEps));

    // Point round-trip: (p * M) * M^-1 == p
    const Vector pt = vectorSet(Scalar(1.5), Scalar(-2.0), Scalar(4.0), Scalar(1.0));
    const Vector worldPt = matrixMulPoint3(pt, m);
    const Vector localPt = matrixMulPoint3(worldPt, mInv);
    EXPECT_TRUE(vectorAllNearEqual3(localPt, pt, Traits::kLooseEps));

    // Direction ignores translation
    const Vector dir = vectorSet(Scalar(1.0), Scalar(0.0), Scalar(0.0), Scalar(0.0));
    const Vector originWorld = matrixMulPoint3(vectorSet(Scalar(0.0), Scalar(0.0), Scalar(0.0), Scalar(0.0)), m);
    EXPECT_TRUE(vectorAllNearEqual3(originWorld, trans, Traits::kLooseEps));
    EXPECT_TRUE(
        vectorAllNearEqual3(vectorAdd(matrixMulVector3(dir, m), trans), matrixMulPoint3(dir, m), Traits::kLooseEps)
    );
}

TYPED_TEST(MatrixSimdTypedTest, Matrix4x4GeneralOperations)
{
    using Traits = MatrixSimdTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Mat4 = typename Traits::Mat4;

    const Mat4 id = matrixIdentity();
    EXPECT_TRUE(matrixIsFinite(id));
    EXPECT_NEAR(scalarCast(matrixDeterminant(id)), Scalar(1.0), Traits::kEps);

    // General non-affine invertible 4x4 (including non-zero 4th column)
    const Mat4 a = matrixSet(
        vectorSet(Scalar(2.0), Scalar(1.0), Scalar(0.0), Scalar(0.5)),
        vectorSet(Scalar(-1.0), Scalar(3.0), Scalar(2.0), Scalar(-0.25)),
        vectorSet(Scalar(0.5), Scalar(-2.0), Scalar(4.0), Scalar(1.0)),
        vectorSet(Scalar(1.0), Scalar(2.0), Scalar(-1.0), Scalar(3.0))
    );
    const Mat4 b = matrixSet(
        vectorSet(Scalar(1.0), Scalar(0.0), Scalar(2.0), Scalar(-1.0)),
        vectorSet(Scalar(0.5), Scalar(2.0), Scalar(-1.0), Scalar(0.0)),
        vectorSet(Scalar(-1.0), Scalar(1.0), Scalar(3.0), Scalar(0.5)),
        vectorSet(Scalar(0.25), Scalar(-0.5), Scalar(1.0), Scalar(2.0))
    );

    // det(AB) == det(A) * det(B)
    const Scalar detA = scalarCast(matrixDeterminant(a));
    const Scalar detB = scalarCast(matrixDeterminant(b));
    const Scalar detAB = scalarCast(matrixDeterminant(matrixMul(a, b)));
    EXPECT_NEAR(detAB, detA * detB, Traits::kLooseEps * Scalar(50.0));

    // A * A^-1 == I and A^-1 * A == I
    const Mat4 aInv = matrixInverse(a);
    EXPECT_TRUE(matrixNearEqual(matrixMul(a, aInv), id, Traits::kLooseEps));
    EXPECT_TRUE(matrixNearEqual(matrixMul(aInv, a), id, Traits::kLooseEps));

    // Adjugate satisfies A * adj(A) == det(A) * I
    const Mat4 adj = matrixAdjugate(a);
    const Mat4 aAdj = matrixMul(a, adj);
    const Mat4 detId = matrixSet(
        vectorSet(detA, Scalar(0.0), Scalar(0.0), Scalar(0.0)),
        vectorSet(Scalar(0.0), detA, Scalar(0.0), Scalar(0.0)),
        vectorSet(Scalar(0.0), Scalar(0.0), detA, Scalar(0.0)),
        vectorSet(Scalar(0.0), Scalar(0.0), Scalar(0.0), detA)
    );
    EXPECT_TRUE(matrixNearEqual(aAdj, detId, Traits::kLooseEps * Scalar(50.0)));

    // Transpose involutive
    EXPECT_TRUE(matrixNearEqual(matrixTranspose(matrixTranspose(a)), a, Traits::kEps));

    // Associativity: (A * B) * v == A * (B * v) in row-vector order: (v * A) * B == v * (A * B)
    const Vector v = vectorSet(Scalar(1.0), Scalar(-2.0), Scalar(3.0), Scalar(0.5));
    const Vector lhs = matrixMulVector4(matrixMulVector4(v, a), b);
    const Vector rhs = matrixMulVector4(v, matrixMul(a, b));
    EXPECT_TRUE(vectorAllNearEqual(lhs, rhs, Traits::kLooseEps * Scalar(10.0)));

    // Singular fallback
    const Mat4 singular = matrixSet(
        vectorSet(Scalar(1.0), Scalar(2.0), Scalar(3.0), Scalar(4.0)),
        vectorSet(Scalar(2.0), Scalar(4.0), Scalar(6.0), Scalar(8.0)),
        vectorSet(Scalar(0.0), Scalar(1.0), Scalar(0.0), Scalar(1.0)),
        vectorSet(Scalar(0.0), Scalar(0.0), Scalar(1.0), Scalar(0.0))
    );
    EXPECT_TRUE(matrixNearEqual(matrixInverse(singular, id), id, Traits::kEps));
}

TEST(MatrixSimdCastTest, PrecisionAndDimensionCasts)
{
    const Matrix2x2F m2f = matrix2x2Set(1.0f, 2.0f, 3.0f, 4.0f);
    const Matrix2x2D m2d = matrix2x2Cast(m2f);
    EXPECT_TRUE(matrix2x2NearEqual(matrix2x2Cast(m2d), m2f, 1.0e-6f));

    const Matrix3x4F m34f = matrixFromQuatTranslation(
        quatFromAxisAngle(vectorSet(0.0f, 1.0f, 0.0f, 0.0f), 0.5f), vectorSet(1.0f, 2.0f, 3.0f, 0.0f)
    );
    const Matrix4x4D m44d = matrixCast(m34f);
    const Matrix3x4F m34fBack = matrixCast(m44d);
    EXPECT_TRUE(matrixNearEqual(m34fBack, m34f, 1.0e-5f));
}

}   // namespace gp::simd::tests
