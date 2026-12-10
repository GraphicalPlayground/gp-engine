// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/systems/CameraSystem.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/Memory.hpp"
#include "query/ChunkView.hpp"
#include "query/QueryDesc.hpp"
#include "scene/components/CameraComponent.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/RenderView.hpp"
#include "world/World.hpp"

namespace gp::engine
{

namespace
{

/// @brief Copies a row-major matrix into the column-major layout `RenderView` stores.
/// @param[in] matrix Source.
/// @param[out] outColumnMajor Destination.
void copyToColumnMajor(const math::Matrix4x4F& matrix, Float32 (&outColumnMajor)[16]) noexcept
{
    const math::Matrix4x4F transposed = matrix.transposed();
    gp::memory::copyMemory(outColumnMajor, transposed.data(), sizeof(outColumnMajor));
}

}   // namespace

CameraSystem::CameraSystem(ecs::World& world) noexcept
    : m_cameras(world.query<ecs::With<const CameraComponent, const WorldTransform>>())
{}

bool CameraSystem::update(const Float32 aspectRatio, renderer::RenderView& outView) noexcept
{
    const CameraComponent* camera = nullptr;
    const WorldTransform* world = nullptr;
    m_cameras.forEachChunk(
        [&camera, &world](ecs::ChunkView& chunk) -> void
    {
        if (camera == nullptr)
        {
            camera = &chunk.read<CameraComponent>()[0];
            world = &chunk.read<WorldTransform>()[0];
        }
    }
    );
    if (camera == nullptr)
    {
        return false;
    }

    // Columns of `worldFromLocal`: 1 = up, 2 = backward (the camera looks down -Z), 3 = position.
    const math::Matrix3x4F& m = world->worldFromLocal;
    const math::Vector3<Float32> eye{ m.m03, m.m13, m.m23 };
    const math::Vector3<Float32> forward{ -m.m02, -m.m12, -m.m22 };
    const math::Vector3<Float32> up{ m.m01, m.m11, m.m21 };
    const math::Matrix4x4F viewFromWorld = math::Matrix4x4F::lookAtRH(eye, eye + forward, up);
    const math::Matrix4x4F clipFromView = math::Matrix4x4F::perspectiveReverseZRH(
        camera->verticalFovRadians, aspectRatio, camera->nearPlane, camera->farPlane
    );

    copyToColumnMajor(viewFromWorld, outView.viewFromWorld);
    copyToColumnMajor(clipFromView, outView.clipFromView);
    gp::memory::copyMemory(outView.prevClipFromWorld, m_prevClipFromWorld, sizeof(outView.prevClipFromWorld));
    outView.hasPrevClipFromWorld = m_hasPrevClipFromWorld;
    copyToColumnMajor(clipFromView * viewFromWorld, m_prevClipFromWorld);
    m_hasPrevClipFromWorld = true;
    outView.cameraPosition[0] = eye.x;
    outView.cameraPosition[1] = eye.y;
    outView.cameraPosition[2] = eye.z;
    outView.nearPlane = camera->nearPlane;
    outView.farPlane = camera->farPlane;
    return true;
}

}   // namespace gp::engine
