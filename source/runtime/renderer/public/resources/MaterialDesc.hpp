// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "templates/Enums.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Id of a compiled material shader in `MaterialShaderManager`; `kInvalidMaterialShaderId` means the material
///        shades through the fixed-function uber path.
using MaterialShaderId = UInt32;

/// @brief The "no compiled shader" id.
inline constexpr MaterialShaderId kInvalidMaterialShaderId = 0u;

/// @brief Bitmask flags packed into `GpuMaterial::textures2AndFlags[1]`.
/// @note Must match `GP_MATERIAL_FLAG_*` constants in `GpuScene.hlsli`.
enum class GpuMaterialFlags : UInt32
{
    None = 0u,
    DoubleSided = 1u << 0u,       //<! Disable back-face culling.
    AlphaMasked = 1u << 1u,       //<! Discard fragments with alpha below `alphaCutoff`.
    HasEmissive = 1u << 2u,       //<! Non-zero emissive factor (emissive triangle candidate for path tracing).
    HasTransmission = 1u << 3u,   //<! Non-zero transmission factor (`KHR_materials_transmission`).
    HasClearcoat = 1u << 4u,      //<! Non-zero clearcoat layer (`KHR_materials_clearcoat`).
    HasSheen = 1u << 5u,          //<! Non-black sheen closure (`KHR_materials_sheen`).
    HasAnisotropy = 1u << 6u,     //<! Anisotropic primary specular lobe (`KHR_materials_anisotropy`).
    HasThinFilm = 1u << 7u,       //<! Thin-film interference over the base (`KHR_materials_iridescence`).
    HasDualSpecular = 1u << 8u,   //<! Second specular lobe mixed into the base.
    HasSubsurface = 1u << 9u      //<! Subsurface closure: mean free path + profile id.
};

/// @brief The flags of every closure beyond the plain metallic-roughness slab (`MaterialLayers.hlsli`).
/// @details A material with any of them shades in the multi-closure tier (`VisShadingModel::ExtendedPbr`,
///          `ShadingBinSpecClosureTier`); one without them takes the single-slab fast path.
inline constexpr UInt32 kGpuMaterialLayeredClosureFlags =
    (1u << 4u) | (1u << 5u) | (1u << 6u) | (1u << 7u) | (1u << 8u) | (1u << 9u);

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

    /// @brief Linear sheen color (`KHR_materials_sheen`); black disables the sheen closure.
    Float32 sheenColorFactor[3]{ 0.0f, 0.0f, 0.0f };

    /// @brief Sheen perceptual roughness in `[0, 1]`.
    Float32 sheenRoughnessFactor{ 0.0f };

    /// @brief Anisotropy strength in `[-1, 1]` (`KHR_materials_anisotropy`): stretches the primary lobe along the
    ///        rotated tangent; `0` is isotropic.
    Float32 anisotropyStrength{ 0.0f };

    /// @brief Rotation of the anisotropy direction from the mesh tangent toward the bitangent, in radians.
    Float32 anisotropyRotation{ 0.0f };

    /// @brief Perceptual roughness of the second specular lobe (dual specular).
    Float32 secondSpecularRoughness{ 0.0f };

    /// @brief Weight of the second specular lobe in `[0, 1]`; `0` disables dual specular.
    Float32 secondSpecularWeight{ 0.0f };

    /// @brief Thin-film coverage in `[0, 1]` (`KHR_materials_iridescence` `iridescenceFactor`); `0` disables it.
    Float32 thinFilmFactor{ 0.0f };

    /// @brief Thin-film thickness in nanometers.
    Float32 thinFilmThickness{ 400.0f };

    /// @brief Thin-film index of refraction.
    Float32 thinFilmIor{ 1.3f };

    /// @brief Subsurface mean free path per channel, in meters; all zero disables the subsurface closure.
    Float32 subsurfaceMeanFreePath[3]{ 0.0f, 0.0f, 0.0f };

    /// @brief Subsurface profile id (which diffusion profile a screen-space scattering pass applies).
    UInt32 subsurfaceProfileId{ 0u };

    /// @brief True to render both faces.
    bool isDoubleSided{ false };

    /// @brief Compiled material shader (the parent), or `kInvalidMaterialShaderId` for fixed-function shading.
    /// @details The fields above stay filled either way: the uber path shades with them until the shader is ready.
    MaterialShaderId compiledShader{ kInvalidMaterialShaderId };

    /// @brief This instance's parameter vectors: four floats per vector slot of the shader's layout.
    gp::Vector<Float32> compiledVectors{};

    /// @brief This instance's texture parameters, by texture index; an invalid handle reads the layout's fallback.
    gp::Vector<TextureHandle> compiledTextures{};
};

/// @brief One entry in the global GPU material table (AoS, 192 bytes = 3 cache lines).
/// @details Mirrors `GpuMaterial` in `GpuScene.hlsli` byte-for-byte (`std430`):
///          - **Cache line 0 (bytes 0–63):** scalar PBR & path-tracing parameters (`baseColorFactor`,
///            `emissiveOcclusion`, `materialParams`, `transmissionClearcoat`).
///          - **Cache line 1 (bytes 64–127):** bindless texture heap indices (`textures0`, `textures1`,
///            `textures2AndFlags`) and flags.
///          - **Cache line 2 (bytes 128–191):** layered BSDF closures (`closureSheen`, `closureSpecular`,
///            `closureThinFilm`, `closureSubsurface`). Only the multi-closure shading tier reads it, so single-slab
///            materials never pull the line into cache.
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
    UInt32 reserved[4]{};        //<! x: `gMaterialParameters` byte offset, y: `MaterialShaderId` (`0` = none), zw: 0.
    Float32 closureSheen[4]{};   //<! rgb: linear sheen color, w: sheen roughness.
    Float32 closureSpecular[4]{};   //<! x: anisotropy, y: anisotropy rotation (rad), z: 2nd lobe roughness, w: weight.
    Float32 closureThinFilm[4]{
        0.0f, 400.0f, 1.3f, 0.0f
    };   //<! x: thin-film factor, y: thickness (nm), z: film IOR, w: 0.
    Float32 closureSubsurface[4]{};   //<! rgb: mean free path (m), w: profile id (exact small integer as float).
};

static_assert(sizeof(GpuMaterial) == 192u, "GpuMaterial must be 192 bytes to match GpuScene.hlsli.");
static_assert(std::is_trivially_copyable_v<GpuMaterial>, "GpuMaterial must be trivially copyable for GPU upload.");

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::GpuMaterialFlags);
