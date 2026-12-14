// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/quat/QuatD.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>
#include <type_traits>   // IWYU pragma: keep

namespace gp::simd::tests
{

namespace
{

template <typename InScalarType>
struct QuatTypeTraits;

template <>
struct QuatTypeTraits<gp::Float32>
{
    using Scalar = gp::Float32;
    using SimdScalar = ScalarF;
    using Vector = Vector4F;
    using Quat = QuatF;
    using Mask = Mask4F;
    using Packed = Float4F;

    static constexpr gp::Float32 kEps = 1.0e-5f;
    static constexpr gp::Float32 kLooseEps = 1.0e-4f;

    static Quat identity() noexcept
    {
        return quatIdentityF();
    }
};

template <>
struct QuatTypeTraits<gp::Float64>
{
    using Scalar = gp::Float64;
    using SimdScalar = ScalarD;
    using Vector = Vector4D;
    using Quat = QuatD;
    using Mask = Mask4D;
    using Packed = Float4D;

    static constexpr gp::Float64 kEps = 1.0e-12;
    static constexpr gp::Float64 kLooseEps = 1.0e-9;

    static Quat identity() noexcept
    {
        return quatIdentityD();
    }
};

template <typename InScalarType>
class QuatTypedTest : public ::testing::Test
{};

using QuatScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(QuatTypedTest, QuatScalarTypes);

}   // namespace

TYPED_TEST(QuatTypedTest, IdentityLoadStoreAndAccessors)
{
    using Traits = QuatTypeTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Quat = typename Traits::Quat;
    using Packed = typename Traits::Packed;

    const Quat id = quatIdentity();
    EXPECT_NEAR(quatGetX(id), Scalar(0.0), Traits::kEps);
    EXPECT_NEAR(quatGetY(id), Scalar(0.0), Traits::kEps);
    EXPECT_NEAR(quatGetZ(id), Scalar(0.0), Traits::kEps);
    EXPECT_NEAR(quatGetW(id), Scalar(1.0), Traits::kEps);
    EXPECT_TRUE(quatAreEqual(id, Traits::identity()));
    EXPECT_TRUE(quatIsNormalized(id));
    EXPECT_TRUE(quatNearIdentity(id));
    EXPECT_TRUE(quatNearIdentity(quatNeg(id)));

    const Scalar src[4] = { Scalar(1.0), Scalar(2.0), Scalar(3.0), Scalar(4.0) };
    const Quat loaded = quatLoad(src);
    Scalar dst[4] = {};
    quatStore(loaded, dst);
    EXPECT_NEAR(dst[0], Scalar(1.0), Traits::kEps);
    EXPECT_NEAR(dst[1], Scalar(2.0), Traits::kEps);
    EXPECT_NEAR(dst[2], Scalar(3.0), Traits::kEps);
    EXPECT_NEAR(dst[3], Scalar(4.0), Traits::kEps);

    const Packed packedSrc{ Scalar(-1.0), Scalar(2.5), Scalar(-3.5), Scalar(4.25) };
    const Quat loadedPacked = quatLoad(&packedSrc);
    Packed packedDst{};
    quatStore(loadedPacked, &packedDst);
    EXPECT_NEAR(packedDst.x, packedSrc.x, Traits::kEps);
    EXPECT_NEAR(packedDst.y, packedSrc.y, Traits::kEps);
    EXPECT_NEAR(packedDst.z, packedSrc.z, Traits::kEps);
    EXPECT_NEAR(packedDst.w, packedSrc.w, Traits::kEps);

    Quat modified = quatSetX(id, Scalar(0.25));
    modified = quatSetY(modified, Scalar(0.5));
    modified = quatSetZ(modified, Scalar(0.75));
    modified = quatSetW(modified, Scalar(1.25));
    EXPECT_NEAR(quatGetX(modified), Scalar(0.25), Traits::kEps);
    EXPECT_NEAR(quatGetY(modified), Scalar(0.5), Traits::kEps);
    EXPECT_NEAR(quatGetZ(modified), Scalar(0.75), Traits::kEps);
    EXPECT_NEAR(quatGetW(modified), Scalar(1.25), Traits::kEps);

    EXPECT_NEAR(scalarCast(quatGetXAsScalar(modified)), Scalar(0.25), Traits::kEps);
    EXPECT_NEAR(scalarCast(quatGetYAsScalar(modified)), Scalar(0.5), Traits::kEps);
    EXPECT_NEAR(scalarCast(quatGetZAsScalar(modified)), Scalar(0.75), Traits::kEps);
    EXPECT_NEAR(scalarCast(quatGetWAsScalar(modified)), Scalar(1.25), Traits::kEps);
}

TYPED_TEST(QuatTypedTest, AlgebraBasisAndConjugateInverse)
{
    using Traits = QuatTypeTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Quat = typename Traits::Quat;

    // RTM left-to-right composition order: quatMul(lhs, rhs) has cross term rhs.xyz x lhs.xyz.
    const Quat qi = quatSet(Scalar(1.0), Scalar(0.0), Scalar(0.0), Scalar(0.0));
    const Quat qj = quatSet(Scalar(0.0), Scalar(1.0), Scalar(0.0), Scalar(0.0));
    const Quat qk = quatSet(Scalar(0.0), Scalar(0.0), Scalar(1.0), Scalar(0.0));

    // i^2 = j^2 = k^2 = -1
    const Quat negOne = quatSet(Scalar(0.0), Scalar(0.0), Scalar(0.0), Scalar(-1.0));
    EXPECT_TRUE(quatNearEqual(quatMul(qi, qi), negOne, Traits::kEps));
    EXPECT_TRUE(quatNearEqual(quatMul(qj, qj), negOne, Traits::kEps));
    EXPECT_TRUE(quatNearEqual(quatMul(qk, qk), negOne, Traits::kEps));

    // In RTM composition order: quatMul(j, i) = k and quatMul(i, j) = -k.
    EXPECT_TRUE(quatNearEqual(quatMul(qj, qi), qk, Traits::kEps));
    EXPECT_TRUE(quatNearEqual(quatMul(qi, qj), quatNeg(qk), Traits::kEps));

    // Conjugate of unit quaternion is its inverse: q * q* = identity.
    const Quat q = quatNormalize(quatSet(Scalar(1.0), Scalar(-2.0), Scalar(3.0), Scalar(4.0)));
    EXPECT_TRUE(quatIsNormalized(q, Traits::kEps));
    EXPECT_NEAR(quatLength(q), Scalar(1.0), Traits::kEps);
    EXPECT_NEAR(quatLengthReciprocal(q), Scalar(1.0), Traits::kEps);

    const Quat qConj = quatConjugate(q);
    EXPECT_TRUE(quatNearEqual(quatMul(q, qConj), Traits::identity(), Traits::kEps));
    EXPECT_TRUE(quatNearEqual(quatMul(qConj, q), Traits::identity(), Traits::kEps));

    // EnsurePositiveW flips negative W and preserves positive W.
    const Quat negQ = quatNeg(q);
    EXPECT_LT(quatGetW(negQ), Scalar(0.0));
    EXPECT_TRUE(quatNearEqual(quatEnsurePositiveW(negQ), q, Traits::kEps));
    EXPECT_TRUE(quatNearEqual(quatEnsurePositiveW(q), q, Traits::kEps));

    // Deterministic normalization matches standard normalization.
    const Quat raw = quatSet(Scalar(2.0), Scalar(-3.0), Scalar(4.0), Scalar(-5.0));
    EXPECT_TRUE(quatNearEqual(quatNormalize(raw), quatNormalizeDeterministic(raw), Traits::kEps));
}

TYPED_TEST(QuatTypedTest, AxisAngleVectorRotationAndComposition)
{
    using Traits = QuatTypeTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Quat = typename Traits::Quat;

    const Vector axisZ = vectorSet(Scalar(0.0), Scalar(0.0), Scalar(1.0), Scalar(0.0));
    const Vector axisY = vectorSet(Scalar(0.0), Scalar(1.0), Scalar(0.0), Scalar(0.0));
    const Scalar halfPi = constants::kHalfPi<Scalar>;

    const Quat rotZ90 = quatFromAxisAngle(axisZ, halfPi);
    EXPECT_TRUE(quatIsNormalized(rotZ90, Traits::kEps));

    Vector outAxis = vectorSet(Scalar(0.0), Scalar(0.0), Scalar(0.0), Scalar(0.0));
    Scalar outAngle = Scalar(0.0);
    quatToAxisAngle(rotZ90, outAxis, outAngle);
    EXPECT_NEAR(outAngle, halfPi, Traits::kLooseEps);
    EXPECT_NEAR(quatGetAngle(rotZ90), halfPi, Traits::kLooseEps);
    EXPECT_TRUE(vectorAllNearEqual3(outAxis, axisZ, Traits::kLooseEps));
    EXPECT_TRUE(vectorAllNearEqual3(quatGetAxis(rotZ90), axisZ, Traits::kLooseEps));

    // Rotating +X by +90 deg around +Z yields +Y.
    const Vector vecX = vectorSet(Scalar(1.0), Scalar(0.0), Scalar(0.0), Scalar(0.0));
    const Vector rot1 = quatMulVector3(vecX, rotZ90);
    const Vector rot1NoScale = quatMulVector3NoScale(vecX, rotZ90);
    EXPECT_TRUE(vectorAllNearEqual3(rot1, axisY, Traits::kLooseEps));
    EXPECT_TRUE(vectorAllNearEqual3(rot1NoScale, axisY, Traits::kLooseEps));

    // Composition order: quatMul(q1, q2) applies q1 first, then q2.
    const Quat rotY90 = quatFromAxisAngle(axisY, halfPi);
    const Quat composed = quatMul(rotZ90, rotY90);
    const Vector v = vectorSet(Scalar(1.0), Scalar(2.0), Scalar(3.0), Scalar(0.0));
    const Vector stepByStep = quatMulVector3(quatMulVector3(v, rotZ90), rotY90);
    const Vector singleStep = quatMulVector3(v, composed);
    EXPECT_TRUE(vectorAllNearEqual3(stepByStep, singleStep, Traits::kLooseEps));

    // Euler round-trip consistency: zero angles yield identity.
    const Quat eulerZero = quatFromEuler(Scalar(0.0), Scalar(0.0), Scalar(0.0));
    EXPECT_TRUE(quatNearEqual(eulerZero, Traits::identity(), Traits::kEps));

    // Positive-W reconstruction from xyz.
    const Quat posW = quatEnsurePositiveW(composed);
    const Quat reconstructed = quatFromPositiveW(quatToVector(posW));
    EXPECT_TRUE(quatNearEqual(reconstructed, posW, Traits::kLooseEps));
}

TYPED_TEST(QuatTypedTest, RotationBetweenDirections)
{
    using Traits = QuatTypeTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Quat = typename Traits::Quat;

    const Vector xAxis = vectorSet(Scalar(1.0), Scalar(0.0), Scalar(0.0), Scalar(0.0));
    const Vector yAxis = vectorSet(Scalar(0.0), Scalar(1.0), Scalar(0.0), Scalar(0.0));
    const Vector negXAxis = vectorSet(Scalar(-1.0), Scalar(0.0), Scalar(0.0), Scalar(0.0));

    // Orthogonal directions.
    const Quat qXY = quatRotationBetween(xAxis, yAxis);
    EXPECT_TRUE(quatIsNormalized(qXY, Traits::kEps));
    EXPECT_TRUE(vectorAllNearEqual3(quatMulVector3(xAxis, qXY), yAxis, Traits::kLooseEps));

    // Identical directions -> identity.
    const Quat qSame = quatRotationBetween(xAxis, xAxis);
    EXPECT_TRUE(quatNearIdentity(qSame, Traits::kLooseEps));

    // Antiparallel directions -> 180-degree rotation mapping +X to -X.
    const Quat qOpp = quatRotationBetween(xAxis, negXAxis);
    EXPECT_TRUE(quatIsNormalized(qOpp, Traits::kEps));
    EXPECT_TRUE(vectorAllNearEqual3(quatMulVector3(xAxis, qOpp), negXAxis, Traits::kLooseEps));
}

TYPED_TEST(QuatTypedTest, InterpolationAndExponentialMap)
{
    using Traits = QuatTypeTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Quat = typename Traits::Quat;

    const Vector axisZ = vectorSet(Scalar(0.0), Scalar(0.0), Scalar(1.0), Scalar(0.0));
    const Quat q0 = Traits::identity();
    const Quat q90 = quatFromAxisAngle(axisZ, constants::kHalfPi<Scalar>);
    const Quat q45 = quatFromAxisAngle(axisZ, constants::kHalfPi<Scalar> * Scalar(0.5));

    // Shortest-path lerp & slerp even when end is negated (-q90).
    const Quat negQ90 = quatNeg(q90);
    const Quat lerpMid = quatLerp(q0, negQ90, Scalar(0.5));
    const Quat slerpMid = quatSlerp(q0, negQ90, Scalar(0.5));
    EXPECT_TRUE(quatNearEqual(quatEnsurePositiveW(lerpMid), quatEnsurePositiveW(q45), Traits::kLooseEps));
    EXPECT_TRUE(quatNearEqual(quatEnsurePositiveW(slerpMid), quatEnsurePositiveW(q45), Traits::kLooseEps));

    // Slerp near-zero angle fallback (identical endpoints).
    const Quat slerpSame = quatSlerp(q90, q90, Scalar(0.35));
    EXPECT_TRUE(quatNearEqual(slerpSame, q90, Traits::kLooseEps));

    // Log/Exp round-trip and Pow.
    const Quat logQ = quatLog(q90);
    EXPECT_NEAR(quatGetW(logQ), Scalar(0.0), Traits::kEps);
    const Quat expLogQ = quatExp(logQ);
    EXPECT_TRUE(quatNearEqual(expLogQ, q90, Traits::kLooseEps));

    const Quat halfPow = quatPow(q90, Scalar(0.5));
    EXPECT_TRUE(quatNearEqual(halfPow, q45, Traits::kLooseEps));

    // Near-identity log/exp edge case.
    const Quat logId = quatLog(q0);
    EXPECT_TRUE(quatNearEqual(quatExp(logId), q0, Traits::kEps));
}

TYPED_TEST(QuatTypedTest, PredicatesAndSelect)
{
    using Traits = QuatTypeTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Quat = typename Traits::Quat;
    using Mask = typename Traits::Mask;

    const Quat finiteQ = quatSet(Scalar(1.0), Scalar(2.0), Scalar(3.0), Scalar(4.0));
    EXPECT_TRUE(quatIsFinite(finiteQ));

    const Quat infQ = quatSetW(finiteQ, gp::NumericLimits<Scalar>::infinity());
    const Quat nanQ = quatSetX(finiteQ, gp::NumericLimits<Scalar>::quietNaN());
    EXPECT_FALSE(quatIsFinite(infQ));
    EXPECT_FALSE(quatIsFinite(nanQ));

    const Quat a = quatSet(Scalar(1.0), Scalar(2.0), Scalar(3.0), Scalar(4.0));
    const Quat b = quatSet(Scalar(5.0), Scalar(6.0), Scalar(7.0), Scalar(8.0));
    const Mask mask = maskSet(true, false, true, false);
    const Quat selected = quatSelect(mask, a, b);
    EXPECT_TRUE(quatNearEqual(selected, quatSet(Scalar(1.0), Scalar(6.0), Scalar(3.0), Scalar(8.0)), Traits::kEps));
}

TEST(QuatCastTest, Float32Float64RoundTrip)
{
    const QuatF qf = quatNormalize(quatSet(0.25f, -0.5f, 0.75f, 1.0f));
    const QuatD qd = quatCast(qf);
    const QuatF roundTrip = quatCast(qd);
    EXPECT_TRUE(quatNearEqual(qf, roundTrip, 1.0e-6f));
}

}   // namespace gp::simd::tests
