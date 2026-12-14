// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "templates/Enums.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Bitmask flags packed into `GpuMaterial::textures2AndFlags[1]`.
/// @note Must match `GP_MATERIAL_FLAG_*` constants in `GpuScene.hlsli`.
enum class GpuMaterialFlags : UInt32
{
    None = 0u,
    DoubleSided = 1u << 0u,       //<! Disable back-face culling.
    AlphaMasked = 1u << 1u,       //<! Discard fragments with alpha below `alphaCutoff`.
    HasEmissive = 1u << 2u,       //<! Non-zero emissive factor (emissive triangle candidate for path tracing).
    HasTransmission = 1u << 3u,   //<! Non-zero transmission factor (`KHR_materials_transmission`).
    HasClearcoat = 1u << 4u       //<! Non-zero clearcoat layer (`KHR_materials_clearcoat`).
};

/// @brief Metallic-roughness PBR material with path-tracing extensions (glTF 2.0 core + KHR extensions).
/// @details Packed into one 128-byte AoS `GpuMaterial` entry in the global GPU material table (`RND-702`, ADR-0064).
///          An invalid or non-resident texture handle resolves through `BindlessTable` to its matching fallback:
///          `FallbackTexture::White` for color/occlusion/metallic-roughness/emissive/transmission/clearcoat, and
///          `FallbackTexture::FlatNormal` for tangent-space normal maps.
struct MaterialDesc
{
    /// @brief sRGB base color texture.
    TextureHandle baseColorTexture{};

    /// @brief Metallic (B) / roughness (G) texture.
    TextureHandle metallicRoughnessTexture{};

    /// @brief Tangent-space normal map.
    TextureHandle normalTexture{};

    /// @brief Baked ambient occlusion texture (R).
    TextureHandle occlusionTexture{};

    /// @brief sRGB emissive texture.
    TextureHandle emissiveTexture{};

    /// @brief Transmission weight texture (R channel, `KHR_materials_transmission`).
    TextureHandle transmissionTexture{};

    /// @brief Clearcoat intensity texture (R channel, `KHR_materials_clearcoat`).
    TextureHandle clearcoatTexture{};

    /// @brief Clearcoat roughness texture (G channel, `KHR_materials_clearcoat`).
    TextureHandle clearcoatRoughnessTexture{};

    /// @brief Clearcoat tangent-space normal map (`KHR_materials_clearcoat`).
    TextureHandle clearcoatNormalTexture{};

    /// @brief Linear RGBA multiplier of the base color texture.
    Float32 baseColorFactor[4]{ 1.0f, 1.0f, 1.0f, 1.0f };

    /// @brief Linear RGB emissive multiplier (already scaled by `KHR_materials_emissive_strength`).
    Float32 emissiveFactor[3]{ 0.0f, 0.0f, 0.0f };

    /// @brief Multiplier of the metallic channel.
    Float32 metallicFactor{ 1.0f };

    /// @brief Multiplier of the roughness channel.
    Float32 roughnessFactor{ 1.0f };

    /// @brief Tangent-space normal map X/Y scale.
    Float32 normalScale{ 1.0f };

    /// @brief Baked ambient occlusion strength in `[0, 1]`.
    Float32 occlusionStrength{ 1.0f };

    /// @brief Alpha below which texels are discarded (`0`: opaque).
    Float32 alphaCutoff{ 0.0f };

    /// @brief Dielectric transmission factor in `[0, 1]` (`0`: opaque).
    Float32 transmissionFactor{ 0.0f };

    /// @brief Index of refraction for dielectric specular & transmission (`1.5`: standard glass/plastic).
    Float32 ior{ 1.5f };

    /// @brief Clearcoat layer intensity in `[0, 1]` (`0`: disabled).
    Float32 clearcoatFactor{ 0.0f };

    /// @brief Clearcoat layer perceptual roughness in `[0, 1]`.
    Float32 clearcoatRoughnessFactor{ 0.0f };

    /// @brief True to render both faces.
    bool isDoubleSided{ false };
};

/// @brief One entry in the global GPU material table (AoS, 128 bytes = 2 cache lines).
/// @details Mirrors `GpuMaterial` in `GpuScene.hlsli` byte-for-byte (`std430`):
///          - **Cache line 0 (bytes 0–63):** scalar PBR & path-tracing parameters (`baseColorFactor`,
///            `emissiveOcclusion`, `materialParams`, `transmissionClearcoat`).
///          - **Cache line 1 (bytes 64–127):** bindless texture heap indices (`textures0`, `textures1`,
///            `textures2AndFlags`) and flags.
struct GpuMaterial
{
    Float32 baseColorFactor[4]{ 1.0f, 1.0f, 1.0f, 1.0f };     //<! rgba: linear base color + alpha factor.
    Float32 emissiveOcclusion[4]{ 0.0f, 0.0f, 0.0f, 1.0f };   //<! xyz: linear emissive factor, w: occlusion strength.
    Float32 materialParams[4]{
        1.0f, 1.0f, 0.0f, 1.0f
    };   //<! x: metallic, y: roughness, z: alphaCutoff, w: normalScale.
    Float32 transmissionClearcoat[4]{
        0.0f, 1.5f, 0.0f, 0.0f
    };   //<! x: transmission, y: IOR, z: clearcoat, w: clearcoatRoughness.
    UInt32 textures0[4]{};           //<! Bindless SRVs: baseColor, metallicRoughness, normal, occlusion.
    UInt32 textures1[4]{};           //<! Bindless SRVs: emissive, transmission, clearcoat, clearcoatRoughness.
    UInt32 textures2AndFlags[4]{};   //<! x: clearcoatNormal SRV, y: GpuMaterialFlags, zw: reserved.
    UInt32 reserved[4]{};            //<! Padding to 128 bytes (future path-tracing fields).
};

static_assert(sizeof(GpuMaterial) == 128u, "GpuMaterial must be 128 bytes to match GpuScene.hlsli.");
static_assert(std::is_trivially_copyable_v<GpuMaterial>, "GpuMaterial must be trivially copyable for GPU upload.");

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::GpuMaterialFlags);
