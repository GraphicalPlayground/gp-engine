// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "reflection/ShaderReflectionBridge.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "core/ResourceEnums.hpp"
#include "memory/pointers/RefCountedPtr.hpp"
#include "reflection/ShaderReflectionData.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/Shader.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

namespace
{

/// @brief Minimal concrete `rhi::shader::Shader` subclass for verifying reflection auto-population.
class DummyRHIShader final : public rhi::shader::Shader
{
public:
    /// @brief Constructs a dummy shader for `frequency`.
    /// @param[in] frequency Pipeline stage.
    explicit DummyRHIShader(const rhi::shader::ShaderFrequency frequency) noexcept
        : Shader(rhi::resource::ResourceType::VertexShader, frequency)
    {}

    /// @brief Public destructor for stack-based test lifetime.
    virtual ~DummyRHIShader() noexcept override = default;
};

}   // namespace

TEST(ShaderReflectionBridgeTest, MapReflectedTypeToVertexElementCoversCommonFormats)
{
    rhi::pipeline::VertexElementType elemType = rhi::pipeline::VertexElementType::None;
    gp::UInt16 byteSize = 0u;

    ASSERT_TRUE(
        ShaderReflectionBridge::mapReflectedTypeToVertexElement(ReflectedScalarType::Float32, 3u, elemType, byteSize)
    );
    EXPECT_EQ(elemType, rhi::pipeline::VertexElementType::Float3);
    EXPECT_EQ(byteSize, 12u);

    ASSERT_TRUE(
        ShaderReflectionBridge::mapReflectedTypeToVertexElement(ReflectedScalarType::Float16, 4u, elemType, byteSize)
    );
    EXPECT_EQ(elemType, rhi::pipeline::VertexElementType::Half4);
    EXPECT_EQ(byteSize, 8u);

    ASSERT_TRUE(
        ShaderReflectionBridge::mapReflectedTypeToVertexElement(ReflectedScalarType::UInt32, 2u, elemType, byteSize)
    );
    EXPECT_EQ(elemType, rhi::pipeline::VertexElementType::UInt2);
    EXPECT_EQ(byteSize, 8u);

    EXPECT_FALSE(
        ShaderReflectionBridge::mapReflectedTypeToVertexElement(ReflectedScalarType::Float64, 4u, elemType, byteSize)
    );
}

TEST(ShaderReflectionBridgeTest, BuildUniformBufferLayoutDescComputesHashAndBindingFlags)
{
    ReflectedUniformBuffer ub{};
    ub.name = gp::String("ViewUniformBuffer");
    ub.byteSize = 256u;
    ub.staticSlot = 0u;

    rhi::resource::UniformBufferLayoutDesc desc{};
    ASSERT_TRUE(ShaderReflectionBridge::buildUniformBufferLayoutDesc(ub, desc));
    EXPECT_EQ(desc.getDebugName(), gp::StringView("ViewUniformBuffer"));
    EXPECT_EQ(desc.constantBufferSize, 256u);
    EXPECT_EQ(desc.staticSlot, 0u);
    EXPECT_EQ(desc.bindingFlags, rhi::shader::UniformBufferBindingFlags::StaticAndShader);
    EXPECT_NE(desc.hash, 0u);

    ReflectedUniformBuffer invalidUB{};
    EXPECT_FALSE(ShaderReflectionBridge::buildUniformBufferLayoutDesc(invalidUB, desc));
}

