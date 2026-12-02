// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "VulkanShaderC.hpp"   // IWYU pragma: keep
#include "ShaderCEnums.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::vulkan::tests
{

TEST(VulkanShaderCModuleTest, ModuleLinksAgainstShaderCBase)
{
    EXPECT_TRUE(isSpirvBasedFormat(ShaderTargetFormat::VulkanSM6));
}

}   // namespace gp::shaderc::vulkan::tests
