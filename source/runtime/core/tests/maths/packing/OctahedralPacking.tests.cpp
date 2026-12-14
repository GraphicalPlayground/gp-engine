// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/packing/OctahedralPacking.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Constants.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::math::tests
{

namespace
{

constexpr UInt32 kFibonacciSampleCount = 100000u;
constexpr Float32 kMaxAngularErrorDegrees = 0.01f;   // ADR-0066 bound for the TangentFrame stream.

/// @brief Returns the `index`-th point of an evenly distributed Fibonacci lattice on the unit sphere.
Vector3<Float32> fibonacciSpherePoint(const UInt32 index, const UInt32 count)
{
    const Float64 goldenAngle = Constants<Float64>::pi * (3.0 - gp::math::sqrt(5.0));
    const Float64 z = 1.0 - (2.0 * static_cast<Float64>(index) + 1.0) / static_cast<Float64>(count);
    const Float64 radius = gp::math::sqrt(1.0 - z * z);
    const Float64 phi = goldenAngle * static_cast<Float64>(index);
    return Vector3<Float32>{ static_cast<Float32>(radius * std::cos(phi)),
                             static_cast<Float32>(radius * std::sin(phi)),
                             static_cast<Float32>(z) };
}

/// @brief Returns the angle between two unit vectors, in degrees, computed in double precision.
Float64 angleDegrees(const Vector3<Float32>& lhs, const Vector3<Float32>& rhs)
{
    const Vector3<Float64> a{ lhs };
    const Vector3<Float64> b{ rhs };
    // atan2(|a x b|, a.b) stays accurate for tiny angles, where acos(dot) loses all precision.
    return std::atan2(a.cross(b).length(), a.dot(b)) * Constants<Float64>::radToDeg;
}

}   // namespace

TEST(OctahedralPackingTest, UpperHemisphereMapsToInnerDiamond)
{
    const Vector2<Float32> up = encodeOctahedral(Vector3<Float32>{ 0.0f, 0.0f, 1.0f });
    EXPECT_FLOAT_EQ(up.x, 0.0f);
    EXPECT_FLOAT_EQ(up.y, 0.0f);

    const Vector2<Float32> right = encodeOctahedral(Vector3<Float32>{ 1.0f, 0.0f, 0.0f });
    EXPECT_FLOAT_EQ(right.x, 1.0f);
    EXPECT_FLOAT_EQ(right.y, 0.0f);
}

TEST(OctahedralPackingTest, LowerHemisphereFoldsToCorners)
{
    // -Z maps to the four corners; with the sign-not-zero rule it lands exactly on (+1, +1).
    const Vector2<Float32> down = encodeOctahedral(Vector3<Float32>{ 0.0f, 0.0f, -1.0f });
    EXPECT_FLOAT_EQ(down.x, 1.0f);
    EXPECT_FLOAT_EQ(down.y, 1.0f);

    const Vector3<Float32> decoded = decodeOctahedral(down);
    EXPECT_NEAR(decoded.x, 0.0f, 1.0e-6f);
    EXPECT_NEAR(decoded.y, 0.0f, 1.0e-6f);
    EXPECT_NEAR(decoded.z, -1.0f, 1.0e-6f);
}

TEST(OctahedralPackingTest, AxesRoundTripExactly)
{
    const Vector3<Float32> axes[] = {
        {  1.0f,  0.0f,  0.0f },
        { -1.0f,  0.0f,  0.0f },
        {  0.0f,  1.0f,  0.0f },
        {  0.0f, -1.0f,  0.0f },
        {  0.0f,  0.0f,  1.0f },
        {  0.0f,  0.0f, -1.0f },
    };

    for (const Vector3<Float32>& axis: axes)
    {
        const Vector3<Float32> decoded = decodeOct16(encodeOct16(axis));
        EXPECT_NEAR(decoded.x, axis.x, 1.0e-6f);
        EXPECT_NEAR(decoded.y, axis.y, 1.0e-6f);
        EXPECT_NEAR(decoded.z, axis.z, 1.0e-6f);
    }
}

TEST(OctahedralPackingTest, FloatRoundTripIsLossless)
{
    Float64 maxError = 0.0;
    for (UInt32 index = 0; index < kFibonacciSampleCount; ++index)
    {
        const Vector3<Float32> direction = fibonacciSpherePoint(index, kFibonacciSampleCount);
        const Float64 error = angleDegrees(direction, decodeOctahedral(encodeOctahedral(direction)));
        maxError = error > maxError ? error : maxError;
    }

    EXPECT_LT(maxError, 1.0e-4);
}

TEST(OctahedralPackingTest, Oct16RoundTripErrorBoundOnFibonacciSphere)
{
    Float64 maxError = 0.0;
    for (UInt32 index = 0; index < kFibonacciSampleCount; ++index)
    {
        const Vector3<Float32> direction = fibonacciSpherePoint(index, kFibonacciSampleCount);
        const Vector3<Float32> decoded = decodeOct16(encodeOct16(direction));

        EXPECT_NEAR(decoded.length(), 1.0f, 1.0e-5f);
        const Float64 error = angleDegrees(direction, decoded);
        maxError = error > maxError ? error : maxError;
    }

    EXPECT_LT(maxError, kMaxAngularErrorDegrees);
}

TEST(OctahedralPackingTest, EncodeIgnoresInputLength)
{
    EXPECT_EQ(encodeOct16(Vector3<Float32>{ 3.0f, -4.0f, 12.0f }), encodeOct16(Vector3<Float32>{ 0.3f, -0.4f, 1.2f }));
}

}   // namespace gp::math::tests
