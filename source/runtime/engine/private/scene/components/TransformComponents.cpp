// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/components/TransformComponents.hpp"

namespace gp::engine
{

LocalTransform makeLocalTransform(const math::Matrix3x4F& parentFromLocal) noexcept
{
    return LocalTransform{ simd::vqvFromMatrix(parentFromLocal.toSimd()) };
}

LocalTransform makeLookAtTransform(
    const math::Vector3<Float32>& eye, const math::Vector3<Float32>& target, const math::Vector3<Float32>& up
) noexcept
{
    // Columns: X = right, Y = up, Z = backward (the -Z axis looks at the target), translation = eye.
    const math::Vector3<Float32> forward = (target - eye).getSafeNormal();
    const math::Vector3<Float32> right = math::Vector3<Float32>::cross(forward, up).getSafeNormal();
    const math::Vector3<Float32> trueUp = math::Vector3<Float32>::cross(right, forward);
    const math::Matrix3x4F worldFromLocal(
        right.x, trueUp.x, -forward.x, eye.x, right.y, trueUp.y, -forward.y, eye.y, right.z, trueUp.z, -forward.z, eye.z
    );
    return makeLocalTransform(worldFromLocal);
}

}   // namespace gp::engine
