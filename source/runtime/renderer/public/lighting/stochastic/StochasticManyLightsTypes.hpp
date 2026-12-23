// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Fixed number of stochastic shadowed light samples evaluated per pixel (O(1) regardless of scene light count).
inline constexpr UInt32 kStochasticLightsSamplesPerPixel = 2u;

/// @brief Fixed number of RIS initial candidates evaluated per pixel before selecting
/// `kStochasticLightsSamplesPerPixel`.
inline constexpr UInt32 kStochasticLightsDefaultCandidates = 16u;

/// @brief GPU-visible selected light sample emitted per pixel slot (16 bytes, std430).
struct alignas(16) StochasticLightSampleGpu
{
    UInt32 lightIndex{ 0xFFFFFFFFu };   ///< Index in `gLights` (`0xFFFFFFFFu` = no valid light selected).
    Float32 weight{ 0.0f };             ///< Unbiased RIS contribution weight `W = w_sum / (M * p_hat)`.
    Float32 visibility{ 1.0f };         ///< Traced shadow visibility in `[0, 1]` (filled by visibility pass).
    Float32 lightDistance{ 0.0f };      ///< Distance from shading point to sampled light in meters.
};

static_assert(sizeof(StochasticLightSampleGpu) == 16u, "StochasticLightSampleGpu must be 16 bytes.");
static_assert(std::is_trivially_copyable_v<StochasticLightSampleGpu>, "StochasticLightSampleGpu is uploaded raw.");

/// @brief Computes total fixed sample-buffer elements for `(width, height)` — strictly independent of scene light
/// count.
/// @param[in] width Viewport width in pixels.
/// @param[in] height Viewport height in pixels.
/// @return Fixed sample slot count (`width * height * kStochasticLightsSamplesPerPixel`).
[[nodiscard]] constexpr UInt32 computeStochasticLightSampleCapacity(const UInt32 width, const UInt32 height) noexcept
{
    return width * height * kStochasticLightsSamplesPerPixel;
}

/// @brief GPU-visible constant buffer for `StochasticManyLightsSample.hlsl` and `Trace.hlsl` (192 bytes).
struct alignas(16) StochasticManyLightsParamsGpu
{
    Float32 viewProj[16]{};         ///< Column-major view-projection matrix.
    Float32 invViewProj[16]{};      ///< Column-major inverse view-projection matrix.
    Float32 cameraPosAndPad[4]{};   ///< `xyz` = camera world position, `w` = screen-trace max distance.
    UInt32 dimsAndLights[4]{};      ///< `xy` = width/height, `z` = total light count, `w` = frameIndex.
    UInt32 risParams[4]{ kStochasticLightsDefaultCandidates, kStochasticLightsSamplesPerPixel, 16u, 0u };
    UInt32 tileParams[4]{};         ///< `x` = stochasticTileCountX (`0` = off), `y` = stochasticTileCountY.
};

static_assert(sizeof(StochasticManyLightsParamsGpu) == 192u, "StochasticManyLightsParamsGpu must be 192 bytes.");
static_assert(
    std::is_trivially_copyable_v<StochasticManyLightsParamsGpu>, "StochasticManyLightsParamsGpu is uploaded raw."
);

/// @brief GPU-visible constant buffer for `StochasticManyLightsDenoise.hlsl` (176 bytes).
struct alignas(16) StochasticManyLightsDenoiseParamsGpu
{
    Float32 invViewProj[16]{};        ///< Column-major inverse view-projection matrix.
    Float32 cameraPosAndAlpha[4]{};   ///< `xyz` = camera position, `w` = temporal blend alpha.
    UInt32 dimsAndHistory[4]{};       ///< `xy` = width/height, `z` = hasHistory, `w` = total light count.
    Float32 clampParams[4]{ 0.08f, 0.85f, 1.5f, 0.0f };   ///< `x`=depthTol, `y`=normalMinDot, `z`=varianceClampK.
    Float32 invPrevViewProj[16]{};   ///< Column-major inverse of the previous view-projection (history validation).
};

static_assert(
    sizeof(StochasticManyLightsDenoiseParamsGpu) == 176u, "StochasticManyLightsDenoiseParamsGpu must be 176 bytes."
);
static_assert(
    std::is_trivially_copyable_v<StochasticManyLightsDenoiseParamsGpu>,
    "StochasticManyLightsDenoiseParamsGpu is uploaded raw."
);

/// @brief Per-frame blackboard contract published by the P6.5 stochastic many-lights stage.
struct StochasticManyLightsFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(StochasticManyLightsFrameData);

    rdg::RDGBufferHandle lightSamples{};      ///< Fixed-size `StructuredBuffer<StochasticLightSampleGpu>`.
    rdg::RDGTextureHandle directLighting{};   ///< Denoised direct lighting `R16G16B16A16_Float`.
    UInt32 lightCount{ 0u };                  ///< Total scene lights sampled stochastically.
    UInt32 fixedSampleCapacity{ 0u };         ///< Fixed O(width*height) sample slots allocated.
    bool hasValidHistory{ false };

    /// @brief Returns true when stochastic many-lights outputs are valid.
    [[nodiscard]] bool isValid() const noexcept
    {
        return lightSamples.isValid() && directLighting.isValid();
    }
};

}   // namespace gp::renderer
