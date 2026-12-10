// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../Renderer.hpp"
#include "CoreMinimal.hpp"
#include "lighting/Restir.hpp"   // IWYU pragma: keep
#include "templates/Enums.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Feature flags packed into `DenoiserParams::flags`.
enum class DenoiserFlags : UInt32
{
    None = 0u,
    /// @brief Enables motion-vector temporal reprojection and moment accumulation.
    EnableTemporalAccumulation = 1u << 0,
    /// @brief Enables variance-guided luminance edge-stopping in A-Trous wavelet passes.
    EnableVarianceGuidance = 1u << 1,
    /// @brief Demodulates noisy radiance by `max(albedo, albedoFloor)` before filtering and remodulates into HDR.
    EnableAlbedoDemodulation = 1u << 2,
    /// @brief Unbiased progressive accumulation mode (`r.PathTracing.ReferenceMode`): `1 / N` blend, no spatial blur.
    ReferenceMode = 1u << 3,
    Default = EnableTemporalAccumulation | EnableVarianceGuidance | EnableAlbedoDemodulation
};

/// @brief Per-pixel temporal history + luminance moments (32 bytes, std430, mirrors `DenoiserHistory`).
struct alignas(16) DenoiserHistory
{
    Float32 color[3]{ 0.0f, 0.0f, 0.0f };   ///< Accumulated demodulated irradiance (or raw HDR in `ReferenceMode`).
    Float32 historyLength{ 0.0f };          ///< Accumulated frame count `N_t` (uncapped in `ReferenceMode`).
    Float32 moment1{ 0.0f };                ///< First luminance moment `E[L]`.
    Float32 moment2{ 0.0f };                ///< Second luminance moment `E[L^2]`.
    Float32 variance{ 0.0f };               ///< Filtered variance `max(0, moment2 - moment1^2)` guiding A-Trous.
    Float32 pad0{ 0.0f };                   ///< 16-byte alignment padding.
};

static_assert(sizeof(DenoiserHistory) == 32u, "DenoiserHistory must be 32 bytes.");
static_assert(std::is_trivially_copyable_v<DenoiserHistory>);

/// @brief Constant buffer passed to `SpatiotemporalDenoiser.hlsl` (64 bytes, mirrors `DenoiserParams`).
struct alignas(16) DenoiserParams
{
    UInt32 width{ 0u };              ///< Viewport width in pixels.
    UInt32 height{ 0u };             ///< Viewport height in pixels.
    UInt32 frameIndex{ 0u };         ///< Monotonic frame index.
    UInt32 stepSize{ 1u };           ///< A-Trous wavelet step stride (`1, 2, 4, 8, ...`).
    UInt32 hasPreviousFrame{ 0u };   ///< `1` when previous history & surface buffers are valid.
    UInt32 flags{ static_cast<UInt32>(DenoiserFlags::Default) };   ///< `DenoiserFlags` bitmask.
    Float32 maxHistoryLength{ 32.0f };    ///< Real-time temporal history cap (ignored in `ReferenceMode`).
    Float32 minAlpha{ 0.05f };            ///< Minimum temporal blend factor `alpha_min` in real-time mode.
    Float32 depthThreshold{ 0.10f };      ///< Max relative linear-depth delta for disocclusion rejection.
    Float32 normalThreshold{ 0.9063f };   ///< Min `dot(currN, prevN)` (~25 deg) for disocclusion rejection.
    Float32 phiColor{ 4.0f };             ///< Luminance edge-stopping scale `phi_l`.
    Float32 phiNormal{ 128.0f };          ///< Normal edge-stopping exponent `phi_n`.
    Float32 phiDepth{ 1.0f };             ///< Relative depth edge-stopping scale `phi_z`.
    Float32 phiRoughness{ 4.0f };         ///< Roughness edge-stopping scale `phi_r` preserving glossy detail.
    Float32 albedoFloor{ 0.03f };         ///< Minimum albedo floor preventing division by zero during demodulation.
    UInt32 finalModulate{ 0u };           ///< `1` on final A-Trous iteration to remodulate by `albedo` into HDR output.
};

static_assert(sizeof(DenoiserParams) == 64u, "DenoiserParams must be 64 bytes.");
static_assert(std::is_trivially_copyable_v<DenoiserParams>);

/// @brief Returns true when `r.PathTracing.ReferenceMode` is enabled.
[[nodiscard]] GP_RENDERER_API bool isPathTracingReferenceModeEnabled() noexcept;

/// @brief Sets `r.PathTracing.ReferenceMode` programmatically (e.g. from editor UI or automated tests).
GP_RENDERER_API void setPathTracingReferenceMode(bool enabled) noexcept;

/// @brief Computes Root-Mean-Square Error (RMSE) across RGB channels between two RGBA float4 radiance buffers.
/// @param[in] a First RGBA float4 buffer (`pixelCount` elements).
/// @param[in] b Second RGBA float4 buffer (`pixelCount` elements).
/// @param[in] pixelCount Number of pixels to compare.
/// @return RGB RMSE (`0.0f` when buffers are identical or empty).
[[nodiscard]] GP_RENDERER_API Float32
    computeRadianceRmse(const Float32 (*a)[4], const Float32 (*b)[4], UInt32 pixelCount) noexcept;

}   // namespace gp::renderer

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::renderer::DenoiserFlags);
