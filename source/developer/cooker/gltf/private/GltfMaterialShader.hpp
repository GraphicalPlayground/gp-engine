// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "format/MaterialBlob.hpp"

namespace gp::cooker
{

/// @brief Builds and compiles the material graph of one glTF metallic-roughness material.
/// @details The graph is the fixed-function shading math of `VisBufferShadeBin.hlsl` written as nodes, so a compiled
///          material and the uber shader agree pixel for pixel:
///          - `baseColor = srgb(sample(BaseColor)).rgb * BaseColorFactor.rgb`, `opacity = .a * BaseColorFactor.a`;
///          - `metallic = saturate(orm.b * MetallicFactor)`, `roughness = saturate(orm.g * RoughnessFactor)`;
///          - `ambientOcclusion = lerp(1, orm.r, saturate(OcclusionStrength))`;
///          - `normal = float3(unpack(sample(Normal)).xy * NormalScale, .z)` (the host normalizes it);
///          - `emissive = srgb(sample(Emissive)).rgb * EmissiveFactor`, only when the factor is not black.
///          Every value is a parameter, so all glTF materials of one shape (masked, emissive) share one HLSL hash.
/// @param[in] material Cooked material record; its texture ids become the texture parameters.
/// @param[out] outChunk Receives the `MaterialShader` chunk payload.
/// @return False if the graph did not compile (logged).
[[nodiscard]] bool
    buildGltfMaterialShaderChunk(const asset::MaterialBlobData& material, gp::Vector<UInt8>& outChunk) noexcept;

}   // namespace gp::cooker
