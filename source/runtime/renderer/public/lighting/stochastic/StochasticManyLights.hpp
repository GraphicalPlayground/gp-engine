// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "lighting/stochastic/StochasticManyLightsTypes.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "pipeline/PipelineForward.hpp"
#include "Renderer.hpp"
#include "resources/Texture.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief Persistent ping-pong temporal history for the P6.5 stochastic many-lights denoiser.
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API StochasticManyLightsHistory final
{
public:
    /// @brief Default constructor: empty, unallocated history.
    StochasticManyLightsHistory() noexcept = default;

    /// @brief Releases persistent GPU history textures.
    ~StochasticManyLightsHistory() noexcept;

    StochasticManyLightsHistory(const StochasticManyLightsHistory&) = delete;
    StochasticManyLightsHistory& operator=(const StochasticManyLightsHistory&) = delete;
    StochasticManyLightsHistory(StochasticManyLightsHistory&&) = delete;
    StochasticManyLightsHistory& operator=(StochasticManyLightsHistory&&) = delete;

    /// @brief Ensures ping-pong direct-lighting history textures exist for `(width, height)`.
    /// @param[in] width Viewport width in pixels.
    /// @param[in] height Viewport height in pixels.
    /// @return True when both ping-pong textures are allocated.
    [[nodiscard]] bool ensureAllocated(UInt32 width, UInt32 height) noexcept;

    /// @brief Advances the ping-pong write slot so current denoised lighting becomes next frame's history.
    void advanceFrame() noexcept;

    /// @brief Releases all persistent GPU history textures.
    void release() noexcept;

    /// @brief Returns the current-frame denoised direct-lighting output texture.
    [[nodiscard]] rhi::resource::Texture* getCurrentTexture() const noexcept;

    /// @brief Returns the previous-frame denoised direct-lighting history texture.
    [[nodiscard]] rhi::resource::Texture* getPreviousTexture() const noexcept;

    /// @brief Reports whether the previous-frame history texture contains valid data.
    [[nodiscard]] bool hasValidHistory() const noexcept;

private:
    rhi::resource::TextureRef m_history[2]{};
    UInt32 m_width{ 0u };
    UInt32 m_height{ 0u };
    UInt32 m_writeSlot{ 0u };
    bool m_hasValidHistory{ false };
};

/// @brief Inputs for the P6.5 stochastic many-lights pipeline (`Sample -> TraceVisibility -> ShadeAndDenoise`).
struct StochasticManyLightsInputs
{
    rdg::RDGTextureHandle sceneDepth{};         ///< Full-res Reverse-Z scene depth.
    rdg::RDGTextureHandle gbufferAlbedo{};      ///< Full-res linear/encoded base color (`GBufferA`).
    rdg::RDGTextureHandle gbufferNormal{};      ///< Full-res world normal (`GBufferB`).
    rdg::RDGTextureHandle gbufferMatParams{};   ///< Full-res metallic/roughness (`GBufferC`).
    rdg::RDGTextureHandle velocity{};           ///< Full-res motion vectors (`prevUv - currUv`).
    rdg::RDGTextureHandle prevSceneDepth{};     ///< Previous-frame depth; without it no history is reused.
    rdg::RDGTextureHandle materialAov{};        ///< `AovMaterial` (`R32G32_UInt`, `MaterialClosures.hlsli`).
    rdg::RDGBufferHandle materialTable{};       ///< `StructuredBuffer<GpuMaterial>` the material AOV indexes.
    UInt32 materialCapacity{ 0u };              ///< Entries in `materialTable`.
    rdg::RDGTextureHandle energyLut{};          ///< Layered BSDF energy tables (`EnergyConservationLut`).
    rhi::pipeline::SamplerState* linearClampSampler{ nullptr };   ///< Samples `energyLut`.
    rdg::RDGBufferHandle lightsBuffer{};            ///< `StructuredBuffer<GpuLight>` containing all scene lights.
    UInt32 lightCount{ 0u };                        ///< Total number of active lights in `lightsBuffer`.
    rdg::RDGBufferHandle stochasticTileBitmask{};   ///< Optional P5.8 per-8x8-tile bitmask (`StructuredBuffer<uint>`).
    UInt32 stochasticTileCountX{ 0u };              ///< 8x8 stochastic tile grid width (`0` disables tile culling).
    UInt32 stochasticTileCountY{ 0u };              ///< 8x8 stochastic tile grid height.

    math::Matrix4x4F viewProj{};                    ///< Current frame view-projection matrix.
    math::Matrix4x4F invViewProj{};                 ///< Current frame inverse view-projection matrix.
    math::Matrix4x4F prevViewProj{};                ///< Previous frame view-projection matrix (history validation).
    bool hasPrevViewProj{ false };                  ///< True when `prevViewProj` is valid.
    math::Vector3F cameraPosition{};                ///< Camera world-space position.
    UInt32 width{ 1u };                             ///< Viewport width in pixels.
    UInt32 height{ 1u };                            ///< Viewport height in pixels.
    UInt32 frameIndex{ 0u };                        ///< Monotonic frame index for RIS RNG.
    UInt32 candidateCount{ kStochasticLightsDefaultCandidates };
    UInt32 tlasIndex{ 0xFFFFFFFFu };                ///< Bindless TLAS slot index (`0xFFFFFFFFu` uses screen trace).

    rdg::RDGComputeShader sampleShader{};           ///< `StochasticManyLightsSample.hlsl:sampleLightsCS`.
    rdg::RDGComputeShader traceShader{};            ///< `StochasticManyLightsTrace.hlsl:traceVisibilityCS`.
    rdg::RDGComputeShader denoiseShader{};          ///< `StochasticManyLightsDenoise.hlsl:shadeAndDenoiseCS`.
};

/// @brief Adds the P6.5 stochastic many-lights passes (`Sample -> TraceVisibility -> ShadeAndDenoise`) evaluating
///        arbitrary numbers of shadowed lights (1,000+) at a fixed per-pixel cost.
/// @param[in,out] builder Active render graph builder.
/// @param[in,out] history Persistent ping-pong denoiser history owner.
/// @param[in] inputs Scene G-buffer/depth, light buffer, camera matrices, and compute shaders.
/// @return Published `StochasticManyLightsFrameData`.
[[nodiscard]] GP_RENDERER_API StochasticManyLightsFrameData addStochasticManyLightsPasses(
    rdg::RDGBuilder& builder, StochasticManyLightsHistory& history, const StochasticManyLightsInputs& inputs
) noexcept;

}   // namespace gp::renderer
