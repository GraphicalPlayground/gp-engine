// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// The fixed half of every compiled material. `materialc` writes the other half: a generated header that defines the
// `GP_MATERIAL_*` macros below, includes this file, then defines
//
//   void evaluateMaterialVertex(MaterialVertexParameters parameters, inout MaterialVertexOutputs outputs);
//   void evaluateMaterialPixel(MaterialPixelParameters parameters, inout MaterialPixelOutputs outputs);
//
// A shading shader includes the generated header, fills the parameter structs, starts from
// `getDefaultMaterial*Outputs()` and calls the two functions. The generated code writes only the outputs the graph
// connects, so an unconnected output keeps the default below.
//
// Several materials in one shader (`MaterialShaderManager::buildSwitchHlsl`): the generated functions are declared
// through `GP_MATERIAL_SYMBOL`, so a shader that defines it as `name##_<hash>` before each header gets one pair of
// functions per material. It also defines `GP_MATERIAL_SWITCH`, because the structs below are then shared by all of them.
//
// The including shader declares the resources the material reads, before the include:
//
//   Texture2D gBindlessTextures[];        // Bindless heap the texture parameters index.
//   SamplerState gMaterialSampler;        // Sampler of every material texture.
//   ByteAddressBuffer gMaterialParameters; // Parameter blocks; `parameterOffset` selects one.
//
// Parameter block layout (mirrors `rendercore/public/material/CompiledMaterialLayout.hpp`; change both together):
// `GP_MATERIAL_PARAMETER_VECTORS` `float4`s, then `GP_MATERIAL_TEXTURE_PARAMETERS` bindless indices (`uint`).
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/material/MaterialTemplate.hlsli"`.

#pragma once

#include "/Engine/RenderCore/material/DualNumber.hlsli"

#define GP_MATERIAL_PARAMETER_VECTOR_BYTES      16u
#define GP_MAX_MATERIAL_PARAMETER_VECTORS       64
#define GP_MAX_MATERIAL_TEXTURE_PARAMETERS      16
#define GP_MAX_MATERIAL_CUSTOM_INTERPOLATORS    4

#define GP_MATERIAL_SHADING_MODEL_DEFAULT_LIT   0
#define GP_MATERIAL_SHADING_MODEL_UNLIT         1

#if !defined(GP_MATERIAL_SHADING_MODEL) || !defined(GP_MATERIAL_MASKED) || !defined(GP_MATERIAL_WPO) || \
    !defined(GP_MATERIAL_TWO_SIDED) || !defined(GP_MATERIAL_INTERPOLATOR_COUNT) ||                       \
    !defined(GP_MATERIAL_PARAMETER_VECTORS) || !defined(GP_MATERIAL_TEXTURE_PARAMETERS)
    #error "Include the header materialc generated, not MaterialTemplate.hlsli."
#endif

#if GP_MATERIAL_INTERPOLATOR_COUNT > GP_MAX_MATERIAL_CUSTOM_INTERPOLATORS
    #error "Too many custom interpolators."
#endif
#if GP_MATERIAL_PARAMETER_VECTORS > GP_MAX_MATERIAL_PARAMETER_VECTORS
    #error "Too many material parameter vectors."
#endif
#if GP_MATERIAL_TEXTURE_PARAMETERS > GP_MAX_MATERIAL_TEXTURE_PARAMETERS
    #error "Too many material texture parameters."
#endif

// HLSL has no zero-length arrays: a material without interpolators still declares one unused slot.
#if defined(GP_MATERIAL_SWITCH)
    #define GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE GP_MAX_MATERIAL_CUSTOM_INTERPOLATORS
#elif GP_MATERIAL_INTERPOLATOR_COUNT > 0
    #define GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE GP_MATERIAL_INTERPOLATOR_COUNT
#else
    #define GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE 1
#endif

#if !defined(GP_MATERIAL_SYMBOL)
    #define GP_MATERIAL_SYMBOL(name) name
#endif

/// Inputs of `evaluateMaterialVertex`, at one vertex.
struct MaterialVertexParameters
{
    float3 worldPosition;    // Before world position offset.
    float2 texCoord;         // UV set 0.
    float4 vertexColor;      // Linear RGBA.
    float time;              // Seconds; the previous frame's time for `makePreviousMaterialVertexParameters`.
    uint parameterOffset;    // Byte offset of the material's parameter block in `gMaterialParameters`.
};

/// Outputs of `evaluateMaterialVertex`.
struct MaterialVertexOutputs
{
    float3 worldPositionOffset;
    float4 interpolators[GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE];   // Custom vertex-to-pixel values.
};

