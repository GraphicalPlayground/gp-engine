// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Per-draw scene data shared by every geometry pass. One `DrawData` record per draw lives in `gDrawData` (mirrors
// `SceneDrawData` in `DeferredRendererInternal.hpp` byte-for-byte, std430). A multi-draw indirect batch has no
// per-draw root constants, so each draw finds its record through `BaseInstance`, which `InstanceCull` sets to the
// draw index. Material textures are slots in the global bindless heap (descriptor set 5).

#pragma once

struct DrawData
{
    column_major float4x4 model;
    column_major float4x4 prevModel;    // Equals `model` when the host has no previous transform.
    float4 baseColorFactor;
    float4 materialParams;              // x: metallic, y: roughness, z: alpha cutoff, w: normal scale.
    float4 emissiveOcclusion;           // xyz: linear emissive factor * strength, w: occlusion strength.
    uint4 textures;                     // Heap slots: x: base color, y: metallic-roughness, z: normal, w: occlusion.
    uint4 emissiveTexture;              // x: emissive heap slot, yzw: unused.
};

[[vk::binding(1)]] StructuredBuffer<DrawData> gDrawData;

// Sampled-image array of the bindless heap (`VulkanBindlessDescriptorManager::Binding::SampledImage`).
[[vk::binding(1, 5)]] Texture2D gBindlessTextures[];

/// Samples heap texture `slot`. The slot comes from a flat interpolant, so it differs between draws of one wave.
float4 sampleBindless(uint slot, SamplerState samplerState, float2 uv)
{
    return gBindlessTextures[NonUniformResourceIndex(slot)].Sample(samplerState, uv);
}

struct VSInput
{
    float3 inPosition : POSITION;
    float3 inNormal   : NORMAL;
    float2 inUV       : TEXCOORD0;
    float4 inTangent  : TANGENT;
    [[vk::builtin("BaseInstance")]] uint drawIndex : DRAW_INDEX;
};