TEST(ShaderReflectionBridgeTest, BuildVertexDeclarationSortsByLocationAndPacksStride)
{
    ShaderReflectionData reflection{};
    reflection.frequency = rhi::shader::ShaderFrequency::Vertex;

    // Deliberately insert locations out of order: 2, 0, 1
    ReflectedStageVariable uv{};
    uv.name = gp::String("inUV");
    uv.location = 2u;
    uv.scalarType = ReflectedScalarType::Float32;
    uv.vectorSize = 2u;
    reflection.stageInputs.pushBack(uv);

    ReflectedStageVariable pos{};
    pos.name = gp::String("inPos");
    pos.location = 0u;
    pos.scalarType = ReflectedScalarType::Float32;
    pos.vectorSize = 3u;
    reflection.stageInputs.pushBack(pos);

    ReflectedStageVariable norm{};
    norm.name = gp::String("inNormal");
    norm.location = 1u;
    norm.scalarType = ReflectedScalarType::Float32;
    norm.vectorSize = 3u;
    reflection.stageInputs.pushBack(norm);

    rhi::pipeline::VertexDeclarationElementList elements{};
    gp::UInt16 stride = 0u;
    ASSERT_TRUE(ShaderReflectionBridge::buildVertexDeclarationElements(reflection, 0u, elements, stride));

    // Stride = 12 + 12 + 8 = 32 bytes
    EXPECT_EQ(stride, 32u);
    ASSERT_EQ(elements.size(), 3u);

    EXPECT_EQ(elements[0u].attributeIndex, 0u);
    EXPECT_EQ(elements[0u].offset, 0u);
    EXPECT_EQ(elements[0u].type, rhi::pipeline::VertexElementType::Float3);
    EXPECT_EQ(elements[0u].stride, 32u);

    EXPECT_EQ(elements[1u].attributeIndex, 1u);
    EXPECT_EQ(elements[1u].offset, 12u);
    EXPECT_EQ(elements[1u].type, rhi::pipeline::VertexElementType::Float3);
    EXPECT_EQ(elements[1u].stride, 32u);

    EXPECT_EQ(elements[2u].attributeIndex, 2u);
    EXPECT_EQ(elements[2u].offset, 24u);
    EXPECT_EQ(elements[2u].type, rhi::pipeline::VertexElementType::Float2);
    EXPECT_EQ(elements[2u].stride, 32u);

    // Non-vertex shader rejected
    reflection.frequency = rhi::shader::ShaderFrequency::Pixel;
    EXPECT_FALSE(ShaderReflectionBridge::buildVertexDeclarationElements(reflection, 0u, elements, stride));
}

TEST(ShaderReflectionBridgeTest, PopulateShaderValidationDataAppliesDebugAndValidationTables)
{
    ShaderReflectionData reflection{};
    reflection.frequency = rhi::shader::ShaderFrequency::Vertex;
    reflection.debugName = gp::String("MeshVS");

    ReflectedUniformBuffer ub{};
    ub.name = gp::String("FrameConstants");
    reflection.uniformBuffers.pushBack(ub);
    reflection.validationUBSizes.pushBack(rhi::shader::ShaderCodeValidationUBSize{ 0u, 128u });
    reflection.validationSRVTypes.pushBack(
        rhi::shader::ShaderCodeValidationType{ 1u, rhi::shader::ShaderCodeResourceBindingType::Texture2D }
    );

    {
        gp::RefCountedPtr<DummyRHIShader> shader(new DummyRHIShader(rhi::shader::ShaderFrequency::Vertex));
        ShaderReflectionBridge::populateShaderValidationData(reflection, *shader);

#if GP_RHI_INCLUDE_SHADER_DEBUG_DATA
        EXPECT_EQ(shader->getShaderName(), gp::StringView("MeshVS"));
        EXPECT_EQ(shader->getUniformBufferName(0u).view(), gp::StringView("FrameConstants"));
        ASSERT_EQ(shader->getCodeValidationUBSizes().size(), 1u);
        EXPECT_EQ(shader->getCodeValidationUBSizes()[0u].size, 128u);
        ASSERT_EQ(shader->getCodeValidationSRVTypes().size(), 1u);
        EXPECT_EQ(
            shader->getCodeValidationSRVTypes()[0u].bindingType, rhi::shader::ShaderCodeResourceBindingType::Texture2D
        );
#endif
    }
    rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
}

