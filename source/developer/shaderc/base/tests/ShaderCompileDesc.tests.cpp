// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderCompileDesc.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

TEST(ShaderCompileDescTest, RequestValidationChecksSourceEntryPointAndTargetFormat)
{
    ShaderCompileRequest request{};
    EXPECT_FALSE(request.isValid());

    request.virtualPath = gp::String("/Engine/Shaders/Triangle.hlsl");
    EXPECT_TRUE(request.isValid());

    request.virtualPath.clear();
    request.sourceOverride = gp::String("float4 main() : SV_Position { return 0; }");
    EXPECT_TRUE(request.isValid());

    request.entryPoint.clear();
    EXPECT_FALSE(request.isValid());

    request.entryPoint = gp::String("mainVS");
    request.targetFormat = ShaderTargetFormat::Invalid;
    EXPECT_FALSE(request.isValid());

    request.targetFormat = ShaderTargetFormat::VulkanSM6;
    EXPECT_TRUE(request.isValid());
}

TEST(ShaderCompileDescTest, ResultValidityRequiresSuccessAndNonEmptyBytecode)
{
    ShaderCompileResult result{};
    EXPECT_FALSE(result.isValid());
    EXPECT_FALSE(result.hasErrors());

    result.succeeded = true;
    EXPECT_FALSE(result.isValid());

    result.bytecode.pushBack(0x47u);
    result.bytecode.pushBack(0x50u);
    result.bytecode.pushBack(0x56u);
    result.bytecode.pushBack(0x53u);
    EXPECT_TRUE(result.isValid());

    result.diagnostics.addError(gp::StringView("linker failure"));
    EXPECT_TRUE(result.hasErrors());
}

TEST(ShaderCompileDescTest, SourceDependencyEqualityComparesPathAndContentHash)
{
    ShaderSourceDependency depA{};
    depA.virtualPath = gp::String("/Engine/Shaders/BRDF.hlsli");
    depA.contentHash = gp::hashing::Hash256(10ULL, 20ULL, 30ULL, 40ULL);
    depA.lastWriteTimestampNs = 100ULL;

    ShaderSourceDependency depB = depA;
    depB.lastWriteTimestampNs = 999ULL;
    EXPECT_EQ(depA, depB);

    depB.contentHash = gp::hashing::Hash256(10ULL, 20ULL, 30ULL, 41ULL);
    EXPECT_FALSE(depA == depB);
}

}   // namespace gp::shaderc::tests
