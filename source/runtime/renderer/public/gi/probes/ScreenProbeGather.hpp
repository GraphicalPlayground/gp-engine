// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "gi/probes/ScreenProbeTypes.hpp"
#include "gi/tracing/GiRayLights.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerState.hpp"           // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Texture.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::rhi::pipeline
{
class SamplerState;
}   // namespace gp::rhi::pipeline

namespace gp::renderer
{

/// @brief Persistent ping-pong history of the screen-probe octahedral radiance atlas and full-res diffuse GI buffer.
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API ScreenProbeHistory final
{
public:
    /// @brief Default constructor: empty, unallocated history.
    ScreenProbeHistory() noexcept = default;

    /// @brief Releases persistent GPU history textures.
    ~ScreenProbeHistory() noexcept;

    ScreenProbeHistory(const ScreenProbeHistory&) = delete;
    ScreenProbeHistory& operator=(const ScreenProbeHistory&) = delete;
    ScreenProbeHistory(ScreenProbeHistory&&) = delete;
    ScreenProbeHistory& operator=(ScreenProbeHistory&&) = delete;

    /// @brief Ensures ping-pong probe atlas and full-res indirect diffuse textures exist for `(width, height)`.
    /// @param[in] width Full-resolution width in pixels.
    /// @param[in] height Full-resolution height in pixels.
    /// @return True when all persistent history textures are valid.
    [[nodiscard]] bool ensureAllocated(UInt32 width, UInt32 height) noexcept;

    /// @brief Advances the ping-pong write slot so current outputs become next frame's temporal history.
    void advanceFrame() noexcept;

    /// @brief Releases all persistent GPU history textures.
    void release() noexcept;

    /// @brief Returns the current-frame octahedral probe radiance atlas to write.
    [[nodiscard]] rhi::resource::Texture* getCurrentProbeAtlas() const noexcept;

    /// @brief Returns the previous-frame octahedral probe radiance atlas for lighting importance sampling.
    [[nodiscard]] rhi::resource::Texture* getPreviousProbeAtlas() const noexcept;

    /// @brief Returns the current-frame full-res indirect diffuse GI texture to write.
    [[nodiscard]] rhi::resource::Texture* getCurrentDiffuseGi() const noexcept;

    /// @brief Returns the previous-frame full-res indirect diffuse GI texture for temporal filtering.
    [[nodiscard]] rhi::resource::Texture* getPreviousDiffuseGi() const noexcept;

    /// @brief Returns the current-frame full-res rough specular texture to write.
    [[nodiscard]] rhi::resource::Texture* getCurrentRoughSpecular() const noexcept;

    /// @brief Returns the previous-frame full-res rough specular texture for temporal filtering.
    [[nodiscard]] rhi::resource::Texture* getPreviousRoughSpecular() const noexcept;

    /// @brief Reports whether the previous-frame history textures contain valid data.
    [[nodiscard]] bool hasValidHistory() const noexcept;

    /// @brief Returns a fallback bilinear clamp sampler when the caller omits `linearClampSampler`.
    [[nodiscard]] rhi::pipeline::SamplerState* getFallbackClampSampler() const noexcept;

    /// @brief Returns a fallback bilinear wrap sampler when the caller omits `linearWrapSampler`.
    [[nodiscard]] rhi::pipeline::SamplerState* getFallbackWrapSampler() const noexcept;

private:
    rhi::resource::TextureRef m_probeAtlas[2]{};
    rhi::resource::TextureRef m_diffuseGi[2]{};
    rhi::resource::TextureRef m_roughSpecular[2]{};
    rhi::pipeline::SamplerStateRef m_fallbackClampSampler{};
    rhi::pipeline::SamplerStateRef m_fallbackWrapSampler{};
    UInt32 m_width{ 0u };
    UInt32 m_height{ 0u };
    UInt32 m_writeSlot{ 0u };
    bool m_hasValidHistory{ false };
};

/// @brief Inputs for the P6.1 screen-probe gather pass sequence (`Place -> Trace -> Filter & Interpolate`).
struct ScreenProbeGatherInputs
{
    rdg::RDGTextureHandle sceneDepth{};          ///< Full-res Reverse-Z scene depth.
    rdg::RDGTextureHandle worldNormal{};         ///< Full-res world normal (`GBufferB`, `[0,1]` encoded).
    rdg::RDGTextureHandle metallicRoughness{};   ///< Full-res material parameters (`GBufferC`, `y` = roughness).
    rdg::RDGTextureHandle sceneColorPrev{};      ///< Previous-frame HDR scene color (for HZB screen-space trace hits).
    rdg::RDGTextureHandle velocity{};            ///< Full-res screen-space motion vectors (`prevUv - currUv`).
    rdg::RDGTextureHandle prevSceneDepth{};      ///< Previous-frame depth; without it no history is reused.
    rdg::RDGTextureHandle globalSdfAtlas{};      ///< Optional Global SDF 3D clipmap for software trace fallback.
    Clipmap3DLevelGpuData sdfLevels[kClipmap3DMaxLevels]{};   ///< Global SDF clipmap level descriptors.
    UInt32 sdfLevelCount{ 0u };                  ///< Active Global SDF clipmap level count (`0` disables SDF trace).
    rdg::RDGBufferHandle surfaceCacheCards{};    ///< Optional `StructuredBuffer<SurfaceCacheCardGpu>` table.
    rdg::RDGTextureHandle surfaceCacheAtlas{};   ///< Optional card atlas (`FinalLighting`), read without hardware rays.
    UInt32 surfaceCacheCardCount{ 0u };          ///< Active card count in `surfaceCacheCards` (`0` disables lookup).
    rhi::pipeline::SamplerState* linearWrapSampler{ nullptr };   ///< Bilinear wrap sampler for toroidal Global SDF.
    rdg::RDGBufferHandle stochasticTileBitmask{};   ///< Optional P5.8 per-8x8-tile bitmask (`StructuredBuffer<uint>`).
    UInt32 stochasticTileCountX{ 0u };              ///< 8x8 stochastic tile grid width (`0` disables tile culling).
    UInt32 stochasticTileCountY{ 0u };              ///< 8x8 stochastic tile grid height.
    rdg::RDGTextureHandle radianceCacheAtlas{};     ///< Optional P6.2 World Radiance Cache octahedral probe atlas.
    RadianceCacheParamsGpu radianceCacheParams{};   ///< Clipmap parameters matching `radianceCacheAtlas`.
    bool hasRadianceCache{ false };                 ///< True when `radianceCacheAtlas` is valid and populated.
    rdg::RDGBufferHandle instanceData{};            ///< Optional GpuScene instance data buffer (for HWRT fallback).
    rdg::RDGBufferHandle worldFromLocal{};   ///< Optional GpuScene world transforms (for HWRT hit normal/UV fetch).
    rdg::RDGBufferHandle materialTable{};    ///< Optional GpuScene material table buffer (for HWRT fallback).
    rhi::pipeline::SamplerState* linearClampSampler{
        nullptr
    };   ///< Bilinear clamp sampler for bindless HWRT textures.
    GiRayLights rayLights{};                         ///< Lights sampled at ray hits (needed with HWRT).
    GeometryPoolAddresses geometryPool{};            ///< 64-bit BDA vertex/index streams for HWRT hit fetch.
    UInt32 instanceCapacity{ 1u };                   ///< Capacity of `instanceData`.
    UInt32 materialCapacity{ 1u };                   ///< Capacity of `materialTable`.
    UInt32 tlasIndex{ 0xFFFFFFFFu };                 ///< Bindless TLAS slot index (`0xFFFFFFFFu` disables HWRT).

