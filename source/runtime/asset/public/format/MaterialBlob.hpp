// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Asset.hpp"
#include "AssetTypes.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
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

    // Layered BSDF closures (P8.2), appended so an 88-byte chunk still reads (closures off).
    Float32 clearcoatFactor{ 0.0f };                   //<! `KHR_materials_clearcoat` coverage; 0 disables.
    Float32 clearcoatRoughnessFactor{ 0.0f };          //<! Clear coat perceptual roughness.
    Float32 sheenColorFactor[3]{ 0.0f, 0.0f, 0.0f };   //<! `KHR_materials_sheen` linear color; black disables.
    Float32 sheenRoughnessFactor{ 0.0f };              //<! Sheen perceptual roughness.
    Float32 anisotropyStrength{ 0.0f };                //<! `KHR_materials_anisotropy` strength in `[-1, 1]`.
    Float32 anisotropyRotation{ 0.0f };                //<! Anisotropy direction from the tangent, radians.
    Float32 iridescenceFactor{ 0.0f };                 //<! `KHR_materials_iridescence` thin-film coverage.
    Float32 iridescenceIor{ 1.3f };                    //<! Thin-film index of refraction.
    Float32 iridescenceThickness{ 400.0f };            //<! Thin-film thickness in nanometers.
    Float32 closureReserved{ 0.0f };                   //<! Padding to 136 bytes; always 0.
};

/// @brief Size of the `Material` chunk before the closure block: still accepted, with every closure off.
inline constexpr UInt64 kMaterialBlobDataBaseSize = 88u;

static_assert(sizeof(MaterialBlobData) == 136, "MaterialBlobData must be 136 bytes.");
static_assert(offsetof(MaterialBlobData, alphaMode) == 80, "Small fields must follow the factors.");
static_assert(offsetof(MaterialBlobData, clearcoatFactor) == kMaterialBlobDataBaseSize, "Closures follow the base.");
static_assert(std::is_trivially_copyable_v<MaterialBlobData>);

/// @brief Validates and copies the `Material` chunk payload.
/// @param[in] bytes Uncompressed chunk bytes.
/// @param[out] outMaterial Receives the material when valid.
/// @return False if the size (neither the base nor the full chunk) or the alpha mode is wrong.
[[nodiscard]] GP_ASSET_API bool
    readMaterialChunk(const gp::ConstVectorView<UInt8> bytes, MaterialBlobData& outMaterial) noexcept;

/// @section Compiled materials (P8.1)
/// A material blob may carry a `MaterialShader` chunk next to its `Material` chunk: the generated HLSL, its permutation
/// key and the named parameter layout with this material's values. Parameter values never reach the HLSL, so every
/// material built from one graph shape carries byte-equal HLSL: the renderer compiles each `shaderHash` once (the
/// parent) and each material only fills its own parameter block (the instance). The `Material` chunk stays the
/// fixed-function twin the renderer shades with while the shader compiles.

/// @brief What a compiled-material parameter holds.
enum class MaterialParameterKind : UInt8
{
    Scalar = 0,   //<! One float, stored in `.x` of its vector slot.
    Vector = 1,   //<! Four floats in one vector slot.
    Texture = 2   //<! A texture, bound through the bindless table.
};

/// @brief Texture a texture parameter reads while it is unset or not resident yet.
enum class MaterialTextureFallback : UInt8
{
    White = 0,       //<! Opaque white: neutral for color, mask and occlusion.
    FlatNormal = 1   //<! `(0.5, 0.5, 1)`: a tangent-space normal map with no detail.
};

/// @brief One named parameter of a `MaterialShader` chunk (32 bytes).
struct MaterialParameterBlobRecord
{
public:
    UInt32 nameOffset{ 0u };                                                     //<! Into the chunk's name bytes.
    UInt8 nameLength{ 0u };                                                      //<! Name bytes (not terminated).
    MaterialParameterKind kind{ MaterialParameterKind::Scalar };                 //<! Scalar, vector or texture.
    UInt8 slot{ 0u };                                                            //<! Vector slot or texture index.
    MaterialTextureFallback textureFallback{ MaterialTextureFallback::White };   //<! Texture parameters only.
    Float32 value[4]{ 0.0f, 0.0f, 0.0f, 0.0f };   //<! This material's value; unused for textures.
    AssetId texture{ kInvalidAssetId };           //<! This material's texture; `kInvalidAssetId` reads the fallback.
};

