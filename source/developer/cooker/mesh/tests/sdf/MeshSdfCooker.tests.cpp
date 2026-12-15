// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "sdf/MeshSdfCooker.hpp"
#include "AssetBlobWriter.hpp"
#include "AssetEnums.hpp"
#include "geometry/MeshSdfLayout.hpp"
#include "maths/base/Arithmetic.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::cooker::tests
{

namespace
{

using Vec3 = math::Vector3<Float32>;

/// @brief Builds a closed outward-facing unit cube `[-1, 1]^3`.
void buildUnitCube(gp::Vector<Vec3>& outPositions, gp::Vector<UInt32>& outIndices) noexcept
{
    const Vec3 corners[8] = {
        { -1.0f, -1.0f, -1.0f },
        {  1.0f, -1.0f, -1.0f },
        {  1.0f,  1.0f, -1.0f },
        { -1.0f,  1.0f, -1.0f },
        { -1.0f, -1.0f,  1.0f },
        {  1.0f, -1.0f,  1.0f },
        {  1.0f,  1.0f,  1.0f },
        { -1.0f,  1.0f,  1.0f },
    };
    // Outward-facing CCW winding (right-hand rule: (b-a)x(c-a) points outward).
    const UInt32 tris[36] = {
        0u, 3u, 2u, 0u, 2u, 1u,   // -Z
        4u, 5u, 6u, 4u, 6u, 7u,   // +Z
        0u, 1u, 5u, 0u, 5u, 4u,   // -Y
        2u, 3u, 7u, 2u, 7u, 6u,   // +Y
        1u, 2u, 6u, 1u, 6u, 5u,   // +X
        0u, 4u, 7u, 0u, 7u, 3u,   // -X
    };

    outPositions.clear();
    outPositions.append(corners, 8u);
    outIndices.clear();
    outIndices.append(tris, 36u);
}

/// @brief Samples a baked `MeshSdfData` at mip 0 nearest voxel for CPU contract verification.
[[nodiscard]] Float32 sampleBakedSdfNearest(const MeshSdfData& sdf, const Vec3& localPos) noexcept
{
    const rendercore::MeshSdfMipHeader& mip0 = sdf.mips[0];
    const UInt32 dimX = mip0.brickCount[0] * rendercore::kMeshSdfBrickDim;
    const UInt32 dimY = mip0.brickCount[1] * rendercore::kMeshSdfBrickDim;
    const UInt32 dimZ = mip0.brickCount[2] * rendercore::kMeshSdfBrickDim;

    const Int32 vx = gp::math::clamp(
        static_cast<Int32>(std::floor((localPos.x - sdf.header.localBoundsMin[0]) / mip0.voxelSize)),
        0,
        static_cast<Int32>(dimX - 1u)
    );
    const Int32 vy = gp::math::clamp(
        static_cast<Int32>(std::floor((localPos.y - sdf.header.localBoundsMin[1]) / mip0.voxelSize)),
        0,
        static_cast<Int32>(dimY - 1u)
    );
    const Int32 vz = gp::math::clamp(
        static_cast<Int32>(std::floor((localPos.z - sdf.header.localBoundsMin[2]) / mip0.voxelSize)),
        0,
        static_cast<Int32>(dimZ - 1u)
    );

    const UInt32 bx = static_cast<UInt32>(vx) / rendercore::kMeshSdfBrickDim;
    const UInt32 by = static_cast<UInt32>(vy) / rendercore::kMeshSdfBrickDim;
    const UInt32 bz = static_cast<UInt32>(vz) / rendercore::kMeshSdfBrickDim;
    const UInt32 lx = static_cast<UInt32>(vx) % rendercore::kMeshSdfBrickDim;
    const UInt32 ly = static_cast<UInt32>(vy) % rendercore::kMeshSdfBrickDim;
    const UInt32 lz = static_cast<UInt32>(vz) % rendercore::kMeshSdfBrickDim;

    const UInt32 cellIdx = mip0.firstIndirectionOffset + (bz * mip0.brickCount[1] + by) * mip0.brickCount[0] + bx;
    const UInt32 brickIdx = sdf.indirection[cellIdx];
    if (brickIdx == rendercore::kMeshSdfInvalidBrick)
    {
        return sdf.header.narrowBandHalfWidth;
    }
    if (brickIdx == rendercore::kMeshSdfSolidInsideBrick)
    {
        return -sdf.header.narrowBandHalfWidth;
    }

    const USize voxelOffset = static_cast<USize>(brickIdx) * rendercore::kMeshSdfBrickVoxelCount +
                              (lz * rendercore::kMeshSdfBrickDim + ly) * rendercore::kMeshSdfBrickDim + lx;
    return rendercore::decodeMeshSdfDistance(sdf.bricks[voxelOffset], sdf.header.narrowBandHalfWidth);
}

}   // namespace

TEST(MeshSdfCookerTest, BakesUnitCubeWithExactSignNarrowBandAndMipChain)
{
    gp::Vector<Vec3> positions{};
    gp::Vector<UInt32> indices{};
    buildUnitCube(positions, indices);

    MeshSdfCookSettings settings{};
    settings.maxResolution = 16u;
    settings.narrowBandVoxels = 4.0f;
    settings.maxMipCount = 2u;

    MeshSdfData sdf{};
    ASSERT_TRUE(buildMeshSdf(
        gp::ConstVectorView<Vec3>(positions.data(), positions.size()),
        gp::ConstVectorView<UInt32>(indices.data(), indices.size()),
        settings,
        sdf
    ));

    EXPECT_EQ(sdf.header.mipCount, 2u);
    EXPECT_EQ(sdf.mips[0].brickCount[0], 2u);
    EXPECT_EQ(sdf.mips[0].brickCount[1], 2u);
    EXPECT_EQ(sdf.mips[0].brickCount[2], 2u);
    EXPECT_EQ(sdf.mips[1].brickCount[0], 1u);
    EXPECT_EQ(sdf.mips[1].brickCount[1], 1u);
    EXPECT_EQ(sdf.mips[1].brickCount[2], 1u);
    EXPECT_GT(sdf.header.totalBrickCount, 0u);

    // Center of unit cube is strictly inside (negative distance ~ -1.0 clamped to narrow band).
    const Float32 centerDist = sampleBakedSdfNearest(sdf, Vec3{ 0.0f, 0.0f, 0.0f });
    EXPECT_LT(centerDist, -0.5f);

    // Surface point on +X face (1, 0, 0) is near 0 within one voxel.
    const Float32 surfaceDist = sampleBakedSdfNearest(sdf, Vec3{ 1.0f, 0.0f, 0.0f });
    EXPECT_NEAR(surfaceDist, 0.0f, sdf.mips[0].voxelSize);

    // Exterior corner beyond the cube is strictly positive.
    const Float32 outsideDist = sampleBakedSdfNearest(sdf, Vec3{ 1.25f, 1.25f, 1.25f });
    EXPECT_GT(outsideDist, 0.2f);

    // Chunk serialization must pass the runtime trust-boundary validator.
    gp::Vector<UInt8> chunkBytes{};
    ASSERT_TRUE(serializeMeshSdfChunk(sdf, chunkBytes));
    EXPECT_TRUE(rendercore::isValidMeshSdfChunk(gp::ConstVectorView<UInt8>(chunkBytes.data(), chunkBytes.size())));

    AssetBlobWriter writer(asset::AssetType::Mesh, asset::AssetId{ 1u }, 0ULL, 1u);
    EXPECT_TRUE(writeMeshSdfChunk(sdf, writer));
}

TEST(MeshSdfCookerTest, RejectsEmptyOrMalformedGeometry)
{
    MeshSdfData sdf{};
    MeshSdfCookSettings settings{};

    EXPECT_FALSE(buildMeshSdf(gp::ConstVectorView<Vec3>{}, gp::ConstVectorView<UInt32>{}, settings, sdf));

    const Vec3 verts[3] = {
        { 0.0f, 0.0f, 0.0f },
        { 1.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f }
    };
    const UInt32 badIndices[2] = { 0u, 1u };
    EXPECT_FALSE(
        buildMeshSdf(gp::ConstVectorView<Vec3>(verts, 3u), gp::ConstVectorView<UInt32>(badIndices, 2u), settings, sdf)
    );
}

}   // namespace gp::cooker::tests
