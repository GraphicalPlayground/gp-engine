// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Texture.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief Texels per axis of each energy LUT layer (u: `N.V`, v: perceptual roughness).
/// @note Mirrors `GP_ENERGY_LUT_SIZE` in `/Engine/RenderCore/material/EnergyConservation.hlsli`.
inline constexpr UInt32 kEnergyLutSize = 32u;

/// @brief The energy LUT's array layers, one lobe family each.
/// @note Mirrors `GP_ENERGY_LUT_LAYER_*` in `/Engine/RenderCore/material/EnergyConservation.hlsli`.
enum class EnergyLutLayer : UInt32
{
    Specular = 0u,   ///< Split-sum GGX terms (A, B).
    Glass = 1u,      ///< Rough dielectric reflection + transmission albedo, entering and exiting.
    Diffuse = 2u,    ///< Diffuse coupling (`1 - E_d(N.V)`, `1 - E_d` average).
    Sheen = 3u,      ///< Sheen directional albedo.
    Count = 4u       ///< Number of layers.
};

/// @brief Number of energy LUT layers.
inline constexpr UInt32 kEnergyLutLayerCount = static_cast<UInt32>(EnergyLutLayer::Count);

/// @brief Owns the layered BSDF's multi-scatter energy tables: a persistent `32 x 32 x 4` R16G16F texture array.
/// @details The tables depend on nothing but the BSDF formulas, so `BuildEnergyLut.hlsl` fills them once, the first
///          frame the renderer shades (`addEnergyLutPass`), and every later frame only reads them. The texture lives
///          outside the render graph and is imported each frame, so it keeps its contents across frames.
/// @note Not thread-safe: the render thread owns it.
class GP_RENDERER_API EnergyConservationLut final
{
public:
    /// @brief Creates the texture if it does not exist yet.
    /// @return True when the texture exists.
    [[nodiscard]] bool ensureAllocated() noexcept;

    /// @brief Releases the texture; the next `addEnergyLutPass` allocates and builds it again.
    void release() noexcept;

    /// @brief Returns the texture, or null before `ensureAllocated`.
    /// @return Non-owning pointer to the LUT texture.
    [[nodiscard]] rhi::resource::Texture* getTexture() const noexcept;

    /// @brief Checks whether a build pass has been recorded for the current texture.
    /// @return True once the tables are (or are being) filled.
    [[nodiscard]] bool isBuilt() const noexcept;

    /// @brief Records that a build pass filling the current texture was added to a graph.
    void markBuilt() noexcept;

private:
    rhi::resource::TextureRef m_texture{};   ///< The LUT; `SRVCompute` between frames.
    bool m_isBuilt{ false };                 ///< Whether a build pass was recorded for `m_texture`.
};

/// @brief Imports the energy LUT into the graph and, the first time, adds the pass that builds it.
/// @param[in,out] builder The frame's graph builder.
/// @param[in,out] lut The persistent tables; allocated and marked built on first use.
/// @param[in] buildShader `BuildEnergyLut.hlsl` `mainCS`.
/// @return The LUT in this graph (`Texture2DArray<float2>` SRV), or an invalid handle when allocation failed.
[[nodiscard]] GP_RENDERER_API gp::rdg::RDGTextureHandle addEnergyLutPass(
    gp::rdg::RDGBuilder& builder, EnergyConservationLut& lut, const gp::rdg::RDGComputeShader& buildShader
) noexcept;

}   // namespace gp::renderer
