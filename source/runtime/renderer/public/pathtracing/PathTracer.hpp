// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../Renderer.hpp"
#include "CoreMinimal.hpp"
#include "templates/Enums.hpp"
#include <type_traits>

namespace gp::renderer
{

class GeometryPool;

/// @brief Feature toggle flags packed into `PathTracerParams::flags`.
enum class PathTracerFlags : UInt32
{
    None = 0u,
    /// @brief Enables power-heuristic Multiple Importance Sampling (MIS) between NEE and BSDF sampling.
    EnableMis = 1u << 0,
    /// @brief Enables Russian Roulette path termination for bounces >= 2.
    EnableRussianRoulette = 1u << 1,
    /// @brief Enables dielectric specular transmission / refraction when `material.transmission > 0`.
    EnableTransmission = 1u << 2,
    /// @brief Enables Next Event Estimation (direct light sampling from `LightTree`).
    EnableNee = 1u << 3,
    Default = EnableMis | EnableRussianRoulette | EnableTransmission | EnableNee
};

/// @brief 64-bit Buffer Device Addresses for every `GeometryPool` arena (96 bytes, mirrors `GeometryPoolBda`).
struct alignas(16) PathTracerGeometryBda
{
    UInt64 addresses[12]{};
};

static_assert(sizeof(PathTracerGeometryBda) == 96u, "PathTracerGeometryBda must be 96 bytes.");

/// @brief Primary surface hit imported from Phase 9 Visibility Buffer + AOVs (zero primary ray cost, 80 bytes).
/// @details Mirrors `PrimaryHitSurface` in `PathTracer.hlsl` byte for byte (std430).
struct alignas(16) PathTracerPrimaryHit
{
    Float32 worldPosition[3]{ 0.0f, 0.0f, 0.0f };   ///< Primary hit world position reconstructed from depth/VisBuffer.
    Float32 metallic{ 0.0f };                       ///< Material metallic factor in `[0, 1]`.
    Float32 worldNormal[3]{ 0.0f, 1.0f, 0.0f };     ///< Unit world-space shading normal.
    Float32 roughness{ 0.5f };                      ///< Perceptual roughness in `[0.04, 1]`.
    Float32 albedo[3]{ 1.0f, 1.0f, 1.0f };          ///< Demodulated linear base color albedo.
    Float32 transmission{ 0.0f };                   ///< Specular transmission weight in `[0, 1]`.
    Float32 emissive[3]{ 0.0f, 0.0f, 0.0f };        ///< Linear self-emission radiance.
    Float32 ior{ 1.5f };                            ///< Index of refraction for transmissive dielectrics.
    UInt32 valid{ 0u };                             ///< `1` when pixel hit scene geometry; `0` for sky miss.
    UInt32 materialSlot{ 0u };                      ///< Material table index + 1; `0` = these factors, no closure.
    UInt32 pad1{ 0u };
    UInt32 pad2{ 0u };
};

static_assert(sizeof(PathTracerPrimaryHit) == 80u, "PathTracerPrimaryHit must be 80 bytes.");
static_assert(std::is_trivially_copyable_v<PathTracerPrimaryHit>);

/// @brief Constant buffer passed to `PathTracer.hlsl` (160 bytes, mirrors `PathTracerParams` in HLSL).
struct alignas(16) PathTracerParams
{
    PathTracerGeometryBda poolBda{};                 ///< 96 B: `GeometryPool` BDA table for `RayHitFetch.hlsli`.
    Float32 cameraPosition[3]{ 0.0f, 0.0f, 0.0f };   ///< World-space camera origin for primary view vector `V`.
    UInt32 pixelCount{ 0u };                         ///< Total primary pixels (`width * height`).
    Float32 skyRadiance[3]{ 0.0f, 0.0f, 0.0f };      ///< Constant fallback sky radiance on ray miss.
    UInt32 frameIndex{ 0u };                         ///< Frame counter advancing Sobol / blue-noise RNG sequence.
    UInt32 maxBounces{ 3u };                         ///< Maximum secondary ray bounces (1 = direct only, 2+ = GI).
    UInt32 samplesPerPixel{ 1u };                    ///< Samples per pixel per dispatch.
    UInt32 tlasIndex{ 0xFFFFFFFFu };                 ///< Bindless TLAS slot index (`Set 5, Binding 6`).
    UInt32 emitterCount{ 0u };                       ///< Total emitters in `LightTree` alias table.
    UInt32 analyticLightCount{ 0u };                 ///< Analytic light count (`0..analyticLightCount-1`).
    UInt32 flags{ static_cast<UInt32>(PathTracerFlags::Default) };   ///< `PathTracerFlags` bitmask.
    UInt32 width{ 0u };                                              ///< Viewport width in pixels.
    UInt32 height{ 0u };                                             ///< Viewport height in pixels.
};

static_assert(sizeof(PathTracerParams) == 160u, "PathTracerParams must be 160 bytes.");
static_assert(std::is_trivially_copyable_v<PathTracerParams>);

/// @brief Populates `PathTracerGeometryBda` from all 12 arenas of `pool`.
/// @param[in] pool Active `GeometryPool`.
/// @return 96-byte BDA table ready for `PathTracerParams::poolBda`.
[[nodiscard]] GP_RENDERER_API PathTracerGeometryBda capturePathTracerGeometryBda(const GeometryPool& pool) noexcept;

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::PathTracerFlags);
