// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#ifndef GP_SHADING_BIN_COMMON_HLSLI
#define GP_SHADING_BIN_COMMON_HLSLI

static const uint kMaxShadingBins = 1024u;
static const uint kShadingBinShadeGroupSize = 64u;
static const uint kShadingBinBuildTileSize = 8u;
static const uint kShadingBinSky = 0u;
static const uint kShadingBinMaxDispatchGroupsX = 65535u;

/// Per-bin pixel range emitted by `ShadingBinBuild.hlsl:reserveCS`. Mirrors `gp::renderer::ShadingBinMeta`.
struct ShadingBinMeta
{
    uint pixelOffset;
    uint pixelCount;
};

uint packShadingBinPixel(uint2 pixel)
{
    return (pixel.y << 16u) | (pixel.x & 0xFFFFu);
}

uint2 unpackShadingBinPixel(uint packedPixel)
{
    return uint2(packedPixel & 0xFFFFu, packedPixel >> 16u);
}

uint getShadingBinLinearPixelIndex(uint3 groupId, uint groupThreadIndex)
{
    const uint groupIndex = groupId.y * kShadingBinMaxDispatchGroupsX + groupId.x;
    return groupIndex * kShadingBinShadeGroupSize + groupThreadIndex;
}

#endif   // GP_SHADING_BIN_COMMON_HLSLI
