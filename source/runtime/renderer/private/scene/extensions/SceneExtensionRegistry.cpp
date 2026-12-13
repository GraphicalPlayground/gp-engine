// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/extensions/SceneExtensionRegistry.hpp"
#include "scene/extensions/SceneExtension.hpp"

namespace gp::renderer
{

bool SceneExtensionRegistry::registerExtension(ISceneExtension& extension) noexcept
{
    if (contains(extension))
    {
        return false;
    }
    m_extensions.pushBack(&extension);
    return true;
}

bool SceneExtensionRegistry::unregisterExtension(const ISceneExtension& extension) noexcept
{
    for (gp::USize i = 0u; i < m_extensions.size(); ++i)
    {
        if (m_extensions[i] == &extension)
        {
            // Ordered removal: later extensions may read what earlier ones publish.
            m_extensions.removeAt(i);
            return true;
        }
    }
    return false;
}

bool SceneExtensionRegistry::contains(const ISceneExtension& extension) const noexcept
{
    for (const ISceneExtension* const registered: m_extensions)
    {
        if (registered == &extension)
        {
            return true;
        }
    }
    return false;
}

UInt32 SceneExtensionRegistry::getCount() const noexcept
{
    return static_cast<UInt32>(m_extensions.size());
}

void SceneExtensionRegistry::onSceneUpdate(
    const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene
) noexcept
{
    for (ISceneExtension* const extension: m_extensions)
    {
        extension->onSceneUpdate(scene, resources, gpuScene);
    }
}

void SceneExtensionRegistry::preRender(
    gp::rdg::RDGBuilder& builder, const gp::ConstVectorView<RenderView> views
) noexcept
{
    for (ISceneExtension* const extension: m_extensions)
    {
        extension->preRender(builder, views);
    }
}

void SceneExtensionRegistry::postRender(gp::rdg::RDGBuilder& builder) noexcept
{
    for (ISceneExtension* const extension: m_extensions)
    {
        extension->postRender(builder);
    }
}

void SceneExtensionRegistry::release() noexcept
{
    for (ISceneExtension* const extension: m_extensions)
    {
        extension->release();
    }
}

}   // namespace gp::renderer
