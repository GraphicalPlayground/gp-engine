// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/vector/Vector4D.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "templates/NumericLimits.hpp"
#include <cmath>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::simd::tests
{

TEST(Vector4DTest, ConstructionLoadStoreAndCast)
{
    const Vector4D z = vectorZero();
    EXPECT_DOUBLE_EQ(vectorGetX(z), 0.0);
    EXPECT_DOUBLE_EQ(vectorGetY(z), 0.0);
    EXPECT_DOUBLE_EQ(vectorGetZ(z), 0.0);
    EXPECT_DOUBLE_EQ(vectorGetW(z), 0.0);

    const Float4D src4{ 1.5, -2.5, 3.25, 4.75 };
    const Vector4D v = vectorLoad(&src4);
    Float4D dst4{};
    vectorStore(v, &dst4);
    EXPECT_EQ(dst4, src4);

    Float3D dst3{};
    vectorStore3(v, &dst3);
    EXPECT_DOUBLE_EQ(dst3.x, 1.5);
    EXPECT_DOUBLE_EQ(dst3.y, -2.5);
    EXPECT_DOUBLE_EQ(dst3.z, 3.25);

    Float2D dst2{};
    vectorStore2(v, &dst2);
    EXPECT_DOUBLE_EQ(dst2.x, 1.5);
    EXPECT_DOUBLE_EQ(dst2.y, -2.5);

    gp::Float64 dst1 = 0.0;
    vectorStore1(v, &dst1);
    EXPECT_DOUBLE_EQ(dst1, 1.5);

    const Vector4F vf = vectorCast(v);
    const Vector4D vdRoundTrip = vectorCast(vf);
    EXPECT_TRUE(vectorAllEqual(v, vdRoundTrip));
}

TEST(Vector4DTest, LaneSettersDupMixAndTranspose)
{
    const Vector4D a = vectorSet(1.0, 2.0, 3.0, 4.0);
    const Vector4D b = vectorSet(5.0, 6.0, 7.0, 8.0);

    EXPECT_DOUBLE_EQ(vectorGetX(vectorSetX(a, 10.0)), 10.0);
    EXPECT_DOUBLE_EQ(vectorGetY(vectorSetY(a, 20.0)), 20.0);
    EXPECT_DOUBLE_EQ(vectorGetZ(vectorSetZ(a, 30.0)), 30.0);
    EXPECT_DOUBLE_EQ(vectorGetW(vectorSetW(a, 40.0)), 40.0);

    EXPECT_TRUE(vectorAllEqual(vectorDupX(a), vectorSet(1.0)));
    EXPECT_TRUE(vectorAllEqual(vectorDupY(a), vectorSet(2.0)));
    EXPECT_TRUE(vectorAllEqual(vectorDupZ(a), vectorSet(3.0)));
    EXPECT_TRUE(vectorAllEqual(vectorDupW(a), vectorSet(4.0)));

    EXPECT_TRUE(vectorAllEqual(vectorMix<Mix4::W, Mix4::Z, Mix4::Y, Mix4::X>(a, b), vectorSet(4.0, 3.0, 2.0, 1.0)));
    EXPECT_TRUE(vectorAllEqual(vectorMix<Mix4::X, Mix4::A, Mix4::Y, Mix4::B>(a, b), vectorSet(1.0, 5.0, 2.0, 6.0)));
    EXPECT_TRUE(vectorAllEqual(vectorMix<Mix4::D, Mix4::X, Mix4::C, Mix4::Y>(a, b), vectorSet(8.0, 1.0, 7.0, 2.0)));

    const Vector4D r0 = vectorSet(1.0, 2.0, 3.0, 4.0);
    const Vector4D r1 = vectorSet(5.0, 6.0, 7.0, 8.0);
    const Vector4D r2 = vectorSet(9.0, 10.0, 11.0, 12.0);
    const Vector4D r3 = vectorSet(13.0, 14.0, 15.0, 16.0);
    Vector4D c0{};
    Vector4D c1{};
    Vector4D c2{};
    Vector4D c3{};
    vectorTranspose4x4(r0, r1, r2, r3, c0, c1, c2, c3);
    EXPECT_TRUE(vectorAllEqual(c0, vectorSet(1.0, 5.0, 9.0, 13.0)));
    EXPECT_TRUE(vectorAllEqual(c1, vectorSet(2.0, 6.0, 10.0, 14.0)));
    EXPECT_TRUE(vectorAllEqual(c2, vectorSet(3.0, 7.0, 11.0, 15.0)));
    EXPECT_TRUE(vectorAllEqual(c3, vectorSet(4.0, 8.0, 12.0, 16.0)));
}

TEST(Vector4DTest, ArithmeticGeometricTranscendentalsAndPredicates)
{
    const Vector4D a = vectorSet(4.0, 9.0, 16.0, 25.0);
    const Vector4D b = vectorSet(2.0, 3.0, 4.0, 5.0);
    EXPECT_TRUE(vectorAllEqual(vectorAdd(a, b), vectorSet(6.0, 12.0, 20.0, 30.0)));
    EXPECT_TRUE(vectorAllEqual(vectorSub(a, b), vectorSet(2.0, 6.0, 12.0, 20.0)));
    EXPECT_TRUE(vectorAllEqual(vectorMul(a, b), vectorSet(8.0, 27.0, 64.0, 125.0)));
    EXPECT_TRUE(vectorAllEqual(vectorDiv(a, b), vectorSet(2.0, 3.0, 4.0, 5.0)));
    EXPECT_TRUE(vectorAllEqual(vectorSqrt(a), b));

    const Vector4D rnd = vectorSet(1.5, 2.5, -1.5, -2.5);
    EXPECT_TRUE(vectorAllEqual(vectorFloor(rnd), vectorSet(1.0, 2.0, -2.0, -3.0)));
    EXPECT_TRUE(vectorAllEqual(vectorCeil(rnd), vectorSet(2.0, 3.0, -1.0, -2.0)));
    EXPECT_TRUE(vectorAllEqual(vectorRoundSymmetric(rnd), vectorSet(2.0, 3.0, -2.0, -3.0)));
    EXPECT_TRUE(vectorAllEqual(vectorRoundBankers(rnd), vectorSet(2.0, 2.0, -2.0, -2.0)));

    const Vector4D v = vectorSet(3.0, 4.0, 0.0, 12.0);
    EXPECT_DOUBLE_EQ(vectorDot2(v, v), 25.0);
    EXPECT_DOUBLE_EQ(vectorDot3(v, v), 25.0);
    EXPECT_DOUBLE_EQ(vectorDot(v, v), 169.0);
    EXPECT_DOUBLE_EQ(vectorLength3(v), 5.0);
    EXPECT_DOUBLE_EQ(vectorLength(v), 13.0);
    EXPECT_TRUE(vectorIsNormalized(vectorNormalize(v), 1.0e-12));
    EXPECT_TRUE(vectorIsNormalized3(vectorNormalize3(v), 1.0e-12));

    const Vector4D cross = vectorCross3(vectorSet(1.0, 0.0, 0.0, 0.0), vectorSet(0.0, 1.0, 0.0, 0.0));
    EXPECT_TRUE(vectorAllNearEqual3(cross, vectorSet(0.0, 0.0, 1.0, 0.0), 1.0e-12));

    const Vector4D x = vectorSet(0.0, 0.5, 1.0, 2.0);
    const Vector4D expX = vectorExp(x);
    EXPECT_TRUE(vectorAllNearEqual(vectorLog(expX), x, 1.0e-12));

    const Vector4D angles = vectorSet(-1.0, 0.0, 0.5, 1.25);
    Vector4D s{};
    Vector4D c{};
    vectorSinCos(angles, s, c);
    EXPECT_TRUE(vectorAllNearEqual(vectorAdd(vectorMul(s, s), vectorMul(c, c)), vectorSet(1.0), 1.0e-12));

    const Vector4D withNaN = vectorSet(1.0, 2.0, 3.0, gp::NumericLimits<gp::Float64>::quietNaN());
    EXPECT_FALSE(vectorIsFinite(withNaN));
    EXPECT_TRUE(vectorIsFinite3(withNaN));
}

}   // namespace gp::simd::tests