    math::Matrix4x4F viewProj{};                     ///< Current frame view-projection matrix.
    math::Matrix4x4F invViewProj{};                  ///< Current frame inverse view-projection matrix.
    math::Matrix4x4F prevViewProj{};                 ///< Previous frame view-projection matrix (SSR hit reprojection).
    bool hasPrevViewProj{ false };                   ///< True when `prevViewProj` is valid.
    UInt32 width{ 1u };                              ///< Full-res width in pixels.
    UInt32 height{ 1u };                             ///< Full-res height in pixels.
    UInt32 frameIndex{ 0u };                         ///< Monotonic frame index for RNG/stratification.
    Float32 skyRadiance[3]{ 0.25f, 0.40f, 0.65f };   ///< Fallback sky radiance on ray miss.
    Float32 maxTraceDistance{ 16.0f };               ///< Maximum screen/SDF trace distance in world meters.
    Float32 sunDirection[3]{ 0.3f, 0.9f, 0.2f };     ///< Unit direction toward primary sun.
    Float32 sunIrradiance[3]{ 1.0f, 1.0f, 1.0f };    ///< RGB illuminance of the primary directional light.
    Float32 prevInvPreExposure{ 1.0f };              ///< `1 / pre-exposure` of `sceneColorPrev`.
    Float32 maxRayRadiance{ 8.0f };                  ///< Brightest radiance one ray may return (firefly limit).

