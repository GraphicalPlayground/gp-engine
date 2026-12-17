// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "geometry/VertexPacking.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Constants.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

namespace
{

constexpr UInt32 kSampleCount = 20000u;
constexpr Float64 kMaxNormalErrorDegrees = 0.01;    // ADR-0066 bound for the TangentFrame stream.
constexpr Float64 kMaxTangentErrorDegrees = 0.02;   // Same bound plus the stolen sign bit (1 / 32767 in oct space).

/// @brief Returns the `index`-th point of an evenly distributed Fibonacci lattice on the unit sphere.
math::Vector3<Float32> fibonacciSpherePoint(const UInt32 index, const UInt32 count)
{
    const Float64 goldenAngle = math::Constants<Float64>::pi * (3.0 - gp::math::sqrt(5.0));
    const Float64 z = 1.0 - (2.0 * static_cast<Float64>(index) + 1.0) / static_cast<Float64>(count);
    const Float64 radius = gp::math::sqrt(1.0 - z * z);
    const Float64 phi = goldenAngle * static_cast<Float64>(index);
    return math::Vector3<Float32>{ static_cast<Float32>(radius * std::cos(phi)),
                                   static_cast<Float32>(radius * std::sin(phi)),
                                   static_cast<Float32>(z) };
}

/// @brief Returns the angle between two unit vectors, in degrees, computed in double precision.
Float64 angleDegrees(const math::Vector3<Float32>& lhs, const math::Vector3<Float32>& rhs)
{
    const math::Vector3<Float64> a{ lhs };
    const math::Vector3<Float64> b{ rhs };
    return std::atan2(a.cross(b).length(), a.dot(b)) * math::Constants<Float64>::radToDeg;
}

/// @brief Builds a unit tangent orthogonal to `normal`.
math::Vector3<Float32> orthogonalTangent(const math::Vector3<Float32>& normal)
{
    const math::Vector3<Float32> helper = gp::math::abs(normal.z) < 0.9f ? math::Vector3<Float32>{ 0.0f, 0.0f, 1.0f }
                                                                         : math::Vector3<Float32>{ 1.0f, 0.0f, 0.0f };
    const math::Vector3<Float32> tangent = helper.cross(normal);
    return tangent / tangent.length();
}

}   // namespace

TEST(VertexPackingTest, TangentFrameRoundTripsWithinBoundAndKeepsSign)
{
    Float64 maxNormalError = 0.0;
    Float64 maxTangentError = 0.0;
    for (UInt32 i = 0u; i < kSampleCount; ++i)
    {
        const math::Vector3<Float32> normal = fibonacciSpherePoint(i, kSampleCount);
        const math::Vector3<Float32> tangent = orthogonalTangent(normal);
        const Float32 sign = (i & 1u) != 0u ? -1.0f : 1.0f;

        const VertexTangentFrame frame = packTangentFrame(normal, tangent, sign);
        ASSERT_EQ(unpackBitangentSign(frame), sign) << "sample " << i;

        const Float64 normalError = angleDegrees(unpackNormal(frame), normal);
        const Float64 tangentError = angleDegrees(unpackTangent(frame), tangent);
        maxNormalError = normalError > maxNormalError ? normalError : maxNormalError;
        maxTangentError = tangentError > maxTangentError ? tangentError : maxTangentError;
    }

    EXPECT_LT(maxNormalError, kMaxNormalErrorDegrees);
    EXPECT_LT(maxTangentError, kMaxTangentErrorDegrees);
}

TEST(VertexPackingTest, SignBitOnlyTouchesTangentXLowBit)
{
    const math::Vector3<Float32> normal{ 0.0f, 0.0f, 1.0f };
    const math::Vector3<Float32> tangent{ 1.0f, 0.0f, 0.0f };

    const VertexTangentFrame positive = packTangentFrame(normal, tangent, 1.0f);
    const VertexTangentFrame negative = packTangentFrame(normal, tangent, -1.0f);

    EXPECT_EQ(positive.normal, negative.normal);
    EXPECT_EQ(positive.tangent.y, negative.tangent.y);
    EXPECT_EQ(positive.tangent.x & ~kBitangentSignBit, negative.tangent.x & ~kBitangentSignBit);
    EXPECT_EQ(positive.tangent.x & kBitangentSignBit, 0);
    EXPECT_EQ(negative.tangent.x & kBitangentSignBit, kBitangentSignBit);
}

