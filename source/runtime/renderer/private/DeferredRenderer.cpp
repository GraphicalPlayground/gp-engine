// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "DeferredRenderer.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandTypes.hpp"
#include "core/ClearValueBinding.hpp"
#include "device/DynamicRHI.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "maths/vector/Vector4.hpp"
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/BoundShaderState.hpp"
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/PipelineEnums.hpp"
#include "pipeline/RasterizerStateDesc.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "pipeline/VertexDeclarationDesc.hpp"
#include "RDGBuilder.hpp"
#include "RDGHost.hpp"
#include "RDGPassBuilder.hpp"
#include "RDGResourcePool.hpp"
#include "RDGResourceResolver.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "SceneRenderView.hpp"
#include "SceneTextures.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/PixelShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "shaders/VertexShader.hpp"
#include "views/ViewDesc.hpp"
#include <cmath>
#include <cstring>

namespace gp::renderer
{

namespace
{

using gp::rdg::PipelineHandle;
using gp::rdg::RDGBufferHandle;
using gp::rdg::RDGPassBuilder;
using gp::rdg::RDGPassExecutionContext;
using gp::rdg::RDGPassFlags;
using gp::rdg::RDGSRVHandle;
using gp::rdg::RDGTextureHandle;
using gp::rdg::RDGUAVHandle;
using gp::rdg::RuntimePSOCache;
using gp::rdg::RuntimeShaderRegistry;
using gp::rdg::ShaderAssetHandle;
using gp::rhi::command::RenderTargetLoadAction;
using gp::rhi::command::RenderTargetStoreAction;
using gp::rhi::resource::TextureCreateDesc;
using gp::rhi::resource::TextureCreateFlags;
using gp::rhi::sync::ResourceAccess;

/// @brief Screen tile edge, in pixels, of the light culling grid (`GP_LIGHT_TILE_SIZE`).
constexpr gp::UInt32 kLightTileSize = 16u;

/// @brief `UInt32` slots per tile: slot 0 holds the count, the rest light indices (`GP_MAX_LIGHTS_PER_TILE`).
constexpr gp::UInt32 kMaxLightsPerTile = 64u;

/// @brief Number of log2-luminance histogram bins (`GP_HISTOGRAM_BIN_COUNT`).
constexpr gp::UInt32 kHistogramBinCount = 256u;

/// @brief Resolution of each quadrant of the 2x2 octahedral SkyIBL atlas (`256x256` total).
constexpr gp::UInt32 kIBLQuadrantSize = 128u;

/// @brief Minimum log2 luminance covered by the auto-exposure histogram.
constexpr gp::Float32 kHistogramMinLog2Lum = -8.0f;

/// @brief Log2 luminance range covered by the auto-exposure histogram (`[-8, +4]` EV).
constexpr gp::Float32 kHistogramLog2LumRange = 12.0f;

/// @brief Formats of the four G-buffer targets, in MRT order (A: albedo, B: normal, C: metallic/roughness/AO, D:
/// emissive).
constexpr gp::rhi::PixelFormat kGBufferFormats[4u] = { gp::rhi::PixelFormat::R8G8B8A8_UNorm,
                                                       gp::rhi::PixelFormat::R10G10B10A2_UNorm,
                                                       gp::rhi::PixelFormat::R8G8B8A8_UNorm,
                                                       gp::rhi::PixelFormat::R16G16B16A16_Float };

/// @brief Pass names for the four directional shadow cascades.
constexpr const char* kShadowCascadeNames[DeferredRenderer::kShadowCascadeCount] = {
    "ShadowCascade0", "ShadowCascade1", "ShadowCascade2", "ShadowCascade3"
};

/// @brief `$Globals` of `SceneGeometry.hlsli` (shadow cascades, depth pre-pass, and G-buffer vertex stages).
struct SceneDrawGlobals
{
    gp::Float32 mvp[16];
    gp::Float32 model[16];
    gp::Float32 baseColorFactor[4];
    gp::Float32 materialParams[4];
    gp::Float32 emissiveOcclusion[4];
};

/// @brief `$Globals` of `Velocity.hlsl`.
struct VelocityDrawGlobals
{
    gp::Float32 jitteredMVP[16];
    gp::Float32 currUnjitteredMVP[16];
    gp::Float32 prevUnjitteredMVP[16];
    gp::Float32 alphaParams[4];
};

/// @brief `$Globals` of `SkyIBL.hlsl`.
struct SkyIBLGlobals
{
    gp::Float32 sunDirection[4];
    gp::Float32 skyParams[4];
};

/// @brief `$Globals` of `LightCull.hlsl`.
struct LightCullGlobals
{
    gp::Float32 inverseViewProjection[16];
    gp::UInt32 grid[4];
    gp::Float32 lightPositionRadius[kMaxSceneLights][4];
};

/// @brief `$Globals` of `SSAO.hlsl`.
struct SSAOGlobals
{
    gp::Float32 viewProjection[16];
    gp::Float32 inverseViewProjection[16];
    gp::Float32 params[4];
};

/// @brief `$Globals` of `SSAOBlur.hlsl`.
struct SSAOBlurGlobals
{
    gp::Float32 params[4];
};

/// @brief `$Globals` of `DeferredLighting.hlsl`.
struct LightingGlobals
{
    gp::Float32 inverseViewProjection[16];
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16];
    gp::Float32 cascadeSplits[4];
    gp::Float32 shadowParams[4];
    gp::Float32 cameraPosition[4];
    gp::Float32 sunDirection[4];
    gp::UInt32 grid[4];
    gp::Float32 lightPositionRadius[kMaxSceneLights][4];
    gp::Float32 lightColorIntensity[kMaxSceneLights][4];
};

/// @brief `$Globals` of `TAA.hlsl`.
struct TAAGlobals
{
    gp::Float32 inverseViewProjection[16];
    gp::Float32 prevViewProjection[16];
    gp::Float32 params[4];
};

/// @brief `$Globals` of `LuminanceHistogram.hlsl`.
struct HistogramGlobals
{
    gp::Float32 params[4];
};

/// @brief `$Globals` of `AutoExposure.hlsl`.
struct AutoExposureGlobals
{
    gp::Float32 params0[4];
    gp::Float32 params1[4];
};

/// @brief `$Globals` of `Bloom.hlsl`.
struct BloomGlobals
{
    gp::Float32 params[4];
};

/// @brief `$Globals` of `Tonemap.hlsl`.
struct TonemapGlobals
{
    gp::Float32 params[4];
    gp::Float32 postParams[4];
};

/// @brief `$Globals` of `BufferVisualization.hlsl`.
struct BufferVisualizationGlobals
{
    gp::Float32 inverseViewProjection[16];
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16];
    gp::Float32 cascadeSplits[4];
    gp::Float32 shadowParams[4];
    gp::Float32 cameraPosition[4];
    gp::Float32 params[4];
    gp::UInt32 mode[4];
};

/// @brief `$Globals` of `BuildHZB.hlsl`.
struct BuildHZBGlobals
{
    gp::Float32 sourceSize[4];
};

/// @brief `$Globals` of `InstanceCull.hlsl`.
struct InstanceCullGlobals
{
    gp::Float32 prevViewProj[16];
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16];
    gp::Float32 frustumPlanes[6][4];
    gp::Float32 cullParams[4];
    gp::Float32 hzbSize[4];
    gp::Float32 drawSpheres[DeferredRenderer::kMaxCulledDraws][4];
    gp::UInt32 drawIndexCounts[DeferredRenderer::kMaxCulledDraws / 4u][4];
};

/// @brief `$Globals` of `DebugInspect.hlsl`.
struct DebugInspectGlobals
{
    gp::Float32 params[4];
};

/// @brief Everything a pass body needs to resolve shaders and pipelines; pointers into the persistent host.
struct PassResources
{
    const RuntimeShaderRegistry* shaders{ nullptr };
    RuntimePSOCache* pipelines{ nullptr };
};

/// @brief Pass data of the scene-geometry passes (shadow cascades, depth pre-pass, G-buffer).
struct GeometryPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    gp::Float32 viewProjection[16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle vertexShader{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* sampler{ nullptr };
    RDGBufferHandle indirectArgs{};
    gp::UInt32 indirectBaseSlot{ 0u };
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
    bool bindsMetallicRoughness{ false };
};

/// @brief Pass data of the screen-space velocity pass.
struct VelocityPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    gp::Float32 jitteredViewProj[16]{};
    gp::Float32 currUnjitteredViewProj[16]{};
    gp::Float32 prevUnjitteredViewProj[16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle vertexShader{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* sampler{ nullptr };
    RDGBufferHandle indirectArgs{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the GPU frustum + Hi-Z instance culling pass.
struct InstanceCullPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    gp::Float32 unjitteredViewProj[16]{};
    gp::Float32 prevViewProj[16]{};
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };
    RDGTextureHandle prevHzb{};
    RDGUAVHandle indirectArgs{};
    gp::UInt32 hzbWidth{ 16u };
    gp::UInt32 hzbHeight{ 16u };
    bool enableFrustum{ true };
    bool enableHZB{ false };
};

/// @brief Pass data of the 5-mip conservative Hi-Z pyramid builder pass.
struct BuildHZBPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle sceneDepth{};
    RDGUAVHandle hzbMips[DeferredRenderer::kHzbMipCount]{};
    gp::UInt32 sourceWidth{ 1u };
    gp::UInt32 sourceHeight{ 1u };
    gp::UInt32 hzbWidth{ 16u };
    gp::UInt32 hzbHeight{ 16u };
};

/// @brief Pass data of the procedural SkyIBL compute pass.
struct SkyIBLPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGUAVHandle skyIBL{};
};

