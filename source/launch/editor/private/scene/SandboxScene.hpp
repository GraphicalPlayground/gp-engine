// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/Name.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "SceneRenderView.hpp"
#include <cstring>

namespace gp::hal::input
{
class IInputSystem;
}   // namespace gp::hal::input

namespace gp::editor
{

/// @brief Copies a row-major `gp::math::Matrix4x4F` into a column-major 16-float array matching HLSL `-Zpc` layout.
/// @param[in] matrix Source row-major matrix (`M * v` column-vector convention).
/// @param[out] outColumnMajor Destination column-major 16-float shader matrix.
inline void copyMatrixToColumnMajor(const gp::math::Matrix4x4F& matrix, gp::Float32 (&outColumnMajor)[16]) noexcept
{
    const gp::math::Matrix4x4F transposed = matrix.transposed();
    std::memcpy(outColumnMajor, transposed.data(), sizeof(outColumnMajor));
}

/// @brief Free-fly and orbit editor viewport camera (`+Y` up, right-handed, depth `[0, 1]`).
/// @details Supports full 6-DOF viewport navigation:
///          - **Right-mouse drag:** free-look yaw/pitch around the camera eye.
///          - **Right-mouse + `W/A/S/D` & `E/Q`:** fly forward/back, strafe, and ascend/descend (`Shift` boosts speed,
///            mouse wheel adjusts fly speed while right-mouse is held).
///          - **Middle-mouse drag:** pan in the camera's screen plane.
///          - **Left-mouse drag / Arrow keys:** orbit around the current focus target.
///          - **Mouse wheel:** dolly toward/away from the focus target.
///          - **`F` key:** reset camera back to the default framing around the world origin.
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
    static constexpr gp::Float32 kDefaultFovDegrees = 45.0f;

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

    /// @brief Restores the default framing around the world origin.
    void reset() noexcept;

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

    /// @brief Computes the combined view-projection matrix (right-handed, depth `[0, 1]`) and eye position.
    /// @param[in] aspectRatio Viewport width divided by height.
    /// @param[out] outEye Receives the world-space camera position (`x, y, z`).
    /// @return Row-major `projection * view` matrix.
    [[nodiscard]] gp::math::Matrix4x4F
        buildViewProjection(gp::Float32 aspectRatio, gp::Float32 (&outEye)[3]) const noexcept;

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

    /// @brief Deferred buffer shown in the viewport instead of the lit image (`Off`: normal output).
    gp::renderer::BufferVisualization bufferVisualization{ gp::renderer::BufferVisualization::Off };

    /// @brief RDG texture currently selected in the Render Graph panel for live fullscreen inspection (none = off).
    gp::Name debugInspectTexture{};
};

}   // namespace gp::editor
