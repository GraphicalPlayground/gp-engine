// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "SandboxScene.hpp"
#include "input/IInputSystem.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Constants.hpp"
#include <cmath>

namespace gp::editor
{

namespace
{

constexpr gp::math::Vector3<gp::Float32> kWorldUp{ 0.0f, 1.0f, 0.0f };

}   // namespace

void ViewportCamera::reset() noexcept
{
    yaw = kDefaultYaw;
    pitch = kDefaultPitch;
    distance = kDefaultDistance;
    moveSpeed = kDefaultMoveSpeed;
    fovDegrees = kDefaultFovDegrees;
    isFlying = false;
    position = -getForward() * distance;
}

gp::math::Vector3<gp::Float32> ViewportCamera::getForward() const noexcept
{
    const gp::Float32 cosPitch = std::cos(pitch);
    return gp::math::Vector3<gp::Float32>(cosPitch * std::sin(yaw), std::sin(pitch), cosPitch * std::cos(yaw))
        .getSafeNormal();
}

gp::math::Vector3<gp::Float32> ViewportCamera::getRight() const noexcept
{
    return gp::math::Vector3<gp::Float32>::cross(getForward(), kWorldUp).getSafeNormal();
}

gp::math::Vector3<gp::Float32> ViewportCamera::getPivot() const noexcept
{
    return position + getForward() * distance;
}

void ViewportCamera::updateFromInput(
    const gp::hal::input::IInputSystem& input,
    const gp::Float32 deltaSeconds,
    const bool isKeyboardAllowed,
    const bool isMouseAllowed
) noexcept
{
    constexpr gp::Float32 kKeyOrbitSpeed = 1.8f;
    constexpr gp::Float32 kLookSensitivity = 0.0055f;
    constexpr gp::Float32 kOrbitSensitivity = 0.0075f;
    constexpr gp::Float32 kPanScale = 0.0018f;
    constexpr gp::Float32 kWheelZoomFactor = 0.88f;
    constexpr gp::Float32 kWheelSpeedFactor = 1.18f;
    constexpr gp::Float32 kBoostMultiplier = 2.5f;

    const gp::hal::input::IMouse& mouse = input.getMouse();
    const bool rmbDown = isMouseAllowed && mouse.isButtonDown(gp::hal::input::MouseButton::Right);
    const bool mmbDown = isMouseAllowed && mouse.isButtonDown(gp::hal::input::MouseButton::Middle);
    const bool lmbDown = isMouseAllowed && mouse.isButtonDown(gp::hal::input::MouseButton::Left);
    isFlying = rmbDown;

    if (rmbDown)
    {
        // Free-look rotation around the camera eye.
        const gp::hal::input::Stick2D mouseDelta = mouse.getDelta();
        yaw -= mouseDelta.x * kLookSensitivity;
        pitch -= mouseDelta.y * kLookSensitivity;
        pitch = gp::math::clamp(pitch, -kMaxPitch, kMaxPitch);

        // Mouse wheel adjusts fly speed while right-mouse is held.
        const gp::hal::input::Stick2D wheelDelta = mouse.getWheelDelta();
        if (wheelDelta.y != 0.0f)
        {
            const gp::Float32 factor = std::pow(kWheelSpeedFactor, wheelDelta.y);
            moveSpeed = gp::math::clamp(moveSpeed * factor, kMinMoveSpeed, kMaxMoveSpeed);
        }

        // First-person translation: W/S forward/back, A/D strafe, E/Q world up/down, Shift boost.
        if (isKeyboardAllowed)
        {
            const gp::math::Vector3<gp::Float32> forward = getForward();
            const gp::math::Vector3<gp::Float32> right = getRight();
            gp::math::Vector3<gp::Float32> moveDir = gp::math::Vector3<gp::Float32>::zero();

            if (input.isScancodeDown(gp::hal::input::Scancode::W))
            {
                moveDir += forward;
            }
            if (input.isScancodeDown(gp::hal::input::Scancode::S))
            {
                moveDir -= forward;
            }
            if (input.isScancodeDown(gp::hal::input::Scancode::D))
            {
                moveDir += right;
            }
            if (input.isScancodeDown(gp::hal::input::Scancode::A))
            {
                moveDir -= right;
            }
            if (input.isScancodeDown(gp::hal::input::Scancode::E))
            {
                moveDir += kWorldUp;
            }
            if (input.isScancodeDown(gp::hal::input::Scancode::Q))
            {
                moveDir -= kWorldUp;
            }

            const gp::Float32 lenSq = moveDir.lengthSquared();
            if (lenSq > 1e-6f)
            {
                const bool isBoost = input.isScancodeDown(gp::hal::input::Scancode::LeftShift) ||
                                     input.isScancodeDown(gp::hal::input::Scancode::RightShift);
                const gp::Float32 speed = moveSpeed * (isBoost ? kBoostMultiplier : 1.0f);
                position += (moveDir / gp::math::sqrt(lenSq)) * (speed * deltaSeconds);
            }
        }
        return;
    }

    // Track the focus pivot so orbit, pan, and dolly stay anchored seamlessly after flying.
    gp::math::Vector3<gp::Float32> pivot = getPivot();
    bool updatePositionFromPivot = false;

    if (isKeyboardAllowed)
    {
        if (input.wasScancodeJustPressed(gp::hal::input::Scancode::F))
        {
            reset();
            return;
        }
        if (input.isScancodeDown(gp::hal::input::Scancode::Left))
        {
            yaw -= kKeyOrbitSpeed * deltaSeconds;
            updatePositionFromPivot = true;
        }
        if (input.isScancodeDown(gp::hal::input::Scancode::Right))
        {
            yaw += kKeyOrbitSpeed * deltaSeconds;
            updatePositionFromPivot = true;
        }
        if (input.isScancodeDown(gp::hal::input::Scancode::Up))
        {
            pitch -= kKeyOrbitSpeed * deltaSeconds;
            updatePositionFromPivot = true;
        }
        if (input.isScancodeDown(gp::hal::input::Scancode::Down))
        {
            pitch += kKeyOrbitSpeed * deltaSeconds;
            updatePositionFromPivot = true;
        }
    }

    if (isMouseAllowed)
    {
        const gp::hal::input::Stick2D mouseDelta = mouse.getDelta();
        if (mmbDown)
        {
            // Screen-plane pan scales with orbit distance so panning feels consistent near and far.
            const gp::math::Vector3<gp::Float32> right = getRight();
            const gp::math::Vector3<gp::Float32> up = gp::math::Vector3<gp::Float32>::cross(right, getForward());
            const gp::Float32 panStep = distance * kPanScale;
            const gp::math::Vector3<gp::Float32> offset = (-right * mouseDelta.x + up * mouseDelta.y) * panStep;
            position += offset;
            pivot += offset;
        }
        else if (lmbDown)
        {
            yaw -= mouseDelta.x * kOrbitSensitivity;
            pitch -= mouseDelta.y * kOrbitSensitivity;
            updatePositionFromPivot = true;
        }

        const gp::hal::input::Stick2D wheelDelta = mouse.getWheelDelta();
        if (wheelDelta.y != 0.0f)
        {
            distance = gp::math::clamp(distance * std::pow(kWheelZoomFactor, wheelDelta.y), kMinDistance, kMaxDistance);
            updatePositionFromPivot = true;
        }
    }

    pitch = gp::math::clamp(pitch, -kMaxPitch, kMaxPitch);
    distance = gp::math::clamp(distance, kMinDistance, kMaxDistance);
    if (updatePositionFromPivot)
    {
        position = pivot - getForward() * distance;
    }
}

gp::math::Matrix4x4F
    ViewportCamera::buildViewProjection(const gp::Float32 aspectRatio, gp::Float32 (&outEye)[3]) const noexcept
{
    outEye[0] = position.x;
    outEye[1] = position.y;
    outEye[2] = position.z;

    const gp::math::Vector3<gp::Float32> target = position + getForward();
    const gp::math::Matrix4x4F view = gp::math::Matrix4x4F::lookAtRH(position, target, kWorldUp);
    const gp::Float32 fovRadians =
        gp::math::clamp(fovDegrees, 20.0f, 120.0f) * (gp::math::Constants<gp::Float32>::pi / 180.0f);
    const gp::math::Matrix4x4F proj = gp::math::Matrix4x4F::perspectiveRH(fovRadians, aspectRatio, 0.1f, 100.0f);
    return proj * view;
}

}   // namespace gp::editor
