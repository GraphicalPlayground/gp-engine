// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/base/FloatingPoint.hpp"
#include "maths/simd/Simd.hpp"
#include "templates/NumericLimits.hpp"
#include <gtest/gtest.h>

namespace gp::simd::tests
{

TEST(PackingTest, Vector4FHalfFloatRoundTrip)
{
    const Vector4F exact = vectorSet(0.0f, -1.0f, 1.5f, 65504.0f);
    gp::UInt16 packed[4] = {};
    vectorPackHalf(exact, packed);
    const Vector4F unpacked = vectorUnpackHalf(packed);

    EXPECT_FLOAT_EQ(vectorGetX(unpacked), 0.0f);
    EXPECT_FLOAT_EQ(vectorGetY(unpacked), -1.0f);
    EXPECT_FLOAT_EQ(vectorGetZ(unpacked), 1.5f);
    EXPECT_FLOAT_EQ(vectorGetW(unpacked), 65504.0f);

    // Special values: +inf, -inf, subnormal, NaN
    const gp::Float32 tinySubnormal = 6.103515625e-5f * 0.5f;   // 2^-15 (half subnormal)
    const Vector4F specials = vectorSet(
        gp::NumericLimits<gp::Float32>::infinity(),
        -gp::NumericLimits<gp::Float32>::infinity(),
        tinySubnormal,
        gp::NumericLimits<gp::Float32>::quietNaN()
    );
    gp::UInt16 packedSpec[4] = {};
    vectorPackHalf(specials, packedSpec);
    const Vector4F unpackedSpec = vectorUnpackHalf(packedSpec);

    EXPECT_TRUE(std::isinf(vectorGetX(unpackedSpec)) && vectorGetX(unpackedSpec) > 0.0f);
    EXPECT_TRUE(std::isinf(vectorGetY(unpackedSpec)) && vectorGetY(unpackedSpec) < 0.0f);
    EXPECT_NEAR(vectorGetZ(unpackedSpec), tinySubnormal, 1.0e-7f);
    EXPECT_TRUE(gp::math::isNaN(vectorGetW(unpackedSpec)));
}

TEST(PackingTest, QuatPackUnpackXyzAndHalf)
{
    const QuatF qf = quatNeg(quatNormalize(quatSet(0.2f, -0.4f, 0.5f, 0.7f)));
    gp::Float32 xyzF[3] = {};
    quatPackXyz(qf, xyzF);
    const QuatF unpackedF = quatUnpackXyz(xyzF);
    EXPECT_GE(quatGetW(unpackedF), 0.0f);
    EXPECT_TRUE(quatNearEqual(unpackedF, quatEnsurePositiveW(qf), 1.0e-5f));

    gp::UInt16 halfQ[4] = {};
    quatPackHalf(qf, halfQ);
    const QuatF unpackedHalf = quatNormalize(quatUnpackHalf(halfQ));
    EXPECT_TRUE(quatNearEqual(quatEnsurePositiveW(unpackedHalf), quatEnsurePositiveW(qf), 1.0e-3f));

    const QuatD qd = quatNeg(quatNormalize(quatSet(0.2, -0.4, 0.5, 0.7)));
    gp::Float64 xyzD[3] = {};
    quatPackXyz(qd, xyzD);
    const QuatD unpackedD = quatUnpackXyz(xyzD);
    EXPECT_GE(quatGetW(unpackedD), 0.0);
    EXPECT_TRUE(quatNearEqual(unpackedD, quatEnsurePositiveW(qd), 1.0e-12));
}

}   // namespace gp::simd::tests
