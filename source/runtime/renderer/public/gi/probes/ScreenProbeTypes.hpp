// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBlackboard.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "gi/radiancecache/RadianceCacheTypes.hpp"
#include "resources/GeometryPool.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Pixel stride of the base uniform screen-probe grid (`16x16` pixels per probe).
inline constexpr UInt32 kScreenProbeSpacing = 16u;

/// @brief Octahedral directional resolution per screen probe (`8x8` directions = 64 rays per probe).
inline constexpr UInt32 kScreenProbeOctRes = 8u;

/// @brief Spatial filter passes. Each doubles the step between the probes it averages: three reach 7 probes each way.
inline constexpr UInt32 kScreenProbeFilterPassCount = 3u;

/// @brief Maximum adaptive refinement probes appended per frame on geometric discontinuities.
inline constexpr UInt32 kScreenProbeMaxAdaptiveCount = 4096u;

/// @brief Computes uniform screen-probe grid dimensions `(probesX, probesY)` for `(width, height)`.
/// @param[in] width Full-resolution width in pixels.
/// @param[in] height Full-resolution height in pixels.
/// @param[out] outProbesX Uniform probe columns (`ceil(width / 16)`).
/// @param[out] outProbesY Uniform probe rows (`ceil(height / 16)`).
constexpr void
    computeScreenProbeGridSize(const UInt32 width, const UInt32 height, UInt32& outProbesX, UInt32& outProbesY) noexcept
{
    outProbesX = (width + kScreenProbeSpacing - 1u) / kScreenProbeSpacing;
    outProbesY = (height + kScreenProbeSpacing - 1u) / kScreenProbeSpacing;
}

/// @brief Computes the octahedral radiance atlas dimensions `(atlasWidth, atlasHeight)` for the uniform probe grid.
/// @param[in] probesX Uniform probe grid width.
/// @param[in] probesY Uniform probe grid height.
/// @param[out] outAtlasWidth Atlas width in texels (`probesX * 8`).
/// @param[out] outAtlasHeight Atlas height in texels (`probesY * 8`).
constexpr void computeScreenProbeAtlasSize(
    const UInt32 probesX, const UInt32 probesY, UInt32& outAtlasWidth, UInt32& outAtlasHeight
) noexcept
{
    outAtlasWidth = (probesX > 0u) ? (probesX * kScreenProbeOctRes) : kScreenProbeOctRes;
    outAtlasHeight = (probesY > 0u) ? (probesY * kScreenProbeOctRes) : kScreenProbeOctRes;
}

/// @brief GPU-visible placement record for one screen probe (32 bytes, std430).
struct alignas(16) ScreenProbeHeaderGpu
{
    /// @brief `xyz` = world-space probe position, `w` = Reverse-Z depth (`0` = invalid/sky).
    Float32 worldPosAndDepth[4]{};

    /// @brief `xyz` = unit world-space shading normal, `w` = packed screen pixel `(px | (py << 16))` as `asfloat`.
    Float32 normalAndPackedCoord[4]{};
};

static_assert(sizeof(ScreenProbeHeaderGpu) == 32u, "ScreenProbeHeaderGpu must be 32 bytes.");
static_assert(std::is_trivially_copyable_v<ScreenProbeHeaderGpu>, "ScreenProbeHeaderGpu is uploaded raw.");

/// @brief GPU-visible constant buffer for `ScreenProbePlace.hlsl` (112 bytes).
struct alignas(16) ScreenProbePlaceParamsGpu
{
    Float32 invViewProj[16]{};       ///< Column-major inverse view-projection matrix.
    UInt32 screenAndGridDims[4]{};   ///< `xy` = screen width/height, `zw` = uniform probesX/probesY.
    UInt32 adaptiveAndFrame[4]{};    ///< `x` = max adaptive probes, `y` = frame index, `zw` = reserved.
    Float32 thresholds[4]{ 0.08f, 0.70f, 1e-6f, 0.0f };   ///< `x`=depth disc., `y`=normal dot, `z`=sky eps.
};

static_assert(sizeof(ScreenProbePlaceParamsGpu) == 112u, "ScreenProbePlaceParamsGpu must be 112 bytes.");
static_assert(std::is_trivially_copyable_v<ScreenProbePlaceParamsGpu>, "ScreenProbePlaceParamsGpu is uploaded raw.");

