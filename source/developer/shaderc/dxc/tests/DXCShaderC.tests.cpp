// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "DXCShaderC.hpp"   // IWYU pragma: keep
#include "ShaderCEnums.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::dxc::tests
{

TEST(DXCShaderCModuleTest, ModuleLinksAgainstShaderCBase)
{
    EXPECT_TRUE(isValidShaderTargetFormat(ShaderTargetFormat::VulkanSM6));
    EXPECT_TRUE(isValidShaderTargetFormat(ShaderTargetFormat::D3D12SM6));
}

}   // namespace gp::shaderc::dxc::tests
