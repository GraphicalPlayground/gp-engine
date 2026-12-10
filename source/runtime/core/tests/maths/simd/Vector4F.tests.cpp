// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "maths/simd/vector/Vector4F.hpp"
#include "maths/simd/vector/Vector4D.hpp"
#include "templates/NumericLimits.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::simd::tests
{

TEST(Vector4FTest, ConstructionLoadStoreAndCast)
{
    const Vector4F z = vectorZero();
    EXPECT_FLOAT_EQ(vectorGetX(z), 0.0f);
    EXPECT_FLOAT_EQ(vectorGetY(z), 0.0f);
    EXPECT_FLOAT_EQ(vectorGetZ(z), 0.0f);
    EXPECT_FLOAT_EQ(vectorGetW(z), 0.0f);

    const Vector4F fwd = vectorCoordForward();
    const Vector4F up = vectorCoordUp();
    const Vector4F right = vectorCoordCross();
    EXPECT_FLOAT_EQ(vectorGetZ(fwd), 1.0f);
    EXPECT_FLOAT_EQ(vectorGetY(up), 1.0f);
    EXPECT_FLOAT_EQ(vectorGetX(right), 1.0f);

    const Float4F src4{ 1.5f, -2.5f, 3.25f, 4.75f };
    const Vector4F v = vectorLoad(&src4);
    Float4F dst4{};
    vectorStore(v, &dst4);
    EXPECT_EQ(dst4, src4);

    Float3F dst3{};
    vectorStore3(v, &dst3);
    EXPECT_FLOAT_EQ(dst3.x, 1.5f);
    EXPECT_FLOAT_EQ(dst3.y, -2.5f);
    EXPECT_FLOAT_EQ(dst3.z, 3.25f);

    Float2F dst2{};
    vectorStore2(v, &dst2);
    EXPECT_FLOAT_EQ(dst2.x, 1.5f);
    EXPECT_FLOAT_EQ(dst2.y, -2.5f);

    gp::Float32 dst1 = 0.0f;
    vectorStore1(v, &dst1);
    EXPECT_FLOAT_EQ(dst1, 1.5f);

    const Vector4F v3 = vectorLoad(&dst3);
    EXPECT_FLOAT_EQ(vectorGetW(v3), 0.0f);

    const Vector4D vd = vectorCast(v);
    const Vector4F vRoundTrip = vectorCast(vd);
    EXPECT_TRUE(vectorAllEqual(v, vRoundTrip));
}

TEST(Vector4FTest, LaneSettersDupMixAndTranspose)
{
    const Vector4F a = vectorSet(1.0f, 2.0f, 3.0f, 4.0f);
    const Vector4F b = vectorSet(5.0f, 6.0f, 7.0f, 8.0f);

    EXPECT_FLOAT_EQ(vectorGetX(vectorSetX(a, 10.0f)), 10.0f);
    EXPECT_FLOAT_EQ(vectorGetY(vectorSetY(a, 20.0f)), 20.0f);
    EXPECT_FLOAT_EQ(vectorGetZ(vectorSetZ(a, 30.0f)), 30.0f);
    EXPECT_FLOAT_EQ(vectorGetW(vectorSetW(a, 40.0f)), 40.0f);

    EXPECT_TRUE(vectorAllEqual(vectorDupX(a), vectorSet(1.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorDupY(a), vectorSet(2.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorDupZ(a), vectorSet(3.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorDupW(a), vectorSet(4.0f)));

    // Mix: all lhs, all rhs, split halves, interleaved
    EXPECT_TRUE(vectorAllEqual(vectorMix<Mix4::W, Mix4::Z, Mix4::Y, Mix4::X>(a, b), vectorSet(4.0f, 3.0f, 2.0f, 1.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorMix<Mix4::D, Mix4::C, Mix4::B, Mix4::A>(a, b), vectorSet(8.0f, 7.0f, 6.0f, 5.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorMix<Mix4::X, Mix4::Y, Mix4::C, Mix4::D>(a, b), vectorSet(1.0f, 2.0f, 7.0f, 8.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorMix<Mix4::A, Mix4::B, Mix4::Z, Mix4::W>(a, b), vectorSet(5.0f, 6.0f, 3.0f, 4.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorMix<Mix4::X, Mix4::A, Mix4::Y, Mix4::B>(a, b), vectorSet(1.0f, 5.0f, 2.0f, 6.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorMix<Mix4::D, Mix4::X, Mix4::C, Mix4::Y>(a, b), vectorSet(8.0f, 1.0f, 7.0f, 2.0f)));

    // Transpose 4x4
    const Vector4F r0 = vectorSet(1.0f, 2.0f, 3.0f, 4.0f);
    const Vector4F r1 = vectorSet(5.0f, 6.0f, 7.0f, 8.0f);
    const Vector4F r2 = vectorSet(9.0f, 10.0f, 11.0f, 12.0f);
    const Vector4F r3 = vectorSet(13.0f, 14.0f, 15.0f, 16.0f);
    Vector4F c0{};
    Vector4F c1{};
    Vector4F c2{};
    Vector4F c3{};
    vectorTranspose4x4(r0, r1, r2, r3, c0, c1, c2, c3);
    EXPECT_TRUE(vectorAllEqual(c0, vectorSet(1.0f, 5.0f, 9.0f, 13.0f)));
    EXPECT_TRUE(vectorAllEqual(c1, vectorSet(2.0f, 6.0f, 10.0f, 14.0f)));
    EXPECT_TRUE(vectorAllEqual(c2, vectorSet(3.0f, 7.0f, 11.0f, 15.0f)));
    EXPECT_TRUE(vectorAllEqual(c3, vectorSet(4.0f, 8.0f, 12.0f, 16.0f)));
}

TEST(Vector4FTest, ArithmeticRangeRoundingAndBitwise)
{
    const Vector4F a = vectorSet(4.0f, 9.0f, 16.0f, 25.0f);
    const Vector4F b = vectorSet(2.0f, 3.0f, 4.0f, 5.0f);
    const Vector4F c = vectorSet(1.0f, 1.0f, 1.0f, 1.0f);

    EXPECT_TRUE(vectorAllEqual(vectorAdd(a, b), vectorSet(6.0f, 12.0f, 20.0f, 30.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorSub(a, b), vectorSet(2.0f, 6.0f, 12.0f, 20.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorMul(a, b), vectorSet(8.0f, 27.0f, 64.0f, 125.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorMul(b, 2.0f), vectorSet(4.0f, 6.0f, 8.0f, 10.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorMulAdd(a, b, c), vectorSet(9.0f, 28.0f, 65.0f, 126.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorNegMulSub(b, b, a), vectorSet(0.0f, 0.0f, 0.0f, 0.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorDiv(a, b), vectorSet(2.0f, 3.0f, 4.0f, 5.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorSqrt(a), b));
    EXPECT_TRUE(vectorAllNearEqual(vectorSqrtReciprocal(a), vectorSet(0.5f, 1.0f / 3.0f, 0.25f, 0.2f), 1.0e-6f));
    EXPECT_TRUE(vectorAllEqual(vectorAbs(vectorNeg(b)), b));

    EXPECT_FLOAT_EQ(vectorGetMinComponent(vectorSet(3.0f, -5.0f, 2.0f, 8.0f)), -5.0f);
    EXPECT_FLOAT_EQ(vectorGetMaxComponent(vectorSet(3.0f, -5.0f, 2.0f, 8.0f)), 8.0f);

    const Vector4F clamped = vectorClamp(vectorSet(-5.0f, 0.5f, 2.0f, 10.0f), vectorSet(0.0f), vectorSet(1.0f));
    EXPECT_TRUE(vectorAllEqual(clamped, vectorSet(0.0f, 0.5f, 1.0f, 1.0f)));

    const Vector4F rnd = vectorSet(1.5f, 2.5f, -1.5f, -2.5f);
    EXPECT_TRUE(vectorAllEqual(vectorFloor(rnd), vectorSet(1.0f, 2.0f, -2.0f, -3.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorCeil(rnd), vectorSet(2.0f, 3.0f, -1.0f, -2.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorRoundSymmetric(rnd), vectorSet(2.0f, 3.0f, -2.0f, -3.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorRoundBankers(rnd), vectorSet(2.0f, 2.0f, -2.0f, -2.0f)));

    const Vector4F sel = vectorSelect(maskSet(true, false, true, false), a, b);
    EXPECT_TRUE(vectorAllEqual(sel, vectorSet(4.0f, 3.0f, 16.0f, 5.0f)));

    EXPECT_TRUE(vectorAllEqual(vectorSign(vectorSet(2.0f, -3.0f, 0.0f, -0.0f)), vectorSet(1.0f, -1.0f, 1.0f, -1.0f)));
    EXPECT_TRUE(vectorAllEqual(vectorLerp(vectorSet(0.0f), vectorSet(10.0f), 0.25f), vectorSet(2.5f)));
}

TEST(Vector4FTest, GeometricOperations)
{
    const Vector4F x = vectorSet(1.0f, 0.0f, 0.0f, 0.0f);
    const Vector4F y = vectorSet(0.0f, 1.0f, 0.0f, 0.0f);
    const Vector4F z = vectorCross3(x, y);
    EXPECT_TRUE(vectorAllNearEqual3(z, vectorSet(0.0f, 0.0f, 1.0f, 0.0f), 1.0e-6f));

    const Vector4F v = vectorSet(3.0f, 4.0f, 0.0f, 12.0f);
    EXPECT_FLOAT_EQ(vectorDot2(v, v), 25.0f);
    EXPECT_FLOAT_EQ(vectorDot3(v, v), 25.0f);
    EXPECT_FLOAT_EQ(vectorDot(v, v), 169.0f);
    EXPECT_FLOAT_EQ(vectorLength3(v), 5.0f);
    EXPECT_FLOAT_EQ(vectorLength(v), 13.0f);
    EXPECT_FLOAT_EQ(vectorDistance3(vectorSet(1.0f, 2.0f, 3.0f, 0.0f), vectorSet(4.0f, 6.0f, 3.0f, 0.0f)), 5.0f);

    const Vector4F n4 = vectorNormalize(v);
    EXPECT_TRUE(vectorIsNormalized(n4, 1.0e-5f));
    const Vector4F n3 = vectorNormalize3(v);
    EXPECT_TRUE(vectorIsNormalized3(n3, 1.0e-5f));

    // Zero vector fallback
    const Vector4F fallback = vectorSet(0.0f, 1.0f, 0.0f, 0.0f);
    EXPECT_TRUE(vectorAllEqual(vectorNormalize3(vectorZeroF(), fallback), fallback));
}

TEST(Vector4FTest, TranscendentalsAndComparisons)
{
    const Vector4F x = vectorSet(0.0f, 0.5f, 1.0f, 2.0f);
    const Vector4F expX = vectorExp(x);
    EXPECT_NEAR(vectorGetX(expX), std::exp(0.0f), 1.0e-5f);
    EXPECT_NEAR(vectorGetY(expX), std::exp(0.5f), 1.0e-5f);
    EXPECT_NEAR(vectorGetZ(expX), std::exp(1.0f), 1.0e-5f);
    EXPECT_NEAR(vectorGetW(expX), std::exp(2.0f), 1.0e-4f);

    const Vector4F logExpX = vectorLog(expX);
    EXPECT_TRUE(vectorAllNearEqual(logExpX, x, 1.0e-5f));

    const Vector4F powRes = vectorPow(vectorSet(2.0f, 3.0f, 4.0f, 5.0f), vectorSet(3.0f, 2.0f, 0.5f, 1.0f));
    EXPECT_TRUE(vectorAllNearEqual(powRes, vectorSet(8.0f, 9.0f, 2.0f, 5.0f), 1.0e-4f));

    const Vector4F angles = vectorSet(-1.0f, 0.0f, 0.5f, 1.25f);
    Vector4F s{};
    Vector4F c{};
    vectorSinCos(angles, s, c);
    EXPECT_TRUE(vectorAllNearEqual(vectorAdd(vectorMul(s, s), vectorMul(c, c)), vectorSet(1.0f), 1.0e-5f));

    const Vector4F unit = vectorSet(-0.8f, -0.2f, 0.3f, 0.9f);
    EXPECT_TRUE(vectorAllNearEqual(vectorSin(vectorAsin(unit)), unit, 1.0e-4f));
    EXPECT_TRUE(vectorAllNearEqual(vectorCos(vectorAcos(unit)), unit, 1.0e-4f));
    EXPECT_TRUE(vectorAllNearEqual(
        vectorAtan2(vectorSet(1.0f, 1.0f, -1.0f, -1.0f), vectorSet(1.0f, -1.0f, -1.0f, 1.0f)),
        vectorSet(0.78539816f, 2.35619449f, -2.35619449f, -0.78539816f),
        1.0e-4f
    ));

    EXPECT_TRUE(vectorIsFinite(x));
    const Vector4F withInf = vectorSet(1.0f, 2.0f, 3.0f, gp::NumericLimits<gp::Float32>::infinity());
    EXPECT_FALSE(vectorIsFinite(withInf));
    EXPECT_TRUE(vectorIsFinite3(withInf));
    EXPECT_TRUE(vectorIsFinite2(withInf));

    EXPECT_TRUE(vectorAllLessThan(vectorSet(1.0f, 2.0f, 3.0f, 4.0f), vectorSet(2.0f, 3.0f, 4.0f, 5.0f)));
    EXPECT_TRUE(vectorAnyGreaterThan(vectorSet(1.0f, 5.0f, 3.0f, 4.0f), vectorSet(2.0f, 3.0f, 4.0f, 5.0f)));
}

}   // namespace gp::simd::tests
