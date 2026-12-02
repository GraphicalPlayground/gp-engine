// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "Renderer.hpp"
#include "logging/LogEnums.hpp"
#include "modules/ModuleMacros.hpp"

namespace gp
{

GP_DEFINE_LOG_CATEGORY(LogRenderer, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

}   // namespace gp

namespace gp::renderer
{

RendererModule::~RendererModule() noexcept
{
    if (m_isInitialized)
    {
        onShutdownModule();
    }
}

bool RendererModule::onStartupModule() noexcept
{
    if (m_isInitialized)
    {
        return true;
    }

    m_isInitialized = true;
    return true;
}

void RendererModule::onShutdownModule() noexcept
{
    if (!m_isInitialized)
    {
        return;
    }

    m_isInitialized = false;
}

bool RendererModule::supportsDynamicReloading() const noexcept
{
    return true;
}

gp::UInt64 RendererModule::getInterfaceTag() const noexcept
{
    return kInterfaceTag;
}

bool RendererModule::isInitialized() const noexcept
{
    return m_isInitialized;
}

}   // namespace gp::renderer

GP_IMPLEMENT_MODULE(gp::renderer::RendererModule, "renderer")
