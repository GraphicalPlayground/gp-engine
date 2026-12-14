// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/GpuMatrixPacking.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include "scene/PackedTransform.hpp"
#include <gtest/gtest.h>

// CPU half of the upload-convention contract. The GPU half (same points through a `-Zpc` compute shader) lives in
// `renderer/tests/scene/GpuMatrixPacking.tests.cpp`, which needs a live RHI.

namespace gp::rendercore::tests
{

namespace
{

/// @brief A matrix whose 16 entries are all distinct (`(r, c) -> r * 4 + c + 1`), so any transpose is visible.
constexpr math::Matrix4x4F kDistinct4x4{ 1.0f, 2.0f,  3.0f,  4.0f,  5.0f,  6.0f,  7.0f,  8.0f,
                                         9.0f, 10.0f, 11.0f, 12.0f, 13.0f, 14.0f, 15.0f, 16.0f };

/// @brief An affine transform whose 12 entries are all distinct.
constexpr math::Matrix3x4F kDistinct3x4{ 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f };

}   // namespace

TEST(GpuMatrixPackingTest, ToGpuColumnMajorStoresElementRowColumnAtColumnTimesFourPlusRow)
{
    Float32 columnMajor[16]{};
    toGpuColumnMajor(kDistinct4x4, columnMajor);

    for (UInt32 row = 0u; row < 4u; ++row)
    {
        for (UInt32 column = 0u; column < 4u; ++column)
        {
            EXPECT_EQ(columnMajor[column * 4u + row], kDistinct4x4(row, column)) << "(" << row << ", " << column << ")";
        }
    }
}

TEST(GpuMatrixPackingTest, ToGpuColumnMajorReproducesMatrixTimesVectorWhenReadAsColumns)
{
    // Restates HLSL `mul(M, v)` on a `-Zpc` matrix: component `r` is `sum_c data[c * 4 + r] * v[c]`.
    const math::Matrix4x4F matrix =
        math::Matrix4x4F::perspectiveReverseZLH(1.1f, 16.0f / 9.0f, 0.1f, 100.0f) *
        math::Matrix4x4F::lookAtLH(
            math::Vector3F{ 3.0f, 2.0f, -6.0f }, math::Vector3F{ 0.5f, 0.0f, 1.0f }, math::Vector3F{ 0.0f, 1.0f, 0.0f }
        );
    Float32 columnMajor[16]{};
    toGpuColumnMajor(matrix, columnMajor);

    const Float32 v[4] = { 1.0f, -2.0f, 5.0f, 1.0f };
    const math::Vector4<Float32> expected = matrix.transformVector(math::Vector4<Float32>{ v[0], v[1], v[2], v[3] });
    const Float32 expectedComponents[4] = { expected.x, expected.y, expected.z, expected.w };
    for (UInt32 row = 0u; row < 4u; ++row)
    {
        Float32 shaderComponent = 0.0f;
        for (UInt32 column = 0u; column < 4u; ++column)
        {
            shaderComponent += columnMajor[column * 4u + row] * v[column];
        }
        EXPECT_NEAR(shaderComponent, expectedComponents[row], 1.0e-5f) << "component " << row;
    }
}

TEST(GpuMatrixPackingTest, ToGpuColumnMajorArrayPacksEachMatrixInOrder)
{
    const math::Matrix4x4F matrices[2] = { kDistinct4x4, kDistinct4x4.transposed() };
    Float32 columnMajor[2][16]{};
    toGpuColumnMajor(matrices, columnMajor);

    for (UInt32 index = 0u; index < 2u; ++index)
    {
        Float32 expected[16]{};
        toGpuColumnMajor(matrices[index], expected);
        for (UInt32 i = 0u; i < 16u; ++i)
        {
            EXPECT_EQ(columnMajor[index][i], expected[i]) << "matrix " << index << ", float " << i;
        }
    }
}

TEST(GpuMatrixPackingTest, ToPackedTransformCopiesTheThreeRowsUnchanged)
{
    const PackedTransform3x4 packed = toPackedTransform(kDistinct3x4);

    for (UInt32 row = 0u; row < 3u; ++row)
    {
        for (UInt32 column = 0u; column < 4u; ++column)
        {
            EXPECT_EQ(packed.rows[row][column], kDistinct3x4(row, column)) << "(" << row << ", " << column << ")";
        }
    }
}

TEST(GpuMatrixPackingTest, ToPackedTransformRowDotsMatchMatrixTransformPoint)
{
    // Restates HLSL `transformPoint(PackedTransform3x4, p)`: component `r` is `dot(rows[r], float4(p, 1))`.
    const math::Matrix3x4F transform{ 0.0f, -2.0f, 0.0f, 4.0f, 1.5f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.5f, 7.0f };
    const math::Vector3F point{ 1.0f, 2.0f, 3.0f };
    const PackedTransform3x4 packed = toPackedTransform(transform);

    const math::Vector3F expected = transform.transformPoint(point);
    const Float32 expectedComponents[3] = { expected.x, expected.y, expected.z };
    for (UInt32 row = 0u; row < 3u; ++row)
    {
        const Float32 shaderComponent = packed.rows[row][0] * point.x + packed.rows[row][1] * point.y +
                                        packed.rows[row][2] * point.z + packed.rows[row][3];
        EXPECT_FLOAT_EQ(shaderComponent, expectedComponents[row]) << "component " << row;
    }
}

TEST(GpuMatrixPackingTest, ToPackedTransformOfIdentityIsTheDefaultPackedTransform)
{
    const PackedTransform3x4 packed = toPackedTransform(math::Matrix3x4F::identity());
    const PackedTransform3x4 defaultPacked{};

    for (UInt32 row = 0u; row < 3u; ++row)
    {
        for (UInt32 column = 0u; column < 4u; ++column)
        {
            EXPECT_EQ(packed.rows[row][column], defaultPacked.rows[row][column]);
        }
    }
}

}   // namespace gp::rendercore::tests
