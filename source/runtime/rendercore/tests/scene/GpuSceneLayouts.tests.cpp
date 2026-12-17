// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/GpuSceneLayouts.hpp"
#include "../support/GoldenBytes.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

namespace
{

/// @brief Every payload flag set.
constexpr UInt32 kAllPayloadFlags = static_cast<UInt32>(InstancePayloadFlags::HasPrevTransform) |
                                    static_cast<UInt32>(InstancePayloadFlags::HasLocalBounds) |
                                    static_cast<UInt32>(InstancePayloadFlags::HasSkinningOffset) |
                                    static_cast<UInt32>(InstancePayloadFlags::HasCustomData) |
                                    static_cast<UInt32>(InstancePayloadFlags::HasHierarchyOffset);

/// @brief Builds a header with a slice at `offset` described by `flags`.
constexpr InstancePayloadHeader makeHeader(const UInt32 offset, const UInt32 flags) noexcept
{
    InstancePayloadHeader header{};
    header.payloadOffset = offset;
    header.payloadFlags = flags;
    header.lastUpdateFrame = 7u;
    return header;
}

}   // namespace

static_assert(computeInstancePayloadSize(0u) == 0u);
static_assert(computeInstancePayloadSize(static_cast<UInt32>(InstancePayloadFlags::HasPrevTransform)) == 3u);
static_assert(computeInstancePayloadSize(kAllPayloadFlags) == 8u);
static_assert(InstancePayloadHeader{}.payloadOffset == kInvalidInstancePayloadOffset, "Default header has no slice.");

TEST(LayoutsGpuSceneTest, PayloadHeaderGoldenBytes)
{
    InstancePayloadHeader header{};
    header.payloadOffset = 96u;
    header.payloadFlags = static_cast<UInt32>(InstancePayloadFlags::HasPrevTransform);
    header.lastUpdateFrame = 1234u;
    header.reserved = 0u;

    GoldenBytes().u32(96u).u32(1u).u32(1234u).u32(0u).expectMatches(header);
}

TEST(LayoutsGpuSceneTest, PayloadOffsetsAdvanceInCanonicalFlagOrder)
{
    const InstancePayloadOffsets all = getInstancePayloadOffsets(makeHeader(100u, kAllPayloadFlags));
    EXPECT_EQ(all.prevTransform, 100u);
    EXPECT_EQ(all.localBounds, 103u);      // After the 3-float4 previous transform.
    EXPECT_EQ(all.skinningOffset, 105u);   // After the 2-float4 local bounds.
    EXPECT_EQ(all.customData, 106u);
    EXPECT_EQ(all.hierarchyOffset, 107u);

    // A missing lower block shifts every higher one down: the slice only holds the blocks it carries.
    const UInt32 boundsAndCustom = static_cast<UInt32>(InstancePayloadFlags::HasLocalBounds) |
                                   static_cast<UInt32>(InstancePayloadFlags::HasCustomData);
    const InstancePayloadOffsets sparse = getInstancePayloadOffsets(makeHeader(8u, boundsAndCustom));
    EXPECT_EQ(sparse.prevTransform, kInvalidInstancePayloadOffset);
    EXPECT_EQ(sparse.localBounds, 8u);
    EXPECT_EQ(sparse.skinningOffset, kInvalidInstancePayloadOffset);
    EXPECT_EQ(sparse.customData, 10u);
    EXPECT_EQ(sparse.hierarchyOffset, kInvalidInstancePayloadOffset);
}

TEST(LayoutsGpuSceneTest, HeaderWithoutSliceResolvesNoBlock)
{
    const InstancePayloadOffsets offsets =
        getInstancePayloadOffsets(makeHeader(kInvalidInstancePayloadOffset, kAllPayloadFlags));
    EXPECT_EQ(offsets.prevTransform, kInvalidInstancePayloadOffset);
    EXPECT_EQ(offsets.localBounds, kInvalidInstancePayloadOffset);
    EXPECT_EQ(offsets.hierarchyOffset, kInvalidInstancePayloadOffset);
}

TEST(LayoutsGpuSceneTest, UploadHeaderClampingDropsSlicesPastCapacity)
{
    constexpr UInt32 kCapacity = 16u;
    const UInt32 prev = static_cast<UInt32>(InstancePayloadFlags::HasPrevTransform);

    // Ends exactly at the capacity: kept as is.
    const InstancePayloadHeader fits = applyUploadHeaderClamping(makeHeader(13u, prev), kCapacity);
    EXPECT_EQ(fits.payloadOffset, 13u);
    EXPECT_EQ(fits.payloadFlags, prev);

    // One float4 past the end, wholly past it, overflow-prone, invalid offset, and no flags: all lose their slice.
    const InstancePayloadHeader cases[] = { makeHeader(14u, prev),
                                            makeHeader(64u, prev),
                                            makeHeader(0xFFFFFFF0u, prev),
                                            makeHeader(kInvalidInstancePayloadOffset, prev),
                                            makeHeader(0u, 0u) };
    for (const InstancePayloadHeader& header: cases)
    {
        const InstancePayloadHeader clamped = applyUploadHeaderClamping(header, kCapacity);
        EXPECT_EQ(clamped.payloadOffset, kInvalidInstancePayloadOffset);
        EXPECT_EQ(clamped.payloadFlags, 0u);
        EXPECT_EQ(clamped.lastUpdateFrame, 7u);
    }
}

}   // namespace gp::rendercore::tests
