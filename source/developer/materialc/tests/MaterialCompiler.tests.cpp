// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "MaterialCompiler.hpp"
#include "containers/strings/String.hpp"
#include "DxcCompiler.hpp"
#include "FileSystemIncludeResolver.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "platforms/base/system/Paths.hpp"
#include "ShaderCompileDesc.hpp"
#include <gtest/gtest.h>
#include <utility>

namespace gp::materialc::tests
{

namespace
{

/// @brief Virtual path the generated header is served at during the DXC check.
constexpr const char* kGeneratedMaterialPath = "/Engine/Generated/Material.hlsli";

/// @brief Builds a material that touches every node kind, both stages, both texture paths and an interpolator.
/// @param[out] outGraph Receives the graph.
void buildEveryNodeMaterial(MaterialGraph& outGraph)
{
    MaterialGraph& graph = outGraph;
    const MaterialNodeId uv = graph.addInput(MaterialNodeKind::TexCoord);
    const MaterialNodeId position = graph.addInput(MaterialNodeKind::WorldPosition);
    const MaterialNodeId color = graph.addInput(MaterialNodeKind::VertexColor);
    const MaterialNodeId time = graph.addInput(MaterialNodeKind::Time);
    const Float32 tint[4]{ 1.0f, 0.8f, 0.6f, 1.0f };
    const MaterialNodeId tintParameter = graph.addVectorParameter("Tint", tint);
    const MaterialNodeId tiling = graph.addScalarParameter("Tiling", 4.0f);
    const MaterialNodeId albedoTexture = graph.addTextureParameter("Albedo");
    const MaterialNodeId normalTexture = graph.addTextureParameter("Normal");

    // Vertex stage: a swaying offset and one interpolator.
    const MaterialNodeId sway = graph.addUnary(
        MaterialNodeKind::Sin, graph.addBinary(MaterialNodeKind::Add, time, graph.addSwizzle(position, "x"))
    );
    const MaterialNodeId swayVector = graph.addBinary(
        MaterialNodeKind::Append,
        graph.addBinary(MaterialNodeKind::Append, sway, graph.addConstant(0.0f)),
        graph.addConstant(0.0f)
    );
    graph.setOutput(
        MaterialOutput::WorldPositionOffset,
        graph.addBinary(MaterialNodeKind::Multiply, swayVector, graph.addConstant(0.05f))
    );
    const MaterialNodeId height = graph.addCustomInterpolator(graph.addSwizzle(position, "y"));

    // Pixel stage: a dual-UV sample (gradient path), a constant-UV sample (mip-0 path) and every math node.
    const MaterialNodeId tiledUv = graph.addBinary(MaterialNodeKind::Multiply, uv, tiling);
    const MaterialNodeId albedo = graph.addTextureSample(albedoTexture, tiledUv, MaterialTextureSampleMode::Color);
    const Float32 center[4]{ 0.5f, 0.5f, 0.0f, 0.0f };
    const MaterialNodeId normalSample =
        graph.addTextureSample(normalTexture, graph.addConstant(center, 2u), MaterialTextureSampleMode::Linear);
    const MaterialNodeId normal =
        graph.addUnary(MaterialNodeKind::NormalMapUnpack, graph.addSwizzle(normalSample, "xy"));
    const MaterialNodeId shaded = graph.addBinary(
        MaterialNodeKind::Multiply, graph.addSwizzle(albedo, "rgb"), graph.addSwizzle(tintParameter, "rgb")
    );
    const MaterialNodeId mixed =
        graph.addLerp(shaded, graph.addSwizzle(color, "rgb"), graph.addUnary(MaterialNodeKind::Saturate, height));
    graph.setOutput(MaterialOutput::BaseColor, graph.addUnary(MaterialNodeKind::Abs, mixed));
    graph.setOutput(MaterialOutput::Normal, graph.addUnary(MaterialNodeKind::Normalize, normal));

    const MaterialNodeId u = graph.addSwizzle(uv, "x");
    const MaterialNodeId v = graph.addSwizzle(uv, "y");
    const MaterialNodeId ridges =
        graph.addUnary(MaterialNodeKind::Frac, graph.addBinary(MaterialNodeKind::Divide, u, graph.addConstant(0.1f)));
    const MaterialNodeId steps = graph.addUnary(
        MaterialNodeKind::Floor, graph.addBinary(MaterialNodeKind::Multiply, v, graph.addConstant(8.0f))
    );
    const MaterialNodeId rough = graph.addBinary(
        MaterialNodeKind::Power, graph.addUnary(MaterialNodeKind::Sqrt, ridges), graph.addConstant(2.2f)
    );
    graph.setOutput(MaterialOutput::Roughness, graph.addBinary(MaterialNodeKind::Max, rough, graph.addConstant(0.04f)));
    graph.setOutput(
        MaterialOutput::Metallic,
        graph.addBinary(
            MaterialNodeKind::Min,
            graph.addBinary(MaterialNodeKind::Subtract, steps, graph.addUnary(MaterialNodeKind::Cos, u)),
            graph.addConstant(1.0f)
        )
    );
    graph.setOutput(
        MaterialOutput::Emissive,
        graph.addBinary(
            MaterialNodeKind::Multiply, graph.addSwizzle(albedo, "rgb"), graph.addBinary(MaterialNodeKind::Dot, uv, uv)
        )
    );
    graph.setOutput(MaterialOutput::Opacity, graph.addSwizzle(albedo, "a"));
    graph.setOutput(MaterialOutput::AmbientOcclusion, graph.addSwizzle(graph.addCollectionParameter(2u), "x"));
    graph.setMasked(true);
    graph.setTwoSided(true);
}

/// @brief Finds `source/runtime/rendercore/shaders` by walking up from the executable directory (`binaries/bin`).
/// @param[out] outDirectory Receives the directory.
/// @return True if found within 5 parent directories.
bool findRenderCoreShaderDirectory(gp::String& outDirectory)
{
    gp::String probe(gp::platform::Paths::executableDir());
    while (probe.size() > 1u && (probe[probe.size() - 1u] == '/' || probe[probe.size() - 1u] == '\\'))
    {
        probe.popBack();
    }
    for (UInt32 depth = 0u; depth <= 5u; ++depth)
    {
        gp::String candidate = probe;
        candidate.append("/source/runtime/rendercore/shaders");
        gp::String templateFile = candidate;
        templateFile.append("/material/MaterialTemplate.hlsli");
        if (gp::platform::FileSystem::isFile(templateFile))
        {
            outDirectory = std::move(candidate);
            return true;
        }
        const gp::USize lastSlash = probe.findLastOf("/\\");
        if (lastSlash == gp::String::npos || lastSlash == 0u)
        {
            break;
        }
        probe.resize(lastSlash);
    }
    return false;
}

/// @brief Compiles `material.hlsl` with the real template through a compute probe that plays the host shader.
/// @details The probe declares the resources the template requires, fills both parameter structs and reads every
///          output, so DXC type-checks the whole generated header with the engine's Vulkan options.
/// @param[in] material Compiled material.
/// @param[out] outOutput Receives the SPIR-V and diagnostics.
/// @return True on a successful compile.
bool compileWithDxc(const CompiledMaterial& material, shaderc::dxc::DxcCompileOutput& outOutput)
{
    gp::String shaderDirectory{};
    if (!findRenderCoreShaderDirectory(shaderDirectory))
    {
        ADD_FAILURE() << "source/runtime/rendercore/shaders not found above "
                      << gp::String(gp::platform::Paths::executableDir()).cString();
        return false;
    }

    shaderc::FileSystemIncludeResolver resolver{};
    if (!resolver.mountDirectory("/Engine/RenderCore", shaderDirectory.view()) ||
        !resolver.addVirtualFile(kGeneratedMaterialPath, material.hlsl.view()))
    {
        ADD_FAILURE() << "failed to set up the include resolver";
        return false;
    }

    gp::String source{};
    source.append("Texture2D gBindlessTextures[] : register(t0, space1);\n"
                  "SamplerState gMaterialSampler : register(s0);\n"
                  "ByteAddressBuffer gMaterialParameters : register(t0);\n"
                  "RWStructuredBuffer<float4> gResult : register(u0);\n"
                  "#include \"/Engine/Generated/Material.hlsli\"\n"
                  "[numthreads(64, 1, 1)]\n"
                  "void mainCS(uint3 id : SV_DispatchThreadID)\n"
                  "{\n"
                  "    MaterialVertexParameters vertexParameters = (MaterialVertexParameters)0;\n"
                  "    vertexParameters.worldPosition = float3(id);\n"
                  "    vertexParameters.texCoord = float2(id.xy) * 0.01f;\n"
                  "    vertexParameters.time = 1.0f;\n"
                  "    MaterialVertexOutputs vertexOutputs = getDefaultMaterialVertexOutputs();\n"
                  "    evaluateMaterialVertex(vertexParameters, vertexOutputs);\n"
                  "    MaterialPixelParameters pixelParameters = (MaterialPixelParameters)0;\n"
                  "    pixelParameters.texCoord = makeDual(vertexParameters.texCoord, float2(0.01f, 0.0f), "
                  "float2(0.0f, 0.01f));\n"
                  "    [unroll] for (uint i = 0u; i < GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE; ++i)\n"
                  "    {\n"
                  "        pixelParameters.interpolators[i] = dualConstant(vertexOutputs.interpolators[i]);\n"
                  "    }\n"
                  "    pixelParameters.time = 1.0f;\n"
                  "    MaterialPixelOutputs pixelOutputs = getDefaultMaterialPixelOutputs();\n"
                  "    evaluateMaterialPixel(pixelParameters, pixelOutputs);\n"
                  "    gResult[id.x] = float4(pixelOutputs.baseColor + pixelOutputs.normal + pixelOutputs.emissive + "
                  "vertexOutputs.worldPositionOffset, pixelOutputs.metallic + pixelOutputs.roughness + "
                  "pixelOutputs.opacity + pixelOutputs.ambientOcclusion);\n"
                  "}\n");

    shaderc::ShaderCompileRequest request{};
    request.virtualPath = gp::String("/Engine/Tests/MaterialProbe.hlsl");
    request.sourceOverride = std::move(source);
    request.entryPoint = gp::String("mainCS");
    request.debugName = gp::String("MaterialProbe");
    request.frequency = rhi::shader::ShaderFrequency::Compute;
    request.targetFormat = shaderc::ShaderTargetFormat::VulkanSM6;

    shaderc::dxc::DxcCompileOptions options{};
    options.targetIR = shaderc::dxc::DxcTargetIR::Spirv;
    options.vulkan.targetEnv = gp::String("vulkan1.2");
    options.vulkan.useDxLayout = true;
    options.vulkan.autoShiftBindings = true;
    return shaderc::dxc::DxcCompiler::compile(request, options, &resolver, outOutput) && outOutput.isValid();
}

/// @brief Compiles both materials into one compute shader, each header under its own symbol names, the way the
///        renderer's material switch links them.
/// @param[in] first First material.
/// @param[in] second Second material; its header must differ.
/// @param[out] outOutput Receives the SPIR-V and diagnostics.
/// @return True on a successful compile.
bool compilePairWithDxc(
    const CompiledMaterial& first, const CompiledMaterial& second, shaderc::dxc::DxcCompileOutput& outOutput
)
{
    gp::String shaderDirectory{};
    shaderc::FileSystemIncludeResolver resolver{};
    if (!findRenderCoreShaderDirectory(shaderDirectory) ||
        !resolver.mountDirectory("/Engine/RenderCore", shaderDirectory.view()) ||
        !resolver.addVirtualFile("/Engine/Generated/First.hlsli", first.hlsl.view()) ||
        !resolver.addVirtualFile("/Engine/Generated/Second.hlsli", second.hlsl.view()))
    {
        ADD_FAILURE() << "failed to set up the include resolver";
        return false;
    }

    gp::String source{};
    source.append("Texture2D gBindlessTextures[] : register(t0, space1);\n"
                  "SamplerState gMaterialSampler : register(s0);\n"
                  "ByteAddressBuffer gMaterialParameters : register(t0);\n"
                  "RWStructuredBuffer<float4> gResult : register(u0);\n"
                  "#define GP_MATERIAL_SWITCH 1\n"
                  "#define GP_MATERIAL_SYMBOL(name) name##_first\n"
                  "#include \"/Engine/Generated/First.hlsli\"\n"
                  "#undef GP_MATERIAL_SYMBOL\n"
                  "#undef GP_MATERIAL_SHADING_MODEL\n"
                  "#undef GP_MATERIAL_MASKED\n"
                  "#undef GP_MATERIAL_WPO\n"
                  "#undef GP_MATERIAL_TWO_SIDED\n"
                  "#undef GP_MATERIAL_INTERPOLATOR_COUNT\n"
                  "#undef GP_MATERIAL_PARAMETER_VECTORS\n"
                  "#undef GP_MATERIAL_TEXTURE_PARAMETERS\n"
                  "#define GP_MATERIAL_SYMBOL(name) name##_second\n"
                  "#include \"/Engine/Generated/Second.hlsli\"\n"
                  "[numthreads(64, 1, 1)]\n"
                  "void mainCS(uint3 id : SV_DispatchThreadID)\n"
                  "{\n"
                  "    MaterialVertexParameters vertexParameters = (MaterialVertexParameters)0;\n"
                  "    vertexParameters.worldPosition = float3(id);\n"
                  "    MaterialVertexOutputs vertexOutputs = getDefaultMaterialVertexOutputs();\n"
                  "    MaterialPixelParameters pixelParameters = (MaterialPixelParameters)0;\n"
                  "    pixelParameters.texCoord = makeDual(float2(id.xy), float2(0.01f, 0.0f), float2(0.0f, 0.01f));\n"
                  "    MaterialPixelOutputs pixelOutputs = getDefaultMaterialPixelOutputs();\n"
                  "    if ((id.x & 1u) == 0u)\n"
                  "    {\n"
                  "        evaluateMaterialVertex_first(vertexParameters, vertexOutputs);\n"
                  "        evaluateMaterialPixel_first(pixelParameters, pixelOutputs);\n"
                  "    }\n"
                  "    else\n"
                  "    {\n"
                  "        evaluateMaterialVertex_second(vertexParameters, vertexOutputs);\n"
                  "        evaluateMaterialPixel_second(pixelParameters, pixelOutputs);\n"
                  "    }\n"
                  "    gResult[id.x] = float4(pixelOutputs.baseColor + vertexOutputs.interpolators[0].rgb, 1.0f);\n"
                  "}\n");

    shaderc::ShaderCompileRequest request{};
    request.virtualPath = gp::String("/Engine/Tests/MaterialPairProbe.hlsl");
    request.sourceOverride = std::move(source);
    request.entryPoint = gp::String("mainCS");
    request.debugName = gp::String("MaterialPairProbe");
    request.frequency = rhi::shader::ShaderFrequency::Compute;
    request.targetFormat = shaderc::ShaderTargetFormat::VulkanSM6;

    shaderc::dxc::DxcCompileOptions options{};
    options.targetIR = shaderc::dxc::DxcTargetIR::Spirv;
    options.vulkan.targetEnv = gp::String("vulkan1.2");
    options.vulkan.useDxLayout = true;
    options.vulkan.autoShiftBindings = true;
    return shaderc::dxc::DxcCompiler::compile(request, options, &resolver, outOutput) && outOutput.isValid();
}

/// @brief Compiles `graph`, failing the test on an error.
/// @param[in] graph Graph to compile.
/// @return The compiled material.
CompiledMaterial compileOrFail(const MaterialGraph& graph)
{
    CompiledMaterial material{};
    gp::String error{};
    EXPECT_TRUE(compileMaterial(graph, material, error)) << error.cString();
    return material;
}

/// @brief Returns whether the vertex stage binds `output`.
/// @param[in] material Compiled material.
/// @param[in] output Output to look for.
/// @return True if bound.
bool hasVertexOutput(const CompiledMaterial& material, const MaterialOutput output)
{
    for (const IrOutputBinding& binding: material.vertexFunction.outputs)
    {
        if (binding.output == output)
        {
            return true;
        }
    }
    return false;
}

}   // namespace

TEST(MaterialCompilerTest, PermutationKeyDescribesTheCompiledMaterial)
{
    MaterialGraph graph{};
    buildEveryNodeMaterial(graph);

    const CompiledMaterial material = compileOrFail(graph);

    using rendercore::MaterialPermutationFlags;
    const rendercore::MaterialPermutationKey& key = material.key;
    EXPECT_NE(key.flags & MaterialPermutationFlags::Masked, MaterialPermutationFlags::None);
    EXPECT_NE(key.flags & MaterialPermutationFlags::TwoSided, MaterialPermutationFlags::None);
    EXPECT_NE(key.flags & MaterialPermutationFlags::WorldPositionOffset, MaterialPermutationFlags::None);
    EXPECT_EQ(key.flags & MaterialPermutationFlags::Layered, MaterialPermutationFlags::None);
    EXPECT_EQ(key.shadingModel, rendercore::MaterialShadingModel::DefaultLit);
    EXPECT_EQ(key.customInterpolatorCount, 1u);
    EXPECT_EQ(key.parameterVectorCount, 2u);
    EXPECT_EQ(key.textureParameterCount, 2u);
    EXPECT_NE(key.shaderHash, 0u);
    EXPECT_LT(material.stats.optimizedInstructionCount, material.stats.loweredInstructionCount);
}

TEST(MaterialCompilerTest, ParametersAreCompactedAndNumberedByName)
{
    MaterialGraph graph{};
    const MaterialNodeId zeta = graph.addScalarParameter("Zeta", 0.25f);
    static_cast<void>(graph.addScalarParameter("Middle", 9.0f));   // Never connected.
    const Float32 alphaDefault[4]{ 1.0f, 2.0f, 3.0f, 4.0f };
    const MaterialNodeId alpha = graph.addVectorParameter("Alpha", alphaDefault);
    const MaterialNodeId unusedTexture = graph.addTextureParameter("Unused");
    const MaterialNodeId mask = graph.addTextureParameter("Mask");
    static_cast<void>(unusedTexture);
    const MaterialNodeId sample =
        graph.addTextureSample(mask, graph.addInput(MaterialNodeKind::TexCoord), MaterialTextureSampleMode::Linear);
    graph.setOutput(
        MaterialOutput::Roughness, graph.addBinary(MaterialNodeKind::Multiply, zeta, graph.addSwizzle(sample, "r"))
    );
    graph.setOutput(MaterialOutput::BaseColor, alpha);

    const CompiledMaterial material = compileOrFail(graph);

    ASSERT_EQ(material.parameters.size(), 2u);
    EXPECT_EQ(material.parameters[0].name, gp::String("Alpha"));
    EXPECT_EQ(material.parameters[0].slot, 0u);
    EXPECT_EQ(material.parameters[0].kind, MaterialNodeKind::VectorParameter);
    EXPECT_FLOAT_EQ(material.parameters[0].defaultValue[3], 4.0f);
    EXPECT_EQ(material.parameters[1].name, gp::String("Zeta"));
    EXPECT_EQ(material.parameters[1].slot, 1u);
    EXPECT_FLOAT_EQ(material.parameters[1].defaultValue[0], 0.25f);
    ASSERT_EQ(material.textures.size(), 1u);
    EXPECT_EQ(material.textures[0].name, gp::String("Mask"));
    EXPECT_EQ(material.textures[0].slot, 0u);
    EXPECT_EQ(material.key.parameterVectorCount, 2u);
    EXPECT_EQ(material.key.textureParameterCount, 1u);
}

TEST(MaterialCompilerTest, ParameterDefaultsDoNotChangeTheShader)
{
    // An instance overrides values in the parameter block, never the shader: defaults must not reach the HLSL.
    const auto build = [](const Float32 defaultValue) -> CompiledMaterial
    {
        MaterialGraph graph{};
        const MaterialNodeId roughness = graph.addScalarParameter("Roughness", defaultValue);
        graph.setOutput(MaterialOutput::Roughness, roughness);
        return compileOrFail(graph);
    };

    const CompiledMaterial rough = build(0.9f);
    const CompiledMaterial smooth = build(0.1f);

    EXPECT_EQ(rough.hlsl, smooth.hlsl);
    EXPECT_EQ(rough.key, smooth.key);
    EXPECT_FLOAT_EQ(rough.parameters[0].defaultValue[0], 0.9f);
    EXPECT_FLOAT_EQ(smooth.parameters[0].defaultValue[0], 0.1f);
}

TEST(MaterialCompilerTest, ShaderHashTracksTheCodeAndIsStable)
{
    const auto build = [](const Float32 scale) -> CompiledMaterial
    {
        MaterialGraph graph{};
        const MaterialNodeId u = graph.addSwizzle(graph.addInput(MaterialNodeKind::TexCoord), "x");
        graph.setOutput(
            MaterialOutput::Roughness, graph.addBinary(MaterialNodeKind::Multiply, u, graph.addConstant(scale))
        );
        return compileOrFail(graph);
    };

    const CompiledMaterial first = build(2.0f);
    const CompiledMaterial again = build(2.0f);
    const CompiledMaterial other = build(3.0f);

    EXPECT_EQ(first.hlsl, again.hlsl);
    EXPECT_EQ(first.key.shaderHash, again.key.shaderHash);
    EXPECT_NE(first.key.shaderHash, other.key.shaderHash);
}

TEST(MaterialCompilerTest, OutputIsIndependentOfNodeInsertionOrder)
{
    MaterialGraph first{};
    {
        const MaterialNodeId uv = first.addInput(MaterialNodeKind::TexCoord);
        const MaterialNodeId a = first.addScalarParameter("A", 1.0f);
        const MaterialNodeId b = first.addScalarParameter("B", 2.0f);
        first.setOutput(
            MaterialOutput::Roughness,
            first.addBinary(
                MaterialNodeKind::Add, first.addBinary(MaterialNodeKind::Multiply, first.addSwizzle(uv, "x"), a), b
            )
        );
    }
    MaterialGraph second{};
    {
        const MaterialNodeId b = second.addScalarParameter("B", 2.0f);
        static_cast<void>(second.addScalarParameter("Dead", 0.0f));
        const MaterialNodeId a = second.addScalarParameter("A", 1.0f);
        const MaterialNodeId uv = second.addInput(MaterialNodeKind::TexCoord);
        second.setOutput(
            MaterialOutput::Roughness,
            second.addBinary(
                MaterialNodeKind::Add, b, second.addBinary(MaterialNodeKind::Multiply, a, second.addSwizzle(uv, "x"))
            )
        );
    }

    const CompiledMaterial a = compileOrFail(first);
    const CompiledMaterial b = compileOrFail(second);

    EXPECT_EQ(a.hlsl, b.hlsl);
    EXPECT_EQ(a.key, b.key);
}

TEST(MaterialCompilerTest, ZeroWorldPositionOffsetIsDroppedFromThePermutation)
{
    MaterialGraph graph{};
    const MaterialNodeId time = graph.addInput(MaterialNodeKind::Time);
    // `sin(0)` folds to 0, then its broadcast to `float3` folds to a constant zero vector.
    const MaterialNodeId zero = graph.addUnary(MaterialNodeKind::Sin, graph.addConstant(0.0f));
    graph.setOutput(MaterialOutput::WorldPositionOffset, zero);
    graph.setOutput(MaterialOutput::Roughness, graph.addUnary(MaterialNodeKind::Frac, time));

    const CompiledMaterial material = compileOrFail(graph);

    EXPECT_EQ(
        material.key.flags & rendercore::MaterialPermutationFlags::WorldPositionOffset,
        rendercore::MaterialPermutationFlags::None
    );
    EXPECT_FALSE(hasVertexOutput(material, MaterialOutput::WorldPositionOffset));
}

TEST(MaterialCompilerTest, UnreadInterpolatorsAreDroppedAndRenumbered)
{
    MaterialGraph graph{};
    const MaterialNodeId position = graph.addInput(MaterialNodeKind::WorldPosition);
    const MaterialNodeId color = graph.addInput(MaterialNodeKind::VertexColor);
    static_cast<void>(graph.addCustomInterpolator(position));         // Slot 0: the pixel stage never reads it.
    const MaterialNodeId tint = graph.addCustomInterpolator(color);   // Slot 1.
    graph.setOutput(MaterialOutput::BaseColor, graph.addSwizzle(tint, "rgb"));

    const CompiledMaterial material = compileOrFail(graph);

    EXPECT_EQ(material.key.customInterpolatorCount, 1u);
    EXPECT_TRUE(hasVertexOutput(material, MaterialOutput::CustomInterpolator0));
    EXPECT_FALSE(hasVertexOutput(material, MaterialOutput::CustomInterpolator1));
    for (const IrInstruction& instruction: material.pixelFunction.instructions)
    {
        if (instruction.op == IrOp::Interpolator)
        {
            EXPECT_EQ(instruction.immediate, 0u);
        }
    }
}

TEST(MaterialCompilerTest, CollectionParametersReadTheSharedBlockWithoutInstanceParameters)
{
    MaterialGraph graph{};
    const MaterialNodeId wetness = graph.addCollectionParameter(3u);
    graph.setOutput(MaterialOutput::Roughness, graph.addSwizzle(wetness, "y"));
    CompiledMaterial material{};
    gp::String error{};
    ASSERT_TRUE(compileMaterial(graph, material, error)) << error.cString();

    EXPECT_NE(material.hlsl.view().find("loadMaterialCollectionVector(3u)"), gp::StringView::npos);
    EXPECT_TRUE(material.parameters.isEmpty());
    EXPECT_EQ(material.key.parameterVectorCount, 0u);

    MaterialGraph outOfRange{};
    outOfRange.setOutput(
        MaterialOutput::Roughness,
        outOfRange.addSwizzle(outOfRange.addCollectionParameter(rendercore::kMaterialCollectionVectorCount), "x")
    );
    EXPECT_FALSE(compileMaterial(outOfRange, material, error));
    EXPECT_FALSE(error.isEmpty());
}

TEST(MaterialCompilerTest, GraphErrorsAreReported)
{
    {
        MaterialGraph graph{};
        const MaterialNodeId notATexture = graph.addScalarParameter("Scalar", 1.0f);
        const MaterialNodeId sample = graph.addTextureSample(
            notATexture, graph.addInput(MaterialNodeKind::TexCoord), MaterialTextureSampleMode::Linear
        );
        graph.setOutput(MaterialOutput::BaseColor, graph.addSwizzle(sample, "rgb"));
        CompiledMaterial material{};
        gp::String error{};
        EXPECT_FALSE(compileMaterial(graph, material, error));
        EXPECT_FALSE(error.isEmpty());
    }
    {
        MaterialGraph graph{};
        const MaterialNodeId interpolator =
            graph.addCustomInterpolator(graph.addInput(MaterialNodeKind::WorldPosition));
        graph.setOutput(
            MaterialOutput::WorldPositionOffset, interpolator
        );   // A pixel-stage value in the vertex stage.
        CompiledMaterial material{};
        gp::String error{};
        EXPECT_FALSE(compileMaterial(graph, material, error));
        EXPECT_FALSE(error.isEmpty());
    }
    {
        MaterialGraph graph{};
        static_cast<void>(graph.addScalarParameter("Same", 1.0f));
        const MaterialNodeId texture = graph.addTextureParameter("Same");
        const MaterialNodeId scalar = graph.addScalarParameter("Same", 1.0f);
        const MaterialNodeId sample = graph.addTextureSample(
            texture, graph.addInput(MaterialNodeKind::TexCoord), MaterialTextureSampleMode::Linear
        );
        graph.setOutput(
            MaterialOutput::Roughness,
            graph.addBinary(MaterialNodeKind::Multiply, scalar, graph.addSwizzle(sample, "r"))
        );
        CompiledMaterial material{};
        gp::String error{};
        EXPECT_FALSE(compileMaterial(graph, material, error));   // One name, two kinds.
        EXPECT_FALSE(error.isEmpty());
    }
}

TEST(MaterialCompilerTest, EmptyGraphCompilesWithDxc)
{
    const CompiledMaterial material = compileOrFail(MaterialGraph{});

    shaderc::dxc::DxcCompileOutput output{};
    EXPECT_TRUE(compileWithDxc(material, output)) << output.diagnostics.formatAll().cString() << "\n"
                                                  << material.hlsl.cString();
}

TEST(MaterialCompilerTest, PrefixedSymbolsLinkSeveralMaterialsIntoOneShader)
{
    MaterialGraph everyNode{};
    buildEveryNodeMaterial(everyNode);
    const CompiledMaterial first = compileOrFail(everyNode);

    // A different parameter block: its texture index sits at another offset than the first material's.
    MaterialGraph textured{};
    const MaterialNodeId texture = textured.addTextureParameter("Albedo");
    const MaterialNodeId sample = textured.addTextureSample(
        texture, textured.addInput(MaterialNodeKind::TexCoord), MaterialTextureSampleMode::Color
    );
    textured.setOutput(MaterialOutput::BaseColor, textured.addSwizzle(sample, "rgb"));
    const CompiledMaterial second = compileOrFail(textured);
    ASSERT_NE(first.key.shaderHash, second.key.shaderHash);
    ASSERT_NE(first.key.parameterVectorCount, second.key.parameterVectorCount);

    // The text holds no name derived from its own hash, so the same graph keeps giving the same bytes.
    EXPECT_NE(first.hlsl.view().find("GP_MATERIAL_SYMBOL(evaluateMaterialPixel)"), gp::StringView::npos);
    EXPECT_NE(first.hlsl.view().find("GP_MATERIAL_SYMBOL(evaluateMaterialVertex)"), gp::StringView::npos);
    EXPECT_EQ(compileOrFail(everyNode).hlsl, first.hlsl);

    shaderc::dxc::DxcCompileOutput output{};
    EXPECT_TRUE(compilePairWithDxc(first, second, output)) << output.diagnostics.formatAll().cString();
}

TEST(MaterialCompilerTest, EveryNodeMaterialCompilesWithDxc)
{
    MaterialGraph graph{};
    buildEveryNodeMaterial(graph);
    const CompiledMaterial material = compileOrFail(graph);

    // Both texture paths must be present, or the probe would not cover them.
    EXPECT_NE(material.hlsl.view().find("sampleMaterialTextureGrad"), gp::StringView::npos);
    EXPECT_NE(material.hlsl.view().find("sampleMaterialTextureLevel"), gp::StringView::npos);
    EXPECT_NE(material.hlsl.view().find("decodeMaterialSrgb"), gp::StringView::npos);

    shaderc::dxc::DxcCompileOutput output{};
    EXPECT_TRUE(compileWithDxc(material, output)) << output.diagnostics.formatAll().cString() << "\n"
                                                  << material.hlsl.cString();
}

}   // namespace gp::materialc::tests
