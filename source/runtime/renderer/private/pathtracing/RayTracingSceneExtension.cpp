// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "pathtracing/RayTracingSceneExtension.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "scene/GpuScene.hpp"
#include "scene/RayTracingSceneManager.hpp"

namespace gp::renderer
{

RayTracingSceneExtension::RayTracingSceneExtension() noexcept = default;

RayTracingSceneExtension::~RayTracingSceneExtension() noexcept
{
    release();
}

void RayTracingSceneExtension::setEnabled(const bool isEnabled) noexcept
{
    m_isEnabled = isEnabled;
}

bool RayTracingSceneExtension::isEnabled() const noexcept
{
    return m_isEnabled;
}

void RayTracingSceneExtension::onSceneUpdate(
    const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene
) noexcept
{
    m_isSynced = false;
    if (!m_isEnabled || gpuScene.getInstanceCount() == 0u)
    {
        return;
    }
    if (!m_sceneManager)
    {
        m_sceneManager = gp::makeUnique<RayTracingSceneManager>();
    }
    m_isSynced = m_sceneManager->syncFromScene(scene, gpuScene, resources, gp::rhi::command::getImmediateCommandList());
}

void RayTracingSceneExtension::release() noexcept
{
    if (m_sceneManager)
    {
        m_sceneManager->release();
        m_sceneManager.reset();
    }
    m_isSynced = false;
}

bool RayTracingSceneExtension::isTlasReady() const noexcept
{
    return m_isSynced && getTlasBindlessIndex() != kInvalidBindlessIndex;
}

UInt32 RayTracingSceneExtension::getTlasBindlessIndex() const noexcept
{
    return m_sceneManager ? m_sceneManager->getTlasBindlessIndex() : kInvalidBindlessIndex;
}

gp::rhi::resource::Buffer* RayTracingSceneExtension::getHitInstanceBuffer() const noexcept
{
    return (m_sceneManager != nullptr) ? m_sceneManager->getHitInstanceBuffer() : nullptr;
}

const RayTracingSceneManager* RayTracingSceneExtension::getSceneManager() const noexcept
{
    return m_sceneManager.get();
}

}   // namespace gp::renderer