    rdg::RDGComputeShader placeShader{};             ///< `ScreenProbePlace.hlsl:placeProbesCS`.
    rdg::RDGComputeShader traceShader{};             ///< `ScreenProbeTrace.hlsl:traceProbesCS`.
    rdg::RDGComputeShader filterShader{};            ///< `ScreenProbeFilter.hlsl:spatialFilterCS`.
    rdg::RDGComputeShader interpolateShader{};       ///< `ScreenProbeFilter.hlsl:interpolateGiCS`.
};

/// @brief Adds the P6.1 screen-probe gather passes (`ScreenProbePlace -> ScreenProbeTrace -> ScreenProbeSpatialFilter
///        -> ScreenProbeInterpolate`) and publishes `ScreenProbeFrameData` on the RDG blackboard.
/// @param[in,out] builder Active render graph builder.
/// @param[in,out] history Persistent ping-pong history owner.
/// @param[in] inputs Scene textures, camera matrices, and compute shaders.
/// @return Published `ScreenProbeFrameData`.
[[nodiscard]] GP_RENDERER_API ScreenProbeFrameData addScreenProbeGatherPasses(
    rdg::RDGBuilder& builder, ScreenProbeHistory& history, const ScreenProbeGatherInputs& inputs
) noexcept;

/// @brief Inputs for the P6.1 short-range screen-space bent-normal AO pass (replaces SSAO + SSAOBlur).
struct BentNormalAoInputs
{
    rdg::RDGTextureHandle sceneDepth{};   ///< Full-res Reverse-Z scene depth.
    math::Matrix4x4F viewProj{};          ///< Current frame view-projection matrix.
    math::Matrix4x4F invViewProj{};       ///< Current frame inverse view-projection matrix.
    UInt32 width{ 1u };                   ///< Full-res width in pixels.
    UInt32 height{ 1u };                  ///< Full-res height in pixels.
    Float32 radius{ 0.65f };              ///< World-space short-range occlusion radius in meters.
    Float32 intensity{ 1.25f };           ///< Occlusion contrast power (`0` disables occlusion).
    bool dispatchWork{ true };            ///< False when no view is active (creates texture, dispatches 0 groups).
    rdg::RDGComputeShader shader{};       ///< `ScreenSpaceBentNormalAO.hlsl:mainCS`.
};

/// @brief Adds the async-compute `ScreenSpaceBentNormalAO` pass producing `BentNormalAO` (`R16G16B16A16_Float`:
///        `xyz` = world bent normal, `w` = short-range ambient occlusion visibility).
/// @param[in,out] builder Active render graph builder.
/// @param[in] inputs Depth texture, camera matrices, radius/intensity, and compute shader.
/// @return Created `BentNormalAO` texture handle.
[[nodiscard]] GP_RENDERER_API rdg::RDGTextureHandle
    addBentNormalAoPass(rdg::RDGBuilder& builder, const BentNormalAoInputs& inputs) noexcept;

}   // namespace gp::renderer
