// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Evaluates a material at a surface point outside the screen-space shading bins: a ray hit or a surface cache card
// texel. These shaders meet any material, so they cannot be compiled for one like `VisBufferShadeBin.hlsl` is:
// - With `GP_COMPILED_MATERIAL`, `GP_COMPILED_MATERIAL_HEADER` is the switch header
//   (`MaterialShaderManager::buildSwitchHlsl`): one case per compiled shader, keyed by `GpuMaterial.reserved.y`.
// - Without it, or for a material no case covers, the fixed-function material table is sampled, as in `GBuffer.hlsl`.
//
// The including shader declares, before the include: `gBindlessTextures`, `gMaterialSampler`, and
// `gMaterialParameters` when `GP_COMPILED_MATERIAL` is set.

#pragma once

#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"
#include "/Engine/Shaders/private/scene/GpuScene.hlsli"
#if GP_COMPILED_MATERIAL
    #include GP_COMPILED_MATERIAL_HEADER
#endif

/// Point a material is evaluated at. The derivatives span one footprint: a pixel, a card texel or a ray cone.
struct SurfaceMaterialInputs
{
    float3 worldPosition;
    float3 worldPositionDdx;
    float3 worldPositionDdy;
    float2 uv;
    float2 uvDdx;
    float2 uvDdy;
    float time;    // Seconds.
};

struct SurfaceMaterial
{
    float3 baseColor;        // Linear.
    float metallic;
    float roughness;         // Perceptual.
    float3 tangentNormal;    // Tangent space, unit length.
    float3 emissive;         // Linear radiance.
    float opacity;           // Tested against `materialParams.z` by the caller.
};

float4 sampleSurfaceTexture(uint slot, SurfaceMaterialInputs inputs)
{
    return gBindlessTextures[NonUniformResourceIndex(slot)].SampleGrad(
        gMaterialSampler, inputs.uv, inputs.uvDdx, inputs.uvDdy
    );
}

/// Fixed-function evaluation, with the texture conventions of `GBuffer.hlsl`.
SurfaceMaterial evaluateUberSurfaceMaterial(GpuMaterial material, SurfaceMaterialInputs inputs)
{
    SurfaceMaterial surface;
    const float4 baseColor = sampleSurfaceTexture(material.textures0.x, inputs);
    surface.baseColor = decodeSRGB(baseColor.rgb) * material.baseColorFactor.rgb;
    surface.opacity = baseColor.a * material.baseColorFactor.a;

    const float4 metallicRoughness = sampleSurfaceTexture(material.textures0.y, inputs);
    surface.metallic = saturate(metallicRoughness.b * material.materialParams.x);
    surface.roughness = saturate(metallicRoughness.g * material.materialParams.y);

    float3 tangentNormal;
    tangentNormal.xy = sampleSurfaceTexture(material.textures0.z, inputs).xy * (255.0f / 127.0f) - (128.0f / 127.0f);
    tangentNormal.z = sqrt(saturate(1.0f - dot(tangentNormal.xy, tangentNormal.xy)));
    tangentNormal.xy *= material.materialParams.w;
    surface.tangentNormal = tangentNormal * rsqrt(max(dot(tangentNormal, tangentNormal), 1e-8f));

    surface.emissive =
        decodeSRGB(sampleSurfaceTexture(material.textures1.x, inputs).rgb) * material.emissiveOcclusion.rgb;
    return surface;
}

#if GP_COMPILED_MATERIAL
MaterialVertexOutputs evaluateSurfaceVertexStage(
    GpuMaterial material, SurfaceMaterialInputs inputs, float3 worldPosition, float2 uv
)
{
    MaterialVertexParameters parameters;
    parameters.worldPosition = worldPosition;
    parameters.texCoord = uv;
    parameters.vertexColor = float4(1.0f, 1.0f, 1.0f, 1.0f);
    parameters.time = inputs.time;
    parameters.parameterOffset = material.reserved.x;
    MaterialVertexOutputs outputs = getDefaultMaterialVertexOutputs();
    evaluateSwitchMaterialVertex(material.reserved.y, parameters, outputs);
    return outputs;
}
#endif

/// Evaluates `material` through its compiled shader when the switch has it, else through the uber path.
SurfaceMaterial evaluateSurfaceMaterial(GpuMaterial material, SurfaceMaterialInputs inputs)
{
#if GP_COMPILED_MATERIAL
    if (hasSwitchMaterial(material.reserved.y))
    {
        // shortcut: the vertex stage runs at the point, not at the triangle's corners: exact while the interpolators
        // are linear in position and UV; fetch the three corners with the first graph that needs more.
        const MaterialVertexOutputs center =
            evaluateSurfaceVertexStage(material, inputs, inputs.worldPosition, inputs.uv);
        const MaterialVertexOutputs right = evaluateSurfaceVertexStage(
            material, inputs, inputs.worldPosition + inputs.worldPositionDdx, inputs.uv + inputs.uvDdx
        );
        const MaterialVertexOutputs down = evaluateSurfaceVertexStage(
            material, inputs, inputs.worldPosition + inputs.worldPositionDdy, inputs.uv + inputs.uvDdy
        );

        MaterialPixelParameters parameters;
        parameters.texCoord = makeDual(inputs.uv, inputs.uvDdx, inputs.uvDdy);
        parameters.worldPosition = makeDual(inputs.worldPosition, inputs.worldPositionDdx, inputs.worldPositionDdy);
        parameters.vertexColor = dualConstant(float4(1.0f, 1.0f, 1.0f, 1.0f));
        [unroll] for (uint i = 0u; i < GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE; ++i)
        {
            parameters.interpolators[i] = makeDual(
                center.interpolators[i],
                right.interpolators[i] - center.interpolators[i],
                down.interpolators[i] - center.interpolators[i]
            );
        }
        parameters.time = inputs.time;
        parameters.parameterOffset = material.reserved.x;
        parameters.textureMipBias = 0.0f;
        MaterialPixelOutputs outputs = getDefaultMaterialPixelOutputs();
        evaluateSwitchMaterialPixel(material.reserved.y, parameters, outputs);

        SurfaceMaterial surface;
        surface.baseColor = outputs.baseColor;
        surface.metallic = saturate(outputs.metallic);
        surface.roughness = saturate(outputs.roughness);
        surface.tangentNormal = outputs.normal;
        surface.emissive = outputs.emissive;
        surface.opacity = outputs.opacity;
        return surface;
    }
#endif
    return evaluateUberSurfaceMaterial(material, inputs);
}

/// World-space shading normal of a surface seen from `viewDirection` (unit, away from the surface). A back face is
/// flipped, and a mapped normal that turns away from the viewer falls back to the vertex normal.
float3 getSurfaceShadingNormal(
    float3 worldNormal, float4 worldTangent, float3 tangentNormal, float3 viewDirection
)
{
    const float side = (dot(worldNormal, viewDirection) < 0.0f) ? -1.0f : 1.0f;
    const float3 tangent = worldTangent.xyz - worldNormal * dot(worldTangent.xyz, worldNormal);
    const float tangentLength = length(tangent);
    if (tangentLength > 1e-4f)
    {
        const float3 T = tangent / tangentLength;
        const float3 B = cross(worldNormal, T) * ((worldTangent.w < 0.0f) ? -1.0f : 1.0f);
        const float3 mapped =
            normalize(T * tangentNormal.x + B * tangentNormal.y + worldNormal * tangentNormal.z) * side;
        if (dot(mapped, viewDirection) > 0.0f)
        {
            return mapped;
        }
    }
    return worldNormal * side;
}
