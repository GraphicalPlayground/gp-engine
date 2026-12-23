// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "atmosphere/AtmosphereTypes.hpp"
#include "atmosphere/SkyCaptureSchedule.hpp"
#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerState.hpp"           // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Texture.hpp"               // IWYU pragma: keep

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief Texels per axis of one quadrant of the captured sky atlas (`256 x 256` in total).
inline constexpr UInt32 kSkyCaptureQuadrantSize = 128u;

/// @brief Output of `AtmosphereDistantSkyLight.hlsl`: the surroundings as a few colors (`w` unused).
struct DistantSkyLight
{
public:
    Float32 sky[4]{};           ///< Mean radiance of the upper hemisphere.
    Float32 weightedSky[4]{};   ///< The same weighted by the cosine: irradiance of level ground over pi.
    Float32 ground[4]{};        ///< Radiance of the ground below the camera.
};

static_assert(sizeof(DistantSkyLight) == 48u, "DistantSkyLight must match AtmosphereDistantSkyLight.hlsl.");

/// @brief Compute shaders of the atmosphere (`shaders/private/atmosphere/`).
struct AtmosphereShaders
{
public:
    gp::rdg::RDGComputeShader transmittance{};     ///< `AtmosphereTransmittance.hlsl`.
    gp::rdg::RDGComputeShader multiScattering{};   ///< `AtmosphereMultiScattering.hlsl`.
    gp::rdg::RDGComputeShader distantSkyLight{};   ///< `AtmosphereDistantSkyLight.hlsl`.
    gp::rdg::RDGComputeShader skyView{};           ///< `AtmosphereSkyView.hlsl`.
    gp::rdg::RDGComputeShader aerialBuild{};       ///< `AtmosphereAerialPerspective.hlsl` `buildCS`.
    gp::rdg::RDGComputeShader aerialApply{};       ///< `AtmosphereAerialPerspective.hlsl` `applyCS`.
    gp::rdg::RDGComputeShader skyCapture{};        ///< `AtmosphereSkyCapture.hlsl`.
};

/// @brief Inputs of `addAtmospherePasses`.
struct AtmosphereInputs
{
public:
    SkyCaptureInputs sky{};                                         ///< Sky to render.
    math::Matrix4x4F invViewProj{ math::Matrix4x4F::identity() };   ///< Clip to world, jittered like the scene.
    Float32 cameraPosition[3]{};                                    ///< World-space eye.
    Float32 preExposure{ 1.0f };                                    ///< Factor the lit scene color is stored with.
    rhi::pipeline::SamplerState* linearClampSampler{ nullptr };     ///< Sampler of every table.
    bool hasView{ false };                                          ///< False: only a black sky is declared.
};

/// @brief Tables of one frame, published on the blackboard for every pass that reads the sky.
/// @details The four tables are invalid while the procedural sky is on; `skyCapture` always exists.
struct AtmosphereFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(AtmosphereFrameData);

    rendercore::AtmosphereViewParams params{};       ///< Constants of `AtmosphereCommon.hlsli`.
    gp::rdg::RDGTextureHandle transmittance{};       ///< `256 x 64`.
    gp::rdg::RDGTextureHandle multiScattering{};     ///< `32 x 32`.
    gp::rdg::RDGTextureHandle skyView{};             ///< `192 x 104`.
    gp::rdg::RDGTextureHandle aerialPerspective{};   ///< `32 x 32 x 16`.
    gp::rdg::RDGBufferHandle distantSkyLight{};      ///< One `DistantSkyLight`.
    gp::rdg::RDGTextureHandle skyCapture{};          ///< Sky atlas read by image-based lighting (`gSkyIBL`).

    /// @brief Checks whether the physical sky's tables exist this frame.
    /// @return True when every table is valid.
    [[nodiscard]] bool hasTables() const noexcept
    {
        return skyView.isValid();
    }
};

/// @brief Owns the atmosphere's textures that outlive a frame: the two medium tables and the two sky atlases.
/// @note Not thread-safe: the render thread owns it.
class GP_RENDERER_API AtmosphereResources final
{
public:
    /// @brief Creates the textures if they do not exist yet.
    /// @return True when every texture exists.
    [[nodiscard]] bool ensureAllocated() noexcept;

    /// @brief Releases every texture; the next frame rebuilds them.
    void release() noexcept;

private:
    friend GP_RENDERER_API AtmosphereFrameData addAtmospherePasses(
        gp::rdg::RDGBuilder& builder,
        AtmosphereResources& resources,
        const AtmosphereShaders& shaders,
        const AtmosphereInputs& inputs
    ) noexcept;

    rhi::resource::TextureRef m_transmittance{};          ///< Kept until the medium changes.
    rhi::resource::TextureRef m_multiScattering{};        ///< Kept until the medium changes.
    rhi::resource::TextureRef m_skyCaptures[2]{};         ///< One is read while the other fills.
    rendercore::AtmosphereMediumParams m_builtMedium{};   ///< Medium the two tables describe.
    bool m_hasMediumTables{ false };                      ///< Whether they were built.
    SkyCaptureSchedule m_schedule{};                      ///< Which atlas is read, and what is left to write.
};

/// @brief Adds the async-compute chain that builds the frame's sky.
/// @details Transmittance and multi-scattering run only when the medium changes; the distant sky light, the sky view
/// and
///          the aerial perspective run every frame with the physical sky on; the sky capture runs while the sky
///          changes.
/// @param[in,out] builder The frame's graph builder.
/// @param[in,out] resources Textures kept across frames.
/// @param[in] shaders Compiled shaders.
/// @param[in] inputs Sky and camera.
/// @return The frame's tables.
[[nodiscard]] GP_RENDERER_API AtmosphereFrameData addAtmospherePasses(
    gp::rdg::RDGBuilder& builder,
    AtmosphereResources& resources,
    const AtmosphereShaders& shaders,
    const AtmosphereInputs& inputs
) noexcept;

/// @brief Adds the pass that puts the air in front of the lit scene, and the sky behind it.
/// @param[in,out] builder The frame's graph builder.
/// @param[in] shaders Compiled shaders.
/// @param[in] inputs The inputs `addAtmospherePasses` took.
/// @param[in] frameData Its result; must have tables.
/// @param[in] sceneDepth Reverse-Z depth.
/// @param[in,out] sceneColor Lit linear scene color.
/// @param[in] width Target width in pixels.
/// @param[in] height Target height in pixels.
/// @param[in] writesSky False when another pass already drew the sky (the path tracer).
GP_RENDERER_API void addAtmosphereApplyPass(
    gp::rdg::RDGBuilder& builder,
    const AtmosphereShaders& shaders,
    const AtmosphereInputs& inputs,
    const AtmosphereFrameData& frameData,
    gp::rdg::RDGTextureHandle sceneDepth,
    gp::rdg::RDGTextureHandle sceneColor,
    UInt32 width,
    UInt32 height,
    bool writesSky
) noexcept;

}   // namespace gp::renderer
