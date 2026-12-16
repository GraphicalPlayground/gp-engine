// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "culling/SpatialHashLayouts.hpp"
#include "../support/GoldenBytes.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

TEST(LayoutsSpatialHashTest, CellBlockGoldenBytes)
{
    SpatialHashCellBlockGpu block{};
    block.blockCoord[0] = -3;
    block.blockCoord[1] = 12;
    block.blockCoord[2] = 45;
    block.level = 4;
    block.coarseCellMaskLow = 0x12345678u;
    block.coarseCellMaskHigh = 0x9ABCDEF0u;
    block.firstCellOffset = 512u;
    block.chunkCount = 7u;

    GoldenBytes()
        .u32(static_cast<UInt32>(-3))
        .u32(12u)
        .u32(45u)
        .u32(4u)
        .u32(0x12345678u)
        .u32(0x9ABCDEF0u)
        .u32(512u)
        .u32(7u)
        .expectMatches(block);
}

TEST(LayoutsSpatialHashTest, CellHeaderGoldenBytes)
{
    SpatialHashCellHeaderGpu header{};
    header.firstChunkIndex = 10u;
    header.staticChunkCount = 2u;
    header.dynamicChunkCount = 1u;
    header.totalItemCount = 135u;

    GoldenBytes().u32(10u).u32(2u).u32(1u).u32(135u).expectMatches(header);
}

TEST(LayoutsSpatialHashTest, ItemChunkGoldenBytes)
{
    SpatialHashItemChunkGpu chunk{};
    chunk.instanceOffset = 64u;
    chunk.instanceCount = 42u;
    chunk.cellIndex = 1024u;
    chunk.flags = kSpatialHashChunkFlagDynamic;

    GoldenBytes().u32(64u).u32(42u).u32(1024u).u32(kSpatialHashChunkFlagDynamic).expectMatches(chunk);
}

TEST(LayoutsSpatialHashTest, CullingVolumeGoldenBytes)
{
    SpatialHashCullingVolumeGpu volume{};
    for (gp::UInt32 p = 0u; p < 6u; ++p)
    {
        volume.frustumPlanes[p][0] = static_cast<gp::Float32>(p);
        volume.frustumPlanes[p][1] = 1.0f;
        volume.frustumPlanes[p][2] = 0.0f;
        volume.frustumPlanes[p][3] = -2.0f;
    }
    volume.boundingSphere[0] = 3.0f;
    volume.boundingSphere[1] = 4.0f;
    volume.boundingSphere[2] = 5.0f;
    volume.boundingSphere[3] = 25.0f;
    volume.viewGroupId = 2u;
    volume.viewIndex = 5u;
    volume.flags = kSpatialHashVolumeFlagSphereOnly;
    volume.reserved = 0u;

    GoldenBytes expected{};
    for (gp::UInt32 p = 0u; p < 6u; ++p)
    {
        expected.f32(static_cast<gp::Float32>(p)).f32(1.0f).f32(0.0f).f32(-2.0f);
    }
    expected.f32(3.0f)
        .f32(4.0f)
        .f32(5.0f)
        .f32(25.0f)
        .u32(2u)
        .u32(5u)
        .u32(kSpatialHashVolumeFlagSphereOnly)
        .u32(0u)
        .expectMatches(volume);
}

}   // namespace gp::rendercore::tests
