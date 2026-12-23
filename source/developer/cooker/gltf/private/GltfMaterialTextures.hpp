// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "format/MaterialBlob.hpp"
#include "ImageDescription.hpp"
#include "maths/vector/Vector2.hpp"
#include "maths/vector/Vector4.hpp"

GP_THIRD_PARTY_INCLUDES_START
#include <fastgltf/types.hpp>
GP_THIRD_PARTY_INCLUDES_END

namespace gp::cooker
{

/// @brief Where a texture slot reads its UVs: the mesh UV set and its `KHR_texture_transform`.
struct GltfUvMapping
{
public:
    UInt32 texCoord{ 0u };                        //<! `TEXCOORD_<n>` set.
    Float32 rotation{ 0.0f };                     //<! Radians, counter-clockwise.
    math::Vector2<Float32> offset{ 0.0f };        //<! Added last.
    math::Vector2<Float32> scale{ 1.0f, 1.0f };   //<! Applied first.

public:
    /// @brief Compares two mappings.
    /// @param[in] other Mapping to compare with.
    /// @return True when both read the same UVs.
    [[nodiscard]] bool operator==(const GltfUvMapping& other) const noexcept;

    /// @brief Applies scale, rotation, then offset.
    /// @param[in] uv Mesh UV.
    /// @return Texture UV.
    [[nodiscard]] math::Vector2<Float32> apply(const math::Vector2<Float32>& uv) const noexcept;
};

/// @brief Reads the mapping of one texture reference.
/// @param[in] info glTF texture reference.
/// @return Its mapping; `KHR_texture_transform` may override the UV set.
[[nodiscard]] GltfUvMapping getUvMapping(const fastgltf::TextureInfo& info) noexcept;

/// @brief Returns the mapping baked into the UVs of every mesh section drawn with a material.
/// @details The renderer has one UV per vertex, so the first used slot decides: base color, normal, metallic-roughness,
///          emissive, then occlusion.
/// @param[in] material glTF material.
/// @return The mapping; identity without textures.
[[nodiscard]] GltfUvMapping getMaterialUvMapping(const fastgltf::Material& material) noexcept;

/// @brief Mean of an 8-bit image in linear light.
/// @param[in] image Image; its color space decides whether RGB is decoded.
/// @return Mean RGBA, or 1 for an image that is not 8-bit.
[[nodiscard]] math::Vector4<Float32> computeMeanTexel(const ImageDescription& image) noexcept;

/// @brief Shares of a material's surface with values real surfaces do not have.
struct MaterialPlausibility
{
public:
    Float32 tooDarkShare{ 0.0f };        //<! Non-metal with every base color channel below `kMinPlausibleAlbedo`.
    Float32 tooBrightShare{ 0.0f };      //<! Every base color channel above `kMaxPlausibleAlbedo`.
    Float32 partialMetalShare{ 0.0f };   //<! Metalness between 0.1 and 0.9: neither metal nor non-metal.
};

inline constexpr Float32 kMinPlausibleAlbedo = 0.02f;   //<! Linear; charcoal reflects about 0.03.
inline constexpr Float32 kMaxPlausibleAlbedo = 0.9f;    //<! Linear; fresh snow reflects about 0.9.
inline constexpr Float32 kImplausibleShare = 0.25f;     //<! Share of the surface above which the cooker warns.

/// @brief Measures the base color and metalness of a material, textures times factors.
/// @param[in] material Cooked material record (factors, alpha mode).
/// @param[in] baseColor Base color image, or an invalid one for a factor-only material.
/// @param[in] roughnessMetallic Metallic-roughness image (metalness in B), or an invalid one.
/// @return The shares; texels cut away by the alpha mask are left out.
[[nodiscard]] MaterialPlausibility measureMaterialPlausibility(
    const asset::MaterialBlobData& material,
    const ImageDescription& baseColor,
    const ImageDescription& roughnessMetallic
) noexcept;

}   // namespace gp::cooker
