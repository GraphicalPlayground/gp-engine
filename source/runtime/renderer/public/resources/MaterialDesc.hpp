// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "resources/RenderResourceHandles.hpp"

namespace gp::renderer
{

/// @brief Metallic-roughness PBR material (glTF 2.0 core model): renderer texture handles plus scalar factors.
/// @details The renderer packs it into one 64-byte GPU material table entry (ADR-0064). An invalid texture handle
///          selects the matching fallback: white for color/occlusion/metallic-roughness, flat for the normal map.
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

    /// @brief True to render both faces.
    bool isDoubleSided{ false };
};

}   // namespace gp::renderer
