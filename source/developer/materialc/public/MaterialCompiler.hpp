// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "graph/MaterialGraph.hpp"
#include "ir/MaterialIR.hpp"
#include "ir/MaterialIROptimizer.hpp"
#include "material/CompiledMaterialLayout.hpp"
#include "MaterialC.hpp"

namespace gp::materialc
{

/// @brief One parameter of a compiled material and where its value lives in the parameter block.
struct CompiledMaterialParameter
{
    gp::String name{};                                            ///< Parameter name.
    MaterialNodeKind kind{ MaterialNodeKind::ScalarParameter };   ///< Scalar, vector or texture parameter.
    UInt32 slot{ 0u };   ///< Vector slot (`float4` index) or texture index in the parameter block.
    Float32 defaultValue[4]{ 0.0f, 0.0f, 0.0f, 0.0f };   ///< Parent material value.
};

/// @brief Instruction counts through the pipeline, for tests and the compile report.
struct MaterialCompileStats
{
    UInt32 loweredInstructionCount{ 0u };     ///< Both stages, straight out of lowering.
    UInt32 optimizedInstructionCount{ 0u };   ///< Both stages, as emitted.
    IrOptimizeStats optimize{};               ///< Summed over both stages and both optimization rounds.
};

/// @brief Everything a host needs to build and feed a material shader.
/// @details Only the parameters and textures the optimized code still reads are kept; each kind is numbered in name
///          order. A material instance fills a parameter block with that layout
///          (`rendercore::getMaterialParameterBlockBytes`) and never changes the shader.
struct CompiledMaterial
{
    rendercore::MaterialPermutationKey key{};             ///< Shader identity; `key.shaderHash` hashes `hlsl`.
    gp::String hlsl{};                                    ///< Generated header (includes `MaterialTemplate.hlsli`).
    gp::Vector<CompiledMaterialParameter> parameters{};   ///< Scalar and vector parameters, by slot.
    gp::Vector<CompiledMaterialParameter> textures{};     ///< Texture parameters, by index.
    IrFunction vertexFunction{};                          ///< Optimized vertex stage.
    IrFunction pixelFunction{};                           ///< Optimized pixel stage.
    MaterialCompileStats stats{};                         ///< Instruction counts.
};

/// @brief Compiles a material graph: graph -> typed SSA IR -> optimized canonical IR -> HLSL + permutation key.
/// @details Mirrors the reference split of a graph compiler (graph to IR, then IR to a fragment that fills one fixed
///          template), in five steps:
///          1. `lowerMaterialGraph`: one typed SSA function per stage.
///          2. `optimizeIrFunction` on both: folding, CSE, dead-code elimination.
///          3. Compaction: a world position offset that folded to zero is dropped (no WPO permutation), and the
///             parameters, textures and custom interpolators no optimized instruction reads are removed; survivors
///             are renumbered in order.
///          4. `optimizeIrFunction` again, so the renumbered code is canonical too.
///          5. `emitMaterialHlsl`, then the XXH64 of its bytes into the permutation key.
///          Equal graphs give equal bytes, whatever order their nodes were added in.
/// @param[in] graph Graph to compile.
/// @param[out] outMaterial Receives the compiled material.
/// @param[out] outError Receives the reason on failure.
/// @return False on a graph error or when the material exceeds a `rendercore::kMaxMaterial*` limit.
[[nodiscard]] GP_MATERIALC_API bool
    compileMaterial(const MaterialGraph& graph, CompiledMaterial& outMaterial, gp::String& outError) noexcept;

}   // namespace gp::materialc
