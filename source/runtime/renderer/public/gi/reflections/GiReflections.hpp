// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "gi/reflections/GiReflectionsTypes.hpp"
#include "gi/tracing/GiRayLights.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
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

/// @brief Persistent ping-pong history for the P6.3 spatiotemporal GI reflection denoiser.
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API GiReflectionsHistory final
{
public:
    /// @brief Default constructor: empty, unallocated history.
    GiReflectionsHistory() noexcept = default;

    /// @brief Releases persistent GPU reflection history textures.
    ~GiReflectionsHistory() noexcept;

    GiReflectionsHistory(const GiReflectionsHistory&) = delete;
    GiReflectionsHistory& operator=(const GiReflectionsHistory&) = delete;
    GiReflectionsHistory(GiReflectionsHistory&&) = delete;
    GiReflectionsHistory& operator=(GiReflectionsHistory&&) = delete;

    /// @brief Ensures ping-pong reflection history textures exist for `(width, height)`.
    /// @param[in] width Full-resolution width in pixels.
    /// @param[in] height Full-resolution height in pixels.
    /// @return True when both ping-pong textures are allocated.
    [[nodiscard]] bool ensureAllocated(UInt32 width, UInt32 height) noexcept;

    /// @brief Advances the ping-pong write slot so current denoised reflections become next frame's history.
    void advanceFrame() noexcept;

    /// @brief Releases all persistent GPU reflection history textures.
    void release() noexcept;

    /// @brief Returns the current-frame denoised reflection output texture.
    [[nodiscard]] rhi::resource::Texture* getCurrentTexture() const noexcept;

    /// @brief Returns the previous-frame denoised reflection history texture.
    [[nodiscard]] rhi::resource::Texture* getPreviousTexture() const noexcept;

    /// @brief Reports whether the previous-frame history texture contains valid data.
    [[nodiscard]] bool hasValidHistory() const noexcept;

    /// @brief Returns a fallback bilinear clamp sampler when the caller omits `linearClampSampler`.
    [[nodiscard]] rhi::pipeline::SamplerState* getFallbackClampSampler() const noexcept;

    /// @brief Returns a fallback bilinear wrap sampler when the caller omits `linearWrapSampler`.
    [[nodiscard]] rhi::pipeline::SamplerState* getFallbackWrapSampler() const noexcept;

private:
    rhi::resource::TextureRef m_history[2]{};
    rhi::pipeline::SamplerStateRef m_fallbackClampSampler{};
    rhi::pipeline::SamplerStateRef m_fallbackWrapSampler{};
    UInt32 m_width{ 0u };
    UInt32 m_height{ 0u };
    UInt32 m_writeSlot{ 0u };
    bool m_hasValidHistory{ false };
};

