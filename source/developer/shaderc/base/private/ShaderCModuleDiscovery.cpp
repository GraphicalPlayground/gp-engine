// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderCModuleDiscovery.hpp"
#include "logging/LogMacros.hpp"
#include "ShaderFormatRegistry.hpp"

namespace gp::shaderc
{

gp::StringView getShaderCModuleNameForInterfaceType(const rhi::InterfaceType interfaceType) noexcept
{
    switch (interfaceType)
    {
    case rhi::InterfaceType::Vulkan:
        return kVulkanShaderCModuleName;
    case rhi::InterfaceType::D3D12:
        return kD3D12ShaderCModuleName;
    case rhi::InterfaceType::D3D11:
        return kD3D11ShaderCModuleName;
    case rhi::InterfaceType::Metal:
        return kMetalShaderCModuleName;
    case rhi::InterfaceType::OpenGL:
        return kOpenGLShaderCModuleName;
    default:
        return gp::StringView{};
    }
}

ShaderTargetFormat getTargetFormatForInterfaceType(const rhi::InterfaceType interfaceType) noexcept
{
    switch (interfaceType)
    {
    case rhi::InterfaceType::Vulkan:
        return ShaderTargetFormat::VulkanSM6;
    case rhi::InterfaceType::D3D12:
        return ShaderTargetFormat::D3D12SM6;
    case rhi::InterfaceType::D3D11:
        return ShaderTargetFormat::D3D11SM5;
    case rhi::InterfaceType::Metal:
        return ShaderTargetFormat::MetalMSL3;
    case rhi::InterfaceType::OpenGL:
        return ShaderTargetFormat::OpenGLGLSL460;
    default:
        return ShaderTargetFormat::Invalid;
    }
}

bool loadShaderFormatModuleForInterface(
    const rhi::InterfaceType interfaceType,
    ShaderTargetFormat& outTargetFormat,
    gp::modules::ModuleManager& moduleManager
) noexcept
{
    outTargetFormat = getTargetFormatForInterfaceType(interfaceType);
    const gp::StringView moduleName = getShaderCModuleNameForInterfaceType(interfaceType);
    if (!isValidShaderTargetFormat(outTargetFormat) || moduleName.isEmpty())
    {
        outTargetFormat = ShaderTargetFormat::Invalid;
        return false;
    }

    if (ShaderFormatRegistry::get().isFormatRegistered(outTargetFormat))
    {
        return true;
    }

    gp::modules::ModuleLoadResult loadResult = gp::modules::ModuleLoadResult::Success;
    gp::modules::IModule* const loadedModule = moduleManager.loadModule(moduleName, &loadResult);
    if (loadedModule == nullptr)
    {
        GP_LOG_ERROR(
            LogShaderC,
            "Failed to dynamically load shader compiler module '{}' (ModuleLoadResult={}).",
            moduleName,
            static_cast<gp::Int32>(loadResult)
        );
        outTargetFormat = ShaderTargetFormat::Invalid;
        return false;
    }

    if (!ShaderFormatRegistry::get().isFormatRegistered(outTargetFormat))
    {
        GP_LOG_ERROR(
            LogShaderC,
            "Loaded module '{}' but target format '{}' was not registered in ShaderFormatRegistry.",
            moduleName,
            getShaderTargetFormatName(outTargetFormat)
        );
        outTargetFormat = ShaderTargetFormat::Invalid;
        return false;
    }

    GP_LOG_INFO(
        LogShaderC,
        "Dynamically loaded shader compiler module '{}' (target='{}').",
        moduleName,
        getShaderTargetFormatName(outTargetFormat)
    );
    return true;
}

}   // namespace gp::shaderc
