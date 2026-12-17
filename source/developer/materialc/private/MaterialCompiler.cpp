// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "MaterialCompiler.hpp"
#include "hashing/XxHash.hpp"
#include "hlsl/MaterialHlslEmitter.hpp"
#include "ir/MaterialIRLowering.hpp"
#include <utility>

namespace gp::materialc
{

namespace
{

/// @brief Adds one optimization round's counts to a running total.
/// @param[in,out] total Running total.
/// @param[in] round Round to add.
void accumulate(IrOptimizeStats& total, const IrOptimizeStats& round) noexcept
{
    total.foldedCount += round.foldedCount;
    total.simplifiedCount += round.simplifiedCount;
    total.mergedCount += round.mergedCount;
    total.removedCount += round.removedCount;
}

/// @brief Optimizes both stages and adds their counts to `stats`.
/// @param[in,out] material Material whose functions are optimized.
void optimizeBothStages(CompiledMaterial& material) noexcept
{
    IrOptimizeStats round{};
    optimizeIrFunction(material.vertexFunction, round);
    accumulate(material.stats.optimize, round);
    optimizeIrFunction(material.pixelFunction, round);
    accumulate(material.stats.optimize, round);
}

/// @brief Marks every `immediate` an operation reads.
/// @param[in] function Function to scan.
/// @param[in] op Operation whose immediate is an index.
/// @param[in,out] isUsed One flag per index.
void markUsedImmediates(const IrFunction& function, const IrOp op, gp::Vector<UInt8>& isUsed) noexcept
{
    for (const IrInstruction& instruction: function.instructions)
    {
        if (instruction.op == op && instruction.immediate < isUsed.size())
        {
            isUsed[instruction.immediate] = 1u;
        }
    }
}

/// @brief Builds an order-preserving remap that drops unused indices.
/// @param[in] isUsed One flag per index.
/// @param[out] outRemap Receives the new index of each used index (`kInvalidIrValue` for dropped ones).
/// @return Number of surviving indices.
UInt32 buildCompaction(const gp::Vector<UInt8>& isUsed, gp::Vector<UInt32>& outRemap) noexcept
{
    outRemap.resize(isUsed.size(), kInvalidIrValue);
    UInt32 next = 0u;
    for (UInt32 i = 0u; i < isUsed.size(); ++i)
    {
        if (isUsed[i] != 0u)
        {
            outRemap[i] = next++;
        }
    }
    return next;
}

/// @brief Rewrites the immediates of one operation through a remap.
/// @param[in,out] function Function to rewrite.
/// @param[in] op Operation whose immediate is an index.
/// @param[in] remap New index per old index.
void remapImmediates(IrFunction& function, const IrOp op, const gp::Vector<UInt32>& remap) noexcept
{
    for (IrInstruction& instruction: function.instructions)
    {
        if (instruction.op == op)
        {
            instruction.immediate = remap[instruction.immediate];
        }
    }
}

/// @brief Copies the surviving parameters into the compiled table, in their new slot order.
/// @param[in] source Lowering's table.
/// @param[in] remap New slot per old index.
/// @param[out] outTable Receives the compiled table.
void collectParameters(
    const gp::Vector<MaterialParameterInfo>& source,
    const gp::Vector<UInt32>& remap,
    gp::Vector<CompiledMaterialParameter>& outTable
) noexcept
{
    for (UInt32 i = 0u; i < source.size(); ++i)
    {
        if (remap[i] == kInvalidIrValue)
        {
            continue;
        }
        CompiledMaterialParameter parameter{};
        parameter.name = source[i].name;
        parameter.kind = source[i].kind;
        parameter.slot = remap[i];
        for (UInt32 lane = 0u; lane < 4u; ++lane)
        {
            parameter.defaultValue[lane] = source[i].defaultValue[lane];
        }
        outTable.pushBack(std::move(parameter));
    }
}

/// @brief Drops a world position offset that folded to a constant zero.
/// @param[in,out] function Vertex function.
void dropZeroWorldPositionOffset(IrFunction& function) noexcept
{
    for (UInt32 i = 0u; i < function.outputs.size(); ++i)
    {
        const IrOutputBinding binding = function.outputs[i];
        if (binding.output != MaterialOutput::WorldPositionOffset)
        {
            continue;
        }
        const IrInstruction& value = function.instructions[binding.value];
        const bool isZero = value.op == IrOp::Constant && value.constant[0] == 0.0f && value.constant[1] == 0.0f &&
                            value.constant[2] == 0.0f;
        if (isZero)
        {
            function.outputs.removeAt(i);
        }
        return;
    }
}

}   // namespace

bool compileMaterial(const MaterialGraph& graph, CompiledMaterial& outMaterial, gp::String& outError) noexcept
{
    outMaterial = CompiledMaterial{};
    MaterialLoweringResult lowered{};
    if (!lowerMaterialGraph(graph, lowered, outError))
    {
        return false;
    }
    outMaterial.vertexFunction = std::move(lowered.vertexFunction);
    outMaterial.pixelFunction = std::move(lowered.pixelFunction);
    outMaterial.stats.loweredInstructionCount = static_cast<UInt32>(
        outMaterial.vertexFunction.instructions.size() + outMaterial.pixelFunction.instructions.size()
    );

    optimizeBothStages(outMaterial);
    dropZeroWorldPositionOffset(outMaterial.vertexFunction);

    // Compaction: keep what the optimized code reads, renumbered in order.
    gp::Vector<UInt8> usedParameters{};
    gp::Vector<UInt8> usedTextures{};
    gp::Vector<UInt8> usedInterpolators{};
    usedParameters.resize(lowered.parameters.size(), 0u);
    usedTextures.resize(lowered.textures.size(), 0u);
    usedInterpolators.resize(rendercore::kMaxMaterialCustomInterpolators, 0u);
    for (const IrFunction* const function: { &outMaterial.vertexFunction, &outMaterial.pixelFunction })
    {
        markUsedImmediates(*function, IrOp::Parameter, usedParameters);
        markUsedImmediates(*function, IrOp::TextureSample, usedTextures);
    }
    markUsedImmediates(outMaterial.pixelFunction, IrOp::Interpolator, usedInterpolators);

    gp::Vector<UInt32> parameterRemap{};
    gp::Vector<UInt32> textureRemap{};
    gp::Vector<UInt32> interpolatorRemap{};
    const UInt32 parameterCount = buildCompaction(usedParameters, parameterRemap);
    const UInt32 textureCount = buildCompaction(usedTextures, textureRemap);
    const UInt32 interpolatorCount = buildCompaction(usedInterpolators, interpolatorRemap);
    if (parameterCount > rendercore::kMaxMaterialParameterVectors)
    {
        outError = gp::String("too many parameters (rendercore::kMaxMaterialParameterVectors)");
        return false;
    }
    if (textureCount > rendercore::kMaxMaterialTextureParameters)
    {
        outError = gp::String("too many texture parameters (rendercore::kMaxMaterialTextureParameters)");
        return false;
    }

    for (IrFunction* const function: { &outMaterial.vertexFunction, &outMaterial.pixelFunction })
    {
        remapImmediates(*function, IrOp::Parameter, parameterRemap);
        remapImmediates(*function, IrOp::TextureSample, textureRemap);
    }
    remapImmediates(outMaterial.pixelFunction, IrOp::Interpolator, interpolatorRemap);

    gp::Vector<IrOutputBinding> vertexOutputs{};
    for (const IrOutputBinding& binding: outMaterial.vertexFunction.outputs)
    {
        if (binding.output < MaterialOutput::CustomInterpolator0)
        {
            vertexOutputs.pushBack(binding);
            continue;
        }
        const UInt32 index =
            static_cast<UInt32>(binding.output) - static_cast<UInt32>(MaterialOutput::CustomInterpolator0);
        if (interpolatorRemap[index] != kInvalidIrValue)
        {
            const UInt32 output = static_cast<UInt32>(MaterialOutput::CustomInterpolator0) + interpolatorRemap[index];
            vertexOutputs.pushBack(IrOutputBinding{ static_cast<MaterialOutput>(output), binding.value });
        }
    }
    outMaterial.vertexFunction.outputs = std::move(vertexOutputs);

    optimizeBothStages(outMaterial);
    outMaterial.stats.optimizedInstructionCount = static_cast<UInt32>(
        outMaterial.vertexFunction.instructions.size() + outMaterial.pixelFunction.instructions.size()
    );
    collectParameters(lowered.parameters, parameterRemap, outMaterial.parameters);
    collectParameters(lowered.textures, textureRemap, outMaterial.textures);

    using rendercore::MaterialPermutationFlags;
    rendercore::MaterialPermutationKey& key = outMaterial.key;
    key.flags = MaterialPermutationFlags::None;
    if (graph.isMasked())
    {
        key.flags |= MaterialPermutationFlags::Masked;
    }
    if (graph.isTwoSided())
    {
        key.flags |= MaterialPermutationFlags::TwoSided;
    }
    for (const IrOutputBinding& binding: outMaterial.vertexFunction.outputs)
    {
        if (binding.output == MaterialOutput::WorldPositionOffset)
        {
            key.flags |= MaterialPermutationFlags::WorldPositionOffset;
        }
    }
    key.shadingModel = graph.getShadingModel();
    key.customInterpolatorCount = static_cast<UInt8>(interpolatorCount);
    key.parameterVectorCount = static_cast<UInt8>(parameterCount);
    key.textureParameterCount = static_cast<UInt8>(textureCount);

    MaterialHlslDesc desc{};
    desc.flags = key.flags;
    desc.shadingModel = key.shadingModel;
    desc.interpolatorCount = interpolatorCount;
    desc.parameterVectorCount = parameterCount;
    desc.textureParameterCount = textureCount;
    emitMaterialHlsl(outMaterial.vertexFunction, outMaterial.pixelFunction, desc, outMaterial.hlsl);

    gp::hashing::XxHash64 hasher{};
    hasher.update(static_cast<const void*>(outMaterial.hlsl.data()), outMaterial.hlsl.size());
    key.shaderHash = hasher.finalize();
    return true;
}

}   // namespace gp::materialc