/// @brief Inputs for the P6.3 GI reflections passes (`GiReflectionTrace -> GiReflectionDenoise`).
struct GiReflectionsInputs
{
    rdg::RDGTextureHandle sceneDepth{};          ///< Full-res Reverse-Z scene depth.
    rdg::RDGTextureHandle worldNormal{};         ///< Full-res world normal (`GBufferB`, `[0,1]` encoded).
    rdg::RDGTextureHandle metallicRoughness{};   ///< Full-res metallic (`r`) + roughness (`g`) (`GBufferC`).
    rdg::RDGTextureHandle sceneColorPrev{};      ///< Previous-frame HDR scene color (screen-space reflection hits).
    rdg::RDGTextureHandle velocity{};            ///< Full-res motion vectors (`prevUv - currUv`).
    rdg::RDGTextureHandle prevSceneDepth{};      ///< Previous-frame depth; without it no history is reused.
    rdg::RDGBufferHandle instanceData{};         ///< Optional GpuScene instance data buffer (for HWRT fallback).
    rdg::RDGBufferHandle worldFromLocal{};       ///< Optional GpuScene world transforms (for HWRT hit normal/UV fetch).
    rdg::RDGBufferHandle materialTable{};        ///< Optional GpuScene material table buffer (for HWRT fallback).
    rhi::pipeline::SamplerState* linearClampSampler{
        nullptr
    };   ///< Bilinear clamp sampler for bindless/card textures.
    rhi::pipeline::SamplerState* linearWrapSampler{ nullptr };   ///< Bilinear wrap sampler for toroidal Global SDF.
    rdg::RDGBufferHandle stochasticTileBitmask{};   ///< Optional P5.8 per-8x8-tile bitmask (`StructuredBuffer<uint>`).
    UInt32 stochasticTileCountX{ 0u };              ///< 8x8 stochastic tile grid width (`0` disables tile culling).
    UInt32 stochasticTileCountY{ 0u };              ///< 8x8 stochastic tile grid height.
    rdg::RDGTextureHandle globalSdfAtlas{};         ///< Optional P5.3 Global SDF 3D clipmap for SWRT fallback.
    Clipmap3DLevelGpuData sdfLevels[kClipmap3DMaxLevels]{};   ///< Global SDF clipmap level descriptors.
    UInt32 sdfLevelCount{ 0u };                  ///< Active Global SDF clipmap level count (`0` disables SDF trace).
    rdg::RDGBufferHandle surfaceCacheCards{};    ///< Optional `StructuredBuffer<SurfaceCacheCardGpu>` table.
    rdg::RDGTextureHandle surfaceCacheAtlas{};   ///< Optional card atlas (`FinalLighting`), read without hardware rays.
    UInt32 surfaceCacheCardCount{ 0u };          ///< Active card count in `surfaceCacheCards` (`0` disables lookup).
    GiRayLights rayLights{};                     ///< Lights sampled at ray hits (needed with HWRT).
    GeometryPoolAddresses geometryPool{};        ///< 64-bit BDA vertex/index streams for HWRT hit fetch.
    UInt32 instanceCapacity{ 1u };               ///< Capacity of `instanceData`.
    UInt32 materialCapacity{ 1u };               ///< Capacity of `materialTable`.
    UInt32 tlasIndex{ 0xFFFFFFFFu };             ///< Bindless TLAS slot index (`0xFFFFFFFFu` disables HWRT).

    math::Matrix4x4F viewProj{};                 ///< Current frame view-projection matrix.
    math::Matrix4x4F invViewProj{};              ///< Current frame inverse view-projection matrix.
    math::Matrix4x4F prevViewProj{};             ///< Previous frame view-projection matrix (SSR hit reprojection).
    bool hasPrevViewProj{ false };               ///< True when `prevViewProj` is valid.
    math::Vector3F cameraPosition{};             ///< Camera world-space position.
    UInt32 width{ 1u };                          ///< Viewport width in pixels.
    UInt32 height{ 1u };                         ///< Viewport height in pixels.
    UInt32 frameIndex{ 0u };                     ///< Monotonic frame index.
    Float32 maxRoughness{ 0.45f };               ///< Max roughness evaluated by glossy reflections.
    Float32 maxTraceDistance{ 32.0f };           ///< Max world-space trace distance in meters.
    Float32 skyRadiance[3]{ 0.25f, 0.40f, 0.65f };      ///< Fallback sky radiance on miss.
    Float32 sunDirection[3]{ 0.3f, 0.9f, 0.2f };        ///< Unit direction toward primary sun.
    Float32 sunIrradiance[3]{ 1.0f, 1.0f, 1.0f };       ///< RGB illuminance of the primary directional light.
    Float32 prevInvPreExposure{ 1.0f };                 ///< `1 / pre-exposure` of `sceneColorPrev`.
    Float32 maxRayRadiance{ 12.0f };                    ///< Brightest radiance one ray may return (firefly limit).
    Float32 groundRadiance[3]{ 0.25f, 0.40f, 0.65f };   ///< Radiance of a downward ray on miss.

    rdg::RDGComputeShader traceShader{};                ///< `GiReflectionTrace.hlsl:traceReflectionsCS`.
    rdg::RDGComputeShader denoiseShader{};              ///< `GiReflectionDenoise.hlsl:denoiseReflectionsCS`.
};

/// @brief Adds the P6.3 mirror/glossy reflection trace and spatiotemporal denoiser passes and publishes
///        `GiReflectionsFrameData` on the RDG blackboard.
/// @param[in,out] builder Active render graph builder.
/// @param[in,out] history Persistent ping-pong history owner.
/// @param[in] inputs Scene G-buffer/depth, camera, and shaders.
/// @return Published `GiReflectionsFrameData`.
[[nodiscard]] GP_RENDERER_API GiReflectionsFrameData addGiReflectionsPasses(
    rdg::RDGBuilder& builder, GiReflectionsHistory& history, const GiReflectionsInputs& inputs
) noexcept;

}   // namespace gp::renderer
