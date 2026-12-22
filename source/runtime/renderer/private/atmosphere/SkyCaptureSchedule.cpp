// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "atmosphere/SkyCaptureSchedule.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Cosine of the light turn (2 degrees) that counts as a jump.
constexpr Float32 kJumpCosine = 0.99939f;

/// @brief Relative illuminance change that counts as a jump.
constexpr Float32 kJumpIlluminance = 0.1f;

/// @brief Climb, in kilometers, that counts as a jump.
constexpr Float32 kJumpHeight = 1.0f;

/// @brief Checks whether a light moved or changed too much to fade from one capture to the next.
/// @param[in] directionA Unit direction before.
/// @param[in] directionB Unit direction now.
/// @param[in] peakA Brightest channel before.
/// @param[in] peakB Brightest channel now.
/// @return True on a jump.
[[nodiscard]] bool hasLightJumped(
    const Float32* const directionA, const Float32* const directionB, const Float32 peakA, const Float32 peakB
) noexcept
{
    const Float32 brighter = gp::math::max(peakA, peakB);
    if (brighter <= 0.0f)
    {
        return false;
    }
    const Float32 cosine =
        directionA[0] * directionB[0] + directionA[1] * directionB[1] + directionA[2] * directionB[2];
    return cosine < kJumpCosine || gp::math::abs(peakA - peakB) > kJumpIlluminance * brighter;
}

/// @brief Checks whether two skies are too far apart to fade between.
/// @param[in] a Captured sky.
/// @param[in] b Current sky.
/// @return True on a jump.
[[nodiscard]] bool hasSkyJumped(const SkyCaptureInputs& a, const SkyCaptureInputs& b) noexcept
{
    if (a.atmosphere.isEnabled != b.atmosphere.isEnabled ||
        gp::memory::compareMemory(&a.atmosphere.medium, &b.atmosphere.medium, sizeof(a.atmosphere.medium)) != 0 ||
        gp::math::abs(a.atmosphere.cameraHeight - b.atmosphere.cameraHeight) > kJumpHeight ||
        hasLightJumped(a.proceduralSun, b.proceduralSun, a.proceduralSun[3], b.proceduralSun[3]))
    {
        return true;
    }
    for (UInt32 i = 0u; i < rendercore::kAtmosphereLightCount; ++i)
    {
        const rendercore::AtmosphereViewParams::Light& before = a.atmosphere.lights[i];
        const rendercore::AtmosphereViewParams::Light& now = b.atmosphere.lights[i];
        if (hasLightJumped(
                before.direction,
                now.direction,
                gp::math::max(before.illuminance[0], before.illuminance[1], before.illuminance[2]),
                gp::math::max(now.illuminance[0], now.illuminance[1], now.illuminance[2])
            ))
        {
            return true;
        }
    }
    return false;
}

}   // namespace

SkyCaptureStep SkyCaptureSchedule::advance(const SkyCaptureInputs& inputs) noexcept
{
    SkyCaptureStep step{};
    if (!m_hasCapture || hasSkyJumped(m_captured, inputs))
    {
        m_readIndex = m_hasCapture ? 1u - m_readIndex : 0u;
        m_captured = inputs;
        m_hasCapture = true;
        m_nextQuadrant = 0u;
        step.quadrantCount = kSkyCaptureQuadrantCount;
        step.writeIndex = m_readIndex;
        step.readIndex = m_readIndex;
        return step;
    }

    step.readIndex = m_readIndex;
    if (m_nextQuadrant == 0u)
    {
        if (gp::memory::compareMemory(&m_captured, &inputs, sizeof(inputs)) == 0)
        {
            return step;
        }
        m_captured = inputs;
    }
    step.firstQuadrant = m_nextQuadrant;
    step.quadrantCount = 1u;
    step.writeIndex = 1u - m_readIndex;
    m_nextQuadrant = (m_nextQuadrant + 1u) % kSkyCaptureQuadrantCount;
    if (m_nextQuadrant == 0u)
    {
        m_readIndex = step.writeIndex;
        step.readIndex = m_readIndex;
    }
    return step;
}

void SkyCaptureSchedule::reset() noexcept
{
    *this = SkyCaptureSchedule{};
}

}   // namespace gp::renderer
