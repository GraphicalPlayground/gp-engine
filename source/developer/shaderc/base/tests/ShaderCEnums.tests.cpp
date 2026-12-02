// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderCEnums.hpp"
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

static_assert(!isValidShaderTargetFormat(ShaderTargetFormat::Invalid), "Invalid must not be valid.");
static_assert(!isValidShaderTargetFormat(ShaderTargetFormat::Count), "Count sentinel must not be valid.");
static_assert(isValidShaderTargetFormat(ShaderTargetFormat::VulkanSM6), "VulkanSM6 must be valid.");
static_assert(isValidShaderTargetFormat(ShaderTargetFormat::D3D12SM6), "D3D12SM6 must be valid.");
static_assert(isSpirvBasedFormat(ShaderTargetFormat::VulkanSM6), "VulkanSM6 uses SPIR-V.");
static_assert(isSpirvBasedFormat(ShaderTargetFormat::MetalMSL3), "MetalMSL3 cross-compiles from SPIR-V.");
static_assert(!isSpirvBasedFormat(ShaderTargetFormat::D3D12SM6), "D3D12SM6 uses DXIL, not SPIR-V.");
static_assert(!isSpirvBasedFormat(ShaderTargetFormat::Invalid), "Invalid format must not be SPIR-V.");

TEST(ShaderCEnumsTest, TargetFormatNamesMatchExpectedStrings)
{
    EXPECT_EQ(gp::StringView(getShaderTargetFormatName(ShaderTargetFormat::VulkanSM6)), gp::StringView("Vulkan_SM6"));
    EXPECT_EQ(gp::StringView(getShaderTargetFormatName(ShaderTargetFormat::D3D12SM6)), gp::StringView("D3D12_SM6"));
    EXPECT_EQ(gp::StringView(getShaderTargetFormatName(ShaderTargetFormat::MetalMSL3)), gp::StringView("Metal_MSL3"));
    EXPECT_EQ(
        gp::StringView(getShaderTargetFormatName(ShaderTargetFormat::OpenGLGLSL460)), gp::StringView("OpenGL_GLSL460")
    );
    EXPECT_EQ(gp::StringView(getShaderTargetFormatName(ShaderTargetFormat::D3D11SM5)), gp::StringView("D3D11_SM5"));
    EXPECT_EQ(gp::StringView(getShaderTargetFormatName(ShaderTargetFormat::Invalid)), gp::StringView("Invalid"));
    EXPECT_EQ(gp::StringView(getShaderTargetFormatName(ShaderTargetFormat::Count)), gp::StringView("Invalid"));
}

TEST(ShaderCEnumsTest, ShaderModelProfileSuffixesMatchDxcConvention)
{
    EXPECT_EQ(gp::StringView(getShaderModelProfileSuffix(ShaderModel::SM_6_0)), gp::StringView("6_0"));
    EXPECT_EQ(gp::StringView(getShaderModelProfileSuffix(ShaderModel::SM_6_5)), gp::StringView("6_5"));
    EXPECT_EQ(gp::StringView(getShaderModelProfileSuffix(ShaderModel::SM_6_6)), gp::StringView("6_6"));
    EXPECT_EQ(gp::StringView(getShaderModelProfileSuffix(ShaderModel::SM_6_8)), gp::StringView("6_8"));
    EXPECT_EQ(ShaderModel::Default, ShaderModel::SM_6_6);
}

TEST(ShaderCEnumsTest, DiagnosticSeverityNamesMatchCompilerStyle)
{
    EXPECT_EQ(gp::StringView(getShaderDiagnosticSeverityName(ShaderDiagnosticSeverity::Note)), gp::StringView("note"));
    EXPECT_EQ(
        gp::StringView(getShaderDiagnosticSeverityName(ShaderDiagnosticSeverity::Warning)), gp::StringView("warning")
    );
    EXPECT_EQ(
        gp::StringView(getShaderDiagnosticSeverityName(ShaderDiagnosticSeverity::Error)), gp::StringView("error")
    );
}

TEST(ShaderCEnumsTest, CompileFlagsBitwiseOperationsAndQueries)
{
    const ShaderCompileFlags combined =
        ShaderCompileFlags::DebugInfo | ShaderCompileFlags::WarningsAsErrors | ShaderCompileFlags::BindlessResources;

    EXPECT_TRUE(hasShaderCompileFlag(combined, ShaderCompileFlags::DebugInfo));
    EXPECT_TRUE(hasShaderCompileFlag(combined, ShaderCompileFlags::WarningsAsErrors));
    EXPECT_TRUE(hasShaderCompileFlag(combined, ShaderCompileFlags::BindlessResources));
    EXPECT_TRUE(hasShaderCompileFlag(combined, ShaderCompileFlags::DebugInfo | ShaderCompileFlags::WarningsAsErrors));
    EXPECT_FALSE(hasShaderCompileFlag(combined, ShaderCompileFlags::StripReflection));
    EXPECT_FALSE(hasShaderCompileFlag(ShaderCompileFlags::None, ShaderCompileFlags::DebugInfo));
}

}   // namespace gp::shaderc::tests