/// @brief GPU-visible constant buffer for `ScreenProbeTrace.hlsl` (1296 bytes).
struct alignas(16) ScreenProbeTraceParamsGpu
{
    Float32 viewProj[16]{};          ///< Column-major view-projection matrix (for HZB screen trace).
    Float32 invViewProj[16]{};       ///< Column-major inverse view-projection matrix.
    Float32 prevViewProj[16]{};      ///< Column-major previous-frame view-projection (reprojects SSR hits).
    UInt32 screenAndGridDims[4]{};   ///< `xy` = screen width/height, `zw` = uniform probesX/probesY.
    UInt32 traceAndFrame[4]{};       ///< `x` = frameIndex, `y` = maxSteps, `z` = hasPrevAtlas, `w` = tlasIndex.
    Float32 skyAndRayParams[4]{ 0.25f, 0.40f, 0.65f, 16.0f };   ///< `xyz` = sky radiance, `w` = max trace distance.
    Float32 sunDirection[4]{ 0.3f, 0.9f, 0.2f, 0.0f };    ///< `xyz` = unit sun direction, `w` = `prevInvPreExposure`.
    Float32 sunIrradiance[4]{ 1.0f, 1.0f, 1.0f, 0.0f };   ///< `rgb` = sun illuminance, `w` = `maxRayRadiance`.
    UInt32 sceneCountsAndRc[4]{};   ///< `x` = instanceCount, `y` = materialCount, `z` = hasRadianceCache, `w` = 0.
    GeometryPoolAddresses geometryPool{};     ///< 64-bit BDA vertex/index streams for HWRT hit fetch.
    RadianceCacheParamsGpu radianceCache{};   ///< P6.2 toroidal world radiance cache clipmap params.
    UInt32 sdfAndScParams[4]{};               ///< `x` = sdfLevelCount, `y` = surfaceCacheCardCount, `z` = sdfMaxSteps.
    Clipmap3DLevelGpuData sdfLevels[kClipmap3DMaxLevels]{};   ///< P5.3 Global SDF toroidal clipmap levels.
    Float32 invPrevViewProj[16]{};   ///< Column-major inverse of the previous view-projection (history validation).
    UInt32 rayLightParams[4]{};      ///< `x` = first local light, `y` = local light count, `z` = emissive draw count,
                                     ///< `w` = texels per sky capture quadrant (0: none).
};

static_assert(sizeof(ScreenProbeTraceParamsGpu) == 1296u, "ScreenProbeTraceParamsGpu must be 1296 bytes.");
static_assert(std::is_trivially_copyable_v<ScreenProbeTraceParamsGpu>, "ScreenProbeTraceParamsGpu is uploaded raw.");

/// @brief GPU-visible constant buffer for `ScreenProbeFilter.hlsl` (176 bytes).
struct alignas(16) ScreenProbeFilterParamsGpu
{
    Float32 invViewProj[16]{};       ///< Column-major inverse view-projection matrix.
    UInt32 screenAndGridDims[4]{};   ///< `xy` = screen width/height, `zw` = uniform probesX/probesY.
    UInt32 filterAndHistory[4]{};    ///< `x` = hasHistory, `y` = frameIndex, `z` = spatialRadius, `w` = probe step.
    Float32 blendAndClamp[4]{
        0.12f, 0.05f, 0.70f, 4.0f
    };   ///< `x`=temporalAlpha, `y`=planeTol, `z`=normalDot, `w`=clamp.
    Float32 invPrevViewProj[16]{};   ///< Column-major inverse of the previous view-projection (history validation).
};

static_assert(sizeof(ScreenProbeFilterParamsGpu) == 176u, "ScreenProbeFilterParamsGpu must be 176 bytes.");
static_assert(std::is_trivially_copyable_v<ScreenProbeFilterParamsGpu>, "ScreenProbeFilterParamsGpu is uploaded raw.");

/// @brief GPU-visible constant buffer for `ScreenSpaceBentNormalAO.hlsl` (144 bytes).
struct alignas(16) BentNormalAoParamsGpu
{
    Float32 viewProj[16]{};      ///< Column-major view-projection matrix.
    Float32 invViewProj[16]{};   ///< Column-major inverse view-projection matrix.
    Float32 params[4]{};         ///< `x` = width, `y` = height, `z` = world radius, `w` = intensity (`0` = disabled).
};

static_assert(sizeof(BentNormalAoParamsGpu) == 144u, "BentNormalAoParamsGpu must be 144 bytes.");
static_assert(std::is_trivially_copyable_v<BentNormalAoParamsGpu>, "BentNormalAoParamsGpu is uploaded raw.");

/// @brief Per-frame blackboard contract published by the P6.1 screen-probe gather stage.
struct ScreenProbeFrameData
{
    GP_RDG_BLACKBOARD_STRUCT(ScreenProbeFrameData);

    rdg::RDGBufferHandle uniformProbes{};    ///< `StructuredBuffer<ScreenProbeHeaderGpu>` uniform 16px probes.
    rdg::RDGBufferHandle adaptiveProbes{};   ///< `StructuredBuffer<ScreenProbeHeaderGpu>` adaptive refinement probes.
    rdg::RDGBufferHandle adaptiveCount{};    ///< 1-uint counter of placed adaptive probes.
    rdg::RDGTextureHandle probeRadianceAtlas{};   ///< Octahedral `(probesX*8) x (probesY*8)` `R16G16B16A16_Float`.
    rdg::RDGTextureHandle filteredProbeAtlas{};   ///< Spatially filtered octahedral probe atlas.
    rdg::RDGTextureHandle indirectDiffuse{};      ///< Full-res `R16G16B16A16_Float` indirect diffuse GI radiance.
    rdg::RDGTextureHandle roughSpecular{};        ///< Full-res probe light seen through each pixel's reflection lobe.
    rdg::RDGTextureHandle bentNormalAo{};         ///< Full-res `R16G16B16A16_Float` (`xyz`=bent normal, `w`=AO).

    UInt32 probeGridX{ 0u };
    UInt32 probeGridY{ 0u };
    bool hasValidHistory{ false };

    /// @brief Returns true when screen-probe indirect diffuse output was generated for this frame.
    [[nodiscard]] bool isValid() const noexcept
    {
        return indirectDiffuse.isValid() && probeRadianceAtlas.isValid();
    }
};

}   // namespace gp::renderer