TEST(ShaderReflectionBridgeTest, ToBindingTypeMapsEveryReflectedClass)
{
    using rdg::RDGShaderBindingType;
    EXPECT_EQ(ShaderReflectionBridge::toBindingType(ReflectedBindingClass::Unknown), RDGShaderBindingType::Unknown);
    EXPECT_EQ(
        ShaderReflectionBridge::toBindingType(ReflectedBindingClass::UniformBuffer), RDGShaderBindingType::UniformBuffer
    );
    EXPECT_EQ(ShaderReflectionBridge::toBindingType(ReflectedBindingClass::Sampler), RDGShaderBindingType::Sampler);
    EXPECT_EQ(
        ShaderReflectionBridge::toBindingType(ReflectedBindingClass::SampledTexture),
        RDGShaderBindingType::SampledTexture
    );
    EXPECT_EQ(
        ShaderReflectionBridge::toBindingType(ReflectedBindingClass::StorageTexture),
        RDGShaderBindingType::StorageTexture
    );
    EXPECT_EQ(
        ShaderReflectionBridge::toBindingType(ReflectedBindingClass::ReadOnlyBuffer),
        RDGShaderBindingType::ReadOnlyBuffer
    );
    EXPECT_EQ(
        ShaderReflectionBridge::toBindingType(ReflectedBindingClass::StorageBuffer), RDGShaderBindingType::StorageBuffer
    );
    EXPECT_EQ(
        ShaderReflectionBridge::toBindingType(ReflectedBindingClass::InputAttachment),
        RDGShaderBindingType::InputAttachment
    );
    EXPECT_EQ(
        ShaderReflectionBridge::toBindingType(ReflectedBindingClass::AccelerationStructure),
        RDGShaderBindingType::AccelerationStructure
    );
}

TEST(ShaderReflectionBridgeTest, BuildBindingTableKeysEveryNamedBindingByItsHash)
{
    ShaderReflectionData reflection{};
    ReflectedResourceBinding globals{};
    globals.name = gp::String("$Globals");
    globals.binding = 0u;
    globals.bindingClass = ReflectedBindingClass::UniformBuffer;
    reflection.bindings.pushBack(globals);
    ReflectedResourceBinding textures{};
    textures.name = gp::String("gTextures");
    textures.set = 1u;
    textures.binding = 2u;
    textures.arrayCount = 4u;
    textures.bindingClass = ReflectedBindingClass::SampledTexture;
    reflection.bindings.pushBack(textures);
    ReflectedResourceBinding bindless{};
    bindless.name = gp::String("gBindless");
    bindless.isBindless = true;
    reflection.bindings.pushBack(bindless);
    reflection.bindings.pushBack(ReflectedResourceBinding{});

    rdg::RDGShaderBindingTable table{};
    static_cast<void>(
        table.addBinding(rdg::RDGShaderBinding{ rdg::hashShaderParameterName("gStale"), 0u, 9u, 1u, {} })
    );
    ShaderReflectionBridge::buildBindingTable(reflection, table);

    // Bindless and unnamed entries are not addressable by name; the stale entry was cleared.
    ASSERT_EQ(table.getBindingCount(), 2u);
    EXPECT_EQ(table.findByHash(rdg::hashShaderParameterName("gStale")), nullptr);
    EXPECT_EQ(table.findByHash(rdg::hashShaderParameterName("gBindless")), nullptr);
    const rdg::RDGShaderBinding* const ub =
        table.findByHash(rdg::hashShaderParameterName(rdg::kShaderGlobalConstantsName));
    ASSERT_NE(ub, nullptr);
    EXPECT_EQ(ub->type, rdg::RDGShaderBindingType::UniformBuffer);
    const rdg::RDGShaderBinding* const array = table.findByHash(rdg::hashShaderParameterName("gTextures"));
    ASSERT_NE(array, nullptr);
    EXPECT_EQ(array->set, 1u);
    EXPECT_EQ(array->binding, 2u);
    EXPECT_EQ(array->arrayCount, 4u);
    EXPECT_EQ(array->type, rdg::RDGShaderBindingType::SampledTexture);
}

}   // namespace gp::shaderc::tests
