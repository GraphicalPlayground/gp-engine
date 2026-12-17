// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Scene instance payload: optional per-instance blocks (previous transform, local bounds, skinning offset, custom
// data, hierarchy offset) packed into one shared `StructuredBuffer<float4>`. Each instance's `payloadHeader`
// (`uint4`: x offset, y flags, z lastUpdateFrame, w reserved) names a slice whose blocks follow the flag order below,
// so a reader finds its block by summing the sizes of the lower set flags. Static instances carry no slice at all.
// Mirrors `rendercore/public/scene/GpuSceneLayouts.hpp`; change both together.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/scene/GpuSceneLayouts.hlsli"`.

#pragma once

#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"

// `InstancePayloadFlags` bits, in canonical slice order.
#define GP_INSTANCE_PAYLOAD_FLAG_PREV_TRANSFORM    (1u << 0u)   // 3 float4: last frame's `PackedTransform3x4`.
#define GP_INSTANCE_PAYLOAD_FLAG_LOCAL_BOUNDS      (1u << 1u)   // 2 float4: local center xyz, local extent xyz.
#define GP_INSTANCE_PAYLOAD_FLAG_SKINNING_OFFSET   (1u << 2u)   // 1 float4: x = skinning header offset (uint bits).
#define GP_INSTANCE_PAYLOAD_FLAG_CUSTOM_DATA       (1u << 3u)   // 1 float4: free user data.
#define GP_INSTANCE_PAYLOAD_FLAG_HIERARCHY_OFFSET  (1u << 4u)   // 1 float4: x = hierarchy offset (uint bits).

#define GP_INSTANCE_PAYLOAD_PREV_TRANSFORM_SIZE    3u
#define GP_INSTANCE_PAYLOAD_LOCAL_BOUNDS_SIZE      2u
#define GP_INSTANCE_PAYLOAD_SCALAR_BLOCK_SIZE      1u
#define GP_INVALID_INSTANCE_PAYLOAD_OFFSET         0xFFFFFFFFu

/// `InstancePayloadOffsets`: `float4` offset of each block, `GP_INVALID_INSTANCE_PAYLOAD_OFFSET` when absent.
struct InstancePayloadOffsets
{
    uint prevTransform;
    uint localBounds;
    uint skinningOffset;
    uint customData;
    uint hierarchyOffset;
};

/// Canonical flag-ordered offset advance (mirrors `getInstancePayloadOffsets` in `GpuSceneLayouts.hpp`).
InstancePayloadOffsets getInstancePayloadOffsets(uint4 payloadHeader)
{
    InstancePayloadOffsets offsets;
    offsets.prevTransform = GP_INVALID_INSTANCE_PAYLOAD_OFFSET;
    offsets.localBounds = GP_INVALID_INSTANCE_PAYLOAD_OFFSET;
    offsets.skinningOffset = GP_INVALID_INSTANCE_PAYLOAD_OFFSET;
    offsets.customData = GP_INVALID_INSTANCE_PAYLOAD_OFFSET;
    offsets.hierarchyOffset = GP_INVALID_INSTANCE_PAYLOAD_OFFSET;
    if (payloadHeader.x == GP_INVALID_INSTANCE_PAYLOAD_OFFSET)
    {
        return offsets;
    }
    uint cursor = payloadHeader.x;
    const uint flags = payloadHeader.y;
    if ((flags & GP_INSTANCE_PAYLOAD_FLAG_PREV_TRANSFORM) != 0u)
    {
        offsets.prevTransform = cursor;
        cursor += GP_INSTANCE_PAYLOAD_PREV_TRANSFORM_SIZE;
    }
    if ((flags & GP_INSTANCE_PAYLOAD_FLAG_LOCAL_BOUNDS) != 0u)
    {
        offsets.localBounds = cursor;
        cursor += GP_INSTANCE_PAYLOAD_LOCAL_BOUNDS_SIZE;
    }
    if ((flags & GP_INSTANCE_PAYLOAD_FLAG_SKINNING_OFFSET) != 0u)
    {
        offsets.skinningOffset = cursor;
        cursor += GP_INSTANCE_PAYLOAD_SCALAR_BLOCK_SIZE;
    }
    if ((flags & GP_INSTANCE_PAYLOAD_FLAG_CUSTOM_DATA) != 0u)
    {
        offsets.customData = cursor;
        cursor += GP_INSTANCE_PAYLOAD_SCALAR_BLOCK_SIZE;
    }
    if ((flags & GP_INSTANCE_PAYLOAD_FLAG_HIERARCHY_OFFSET) != 0u)
    {
        offsets.hierarchyOffset = cursor;
    }
    return offsets;
}

