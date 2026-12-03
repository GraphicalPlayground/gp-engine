// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "SandboxScene.hpp"
#include "input/IInputSystem.hpp"
#include "maths/base/Arithmetic.hpp"
#include <cmath>

namespace gp::editor
{

namespace
{

/// @brief Builds a right-handed perspective projection matrix mapping depth to `[0, 1]`.
/// @param[in] fovYRadians Vertical field of view in radians.
/// @param[in] aspectRatio Viewport width divided by height.
/// @param[in] nearPlane Near clip plane distance (`> 0`).
/// @param[in] farPlane Far clip plane distance (`> nearPlane`).
/// @return Column-major perspective projection matrix.
[[nodiscard]] OrbitMat4 makePerspectiveZeroToOne(
    const gp::Float32 fovYRadians,
    const gp::Float32 aspectRatio,
    const gp::Float32 nearPlane,
    const gp::Float32 farPlane
) noexcept
{
    const gp::Float32 f = 1.0f / std::tan(fovYRadians * 0.5f);
    const gp::Float32 invDepthRange = 1.0f / (nearPlane - farPlane);

    OrbitMat4 out{};
    out.m[0] = f / aspectRatio;
    out.m[5] = f;
    out.m[10] = farPlane * invDepthRange;
    out.m[11] = -1.0f;
    out.m[14] = (nearPlane * farPlane) * invDepthRange;
    return out;
}

/// @brief Builds a right-handed look-at view matrix toward `(0, 0, 0)` with `+Y` up.
/// @param[in] eyeX Camera X position.
/// @param[in] eyeY Camera Y position.
/// @param[in] eyeZ Camera Z position.
/// @return Column-major view matrix.
[[nodiscard]] OrbitMat4
    makeLookAtOrigin(const gp::Float32 eyeX, const gp::Float32 eyeY, const gp::Float32 eyeZ) noexcept
{
    const gp::Float32 fLen = gp::math::sqrt(eyeX * eyeX + eyeY * eyeY + eyeZ * eyeZ);
    const gp::Float32 fx = -eyeX / fLen;
    const gp::Float32 fy = -eyeY / fLen;
    const gp::Float32 fz = -eyeZ / fLen;

    const gp::Float32 sxRaw = -fz;
    const gp::Float32 szRaw = fx;
    const gp::Float32 sLen = gp::math::sqrt(sxRaw * sxRaw + szRaw * szRaw);
    const gp::Float32 sx = (sLen > 1e-6f) ? (sxRaw / sLen) : 1.0f;
    const gp::Float32 sy = 0.0f;
    const gp::Float32 sz = (sLen > 1e-6f) ? (szRaw / sLen) : 0.0f;

    const gp::Float32 ux = sy * fz - sz * fy;
    const gp::Float32 uy = sz * fx - sx * fz;
    const gp::Float32 uz = sx * fy - sy * fx;

    OrbitMat4 out{};
    out.m[0] = sx;
    out.m[4] = sy;
    out.m[8] = sz;
    out.m[12] = -(sx * eyeX + sy * eyeY + sz * eyeZ);

    out.m[1] = ux;
    out.m[5] = uy;
    out.m[9] = uz;
    out.m[13] = -(ux * eyeX + uy * eyeY + uz * eyeZ);

    out.m[2] = -fx;
    out.m[6] = -fy;
    out.m[10] = -fz;
    out.m[14] = (fx * eyeX + fy * eyeY + fz * eyeZ);

    out.m[15] = 1.0f;
    return out;
}

}   // namespace

OrbitMat4 multiplyMat4(const OrbitMat4& lhs, const OrbitMat4& rhs) noexcept
{
    OrbitMat4 out{};
    for (gp::UInt32 col = 0u; col < 4u; ++col)
    {
        for (gp::UInt32 row = 0u; row < 4u; ++row)
        {
            gp::Float32 sum = 0.0f;
            for (gp::UInt32 k = 0u; k < 4u; ++k)
            {
                sum += lhs.m[k * 4u + row] * rhs.m[col * 4u + k];
            }
            out.m[col * 4u + row] = sum;
        }
    }
    return out;
}

bool invertMat4(const OrbitMat4& matrix, OrbitMat4& outInverse) noexcept
{
    // Layout-agnostic: inverse(M^T) = inverse(M)^T, so the same expansion serves row- and column-major storage.
    const gp::Float32* const m = matrix.m;
    gp::Float32 inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
             m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
             m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
             m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
              m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
             m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
             m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
             m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
              m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
             m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] -
             m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
              m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
              m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] -
             m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
             m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
              m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] -
              m[8] * m[2] * m[5];

    const gp::Float32 determinant = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (determinant == 0.0f)
    {
        return false;
    }
    const gp::Float32 inverseDeterminant = 1.0f / determinant;
    for (gp::UInt32 i = 0u; i < 16u; ++i)
    {
        outInverse.m[i] = inv[i] * inverseDeterminant;
    }
    return true;
}