/// Inputs of `evaluateMaterialPixel`, at one pixel. Every varying input carries its screen-space derivatives.
struct MaterialPixelParameters
{
    Dual<float2> texCoord;        // Seed: `VisBufferSurface.uv`, `uvDdx`, `uvDdy`.
    Dual<float3> worldPosition;
    Dual<float4> vertexColor;
    Dual<float4> interpolators[GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE];   // Barycentric blend of the vertex outputs.
    float time;
    uint parameterOffset;
    float textureMipBias;         // `log2` gradient scale; the upscaler's negative bias (P10.1).
};

/// Outputs of `evaluateMaterialPixel`.
struct MaterialPixelOutputs
{
    float3 baseColor;          // Linear.
    float metallic;
    float roughness;           // Perceptual.
    float3 normal;             // Tangent space, unit length.
    float3 emissive;           // Linear radiance.
    float opacity;             // Tested against the material's cutoff when masked.
    float ambientOcclusion;
};

MaterialVertexOutputs getDefaultMaterialVertexOutputs()
{
    MaterialVertexOutputs outputs;
    outputs.worldPositionOffset = float3(0.0f, 0.0f, 0.0f);
    [unroll] for (uint i = 0u; i < GP_MATERIAL_INTERPOLATOR_ARRAY_SIZE; ++i)
    {
        outputs.interpolators[i] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    return outputs;
}

MaterialPixelOutputs getDefaultMaterialPixelOutputs()
{
    MaterialPixelOutputs outputs;
    outputs.baseColor = float3(0.5f, 0.5f, 0.5f);
    outputs.metallic = 0.0f;
    outputs.roughness = 0.5f;
    outputs.normal = float3(0.0f, 0.0f, 1.0f);
    outputs.emissive = float3(0.0f, 0.0f, 0.0f);
    outputs.opacity = 1.0f;
    outputs.ambientOcclusion = 1.0f;
    return outputs;
}

/// Previous-frame vertex inputs, so a WPO material's motion vectors come from its previous-frame offset.
MaterialVertexParameters makePreviousMaterialVertexParameters(
    MaterialVertexParameters current,
    float3 previousWorldPosition,
    float previousTime
)
{
    MaterialVertexParameters previous = current;
    previous.worldPosition = previousWorldPosition;
    previous.time = previousTime;
    return previous;
}

float4 loadMaterialVector(uint parameterOffset, uint slot)
{
    return asfloat(gMaterialParameters.Load4(parameterOffset + slot * GP_MATERIAL_PARAMETER_VECTOR_BYTES));
}

/// Global parameter collection vector `slot`: the first `16 * 16` bytes of `gMaterialParameters`, shared by every
/// material (`GpuResourceManager::setMaterialCollectionVector`).
float4 loadMaterialCollectionVector(uint slot)
{
    return asfloat(gMaterialParameters.Load4(slot * GP_MATERIAL_PARAMETER_VECTOR_BYTES));
}

/// `vectorCount` is the calling material's `GP_MATERIAL_PARAMETER_VECTORS`: in a switch every material has its own.
uint loadMaterialTexture(uint parameterOffset, uint vectorCount, uint textureIndex)
{
    return gMaterialParameters.Load(
        parameterOffset + vectorCount * GP_MATERIAL_PARAMETER_VECTOR_BYTES + textureIndex * 4u
    );
}

/// Samples with the analytic UV gradients; `exp2(mipBias)` scales them, the gradient form of a mip bias.
float4 sampleMaterialTextureGrad(uint bindlessIndex, float2 uv, float2 uvDdx, float2 uvDdy, float mipBias)
{
    const float scale = exp2(mipBias);
    return gBindlessTextures[NonUniformResourceIndex(bindlessIndex)].SampleGrad(
        gMaterialSampler, uv, uvDdx * scale, uvDdy * scale
    );
}

/// Samples a UV with no screen-space derivative (a constant UV, or the vertex stage): the top mip.
float4 sampleMaterialTextureLevel(uint bindlessIndex, float2 uv)
{
    return gBindlessTextures[NonUniformResourceIndex(bindlessIndex)].SampleLevel(gMaterialSampler, uv, 0.0f);
}

/// sRGB to linear, as `DeferredCommon.hlsli:decodeSRGB` (color textures are bound with UNORM views).
float4 decodeMaterialSrgb(float4 srgbColor)
{
    const float3 low = srgbColor.rgb / 12.92f;
    const float3 high = pow((srgbColor.rgb + 0.055f) / 1.055f, 2.4f);
    return float4(lerp(high, low, step(srgbColor.rgb, 0.04045f)), srgbColor.a);
}

/// Two-channel tangent-space normal map to a unit vector, as the uber shader decodes it (`128` is zero).
float3 unpackMaterialNormalMap(float2 encoded)
{
    const float2 xy = encoded * (255.0f / 127.0f) - (128.0f / 127.0f);
    return float3(xy, sqrt(saturate(1.0f - dot(xy, xy))));
}
