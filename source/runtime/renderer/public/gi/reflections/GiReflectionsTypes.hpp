// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "gi/clipmaps/Clipmap3DTypes.hpp"
#include "resources/GeometryPool.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief GPU-visible constant buffer for `GiReflectionTrace.hlsl` (928 bytes).
struct alignas(16) GiReflectionTraceParamsGpu
{
    Float32 viewProj[16]{};          ///< Column-major view-projection matrix.
    Float32 invViewProj[16]{};       ///< Column-major inverse view-projection matrix.
    Float32 prevViewProj[16]{};      ///< Column-major previous-frame view-projection (reprojects SSR hits).
    Float32 cameraPosAndMaxT[4]{};   ///< `xyz` = camera world position, `w` = max trace distance.
    UInt32 dimsAndFrame[4]{};        ///< `xy` = width/height, `z` = frameIndex, `w` = tlasIndex.
    Float32 skyAndRoughness[4]{ 0.25f, 0.40f, 0.65f, 0.45f };   ///< `xyz` = sky radiance, `w` = maxRoughness.
    Float32 sunDirection[4]{ 0.3f, 0.9f, 0.2f, 0.0f };    ///< `xyz` = unit sun direction, `w` = `prevInvPreExposure`.
    Float32 sunIrradiance[4]{ 1.0f, 1.0f, 1.0f, 0.0f };   ///< `rgb` = sun illuminance, `w` = `maxRayRadiance`.
    Float32 groundRadiance[4]{ 0.25f, 0.40f, 0.65f, 0.0f };   ///< `rgb` = radiance of the far ground, `w` = unused.
    UInt32 sceneCounts[4]{};                ///< `x` = instanceCount, `y` = materialCount, `zw` = reserved.
    GeometryPoolAddresses geometryPool{};   ///< 64-bit BDA vertex/index streams for HWRT hit fetch.
    UInt32 sdfAndScParams[4]{};             ///< `x` = sdfLevelCount, `y` = surfaceCacheCardCount, `z` = sdfMaxSteps.
    Clipmap3DLevelGpuData sdfLevels[kClipmap3DMaxLevels]{};   ///< P5.3 Global SDF toroidal clipmap levels.
    UInt32 rayLightParams[4]{};   ///< `x` = first local light, `y` = local light count, `z` = emissive draw count,
                                  ///< `w` = texels per sky capture quadrant (0: none).
};

static_assert(sizeof(GiReflectionTraceParamsGpu) == 944u, "GiReflectionTraceParamsGpu must be 944 bytes.");
static_assert(std::is_trivially_copyable_v<GiReflectionTraceParamsGpu>, "GiReflectionTraceParamsGpu is uploaded raw.");

/// @brief GPU-visible constant buffer for `GiReflectionDenoise.hlsl` (176 bytes).
struct alignas(16) GiReflectionDenoiseParamsGpu
{
    UInt32 dimsAndHistory[4]{};   ///< `xy` = width/height, `z` = hasHistory, `w` = frameIndex.
    Float32 filterParams[4]{
        0.12f, 0.05f, 0.85f, 0.45f
    };   ///< `x`=temporalAlpha, `y`=depthTol, `z`=normalMinDot, `w`=maxRough.
    Float32 clampParams[4]{ 1.5f, 0.02f, 0.0f, 0.0f };   ///< `x`=varianceClampK, `y`=mirrorRoughnessEps.
    Float32 invViewProj[16]{};                           ///< Column-major inverse view-projection matrix.
    Float32 invPrevViewProj[16]{};   ///< Column-major inverse of the previous view-projection (history validation).
};

static_assert(sizeof(GiReflectionDenoiseParamsGpu) == 176u, "GiReflectionDenoiseParamsGpu must be 176 bytes.");
static_assert(
    std::is_trivially_copyable_v<GiReflectionDenoiseParamsGpu>, "GiReflectionDenoiseParamsGpu is uploaded raw."
);

/// @brief Per-frame blackboard contract published by the P6.3 GI reflections stage.
struct GiReflectionsFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(GiReflectionsFrameData);

    rdg::RDGTextureHandle rawReflections{};   ///< Raw specular radiance, `w` = roughness of the traced lobe.
    rdg::RDGTextureHandle
        denoisedReflections{};                ///< Spatiotemporally denoised specular radiance (`R16G16B16A16_Float`).
    bool hasValidHistory{ false };

    /// @brief Returns true when reflection passes produced valid output handles.
    [[nodiscard]] bool isValid() const noexcept
    {
        return rawReflections.isValid() && denoisedReflections.isValid();
    }
};

}   // namespace gp::renderer
