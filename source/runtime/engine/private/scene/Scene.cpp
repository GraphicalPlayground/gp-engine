// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/Scene.hpp"
#include "query/ChunkView.hpp"
#include "query/QueryDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/RenderView.hpp"

namespace gp::engine
{

Scene::Scene(renderer::RenderScene& renderScene) noexcept
    : m_transforms(m_world)
    , m_renderSync(m_world, renderScene)
    , m_cameras(m_world)
{}

void Scene::setJobSystem(gp::thread::JobSystem* const jobSystem) noexcept
{
    m_transforms.setJobSystem(jobSystem);
    m_renderSync.setJobSystem(jobSystem);
}

void Scene::update(const Float32 aspectRatio, renderer::RenderView& outView) noexcept
{
    m_transforms.update();
    m_renderSync.update();
    static_cast<void>(m_cameras.update(aspectRatio, outView));
    m_world.incrementVersion();
}

math::Aabb Scene::computeMeshBounds(const renderer::GpuResourceManager& resources) noexcept
{
    math::Aabb bounds{};
    m_world.query<ecs::With<const StaticMeshComponent, const WorldTransform>>().forEachChunk(
        [&resources, &bounds](ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<StaticMeshComponent> meshes = chunk.read<StaticMeshComponent>();
        const gp::ConstVectorView<WorldTransform> worlds = chunk.read<WorldTransform>();
        for (UInt32 row = 0u; row < chunk.getCount(); ++row)
        {
            const math::Aabb local = resources.getMesh(meshes[row].mesh).layout.bounds.toAabb();
            if (!local.isEmpty())
            {
                bounds.merge(local.transform(worlds[row].worldFromLocal.toSimd()));
            }
        }
    }
    );
    return bounds;
}

}   // namespace gp::engine
