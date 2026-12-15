// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "geometry/MeshSdfLayout.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

TEST(MeshSdfLayoutTest, EncodeDecodeRoundTripAndClamp)
{
    constexpr Float32 kBand = 2.0f;

    EXPECT_EQ(encodeMeshSdfDistance(-kBand, kBand), 0u);
    EXPECT_EQ(encodeMeshSdfDistance(-10.0f, kBand), 0u);
    EXPECT_EQ(encodeMeshSdfDistance(kBand, kBand), 255u);
    EXPECT_EQ(encodeMeshSdfDistance(10.0f, kBand), 255u);

    const UInt8 zeroCode = encodeMeshSdfDistance(0.0f, kBand);
    EXPECT_NEAR(decodeMeshSdfDistance(zeroCode, kBand), 0.0f, kBand / 127.0f);

    const UInt8 midCode = encodeMeshSdfDistance(0.75f, kBand);
    EXPECT_NEAR(decodeMeshSdfDistance(midCode, kBand), 0.75f, kBand / 127.0f);
}

TEST(MeshSdfLayoutTest, ChunkValidatorAcceptsValidAndRejectsCorrupt)
{
    MeshSdfHeader header{};
    header.localBoundsMin[0] = -1.0f;
    header.localBoundsMin[1] = -1.0f;
    header.localBoundsMin[2] = -1.0f;
    header.localBoundsMax[0] = 1.0f;
    header.localBoundsMax[1] = 1.0f;
    header.localBoundsMax[2] = 1.0f;
    header.narrowBandHalfWidth = 0.5f;
    header.mipCount = 1u;
    header.totalIndirectionCount = 1u;
    header.totalBrickCount = 1u;

    MeshSdfMipHeader mip{};
    mip.brickCount[0] = 1u;
    mip.brickCount[1] = 1u;
    mip.brickCount[2] = 1u;
    mip.firstIndirectionOffset = 0u;
    mip.firstBrickIndex = 0u;
    mip.residentBrickCount = 1u;
    mip.voxelSize = 0.25f;

    const UInt32 indirection[1] = { 0u };

    gp::Vector<UInt8> chunk{};
    chunk.resize(sizeof(MeshSdfHeader) + sizeof(MeshSdfMipHeader) + sizeof(UInt32) + kMeshSdfBrickVoxelCount, 128u);
    gp::memory::copyMemory(chunk.data(), &header, sizeof(header));
    gp::memory::copyMemory(chunk.data() + sizeof(header), &mip, sizeof(mip));
    gp::memory::copyMemory(chunk.data() + sizeof(header) + sizeof(mip), indirection, sizeof(indirection));

    EXPECT_TRUE(isValidMeshSdfChunk(gp::ConstVectorView<UInt8>(chunk.data(), chunk.size())));

    // Truncated chunk must fail.
    EXPECT_FALSE(isValidMeshSdfChunk(gp::ConstVectorView<UInt8>(chunk.data(), chunk.size() - 1u)));

    // Out-of-range brick index in indirection table must fail.
    const UInt32 badIndex = 99u;
    gp::memory::copyMemory(chunk.data() + sizeof(header) + sizeof(mip), &badIndex, sizeof(badIndex));
    EXPECT_FALSE(isValidMeshSdfChunk(gp::ConstVectorView<UInt8>(chunk.data(), chunk.size())));
}

}   // namespace gp::rendercore::tests
