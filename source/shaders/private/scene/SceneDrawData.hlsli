// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Scene and vertex-stream bindings shared by every scene geometry pass (shadow cascades, depth pre-pass, G-buffer,
// velocity). Each draw reads its instance through `BaseInstance` (`GpuScene.hlsli`), passes only `materialIndex` to the
// pixel stage, and pixel stages read `gMaterialTable[materialIndex]` plus the global bindless texture heap (set 5).
//
// Geometry is pulled, not fed by an input assembler: the vertex stage reads the `GeometryPool`'s split `rendercore`
// streams (`gVertexPositions`, `gVertexTangentFrames`, `gVertexUV0`) at the instance's offset in each stream plus the
// mesh-local `SV_VertexID` (draws use a base vertex of 0). Position-only passes therefore fetch 12 bytes per vertex (16
// with the UV an alpha mask needs).

#pragma once

#include "/Engine/Shaders/private/scene/GpuScene.hlsli"

// Global AoS GPU material table (pixel stage binding 1, resource index 0).
[[vk::binding(1)]] StructuredBuffer<GpuMaterial> gMaterialTable;

// Split vertex streams of every draw (bindings 3-5: binding 2 is the pixel stages' material sampler). A stage only
// keeps the streams it reads, in binding order, which is the order the host binds them in (`setSceneGeometryParameters`).
[[vk::binding(3)]] ByteAddressBuffer gVertexPositions;
[[vk::binding(4)]] ByteAddressBuffer gVertexTangentFrames;
[[vk::binding(5)]] ByteAddressBuffer gVertexUV0;

// Instance transform and payload (bindings 6-7). A stage keeps the ones it reads, after the streams: only `Velocity`
// reads the payload, for last frame's transform (`setSceneGeometryParameters`).
[[vk::binding(6)]] StructuredBuffer<PackedTransform3x4> gWorldFromLocal;
[[vk::binding(7)]] StructuredBuffer<float4> gInstancePayload;

// Stream offsets, UV scale/bias, and material index of each instance (binding 8, last in every vertex stage).
[[vk::binding(8)]] StructuredBuffer<SceneInstanceData> gInstanceData;

// Sampled-image array of the bindless heap (`VulkanBindlessDescriptorManager::Binding::SampledImage`).
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];

/// Samples heap texture `slot`. The slot comes from `gMaterialTable[materialIndex]`, so it differs across draws.
float4 sampleBindless(uint slot, SamplerState samplerState, float2 uv)
{
    return gBindlessTextures[NonUniformResourceIndex(slot)].Sample(samplerState, uv);
}

struct VSInput
{
    uint vertexId : SV_VertexID;                                    // Mesh-local index value (base vertex 0).
    [[vk::builtin("BaseInstance")]] uint drawIndex : DRAW_INDEX;
};