/// @brief Pass data of the light-cull pass.
struct LightCullPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    gp::Float32 inverseViewProjection[16]{};
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle sceneDepth{};
    RDGUAVHandle lightGrid{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the SSAO pass.
struct SSAOPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle sceneDepth{};
    RDGTextureHandle gbufferB{};
    RDGUAVHandle output{};
    SSAOGlobals globals{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the SSAO bilateral blur pass.
struct SSAOBlurPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle ssaoRaw{};
    RDGTextureHandle sceneDepth{};
    RDGUAVHandle output{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the lighting pass.
struct LightingPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    gp::Float32 inverseViewProjection[16]{};
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};
    gp::Float32 cascadeSplits[4]{};
    gp::Float32 shadowTexelSize{ 0.0f };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle gbuffers[4]{};
    RDGTextureHandle sceneDepth{};
    RDGSRVHandle lightGrid{};
    RDGTextureHandle shadowCascades[DeferredRenderer::kShadowCascadeCount]{};
    RDGTextureHandle ssao{};
    RDGTextureHandle skyIBL{};
    RDGUAVHandle output{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the TAA resolve pass.
struct TAAPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle currentColor{};
    RDGTextureHandle sceneDepth{};
    RDGTextureHandle velocity{};
    RDGTextureHandle historyColor{};
    RDGUAVHandle output{};
    TAAGlobals globals{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the histogram clear pass.
struct HistogramClearPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGUAVHandle histogram{};
};

/// @brief Pass data of the luminance histogram pass.
struct HistogramPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGTextureHandle sceneColor{};
    RDGUAVHandle histogram{};
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
};

/// @brief Pass data of the auto-exposure reduction & adaptation pass.
struct AutoExposurePassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    RDGSRVHandle histogram{};
    RDGSRVHandle prevExposure{};
    RDGUAVHandle outputExposure{};
    AutoExposureGlobals globals{};
};

/// @brief Pass data of each bloom pass (downsample and upsample).
struct BloomPassData
{
    PassResources resources{};
    const SceneRenderView* view{ nullptr };
    PipelineHandle pipeline{};
    ShaderAssetHandle computeShader{};
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle source{};
    RDGUAVHandle output{};
    BloomGlobals globals{};
    gp::UInt32 outWidth{ 0u };
    gp::UInt32 outHeight{ 0u };
};

/// @brief Pass data of the buffer visualization pass.
struct BufferVisualizationPassData
{
    PassResources resources{};
    PipelineHandle pipeline{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle textures[5]{};
    RDGSRVHandle lightGrid{};
    RDGTextureHandle ssao{};
    RDGTextureHandle velocity{};
    RDGTextureHandle bloom{};
    RDGTextureHandle shadowCascades[DeferredRenderer::kShadowCascadeCount]{};
    BufferVisualizationGlobals globals{};
};

/// @brief Pass data of the tonemap pass.
struct TonemapPassData
{
    PassResources resources{};
    PipelineHandle pipeline{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
    RDGTextureHandle sceneColorHDR{};
    RDGTextureHandle bloom{};
    RDGSRVHandle exposure{};
    TonemapGlobals globals{};
    gp::UInt32 outputWidth{ 0u };
    gp::UInt32 outputHeight{ 0u };
};

/// @brief Pass data of the live RDG texture inspector pass.
struct DebugInspectPassData
{
    PassResources resources{};
    PipelineHandle pipeline{};
    ShaderAssetHandle pixelShader{};
    gp::rhi::pipeline::SamplerState* pointClampSampler{ nullptr };
    RDGTextureHandle inspectTexture{};
    DebugInspectGlobals globals{};
    gp::UInt32 outputWidth{ 0u };
    gp::UInt32 outputHeight{ 0u };
};

/// @brief Column-major 4x4 product `lhs * rhs`.
void multiplyColumnMajor(
    const gp::Float32 (&lhs)[16], const gp::Float32 (&rhs)[16], gp::Float32 (&outResult)[16]
) noexcept
{
    for (gp::UInt32 column = 0u; column < 4u; ++column)
    {
        for (gp::UInt32 row = 0u; row < 4u; ++row)
        {
            gp::Float32 sum = 0.0f;
            for (gp::UInt32 k = 0u; k < 4u; ++k)
            {
                sum += lhs[k * 4u + row] * rhs[column * 4u + k];
            }
            outResult[column * 4u + row] = sum;
        }
    }
}

/// @brief Transforms a 3D point `(x, y, z, 1)` by column-major 4x4 `matrix` with perspective divide.
void transformPointPerspective(
    const gp::Float32 (&matrix)[16],
    const gp::Float32 x,
    const gp::Float32 y,
    const gp::Float32 z,
    gp::Float32 (&outPoint)[3]
) noexcept
{
    const gp::Float32 rx = matrix[0] * x + matrix[4] * y + matrix[8] * z + matrix[12];
    const gp::Float32 ry = matrix[1] * x + matrix[5] * y + matrix[9] * z + matrix[13];
    const gp::Float32 rz = matrix[2] * x + matrix[6] * y + matrix[10] * z + matrix[14];
    const gp::Float32 rw = matrix[3] * x + matrix[7] * y + matrix[11] * z + matrix[15];
    const gp::Float32 invW = (std::fabs(rw) > 1e-6f) ? (1.0f / rw) : 1.0f;
    outPoint[0] = rx * invW;
    outPoint[1] = ry * invW;
    outPoint[2] = rz * invW;
}

/// @brief Evaluates the 1-based Halton radical-inverse sequence for `base` (`2` or `3`).
[[nodiscard]] gp::Float32 computeHalton(gp::UInt32 index, const gp::UInt32 base) noexcept
{
    gp::Float32 f = 1.0f;
    gp::Float32 r = 0.0f;
    const gp::Float32 invBase = 1.0f / static_cast<gp::Float32>(base);
    while (index > 0u)
    {
        f *= invBase;
        r += f * static_cast<gp::Float32>(index % base);
        index /= base;
    }
    return r;
}

/// @brief Builds a column-major 2D NDC translation matrix for sub-pixel TAA jitter.
void makeJitterMatrix(const gp::Float32 ndcOffsetX, const gp::Float32 ndcOffsetY, gp::Float32 (&outMatrix)[16]) noexcept
{
    std::memset(outMatrix, 0, sizeof(outMatrix));
    outMatrix[0] = 1.0f;
    outMatrix[5] = 1.0f;
    outMatrix[10] = 1.0f;
    outMatrix[12] = ndcOffsetX;
    outMatrix[13] = ndcOffsetY;
    outMatrix[15] = 1.0f;
}

/// @brief Computes four texel-snapped directional shadow cascade view-projection matrices from the camera frustum.
void computeShadowCascades(
    const SceneRenderView& view,
    const gp::UInt32 shadowMapSize,
    const gp::Float32 shadowMaxDistance,
    gp::Float32 (&outCascadeVP)[DeferredRenderer::kShadowCascadeCount][16],
    gp::Float32 (&outCascadeSplits)[4]
) noexcept
{
    const gp::Float32 nearPlane = (view.nearPlane > 0.001f) ? view.nearPlane : 0.1f;
    const gp::Float32 farPlane = (view.farPlane > nearPlane + 0.1f) ? view.farPlane : 100.0f;
    const gp::Float32 shadowFar = (shadowMaxDistance < farPlane) ? shadowMaxDistance : farPlane;
    const gp::Float32 clampedFar = (shadowFar > nearPlane + 0.5f) ? shadowFar : (nearPlane + 10.0f);

    // Practical logarithmic-linear split blend (lambda = 0.55).
    constexpr gp::Float32 kLambda = 0.55f;
    const gp::Float32 ratio = clampedFar / nearPlane;
    for (gp::UInt32 c = 0u; c < DeferredRenderer::kShadowCascadeCount; ++c)
    {
        const gp::Float32 p =
            static_cast<gp::Float32>(c + 1u) / static_cast<gp::Float32>(DeferredRenderer::kShadowCascadeCount);
        const gp::Float32 logSplit = nearPlane * std::pow(ratio, p);
        const gp::Float32 linSplit = nearPlane + (clampedFar - nearPlane) * p;
        outCascadeSplits[c] = linSplit + kLambda * (logSplit - linSplit);
    }

    // Reconstruct the 8 corners of the full camera frustum in world space.
    gp::Float32 nearCorners[4][3]{};
    gp::Float32 farCorners[4][3]{};
    constexpr gp::Float32 kNdcXY[4][2] = {
        { -1.0f, -1.0f },
        {  1.0f, -1.0f },
        { -1.0f,  1.0f },
        {  1.0f,  1.0f }
    };
    for (gp::UInt32 k = 0u; k < 4u; ++k)
    {
        transformPointPerspective(view.inverseViewProjection, kNdcXY[k][0], kNdcXY[k][1], 0.0f, nearCorners[k]);
        transformPointPerspective(view.inverseViewProjection, kNdcXY[k][0], kNdcXY[k][1], 1.0f, farCorners[k]);
    }

    // Light orthonormal basis: light travels along `forward = -sunDir`.
    gp::Float32 sx = view.sunDirection[0];
    gp::Float32 sy = view.sunDirection[1];
    gp::Float32 sz = view.sunDirection[2];
    const gp::Float32 sLen = std::sqrt(sx * sx + sy * sy + sz * sz);
    if (sLen > 1e-5f)
    {
        sx /= sLen;
        sy /= sLen;
        sz /= sLen;
    }
    else
    {
        sx = 0.0f;
        sy = 1.0f;
        sz = 0.0f;
    }
    const gp::Float32 fx = -sx;
    const gp::Float32 fy = -sy;
    const gp::Float32 fz = -sz;

    const gp::Float32 upRefX = (std::fabs(fy) < 0.99f) ? 0.0f : 1.0f;
    const gp::Float32 upRefY = (std::fabs(fy) < 0.99f) ? 1.0f : 0.0f;
    const gp::Float32 upRefZ = 0.0f;

    gp::Float32 rx = fy * upRefZ - fz * upRefY;
    gp::Float32 ry = fz * upRefX - fx * upRefZ;
    gp::Float32 rz = fx * upRefY - fy * upRefX;
    const gp::Float32 rLen = std::sqrt(rx * rx + ry * ry + rz * rz);
    if (rLen > 1e-6f)
    {
        rx /= rLen;
        ry /= rLen;
        rz /= rLen;
    }
    const gp::Float32 ux = ry * fz - rz * fy;
    const gp::Float32 uy = rz * fx - rx * fz;
    const gp::Float32 uz = rx * fy - ry * fx;

    const gp::Float32 invFrustumRange = 1.0f / (farPlane - nearPlane);
    const gp::Float32 mapSizeFloat = static_cast<gp::Float32>((shadowMapSize > 0u) ? shadowMapSize : 1024u);

    gp::Float32 prevSplit = nearPlane;
    for (gp::UInt32 c = 0u; c < DeferredRenderer::kShadowCascadeCount; ++c)
    {
        const gp::Float32 currSplit = outCascadeSplits[c];
        const gp::Float32 t0 = (prevSplit - nearPlane) * invFrustumRange;
        const gp::Float32 t1 = (currSplit - nearPlane) * invFrustumRange;
        prevSplit = currSplit;

        gp::Float32 corners[8][3]{};
        gp::Float32 center[3] = { 0.0f, 0.0f, 0.0f };
        for (gp::UInt32 k = 0u; k < 4u; ++k)
        {
            for (gp::UInt32 a = 0u; a < 3u; ++a)
            {
                corners[k][a] = nearCorners[k][a] + (farCorners[k][a] - nearCorners[k][a]) * t0;
                corners[k + 4u][a] = nearCorners[k][a] + (farCorners[k][a] - nearCorners[k][a]) * t1;
                center[a] += corners[k][a] + corners[k + 4u][a];
            }
        }
        center[0] *= 0.125f;
        center[1] *= 0.125f;
        center[2] *= 0.125f;

        gp::Float32 radius = 1.0f;
        for (gp::UInt32 k = 0u; k < 8u; ++k)
        {
            const gp::Float32 dx = corners[k][0] - center[0];
            const gp::Float32 dy = corners[k][1] - center[1];
            const gp::Float32 dz = corners[k][2] - center[2];
            const gp::Float32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist > radius)
            {
                radius = dist;
            }
        }
        // Round radius to 1/16m increments so rotation does not cause sub-texel swimming.
        radius = std::ceil(radius * 16.0f) / 16.0f;

        // Texel-snap center along light right/up axes.
        const gp::Float32 texelWorldSize = (2.0f * radius) / mapSizeFloat;
        const gp::Float32 projR = center[0] * rx + center[1] * ry + center[2] * rz;
        const gp::Float32 projU = center[0] * ux + center[1] * uy + center[2] * uz;
        const gp::Float32 projF = center[0] * fx + center[1] * fy + center[2] * fz;
        const gp::Float32 snappedR = std::floor(projR / texelWorldSize) * texelWorldSize;
        const gp::Float32 snappedU = std::floor(projU / texelWorldSize) * texelWorldSize;

        const gp::Float32 snappedCenter[3] = { rx * snappedR + ux * snappedU + fx * projF,
                                               ry * snappedR + uy * snappedU + fy * projF,
                                               rz * snappedR + uz * snappedU + fz * projF };

        constexpr gp::Float32 kCasterPullBack = 25.0f;
        const gp::Float32 eyeX = snappedCenter[0] + sx * (radius + kCasterPullBack);
        const gp::Float32 eyeY = snappedCenter[1] + sy * (radius + kCasterPullBack);
        const gp::Float32 eyeZ = snappedCenter[2] + sz * (radius + kCasterPullBack);

        // Right-handed light view matrix (`-forward` is +Z in view space, matching camera convention).
        gp::Float32 lightView[16]{};
        lightView[0] = rx;
        lightView[4] = ry;
        lightView[8] = rz;
        lightView[12] = -(rx * eyeX + ry * eyeY + rz * eyeZ);

        lightView[1] = ux;
        lightView[5] = uy;
        lightView[9] = uz;
        lightView[13] = -(ux * eyeX + uy * eyeY + uz * eyeZ);

        lightView[2] = -fx;
        lightView[6] = -fy;
        lightView[10] = -fz;
        lightView[14] = (fx * eyeX + fy * eyeY + fz * eyeZ);

        lightView[15] = 1.0f;

        const gp::Float32 orthoNear = 0.1f;
        const gp::Float32 orthoFar = 2.0f * radius + kCasterPullBack * 2.0f;
        gp::Float32 lightOrtho[16]{};
        lightOrtho[0] = 1.0f / radius;
        lightOrtho[5] = 1.0f / radius;
        lightOrtho[10] = -1.0f / (orthoFar - orthoNear);
        lightOrtho[14] = -orthoNear / (orthoFar - orthoNear);
        lightOrtho[15] = 1.0f;

        multiplyColumnMajor(lightOrtho, lightView, outCascadeVP[c]);
    }
}

/// @brief Returns the number of groups covering `pixels` for a group edge of `groupSize`.
[[nodiscard]] constexpr gp::UInt32 getGroupCount(const gp::UInt32 pixels, const gp::UInt32 groupSize) noexcept
{
    return (pixels + groupSize - 1u) / groupSize;
}

/// @brief Returns the number of tiles covering `pixels`.
[[nodiscard]] constexpr gp::UInt32 getTileCount(const gp::UInt32 pixels) noexcept
{
    return getGroupCount(pixels, kLightTileSize);
}

/// @brief Copies the first `kMaxSceneLights` light spheres into a `float4` array.
gp::UInt32 packLightSpheres(const SceneRenderView& view, gp::Float32 (&outPositionRadius)[kMaxSceneLights][4]) noexcept
{
    const gp::UInt32 count =
        (view.lights.size() < kMaxSceneLights) ? static_cast<gp::UInt32>(view.lights.size()) : kMaxSceneLights;
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        const ScenePointLight& light = view.lights[i];
        outPositionRadius[i][0] = light.position[0];
        outPositionRadius[i][1] = light.position[1];
        outPositionRadius[i][2] = light.position[2];
        outPositionRadius[i][3] = light.radius;
    }
    return count;
}

/// @brief Extracts six normalized inward-pointing frustum planes from a column-major `[0, 1]`-depth view-projection
///        matrix (Left, Right, Bottom, Top, Near, Far).
void extractFrustumPlanes(const gp::Float32 (&vp)[16], gp::Float32 (&outPlanes)[6][4]) noexcept
{
    const gp::Float32 r0[4] = { vp[0], vp[4], vp[8], vp[12] };
    const gp::Float32 r1[4] = { vp[1], vp[5], vp[9], vp[13] };
    const gp::Float32 r2[4] = { vp[2], vp[6], vp[10], vp[14] };
    const gp::Float32 r3[4] = { vp[3], vp[7], vp[11], vp[15] };

    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        outPlanes[0][i] = r3[i] + r0[i];   // Left:   x >= -w
        outPlanes[1][i] = r3[i] - r0[i];   // Right:  x <=  w
        outPlanes[2][i] = r3[i] + r1[i];   // Bottom: y >= -w
        outPlanes[3][i] = r3[i] - r1[i];   // Top:    y <=  w
        outPlanes[4][i] = r2[i];           // Near:   z >=  0
        outPlanes[5][i] = r3[i] - r2[i];   // Far:    z <=  w
    }

    for (gp::UInt32 p = 0u; p < 6u; ++p)
    {
        const gp::Float32 len = std::sqrt(
            outPlanes[p][0] * outPlanes[p][0] + outPlanes[p][1] * outPlanes[p][1] + outPlanes[p][2] * outPlanes[p][2]
        );
        if (len > 1e-6f)
        {
            const gp::Float32 invLen = 1.0f / len;
            outPlanes[p][0] *= invLen;
            outPlanes[p][1] *= invLen;
            outPlanes[p][2] *= invLen;
            outPlanes[p][3] *= invLen;
        }
    }
}

/// @brief Selects the `DebugInspect.hlsl` visualization mode matching `format`.
[[nodiscard]] gp::Float32 selectDebugInspectMode(const gp::rhi::PixelFormat format) noexcept
{
    switch (format)
    {
    case gp::rhi::PixelFormat::R16G16B16A16_Float:
        return 1.0f;
    case gp::rhi::PixelFormat::D32_Float:
    case gp::rhi::PixelFormat::R32_Float:
        return 2.0f;
    case gp::rhi::PixelFormat::R8_UNorm:
        return 3.0f;
    case gp::rhi::PixelFormat::R16G16_Float:
        return 4.0f;
    default:
        return 0.0f;
    }
}

