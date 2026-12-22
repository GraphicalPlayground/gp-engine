// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "GltfMaterialShader.hpp"
#include "graph/MaterialGraph.hpp"
#include "logging/LogMacros.hpp"
#include "MaterialCompiler.hpp"

namespace gp::cooker
{

namespace
{

GP_DEFINE_LOG_CATEGORY_INLINE(LogGltfMaterialShader, gp::log::LogLevel::Info, gp::log::LogLevel::Trace);

/// @brief Builds the glTF metallic-roughness graph documented on `buildGltfMaterialShaderChunk`.
/// @param[in] material Cooked material record.
/// @param[out] outGraph Receives the graph.
void buildGltfMaterialGraph(const asset::MaterialBlobData& material, materialc::MaterialGraph& outGraph) noexcept
{
    using materialc::MaterialNodeId;
    using materialc::MaterialNodeKind;
    using materialc::MaterialOutput;
    using materialc::MaterialTextureSampleMode;
    materialc::MaterialGraph& g = outGraph;

    const MaterialNodeId uv = g.addInput(MaterialNodeKind::TexCoord);
    const MaterialNodeId baseColorFactor = g.addVectorParameter("BaseColorFactor", material.baseColorFactor);
    const MaterialNodeId baseColor =
        g.addTextureSample(g.addTextureParameter("BaseColor"), uv, MaterialTextureSampleMode::Color);
    g.setOutput(
        MaterialOutput::BaseColor,
        g.addBinary(MaterialNodeKind::Multiply, g.addSwizzle(baseColor, "xyz"), g.addSwizzle(baseColorFactor, "xyz"))
    );
    g.setOutput(
        MaterialOutput::Opacity,
        g.addBinary(MaterialNodeKind::Multiply, g.addSwizzle(baseColor, "w"), g.addSwizzle(baseColorFactor, "w"))
    );

    const MaterialNodeId orm =
        g.addTextureSample(g.addTextureParameter("OcclusionRoughnessMetallic"), uv, MaterialTextureSampleMode::Linear);
    const auto scaleChannel = [&g, orm](const gp::StringView channel, const MaterialNodeId factor) -> MaterialNodeId
    {
        return g.addUnary(
            MaterialNodeKind::Saturate, g.addBinary(MaterialNodeKind::Multiply, g.addSwizzle(orm, channel), factor)
        );
    };
    g.setOutput(
        MaterialOutput::Metallic, scaleChannel("z", g.addScalarParameter("MetallicFactor", material.metallicFactor))
    );
    g.setOutput(
        MaterialOutput::Roughness, scaleChannel("y", g.addScalarParameter("RoughnessFactor", material.roughnessFactor))
    );
    const MaterialNodeId occlusionStrength =
        g.addUnary(MaterialNodeKind::Saturate, g.addScalarParameter("OcclusionStrength", material.occlusionStrength));
    g.setOutput(
        MaterialOutput::AmbientOcclusion, g.addLerp(g.addConstant(1.0f), g.addSwizzle(orm, "x"), occlusionStrength)
    );

    const MaterialNodeId normalSample =
        g.addTextureSample(g.addTextureParameter("Normal"), uv, MaterialTextureSampleMode::Linear);
    const MaterialNodeId normal = g.addUnary(MaterialNodeKind::NormalMapUnpack, g.addSwizzle(normalSample, "xy"));
    const MaterialNodeId scaledXy = g.addBinary(
        MaterialNodeKind::Multiply,
        g.addSwizzle(normal, "xy"),
        g.addScalarParameter("NormalScale", material.normalScale)
    );
    g.setOutput(MaterialOutput::Normal, g.addBinary(MaterialNodeKind::Append, scaledXy, g.addSwizzle(normal, "z")));

    // The uber shader skips emissive for a black factor (`GpuMaterialFlags::HasEmissive`): so does the graph.
    const bool hasEmissive =
        material.emissiveFactor[0] > 0.0f || material.emissiveFactor[1] > 0.0f || material.emissiveFactor[2] > 0.0f;
    if (hasEmissive)
    {
        const Float32 emissiveFactor[4] = {
            material.emissiveFactor[0], material.emissiveFactor[1], material.emissiveFactor[2], 0.0f
        };
        const MaterialNodeId emissive =
            g.addTextureSample(g.addTextureParameter("Emissive"), uv, MaterialTextureSampleMode::Color);
        g.setOutput(
            MaterialOutput::Emissive,
            g.addBinary(
                MaterialNodeKind::Multiply,
                g.addSwizzle(emissive, "xyz"),
                g.addSwizzle(g.addVectorParameter("EmissiveFactor", emissiveFactor), "xyz")
            )
        );
    }

    g.setMasked(material.alphaMode == asset::MaterialAlphaMode::Mask);
    g.setTwoSided(material.isDoubleSided != 0u);
}

/// @brief Returns the texture a named glTF texture parameter reads.
/// @param[in] material Cooked material record.
/// @param[in] name Texture parameter name.
/// @return The cooked texture id (may be `kInvalidAssetId`).
[[nodiscard]] asset::AssetId
    findGltfTexture(const asset::MaterialBlobData& material, const gp::StringView name) noexcept
{
    asset::MaterialTextureSlot slot = asset::MaterialTextureSlot::BaseColor;
    if (name == "OcclusionRoughnessMetallic")
    {
        slot = asset::MaterialTextureSlot::OcclusionRoughnessMetallic;
    }
    else if (name == "Normal")
    {
        slot = asset::MaterialTextureSlot::Normal;
    }
    else if (name == "Emissive")
    {
        slot = asset::MaterialTextureSlot::Emissive;
    }
    return material.textures[static_cast<UInt32>(slot)];
}

}   // namespace

bool buildGltfMaterialShaderChunk(const asset::MaterialBlobData& material, gp::Vector<UInt8>& outChunk) noexcept
{
    materialc::MaterialGraph graph;
    buildGltfMaterialGraph(material, graph);

    materialc::CompiledMaterial compiled;
    gp::String error;
    if (!materialc::compileMaterial(graph, compiled, error))
    {
        GP_LOG_ERROR(LogGltfMaterialShader, "glTF material graph did not compile: {}", error.view());
        return false;
    }

    gp::Vector<asset::MaterialParameterBlobEntry> entries;
    entries.reserve(compiled.parameters.size() + compiled.textures.size());
    for (const materialc::CompiledMaterialParameter& parameter: compiled.parameters)
    {
        asset::MaterialParameterBlobEntry& entry = entries.emplaceBack();
        entry.name = parameter.name.view();
        entry.record.kind = parameter.kind == materialc::MaterialNodeKind::VectorParameter
                                ? asset::MaterialParameterKind::Vector
                                : asset::MaterialParameterKind::Scalar;
        entry.record.slot = static_cast<UInt8>(parameter.slot);
        for (UInt32 i = 0u; i < 4u; ++i)
        {
            entry.record.value[i] = parameter.defaultValue[i];
        }
    }
    for (const materialc::CompiledMaterialParameter& texture: compiled.textures)
    {
        asset::MaterialParameterBlobEntry& entry = entries.emplaceBack();
        entry.name = texture.name.view();
        entry.record.kind = asset::MaterialParameterKind::Texture;
        entry.record.slot = static_cast<UInt8>(texture.slot);
        entry.record.texture = findGltfTexture(material, texture.name.view());
        entry.record.textureFallback = texture.name.view() == "Normal" ? asset::MaterialTextureFallback::FlatNormal
                                                                       : asset::MaterialTextureFallback::White;
    }

    const rendercore::MaterialPermutationKey& key = compiled.key;
    asset::MaterialShaderBlobHeader header{};
    header.shaderHash = key.shaderHash;
    header.permutationFlags = static_cast<UInt8>(key.flags);
    header.shadingModel = static_cast<UInt8>(key.shadingModel);
    header.customInterpolatorCount = key.customInterpolatorCount;
    header.parameterVectorCount = key.parameterVectorCount;
    header.textureParameterCount = key.textureParameterCount;
    asset::writeMaterialShaderChunk(
        header,
        gp::ConstVectorView<asset::MaterialParameterBlobEntry>(entries.data(), entries.size()),
        compiled.hlsl.view(),
        outChunk
    );
    return true;
}

}   // namespace gp::cooker