/// Returns last frame's transform, or `worldFromLocal` when the instance did not move this GPU Scene frame: a static
/// instance has no block, and a block written on an older frame is stale (zero object motion, no ghosting).
PackedTransform3x4 loadInstancePrevTransform(
    StructuredBuffer<float4> payload, uint4 payloadHeader, PackedTransform3x4 worldFromLocal, uint currentFrame)
{
    const uint offset = getInstancePayloadOffsets(payloadHeader).prevTransform;
    if (offset == GP_INVALID_INSTANCE_PAYLOAD_OFFSET || payloadHeader.z != currentFrame)
    {
        return worldFromLocal;
    }
    PackedTransform3x4 prev;
    prev.rows[0] = payload[offset + 0u];
    prev.rows[1] = payload[offset + 1u];
    prev.rows[2] = payload[offset + 2u];
    return prev;
}

/// Loads the per-instance local box; returns false (outputs untouched) when the instance uses its mesh bounds.
bool loadInstanceLocalBounds(
    StructuredBuffer<float4> payload, uint4 payloadHeader, inout float3 localCenter, inout float3 localExtent)
{
    const uint offset = getInstancePayloadOffsets(payloadHeader).localBounds;
    if (offset == GP_INVALID_INSTANCE_PAYLOAD_OFFSET)
    {
        return false;
    }
    localCenter = payload[offset + 0u].xyz;
    localExtent = payload[offset + 1u].xyz;
    return true;
}

/// Loads the skinning header offset, or `GP_INVALID_INSTANCE_PAYLOAD_OFFSET` for a rigid instance.
uint loadInstanceSkinningOffset(StructuredBuffer<float4> payload, uint4 payloadHeader)
{
    const uint offset = getInstancePayloadOffsets(payloadHeader).skinningOffset;
    return (offset == GP_INVALID_INSTANCE_PAYLOAD_OFFSET) ? GP_INVALID_INSTANCE_PAYLOAD_OFFSET
                                                           : asuint(payload[offset].x);
}

/// Returns last frame's local position of position-stream element `vertexIndex`: a skinned instance keeps its previous
/// pose `skinningOffset` elements past the current one (`SkinVertices.hlsl`); a rigid instance returns `position`.
float3 loadInstancePrevLocalPosition(
    StructuredBuffer<float4> payload, uint4 payloadHeader, ByteAddressBuffer positions, uint vertexIndex, float3 position)
{
    const uint skinningOffset = loadInstanceSkinningOffset(payload, payloadHeader);
    return (skinningOffset == GP_INVALID_INSTANCE_PAYLOAD_OFFSET) ? position
                                                                   : loadVertexPosition(positions, vertexIndex + skinningOffset);
}

/// Loads the instance's custom data, or zero when it has none.
float4 loadInstanceCustomData(StructuredBuffer<float4> payload, uint4 payloadHeader)
{
    const uint offset = getInstancePayloadOffsets(payloadHeader).customData;
    return (offset == GP_INVALID_INSTANCE_PAYLOAD_OFFSET) ? float4(0.0f, 0.0f, 0.0f, 0.0f) : payload[offset];
}
