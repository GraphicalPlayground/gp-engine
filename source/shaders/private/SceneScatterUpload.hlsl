// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Scene scatter upload (ADR-0064): one thread per dirty instance copies its upload record into the instance's slot
// of every GPU Scene buffer. Only changed instances travel over the bus; the buffers persist across frames.

#include "GpuScene.hlsli"

/// One dirty instance (`GpuSceneUploadRecord` in `scene/GpuScene.hpp`, 256 B).
struct SceneUploadRecord
{
    uint4 header;                       // x: destination instance index.
    float4 bounds;
    PackedTransform3x4 worldFromLocal;
    PackedTransform3x4 prevWorldFromLocal;
    SceneInstanceData instanceData;
    SceneMaterial material;
};

uint4 uScatterParams;   // x: record count.

[[vk::binding(1)]] StructuredBuffer<SceneUploadRecord> gUploadRecords;
[[vk::binding(2)]] RWStructuredBuffer<float4> gInstanceBounds;
[[vk::binding(3)]] RWStructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(4)]] RWStructuredBuffer<PackedTransform3x4> gPrevWorldFromLocal;
[[vk::binding(5)]] RWStructuredBuffer<SceneInstanceData> gInstanceData;
[[vk::binding(6)]] RWStructuredBuffer<SceneMaterial> gSceneMaterials;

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
    gPrevWorldFromLocal[instance] = record.prevWorldFromLocal;
    gInstanceData[instance] = record.instanceData;
    gSceneMaterials[instance] = record.material;
}
