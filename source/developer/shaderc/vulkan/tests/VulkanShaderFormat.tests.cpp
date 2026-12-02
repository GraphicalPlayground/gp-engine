// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "VulkanShaderFormat.hpp"
#include "reflection/ShaderParameterMap.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "ShaderCompileDesc.hpp"
#include "shaders/ShaderParameters.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::vulkan::tests
{

namespace
{

/// @brief Reads a little-endian 32-bit word from `bytes` at `byteOffset`.
/// @param[in] bytes Source byte buffer.
/// @param[in] byteOffset Starting byte offset.
/// @return Decoded 32-bit word.
[[nodiscard]] gp::UInt32 readU32(const gp::Vector<gp::UInt8>& bytes, const gp::USize byteOffset) noexcept
{
    return static_cast<gp::UInt32>(bytes[byteOffset]) | (static_cast<gp::UInt32>(bytes[byteOffset + 1u]) << 8u) |
           (static_cast<gp::UInt32>(bytes[byteOffset + 2u]) << 16u) |
           (static_cast<gp::UInt32>(bytes[byteOffset + 3u]) << 24u);
}

}   // namespace

TEST(VulkanShaderFormatTest, MetadataAndPerStageDescriptorSetMapping)
{
    const VulkanShaderFormat format{};
    EXPECT_EQ(format.getTargetFormat(), ShaderTargetFormat::VulkanSM6);
    EXPECT_EQ(format.getFormatName(), gp::StringView("Vulkan_SM6"));
    EXPECT_EQ(format.getFormatVersion(), VulkanShaderFormat::kFormatVersion);

    EXPECT_TRUE(format.supportsFrequency(rhi::shader::ShaderFrequency::Vertex));
    EXPECT_TRUE(format.supportsFrequency(rhi::shader::ShaderFrequency::Pixel));
    EXPECT_TRUE(format.supportsFrequency(rhi::shader::ShaderFrequency::Compute));
    EXPECT_TRUE(format.supportsFrequency(rhi::shader::ShaderFrequency::Mesh));
    EXPECT_TRUE(format.supportsFrequency(rhi::shader::ShaderFrequency::RayGen));

    EXPECT_EQ(VulkanShaderFormat::getDescriptorSetForFrequency(rhi::shader::ShaderFrequency::Vertex), 0u);
    EXPECT_EQ(VulkanShaderFormat::getDescriptorSetForFrequency(rhi::shader::ShaderFrequency::Pixel), 1u);
    EXPECT_EQ(VulkanShaderFormat::getDescriptorSetForFrequency(rhi::shader::ShaderFrequency::Geometry), 2u);
    EXPECT_EQ(VulkanShaderFormat::getDescriptorSetForFrequency(rhi::shader::ShaderFrequency::Mesh), 3u);
    EXPECT_EQ(VulkanShaderFormat::getDescriptorSetForFrequency(rhi::shader::ShaderFrequency::Amplification), 4u);
    EXPECT_EQ(VulkanShaderFormat::getDescriptorSetForFrequency(rhi::shader::ShaderFrequency::Compute), 0u);
}

TEST(VulkanShaderFormatTest, CompilesVertexShaderEmitsGpvsAndAutoPopulatesVertexDeclaration)
{
    const VulkanShaderFormat format{};

    ShaderCompileRequest req{};
    req.virtualPath = gp::String("/Engine/Shaders/MeshVS.hlsl");
    req.entryPoint = gp::String("mainVS");
    req.debugName = gp::String("MeshVS");
    req.frequency = rhi::shader::ShaderFrequency::Vertex;
    req.targetFormat = ShaderTargetFormat::VulkanSM6;
    req.sourceOverride = gp::String(
        "cbuffer FrameConstants : register(b0)\n"
        "{\n"
        "    float4x4 viewProj;\n"
        "};\n"
        "struct VSInput\n"
        "{\n"
        "    float3 pos : POSITION;\n"
        "    float3 normal : NORMAL;\n"
        "    float2 uv : TEXCOORD0;\n"
        "};\n"
        "struct VSOutput\n"
        "{\n"
        "    float4 pos : SV_Position;\n"
        "    float3 normal : NORMAL;\n"
        "    float2 uv : TEXCOORD0;\n"
        "};\n"
        "VSOutput mainVS(VSInput input)\n"
        "{\n"
        "    VSOutput o;\n"
        "    o.pos = mul(viewProj, float4(input.pos, 1.0));\n"
        "    o.normal = input.normal;\n"
        "    o.uv = input.uv;\n"
        "    return o;\n"
        "}\n"
    );

    ShaderCompileResult result{};
    ASSERT_TRUE(format.compile(req, nullptr, result)) << result.diagnostics.formatAll().cString();
    ASSERT_TRUE(result.isValid());
    EXPECT_TRUE(result.codeHash.isValid());
    EXPECT_GT(result.stats.bytecodeSizeBytes, 64ULL);

    // Verify exact GPVS v1 envelope magic ('GPVS' = 0x53565047) and version (1)
    ASSERT_GE(result.bytecode.size(), 8u);
    EXPECT_EQ(readU32(result.bytecode, 0u), 0x53565047u);
    EXPECT_EQ(readU32(result.bytecode, 4u), 1u);

    // Verify reflected uniform buffer and auto-populated RHI UniformBufferLayoutDesc
    const ReflectedUniformBuffer* const frameUB = result.reflection.findUniformBuffer(gp::StringView("FrameConstants"));
    ASSERT_NE(frameUB, nullptr);
    EXPECT_EQ(frameUB->set, 0u);
    EXPECT_GE(frameUB->byteSize, 64u);
    EXPECT_NE(frameUB->layoutHash, 0u);

    rhi::resource::UniformBufferLayoutDesc ubDesc{};
    ASSERT_TRUE(ShaderReflectionBridge::buildUniformBufferLayoutDesc(*frameUB, ubDesc));
    EXPECT_EQ(ubDesc.hash, frameUB->layoutHash);

    // Verify auto-populated RHI VertexDeclarationElementList (float3 + float3 + float2 = 32-byte stride)
    rhi::pipeline::VertexDeclarationElementList elements{};
    gp::UInt16 stride = 0u;
    ASSERT_TRUE(ShaderReflectionBridge::buildVertexDeclarationElements(result.reflection, 0u, elements, stride));
    EXPECT_EQ(elements.size(), 3u);
    EXPECT_EQ(stride, 32u);
}

TEST(VulkanShaderFormatTest, CompilesPixelShaderAndAutoPopulatesParameterMap)
{
    const VulkanShaderFormat format{};

    ShaderCompileRequest req{};
    req.virtualPath = gp::String("/Engine/Shaders/MaterialPS.hlsl");
    req.entryPoint = gp::String("mainPS");
    req.frequency = rhi::shader::ShaderFrequency::Pixel;
    req.targetFormat = ShaderTargetFormat::VulkanSM6;
    req.sourceOverride = gp::String(
        "float4 g_tint;\n"
        "float g_roughness;\n"
        "Texture2D g_albedo : register(t0);\n"
        "SamplerState BilinearWrappedSampler : register(s0);\n"
        "float4 mainPS(float2 uv : TEXCOORD0) : SV_Target0\n"
        "{\n"
        "    float4 tex = g_albedo.Sample(BilinearWrappedSampler, uv);\n"
        "    return tex * g_tint * g_roughness;\n"
        "}\n"
    );

    ShaderCompileResult result{};
    ASSERT_TRUE(format.compile(req, nullptr, result)) << result.diagnostics.formatAll().cString();
    ASSERT_TRUE(result.isValid());
    EXPECT_EQ(readU32(result.bytecode, 0u), 0x53565047u);

    // Pixel stage resources must reside on descriptor set 1
    const ReflectedResourceBinding* const albedo = result.reflection.findBinding(gp::StringView("g_albedo"));
    ASSERT_NE(albedo, nullptr);
    EXPECT_EQ(albedo->set, 1u);
    EXPECT_EQ(albedo->bindingClass, ReflectedBindingClass::SampledTexture);
    EXPECT_EQ(albedo->rhiBindingType, rhi::shader::ShaderCodeResourceBindingType::Texture2D);

    // `$Globals` packed globals must be reflected with `g_tint` and `g_roughness`
    const ReflectedUniformBuffer* const globals = result.reflection.findPackedGlobals();
    ASSERT_NE(globals, nullptr);
    EXPECT_EQ(globals->set, 1u);

    // Auto-populate ShaderParameterMap and bind `g_roughness` into BatchedShaderParameters
    ShaderParameterMap paramMap{};
    paramMap.buildFromReflection(result.reflection);
    ASSERT_NE(paramMap.find(gp::StringView("g_albedo")), nullptr);
    ASSERT_NE(paramMap.find(gp::StringView("g_tint")), nullptr);
    ASSERT_NE(paramMap.find(gp::StringView("g_roughness")), nullptr);

    rhi::shader::BatchedShaderParametersAllocator allocator{};
    rhi::shader::BatchedShaderParameters batched(allocator);
    const gp::Float32 roughness = 0.4f;
    ASSERT_TRUE(paramMap.bindConstant(
        gp::StringView("g_roughness"), &roughness, static_cast<gp::UInt32>(sizeof(roughness)), batched
    ));
    EXPECT_EQ(batched.parameters.size(), 1u);
}

TEST(VulkanShaderFormatTest, CompilesComputeShaderWithWorkgroupSizeAndUavValidation)
{
    const VulkanShaderFormat format{};

    ShaderCompileRequest req{};
    req.virtualPath = gp::String("/Engine/Shaders/SkinCS.hlsl");
    req.entryPoint = gp::String("mainCS");
    req.frequency = rhi::shader::ShaderFrequency::Compute;
    req.targetFormat = ShaderTargetFormat::VulkanSM6;
    req.sourceOverride = gp::String(
        "RWStructuredBuffer<float4> g_positions : register(u0);\n"
        "[numthreads(8, 4, 2)]\n"
        "void mainCS(uint3 tid : SV_DispatchThreadID)\n"
        "{\n"
        "    g_positions[tid.x] = float4(tid, 1.0);\n"
        "}\n"
    );

    ShaderCompileResult result{};
    ASSERT_TRUE(format.compile(req, nullptr, result)) << result.diagnostics.formatAll().cString();
    ASSERT_TRUE(result.isValid());
    EXPECT_EQ(result.reflection.threadGroupSize[0u], 8u);
    EXPECT_EQ(result.reflection.threadGroupSize[1u], 4u);
    EXPECT_EQ(result.reflection.threadGroupSize[2u], 2u);
    ASSERT_FALSE(result.reflection.validationUAVTypes.isEmpty());
    EXPECT_EQ(
        result.reflection.validationUAVTypes[0u].bindingType,
        rhi::shader::ShaderCodeResourceBindingType::RWStructuredBuffer
    );
}

TEST(VulkanShaderFormatTest, BrokenHlslFailsWithDiagnosticsAndEmptyBytecode)
{
    const VulkanShaderFormat format{};

    ShaderCompileRequest req{};
    req.virtualPath = gp::String("/Engine/Shaders/Bad.hlsl");
    req.entryPoint = gp::String("mainPS");
    req.frequency = rhi::shader::ShaderFrequency::Pixel;
    req.sourceOverride = gp::String("float4 mainPS() : SV_Target0 { return unknownVar; }\n");

    ShaderCompileResult result{};
    EXPECT_FALSE(format.compile(req, nullptr, result));
    EXPECT_FALSE(result.isValid());
    EXPECT_TRUE(result.hasErrors());
}

TEST(VulkanShaderFormatTest, CanonicalBindingCompactionPlacesGlobalsAndUniformBuffersFirst)
{
    const VulkanShaderFormat format{};

    // Deliberately declare Texture & Sampler BEFORE cbuffer & $Globals to verify UB-first compaction.
    ShaderCompileRequest req{};
    req.virtualPath = gp::String("/Engine/Shaders/OrderTestPS.hlsl");
    req.entryPoint = gp::String("mainPS");
    req.frequency = rhi::shader::ShaderFrequency::Pixel;
    req.targetFormat = ShaderTargetFormat::VulkanSM6;
    req.sourceOverride = gp::String(
        "Texture2D g_tex : register(t0);\n"
        "SamplerState g_smp : register(s0);\n"
        "cbuffer MatConstants : register(b0) { float4 matColor; };\n"
        "float g_exposure;\n"
        "float4 mainPS(float2 uv : TEXCOORD0) : SV_Target0\n"
        "{\n"
        "    return g_tex.Sample(g_smp, uv) * matColor * g_exposure;\n"
        "}\n"
    );

    ShaderCompileResult result{};
    ASSERT_TRUE(format.compile(req, nullptr, result)) << result.diagnostics.formatAll().cString();
    ASSERT_TRUE(result.isValid());

    const ReflectedUniformBuffer* const globals = result.reflection.findPackedGlobals();
    const ReflectedUniformBuffer* const matUb = result.reflection.findUniformBuffer(gp::StringView("MatConstants"));
    const ReflectedResourceBinding* const tex = result.reflection.findBinding(gp::StringView("g_tex"));
    const ReflectedResourceBinding* const smp = result.reflection.findBinding(gp::StringView("g_smp"));

    ASSERT_NE(globals, nullptr);
    ASSERT_NE(matUb, nullptr);
    ASSERT_NE(tex, nullptr);
    ASSERT_NE(smp, nullptr);

    // `$Globals` MUST be binding 0, `MatConstants` MUST be binding 1, textures/samplers MUST follow at 2 and 3.
    EXPECT_EQ(globals->binding, 0u);
    EXPECT_EQ(matUb->binding, 1u);
    EXPECT_GE(tex->binding, 2u);
    EXPECT_GE(smp->binding, 2u);
    EXPECT_NE(tex->binding, smp->binding);
}

TEST(VulkanShaderFormatTests, HelloCubeHlslCompilesAndReflectsExactOrbitGlobalsAndVertexLayout)
{
    const VulkanShaderFormat format{};

    const gp::String cubeHlsl(
        "float4x4 uMVP;\n"
        "float4x4 uModel;\n"
        "float4 uLightPosAndIntensity;\n"
        "float4 uCameraPosAndMode;\n"
        "struct VSInput {\n"
        "    float3 inPosition : POSITION;\n"
        "    float3 inColor    : COLOR0;\n"
        "    float3 inNormal   : NORMAL;\n"
        "};\n"
        "struct VSOutput {\n"
        "    float4 position             : SV_Position;\n"
        "    float3 color                : COLOR0;\n"
        "    float3 worldPos             : TEXCOORD0;\n"
        "    float3 worldNormal          : TEXCOORD1;\n"
        "    float4 lightPosAndIntensity : TEXCOORD2;\n"
        "    float4 cameraPosAndMode     : TEXCOORD3;\n"
        "};\n"
        "VSOutput mainVS(VSInput input) {\n"
        "    VSOutput output;\n"
        "    const float4 worldPos = mul(uModel, float4(input.inPosition, 1.0f));\n"
        "    output.position = mul(uMVP, float4(input.inPosition, 1.0f));\n"
        "    output.color = input.inColor;\n"
        "    output.worldPos = worldPos.xyz;\n"
        "    output.worldNormal = mul((float3x3)uModel, input.inNormal);\n"
        "    output.lightPosAndIntensity = uLightPosAndIntensity;\n"
        "    output.cameraPosAndMode = uCameraPosAndMode;\n"
        "    return output;\n"
        "}\n"
        "float4 mainPS(VSOutput input) : SV_Target0 {\n"
        "    if (input.cameraPosAndMode.w > 0.5f) { return float4(input.color, 1.0f); }\n"
        "    const float3 N = normalize(input.worldNormal);\n"
        "    const float3 L = normalize(input.lightPosAndIntensity.xyz - input.worldPos);\n"
        "    return float4(input.color * max(dot(N, L), 0.1f), 1.0f);\n"
        "}\n"
    );

    ShaderCompileRequest vsReq{};
    vsReq.virtualPath = gp::String("game://shaders/Cube.hlsl");
    vsReq.sourceOverride = cubeHlsl;
    vsReq.entryPoint = gp::String("mainVS");
    vsReq.frequency = rhi::shader::ShaderFrequency::Vertex;
    vsReq.targetFormat = ShaderTargetFormat::VulkanSM6;
    vsReq.shaderModel = ShaderModel::SM_6_0;
    vsReq.optimizationLevel = ShaderOptimizationLevel::Level3;
    vsReq.matrixPacking = ShaderMatrixPacking::ColumnMajor;

    ShaderCompileResult vsResult{};
    ASSERT_TRUE(format.compile(vsReq, nullptr, vsResult)) << vsResult.diagnostics.formatAll().cString();
    ASSERT_TRUE(vsResult.isValid());
    EXPECT_EQ(readU32(vsResult.bytecode, 0u), 0x53565047u);

    const ReflectedUniformBuffer* const globals = vsResult.reflection.findPackedGlobals();
    ASSERT_NE(globals, nullptr);
    EXPECT_EQ(globals->set, 0u);
    EXPECT_EQ(globals->binding, 0u);
    EXPECT_EQ(globals->byteSize, 160u);

    rhi::pipeline::VertexDeclarationElementList vertexElements{};
    gp::UInt16 vertexStride = 0u;
    ASSERT_TRUE(
        ShaderReflectionBridge::buildVertexDeclarationElements(vsResult.reflection, 0u, vertexElements, vertexStride)
    );
    ASSERT_EQ(vertexElements.size(), 3u);
    EXPECT_EQ(vertexStride, 36u);
    EXPECT_EQ(vertexElements[0u].offset, 0u);
    EXPECT_EQ(vertexElements[1u].offset, 12u);
    EXPECT_EQ(vertexElements[2u].offset, 24u);

    ShaderCompileRequest psReq = vsReq;
    psReq.entryPoint = gp::String("mainPS");
    psReq.frequency = rhi::shader::ShaderFrequency::Pixel;

    ShaderCompileResult psResult{};
    ASSERT_TRUE(format.compile(psReq, nullptr, psResult)) << psResult.diagnostics.formatAll().cString();
    ASSERT_TRUE(psResult.isValid());
    EXPECT_EQ(readU32(psResult.bytecode, 0u), 0x53565047u);
}

}   // namespace gp::shaderc::vulkan::tests
