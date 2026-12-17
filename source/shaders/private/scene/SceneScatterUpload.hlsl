// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Scene scatter upload (ADR-0064): one thread per dirty instance copies its upload record into the instance's slot
// of every GPU Scene buffer, then its variable-size payload slice into the instance payload buffer. Only changed
// instances travel over the bus; the buffers persist across frames.

#include "/Engine/Shaders/private/scene/GpuScene.hlsli"

/// One dirty instance (`GpuSceneUploadRecord` in `scene/GpuScene.hpp`, 160 B).
struct SceneUploadRecord
{
    uint4 header;                       // x: destination instance index, y: first payload upload float4, z: count.
    float4 bounds;
    PackedTransform3x4 worldFromLocal;
    SceneInstanceData instanceData;
};

uint4 uScatterParams;   // x: record count, y: instance payload capacity in float4s.

[[vk::binding(1)]] StructuredBuffer<SceneUploadRecord> gUploadRecords;
[[vk::binding(2)]] StructuredBuffer<float4> gPayloadUpload;
[[vk::binding(3)]] RWStructuredBuffer<float4> gInstanceBounds;
[[vk::binding(4)]] RWStructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(5)]] RWStructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(6)]] RWStructuredBuffer<float4> gInstancePayload;

[numthreads(64, 1, 1)]
void mainCS(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= uScatterParams.x)
    {
        return;
    }
    const SceneUploadRecord record = gUploadRecords[dtid.x];
    const uint instance = record.header.x;
    gInstanceBounds[instance] = record.bounds;
    gWorldFromLocal[instance] = record.worldFromLocal;
    gInstanceData[instance] = record.instanceData;

    // The CPU clamps every header (`applyUploadHeaderClamping`); the guard only keeps a bad record in bounds.
    const uint payloadOffset = record.instanceData.payloadHeader.x;
    const uint payloadSize = record.header.z;
    if (payloadSize == 0u || payloadOffset == GP_INVALID_INSTANCE_PAYLOAD_OFFSET ||
        payloadOffset + payloadSize > uScatterParams.y)
    {
        return;
    }
    for (uint i = 0u; i < payloadSize; ++i)
    {
        gInstancePayload[payloadOffset + i] = gPayloadUpload[record.header.y + i];
    }
}
