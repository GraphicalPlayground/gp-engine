// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/Simd.hpp"
#include <gtest/gtest.h>

namespace gp::simd::tests
{

namespace
{

template <typename InScalarType>
struct TransformTraits;

template <>
struct TransformTraits<gp::Float32>
{
    using Scalar = gp::Float32;
    using Vector = Vector4F;
    using Quat = QuatF;
    using Mat3 = Matrix3x3F;
    using Mat3x4 = Matrix3x4F;
    using VQ = VQF;
    using VQS = VQSF;
    using VQV = VQVF;
    using VQM = VQMF;

    static constexpr gp::Float32 kEps = 1.0e-5f;
    static constexpr gp::Float32 kLooseEps = 1.0e-4f;
};

template <>
struct TransformTraits<gp::Float64>
{
    using Scalar = gp::Float64;
    using Vector = Vector4D;
    using Quat = QuatD;
    using Mat3 = Matrix3x3D;
    using Mat3x4 = Matrix3x4D;
    using VQ = VQD;
    using VQS = VQSD;
    using VQV = VQVD;
    using VQM = VQMD;

    static constexpr gp::Float64 kEps = 1.0e-12;
    static constexpr gp::Float64 kLooseEps = 1.0e-9;
};

template <typename InScalarType>
class TransformTypedTest : public ::testing::Test
{};

using TransformScalarTypes = ::testing::Types<gp::Float32, gp::Float64>;
TYPED_TEST_SUITE(TransformTypedTest, TransformScalarTypes);

}   // namespace

TYPED_TEST(TransformTypedTest, VqGroupAndMatrixEquivalence)
{
    using Traits = TransformTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Quat = typename Traits::Quat;
    using Mat3x4 = typename Traits::Mat3x4;
    using VQ = typename Traits::VQ;

    const VQ id = vqIdentity();
    EXPECT_TRUE(vqIsFinite(id));
    EXPECT_TRUE(vqNearIdentity(id));

    const Quat r1 =
        quatFromAxisAngle(vectorNormalize3(vectorSet(Scalar(1.0), Scalar(2.0), Scalar(0.5), Scalar(0.0))), Scalar(0.8));
    const Quat r2 = quatFromAxisAngle(
        vectorNormalize3(vectorSet(Scalar(-0.5), Scalar(1.0), Scalar(1.5), Scalar(0.0))), Scalar(1.2)
    );
    const VQ t1 = vqSet(r1, vectorSet(Scalar(3.0), Scalar(-2.0), Scalar(5.0), Scalar(0.0)));
    const VQ t2 = vqSet(r2, vectorSet(Scalar(-1.0), Scalar(4.0), Scalar(-3.0), Scalar(0.0)));

    // T * T^-1 == I
    const VQ t1Inv = vqInverse(t1);
    EXPECT_TRUE(vqNearIdentity(vqMul(t1, t1Inv)));
    EXPECT_TRUE(vqNearIdentity(vqMul(t1Inv, t1)));

    // Composition matches Matrix3x4
    const VQ composed = vqMul(t1, t2);
    const Mat3x4 mComposed = matrixMul(matrixFromVQ(t1), matrixFromVQ(t2));
    const Vector p = vectorSet(Scalar(1.5), Scalar(-2.5), Scalar(3.5), Scalar(0.0));
    EXPECT_TRUE(vectorAllNearEqual3(vqMulPoint3(p, composed), matrixMulPoint3(p, mComposed), Traits::kLooseEps));

    // Matrix round-trip
    const VQ fromM = vqFromMatrix(matrixFromVQ(composed));
    EXPECT_TRUE(vectorAllNearEqual3(vqMulPoint3(p, fromM), vqMulPoint3(p, composed), Traits::kLooseEps));
}

TYPED_TEST(TransformTypedTest, VqsSimilarityGroup)
{
    using Traits = TransformTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Quat = typename Traits::Quat;
    using VQS = typename Traits::VQS;

    const VQS id = vqsIdentity();
    EXPECT_TRUE(vqsIsFinite(id));
    EXPECT_TRUE(vqsNearIdentity(id));

    const Quat r1 = quatFromAxisAngle(vectorSet(Scalar(0.0), Scalar(1.0), Scalar(0.0), Scalar(0.0)), Scalar(0.9));
    const Quat r2 = quatFromAxisAngle(vectorSet(Scalar(1.0), Scalar(0.0), Scalar(0.0), Scalar(0.0)), Scalar(0.6));
    const VQS t1 = vqsSet(r1, vectorSet(Scalar(2.0), Scalar(3.0), Scalar(-4.0), Scalar(0.0)), Scalar(2.5));
    const VQS t2 = vqsSet(r2, vectorSet(Scalar(-5.0), Scalar(1.0), Scalar(2.0), Scalar(0.0)), Scalar(0.5));

    const VQS t1Inv = vqsInverse(t1);
    EXPECT_TRUE(vqsNearIdentity(vqsMul(t1, t1Inv), Traits::kLooseEps, Traits::kLooseEps, Traits::kLooseEps));

    const VQS composed = vqsMul(t1, t2);
    const Vector p = vectorSet(Scalar(1.0), Scalar(2.0), Scalar(3.0), Scalar(0.0));
    EXPECT_TRUE(vectorAllNearEqual3(
        vqsMulPoint3(p, composed), vqsMulPoint3(vqsMulPoint3(p, t1), t2), Traits::kLooseEps * Scalar(10.0)
    ));

    // Matrix round-trip (including negative uniform scale)
    const VQS negScale = vqsSet(r1, vectorSet(Scalar(1.0), Scalar(-2.0), Scalar(3.0), Scalar(0.0)), Scalar(-2.0));
    const VQS roundTrip = vqsFromMatrix(matrixFromVQS(negScale));
    EXPECT_TRUE(
        vectorAllNearEqual3(vqsMulPoint3(p, roundTrip), vqsMulPoint3(p, negScale), Traits::kLooseEps * Scalar(10.0))
    );
}

TYPED_TEST(TransformTypedTest, VqvTrsOperations)
{
    using Traits = TransformTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Quat = typename Traits::Quat;
    using VQV = typename Traits::VQV;

    const VQV id = vqvIdentity();
    EXPECT_TRUE(vqvIsFinite(id));
    EXPECT_TRUE(vqvNearIdentity(id));

    const Quat rot = quatFromAxisAngle(vectorSet(Scalar(0.0), Scalar(0.0), Scalar(1.0), Scalar(0.0)), Scalar(0.75));
    const Vector trans = vectorSet(Scalar(4.0), Scalar(-1.0), Scalar(2.0), Scalar(0.0));
    const Vector scale = vectorSet(Scalar(2.0), Scalar(0.5), Scalar(3.0), Scalar(0.0));
    const VQV t = vqvSet(rot, trans, scale);

    const Vector p = vectorSet(Scalar(1.0), Scalar(-2.0), Scalar(3.0), Scalar(0.0));
    const Vector worldP = vqvMulPoint3(p, t);
    const Vector localP = vqvInverseMulPoint3(worldP, t);
    EXPECT_TRUE(vectorAllNearEqual3(localP, p, Traits::kLooseEps * Scalar(10.0)));
    EXPECT_TRUE(vectorAllNearEqual3(worldP, matrixMulPoint3(p, matrixFromVQV(t)), Traits::kLooseEps * Scalar(10.0)));

    const VQV fromM = vqvFromMatrix(matrixFromVQV(t));
    EXPECT_TRUE(vectorAllNearEqual3(vqvMulPoint3(p, fromM), worldP, Traits::kLooseEps * Scalar(10.0)));
}

TYPED_TEST(TransformTypedTest, VqmAffineGroupWithShear)
{
    using Traits = TransformTraits<TypeParam>;
    using Scalar = typename Traits::Scalar;
    using Vector = typename Traits::Vector;
    using Quat = typename Traits::Quat;
    using Mat3x4 = typename Traits::Mat3x4;
    using VQM = typename Traits::VQM;

    const VQM id = vqmIdentity();
    EXPECT_TRUE(vqmIsFinite(id));

    const Quat r1 = quatFromAxisAngle(vectorSet(Scalar(0.0), Scalar(1.0), Scalar(0.0), Scalar(0.0)), Scalar(0.8));
    const Quat r2 = quatFromAxisAngle(vectorSet(Scalar(1.0), Scalar(0.0), Scalar(0.0), Scalar(0.0)), Scalar(1.1));
    const VQM t1 = vqmSet(
        r1,
        vectorSet(Scalar(2.0), Scalar(-3.0), Scalar(1.0), Scalar(0.0)),
        vectorSet(Scalar(2.0), Scalar(0.5), Scalar(3.0), Scalar(0.0))
    );
    const VQM t2 = vqmSet(
        r2,
        vectorSet(Scalar(-1.0), Scalar(4.0), Scalar(2.0), Scalar(0.0)),
        vectorSet(Scalar(0.5), Scalar(2.0), Scalar(1.5), Scalar(0.0))
    );

    // Exact associative composition with rotated non-uniform scale (introduces shear!)
    const VQM composed = vqmMul(t1, t2);
    const Mat3x4 mComposed = matrixMul(matrixFromVQM(t1), matrixFromVQM(t2));
    const Vector p = vectorSet(Scalar(1.5), Scalar(-2.0), Scalar(3.25), Scalar(0.0));
    EXPECT_TRUE(
        vectorAllNearEqual3(vqmMulPoint3(p, composed), matrixMulPoint3(p, mComposed), Traits::kLooseEps * Scalar(20.0))
    );

    // Exact inverse even with shear
    const VQM composedInv = vqmInverse(composed);
    const Vector back = vqmMulPoint3(vqmMulPoint3(p, composed), composedInv);
    EXPECT_TRUE(vectorAllNearEqual3(back, p, Traits::kLooseEps * Scalar(20.0)));

    // Matrix3x4 -> VQM decomposition round-trip
    const VQM decomp = vqmFromMatrix(mComposed);
    EXPECT_TRUE(
        vectorAllNearEqual3(vqmMulPoint3(p, decomp), vqmMulPoint3(p, composed), Traits::kLooseEps * Scalar(20.0))
    );
}

TEST(TransformCastTest, Float32Float64RoundTrip)
{
    const QuatF r = quatFromAxisAngle(vectorSet(0.0f, 1.0f, 0.0f, 0.0f), 0.5f);
    const Vector4F t = vectorSet(1.0f, 2.0f, 3.0f, 0.0f);

    const VQF vqf = vqSet(r, t);
    EXPECT_TRUE(vqNearEqual(vqCast(vqCast(vqf)), vqf, 1.0e-5f));

    const VQSF vqsf = vqsSet(r, t, 2.0f);
    EXPECT_TRUE(vqsNearEqual(vqsCast(vqsCast(vqsf)), vqsf, 1.0e-5f));

    const VQVF vqvf = vqvSet(r, t, vectorSet(1.0f, 2.0f, 3.0f, 0.0f));
    EXPECT_TRUE(vqvNearEqual(vqvCast(vqvCast(vqvf)), vqvf, 1.0e-5f));

    const VQMF vqmf = vqmIdentity();
    EXPECT_TRUE(vqmNearEqual(vqmCast(vqmCast(vqmf)), vqmf, 1.0e-5f));
}

}   // namespace gp::simd::tests
