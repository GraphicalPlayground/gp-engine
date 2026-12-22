// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// GPU Scene records (ADR-0064, RND-702): one element per instance in each persistent buffer, SoA so every pass binds
// only what it reads, plus a global AoS GPU material table indexed by `SceneInstanceData::materialIndex`.
// Instance `i` is draw `i`; a geometry pass finds it through `BaseInstance`, which `InstanceCull` sets to the draw
// index. Mirrors `scene/GpuScene.hpp` and `resources/MaterialDesc.hpp` byte for byte (std430).
//
//   | Buffer                | Element              | Readers                           |
//   | :-------------------- | :------------------- | :-------------------------------- |
//   | `gInstanceBounds`     | `float4` sphere      | `InstanceCull`                    |
//   | `gWorldFromLocal`     | `PackedTransform3x4` | every scene vertex stage          |
//   | `gInstanceData`       | `SceneInstanceData`  | `InstanceCull`, vertex stages     |
//   | `gInstancePayload`    | `float4` slices      | `Velocity`, VisBuffer shading     |
//   | `gMaterialTable`      | `GpuMaterial`        | pixel stages, compute / RT passes |

#pragma once

#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"
#include "/Engine/RenderCore/scene/GpuSceneLayouts.hlsli"

// GpuMaterial flag bits (mirror `gp::renderer::GpuMaterialFlags`).
#define GP_MATERIAL_FLAG_DOUBLE_SIDED     (1u << 0u)
#define GP_MATERIAL_FLAG_ALPHA_MASKED     (1u << 1u)
#define GP_MATERIAL_FLAG_HAS_EMISSIVE     (1u << 2u)
#define GP_MATERIAL_FLAG_HAS_TRANSMISSION (1u << 3u)
#define GP_MATERIAL_FLAG_HAS_CLEARCOAT    (1u << 4u)
#define GP_MATERIAL_FLAG_HAS_SHEEN        (1u << 5u)
#define GP_MATERIAL_FLAG_HAS_ANISOTROPY   (1u << 6u)
#define GP_MATERIAL_FLAG_HAS_THIN_FILM    (1u << 7u)
#define GP_MATERIAL_FLAG_HAS_DUAL_SPECULAR (1u << 8u)
#define GP_MATERIAL_FLAG_HAS_SUBSURFACE   (1u << 9u)
// Every closure beyond the plain metallic-roughness slab (`kGpuMaterialLayeredClosureFlags`): the multi-closure tier.
#define GP_MATERIAL_LAYERED_CLOSURE_FLAGS (0x3F0u)

/// Draw range, material table index, vertex streams, meshlet range, and payload header of an instance (80 bytes).
/// Indices are mesh-local; the vertex stages add each stream's own pool offset (`rendercore::MeshStreamTable`).
struct SceneInstanceData
{
    uint indexCount;
    uint firstIndex;        // First index in the pool's `Index32` buffer.
    uint flags;
    uint materialIndex;     // Zero-based index into `gMaterialTable` (`GpuMaterial`).
    uint4 vertexOffsets;    // x: `Position`, y: `TangentFrame`, z: `UV0` first element; w unused.
    float4 uv0ScaleBias;    // `UV0` decode: xy scale, zw bias (`rendercore::UVScaleBias`).
    uint4 meshletRange;     // x: first meshlet in pool, y: meshlet count, z: meshletVertexOffset, w: meshletTriangleOffset.
    uint4 payloadHeader;    // `InstancePayloadHeader`: x offset, y flags, z lastUpdateFrame (`GpuSceneLayouts.hlsli`).
};

/// One entry in the global GPU material table (AoS, 192 bytes = 3 cache lines).
/// Mirrors `gp::renderer::GpuMaterial` byte for byte (std430).
struct GpuMaterial
{
    float4 baseColorFactor;         // rgb: linear base color factor, a: alpha factor.
    float4 emissiveOcclusion;       // xyz: linear emissive factor * strength, w: occlusion strength.
    float4 materialParams;          // x: metallic, y: roughness, z: alpha cutoff, w: normal scale.
    float4 transmissionClearcoat;   // x: transmission, y: IOR, z: clearcoat, w: clearcoat roughness.
    uint4 textures0;                // Bindless SRVs: x: baseColor, y: metallicRoughness, z: normal, w: occlusion.
    uint4 textures1;                // Bindless SRVs: x: emissive, y: transmission, z: clearcoat, w: clearcoatRoughness.
    uint4 textures2AndFlags;        // x: clearcoatNormal SRV, y: GP_MATERIAL_FLAG_* bitmask, zw: reserved.
    uint4 reserved;                 // x: gMaterialParameters byte offset (compiled materials), y: MaterialShaderId (0 = none), zw: 0.
    float4 closureSheen;            // rgb: linear sheen color, w: sheen roughness.
    float4 closureSpecular;         // x: anisotropy, y: anisotropy rotation (rad), z: 2nd lobe roughness, w: 2nd lobe weight.
    float4 closureThinFilm;         // x: thin-film factor, y: thickness (nm), z: film IOR, w: 0.
    float4 closureSubsurface;       // rgb: mean free path (m), w: profile id.
};
