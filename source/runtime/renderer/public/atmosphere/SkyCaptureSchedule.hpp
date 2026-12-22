// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "atmosphere/AtmosphereTypes.hpp"
#include "CoreMinimal.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

/// @brief Quadrants of the captured sky atlas: sharp, two rough bands, diffuse (`SkyLighting.hlsli`).
inline constexpr UInt32 kSkyCaptureQuadrantCount = 4u;

/// @brief Everything the captured sky depends on.
struct SkyCaptureInputs
{
public:
    rendercore::AtmosphereViewParams atmosphere{};        ///< Physical sky, or `isEnabled = 0`.
    Float32 proceduralSun[4]{ 0.0f, 1.0f, 0.0f, 0.0f };   ///< Procedural sky: direction and brightest channel.
};

/// @brief Work of one frame on the captured sky.
struct SkyCaptureStep
{
public:
    UInt32 firstQuadrant{ 0u };   ///< First quadrant to write.
    UInt32 quadrantCount{ 0u };   ///< Quadrants to write; 0 when the capture is up to date.
    UInt32 writeIndex{ 0u };      ///< Atlas they go to.
    UInt32 readIndex{ 0u };       ///< Atlas to light the frame with, complete once this step ran.
};

/// @brief Spreads the sky capture over frames: two atlases, one lit from while the other fills, a quadrant per frame.
/// @details An unchanged sky costs nothing. A sky that jumps (first frame, teleport to space, another sun) is captured
///          whole in one frame, because lighting from the old one would show.
class GP_RENDERER_API SkyCaptureSchedule final
{
public:
    /// @brief Plans this frame's work and records it as done.
    /// @param[in] inputs The sky of this frame.
    /// @return The quadrants to write and the atlas to read.
    [[nodiscard]] SkyCaptureStep advance(const SkyCaptureInputs& inputs) noexcept;

    /// @brief Forgets both atlases; the next `advance` captures the whole sky.
    void reset() noexcept;

private:
    SkyCaptureInputs m_captured{};   ///< The sky being captured, or the last one captured.
    UInt32 m_readIndex{ 0u };        ///< The complete atlas.
    UInt32 m_nextQuadrant{ 0u };     ///< Next quadrant of the capture in progress; 0: none in progress.
    bool m_hasCapture{ false };      ///< Whether `m_readIndex` holds a sky.
};

}   // namespace gp::renderer