OrbitMat4 makeRotationY(const gp::Float32 angleRadians) noexcept
{
    const gp::Float32 c = std::cos(angleRadians);
    const gp::Float32 s = std::sin(angleRadians);
    OrbitMat4 out{};
    out.m[0] = c;
    out.m[2] = -s;
    out.m[5] = 1.0f;
    out.m[8] = s;
    out.m[10] = c;
    out.m[15] = 1.0f;
    return out;
}

OrbitMat4 makeTranslationScale(
    const gp::Float32 tx,
    const gp::Float32 ty,
    const gp::Float32 tz,
    const gp::Float32 sx,
    const gp::Float32 sy,
    const gp::Float32 sz
) noexcept
{
    OrbitMat4 out{};
    out.m[0] = sx;
    out.m[5] = sy;
    out.m[10] = sz;
    out.m[12] = tx;
    out.m[13] = ty;
    out.m[14] = tz;
    out.m[15] = 1.0f;
    return out;
}

void OrbitCamera::reset() noexcept
{
    yaw = kDefaultYaw;
    pitch = kDefaultPitch;
    distance = kDefaultDistance;
}

void OrbitCamera::updateFromInput(
    const gp::hal::input::IInputSystem& input,
    const gp::Float32 deltaSeconds,
    const bool isKeyboardAllowed,
    const bool isMouseAllowed
) noexcept
{
    constexpr gp::Float32 kKeyOrbitSpeed = 1.8f;
    constexpr gp::Float32 kMouseSensitivity = 0.008f;
    constexpr gp::Float32 kWheelZoomSpeed = 0.35f;

    if (isKeyboardAllowed)
    {
        if (input.isScancodeDown(gp::hal::input::Scancode::Left))
        {
            yaw -= kKeyOrbitSpeed * deltaSeconds;
        }
        if (input.isScancodeDown(gp::hal::input::Scancode::Right))
        {
            yaw += kKeyOrbitSpeed * deltaSeconds;
        }
        if (input.isScancodeDown(gp::hal::input::Scancode::Up))
        {
            pitch += kKeyOrbitSpeed * deltaSeconds;
        }
        if (input.isScancodeDown(gp::hal::input::Scancode::Down))
        {
            pitch -= kKeyOrbitSpeed * deltaSeconds;
        }
    }

    if (isMouseAllowed)
    {
        const gp::hal::input::IMouse& mouse = input.getMouse();
        if (mouse.isButtonDown(gp::hal::input::MouseButton::Left))
        {
            const gp::hal::input::Stick2D mouseDelta = mouse.getDelta();
            yaw -= mouseDelta.x * kMouseSensitivity;
            pitch += mouseDelta.y * kMouseSensitivity;
        }

        const gp::hal::input::Stick2D wheelDelta = mouse.getWheelDelta();
        if (wheelDelta.y != 0.0f)
        {
            distance -= wheelDelta.y * kWheelZoomSpeed;
        }
    }

    pitch = gp::math::clamp(pitch, -kMaxPitch, kMaxPitch);
    distance = gp::math::clamp(distance, kMinDistance, kMaxDistance);
}

OrbitMat4 OrbitCamera::buildViewProjection(const gp::Float32 aspectRatio, gp::Float32 (&outEye)[3]) const noexcept
{
    const gp::Float32 cosPitch = std::cos(pitch);
    outEye[0] = distance * cosPitch * std::sin(yaw);
    outEye[1] = distance * std::sin(pitch);
    outEye[2] = distance * cosPitch * std::cos(yaw);

    const OrbitMat4 view = makeLookAtOrigin(outEye[0], outEye[1], outEye[2]);
    const OrbitMat4 proj = makePerspectiveZeroToOne(0.78539816f, aspectRatio, 0.1f, 100.0f);
    return multiplyMat4(proj, view);
}

}   // namespace gp::editor
