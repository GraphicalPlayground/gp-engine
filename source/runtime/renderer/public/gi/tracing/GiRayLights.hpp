// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "Renderer.hpp"
#include <type_traits>

namespace gp::renderer
{

class GpuScene;

/// @brief One draw whose material emits light, as GI rays sample it (16 bytes, mirrors `GiRayLocalLights.hlsli`).
struct GiEmissiveDraw
{
    UInt32 drawSlot{ 0u };         ///< Slot in the GPU Scene buffers.
    Float32 cumulative{ 0.0f };    ///< Probability of this draw or an earlier one: 1 for the last.
    Float32 probability{ 0.0f };   ///< Probability of picking this draw; the power estimate before normalization.
    UInt32 reserved{ 0u };         ///< Keeps the record 16 bytes.
};

static_assert(sizeof(GiEmissiveDraw) == 16u, "GiEmissiveDraw must be 16 bytes.");
static_assert(std::is_trivially_copyable_v<GiEmissiveDraw>, "GiEmissiveDraw is uploaded raw.");

/// @brief Lights that GI and reflection rays sample at their hit points, and the sky they see when they leave the
/// scene.
struct GiRayLights
{
    rdg::RDGBufferHandle lights{};          ///< `StructuredBuffer<GpuLight>`, directional lights first.
    UInt32 firstLocalLight{ 0u };           ///< Index of the first point, spot or area light.
    UInt32 localLightCount{ 0u };           ///< Number of point, spot and area lights.
    rdg::RDGBufferHandle emissiveDraws{};   ///< `StructuredBuffer<GiEmissiveDraw>`.
    UInt32 emissiveDrawCount{ 0u };         ///< Entries of `emissiveDraws` in use.
    rdg::RDGTextureHandle sky{};            ///< Sky capture without a sun disk; invalid: rays see the mean sky color.
    rdg::RDGTextureHandle energyLut{};      ///< Energy tables of the layered BSDF the hits are shaded with.

    /// @brief Reports whether both buffers can be bound.
    /// @return True when the hit shaders can read them.
    [[nodiscard]] bool isValid() const noexcept
    {
        return lights.isValid() && emissiveDraws.isValid();
    }
};

/// @brief Turns the power estimates in `probability` into probabilities and fills `cumulative`.
/// @param[in,out] draws Draws with a positive power each.
GP_RENDERER_API void normalizeGiEmissiveDraws(gp::Vector<GiEmissiveDraw>& draws) noexcept;

/// @brief Lists every draw of `gpuScene` whose material emits light, weighted by an estimate of its power.
/// @details The estimate (emissive luminance times squared bounding radius) only steers the noise: the shader divides
/// by
///          the probability, so any positive weight gives the same average.
/// @param[in] gpuScene Synchronized GPU Scene.
/// @param[out] outDraws Receives the draws, normalized.
GP_RENDERER_API void collectGiEmissiveDraws(const GpuScene& gpuScene, gp::Vector<GiEmissiveDraw>& outDraws) noexcept;

}   // namespace gp::renderer