TEST(VertexPackingTest, UVRoundTripsWithinHalfStepOnTiledRange)
{
    // Tiled UVs far outside [0, 1], where Float16 would already be coarse.
    const math::Vector2<Float32> minUV{ -3.0f, 4.0f };
    const math::Vector2<Float32> maxUV{ 29.0f, 12.0f };
    const UVScaleBias scaleBias = computeUVScaleBias(minUV, maxUV);
    EXPECT_FLOAT_EQ(scaleBias.scaleU, 32.0f);
    EXPECT_FLOAT_EQ(scaleBias.scaleV, 8.0f);
    EXPECT_FLOAT_EQ(scaleBias.biasU, -3.0f);
    EXPECT_FLOAT_EQ(scaleBias.biasV, 4.0f);

    // Half a quantization step, plus Float32 rounding at magnitude ~30.
    const Float32 toleranceU = 32.0f / 65535.0f * 0.5f + 1.0e-5f;
    const Float32 toleranceV = 8.0f / 65535.0f * 0.5f + 1.0e-5f;
    for (UInt32 i = 0u; i <= 1000u; ++i)
    {
        const Float32 t = static_cast<Float32>(i) / 1000.0f;
        const math::Vector2<Float32> uv{ minUV.x + t * 32.0f, maxUV.y - t * 8.0f };
        const math::Vector2<Float32> decoded = unpackUV(packUV(uv, scaleBias), scaleBias);
        EXPECT_NEAR(decoded.x, uv.x, toleranceU);
        EXPECT_NEAR(decoded.y, uv.y, toleranceV);
    }

    // The box corners are exact.
    // clang-format off
    EXPECT_EQ(packUV(minUV, scaleBias), (VertexUV{ 0u, 0u }));
    EXPECT_EQ(packUV(maxUV, scaleBias), (VertexUV{ 65535u, 65535u }));
    // clang-format on
}

TEST(VertexPackingTest, DegenerateUVRangeDecodesToBias)
{
    const math::Vector2<Float32> constant{ 0.25f, 0.75f };
    const UVScaleBias scaleBias = computeUVScaleBias(constant, constant);
    EXPECT_FLOAT_EQ(scaleBias.scaleU, 1.0f);
    EXPECT_FLOAT_EQ(scaleBias.scaleV, 1.0f);

    const VertexUV packed = packUV(constant, scaleBias);
    // clang-format off
    EXPECT_EQ(packed, (VertexUV{ 0u, 0u }));
    // clang-format on

    const math::Vector2<Float32> decoded = unpackUV(packed, scaleBias);
    EXPECT_FLOAT_EQ(decoded.x, 0.25f);
    EXPECT_FLOAT_EQ(decoded.y, 0.75f);
}

TEST(VertexPackingTest, ColorQuantizesAndClampsToUNorm8)
{
    static_assert(packColor(math::Vector4<Float32>{ 0.0f, 1.0f, 0.5f, 2.0f }) == VertexColor{ 0u, 255u, 128u, 255u });
    // clang-format off
    EXPECT_EQ(packColor(math::Vector4<Float32>{ -1.0f, 0.2f, 1.0f, 0.0f }), (VertexColor{ 0u, 51u, 255u, 0u }));
    // clang-format on
}

TEST(VertexPackingTest, SkinWeightsNormalizeToExactlyOne)
{
    const VertexSkin skin = packVertexSkin(
        math::Vector4<Float32>{ 3.0f, 7.4f, 70000.0f, -2.0f }, math::Vector4<Float32>{ 1.0f, 1.0f, 1.0f, -5.0f }
    );

    EXPECT_EQ(skin.joints[0], 3u);
    EXPECT_EQ(skin.joints[1], 7u);
    EXPECT_EQ(skin.joints[2], 65535u);
    EXPECT_EQ(skin.joints[3], 0u);
    EXPECT_EQ(static_cast<UInt32>(skin.weights[0]) + skin.weights[1] + skin.weights[2] + skin.weights[3], 65535u);
    EXPECT_EQ(skin.weights[3], 0u);
    EXPECT_NEAR(static_cast<Float32>(skin.weights[1]), 65535.0f / 3.0f, 1.0f);
}

TEST(VertexPackingTest, SkinWithoutPositiveWeightBindsToFirstJoint)
{
    const VertexSkin skin = packVertexSkin(
        math::Vector4<Float32>{ 2.0f, 1.0f, 0.0f, 0.0f }, math::Vector4<Float32>{ 0.0f, -1.0f, 0.0f, 0.0f }
    );

    EXPECT_EQ(skin.joints[0], 2u);
    EXPECT_EQ(skin.weights[0], 65535u);
    EXPECT_EQ(skin.weights[1], 0u);
}

}   // namespace gp::rendercore::tests
