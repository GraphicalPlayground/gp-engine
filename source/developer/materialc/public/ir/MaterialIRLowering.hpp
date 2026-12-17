// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "graph/MaterialGraph.hpp"
#include "ir/MaterialIR.hpp"
#include "MaterialC.hpp"

namespace gp::materialc
{

/// @brief One parameter of a material, as lowering found it in the graph.
struct MaterialParameterInfo
{
    gp::String name{};                                            ///< Unique name.
    MaterialNodeKind kind{ MaterialNodeKind::ScalarParameter };   ///< Scalar, vector or texture parameter.
    Float32 defaultValue[4]{ 0.0f, 0.0f, 0.0f, 0.0f };            ///< Parent material value (`x` for a scalar).
};

/// @brief Both stages of a material in SSA form, plus the parameters they index.
struct MaterialLoweringResult
{
    IrFunction vertexFunction{};                      ///< World position offset and custom interpolators.
    IrFunction pixelFunction{};                       ///< Pixel attributes.
    gp::Vector<MaterialParameterInfo> parameters{};   ///< Scalar and vector parameters; `IrOp::Parameter` index.
    gp::Vector<MaterialParameterInfo> textures{};     ///< Texture parameters; `IrOp::TextureSample` index.
};

/// @brief Lowers a material graph to one typed SSA function per stage.
/// @details Walks only the nodes the stage's outputs reach, in node order (inputs always precede their users), and
///          gives every value an explicit width: a scalar operand of a vector operation becomes an explicit broadcast
///          `Swizzle`, an output wider than its field is truncated. Parameters and textures are numbered in name
///          order, so the numbering does not depend on the order nodes were added.
/// @param[in] graph Graph to lower.
/// @param[out] outResult Receives both functions and the parameter tables.
/// @param[out] outError Receives `"node <id>: <reason>"` on failure.
/// @return False on a type error (mismatched widths, bad swizzle, missing operand) or a stage error (a custom
///         interpolator read by the vertex stage).
[[nodiscard]] GP_MATERIALC_API bool
    lowerMaterialGraph(const MaterialGraph& graph, MaterialLoweringResult& outResult, gp::String& outError) noexcept;

}   // namespace gp::materialc
