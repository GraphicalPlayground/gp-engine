// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "RDGModule.hpp"
#include "logging/LogEnums.hpp"
#include "modules/ModuleMacros.hpp"

namespace gp
{

GP_DEFINE_LOG_CATEGORY(LogRDG, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

}   // namespace gp

namespace gp::rdg
{

namespace
{

RDGModule* g_activeRDGModule = nullptr;

}   // namespace

RDGModule* RDGModule::get() noexcept
{
    return g_activeRDGModule;
}

RDGModule::~RDGModule() noexcept
{
    if (m_isInitialized)
    {
        onShutdownModule();
    }
}

bool RDGModule::onStartupModule() noexcept
{
    if (m_isInitialized)
    {
        return true;
    }

    m_isInitialized = true;
    g_activeRDGModule = this;
    return true;
}

void RDGModule::onShutdownModule() noexcept
{
    if (!m_isInitialized)
    {
        return;
    }

    if (g_activeRDGModule == this)
    {
        g_activeRDGModule = nullptr;
    }
    m_isInitialized = false;
}

bool RDGModule::supportsDynamicReloading() const noexcept
{
    return false;
}

gp::UInt64 RDGModule::getInterfaceTag() const noexcept
{
    return kInterfaceTag;
}

bool RDGModule::isInitialized() const noexcept
{
    return m_isInitialized;
}

}   // namespace gp::rdg

GP_IMPLEMENT_MODULE(gp::rdg::RDGModule, "rdg")
