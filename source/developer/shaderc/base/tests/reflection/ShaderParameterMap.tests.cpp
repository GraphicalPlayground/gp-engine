// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "reflection/ShaderParameterMap.hpp"
#include "hashing/Fnv1a.hpp"
#include "memory/Memory.hpp"
#include "reflection/ShaderReflectionData.hpp"
#include "shaders/ShaderParameters.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

TEST(ShaderParameterMapTest, BuildLookupAndBindConstantIntoBatchedShaderParameters)
{
    ShaderReflectionData reflection{};
    reflection.frequency = rhi::shader::ShaderFrequency::Pixel;

    ReflectedResourceBinding tex{};
    tex.name = gp::String("g_albedo");
    tex.bindingClass = ReflectedBindingClass::SampledTexture;
    tex.set = 1u;
    tex.binding = 2u;
    reflection.bindings.pushBack(tex);

    ReflectedUniformBuffer globals{};
    globals.name = gp::String("$Globals");
    globals.set = 1u;
    globals.binding = 0u;
    globals.byteSize = 32u;
    globals.isPackedGlobals = true;

    ReflectedUniformBufferMember roughness{};
    roughness.name = gp::String("g_roughness");
    roughness.byteOffset = 16u;
    roughness.byteSize = 4u;
    roughness.scalarType = ReflectedScalarType::Float32;
    roughness.vectorSize = 1u;
    globals.members.pushBack(roughness);
    reflection.uniformBuffers.pushBack(globals);

    ShaderParameterMap paramMap{};
    paramMap.buildFromReflection(reflection);
    EXPECT_FALSE(paramMap.isEmpty());
    EXPECT_EQ(paramMap.getEntryCount(), 2u);

    const ShaderParameterBinding* const texParam = paramMap.find(gp::StringView("g_albedo"));
    ASSERT_NE(texParam, nullptr);
    EXPECT_EQ(texParam->set, 1u);
    EXPECT_EQ(texParam->binding, 2u);
    EXPECT_FALSE(texParam->isConstantMember);

    const gp::UInt64 roughnessHash = gp::hashing::Fnv1a64::hash("g_roughness", 11u);
    const ShaderParameterBinding* const roughByHash = paramMap.findByHash(roughnessHash);
    ASSERT_NE(roughByHash, nullptr);
    EXPECT_TRUE(roughByHash->isConstantMember);
    EXPECT_EQ(roughByHash->byteOffset, 16u);
    EXPECT_EQ(roughByHash->byteSize, 4u);

    // Bind constant into BatchedShaderParameters
    rhi::shader::BatchedShaderParametersAllocator allocator{};
    rhi::shader::BatchedShaderParameters batched(allocator);

    const gp::Float32 roughnessValue = 0.75f;
    ASSERT_TRUE(paramMap.bindConstant(
        gp::StringView("g_roughness"), &roughnessValue, static_cast<gp::UInt32>(sizeof(roughnessValue)), batched
    ));
    ASSERT_EQ(batched.parameters.size(), 1u);
    EXPECT_EQ(batched.parameters[0u].bufferIndex, 0u);
    EXPECT_EQ(batched.parameters[0u].baseIndex, 16u);
    EXPECT_EQ(batched.parameters[0u].byteSize, 4u);

    gp::Float32 readBack = 0.0f;
    gp::memory::copyMemory(&readBack, batched.parametersData.data() + batched.parameters[0u].byteOffset, 4u);
    EXPECT_FLOAT_EQ(readBack, 0.75f);

    // Reject oversized write, non-constant resource, and unknown parameter
    const gp::Float64 tooBig = 1.0;
    EXPECT_FALSE(paramMap.bindConstant(gp::StringView("g_roughness"), &tooBig, 8u, batched));
    EXPECT_FALSE(paramMap.bindConstant(gp::StringView("g_albedo"), &roughnessValue, 4u, batched));
    EXPECT_FALSE(paramMap.bindConstant(gp::StringView("g_missing"), &roughnessValue, 4u, batched));

    paramMap.clear();
    EXPECT_TRUE(paramMap.isEmpty());
}

}   // namespace gp::shaderc::tests