/// @brief Records one indexed draw per scene mesh with the given pipeline and view-projection matrix bound.
void drawSceneGeometry(const RDGPassExecutionContext& ctx, const GeometryPassData& data) noexcept
{
    gp::rhi::command::CommandList& cmdList = ctx.cmdList;
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
        data.resources.pipelines->resolveGraphicsPipeline(data.pipeline);
    gp::rhi::shader::VertexShader* const vertexShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::VertexShader>(data.vertexShader);
    gp::rhi::shader::PixelShader* const pixelShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(data.pixelShader);
    if (pipeline == nullptr || vertexShader == nullptr || pixelShader == nullptr)
    {
        return;
    }

    cmdList.setViewport(
        0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
    );
    cmdList.setGraphicsPipelineState(pipeline, 0u, true);

    gp::rhi::resource::Buffer* const indirectArgsBuffer =
        data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr;
    constexpr gp::UInt32 kIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));

    for (gp::USize drawIndex = 0u; drawIndex < data.view->draws.size(); ++drawIndex)
    {
        const SceneMeshDraw& draw = data.view->draws[drawIndex];
        SceneDrawGlobals globals{};
        multiplyColumnMajor(data.viewProjection, draw.worldTransform, globals.mvp);
        std::memcpy(globals.model, draw.worldTransform, sizeof(globals.model));
        std::memcpy(globals.baseColorFactor, draw.baseColorFactor, sizeof(globals.baseColorFactor));
        globals.materialParams[0] = draw.metallicFactor;
        globals.materialParams[1] = draw.roughnessFactor;
        globals.materialParams[2] = draw.alphaCutoff;
        globals.materialParams[3] = draw.normalScale;
        globals.emissiveOcclusion[0] = draw.emissiveFactor[0];
        globals.emissiveOcclusion[1] = draw.emissiveFactor[1];
        globals.emissiveOcclusion[2] = draw.emissiveFactor[2];
        globals.emissiveOcclusion[3] = draw.occlusionStrength;

        gp::rhi::shader::BatchedShaderParameters& vertexParams = cmdList.getScratchShaderParameters();
        vertexParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        cmdList.setBatchedShaderParameters(vertexShader, vertexParams);

        gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
        pixelParams.setShaderTexture(0u, draw.baseColorTexture);
        pixelParams.setShaderSampler(1u, data.sampler);
        if (data.bindsMetallicRoughness)
        {
            pixelParams.setShaderTexture(2u, draw.metallicRoughnessTexture);
            pixelParams.setShaderTexture(3u, draw.normalTexture);
            pixelParams.setShaderTexture(4u, draw.occlusionTexture);
            pixelParams.setShaderTexture(5u, draw.emissiveTexture);
        }
        cmdList.setBatchedShaderParameters(pixelShader, pixelParams);

        cmdList.setStreamSource(0u, draw.vertexBuffer, 0u);
        if (indirectArgsBuffer != nullptr && drawIndex < DeferredRenderer::kMaxCulledDraws)
        {
            const gp::UInt32 argOffset = (data.indirectBaseSlot + static_cast<gp::UInt32>(drawIndex)) * kIndirectStride;
            cmdList.drawIndexedPrimitiveIndirect(draw.indexBuffer, indirectArgsBuffer, argOffset);
        }
        else
        {
            cmdList.drawIndexedPrimitive(draw.indexBuffer, 0, 0u, draw.vertexCount, 0u, draw.indexCount / 3u, 1u);
        }
    }
}

/// @brief Records per-object screen-space velocity draws against the pre-pass depth buffer.
void drawSceneVelocity(const RDGPassExecutionContext& ctx, const VelocityPassData& data) noexcept
{
    gp::rhi::command::CommandList& cmdList = ctx.cmdList;
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
        data.resources.pipelines->resolveGraphicsPipeline(data.pipeline);
    gp::rhi::shader::VertexShader* const vertexShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::VertexShader>(data.vertexShader);
    gp::rhi::shader::PixelShader* const pixelShader =
        data.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(data.pixelShader);
    if (pipeline == nullptr || vertexShader == nullptr || pixelShader == nullptr)
    {
        return;
    }

    cmdList.setViewport(
        0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(data.width), static_cast<gp::Float32>(data.height), 1.0f
    );
    cmdList.setGraphicsPipelineState(pipeline, 0u, true);

    gp::rhi::resource::Buffer* const indirectArgsBuffer =
        data.indirectArgs.isValid() ? ctx.resources.getBuffer(data.indirectArgs) : nullptr;
    constexpr gp::UInt32 kIndirectStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));

    for (gp::USize drawIndex = 0u; drawIndex < data.view->draws.size(); ++drawIndex)
    {
        const SceneMeshDraw& draw = data.view->draws[drawIndex];
        VelocityDrawGlobals globals{};
        multiplyColumnMajor(data.jitteredViewProj, draw.worldTransform, globals.jitteredMVP);
        multiplyColumnMajor(data.currUnjitteredViewProj, draw.worldTransform, globals.currUnjitteredMVP);
        if (draw.hasPrevWorldTransform)
        {
            multiplyColumnMajor(data.prevUnjitteredViewProj, draw.prevWorldTransform, globals.prevUnjitteredMVP);
        }
        else
        {
            multiplyColumnMajor(data.prevUnjitteredViewProj, draw.worldTransform, globals.prevUnjitteredMVP);
        }
        globals.alphaParams[0] = draw.baseColorFactor[3];
        globals.alphaParams[1] = draw.alphaCutoff;

        gp::rhi::shader::BatchedShaderParameters& vertexParams = cmdList.getScratchShaderParameters();
        vertexParams.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        cmdList.setBatchedShaderParameters(vertexShader, vertexParams);

        gp::rhi::shader::BatchedShaderParameters& pixelParams = cmdList.getScratchShaderParameters();
        pixelParams.setShaderTexture(0u, draw.baseColorTexture);
        pixelParams.setShaderSampler(1u, data.sampler);
        cmdList.setBatchedShaderParameters(pixelShader, pixelParams);

        cmdList.setStreamSource(0u, draw.vertexBuffer, 0u);
        if (indirectArgsBuffer != nullptr && drawIndex < DeferredRenderer::kMaxCulledDraws)
        {
            const gp::UInt32 argOffset = static_cast<gp::UInt32>(drawIndex) * kIndirectStride;
            cmdList.drawIndexedPrimitiveIndirect(draw.indexBuffer, indirectArgsBuffer, argOffset);
        }
        else
        {
            cmdList.drawIndexedPrimitive(draw.indexBuffer, 0, 0u, draw.vertexCount, 0u, draw.indexCount / 3u, 1u);
        }
    }
}

[[nodiscard]] gp::rhi::view::ViewDesc makeTexture2DUAVDesc() noexcept
{
    return gp::rhi::view::ViewDesc::createTextureUAV()
        .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
        .asViewDesc();
}

[[nodiscard]] gp::rhi::view::ViewDesc makeTexture2DMipUAVDesc(const gp::UInt32 mipLevel) noexcept
{
    return gp::rhi::view::ViewDesc::createTextureUAV()
        .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
        .setMipLevel(static_cast<gp::UInt8>(mipLevel))
        .asViewDesc();
}

[[nodiscard]] gp::rhi::view::ViewDesc
    makeStructuredBufferSRVDesc(const gp::UInt32 stride, const gp::UInt32 count) noexcept
{
    return gp::rhi::view::ViewDesc::createBufferSRV()
        .setType(gp::rhi::view::BufferViewType::Structured)
        .setStride(stride)
        .setNumElements(count)
        .asViewDesc();
}

[[nodiscard]] gp::rhi::view::ViewDesc
    makeStructuredBufferUAVDesc(const gp::UInt32 stride, const gp::UInt32 count) noexcept
{
    return gp::rhi::view::ViewDesc::createBufferUAV()
        .setType(gp::rhi::view::BufferViewType::Structured)
        .setStride(stride)
        .setNumElements(count)
        .asViewDesc();
}

[[nodiscard]] gp::rhi::resource::TextureDesc makeTargetDesc(
    const char* const name,
    const gp::UInt32 width,
    const gp::UInt32 height,
    const gp::rhi::PixelFormat format,
    const TextureCreateFlags flags
) noexcept
{
    return TextureCreateDesc::create2D(name, static_cast<gp::Int32>(width), static_cast<gp::Int32>(height), format)
        .setFlags(flags)
        .setClearValue(gp::rhi::resource::ClearValueBinding::kBlack);
}

}   // namespace

bool DeferredRenderer::supportsDynamicReloading() const noexcept
{
    return true;
}

void DeferredRenderer::registerPasses(gp::rdg::RDGHost& host, const gp::rdg::RDGFeatureId feature) noexcept
{
    m_host = &host;
    host.getPassRegistry().registerPass(feature, &DeferredRenderer::buildGraph, this);
}

void DeferredRenderer::unregisterPasses(
    [[maybe_unused]] gp::rdg::RDGHost& host, [[maybe_unused]] const gp::rdg::RDGFeatureId feature
) noexcept
{
    releaseHistoryResources();
    releasePipelines();
    m_host = nullptr;
}

gp::UInt32 DeferredRenderer::getSettingsVersion() const noexcept
{
    return kSettingsVersion;
}

gp::ConstVectorView<gp::UInt8> DeferredRenderer::getSettings() const noexcept
{
    return gp::ConstVectorView<gp::UInt8>(reinterpret_cast<const gp::UInt8*>(&m_settings), sizeof(m_settings));
}

void DeferredRenderer::restoreSettings(const gp::ConstVectorView<gp::UInt8> settings) noexcept
{
    if (settings.size() == sizeof(m_settings))
    {
        std::memcpy(&m_settings, settings.data(), sizeof(m_settings));
    }
}

void DeferredRenderer::releaseHistoryResources() noexcept
{
    if (m_host != nullptr)
    {
        gp::rdg::RDGResourcePool& pool = m_host->getResourcePool();
        if (m_taaHistory.isValid())
        {
            static_cast<void>(pool.releaseExtractedTexture(m_taaHistory));
        }
        if (m_pendingTaaHistory.isValid() && m_pendingTaaHistory != m_taaHistory)
        {
            static_cast<void>(pool.releaseExtractedTexture(m_pendingTaaHistory));
        }
        if (m_exposureHistory.isValid())
        {
            static_cast<void>(pool.releaseExtractedBuffer(m_exposureHistory));
        }
        if (m_pendingExposureHistory.isValid() && m_pendingExposureHistory != m_exposureHistory)
        {
            static_cast<void>(pool.releaseExtractedBuffer(m_pendingExposureHistory));
        }
        if (m_hzbHistory.isValid())
        {
            static_cast<void>(pool.releaseExtractedTexture(m_hzbHistory));
        }
        if (m_pendingHzbHistory.isValid() && m_pendingHzbHistory != m_hzbHistory)
        {
            static_cast<void>(pool.releaseExtractedTexture(m_pendingHzbHistory));
        }
    }
    m_taaHistory = gp::rdg::RDGPooledTextureHandle{};
    m_pendingTaaHistory = gp::rdg::RDGPooledTextureHandle{};
    m_taaHistoryWidth = 0u;
    m_taaHistoryHeight = 0u;
    m_exposureHistory = gp::rdg::RDGPooledBufferHandle{};
    m_pendingExposureHistory = gp::rdg::RDGPooledBufferHandle{};
    m_hzbHistory = gp::rdg::RDGPooledTextureHandle{};
    m_pendingHzbHistory = gp::rdg::RDGPooledTextureHandle{};
    m_hzbHistoryWidth = 0u;
    m_hzbHistoryHeight = 0u;
}

