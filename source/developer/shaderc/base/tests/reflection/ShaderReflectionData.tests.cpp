// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "reflection/ShaderReflectionData.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

static_assert(getReflectedScalarByteSize(ReflectedScalarType::Float16) == 2u);
static_assert(getReflectedScalarByteSize(ReflectedScalarType::Float32) == 4u);
static_assert(getReflectedScalarByteSize(ReflectedScalarType::Float64) == 8u);
static_assert(getReflectedScalarByteSize(ReflectedScalarType::Unknown) == 0u);

TEST(ShaderReflectionDataTest, QueriesAndInputLocationMaskWorkCorrectly)
{
    ShaderReflectionData data{};
    data.frequency = rhi::shader::ShaderFrequency::Vertex;
    data.entryPointName = gp::String("mainVS");
    data.debugName = gp::String("GBufferVS");

    ReflectedResourceBinding texBinding{};
    texBinding.name = gp::String("g_albedoTex");
    texBinding.bindingClass = ReflectedBindingClass::SampledTexture;
    texBinding.rhiBindingType = rhi::shader::ShaderCodeResourceBindingType::Texture2D;
    texBinding.set = 0u;
    texBinding.binding = 1u;
    data.bindings.pushBack(texBinding);

    ReflectedUniformBuffer globals{};
    globals.name = gp::String("$Globals");
    globals.set = 0u;
    globals.binding = 0u;
    globals.byteSize = 64u;
    globals.isPackedGlobals = true;
    data.uniformBuffers.pushBack(globals);

    ReflectedStageVariable pos{};
    pos.name = gp::String("inPos");
    pos.semanticName = gp::String("POSITION");
    pos.location = 0u;
    pos.scalarType = ReflectedScalarType::Float32;
    pos.vectorSize = 3u;
    data.stageInputs.pushBack(pos);

    ReflectedStageVariable uv{};
    uv.name = gp::String("inUV");
    uv.semanticName = gp::String("TEXCOORD");
    uv.location = 2u;
    uv.scalarType = ReflectedScalarType::Float32;
    uv.vectorSize = 2u;
    data.stageInputs.pushBack(uv);

    ASSERT_NE(data.findBinding(gp::StringView("g_albedoTex")), nullptr);
    EXPECT_EQ(data.findBinding(gp::StringView("missing")), nullptr);
    ASSERT_NE(data.findUniformBuffer(gp::StringView("$Globals")), nullptr);
    ASSERT_NE(data.findPackedGlobals(), nullptr);
    ASSERT_NE(data.findStageInput(2u), nullptr);
    EXPECT_EQ(data.findStageInput(1u), nullptr);
    EXPECT_EQ(data.computeInputLocationMask(), (1u << 0u) | (1u << 2u));
}

TEST(ShaderReflectionDataTest, InOutMaskIsRenderTargetOutputsForPixelAndInputsOtherwise)
{
    ShaderReflectionData data{};
    ReflectedStageVariable variable{};
    variable.location = 2u;
    data.stageInputs.pushBack(variable);
    variable.location = 0u;
    data.stageOutputs.pushBack(variable);
    variable.location = 1u;
    data.stageOutputs.pushBack(variable);

    data.frequency = rhi::shader::ShaderFrequency::Vertex;
    EXPECT_EQ(data.computeInOutLocationMask(), 1u << 2u);

    data.frequency = rhi::shader::ShaderFrequency::Pixel;
    EXPECT_EQ(data.computeInOutLocationMask(), (1u << 0u) | (1u << 1u));

    // Regression: a pixel shader without varyings (fullscreen pass) still writes SV_Target0.
    data.stageInputs.clear();
    EXPECT_EQ(data.computeInOutLocationMask(), (1u << 0u) | (1u << 1u));
}

TEST(ShaderReflectionDataTest, BinarySerializationRoundTripAndCrcCorruptionRejection)
{
    ShaderReflectionData original{};
    original.frequency = rhi::shader::ShaderFrequency::Compute;
    original.entryPointName = gp::String("mainCS");
    original.debugName = gp::String("CullCS");
    original.threadGroupSize = { 8u, 8u, 1u };
    original.waveSize = 32u;

    ReflectedUniformBuffer ub{};
    ub.name = gp::String("PassConstants");
    ub.set = 0u;
    ub.binding = 0u;
    ub.byteSize = 128u;
    ub.layoutHash = 0x12345678u;
    ub.staticSlot = 1u;

    ReflectedUniformBufferMember mem{};
    mem.name = gp::String("viewProj");
    mem.byteOffset = 0u;
    mem.byteSize = 64u;
    mem.scalarType = ReflectedScalarType::Float32;
    mem.vectorSize = 4u;
    mem.matrixRows = 4u;
    mem.matrixColumns = 4u;
    ub.members.pushBack(mem);
    original.uniformBuffers.pushBack(ub);

    ReflectedSpecializationConstant spec{};
    spec.name = gp::String("kEnableWaveOps");
    spec.constantId = 0u;
    spec.scalarType = ReflectedScalarType::Bool;
    spec.defaultValueBits = 1u;
    original.specializationConstants.pushBack(spec);

    original.validationStrides.pushBack(rhi::shader::ShaderCodeValidationStride{ 2u, 16u });
    original.validationSRVTypes.pushBack(
        rhi::shader::ShaderCodeValidationType{ 1u, rhi::shader::ShaderCodeResourceBindingType::StructuredBuffer }
    );
    original.validationUAVTypes.pushBack(
        rhi::shader::ShaderCodeValidationType{ 2u, rhi::shader::ShaderCodeResourceBindingType::RWStructuredBuffer }
    );
    original.validationUBSizes.pushBack(rhi::shader::ShaderCodeValidationUBSize{ 0u, 128u });

    gp::Vector<gp::UInt8> blob = original.serialize();
    ASSERT_GT(blob.size(), 12u);

    ShaderReflectionData decoded{};
    ASSERT_TRUE(ShaderReflectionData::deserialize(gp::ConstVectorView<gp::UInt8>(blob), decoded));
    EXPECT_EQ(decoded, original);

    // Flip a payload byte and verify CRC-32 rejects corruption
    blob[blob.size() - 1u] ^= 0x55u;
    ShaderReflectionData corrupted{};
    EXPECT_FALSE(ShaderReflectionData::deserialize(gp::ConstVectorView<gp::UInt8>(blob), corrupted));
}

}   // namespace gp::shaderc::tests
