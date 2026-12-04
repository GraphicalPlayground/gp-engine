// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Scene records (ADR-0064): one element per instance in each persistent buffer, SoA so every pass binds only what
// it reads. Instance `i` is draw `i`; a geometry pass finds it through `BaseInstance`, which `InstanceCull` sets to the
// draw index. Mirrors `scene/GpuScene.hpp` byte for byte (std430); `SceneScatterUpload` writes them.
//
//   | Buffer                | Element              | Readers                         |
//   | :-------------------- | :------------------- | :------------------------------ |
//   | `gInstanceBounds`     | `float4` sphere      | `InstanceCull`                  |
//   | `gWorldFromLocal`     | `PackedTransform3x4` | every scene vertex stage        |
//   | `gPrevWorldFromLocal` | `PackedTransform3x4` | `Velocity`                      |
//   | `gInstanceData`       | `SceneInstanceData`  | `InstanceCull`, vertex stages   |
//   | `gSceneMaterials`     | `SceneMaterial`      | every scene vertex stage        |

#pragma once

#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"

/// Draw range and vertex streams of an instance (until the GPU mesh table: `RND-703`). Indices are mesh-local; the
/// vertex stages add each stream's own pool offset (`rendercore::MeshStreamTable::vertexOffsets`).
struct SceneInstanceData
{
    uint indexCount;
    uint firstIndex;        // First index in the pool's `Index32` buffer.
    uint flags;
    uint reserved;
    uint4 vertexOffsets;    // x: `Position`, y: `TangentFrame`, z: `UV0` first element; w unused.
};

/// Material of an instance (until the GPU material table: `RND-702`).
struct SceneMaterial
{
    float4 baseColorFactor;
    float4 materialParams;      // x: metallic, y: roughness, z: alpha cutoff, w: normal scale.
    float4 emissiveOcclusion;   // xyz: linear emissive factor * strength, w: occlusion strength.
    uint4 textures;             // Heap slots: x: base color, y: metallic-roughness, z: normal, w: occlusion.
    uint4 emissiveTexture;      // x: emissive heap slot, yzw: unused.
    float4 uv0ScaleBias;        // `UV0` decode: xy scale, zw bias (`rendercore::UVScaleBias`).
};
