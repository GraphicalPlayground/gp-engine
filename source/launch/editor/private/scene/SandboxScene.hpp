// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "SceneRenderView.hpp"

namespace gp::hal::input
{
class IInputSystem;
}   // namespace gp::hal::input

namespace gp::editor
{

/// @brief Column-major 4x4 matrix matching the HLSL `-Zpc` / GLSL `mat4` memory layout.
struct OrbitMat4
{
    gp::Float32 m[16]{};
};

/// @brief Multiplies two column-major 4x4 matrices (`lhs * rhs`).
/// @param[in] lhs Left-hand matrix.
/// @param[in] rhs Right-hand matrix.
/// @return Product matrix `lhs * rhs`.
[[nodiscard]] OrbitMat4 multiplyMat4(const OrbitMat4& lhs, const OrbitMat4& rhs) noexcept;

/// @brief Inverts a general 4x4 matrix by cofactor expansion (adjugate / determinant).
/// @param[in] matrix Matrix to invert.
/// @param[out] outInverse Receives the inverse; untouched when @p matrix is singular.
/// @return True if the determinant was non-zero.
[[nodiscard]] bool invertMat4(const OrbitMat4& matrix, OrbitMat4& outInverse) noexcept;

/// @brief Builds a Y-axis rotation matrix.
/// @param[in] angleRadians Rotation angle in radians.
/// @return Column-major rotation matrix.
[[nodiscard]] OrbitMat4 makeRotationY(const gp::Float32 angleRadians) noexcept;

/// @brief Builds a translation + non-uniform scale matrix.
/// @param[in] tx World X translation.
/// @param[in] ty World Y translation.
/// @param[in] tz World Z translation.
/// @param[in] sx Scale along X.
/// @param[in] sy Scale along Y.
/// @param[in] sz Scale along Z.
/// @return Column-major TRS matrix.
[[nodiscard]] OrbitMat4 makeTranslationScale(
    const gp::Float32 tx,
    const gp::Float32 ty,
    const gp::Float32 tz,
    const gp::Float32 sx,
    const gp::Float32 sy,
    const gp::Float32 sz
) noexcept;

/// @brief Spherical orbit camera looking at the world origin (`+Y` up).
struct OrbitCamera
{
    /// @brief Default horizontal azimuth in radians.
    static constexpr gp::Float32 kDefaultYaw = 0.65f;

    /// @brief Default vertical elevation in radians.
    static constexpr gp::Float32 kDefaultPitch = 0.45f;

    /// @brief Default orbit radius.
    static constexpr gp::Float32 kDefaultDistance = 3.0f;

    /// @brief Closest allowed orbit radius.
    static constexpr gp::Float32 kMinDistance = 1.5f;

    /// @brief Farthest allowed orbit radius.
    static constexpr gp::Float32 kMaxDistance = 12.0f;

    /// @brief Pitch limit (just under 85 degrees) keeping the look-at basis away from the `+Y` singularity.
    static constexpr gp::Float32 kMaxPitch = 1.48f;

    /// @brief Restores the default framing.
    void reset() noexcept;

    /// @brief Applies arrow-key orbit, left-drag orbit and wheel zoom, then clamps pitch and distance.
    /// @param[in] input Input system polled this frame.
    /// @param[in] deltaSeconds Unscaled frame delta in seconds.
    /// @param[in] isKeyboardAllowed False while the UI owns the keyboard.
    /// @param[in] isMouseAllowed False while the UI owns the mouse.
    void updateFromInput(
        const gp::hal::input::IInputSystem& input,
        const gp::Float32 deltaSeconds,
        const bool isKeyboardAllowed,
        const bool isMouseAllowed
    ) noexcept;

    /// @brief Computes the combined view-projection matrix (right-handed, depth `[0, 1]`) and eye position.
    /// @param[in] aspectRatio Viewport width divided by height.
    /// @param[out] outEye Receives the world-space camera position (`x, y, z`).
    /// @return Column-major `projection * view` matrix.
    [[nodiscard]] OrbitMat4 buildViewProjection(const gp::Float32 aspectRatio, gp::Float32 (&outEye)[3]) const noexcept;

    /// @brief Horizontal azimuth in radians.
    gp::Float32 yaw{ kDefaultYaw };

    /// @brief Vertical elevation in radians.
    gp::Float32 pitch{ kDefaultPitch };

    /// @brief Orbit radius from the origin.
    gp::Float32 distance{ kDefaultDistance };
};

/// @brief Mutable state of the sandbox scene shared by the input, UI and renderer layers.
struct SandboxScene
{
    /// @brief Orbit camera framing the cube.
    OrbitCamera camera{};

    /// @brief Animation clock in seconds (scaled by `animationSpeed`) driving cube spin and light orbit.
    gp::Float32 elapsedTime{ 0.0f };

    /// @brief Multiplier applied to `elapsedTime` progression.
    gp::Float32 animationSpeed{ 1.0f };

    /// @brief True when wireframe rasterization is active (`Space` toggles).
    bool isWireframe{ false };

    /// @brief Deferred buffer shown in the viewport instead of the lit image (`Off`: normal output).
    gp::renderer::BufferVisualization bufferVisualization{ gp::renderer::BufferVisualization::Off };
};

}   // namespace gp::editor
