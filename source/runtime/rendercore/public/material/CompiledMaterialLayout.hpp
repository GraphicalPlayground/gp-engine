// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "templates/Enums.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::rendercore
{

/// @brief Bytes of one parameter vector in a material parameter block (one `float4`).
inline constexpr UInt32 kMaterialParameterVectorBytes = 16u;

/// @brief Most `float4` parameter vectors one compiled material can address.
inline constexpr UInt32 kMaxMaterialParameterVectors = 64u;

/// @brief Most texture parameters one compiled material can address.
inline constexpr UInt32 kMaxMaterialTextureParameters = 16u;

/// @brief Most custom vertex-to-pixel interpolators (`float4` each) one compiled material can declare.
inline constexpr UInt32 kMaxMaterialCustomInterpolators = 4u;

/// @brief `float4` slots of the global material parameter collection (MPC).
/// @details The collection is the first block of `gMaterialParameters` (byte offset 0): values every material reads,
///          set once per frame by gameplay (wind, wetness, time of day) instead of per instance.
inline constexpr UInt32 kMaterialCollectionVectorCount = 16u;

/// @brief Lighting model a compiled material's pixel outputs feed.
enum class MaterialShadingModel : UInt8
{
    DefaultLit = 0,   //<! Metallic-roughness BRDF.
    Unlit = 1         //<! Emissive only; no lighting.
};

/// @brief Pipeline-visible properties of a compiled material: each bit selects a different shader or pipeline.
enum class MaterialPermutationFlags : UInt8
{
    None = 0u,
    Masked = 1u << 0u,                //<! Opacity mask is tested; needs a masked raster bin.
    WorldPositionOffset = 1u << 1u,   //<! Vertex positions move; needs a WPO raster bin and previous-frame WPO.
    TwoSided = 1u << 2u,              //<! Back faces are not culled.
    Layered = 1u << 3u                //<! More than one closure (P8.2); always clear in P8.1.
};

/// @brief Identity of a compiled material shader: two materials with equal keys share one shader.
/// @details `paramLayoutHash` hashes the generated HLSL, so it also changes when the parameter layout does. A material
///          instance only changes the values in its parameter block, never the key: parameter tweaks do not recompile.
struct MaterialPermutationKey
{
    UInt64 shaderHash{ 0u };                                                 ///< XXH64 of the generated HLSL bytes.
    MaterialPermutationFlags flags{ MaterialPermutationFlags::None };        ///< Pipeline-visible properties.
    MaterialShadingModel shadingModel{ MaterialShadingModel::DefaultLit };   ///< Lighting model.
    UInt8 customInterpolatorCount{ 0u };   ///< Custom interpolators the vertex stage writes.
    UInt8 parameterVectorCount{ 0u };      ///< `float4` vectors of the parameter block.
    UInt8 textureParameterCount{ 0u };     ///< Bindless texture indices of the parameter block.
    UInt8 reserved[3]{};                   ///< Always 0.

    /// @brief Compares every field.
    /// @param[in] other Key to compare with.
    /// @return True when both keys select the same shader.
    [[nodiscard]] constexpr bool operator==(const MaterialPermutationKey& other) const noexcept = default;
};

static_assert(sizeof(MaterialPermutationKey) == 16u, "MaterialPermutationKey must be 16 bytes.");
static_assert(offsetof(MaterialPermutationKey, flags) == 8u);
static_assert(std::is_trivially_copyable_v<MaterialPermutationKey>);

/// @brief Byte size of one material parameter block: `vectorCount` `float4`s, then the texture indices as `uint4`s.
/// @param[in] vectorCount Parameter vectors of the material.
/// @param[in] textureCount Texture parameters of the material.
/// @return Size in bytes, a multiple of `kMaterialParameterVectorBytes`.
[[nodiscard]] constexpr UInt32
    getMaterialParameterBlockBytes(const UInt32 vectorCount, const UInt32 textureCount) noexcept
{
    return (vectorCount + (textureCount + 3u) / 4u) * kMaterialParameterVectorBytes;
}

/// @brief Byte offset of texture parameter `textureIndex` inside a parameter block.
/// @param[in] vectorCount Parameter vectors of the material (the textures follow them).
/// @param[in] textureIndex Texture parameter index.
/// @return Offset in bytes from the start of the block.
[[nodiscard]] constexpr UInt32
    getMaterialTextureParameterOffset(const UInt32 vectorCount, const UInt32 textureIndex) noexcept
{
    return vectorCount * kMaterialParameterVectorBytes + textureIndex * 4u;
}

static_assert(getMaterialParameterBlockBytes(0u, 0u) == 0u);
static_assert(getMaterialParameterBlockBytes(2u, 1u) == 48u);
static_assert(getMaterialParameterBlockBytes(2u, 5u) == 64u);
static_assert(getMaterialTextureParameterOffset(2u, 3u) == 44u);

}   // namespace gp::rendercore

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rendercore::MaterialPermutationFlags);
