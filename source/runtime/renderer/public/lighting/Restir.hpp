// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../Renderer.hpp"
#include "CoreMinimal.hpp"
#include "pathtracing/PathTracer.hpp"
#include "templates/Enums.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Feature flags packed into `RestirParams::flags`.
enum class RestirFlags : UInt32
{
    None = 0u,
    /// @brief Enables temporal reservoir reuse via Phase 9 motion vectors + disocclusion rejection.
    EnableTemporalReuse = 1u << 0,
    /// @brief Enables spatial reservoir reuse across screen-space neighbors.
    EnableSpatialReuse = 1u << 1,
    /// @brief Traces visibility ray on initial selected candidate before temporal/spatial reuse.
    EnableVisibilityReuse = 1u << 2,
    /// @brief Uses balance/pairwise MIS weights when combining reservoirs across domains.
    EnableUnbiasedMis = 1u << 3,
    /// @brief Enables geometric shift-mapping Jacobian check & clamping during ReSTIR GI reuse.
    EnableJacobianCheck = 1u << 4,
    Default = EnableTemporalReuse | EnableSpatialReuse | EnableVisibilityReuse | EnableUnbiasedMis | EnableJacobianCheck
};

/// @brief Reservoir for ReSTIR Direct Illumination (32 bytes, std430, mirrors `DiReservoir` in `RestirCommon.hlsli`).
struct alignas(16) DiReservoir
{
    UInt32 lightIndex{ 0xFFFFFFFFu };   ///< Emitter index in `LightTree` (`0xFFFFFFFFu` = empty reservoir).
    UInt32 flags{ 0u };                 ///< Bit 0: `1` = emissive triangle, `0` = analytic light.
    Float32 weightSum{ 0.0f };          ///< Running sum of resampling weights `w_sum`.
    Float32 W{ 0.0f };                  ///< Unbiased contribution weight `w_sum / (M * targetPdf)`.
    Float32 M{ 0.0f };                  ///< Effective sample count (clamped to `maxTemporalM`).
    Float32 targetPdf{ 0.0f };          ///< Cached target PDF `p_hat(y)` at the reservoir's owning pixel.
    Float32 uv[2]{ 0.5f, 0.5f };        ///< Canonical emitter sample coordinates (area/emissive triangle point).
};

static_assert(sizeof(DiReservoir) == 32u, "DiReservoir must be 32 bytes.");
static_assert(std::is_trivially_copyable_v<DiReservoir>);

/// @brief Reservoir for ReSTIR Global Illumination (64 bytes, std430, mirrors `GiReservoir` in `RestirCommon.hlsli`).
struct alignas(16) GiReservoir
{
    Float32 visiblePos[3]{ 0.0f, 0.0f, 0.0f };     ///< Visible primary surface point `x_v` owning this sample.
    Float32 targetPdf{ 0.0f };                     ///< Cached target PDF `p_hat` at `x_v`.
    Float32 samplePos[3]{ 0.0f, 0.0f, 0.0f };      ///< Secondary bounce hit position `x_s`.
    Float32 weightSum{ 0.0f };                     ///< Running sum of resampling weights `w_sum`.
    Float32 sampleNormal[3]{ 0.0f, 1.0f, 0.0f };   ///< Unit world-space normal `n_s` at secondary hit `x_s`.
    Float32 W{ 0.0f };                             ///< Unbiased contribution weight `w_sum / (M * targetPdf)`.
    Float32 radiance[3]{ 0.0f, 0.0f, 0.0f };       ///< Outgoing indirect radiance `L_o(x_s -> x_v)`.
    Float32 M{ 0.0f };                             ///< Effective sample count (clamped to `maxTemporalM`).
};

static_assert(sizeof(GiReservoir) == 64u, "GiReservoir must be 64 bytes.");
static_assert(std::is_trivially_copyable_v<GiReservoir>);