bool DeferredRenderer::ensurePipelines() noexcept
{
    if (m_host == nullptr || !m_settings.shaders.isComplete())
    {
        return false;
    }
    if (m_lightingPipeline.isValid() &&
        std::memcmp(&m_builtShaders, &m_settings.shaders, sizeof(DeferredRendererShaders)) == 0)
    {
        return true;
    }

    releasePipelines();
    gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    if (rhi == nullptr)
    {
        return false;
    }

    using namespace gp::rhi::pipeline;
    constexpr gp::UInt16 kStride = static_cast<gp::UInt16>(sizeof(SceneVertex));
    VertexDeclarationElementList elements{};
    elements.pushBack(VertexElement(0u, 0u, VertexElementType::Float3, 0u, kStride));
    elements.pushBack(VertexElement(0u, 12u, VertexElementType::Float3, 1u, kStride));
    elements.pushBack(VertexElement(0u, 24u, VertexElementType::Float2, 2u, kStride));
    elements.pushBack(VertexElement(0u, 32u, VertexElementType::Float4, 3u, kStride));
    m_vertexDeclaration = rhi->createVertexDeclaration(elements);
    m_opaqueBlend = rhi->createBlendState(BlendStateDesc{});
    m_rasterizerStates[0] =
        rhi->createRasterizerState(RasterizerStateDesc(RasterizerFillMode::Solid, RasterizerCullMode::None, false));
    m_rasterizerStates[1] =
        rhi->createRasterizerState(RasterizerStateDesc(RasterizerFillMode::Wireframe, RasterizerCullMode::None, false));

    RasterizerStateDesc shadowRasterDesc(RasterizerFillMode::Solid, RasterizerCullMode::None, false);
    shadowRasterDesc.depthBias = 1.5f;
    shadowRasterDesc.slopeScaleDepthBias = 1.75f;
    m_shadowRasterizerState = rhi->createRasterizerState(shadowRasterDesc);

    m_depthWriteState = rhi->createDepthStencilState(DepthStencilStateDesc(true, CompareFunction::LessEqual));
    m_depthEqualState = rhi->createDepthStencilState(DepthStencilStateDesc(false, CompareFunction::Equal));
    m_depthDisabledState = rhi->createDepthStencilState(DepthStencilStateDesc(false, CompareFunction::Always));
    m_materialSampler = rhi->createSamplerState(SamplerStateDesc(
        SamplerFilter::Bilinear, SamplerAddressMode::Wrap, SamplerAddressMode::Wrap, SamplerAddressMode::Wrap
    ));
    m_clampLinearSampler = rhi->createSamplerState(SamplerStateDesc(
        SamplerFilter::Bilinear, SamplerAddressMode::Clamp, SamplerAddressMode::Clamp, SamplerAddressMode::Clamp
    ));
    m_clampPointSampler = rhi->createSamplerState(SamplerStateDesc(
        SamplerFilter::Point, SamplerAddressMode::Clamp, SamplerAddressMode::Clamp, SamplerAddressMode::Clamp
    ));
    if (!m_vertexDeclaration.isValid() || !m_opaqueBlend.isValid() || !m_rasterizerStates[0].isValid() ||
        !m_rasterizerStates[1].isValid() || !m_shadowRasterizerState.isValid() || !m_depthWriteState.isValid() ||
        !m_depthEqualState.isValid() || !m_depthDisabledState.isValid() || !m_materialSampler.isValid() ||
        !m_clampLinearSampler.isValid() || !m_clampPointSampler.isValid())
    {
        GP_LOG_ERROR(LogRenderer, "DeferredRenderer: failed to create fixed-function states.");
        releasePipelines();
        return false;
    }

    GraphicsPipelineStateInitializer geometry{};
    geometry.boundShaderState = BoundShaderStateInput(m_vertexDeclaration.get(), nullptr, nullptr);
    geometry.blendState = m_opaqueBlend.get();
    geometry.primitiveType = PrimitiveType::TriangleList;
    geometry.depthStencilTargetFormat = gp::rhi::PixelFormat::D32_Float;
    geometry.depthStencilTargetFlag = TextureCreateFlags::DepthStencilTargetable;
    geometry.depthTargetStoreAction = RenderTargetStoreAction::Store;

    RuntimePSOCache& cache = m_host->getPSOCache();

    GraphicsPipelineStateInitializer shadowInit = geometry;
    shadowInit.rasterizerState = m_shadowRasterizerState.get();
    shadowInit.depthStencilState = m_depthWriteState.get();
    shadowInit.depthTargetLoadAction = RenderTargetLoadAction::Clear;
    shadowInit.depthStencilAccess = gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;
    m_shadowPipeline = cache.registerGraphicsPipeline(
        shadowInit, m_settings.shaders.depthPrePassVS, m_settings.shaders.depthPrePassPS
    );

    for (gp::UInt32 fill = 0u; fill < 2u; ++fill)
    {
        GraphicsPipelineStateInitializer depthPrePass = geometry;
        depthPrePass.rasterizerState = m_rasterizerStates[fill].get();
        depthPrePass.depthStencilState = m_depthWriteState.get();
        depthPrePass.depthTargetLoadAction = RenderTargetLoadAction::Clear;
        depthPrePass.depthStencilAccess = gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;
        m_depthPrePassPipelines[fill] = cache.registerGraphicsPipeline(
            depthPrePass, m_settings.shaders.depthPrePassVS, m_settings.shaders.depthPrePassPS
        );

        GraphicsPipelineStateInitializer gbuffer = geometry;
        gbuffer.rasterizerState = m_rasterizerStates[fill].get();
        gbuffer.depthStencilState = m_depthEqualState.get();
        gbuffer.depthTargetLoadAction = RenderTargetLoadAction::Load;
        gbuffer.depthStencilAccess = gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop;
        gbuffer.renderTargetsEnabled = 4u;
        for (gp::UInt32 target = 0u; target < 4u; ++target)
        {
            gbuffer.renderTargetFormats[target] = kGBufferFormats[target];
        }
        m_gbufferPipelines[fill] =
            cache.registerGraphicsPipeline(gbuffer, m_settings.shaders.gbufferVS, m_settings.shaders.gbufferPS);

        GraphicsPipelineStateInitializer velocity = geometry;
        velocity.rasterizerState = m_rasterizerStates[fill].get();
        velocity.depthStencilState = m_depthEqualState.get();
        velocity.depthTargetLoadAction = RenderTargetLoadAction::Load;
        velocity.depthStencilAccess = gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop;
        velocity.renderTargetsEnabled = 1u;
        velocity.renderTargetFormats[0] = gp::rhi::PixelFormat::R16G16_Float;
        m_velocityPipelines[fill] =
            cache.registerGraphicsPipeline(velocity, m_settings.shaders.velocityVS, m_settings.shaders.velocityPS);
    }

    m_instanceCullPipeline = cache.registerComputePipeline(m_settings.shaders.instanceCullCS);
    m_buildHzbPipeline = cache.registerComputePipeline(m_settings.shaders.buildHzbCS);
    m_skyIBLPipeline = cache.registerComputePipeline(m_settings.shaders.skyIBLCS);
    m_lightCullPipeline = cache.registerComputePipeline(m_settings.shaders.lightCullCS);
    m_ssaoPipeline = cache.registerComputePipeline(m_settings.shaders.ssaoCS);
    m_ssaoBlurPipeline = cache.registerComputePipeline(m_settings.shaders.ssaoBlurCS);
    m_lightingPipeline = cache.registerComputePipeline(m_settings.shaders.lightingCS);
    m_taaPipeline = cache.registerComputePipeline(m_settings.shaders.taaCS);
    m_histogramClearPipeline = cache.registerComputePipeline(m_settings.shaders.histogramClearCS);
    m_histogramPipeline = cache.registerComputePipeline(m_settings.shaders.histogramCS);
    m_autoExposurePipeline = cache.registerComputePipeline(m_settings.shaders.autoExposureCS);
    m_bloomDownsamplePipeline = cache.registerComputePipeline(m_settings.shaders.bloomDownsampleCS);
    m_bloomUpsamplePipeline = cache.registerComputePipeline(m_settings.shaders.bloomUpsampleCS);

    // Pre-warm pipelines on the render thread (OS stack) so first-frame driver compilation never runs on a 64 KiB
    // parallel-recording worker fiber.
    static_cast<void>(cache.resolveGraphicsPipeline(m_shadowPipeline));
    for (gp::UInt32 fill = 0u; fill < 2u; ++fill)
    {
        static_cast<void>(cache.resolveGraphicsPipeline(m_depthPrePassPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_gbufferPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_velocityPipelines[fill]));
    }
    for (const PipelineHandle computePipe: { m_instanceCullPipeline,
                                             m_buildHzbPipeline,
                                             m_skyIBLPipeline,
                                             m_lightCullPipeline,
                                             m_ssaoPipeline,
                                             m_ssaoBlurPipeline,
                                             m_lightingPipeline,
                                             m_taaPipeline,
                                             m_histogramClearPipeline,
                                             m_histogramPipeline,
                                             m_autoExposurePipeline,
                                             m_bloomDownsamplePipeline,
                                             m_bloomUpsamplePipeline })
    {
        static_cast<void>(cache.resolveComputePipeline(computePipe));
    }

    m_builtShaders = m_settings.shaders;
    return true;
}

PipelineHandle DeferredRenderer::findOrRegisterOutputPipeline(
    const gp::rhi::PixelFormat format, const TextureCreateFlags flags, const ShaderAssetHandle pixelShader
) noexcept
{
    using gp::rhi::pipeline::GraphicsPipelineStateInitializer;
    const TextureCreateFlags relevantFlags = flags & GraphicsPipelineStateInitializer::kRelevantRenderTargetFlagMask;
    for (gp::UInt32 i = 0u; i < m_outputPipelineCount; ++i)
    {
        const OutputPipeline& entry = m_outputPipelines[i];
        if (entry.format == format && entry.flags == relevantFlags && entry.pixelShader == pixelShader)
        {
            return entry.pipeline;
        }
    }
    if (m_outputPipelineCount == kMaxOutputPipelines)
    {
        GP_LOG_ERROR(LogRenderer, "DeferredRenderer: more than {} fullscreen output pipelines.", kMaxOutputPipelines);
        return PipelineHandle{};
    }

    GraphicsPipelineStateInitializer tonemap{};
    tonemap.blendState = m_opaqueBlend.get();
    tonemap.rasterizerState = m_rasterizerStates[0].get();
    tonemap.depthStencilState = m_depthDisabledState.get();
    tonemap.primitiveType = gp::rhi::pipeline::PrimitiveType::TriangleList;
    tonemap.renderTargetsEnabled = 1u;
    tonemap.renderTargetFormats[0] = format;
    tonemap.renderTargetFlags[0] = relevantFlags;

    OutputPipeline& entry = m_outputPipelines[m_outputPipelineCount++];
    entry.pixelShader = pixelShader;
    entry.format = format;
    entry.flags = relevantFlags;
    entry.pipeline = m_host->getPSOCache().registerGraphicsPipeline(tonemap, m_builtShaders.tonemapVS, pixelShader);
    // Warm the PSO on the render thread (OS stack) so first-use resolution never invokes driver pipeline compilation
    // on a 64 KiB parallel-recording worker fiber.
    static_cast<void>(m_host->getPSOCache().resolveGraphicsPipeline(entry.pipeline));
    return entry.pipeline;
}

void DeferredRenderer::releasePipelines() noexcept
{
    if (m_host != nullptr)
    {
        RuntimePSOCache& cache = m_host->getPSOCache();
        static_cast<void>(cache.unregisterPipeline(m_shadowPipeline));
        for (gp::UInt32 fill = 0u; fill < 2u; ++fill)
        {
            static_cast<void>(cache.unregisterPipeline(m_depthPrePassPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_gbufferPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_velocityPipelines[fill]));
        }
        static_cast<void>(cache.unregisterPipeline(m_instanceCullPipeline));
        static_cast<void>(cache.unregisterPipeline(m_buildHzbPipeline));
        static_cast<void>(cache.unregisterPipeline(m_skyIBLPipeline));
        static_cast<void>(cache.unregisterPipeline(m_lightCullPipeline));
        static_cast<void>(cache.unregisterPipeline(m_ssaoPipeline));
        static_cast<void>(cache.unregisterPipeline(m_ssaoBlurPipeline));
        static_cast<void>(cache.unregisterPipeline(m_lightingPipeline));
        static_cast<void>(cache.unregisterPipeline(m_taaPipeline));
        static_cast<void>(cache.unregisterPipeline(m_histogramClearPipeline));
        static_cast<void>(cache.unregisterPipeline(m_histogramPipeline));
        static_cast<void>(cache.unregisterPipeline(m_autoExposurePipeline));
        static_cast<void>(cache.unregisterPipeline(m_bloomDownsamplePipeline));
        static_cast<void>(cache.unregisterPipeline(m_bloomUpsamplePipeline));
        for (gp::UInt32 i = 0u; i < m_outputPipelineCount; ++i)
        {
            static_cast<void>(cache.unregisterPipeline(m_outputPipelines[i].pipeline));
        }
    }

    m_shadowPipeline = PipelineHandle{};
    for (gp::UInt32 fill = 0u; fill < 2u; ++fill)
    {
        m_depthPrePassPipelines[fill] = PipelineHandle{};
        m_gbufferPipelines[fill] = PipelineHandle{};
        m_velocityPipelines[fill] = PipelineHandle{};
        m_rasterizerStates[fill].reset();
    }
    m_shadowRasterizerState.reset();
    m_instanceCullPipeline = PipelineHandle{};
    m_buildHzbPipeline = PipelineHandle{};
    m_skyIBLPipeline = PipelineHandle{};
    m_lightCullPipeline = PipelineHandle{};
    m_ssaoPipeline = PipelineHandle{};
    m_ssaoBlurPipeline = PipelineHandle{};
    m_lightingPipeline = PipelineHandle{};
    m_taaPipeline = PipelineHandle{};
    m_histogramClearPipeline = PipelineHandle{};
    m_histogramPipeline = PipelineHandle{};
    m_autoExposurePipeline = PipelineHandle{};
    m_bloomDownsamplePipeline = PipelineHandle{};
    m_bloomUpsamplePipeline = PipelineHandle{};
    m_outputPipelineCount = 0u;
    m_builtShaders = DeferredRendererShaders{};
    m_vertexDeclaration.reset();
    m_opaqueBlend.reset();
    m_depthWriteState.reset();
    m_depthEqualState.reset();
    m_depthDisabledState.reset();
    m_materialSampler.reset();
    m_clampLinearSampler.reset();
    m_clampPointSampler.reset();
}

