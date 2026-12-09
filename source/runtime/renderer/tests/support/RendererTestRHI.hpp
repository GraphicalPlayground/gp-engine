// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "device/DynamicRHI.hpp"
#include "device/IDynamicRHIModule.hpp"
#include "device/RHIGlobals.hpp"           // IWYU pragma: export
#include "device/RHIModuleDiscovery.hpp"   // IWYU pragma: export
#include "modules/ModuleManager.hpp"
#include "validation/ValidationRHI.hpp"
#include "validation/ValidationTypes.hpp"

namespace gp::renderer::tests
{

/// @brief Module name of the Vulkan backend, loaded on demand by the renderer contract tests.
inline constexpr gp::StringView kVulkanRHIModuleName = "rhi/vulkan";

/// @brief Sets a console variable and publishes it to the render-thread snapshot RDG compiles against.
/// @param[in] name Console variable name.
/// @param[in] value New value, parsed from text.
inline void setConsoleVariable(const gp::StringView name, const gp::StringView value) noexcept
{
    gp::console::IConsoleVariable* const variable = gp::console::IConsoleManager::get().findConsoleVariable(name);
    if (variable != nullptr)
    {
        static_cast<void>(variable->setFromString(value));
    }
    static_cast<void>(gp::console::IConsoleManager::get().syncRenderThreadValues());
}

/// @brief Boots one RHI backend wrapped in `ValidationRHI` for the duration of a test, and tears it down after.
/// @details Validation failures are counted instead of breaking, so a test asserts
///          `rhi::validation::getValidationFailureCount() == 0` after recording. The owned `ModuleManager` is declared
///          first so it outlives the RHI it created.
class ValidationRHIScope final
{
public:
    /// @brief Shuts the RHI down if it is still active.
    ~ValidationRHIScope() noexcept
    {
        shutdown();
    }

    /// @brief Loads `moduleName`, creates its RHI, and installs it behind `ValidationRHI`.
    /// @param[in] moduleName RHI module to load (`rhi::kNullRHIModuleName` or `kVulkanRHIModuleName`).
    /// @return True when the RHI is active; false when the backend is unavailable on this host (the test should skip).
    [[nodiscard]] bool initialize(const gp::StringView moduleName) noexcept
    {
        if (rhi::hasValidDynamicRHI())
        {
            rhi::rhiExit();
        }
        gp::modules::IModule* const module = m_moduleManager.loadModule(moduleName);
        if (module == nullptr || module->getInterfaceTag() != rhi::IDynamicRHIModule::kInterfaceTag)
        {
            return false;
        }
        rhi::IDynamicRHIModule* const rhiModule = static_cast<rhi::IDynamicRHIModule*>(module);
        if (!rhiModule->isSupported())
        {
            return false;
        }
        rhi::DynamicRHI* const innerRHI = rhiModule->createRHI();
        if (innerRHI == nullptr)
        {
            return false;
        }

        rhi::validation::g_rhiValidationBreakOnError = false;
        rhi::validation::g_rhiValidationDeduplicateErrors = false;
        rhi::validation::clearValidationFailures();
        rhi::rhiInit(new rhi::ValidationRHI(innerRHI));
        rhi::rhiPostInit();
        m_isActive = true;
        return true;
    }

    /// @brief Drains the GPU and the deletion queue, then exits the RHI. Idempotent.
    void shutdown() noexcept
    {
        if (!m_isActive)
        {
            return;
        }
        rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
        rhi::rhiExit();
        rhi::validation::clearValidationFailures();
        m_isActive = false;
    }

    /// @brief Returns the module manager that owns the RHI module (feature modules may be registered on it too).
    /// @return Owned module manager.
    [[nodiscard]] gp::modules::ModuleManager& getModuleManager() noexcept
    {
        return m_moduleManager;
    }

private:
    gp::modules::ModuleManager m_moduleManager{};
    bool m_isActive{ false };
};

}   // namespace gp::renderer::tests
