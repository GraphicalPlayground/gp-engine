// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include <cstddef>
#include <type_traits>

namespace gp::renderer
{

/// @brief Shape of a `GpuLight`.
enum class GpuLightType : UInt32
{
    Directional = 0,   //<! Infinitely far (sun); `position` and `range` unused.
    Point = 1,         //<! Omni light with a finite `range`.
    Spot = 2,          //<! Cone along `direction`, between `spotCosInner` and `spotCosOuter`.
    Area = 3           //<! Rectangular area light: `position` = center, `direction` = normal, `range` = width,
                       //<! `spotCosOuter` = height, `color` = linear radiance.
};

/// @brief `GpuLight::shadowIndex` of a light that casts no shadow.
inline constexpr UInt32 kNoShadowIndex = 0xFFFFFFFFu;

/// @brief One light exactly as the GPU light buffer stores it: 64 bytes, one cache line (ADR-0064).
/// @details AoS on purpose: light culling and shading always read a whole light, so one light is one cache line
///          (and one 64-byte GPU fetch). The host fills it directly; `RenderScene` copies it into the light buffer
///          as-is.
struct alignas(64) GpuLight
{
    Float32 position[3]{ 0.0f, 0.0f, 0.0f };     //<! World-space position (point, spot).
    Float32 range{ 1.0f };                       //<! Distance at which the contribution reaches zero.
    Float32 direction[3]{ 0.0f, -1.0f, 0.0f };   //<! Unit world-space direction the light travels (directional, spot).
    Float32 spotCosOuter{ 0.0f };                //<! Cosine of the outer cone half-angle (spot).
    Float32 color[3]{ 1.0f, 1.0f, 1.0f };        //<! Linear RGB color already multiplied by the intensity.
    Float32 spotCosInner{ 1.0f };                //<! Cosine of the inner cone half-angle (spot).
    GpuLightType type{ GpuLightType::Point };    //<! Shape.
    UInt32 shadowIndex{ kNoShadowIndex };        //<! Shadow map slot, or `kNoShadowIndex`.
    UInt32 flags{ 0u };                          //<! Reserved; always 0.
    UInt32 reserved{ 0u };                       //<! Padding to 64 bytes; always 0.
};

static_assert(sizeof(GpuLight) == 64, "GpuLight must be one cache line.");
static_assert(offsetof(GpuLight, direction) == 16, "Each float3 must start a float4.");
static_assert(offsetof(GpuLight, color) == 32, "Each float3 must start a float4.");
static_assert(offsetof(GpuLight, type) == 48, "Integers must fill the last float4.");
static_assert(std::is_trivially_copyable_v<GpuLight>);

}   // namespace gp::renderer
