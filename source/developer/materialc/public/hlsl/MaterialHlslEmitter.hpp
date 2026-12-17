// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "ir/MaterialIR.hpp"
#include "material/CompiledMaterialLayout.hpp"
#include "MaterialC.hpp"

namespace gp::materialc
{

/// @brief Virtual path of the template every generated material includes.
inline constexpr const char* kMaterialTemplateVirtualPath = "/Engine/RenderCore/material/MaterialTemplate.hlsli";

/// @brief Material-wide facts the generated header states as `GP_MATERIAL_*` macros.
struct MaterialHlslDesc
{
    rendercore::MaterialPermutationFlags flags{ rendercore::MaterialPermutationFlags::None };   ///< Permutation bits.
    rendercore::MaterialShadingModel shadingModel{ rendercore::MaterialShadingModel::DefaultLit };   ///< Lighting.
    UInt32 interpolatorCount{ 0u };       ///< Custom interpolators written by the vertex stage.
    UInt32 parameterVectorCount{ 0u };    ///< `float4` vectors of the parameter block.
    UInt32 textureParameterCount{ 0u };   ///< Texture indices of the parameter block.
};

/// @brief Writes the generated half of a material: macros, the template include, and both stage functions.
/// @details One SSA instruction becomes one `const` local named after its value id (`v7`), in instruction order, so
///          the HLSL reads like the IR. In the pixel stage a value is a `Dual<floatN>` exactly when it varies across
///          the screen and some texture UV depends on it; every other value stays a plain `floatN`. A sample whose UV
///          is dual becomes `SampleGrad` with the carried gradients; any other sample reads the top mip. Floats are
///          written with the shortest round-trip spelling, so the bytes are a pure function of the IR.
/// @param[in] vertexFunction Optimized vertex stage.
/// @param[in] pixelFunction Optimized pixel stage.
/// @param[in] desc Material-wide macros.
/// @param[out] outHlsl Receives the generated header.
GP_MATERIALC_API void emitMaterialHlsl(
    const IrFunction& vertexFunction, const IrFunction& pixelFunction, const MaterialHlslDesc& desc, gp::String& outHlsl
) noexcept;

}   // namespace gp::materialc
