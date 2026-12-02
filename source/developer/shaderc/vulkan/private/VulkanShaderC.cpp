// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "VulkanShaderC.hpp"
#include "logging/LogEnums.hpp"
#include "modules/IModule.hpp"
#include "modules/ModuleMacros.hpp"
#include "ShaderFormatRegistry.hpp"
#include "VulkanShaderFormat.hpp"

namespace gp
{

GP_DEFINE_LOG_CATEGORY(LogShaderCVulkan, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

}   // namespace gp

namespace gp::shaderc::vulkan
{

/// @brief Module lifecycle implementation for `shaderc/vulkan` registering `VulkanShaderFormat` on startup (ADR-0061).
class VulkanShaderCModule final : public gp::modules::IModule
{
public:
    /// @brief Default constructor.
    VulkanShaderCModule() noexcept = default;

    /// @brief Destructor.
    virtual ~VulkanShaderCModule() noexcept override = default;

    /// @copydoc gp::modules::IModule::onStartupModule()
    [[nodiscard]] virtual bool onStartupModule() noexcept override
    {
        return ShaderFormatRegistry::get().registerFormat(&m_format);
    }

    /// @copydoc gp::modules::IModule::onShutdownModule()
    virtual void onShutdownModule() noexcept override
    {
        static_cast<void>(ShaderFormatRegistry::get().unregisterFormat(ShaderTargetFormat::VulkanSM6));
    }

private:
    VulkanShaderFormat m_format{};
};

}   // namespace gp::shaderc::vulkan

GP_IMPLEMENT_MODULE(gp::shaderc::vulkan::VulkanShaderCModule, "shaderc/vulkan")
