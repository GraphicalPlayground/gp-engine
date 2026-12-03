// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "Application.hpp"
#include "commands/CommandListExecutor.hpp"
#include "containers/strings/FixedString.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "logging/LogMacros.hpp"
#include "modules/ModuleEnums.hpp"
#include "modules/ModuleManager.hpp"
#include "platforms/base/system/Time.hpp"
#include "window/IWindow.hpp"

namespace gp
{

rhi::DynamicRHI* Application::getDynamicRHI() noexcept
{
    return rhi::getDynamicRHI();
}

bool Application::isRHIInitialized() noexcept
{
    return rhi::hasValidDynamicRHI() && rhi::getRHIGlobals().isRHIInitialized;
}

gp::StringView Application::getLoadedRHIModuleName() noexcept
{
    return rhi::getLoadedRHIModuleName();
}

bool Application::initializeRHIInternal() noexcept
{
    if (!m_desc.enableRHI)
    {
        m_ownsRHIInitialization = false;
        return true;
    }

    // Preserve a pre-initialized DynamicRHI if the host or test harness initialized RHI before Application::run().
    if (rhi::hasValidDynamicRHI())
    {
        m_ownsRHIInitialization = false;
        return true;
    }

    if (!rhi::rhiInit(m_desc.rhi, modules::ModuleManager::get())) [[unlikely]]
    {
        GP_LOG_ERROR(LogApplication, "Failed to initialize RHI backend during Application bootstrap.");
        m_ownsRHIInitialization = false;
        return false;
    }

    rhi::rhiPostInit();
    m_ownsRHIInitialization = true;
    // Stopped by `rhiExit()`.
    if (m_desc.dedicatedRHIThread)
    {
        if (rhi::command::getCommandListExecutor().startRHIThread())
        {
            GP_LOG_INFO(LogApplication, "RHI thread started: commands are translated off the render thread.");
        }
        else
        {
            GP_LOG_WARNING(
                LogApplication, "Could not start the RHI thread; commands are translated on the render thread."
            );
        }
    }

    rhi::DynamicRHI* const activeRHI = rhi::getDynamicRHI();
    GP_LOG_INFO(
        LogApplication,
        "RHI Ready: backend='{}' module='{}' featureLevel='{}' nullRHI={}.",
        (activeRHI != nullptr) ? activeRHI->getName() : gp::StringView("None"),
        rhi::getLoadedRHIModuleName(),
        rhi::getFeatureLevelName(rhi::getRHIGlobals().maxSupportedFeatureLevel),
        rhi::getRHIGlobals().usingNullRHI
    );
    return true;
}

void Application::shutdownRHIInternal() noexcept
{
    if (!m_ownsRHIInitialization)
    {
        return;
    }

    gp::FixedString<127> activeModuleName{};
    activeModuleName.assign(rhi::getLoadedRHIModuleName());
    GP_LOG_INFO(LogApplication, "Shutting down RHI backend '{}'...", activeModuleName.view());
    rhi::rhiExit();
    m_ownsRHIInitialization = false;

    if (!m_desc.enableModuleSystem && m_desc.unloadModulesOnShutdown && !activeModuleName.isEmpty())
    {
        (void)modules::ModuleManager::get().unloadModule(activeModuleName.view(), modules::ModuleShutdownPhase::Exit);
    }
}

bool Application::initializeRDGInternal() noexcept
{
    if (!isRHIInitialized())
    {
        return true;
    }

    rdg::RDGHostDesc hostDesc{};
    if (m_mainWindow.isValid())
    {
        // The RHI reads the handle through a pointer, so it lives in a member rather than on this stack frame.
        m_nativeWindowHandle = m_mainWindow->getNativeHandle();
        const hal::Extent2D size = m_mainWindow->getFramebufferSize();
        m_rdgViewportWidth = (size.width > 0u) ? size.width : 1u;
        m_rdgViewportHeight = (size.height > 0u) ? size.height : 1u;
        m_isRDGViewportFullscreen = m_mainWindow->isFullscreen();
        hostDesc.windowHandle = &m_nativeWindowHandle;
        hostDesc.width = m_rdgViewportWidth;
        hostDesc.height = m_rdgViewportHeight;
        hostDesc.isFullscreen = m_isRDGViewportFullscreen;
    }
    else
    {
        hostDesc.createViewport = false;
    }

    if (!m_rdgHost.initialize(hostDesc)) [[unlikely]]
    {
        GP_LOG_ERROR(LogApplication, "Failed to initialize the RDG host (swapchain or frame arenas).");
        return false;
    }

    GP_LOG_INFO(
        LogApplication,
        "RDG Host Ready: {}x{} ({}).",
        m_rdgViewportWidth,
        m_rdgViewportHeight,
        hostDesc.createViewport ? "swapchain" : "headless"
    );
    return true;
}

void Application::renderRDGFrameInternal(const ApplicationFrameContext& frameContext) noexcept
{
    // Shader swaps and swapchain resizes only happen between frames.
    (void)m_rdgHost.tickHotReload(platform::Time::nowNanoseconds());

    bool lockToVsync = false;
    if (m_mainWindow.isValid())
    {
        const hal::Extent2D size = m_mainWindow->getFramebufferSize();
        if (size.width == 0u || size.height == 0u)
        {
            return;
        }

        const bool isFullscreen = m_mainWindow->isFullscreen();
        if (size.width != m_rdgViewportWidth || size.height != m_rdgViewportHeight ||
            isFullscreen != m_isRDGViewportFullscreen)
        {
            m_rdgHost.resizeViewport(size.width, size.height, isFullscreen);
            m_rdgViewportWidth = size.width;
            m_rdgViewportHeight = size.height;
            m_isRDGViewportFullscreen = isFullscreen;
        }
        lockToVsync = m_mainWindow->isVSyncEnabled();
    }

    rdg::RDGBuilder& builder = m_rdgHost.beginFrame();
    onBuildRDG(builder, m_rdgHost.getBackBuffer(), frameContext);
    (void)m_rdgHost.endFrame(m_jobSystem.isInitialized() ? &m_jobSystem : nullptr, true, lockToVsync);
}

}   // namespace gp
