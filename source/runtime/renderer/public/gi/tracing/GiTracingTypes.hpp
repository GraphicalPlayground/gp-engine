// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include <type_traits>

namespace gp::renderer
{

/// @brief Tracing backend selector for unified GI ray queries (`GiTraceInterface.hlsli`).
enum class GiTraceBackend : UInt8
{
    /// @brief Screen-space hierarchical Z-buffer (HZB) ray march against the surface cache.
    ScreenSpaceHzb = 0u,

    /// @brief Software sphere-tracing against the Global SDF clipmaps into the surface cache.
    GlobalSdf = 1u,

    /// @brief Hardware inline ray query (`VK_KHR_ray_query`) hitting the TLAS and sampling the surface cache.
    HardwareRayQuery = 2u,
};

/// @brief Converts `GiTraceBackend` to a human-readable string.
/// @param[in] backend Tracing backend enum value.
/// @return String view naming the backend.
[[nodiscard]] constexpr gp::StringView toString(const GiTraceBackend backend) noexcept
{
    switch (backend)
    {
    case GiTraceBackend::ScreenSpaceHzb:
        return "ScreenSpaceHzb";
    case GiTraceBackend::GlobalSdf:
        return "GlobalSdf";
    case GiTraceBackend::HardwareRayQuery:
        return "HardwareRayQuery";
    default:
        return "Unknown";
    }
}

/// @brief Selects the preferred world-space GI tracing backend based on device hardware ray-tracing support.
/// @param[in] supportsInlineRayTracing True when the active RHI supports inline `RayQuery`.
/// @return `HardwareRayQuery` when supported, else `GlobalSdf`.
[[nodiscard]] constexpr GiTraceBackend selectPreferredGiTraceBackend(const bool supportsInlineRayTracing) noexcept
{
    return supportsInlineRayTracing ? GiTraceBackend::HardwareRayQuery : GiTraceBackend::GlobalSdf;
}

/// @brief GPU-visible ray descriptor shared by all GI tracing backends (32 bytes, mirrors `GiTraceRayGpu`).
struct GiTraceRayGpu
{
    /// @brief `xyz` = world-space ray origin, `w` = `tMin`.
    Float32 originAndTMin[4]{ 0.0f, 0.0f, 0.0f, 0.01f };

    /// @brief `xyz` = unit world-space ray direction, `w` = `tMax`.
    Float32 dirAndTMax[4]{ 0.0f, 0.0f, 1.0f, 16.0f };
};

static_assert(sizeof(GiTraceRayGpu) == 32u, "GiTraceRayGpu must be 32 bytes (16-byte aligned).");
static_assert(std::is_trivially_copyable_v<GiTraceRayGpu>, "GiTraceRayGpu is uploaded raw.");

/// @brief GPU-visible unified ray-trace output returned by all three GI tracing backends (48 bytes, mirrors
///        `GiTraceOutputGpu` in `GiTraceInterface.hlsli`).
struct GiTraceOutputGpu
{
    /// @brief `rgb` = sampled surface-cache radiance (or sky radiance on miss), `w` = world hit distance `hitT`.
    Float32 radianceAndHitT[4]{};

    /// @brief `xyz` = world hit position, `w` = `1.0` on hit, `0.0` on miss.
    Float32 hitPosAndHitFlag[4]{};

    /// @brief `xyz` = unit world surface normal at hit, `w` = step count (as float).
    Float32 hitNormalAndSteps[4]{};
};

static_assert(sizeof(GiTraceOutputGpu) == 48u, "GiTraceOutputGpu must be 48 bytes (16-byte aligned).");
static_assert(std::is_trivially_copyable_v<GiTraceOutputGpu>, "GiTraceOutputGpu is read back raw.");

/// @brief GPU-visible parameters for screen-space HZB tracing (160 bytes, mirrors `GiHzbTraceParams` in
///        `GiTraceHzb.hlsli`).
struct GiHzbTraceParamsGpu
{
    /// @brief Column-major world-to-clip `viewProj` matrix.
    Float32 viewProj[16]{};

    /// @brief Column-major clip-to-world `invViewProj` matrix.
    Float32 invViewProj[16]{};

    /// @brief `xy` = HZB mip-0 width/height, `z` = max mip index, `w` = max hierarchical steps.
    UInt32 hzbSizeAndSteps[4]{};

    /// @brief `x` = world-space hit thickness, `y` = ray start screen bias (pixels), `z` = near-plane clip epsilon,
    ///        `w` = reserved.
    Float32 thicknessAndBias[4]{ 0.35f, 0.5f, 1e-4f, 0.0f };
};

static_assert(sizeof(GiHzbTraceParamsGpu) == 160u, "GiHzbTraceParamsGpu must be 160 bytes (16-byte aligned).");
static_assert(std::is_trivially_copyable_v<GiHzbTraceParamsGpu>, "GiHzbTraceParamsGpu is uploaded raw.");

}   // namespace gp::renderer