/// @brief Per-pixel G-Buffer / AOV surface + Phase 9 motion vector consumed by ReSTIR DI & GI (64 bytes, std430).
struct alignas(16) RestirSurface
{
    Float32 worldPosition[3]{ 0.0f, 0.0f, 0.0f };   ///< World-space primary hit position.
    Float32 linearDepth{ 0.0f };                    ///< View-space linear depth for disocclusion checks.
    Float32 worldNormal[3]{ 0.0f, 1.0f, 0.0f };     ///< Unit world-space shading normal.
    Float32 roughness{ 0.5f };                      ///< Perceptual roughness in `[0.04, 1]`.
    Float32 albedo[3]{ 1.0f, 1.0f, 1.0f };          ///< Demodulated linear base color albedo.
    Float32 metallic{ 0.0f };                       ///< Metallic factor in `[0, 1]`.
    Float32 motionVector[2]{ 0.0f, 0.0f };          ///< Screen-space UV delta (`prevUv - currUv`) from Phase 9.
    UInt32 valid{ 0u };                             ///< `1` when pixel hit geometry; `0` for sky miss.
    UInt32 pad0{ 0u };                              ///< 16-byte alignment padding.
};

static_assert(sizeof(RestirSurface) == 64u, "RestirSurface must be 64 bytes.");
static_assert(std::is_trivially_copyable_v<RestirSurface>);

/// @brief Constant buffer passed to ReSTIR DI and ReSTIR GI compute passes (160 bytes, mirrors `RestirParams`).
struct alignas(16) RestirParams
{
    PathTracerGeometryBda poolBda{};                 ///< 96 B: `GeometryPool` BDA table for `RayHitFetch.hlsli`.
    Float32 cameraPosition[3]{ 0.0f, 0.0f, 0.0f };   ///< World-space camera origin for view vector `V`.
    UInt32 width{ 0u };                              ///< Viewport width in pixels.
    UInt32 height{ 0u };                             ///< Viewport height in pixels.
    UInt32 frameIndex{ 0u };                         ///< Monotonic frame index advancing RNG sequence.
    UInt32 tlasIndex{ 0xFFFFFFFFu };                 ///< Bindless TLAS slot index (`Set 5, Binding 6`).
    UInt32 emitterCount{ 0u };                       ///< Total emitters in `LightTree` alias table.
    UInt32 initialCandidateCount{ 32u };             ///< RIS initial candidates `M_init` per pixel (DI).
    UInt32 spatialNeighborCount{ 5u };               ///< Spatial reuse neighbor count per pixel.
    Float32 spatialRadius{ 12.0f };                  ///< Spatial reuse disk radius in pixels.
    Float32 maxTemporalM{ 20.0f };                   ///< Temporal history cap `M_max` preventing stale lock-in.
    Float32 depthThreshold{ 0.10f };                 ///< Max relative linear-depth delta for disocclusion rejection.
    Float32 normalThreshold{ 0.9063f };              ///< Min `dot(currN, prevN)` (~25 deg) for disocclusion rejection.
    UInt32 flags{ static_cast<UInt32>(RestirFlags::Default) };   ///< `RestirFlags` bitmask.
    UInt32 hasPreviousFrame{ 0u };   ///< `1` when `prevReservoirs`/`prevSurfaces` are valid.
};

static_assert(sizeof(RestirParams) == 160u, "RestirParams must be 160 bytes.");
static_assert(std::is_trivially_copyable_v<RestirParams>);

/// @brief Computes mean and sample variance of luminance across an array of RGBA float4 radiance pixels.
/// @param[in] rgbaPixels Pointer to `pixelCount` tightly packed RGBA `Float32[4]` pixels.
/// @param[in] pixelCount Number of pixels to evaluate.
/// @param[out] outMean Mean luminance across all pixels.
/// @param[out] outVariance Unbiased sample variance of luminance across all pixels.
GP_RENDERER_API void computeRadianceLuminanceStats(
    const Float32 (*rgbaPixels)[4], UInt32 pixelCount, Float32& outMean, Float32& outVariance
) noexcept;

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::RestirFlags);