void DeferredRenderer::buildGraph(
    gp::rdg::RDGBuilder& builder, const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    const DeferredRendererSettings settings = renderer.m_settings;
    const gp::UInt32 width = (settings.renderWidth > 0u) ? settings.renderWidth : 1u;
    const gp::UInt32 height = (settings.renderHeight > 0u) ? settings.renderHeight : 1u;
    const gp::UInt32 hzbWidth = ((width / 2u) & ~15u) >= 16u ? ((width / 2u) & ~15u) : 16u;
    const gp::UInt32 hzbHeight = ((height / 2u) & ~15u) >= 16u ? ((height / 2u) & ~15u) : 16u;
    const gp::UInt32 shadowMapSize = (settings.shadowMapSize >= 64u) ? settings.shadowMapSize : 256u;
    constexpr TextureCreateFlags kRenderTarget =
        TextureCreateFlags::RenderTargetable | TextureCreateFlags::ShaderResource;
    constexpr TextureCreateFlags kStorage = TextureCreateFlags::ShaderResource | TextureCreateFlags::UAV;
    constexpr gp::rhi::resource::BufferUsageFlags kStructuredRW =
        gp::rhi::resource::BufferUsageFlags::StructuredBuffer | gp::rhi::resource::BufferUsageFlags::UnorderedAccess |
        gp::rhi::resource::BufferUsageFlags::ShaderResource;
    constexpr gp::rhi::resource::BufferUsageFlags kIndirectRW =
        kStructuredRW | gp::rhi::resource::BufferUsageFlags::DrawIndirect;

    // Rotate extracted cross-frame histories from the previous executed frame.
    if (renderer.m_host != nullptr)
    {
        gp::rdg::RDGResourcePool& pool = renderer.m_host->getResourcePool();
        if (renderer.m_pendingTaaHistory.isValid())
        {
            if (renderer.m_taaHistory.isValid() && renderer.m_taaHistory != renderer.m_pendingTaaHistory)
            {
                static_cast<void>(pool.releaseExtractedTexture(renderer.m_taaHistory));
            }
            renderer.m_taaHistory = renderer.m_pendingTaaHistory;
            renderer.m_pendingTaaHistory = gp::rdg::RDGPooledTextureHandle{};
        }
        if (renderer.m_taaHistory.isValid() &&
            (renderer.m_taaHistoryWidth != width || renderer.m_taaHistoryHeight != height))
        {
            static_cast<void>(pool.releaseExtractedTexture(renderer.m_taaHistory));
            renderer.m_taaHistory = gp::rdg::RDGPooledTextureHandle{};
        }

        if (renderer.m_pendingExposureHistory.isValid())
        {
            if (renderer.m_exposureHistory.isValid() && renderer.m_exposureHistory != renderer.m_pendingExposureHistory)
            {
                static_cast<void>(pool.releaseExtractedBuffer(renderer.m_exposureHistory));
            }
            renderer.m_exposureHistory = renderer.m_pendingExposureHistory;
            renderer.m_pendingExposureHistory = gp::rdg::RDGPooledBufferHandle{};
        }

        if (renderer.m_pendingHzbHistory.isValid())
        {
            if (renderer.m_hzbHistory.isValid() && renderer.m_hzbHistory != renderer.m_pendingHzbHistory)
            {
                static_cast<void>(pool.releaseExtractedTexture(renderer.m_hzbHistory));
            }
            renderer.m_hzbHistory = renderer.m_pendingHzbHistory;
            renderer.m_pendingHzbHistory = gp::rdg::RDGPooledTextureHandle{};
        }
        if (renderer.m_hzbHistory.isValid() &&
            (renderer.m_hzbHistoryWidth != hzbWidth || renderer.m_hzbHistoryHeight != hzbHeight))
        {
            static_cast<void>(pool.releaseExtractedTexture(renderer.m_hzbHistory));
            renderer.m_hzbHistory = gp::rdg::RDGPooledTextureHandle{};
        }
    }

    const SceneRenderView* const view = builder.getBlackboard().tryGet<SceneRenderView>();
    const bool canShade = (view != nullptr) && renderer.ensurePipelines();
    PassResources passResources{};
    if (canShade)
    {
        passResources.shaders = &renderer.m_host->getShaderRegistry();
        passResources.pipelines = &renderer.m_host->getPSOCache();
    }
    const SceneRenderView* const shadedView = canShade ? view : nullptr;
    const gp::UInt32 fill = (canShade && view->isWireframe) ? 1u : 0u;
    const bool isVisualizing =
        canShade && view->visualization != BufferVisualization::Off && settings.shaders.bufferVisualizationPS.isValid();
    const bool hasDebugInspectRequest =
        canShade && !view->debugInspectTexture.isNone() && settings.shaders.debugInspectPS.isValid();
    // Disable sub-pixel Halton jitter while inspecting non-TAA buffers (G-buffer, depth, HZB, light tiles) so they do
    // not visibly stutter by +/- 0.5 pixels every frame.
    const bool useCameraJitter = settings.enableTAA && !isVisualizing && !hasDebugInspectRequest;

    // Camera jitter for TAA (Halton 2,3 over 16 frames) and cascade matrices.
    gp::Float32 jitteredVP[16]{};
    gp::Float32 invJitteredVP[16]{};
    gp::Float32 unjitteredInvVP[16]{};
    gp::Float32 prevUnjitteredVP[16]{};
    gp::Float32 cascadeVP[kShadowCascadeCount][16]{};
    gp::Float32 cascadeSplits[4]{};
    if (shadedView != nullptr)
    {
        std::memcpy(unjitteredInvVP, shadedView->inverseViewProjection, sizeof(unjitteredInvVP));
        if (useCameraJitter)
        {
            const gp::UInt32 sampleIdx = (shadedView->frameIndex % 16u) + 1u;
            const gp::Float32 jx = computeHalton(sampleIdx, 2u) - 0.5f;
            const gp::Float32 jy = computeHalton(sampleIdx, 3u) - 0.5f;
            const gp::Float32 ndcX = (2.0f * jx) / static_cast<gp::Float32>(width);
            const gp::Float32 ndcY = (2.0f * jy) / static_cast<gp::Float32>(height);

            gp::Float32 jitterMat[16]{};
            gp::Float32 invJitterMat[16]{};
            makeJitterMatrix(ndcX, ndcY, jitterMat);
            makeJitterMatrix(-ndcX, -ndcY, invJitterMat);
            multiplyColumnMajor(jitterMat, shadedView->viewProjection, jitteredVP);
            multiplyColumnMajor(shadedView->inverseViewProjection, invJitterMat, invJitteredVP);
        }
        else
        {
            std::memcpy(jitteredVP, shadedView->viewProjection, sizeof(jitteredVP));
            std::memcpy(invJitteredVP, shadedView->inverseViewProjection, sizeof(invJitteredVP));
        }

        if (shadedView->hasPrevViewProjection)
        {
            std::memcpy(prevUnjitteredVP, shadedView->prevViewProjection, sizeof(prevUnjitteredVP));
        }
        else
        {
            std::memcpy(prevUnjitteredVP, shadedView->viewProjection, sizeof(prevUnjitteredVP));
        }

        computeShadowCascades(*shadedView, shadowMapSize, settings.shadowMaxDistance, cascadeVP, cascadeSplits);
    }

    // 1. Virtual RDG Resources
    RDGTextureHandle shadowCascades[kShadowCascadeCount]{};
    for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
    {
        const gp::rhi::resource::TextureDesc cascadeDesc =
            TextureCreateDesc::create2D(
                kShadowCascadeNames[c],
                static_cast<gp::Int32>(shadowMapSize),
                static_cast<gp::Int32>(shadowMapSize),
                gp::rhi::PixelFormat::D32_Float
            )
                .setFlags(TextureCreateFlags::DepthStencilTargetable | TextureCreateFlags::ShaderResource)
                .setClearValue(gp::rhi::resource::ClearValueBinding::kDepthOne);
        shadowCascades[c] = builder.createTexture(kShadowCascadeNames[c], cascadeDesc);
    }

    const gp::UInt32 iblAtlasSize = kIBLQuadrantSize * 2u;
    const RDGTextureHandle skyIBL = builder.createTexture(
        "SkyIBL",
        makeTargetDesc("SkyIBL", iblAtlasSize, iblAtlasSize, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );

    const gp::rhi::resource::TextureDesc depthDesc =
        TextureCreateDesc::create2D(
            "SceneDepth", static_cast<gp::Int32>(width), static_cast<gp::Int32>(height), gp::rhi::PixelFormat::D32_Float
        )
            .setFlags(TextureCreateFlags::DepthStencilTargetable | TextureCreateFlags::ShaderResource)
            .setClearValue(gp::rhi::resource::ClearValueBinding::kDepthOne);
    const RDGTextureHandle sceneDepth = builder.createTexture("SceneDepth", depthDesc);
    const RDGTextureHandle gbufferA =
        builder.createTexture("GBufferA", makeTargetDesc("GBufferA", width, height, kGBufferFormats[0], kRenderTarget));
    const RDGTextureHandle gbufferB =
        builder.createTexture("GBufferB", makeTargetDesc("GBufferB", width, height, kGBufferFormats[1], kRenderTarget));
    const RDGTextureHandle gbufferC =
        builder.createTexture("GBufferC", makeTargetDesc("GBufferC", width, height, kGBufferFormats[2], kRenderTarget));
    const RDGTextureHandle gbufferD =
        builder.createTexture("GBufferD", makeTargetDesc("GBufferD", width, height, kGBufferFormats[3], kRenderTarget));
    const RDGTextureHandle velocityBuffer = builder.createTexture(
        "VelocityBuffer",
        makeTargetDesc("VelocityBuffer", width, height, gp::rhi::PixelFormat::R16G16_Float, kRenderTarget)
    );

    const gp::UInt32 gridElementCount = getTileCount(width) * getTileCount(height) * kMaxLightsPerTile;
    const RDGBufferHandle lightGrid = builder.createBuffer(
        "LightGrid",
        gp::rhi::resource::BufferCreateDesc::create(
            "LightGrid",
            gridElementCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            kStructuredRW
        )
    );

    const RDGTextureHandle ssaoRaw = builder.createTexture(
        "SSAORaw", makeTargetDesc("SSAORaw", width, height, gp::rhi::PixelFormat::R8_UNorm, kStorage)
    );
    const RDGTextureHandle ssaoBlurred = builder.createTexture(
        "SSAOBlurred", makeTargetDesc("SSAOBlurred", width, height, gp::rhi::PixelFormat::R8_UNorm, kStorage)
    );

    const RDGTextureHandle sceneColorHDR = builder.createTexture(
        "SceneColorHDR",
        makeTargetDesc("SceneColorHDR", width, height, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );
    const RDGTextureHandle sceneColorTAA = builder.createTexture(
        "SceneColorTAA",
        makeTargetDesc("SceneColorTAA", width, height, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );
    renderer.m_taaHistoryWidth = width;
    renderer.m_taaHistoryHeight = height;
    builder.queueTextureExtraction(sceneColorTAA, &renderer.m_pendingTaaHistory, ResourceAccess::SRVCompute);

    RDGTextureHandle taaHistoryPrev{};
    bool hasValidTaaHistory = false;
    if (renderer.m_host != nullptr && renderer.m_taaHistory.isValid())
    {
        gp::rhi::resource::Texture* const prevTexture =
            renderer.m_host->getResourcePool().resolveTexture(renderer.m_taaHistory);
        if (prevTexture != nullptr)
        {
            taaHistoryPrev = builder.importExternalTexture(
                "TAAHistoryPrev", prevTexture, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            hasValidTaaHistory = taaHistoryPrev.isValid();
        }
    }

    const RDGBufferHandle luminanceHistogram = builder.createBuffer(
        "LuminanceHistogram",
        gp::rhi::resource::BufferCreateDesc::create(
            "LuminanceHistogram",
            kHistogramBinCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            kStructuredRW
        )
    );

    const RDGBufferHandle exposureBuffer = builder.createBuffer(
        "ExposureBuffer",
        gp::rhi::resource::BufferCreateDesc::create(
            "ExposureBuffer",
            2u * static_cast<gp::UInt32>(sizeof(gp::Float32)),
            static_cast<gp::UInt32>(sizeof(gp::Float32)),
            kStructuredRW
        )
    );
    builder.queueBufferExtraction(exposureBuffer, &renderer.m_pendingExposureHistory, ResourceAccess::SRVCompute);

    RDGBufferHandle exposureHistoryPrev{};
    bool hasValidExposureHistory = false;
    if (renderer.m_host != nullptr && renderer.m_exposureHistory.isValid())
    {
        gp::rhi::resource::Buffer* const prevBuffer =
            renderer.m_host->getResourcePool().resolveBuffer(renderer.m_exposureHistory);
        if (prevBuffer != nullptr)
        {
            exposureHistoryPrev = builder.importExternalBuffer(
                "ExposureHistoryPrev", prevBuffer, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            hasValidExposureHistory = exposureHistoryPrev.isValid();
        }
    }
    if (!hasValidExposureHistory)
    {
        // Frame-0 dummy binding so `gPrevExposure` always has a valid descriptor; `uParams0.w = 0` ignores its
        // contents.
        exposureHistoryPrev = builder.createBuffer(
            "ExposureHistoryFallback",
            gp::rhi::resource::BufferCreateDesc::create(
                "ExposureHistoryFallback",
                2u * static_cast<gp::UInt32>(sizeof(gp::Float32)),
                static_cast<gp::UInt32>(sizeof(gp::Float32)),
                kStructuredRW
            )
        );
    }

    const gp::UInt32 bloomQuarterW = (width >= 4u) ? (width / 4u) : 1u;
    const gp::UInt32 bloomQuarterH = (height >= 4u) ? (height / 4u) : 1u;
    const gp::UInt32 bloomHalfW = (width >= 2u) ? (width / 2u) : 1u;
    const gp::UInt32 bloomHalfH = (height >= 2u) ? (height / 2u) : 1u;
    const RDGTextureHandle bloomQuarter = builder.createTexture(
        "BloomQuarter",
        makeTargetDesc("BloomQuarter", bloomQuarterW, bloomQuarterH, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );
    const RDGTextureHandle bloomHalf = builder.createTexture(
        "BloomHalf",
        makeTargetDesc("BloomHalf", bloomHalfW, bloomHalfH, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );

    constexpr gp::UInt32 kIndirectArgCount = (1u + kShadowCascadeCount) * kMaxCulledDraws;
    constexpr gp::UInt32 kIndirectArgStride =
        static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndexedIndirectParameters));
    const RDGBufferHandle indirectDrawArgs = builder.createBuffer(
        "IndirectDrawArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "IndirectDrawArgs", kIndirectArgCount * kIndirectArgStride, kIndirectArgStride, kIndirectRW
        )
    );

    const gp::rhi::resource::TextureDesc hzbDesc =
        TextureCreateDesc::create2D(
            "HZB", static_cast<gp::Int32>(hzbWidth), static_cast<gp::Int32>(hzbHeight), gp::rhi::PixelFormat::R32_Float
        )
            .setNumMips(static_cast<gp::UInt8>(kHzbMipCount))
            .setFlags(kStorage);
    const RDGTextureHandle hzb = builder.createTexture("HZB", hzbDesc);
    renderer.m_hzbHistoryWidth = hzbWidth;
    renderer.m_hzbHistoryHeight = hzbHeight;
    builder.queueTextureExtraction(hzb, &renderer.m_pendingHzbHistory, ResourceAccess::SRVCompute);

    RDGTextureHandle hzbHistoryPrev{};
    bool hasValidHzbHistory = false;
    if (renderer.m_host != nullptr && renderer.m_hzbHistory.isValid())
    {
        gp::rhi::resource::Texture* const prevHzb =
            renderer.m_host->getResourcePool().resolveTexture(renderer.m_hzbHistory);
        if (prevHzb != nullptr)
        {
            hzbHistoryPrev = builder.importExternalTexture(
                "HZBHistoryPrev", prevHzb, ResourceAccess::SRVCompute, ResourceAccess::SRVCompute
            );
            hasValidHzbHistory = hzbHistoryPrev.isValid();
        }
    }
    if (!hasValidHzbHistory)
    {
        // Frame-0 fallback so `gPrevHZB` always binds a valid SRV image layout; `enableHZB = 0` skips sampling.
        hzbHistoryPrev = builder.createTexture(
            "HZBHistoryFallback",
            makeTargetDesc("HZBHistoryFallback", 1u, 1u, gp::rhi::PixelFormat::R32_Float, kStorage)
        );
    }

    // 2. Wave 0: InstanceCull (Async) + SkyIBL (Async)
    static_cast<void>(builder.addPass<InstanceCullPassData>(
        "InstanceCull",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         shadedView,
         &prevUnjitteredVP,
         &cascadeVP,
         hzbHistoryPrev,
         indirectDrawArgs,
         hzbWidth,
         hzbHeight,
         hasValidHzbHistory,
         &settings](RDGPassBuilder& passBuilder, InstanceCullPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(hzbHistoryPrev, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(indirectDrawArgs, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        if (shadedView != nullptr)
        {
            std::memcpy(passData.unjitteredViewProj, shadedView->viewProjection, sizeof(passData.unjitteredViewProj));
        }
        std::memcpy(passData.prevViewProj, prevUnjitteredVP, sizeof(passData.prevViewProj));
        std::memcpy(passData.cascadeViewProj, cascadeVP, sizeof(passData.cascadeViewProj));
        passData.pipeline = renderer.m_instanceCullPipeline;
        passData.computeShader = settings.shaders.instanceCullCS;
        passData.pointClampSampler = renderer.m_clampPointSampler.get();
        passData.prevHzb = hzbHistoryPrev;
        passData.indirectArgs =
            passBuilder.createUAV(indirectDrawArgs, makeStructuredBufferUAVDesc(kIndirectArgStride, kIndirectArgCount));
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
        passData.enableFrustum = settings.enableGPUCulling;
        passData.enableHZB = settings.enableGPUCulling && settings.enableHZBOcclusion && hasValidHzbHistory &&
                             (shadedView != nullptr) && shadedView->hasPrevViewProjection;
    },
        [](const RDGPassExecutionContext& ctx, const InstanceCullPassData& passData) -> void
    {
        if (passData.view == nullptr || passData.view->draws.isEmpty())
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        const gp::UInt32 drawCount = (passData.view->draws.size() < kMaxCulledDraws)
                                         ? static_cast<gp::UInt32>(passData.view->draws.size())
                                         : kMaxCulledDraws;
        InstanceCullGlobals globals{};
        std::memcpy(globals.prevViewProj, passData.prevViewProj, sizeof(globals.prevViewProj));
        std::memcpy(globals.cascadeViewProj, passData.cascadeViewProj, sizeof(globals.cascadeViewProj));
        extractFrustumPlanes(passData.unjitteredViewProj, globals.frustumPlanes);
        globals.cullParams[0] = static_cast<gp::Float32>(drawCount);
        globals.cullParams[1] = passData.enableFrustum ? 1.0f : 0.0f;
        globals.cullParams[2] = passData.enableHZB ? 1.0f : 0.0f;
        globals.cullParams[3] = static_cast<gp::Float32>(kHzbMipCount - 1u);
        globals.hzbSize[0] = static_cast<gp::Float32>(passData.hzbWidth);
        globals.hzbSize[1] = static_cast<gp::Float32>(passData.hzbHeight);
        for (gp::UInt32 i = 0u; i < drawCount; ++i)
        {
            const SceneMeshDraw& draw = passData.view->draws[i];
            globals.drawSpheres[i][0] = draw.worldBoundsCenter[0];
            globals.drawSpheres[i][1] = draw.worldBoundsCenter[1];
            globals.drawSpheres[i][2] = draw.worldBoundsCenter[2];
            globals.drawSpheres[i][3] = draw.worldBoundsRadius;
            globals.drawIndexCounts[i >> 2u][i & 3u] = draw.indexCount;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.prevHzb));
        params.setShaderSampler(2u, passData.pointClampSampler);
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.indirectArgs));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getGroupCount(drawCount, 64u), 1u, 1u);
    }
    ));

    // 3. Wave 1: 4 Directional Shadow Cascades (Multi-View, Indirect) + DepthPrePass (Indirect)
    for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
    {
        GeometryPassData shadowData{};
        shadowData.resources = passResources;
        shadowData.view = shadedView;
        std::memcpy(shadowData.viewProjection, cascadeVP[c], sizeof(shadowData.viewProjection));
        shadowData.pipeline = renderer.m_shadowPipeline;
        shadowData.vertexShader = settings.shaders.depthPrePassVS;
        shadowData.pixelShader = settings.shaders.depthPrePassPS;
        shadowData.sampler = renderer.m_materialSampler.get();
        shadowData.indirectArgs = indirectDrawArgs;
        shadowData.indirectBaseSlot = (1u + c) * kMaxCulledDraws;
        shadowData.width = shadowMapSize;
        shadowData.height = shadowMapSize;

        const RDGTextureHandle cascadeTarget = shadowCascades[c];
        static_cast<void>(builder.addPass<GeometryPassData>(
            kShadowCascadeNames[c],
            RDGPassFlags::Raster,
            [cascadeTarget, indirectDrawArgs, &shadowData](RDGPassBuilder& passBuilder, GeometryPassData& passData)
                -> void
        {
            static_cast<void>(passBuilder.useIndirectArgsBuffer(indirectDrawArgs));
            static_cast<void>(passBuilder.writeDepthStencil(
                cascadeTarget,
                RenderTargetLoadAction::Clear,
                RenderTargetStoreAction::Store,
                RenderTargetLoadAction::NoAction,
                RenderTargetStoreAction::NoAction,
                gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
            ));
            passData = shadowData;
        },
            [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
        {
            if (passData.view != nullptr)
            {
                drawSceneGeometry(ctx, passData);
            }
        }
        ));
    }

    static_cast<void>(builder.addPass<SkyIBLPassData>(
        "SkyIBL",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, skyIBL, &settings](
            RDGPassBuilder& passBuilder, SkyIBLPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.writeTexture(skyIBL, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_skyIBLPipeline;
        passData.computeShader = settings.shaders.skyIBLCS;
        passData.skyIBL = passBuilder.createUAV(skyIBL, makeTexture2DUAVDesc());
    },
        [](const RDGPassExecutionContext& ctx, const SkyIBLPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        SkyIBLGlobals globals{};
        std::memcpy(globals.sunDirection, passData.view->sunDirection, sizeof(passData.view->sunDirection));
        globals.sunDirection[3] = passData.view->sunIntensity;
        globals.skyParams[0] = passData.view->ambientIntensity;
        globals.skyParams[1] = static_cast<gp::Float32>(kIBLQuadrantSize);

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setUAVParameter(1u, ctx.resources.getUAV(passData.skyIBL));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        const gp::UInt32 groups = getGroupCount(kIBLQuadrantSize * 2u, 8u);
        ctx.cmdList.dispatchComputeShader(groups, groups, 1u);
    }
    ));

    GeometryPassData depthPassData{};
    depthPassData.resources = passResources;
    depthPassData.view = shadedView;
    std::memcpy(depthPassData.viewProjection, jitteredVP, sizeof(depthPassData.viewProjection));
    depthPassData.pipeline = renderer.m_depthPrePassPipelines[fill];
    depthPassData.vertexShader = settings.shaders.depthPrePassVS;
    depthPassData.pixelShader = settings.shaders.depthPrePassPS;
    depthPassData.sampler = renderer.m_materialSampler.get();
    depthPassData.indirectArgs = indirectDrawArgs;
    depthPassData.indirectBaseSlot = 0u;
    depthPassData.width = width;
    depthPassData.height = height;
    static_cast<void>(builder.addPass<GeometryPassData>(
        "DepthPrePass",
        RDGPassFlags::Raster,
        [sceneDepth, indirectDrawArgs, &depthPassData](RDGPassBuilder& passBuilder, GeometryPassData& passData) -> void
    {
        static_cast<void>(passBuilder.useIndirectArgsBuffer(indirectDrawArgs));
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            RenderTargetLoadAction::Clear,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        ));
        passData = depthPassData;
    },
        [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
    {
        if (passData.view != nullptr)
        {
            drawSceneGeometry(ctx, passData);
        }
    }
    ));

    // Wave 2: BuildHZB (Async, extracted for next frame's InstanceCull) || GBuffer + Velocity (Raster) || LightCull
    // (Async)
    static_cast<void>(builder.addPass<BuildHZBPassData>(
        "BuildHZB",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, sceneDepth, hzb, width, height, hzbWidth, hzbHeight, &settings](
            RDGPassBuilder& passBuilder, BuildHZBPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(hzb, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_buildHzbPipeline;
        passData.computeShader = settings.shaders.buildHzbCS;
        passData.sceneDepth = sceneDepth;
        for (gp::UInt32 mip = 0u; mip < kHzbMipCount; ++mip)
        {
            passData.hzbMips[mip] = passBuilder.createUAV(hzb, makeTexture2DMipUAVDesc(mip));
        }
        passData.sourceWidth = width;
        passData.sourceHeight = height;
        passData.hzbWidth = hzbWidth;
        passData.hzbHeight = hzbHeight;
    },
        [](const RDGPassExecutionContext& ctx, const BuildHZBPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        BuildHZBGlobals globals{};
        globals.sourceSize[0] = static_cast<gp::Float32>(passData.sourceWidth);
        globals.sourceSize[1] = static_cast<gp::Float32>(passData.sourceHeight);
        globals.sourceSize[2] = static_cast<gp::Float32>(passData.hzbWidth);
        globals.sourceSize[3] = static_cast<gp::Float32>(passData.hzbHeight);

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneDepth));
        for (gp::UInt32 mip = 0u; mip < kHzbMipCount; ++mip)
        {
            params.setUAVParameter(2u + mip, ctx.resources.getUAV(passData.hzbMips[mip]));
        }
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(
            getGroupCount(passData.hzbWidth, 16u), getGroupCount(passData.hzbHeight, 16u), 1u
        );
    }
    ));

    GeometryPassData gbufferPassData = depthPassData;
    gbufferPassData.pipeline = renderer.m_gbufferPipelines[fill];
    gbufferPassData.vertexShader = settings.shaders.gbufferVS;
    gbufferPassData.pixelShader = settings.shaders.gbufferPS;
    gbufferPassData.bindsMetallicRoughness = true;
    static_cast<void>(builder.addPass<GeometryPassData>(
        "GBuffer",
        RDGPassFlags::Raster,
        [sceneDepth, gbufferA, gbufferB, gbufferC, gbufferD, indirectDrawArgs, &gbufferPassData](
            RDGPassBuilder& passBuilder, GeometryPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.useIndirectArgsBuffer(indirectDrawArgs));
        static_cast<void>(
            passBuilder.writeRenderTarget(0u, gbufferA, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(
            passBuilder.writeRenderTarget(1u, gbufferB, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(
            passBuilder.writeRenderTarget(2u, gbufferC, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(
            passBuilder.writeRenderTarget(3u, gbufferD, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            RenderTargetLoadAction::Load,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop
        ));
        passData = gbufferPassData;
    },
        [](const RDGPassExecutionContext& ctx, const GeometryPassData& passData) -> void
    {
        if (passData.view != nullptr)
        {
            drawSceneGeometry(ctx, passData);
        }
    }
    ));

    VelocityPassData velocityData{};
    velocityData.resources = passResources;
    velocityData.view = shadedView;
    std::memcpy(velocityData.jitteredViewProj, jitteredVP, sizeof(velocityData.jitteredViewProj));
    if (shadedView != nullptr)
    {
        std::memcpy(
            velocityData.currUnjitteredViewProj, shadedView->viewProjection, sizeof(velocityData.currUnjitteredViewProj)
        );
    }
    std::memcpy(velocityData.prevUnjitteredViewProj, prevUnjitteredVP, sizeof(velocityData.prevUnjitteredViewProj));
    velocityData.pipeline = renderer.m_velocityPipelines[fill];
    velocityData.vertexShader = settings.shaders.velocityVS;
    velocityData.pixelShader = settings.shaders.velocityPS;
    velocityData.sampler = renderer.m_materialSampler.get();
    velocityData.indirectArgs = indirectDrawArgs;
    velocityData.width = width;
    velocityData.height = height;
    static_cast<void>(builder.addPass<VelocityPassData>(
        "Velocity",
        RDGPassFlags::Raster,
        [sceneDepth, velocityBuffer, indirectDrawArgs, &velocityData](
            RDGPassBuilder& passBuilder, VelocityPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.useIndirectArgsBuffer(indirectDrawArgs));
        static_cast<void>(passBuilder.writeRenderTarget(
            0u, velocityBuffer, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
        ));
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            RenderTargetLoadAction::Load,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop
        ));
        passData = velocityData;
    },
        [](const RDGPassExecutionContext& ctx, const VelocityPassData& passData) -> void
    {
        if (passData.view != nullptr)
        {
            drawSceneVelocity(ctx, passData);
        }
    }
    ));

    static_cast<void>(builder.addPass<LightCullPassData>(
        "LightCull",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         shadedView,
         &invJitteredVP,
         sceneDepth,
         lightGrid,
         gridElementCount,
         width,
         height,
         &settings](RDGPassBuilder& passBuilder, LightCullPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(lightGrid, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        std::memcpy(passData.inverseViewProjection, invJitteredVP, sizeof(passData.inverseViewProjection));
        passData.pipeline = renderer.m_lightCullPipeline;
        passData.computeShader = settings.shaders.lightCullCS;
        passData.sceneDepth = sceneDepth;
        passData.lightGrid = passBuilder.createUAV(
            lightGrid, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), gridElementCount)
        );
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const LightCullPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        LightCullGlobals globals{};
        std::memcpy(
            globals.inverseViewProjection, passData.inverseViewProjection, sizeof(globals.inverseViewProjection)
        );
        globals.grid[0] = packLightSpheres(*passData.view, globals.lightPositionRadius);
        globals.grid[1] = getTileCount(passData.width);
        globals.grid[2] = passData.width;
        globals.grid[3] = passData.height;

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneDepth));
        params.setUAVParameter(2u, ctx.resources.getUAV(passData.lightGrid));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getTileCount(passData.width), getTileCount(passData.height), 1u);
    }
    ));

    // 4. Wave 2-3: SSAO -> SSAOBlur (Async Compute)
    static_cast<void>(builder.addPass<SSAOPassData>(
        "SSAO",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         shadedView,
         &jitteredVP,
         &invJitteredVP,
         sceneDepth,
         gbufferB,
         ssaoRaw,
         width,
         height,
         &settings](RDGPassBuilder& passBuilder, SSAOPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readTexture(gbufferB, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(ssaoRaw, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_ssaoPipeline;
        passData.computeShader = settings.shaders.ssaoCS;
        passData.sceneDepth = sceneDepth;
        passData.gbufferB = gbufferB;
        passData.output = passBuilder.createUAV(ssaoRaw, makeTexture2DUAVDesc());
        std::memcpy(passData.globals.viewProjection, jitteredVP, sizeof(passData.globals.viewProjection));
        std::memcpy(
            passData.globals.inverseViewProjection, invJitteredVP, sizeof(passData.globals.inverseViewProjection)
        );
        passData.globals.params[0] = static_cast<gp::Float32>(width);
        passData.globals.params[1] = static_cast<gp::Float32>(height);
        passData.globals.params[2] = settings.ssaoRadius;
        passData.globals.params[3] = settings.enableSSAO ? settings.ssaoIntensity : 0.0f;
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const SSAOPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneDepth));
        params.setShaderTexture(2u, ctx.resources.getTexture(passData.gbufferB));
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getGroupCount(passData.width, 8u), getGroupCount(passData.height, 8u), 1u);
    }
    ));

    static_cast<void>(builder.addPass<SSAOBlurPassData>(
        "SSAOBlur",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, ssaoRaw, sceneDepth, ssaoBlurred, width, height, &settings](
            RDGPassBuilder& passBuilder, SSAOBlurPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(ssaoRaw, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(ssaoBlurred, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_ssaoBlurPipeline;
        passData.computeShader = settings.shaders.ssaoBlurCS;
        passData.ssaoRaw = ssaoRaw;
        passData.sceneDepth = sceneDepth;
        passData.output = passBuilder.createUAV(ssaoBlurred, makeTexture2DUAVDesc());
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const SSAOBlurPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        SSAOBlurGlobals globals{};
        globals.params[0] = static_cast<gp::Float32>(passData.width);
        globals.params[1] = static_cast<gp::Float32>(passData.height);
        globals.params[2] = 250.0f;

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.ssaoRaw));
        params.setShaderTexture(2u, ctx.resources.getTexture(passData.sceneDepth));
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getGroupCount(passData.width, 8u), getGroupCount(passData.height, 8u), 1u);
    }
    ));

    // 5. Wave 4: DeferredLighting (CSM + Point Lights + SkyIBL + SSAO)
    static_cast<void>(builder.addPass<LightingPassData>(
        "DeferredLighting",
        RDGPassFlags::Compute,
        [&renderer,
         &passResources,
         shadedView,
         &invJitteredVP,
         &cascadeVP,
         &cascadeSplits,
         shadowMapSize,
         sceneDepth,
         gbufferA,
         gbufferB,
         gbufferC,
         gbufferD,
         lightGrid,
         &shadowCascades,
         ssaoBlurred,
         skyIBL,
         sceneColorHDR,
         gridElementCount,
         width,
         height,
         &settings](RDGPassBuilder& passBuilder, LightingPassData& passData) -> void
    {
        for (const RDGTextureHandle gbuffer: { gbufferA, gbufferB, gbufferC, gbufferD, sceneDepth })
        {
            static_cast<void>(passBuilder.readTexture(gbuffer, ResourceAccess::SRVCompute));
        }
        static_cast<void>(passBuilder.readBuffer(lightGrid, ResourceAccess::SRVCompute));
        for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
        {
            static_cast<void>(passBuilder.readTexture(shadowCascades[c], ResourceAccess::SRVCompute));
            passData.shadowCascades[c] = shadowCascades[c];
        }
        static_cast<void>(passBuilder.readTexture(ssaoBlurred, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readTexture(skyIBL, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(sceneColorHDR, ResourceAccess::UAVCompute));

        passData.resources = passResources;
        passData.view = shadedView;
        std::memcpy(passData.inverseViewProjection, invJitteredVP, sizeof(passData.inverseViewProjection));
        std::memcpy(passData.cascadeViewProj, cascadeVP, sizeof(passData.cascadeViewProj));
        std::memcpy(passData.cascadeSplits, cascadeSplits, sizeof(passData.cascadeSplits));
        passData.shadowTexelSize = settings.enableShadows ? (1.0f / static_cast<gp::Float32>(shadowMapSize)) : 0.0f;
        passData.pipeline = renderer.m_lightingPipeline;
        passData.computeShader = settings.shaders.lightingCS;
        passData.linearClampSampler = renderer.m_clampLinearSampler.get();
        passData.gbuffers[0] = gbufferA;
        passData.gbuffers[1] = gbufferB;
        passData.gbuffers[2] = gbufferC;
        passData.gbuffers[3] = gbufferD;
        passData.sceneDepth = sceneDepth;
        passData.lightGrid = passBuilder.createSRV(
            lightGrid, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), gridElementCount)
        );
        passData.ssao = ssaoBlurred;
        passData.skyIBL = skyIBL;
        passData.output = passBuilder.createUAV(sceneColorHDR, makeTexture2DUAVDesc());
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const LightingPassData& passData) -> void
    {
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            (passData.view != nullptr) ? passData.resources.pipelines->resolveComputePipeline(passData.pipeline)
                                       : nullptr;
        gp::rhi::shader::ComputeShader* const shader =
            (pipeline != nullptr)
                ? passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader)
                : nullptr;
        if (shader == nullptr)
        {
            ctx.cmdList.clearUAVFloat(
                ctx.resources.getUAV(passData.output), gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f)
            );
            return;
        }

        const SceneRenderView& activeView = *passData.view;
        LightingGlobals globals{};
        std::memcpy(
            globals.inverseViewProjection, passData.inverseViewProjection, sizeof(globals.inverseViewProjection)
        );
        std::memcpy(globals.cascadeViewProj, passData.cascadeViewProj, sizeof(globals.cascadeViewProj));
        std::memcpy(globals.cascadeSplits, passData.cascadeSplits, sizeof(globals.cascadeSplits));
        globals.shadowParams[0] = passData.shadowTexelSize;
        globals.shadowParams[1] = 0.015f;
        globals.shadowParams[2] = 0.0005f;
        globals.shadowParams[3] = static_cast<gp::Float32>(kIBLQuadrantSize);
        std::memcpy(globals.cameraPosition, activeView.cameraPosition, sizeof(activeView.cameraPosition));
        globals.cameraPosition[3] = activeView.ambientIntensity;
        std::memcpy(globals.sunDirection, activeView.sunDirection, sizeof(activeView.sunDirection));
        globals.sunDirection[3] = activeView.sunIntensity;
        globals.grid[0] = packLightSpheres(activeView, globals.lightPositionRadius);
        globals.grid[1] = getTileCount(passData.width);
        globals.grid[2] = passData.width;
        globals.grid[3] = passData.height;
        for (gp::UInt32 i = 0u; i < globals.grid[0]; ++i)
        {
            const ScenePointLight& light = activeView.lights[i];
            globals.lightColorIntensity[i][0] = light.color[0];
            globals.lightColorIntensity[i][1] = light.color[1];
            globals.lightColorIntensity[i][2] = light.color[2];
            globals.lightColorIntensity[i][3] = light.intensity;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        for (gp::UInt32 i = 0u; i < 4u; ++i)
        {
            params.setShaderTexture(1u + i, ctx.resources.getTexture(passData.gbuffers[i]));
        }
        params.setShaderTexture(5u, ctx.resources.getTexture(passData.sceneDepth));
        params.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.lightGrid));
        for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
        {
            params.setShaderTexture(7u + c, ctx.resources.getTexture(passData.shadowCascades[c]));
        }
        params.setShaderTexture(11u, ctx.resources.getTexture(passData.ssao));
        params.setShaderTexture(12u, ctx.resources.getTexture(passData.skyIBL));
        params.setShaderSampler(13u, passData.linearClampSampler);
        params.setUAVParameter(14u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getTileCount(passData.width), getTileCount(passData.height), 1u);
    }
    ));

    // 6. Wave 5: Temporal Anti-Aliasing (TAA) -> Extracted History
    static_cast<void>(builder.addPass<TAAPassData>(
        "TAA",
        RDGPassFlags::Compute,
        [&renderer,
         &passResources,
         shadedView,
         &unjitteredInvVP,
         &prevUnjitteredVP,
         useCameraJitter,
         sceneColorHDR,
         sceneDepth,
         velocityBuffer,
         taaHistoryPrev,
         hasValidTaaHistory,
         sceneColorTAA,
         width,
         height,
         &settings](RDGPassBuilder& passBuilder, TAAPassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneColorHDR, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readTexture(velocityBuffer, ResourceAccess::SRVCompute));
        if (hasValidTaaHistory)
        {
            static_cast<void>(passBuilder.readTexture(taaHistoryPrev, ResourceAccess::SRVCompute));
        }
        static_cast<void>(passBuilder.writeTexture(sceneColorTAA, ResourceAccess::UAVCompute));

        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_taaPipeline;
        passData.computeShader = settings.shaders.taaCS;
        passData.linearClampSampler = renderer.m_clampLinearSampler.get();
        passData.currentColor = sceneColorHDR;
        passData.sceneDepth = sceneDepth;
        passData.velocity = velocityBuffer;
        passData.historyColor = hasValidTaaHistory ? taaHistoryPrev : sceneColorHDR;
        passData.output = passBuilder.createUAV(sceneColorTAA, makeTexture2DUAVDesc());
        // Use unjittered inverse VP for sky reprojection so a static camera produces exact zero sky velocity.
        std::memcpy(
            passData.globals.inverseViewProjection, unjitteredInvVP, sizeof(passData.globals.inverseViewProjection)
        );
        std::memcpy(passData.globals.prevViewProjection, prevUnjitteredVP, sizeof(passData.globals.prevViewProjection));
        passData.globals.params[0] = static_cast<gp::Float32>(width);
        passData.globals.params[1] = static_cast<gp::Float32>(height);
        passData.globals.params[2] = 0.1f;
        passData.globals.params[3] =
            (useCameraJitter && hasValidTaaHistory && shadedView != nullptr && shadedView->hasPrevViewProjection)
                ? 1.0f
                : 0.0f;
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const TAAPassData& passData) -> void
    {
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            (passData.view != nullptr) ? passData.resources.pipelines->resolveComputePipeline(passData.pipeline)
                                       : nullptr;
        gp::rhi::shader::ComputeShader* const shader =
            (pipeline != nullptr)
                ? passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader)
                : nullptr;
        if (shader == nullptr)
        {
            ctx.cmdList.clearUAVFloat(
                ctx.resources.getUAV(passData.output), gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f)
            );
            return;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.currentColor));
        params.setShaderTexture(2u, ctx.resources.getTexture(passData.sceneDepth));
        params.setShaderTexture(3u, ctx.resources.getTexture(passData.velocity));
        params.setShaderTexture(4u, ctx.resources.getTexture(passData.historyColor));
        params.setShaderSampler(5u, passData.linearClampSampler);
        params.setUAVParameter(6u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getGroupCount(passData.width, 8u), getGroupCount(passData.height, 8u), 1u);
    }
    ));

    // 7. Wave 6-8: Auto-Exposure Histogram (Async Compute) || Bloom (Graphics Compute)
    static_cast<void>(builder.addPass<HistogramClearPassData>(
        "LuminanceHistogramClear",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, luminanceHistogram, &settings](
            RDGPassBuilder& passBuilder, HistogramClearPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.writeBuffer(luminanceHistogram, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_histogramClearPipeline;
        passData.computeShader = settings.shaders.histogramClearCS;
        passData.histogram = passBuilder.createUAV(
            luminanceHistogram,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kHistogramBinCount)
        );
    },
        [](const RDGPassExecutionContext& ctx, const HistogramClearPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setUAVParameter(0u, ctx.resources.getUAV(passData.histogram));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(1u, 1u, 1u);
    }
    ));

    static_cast<void>(builder.addPass<HistogramPassData>(
        "LuminanceHistogram",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer, &passResources, shadedView, sceneColorTAA, luminanceHistogram, width, height, &settings](
            RDGPassBuilder& passBuilder, HistogramPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneColorTAA, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(luminanceHistogram, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_histogramPipeline;
        passData.computeShader = settings.shaders.histogramCS;
        passData.sceneColor = sceneColorTAA;
        passData.histogram = passBuilder.createUAV(
            luminanceHistogram,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kHistogramBinCount)
        );
        passData.width = width;
        passData.height = height;
    },
        [](const RDGPassExecutionContext& ctx, const HistogramPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        HistogramGlobals globals{};
        globals.params[0] = static_cast<gp::Float32>(passData.width);
        globals.params[1] = static_cast<gp::Float32>(passData.height);
        globals.params[2] = kHistogramMinLog2Lum;
        globals.params[3] = 1.0f / kHistogramLog2LumRange;

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneColor));
        params.setUAVParameter(2u, ctx.resources.getUAV(passData.histogram));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(getTileCount(passData.width), getTileCount(passData.height), 1u);
    }
    ));

    static_cast<void>(builder.addPass<AutoExposurePassData>(
        "AutoExposure",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [&renderer,
         &passResources,
         shadedView,
         luminanceHistogram,
         exposureHistoryPrev,
         hasValidExposureHistory,
         exposureBuffer,
         &settings](RDGPassBuilder& passBuilder, AutoExposurePassData& passData) -> void
    {
        static_cast<void>(passBuilder.readBuffer(luminanceHistogram, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.readBuffer(exposureHistoryPrev, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(exposureBuffer, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_autoExposurePipeline;
        passData.computeShader = settings.shaders.autoExposureCS;
        passData.histogram = passBuilder.createSRV(
            luminanceHistogram,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kHistogramBinCount)
        );
        passData.prevExposure = passBuilder.createSRV(
            exposureHistoryPrev, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), 2u)
        );
        passData.outputExposure = passBuilder.createUAV(
            exposureBuffer, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), 2u)
        );
        const gp::Float32 dt = (shadedView != nullptr) ? shadedView->deltaTime : (1.0f / 60.0f);
        passData.globals.params0[0] = kHistogramMinLog2Lum;
        passData.globals.params0[1] = kHistogramLog2LumRange;
        passData.globals.params0[2] = dt * settings.autoExposureSpeed;
        passData.globals.params0[3] = hasValidExposureHistory ? 1.0f : 0.0f;
        passData.globals.params1[0] = settings.autoExposureMinLuminance;
        passData.globals.params1[1] = settings.autoExposureMaxLuminance;
        passData.globals.params1[2] = 0.18f;
        passData.globals.params1[3] = 0.0f;
    },
        [](const RDGPassExecutionContext& ctx, const AutoExposurePassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
        params.setShaderResourceViewParameter(1u, ctx.resources.getSRV(passData.histogram));
        params.setShaderResourceViewParameter(2u, ctx.resources.getSRV(passData.prevExposure));
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.outputExposure));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(1u, 1u, 1u);
    }
    ));

    static_cast<void>(builder.addPass<BloomPassData>(
        "BloomDownsample",
        RDGPassFlags::Compute,
        [&renderer, &passResources, shadedView, sceneColorTAA, bloomQuarter, bloomQuarterW, bloomQuarterH, &settings](
            RDGPassBuilder& passBuilder, BloomPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneColorTAA, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(bloomQuarter, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_bloomDownsamplePipeline;
        passData.computeShader = settings.shaders.bloomDownsampleCS;
        passData.linearClampSampler = renderer.m_clampLinearSampler.get();
        passData.source = sceneColorTAA;
        passData.output = passBuilder.createUAV(bloomQuarter, makeTexture2DUAVDesc());
        passData.globals.params[0] = static_cast<gp::Float32>(bloomQuarterW);
        passData.globals.params[1] = static_cast<gp::Float32>(bloomQuarterH);
        passData.globals.params[2] = settings.bloomThreshold;
        passData.globals.params[3] = 0.5f;
        passData.outWidth = bloomQuarterW;
        passData.outHeight = bloomQuarterH;
    },
        [](const RDGPassExecutionContext& ctx, const BloomPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.source));
        params.setShaderSampler(2u, passData.linearClampSampler);
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(
            getGroupCount(passData.outWidth, 8u), getGroupCount(passData.outHeight, 8u), 1u
        );
    }
    ));

    static_cast<void>(builder.addPass<BloomPassData>(
        "BloomUpsample",
        RDGPassFlags::Compute,
        [&renderer, &passResources, shadedView, bloomQuarter, bloomHalf, bloomHalfW, bloomHalfH, &settings](
            RDGPassBuilder& passBuilder, BloomPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readTexture(bloomQuarter, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(bloomHalf, ResourceAccess::UAVCompute));
        passData.resources = passResources;
        passData.view = shadedView;
        passData.pipeline = renderer.m_bloomUpsamplePipeline;
        passData.computeShader = settings.shaders.bloomUpsampleCS;
        passData.linearClampSampler = renderer.m_clampLinearSampler.get();
        passData.source = bloomQuarter;
        passData.output = passBuilder.createUAV(bloomHalf, makeTexture2DUAVDesc());
        passData.globals.params[0] = static_cast<gp::Float32>(bloomHalfW);
        passData.globals.params[1] = static_cast<gp::Float32>(bloomHalfH);
        passData.globals.params[2] = 1.5f;
        passData.globals.params[3] = 0.0f;
        passData.outWidth = bloomHalfW;
        passData.outHeight = bloomHalfH;
    },
        [](const RDGPassExecutionContext& ctx, const BloomPassData& passData) -> void
    {
        if (passData.view == nullptr)
        {
            return;
        }
        gp::rhi::pipeline::ComputePipelineState* const pipeline =
            passData.resources.pipelines->resolveComputePipeline(passData.pipeline);
        gp::rhi::shader::ComputeShader* const shader =
            passData.resources.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.computeShader);
        if (pipeline == nullptr || shader == nullptr)
        {
            return;
        }

        ctx.cmdList.setComputePipelineState(pipeline);
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
        params.setShaderTexture(1u, ctx.resources.getTexture(passData.source));
        params.setShaderSampler(2u, passData.linearClampSampler);
        params.setUAVParameter(3u, ctx.resources.getUAV(passData.output));
        ctx.cmdList.setBatchedShaderParameters(shader, params);
        ctx.cmdList.dispatchComputeShader(
            getGroupCount(passData.outWidth, 8u), getGroupCount(passData.outHeight, 8u), 1u
        );
    }
    ));

    // 8. Wave 9: Tonemap (or BufferVisualization) -> Output
    const SceneViewOutput* const viewOutput = builder.getBlackboard().tryGet<SceneViewOutput>();
    const RDGTextureHandle target =
        (viewOutput != nullptr && viewOutput->colorTarget.isValid()) ? viewOutput->colorTarget : backBuffer;

    const bool isHeadless = !target.isValid();
    const RDGTextureHandle output =
        isHeadless
            ? builder.createTexture(
                  "SceneColorLDR",
                  makeTargetDesc("SceneColorLDR", width, height, gp::rhi::PixelFormat::R8G8B8A8_UNorm, kRenderTarget)
              )
            : target;

    TonemapPassData tonemapData{};
    tonemapData.resources = passResources;
    tonemapData.sceneColorHDR = sceneColorTAA;
    tonemapData.bloom = bloomHalf;
    tonemapData.pixelShader = settings.shaders.tonemapPS;
    tonemapData.linearClampSampler = renderer.m_clampLinearSampler.get();

    RDGTextureHandle debugInspectTarget{};
    gp::Float32 debugInspectMode = 0.0f;
    if (hasDebugInspectRequest)
    {
        const RDGTextureHandle candidate = builder.findTextureByName(view->debugInspectTexture);
        const gp::rdg::RDGTextureNode* const candidateNode =
            candidate.isValid() ? builder.getTextureNode(candidate) : nullptr;
        if (candidateNode != nullptr && candidate != output &&
            candidateNode->desc.dimension == gp::rhi::resource::TextureDimension::Texture2D &&
            candidateNode->desc.arraySize == 1u &&
            (candidateNode->desc.flags & TextureCreateFlags::ShaderResource) != TextureCreateFlags::None)
        {
            debugInspectTarget = candidate;
            debugInspectMode = selectDebugInspectMode(candidateNode->desc.format);
        }
    }
    const bool isInspectingTexture = debugInspectTarget.isValid();

    const gp::rdg::RDGTextureNode* const outputNode = builder.getTextureNode(output);
    if (canShade && outputNode != nullptr)
    {
        const gp::rhi::resource::TextureDesc& outputDesc = outputNode->desc;
        const ShaderAssetHandle outputShader = isInspectingTexture ? settings.shaders.debugInspectPS
                                               : isVisualizing     ? settings.shaders.bufferVisualizationPS
                                                                   : settings.shaders.tonemapPS;
        tonemapData.pipeline = renderer.findOrRegisterOutputPipeline(outputDesc.format, outputDesc.flags, outputShader);
        tonemapData.outputWidth = static_cast<gp::UInt32>(outputDesc.extent.x);
        tonemapData.outputHeight = static_cast<gp::UInt32>(outputDesc.extent.y);
        const gp::Float32 outW =
            static_cast<gp::Float32>((tonemapData.outputWidth > 0u) ? tonemapData.outputWidth : 1u);
        const gp::Float32 outH =
            static_cast<gp::Float32>((tonemapData.outputHeight > 0u) ? tonemapData.outputHeight : 1u);
        tonemapData.globals.params[0] = static_cast<gp::Float32>(width) / outW;
        tonemapData.globals.params[1] = static_cast<gp::Float32>(height) / outH;
        tonemapData.globals.params[2] = settings.exposure;
        tonemapData.globals.params[3] =
            ((outputDesc.flags & TextureCreateFlags::SRGB) != TextureCreateFlags::None) ? 0.0f : 1.0f;
        tonemapData.globals.postParams[0] = settings.enableBloom ? settings.bloomIntensity : 0.0f;
        tonemapData.globals.postParams[1] = settings.enableAutoExposure ? 1.0f : 0.0f;
        tonemapData.globals.postParams[2] = 1.0f / outW;
        tonemapData.globals.postParams[3] = 1.0f / outH;
    }

    const bool writesEveryPixel = tonemapData.pipeline.isValid();
    if (isInspectingTexture && writesEveryPixel)
    {
        DebugInspectPassData inspectData{};
        inspectData.resources = passResources;
        inspectData.pipeline = tonemapData.pipeline;
        inspectData.pixelShader = settings.shaders.debugInspectPS;
        inspectData.pointClampSampler = renderer.m_clampPointSampler.get();
        inspectData.inspectTexture = debugInspectTarget;
        inspectData.outputWidth = tonemapData.outputWidth;
        inspectData.outputHeight = tonemapData.outputHeight;
        inspectData.globals.params[0] = tonemapData.globals.postParams[2];
        inspectData.globals.params[1] = tonemapData.globals.postParams[3];
        inspectData.globals.params[2] = debugInspectMode;
        inspectData.globals.params[3] = tonemapData.globals.params[3];

        static_cast<void>(builder.addPass<DebugInspectPassData>(
            "DebugTextureInspect",
            RDGPassFlags::Raster,
            [debugInspectTarget, output, &inspectData](RDGPassBuilder& passBuilder, DebugInspectPassData& passData)
                -> void
        {
            static_cast<void>(passBuilder.readTexture(debugInspectTarget, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.writeRenderTarget(
                0u, output, RenderTargetLoadAction::NoAction, RenderTargetStoreAction::Store
            ));
            passData = inspectData;
        },
            [](const RDGPassExecutionContext& ctx, const DebugInspectPassData& passData) -> void
        {
            gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
                passData.resources.pipelines->resolveGraphicsPipeline(passData.pipeline);
            gp::rhi::shader::PixelShader* const pixelShader =
                passData.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(passData.pixelShader);
            if (pipeline == nullptr || pixelShader == nullptr)
            {
                return;
            }

            ctx.cmdList.setViewport(
                0.0f,
                0.0f,
                0.0f,
                static_cast<gp::Float32>(passData.outputWidth),
                static_cast<gp::Float32>(passData.outputHeight),
                1.0f
            );
            ctx.cmdList.setGraphicsPipelineState(pipeline, 0u, true);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
            params.setShaderTexture(1u, ctx.resources.getTexture(passData.inspectTexture));
            params.setShaderSampler(2u, passData.pointClampSampler);
            ctx.cmdList.setBatchedShaderParameters(pixelShader, params);
            ctx.cmdList.drawPrimitive(0u, 1u, 1u);
        }
        ));
    }
    else if (isVisualizing && writesEveryPixel)
    {
        BufferVisualizationPassData visualizationData{};
        visualizationData.resources = passResources;
        visualizationData.pipeline = tonemapData.pipeline;
        visualizationData.pixelShader = settings.shaders.bufferVisualizationPS;
        visualizationData.linearClampSampler = renderer.m_clampLinearSampler.get();
        BufferVisualizationGlobals& globals = visualizationData.globals;
        std::memcpy(globals.inverseViewProjection, invJitteredVP, sizeof(globals.inverseViewProjection));
        std::memcpy(globals.cascadeViewProj, cascadeVP, sizeof(globals.cascadeViewProj));
        std::memcpy(globals.cascadeSplits, cascadeSplits, sizeof(globals.cascadeSplits));
        globals.shadowParams[0] = settings.enableShadows ? (1.0f / static_cast<gp::Float32>(shadowMapSize)) : 0.0f;
        globals.shadowParams[1] = 0.015f;
        globals.shadowParams[2] = 0.0005f;
        globals.shadowParams[3] = 0.0f;
        std::memcpy(globals.cameraPosition, view->cameraPosition, sizeof(globals.cameraPosition));
        globals.cameraPosition[3] = view->visualizationDepthRange;
        globals.params[0] = static_cast<gp::Float32>(tonemapData.outputWidth);
        globals.params[1] = static_cast<gp::Float32>(tonemapData.outputHeight);
        globals.params[2] = settings.exposure;
        globals.params[3] = tonemapData.globals.params[3];
        globals.mode[0] =
            static_cast<gp::UInt32>(view->visualization) - static_cast<gp::UInt32>(BufferVisualization::Overview);
        globals.mode[1] = getTileCount(width);
        globals.mode[2] = width;
        globals.mode[3] = height;
        static_cast<void>(builder.addPass<BufferVisualizationPassData>(
            "BufferVisualization",
            RDGPassFlags::Raster,
            [sceneColorTAA,
             gbufferA,
             gbufferB,
             gbufferC,
             sceneDepth,
             lightGrid,
             ssaoBlurred,
             velocityBuffer,
             bloomHalf,
             &shadowCascades,
             gridElementCount,
             output,
             &visualizationData](RDGPassBuilder& passBuilder, BufferVisualizationPassData& passData) -> void
        {
            passData = visualizationData;
            const RDGTextureHandle textures[5] = { sceneColorTAA, gbufferA, gbufferB, gbufferC, sceneDepth };
            for (gp::UInt32 i = 0u; i < 5u; ++i)
            {
                static_cast<void>(passBuilder.readTexture(textures[i], ResourceAccess::SRVGraphicsPixel));
                passData.textures[i] = textures[i];
            }
            static_cast<void>(passBuilder.readBuffer(lightGrid, ResourceAccess::SRVGraphicsPixel));
            passData.lightGrid = passBuilder.createSRV(
                lightGrid, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), gridElementCount)
            );
            static_cast<void>(passBuilder.readTexture(ssaoBlurred, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.readTexture(velocityBuffer, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.readTexture(bloomHalf, ResourceAccess::SRVGraphicsPixel));
            passData.ssao = ssaoBlurred;
            passData.velocity = velocityBuffer;
            passData.bloom = bloomHalf;
            for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
            {
                static_cast<void>(passBuilder.readTexture(shadowCascades[c], ResourceAccess::SRVGraphicsPixel));
                passData.shadowCascades[c] = shadowCascades[c];
            }
            static_cast<void>(passBuilder.writeRenderTarget(
                0u, output, RenderTargetLoadAction::NoAction, RenderTargetStoreAction::Store
            ));
        },
            [](const RDGPassExecutionContext& ctx, const BufferVisualizationPassData& passData) -> void
        {
            gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
                passData.resources.pipelines->resolveGraphicsPipeline(passData.pipeline);
            gp::rhi::shader::PixelShader* const pixelShader =
                passData.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(passData.pixelShader);
            if (pipeline == nullptr || pixelShader == nullptr)
            {
                return;
            }

            ctx.cmdList.setViewport(0.0f, 0.0f, 0.0f, passData.globals.params[0], passData.globals.params[1], 1.0f);
            ctx.cmdList.setGraphicsPipelineState(pipeline, 0u, true);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
            for (gp::UInt32 i = 0u; i < 5u; ++i)
            {
                params.setShaderTexture(1u + i, ctx.resources.getTexture(passData.textures[i]));
            }
            params.setShaderResourceViewParameter(6u, ctx.resources.getSRV(passData.lightGrid));
            params.setShaderTexture(7u, ctx.resources.getTexture(passData.ssao));
            params.setShaderTexture(8u, ctx.resources.getTexture(passData.velocity));
            params.setShaderTexture(9u, ctx.resources.getTexture(passData.bloom));
            for (gp::UInt32 c = 0u; c < kShadowCascadeCount; ++c)
            {
                params.setShaderTexture(10u + c, ctx.resources.getTexture(passData.shadowCascades[c]));
            }
            params.setShaderSampler(14u, passData.linearClampSampler);
            ctx.cmdList.setBatchedShaderParameters(pixelShader, params);
            ctx.cmdList.drawPrimitive(0u, 1u, 1u);
        }
        ));
    }
    else
    {
        static_cast<void>(builder.addPass<TonemapPassData>(
            "Tonemap",
            isHeadless ? RDGPassFlags::Raster | RDGPassFlags::NeverCull : RDGPassFlags::Raster,
            [sceneColorTAA, bloomHalf, exposureBuffer, output, writesEveryPixel, &tonemapData](
                RDGPassBuilder& passBuilder, TonemapPassData& passData
            ) -> void
        {
            static_cast<void>(passBuilder.readTexture(sceneColorTAA, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.readTexture(bloomHalf, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.readBuffer(exposureBuffer, ResourceAccess::SRVGraphicsPixel));
            static_cast<void>(passBuilder.writeRenderTarget(
                0u,
                output,
                writesEveryPixel ? RenderTargetLoadAction::NoAction : RenderTargetLoadAction::Clear,
                RenderTargetStoreAction::Store
            ));
            passData = tonemapData;
            passData.exposure = passBuilder.createSRV(
                exposureBuffer, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), 2u)
            );
        },
            [](const RDGPassExecutionContext& ctx, const TonemapPassData& passData) -> void
        {
            if (!passData.pipeline.isValid())
            {
                return;
            }
            gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
                passData.resources.pipelines->resolveGraphicsPipeline(passData.pipeline);
            gp::rhi::shader::PixelShader* const pixelShader =
                passData.resources.shaders->getShaderAs<gp::rhi::shader::PixelShader>(passData.pixelShader);
            if (pipeline == nullptr || pixelShader == nullptr)
            {
                return;
            }

            ctx.cmdList.setViewport(
                0.0f,
                0.0f,
                0.0f,
                static_cast<gp::Float32>(passData.outputWidth),
                static_cast<gp::Float32>(passData.outputHeight),
                1.0f
            );
            ctx.cmdList.setGraphicsPipelineState(pipeline, 0u, true);
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(passData.globals)), &passData.globals);
            params.setShaderTexture(1u, ctx.resources.getTexture(passData.sceneColorHDR));
            params.setShaderTexture(2u, ctx.resources.getTexture(passData.bloom));
            params.setShaderSampler(3u, passData.linearClampSampler);
            params.setShaderResourceViewParameter(4u, ctx.resources.getSRV(passData.exposure));
            ctx.cmdList.setBatchedShaderParameters(pixelShader, params);
            ctx.cmdList.drawPrimitive(0u, 1u, 1u);
        }
        ));
    }

    SceneTextures& sceneTextures = builder.getBlackboard().create<SceneTextures>();
    sceneTextures.sceneDepth = sceneDepth;
    sceneTextures.sceneColor = output;
}

}   // namespace gp::renderer
