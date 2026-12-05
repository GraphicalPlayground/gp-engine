// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Asset.hpp"
#include "AssetTypes.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::asset
{

/// @brief How a material's alpha is used (glTF `alphaMode`).
enum class MaterialAlphaMode : UInt8
{
    Opaque = 0,   //<! Alpha ignored.
    Mask = 1,     //<! Alpha tested against `alphaCutoff`.
    Blend = 2     //<! Alpha blended.
};

/// @brief Material texture slots, in `MaterialBlobData::textures` order.
enum class MaterialTextureSlot : UInt8
{
    BaseColor = 0,                    //<! sRGB base color + alpha.
    OcclusionRoughnessMetallic = 1,   //<! Packed ORM mask (R occlusion, G roughness, B metallic).
    Normal = 2,                       //<! Tangent-space normal map.
    Emissive = 3,                     //<! sRGB emissive color.
    Count = 4
};

/// @brief Number of texture slots of a material.
inline constexpr UInt32 kMaterialTextureSlotCount = static_cast<UInt32>(MaterialTextureSlot::Count);

/// @brief Payload of the `Material` chunk of a `GPMT` blob: texture asset ids plus PBR factors.
/// @details The renderer-independent twin of `renderer::MaterialDesc`. Texture ids are also listed in the blob's
///          dependency table, so the streamer loads them before the material resolves.
struct MaterialBlobData
{
public:
    AssetId textures[kMaterialTextureSlotCount]{};          //<! `kInvalidAssetId` means "use the renderer fallback".
    Float32 baseColorFactor[4]{ 1.0f, 1.0f, 1.0f, 1.0f };   //<! Linear RGBA multiplier.
    Float32 emissiveFactor[3]{ 0.0f, 0.0f, 0.0f };          //<! Linear RGB multiplier.
    Float32 metallicFactor{ 1.0f };                         //<! Metallic multiplier.
    Float32 roughnessFactor{ 1.0f };                        //<! Roughness multiplier.
    Float32 normalScale{ 1.0f };                            //<! Normal XY scale.
    Float32 occlusionStrength{ 1.0f };                      //<! Occlusion blend strength.
    Float32 alphaCutoff{ 0.5f };                            //<! Threshold for `MaterialAlphaMode::Mask`.
    MaterialAlphaMode alphaMode{ MaterialAlphaMode::Opaque };   //<! Alpha usage.
    UInt8 isDoubleSided{ 0u };                                  //<! 1 disables back-face culling.
    UInt8 reserved[6]{};                                        //<! Padding to 88 bytes; always 0.
};

static_assert(sizeof(MaterialBlobData) == 88, "MaterialBlobData must be 88 bytes.");
static_assert(offsetof(MaterialBlobData, alphaMode) == 80, "Small fields must follow the factors.");
static_assert(std::is_trivially_copyable_v<MaterialBlobData>);

/// @brief Validates and copies the `Material` chunk payload.
/// @param[in] bytes Uncompressed chunk bytes.
/// @param[out] outMaterial Receives the material when valid.
/// @return False if the size or the alpha mode is wrong.
[[nodiscard]] GP_ASSET_API bool
    readMaterialChunk(const gp::ConstVectorView<UInt8> bytes, MaterialBlobData& outMaterial) noexcept;

}   // namespace gp::asset