static_assert(sizeof(MaterialParameterBlobRecord) == 32, "MaterialParameterBlobRecord must be 32 bytes.");
static_assert(std::is_trivially_copyable_v<MaterialParameterBlobRecord>);

/// @brief Header of the `MaterialShader` chunk (32 bytes), followed by `parameterCount` records, `nameByteCount`
///        name bytes and `hlslByteCount` HLSL bytes.
/// @details The key fields mirror `rendercore::MaterialPermutationKey`, kept raw so the asset module does not depend
///          on the renderer.
struct MaterialShaderBlobHeader
{
public:
    UInt64 shaderHash{ 0u };               //<! XXH64 of the HLSL bytes.
    UInt8 permutationFlags{ 0u };          //<! `rendercore::MaterialPermutationFlags`.
    UInt8 shadingModel{ 0u };              //<! `rendercore::MaterialShadingModel`.
    UInt8 customInterpolatorCount{ 0u };   //<! Vertex-to-pixel `float4`s.
    UInt8 parameterVectorCount{ 0u };      //<! Vector slots of the parameter block.
    UInt8 textureParameterCount{ 0u };     //<! Texture indices of the parameter block.
    UInt8 reserved0[3]{};                  //<! Always 0.
    UInt32 parameterCount{ 0u };           //<! Records that follow.
    UInt32 nameByteCount{ 0u };            //<! Name bytes after the records.
    UInt32 hlslByteCount{ 0u };            //<! HLSL bytes after the names.
    UInt32 reserved1{ 0u };                //<! Always 0.
};

static_assert(sizeof(MaterialShaderBlobHeader) == 32, "MaterialShaderBlobHeader must be 32 bytes.");
static_assert(std::is_trivially_copyable_v<MaterialShaderBlobHeader>);

/// @brief A validated `MaterialShader` chunk; views into the chunk bytes, which must outlive it.
struct MaterialShaderChunkView
{
public:
    MaterialShaderBlobHeader header{};                               //<! Copied header.
    gp::ConstVectorView<MaterialParameterBlobRecord> parameters{};   //<! Every name is in bounds.
    gp::StringView names{};                                          //<! Name bytes.
    gp::StringView hlsl{};                                           //<! Generated header.
};

/// @brief A record and its name, as the chunk writer takes them.
struct MaterialParameterBlobEntry
{
public:
    gp::StringView name{};                  //<! At most 255 bytes.
    MaterialParameterBlobRecord record{};   //<! `nameOffset` / `nameLength` are filled by the writer.
};

/// @brief Returns a record's name.
/// @param[in] names Name bytes of the chunk the record came from (validated by the reader).
/// @param[in] record Record.
/// @return The name.
[[nodiscard]] constexpr gp::StringView
    getMaterialParameterName(const gp::StringView names, const MaterialParameterBlobRecord& record) noexcept
{
    return gp::StringView(names.data() + record.nameOffset, record.nameLength);
}

/// @brief Validates a `MaterialShader` chunk: sizes, kinds, name ranges and slots against the counts.
/// @param[in] bytes Uncompressed chunk bytes (8-byte aligned).
/// @param[out] outView Receives the views when valid.
/// @return False on any malformed field; cooked files are untrusted.
[[nodiscard]] GP_ASSET_API bool
    readMaterialShaderChunk(const gp::ConstVectorView<UInt8> bytes, MaterialShaderChunkView& outView) noexcept;

/// @brief Serializes a `MaterialShader` chunk.
/// @param[in] header Key fields; the writer sets the three byte counts.
/// @param[in] parameters Records with their names.
/// @param[in] hlsl Generated header.
/// @param[out] outBytes Receives the chunk payload.
GP_ASSET_API void writeMaterialShaderChunk(
    const MaterialShaderBlobHeader& header,
    const gp::ConstVectorView<MaterialParameterBlobEntry> parameters,
    const gp::StringView hlsl,
    gp::Vector<UInt8>& outBytes
) noexcept;

}   // namespace gp::asset
