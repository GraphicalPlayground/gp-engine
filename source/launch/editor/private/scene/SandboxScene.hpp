// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/Name.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "maths/vector/Vector3.hpp"
#include "scene/RenderView.hpp"

namespace gp::hal::input
{
class IInputSystem;
}   // namespace gp::hal::input

namespace gp::editor
{

/// @brief Free-fly and orbit editor viewport camera (`+Y` up, right-handed, depth `[0, 1]`).
/// @details Supports full 6-DOF viewport navigation:
///          - **Right-mouse drag:** free-look yaw/pitch around the camera eye.
///          - **Right-mouse + `W/A/S/D` & `E/Q`:** fly forward/back, strafe, and ascend/descend (`Shift` boosts speed,
///            mouse wheel adjusts fly speed while right-mouse is held).
///          - **Middle-mouse drag:** pan in the camera's screen plane.
///          - **Left-mouse drag / Arrow keys:** orbit around the current focus target.
///          - **Mouse wheel:** dolly toward/away from the focus target.
///          - **`F` key:** reset camera back to the home framing (the loaded scene's bounds, see `frame()`).
struct ViewportCamera
{
    /// @brief Default eye position framing the origin from an elevated 3/4 angle.
    static constexpr gp::Float32 kDefaultYaw = -2.49159265f;   // 0.65 rad - pi (looking toward origin from +X/+Z).

    /// @brief Default downward pitch angle in radians.
    static constexpr gp::Float32 kDefaultPitch = -0.45f;

    /// @brief Default orbit distance from the focus pivot in meters.
    static constexpr gp::Float32 kDefaultDistance = 3.0f;

    /// @brief Default free-fly movement speed in meters per second.
    static constexpr gp::Float32 kDefaultMoveSpeed = 3.5f;

    /// @brief Default vertical field of view in degrees.
    static constexpr gp::Float32 kDefaultFovDegrees = 60.0f;

    /// @brief Closest allowed orbit/dolly distance in meters.
    static constexpr gp::Float32 kMinDistance = 0.35f;

    /// @brief Farthest allowed orbit/dolly distance in meters.
    static constexpr gp::Float32 kMaxDistance = 50.0f;

    /// @brief Minimum free-fly movement speed in meters per second.
    static constexpr gp::Float32 kMinMoveSpeed = 0.25f;

    /// @brief Maximum free-fly movement speed in meters per second.
    static constexpr gp::Float32 kMaxMoveSpeed = 40.0f;

    /// @brief Pitch limit (just under 85 degrees) keeping the look-at basis away from the `+Y` singularity.
    static constexpr gp::Float32 kMaxPitch = 1.48f;

    /// @brief Constructs the camera at the default framing around the world origin.
    ViewportCamera() noexcept
    {
        reset();
    }

    /// @brief Restores the default angles and speed, orbiting `homePivot` from `homeDistance`.
    void reset() noexcept;

    /// @brief Makes a bounding sphere the home framing (scaling the distance, speed and far plane), then resets.
    /// @param[in] center Sphere center.
    /// @param[in] radius Sphere radius; non-positive keeps the default framing around `center`.
    void frame(const gp::math::Vector3<gp::Float32>& center, gp::Float32 radius) noexcept;

    /// @brief Computes the unit world-space forward look direction from `yaw` and `pitch`.
    /// @return Unit forward vector.
    [[nodiscard]] gp::math::Vector3<gp::Float32> getForward() const noexcept;

    /// @brief Computes the unit world-space right axis perpendicular to `getForward()` and world `+Y`.
    /// @return Unit right vector.
    [[nodiscard]] gp::math::Vector3<gp::Float32> getRight() const noexcept;

    /// @brief Computes the current orbit focus point (`position + getForward() * distance`).
    /// @return World-space focus pivot.
    [[nodiscard]] gp::math::Vector3<gp::Float32> getPivot() const noexcept;

    /// @brief Applies free-look, fly translation, pan, orbit, zoom, and speed adjustments from input.
    /// @param[in] input Input system polled this frame.
    /// @param[in] deltaSeconds Unscaled frame delta in seconds.
    /// @param[in] isKeyboardAllowed False while a UI text field owns the keyboard.
    /// @param[in] isMouseAllowed False while a non-viewport UI widget owns the mouse.
    void updateFromInput(
        const gp::hal::input::IInputSystem& input, gp::Float32 deltaSeconds, bool isKeyboardAllowed, bool isMouseAllowed
    ) noexcept;

    /// @brief World-space camera eye position in meters.
    gp::math::Vector3<gp::Float32> position{ 0.0f, 0.0f, 3.0f };

    /// @brief Horizontal look azimuth in radians.
    gp::Float32 yaw{ kDefaultYaw };

    /// @brief Vertical look pitch in radians (positive looks up, negative looks down).
    gp::Float32 pitch{ kDefaultPitch };

    /// @brief Distance in meters to the orbit focus pivot along `getForward()`.
    gp::Float32 distance{ kDefaultDistance };

    /// @brief Base free-fly translation speed in meters per second.
    gp::Float32 moveSpeed{ kDefaultMoveSpeed };

    /// @brief Vertical field of view in degrees.
    gp::Float32 fovDegrees{ kDefaultFovDegrees };

    /// @brief Far clip distance in meters, grown by `frame()` for large scenes.
    gp::Float32 farPlane{ 100.0f };

    /// @brief Orbit pivot restored by `reset()`.
    gp::math::Vector3<gp::Float32> homePivot{ 0.0f, 0.0f, 0.0f };

    /// @brief Orbit distance restored by `reset()`.
    gp::Float32 homeDistance{ kDefaultDistance };

    /// @brief Farthest orbit distance (at least `kMaxDistance`, more for large scenes).
    gp::Float32 maxDistance{ kMaxDistance };

    /// @brief Fly speed restored by `reset()`.
    gp::Float32 homeMoveSpeed{ kDefaultMoveSpeed };

    /// @brief True while right-mouse fly mode is actively held.
    bool isFlying{ false };
};

/// @brief Mutable state of the sandbox scene shared by the input, UI and renderer layers.
struct SandboxScene
{
    /// @brief Editor viewport camera (free-fly, pan, and orbit).
    ViewportCamera camera{};

    /// @brief Animation clock in seconds (scaled by `animationSpeed`) driving cube spin and light orbit.
    gp::Float32 elapsedTime{ 0.0f };

    /// @brief Multiplier applied to `elapsedTime` progression.
    gp::Float32 animationSpeed{ 1.0f };

    /// @brief True when wireframe rasterization is active (`Space` toggles).
    bool isWireframe{ false };

    /// @brief Whether the camera settings below fix the exposure instead of the light meter.
    bool usesCameraExposure{ false };

    /// @brief Aperture in f-stops, shutter time as `1 / x` seconds, and sensor sensitivity.
    gp::Float32 apertureFStop{ 4.0f };
    gp::Float32 shutterSpeed{ 60.0f };
    gp::Float32 iso{ 100.0f };

    /// @brief Deferred buffer shown in the viewport instead of the lit image (`Off`: normal output).
    gp::renderer::BufferVisualization bufferVisualization{ gp::renderer::BufferVisualization::Off };

    /// @brief RDG texture currently selected in the Render Graph panel for live fullscreen inspection (none = off).
    gp::Name debugInspectTexture{};

    /// @brief Version of `debugInspectTexture` shown (`name@version`); 0 shows its final contents.
    gp::UInt32 debugInspectVersion{ 0u };
};

}   // namespace gp::editor
