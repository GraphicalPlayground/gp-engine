// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderCModuleDiscovery.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

TEST(ShaderCModuleDiscoveryTests, MapsAllKnownRHIInterfacesToModuleNamesAndTargetFormats)
{
    EXPECT_EQ(getShaderCModuleNameForInterfaceType(rhi::InterfaceType::Vulkan), kVulkanShaderCModuleName);
    EXPECT_EQ(getShaderCModuleNameForInterfaceType(rhi::InterfaceType::D3D12), kD3D12ShaderCModuleName);
    EXPECT_EQ(getShaderCModuleNameForInterfaceType(rhi::InterfaceType::D3D11), kD3D11ShaderCModuleName);
    EXPECT_EQ(getShaderCModuleNameForInterfaceType(rhi::InterfaceType::Metal), kMetalShaderCModuleName);
    EXPECT_EQ(getShaderCModuleNameForInterfaceType(rhi::InterfaceType::OpenGL), kOpenGLShaderCModuleName);
    EXPECT_TRUE(getShaderCModuleNameForInterfaceType(rhi::InterfaceType::Null).isEmpty());
    EXPECT_TRUE(getShaderCModuleNameForInterfaceType(rhi::InterfaceType::Hidden).isEmpty());

    EXPECT_EQ(getTargetFormatForInterfaceType(rhi::InterfaceType::Vulkan), ShaderTargetFormat::VulkanSM6);
    EXPECT_EQ(getTargetFormatForInterfaceType(rhi::InterfaceType::D3D12), ShaderTargetFormat::D3D12SM6);
    EXPECT_EQ(getTargetFormatForInterfaceType(rhi::InterfaceType::D3D11), ShaderTargetFormat::D3D11SM5);
    EXPECT_EQ(getTargetFormatForInterfaceType(rhi::InterfaceType::Metal), ShaderTargetFormat::MetalMSL3);
    EXPECT_EQ(getTargetFormatForInterfaceType(rhi::InterfaceType::OpenGL), ShaderTargetFormat::OpenGLGLSL460);
    EXPECT_EQ(getTargetFormatForInterfaceType(rhi::InterfaceType::Null), ShaderTargetFormat::Invalid);
}

TEST(ShaderCModuleDiscoveryTests, RejectsUnsupportedInterfaceWithoutLoadingModules)
{
    gp::modules::ModuleManager isolatedManager{};
    ShaderTargetFormat format = ShaderTargetFormat::VulkanSM6;
    EXPECT_FALSE(loadShaderFormatModuleForInterface(rhi::InterfaceType::Null, format, isolatedManager));
    EXPECT_EQ(format, ShaderTargetFormat::Invalid);
}

}   // namespace gp::shaderc::tests
