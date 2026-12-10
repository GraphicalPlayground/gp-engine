// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "deferred/DeferredRenderer.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"    // IWYU pragma: keep
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "commands/CommandTypes.hpp"           // IWYU pragma: keep
#include "console/AutoConsoleVariable.hpp"
#include "core/ClearValueBinding.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "deferred/RenderFrameInputs.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "execution/RDGHost.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "lighting/LightTree.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "memory/Memory.hpp"
#include "pathtracing/PathTracer.hpp"   // IWYU pragma: keep
#include "pathtracing/PathTracerDenoiser.hpp"
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/BoundShaderState.hpp"   // IWYU pragma: keep
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/PipelineEnums.hpp"
#include "pipeline/RasterizerStateDesc.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/RDGResourcePool.hpp"
#include "scene/RayTracingSceneManager.hpp"
#include "scene/RenderScene.hpp"
#include "visbuffer/VisibilityBuffer.hpp"
#include <cmath>

namespace gp::renderer::deferred
{

namespace
{

/// @brief Toggle between `VK_EXT_mesh_shader` (`1`) and the vertex-pulling cluster rasterization baseline (`0`).
gp::console::AutoConsoleVariable<bool> g_cvarClusterUseMeshShaders(
    "r.Cluster.UseMeshShaders",
    false,
    "Use VK_EXT_mesh_shader for cluster rasterization instead of the vertex-pulling baseline."
);

/// @brief Toggle Visibility Buffer rasterization (`R32_UInt` + Reverse-Z `D32_Float`) during Phase 9 bring-up.
gp::console::AutoConsoleVariable<bool> g_cvarUseVisBuffer(
    "r.Renderer.UseVisBuffer",
    false,
    "Enable Visibility Buffer raster pass (packed Instance/Cluster/Triangle IDs) alongside legacy GBuffer during bring-up."
);

/// @brief Toggle HW + SW hybrid micropolygon compute rasterization (`MicropolyRaster.hlsl` + `VisBufferMerge.hlsl`).
gp::console::AutoConsoleVariable<bool> g_cvarUseSwRaster(
    "r.Cluster.UseSwRaster",
    true,
    "Route sub-pixel / 1-4 px clusters to the compute software rasterizer and merge into the unified Visibility Buffer."
);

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
    gp::memory::setMemory(outMatrix, 0, sizeof(outMatrix));
    outMatrix[0] = 1.0f;
    outMatrix[5] = 1.0f;
    outMatrix[10] = 1.0f;
    outMatrix[12] = ndcOffsetX;
    outMatrix[13] = ndcOffsetY;
    outMatrix[15] = 1.0f;
}

/// @brief Inverts a column-major 4x4 matrix.
/// @param[in] matrix Matrix to invert.
/// @param[out] outInverse Its inverse (identity when singular).
void invertColumnMajor(const gp::Float32 (&matrix)[16], gp::Float32 (&outInverse)[16]) noexcept
{
    gp::math::Matrix4x4F rowMajor{};
    for (gp::UInt32 row = 0u; row < 4u; ++row)
    {
        for (gp::UInt32 column = 0u; column < 4u; ++column)
        {
            rowMajor(row, column) = matrix[column * 4u + row];
        }
    }
    const gp::math::Matrix4x4F inverse = rowMajor.inversed();
    for (gp::UInt32 row = 0u; row < 4u; ++row)
    {
        for (gp::UInt32 column = 0u; column < 4u; ++column)
        {
            outInverse[column * 4u + row] = inverse(row, column);
        }
    }
}

/// @brief Resolves the host's frame inputs into the view the passes shade.
/// @details The sun is the scene's first directional light; the first `kMaxSceneLights` point lights are shaded.
/// @param[in] inputs Host inputs with a scene and resources.
/// @param[in] gpuScene The renderer's GPU Scene.
/// @param[out] outView View to fill.
void resolveShadedView(const RenderFrameInputs& inputs, const GpuScene& gpuScene, ShadedView& outView) noexcept
{
    const RenderView& view = inputs.view;
    multiplyColumnMajor(view.clipFromView, view.viewFromWorld, outView.viewProjection);
    invertColumnMajor(outView.viewProjection, outView.inverseViewProjection);
    gp::memory::copyMemory(
        outView.prevViewProjection,
        view.hasPrevClipFromWorld ? view.prevClipFromWorld : outView.viewProjection,
        sizeof(outView.prevViewProjection)
    );
    outView.hasPrevViewProjection = view.hasPrevClipFromWorld;
    outView.nearPlane = view.nearPlane;
    outView.farPlane = view.farPlane;
    const gp::Float32 projY = gp::math::abs(view.clipFromView[5]);
    outView.tanHalfFov = (projY > 1e-4f) ? (1.0f / projY) : 0.57735f;
    outView.deltaTime = view.deltaTime;
    outView.frameIndex = view.frameIndex;
    gp::memory::copyMemory(outView.cameraPosition, view.cameraPosition, sizeof(outView.cameraPosition));
    outView.ambientIntensity = view.ambientIntensity;
    outView.isWireframe = view.isWireframe;
    outView.visualization = view.visualization;
    outView.visualizationDepthRange = view.visualizationDepthRange;
    outView.debugInspectTexture = view.debugInspectTexture;
    outView.selectedInstance = view.selectedInstance;

    bool hasSun = false;
    outView.analyticLights = inputs.scene->getLights();
    for (const GpuLight& light: outView.analyticLights)
    {
        if (light.type == GpuLightType::Directional && !hasSun)
        {
            hasSun = true;
            for (gp::UInt32 axis = 0u; axis < 3u; ++axis)
            {
                outView.sunDirection[axis] = -light.direction[axis];
            }
            // shortcut: the sun's tint is dropped (the lighting pass takes one intensity); pass the color once
            //           `DeferredLighting.hlsl` takes one.
            const gp::Float32 maxRG = (light.color[0] > light.color[1]) ? light.color[0] : light.color[1];
            outView.sunIntensity = (maxRG > light.color[2]) ? maxRG : light.color[2];
        }
        else if (light.type == GpuLightType::Point && outView.lightCount < kMaxSceneLights)
        {
            ShadedPointLight& pointLight = outView.lights[outView.lightCount++];
            gp::memory::copyMemory(pointLight.position, light.position, sizeof(pointLight.position));
            pointLight.radius = light.range;
            gp::memory::copyMemory(pointLight.color, light.color, sizeof(pointLight.color));
            pointLight.intensity = 1.0f;   // `GpuLight::color` is already scaled by the intensity.
        }
    }
    outView.scene = inputs.scene;
    outView.resources = inputs.resources;
    outView.gpuScene = &gpuScene;
}

}   // namespace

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
    const gp::Float32 invW = (gp::math::abs(rw) > 1e-6f) ? (1.0f / rw) : 1.0f;
    outPoint[0] = rx * invW;
    outPoint[1] = ry * invW;
    outPoint[2] = rz * invW;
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

}   // namespace gp::renderer::deferred

namespace gp::renderer
{

using namespace deferred;   // Stage TU: the deferred renderer's internal vocabulary.

DeferredRenderer::DeferredRenderer() noexcept
    : m_gpuScene(gp::makeUnique<GpuScene>())
{}

DeferredRenderer::~DeferredRenderer() noexcept = default;

const GpuSceneLodStats& DeferredRenderer::getLodStats() const noexcept
{
    static constexpr GpuSceneLodStats kEmpty{};
    return m_gpuScene ? m_gpuScene->getLodStats() : kEmpty;
}

const ClusterDagLiveStats& DeferredRenderer::getClusterDagStats() const noexcept
{
    return m_clusterDagStats;
}

bool DeferredRenderer::supportsDynamicReloading() const noexcept
{
    return true;
}

void DeferredRenderer::registerPasses(gp::rdg::RDGHost& host, const gp::rdg::RDGFeatureId feature) noexcept
{
    m_host = &host;

    // One callback per stage, in dependency order: each stage reads the contracts the previous ones published.
    constexpr gp::rdg::RDGBuildFunction kStages[kFeatureStageCount] = {
        &DeferredRenderer::addFrameSetup,        &DeferredRenderer::addCullingPasses,
        &DeferredRenderer::addShadowPasses,      &DeferredRenderer::addGeometryPasses,
        &DeferredRenderer::addHZBPasses,         &DeferredRenderer::addLightingPasses,
        &DeferredRenderer::addPostProcessPasses, &DeferredRenderer::addOutputPasses,
    };
    for (const gp::rdg::RDGBuildFunction stage: kStages)
    {
        host.getPassRegistry().registerPass(feature, stage, this);
    }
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
        gp::memory::copyMemory(&m_settings, settings.data(), sizeof(m_settings));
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
        if (m_selectionHistory.isValid())
        {
            static_cast<void>(pool.releaseExtractedTexture(m_selectionHistory));
        }
        if (m_pendingSelectionHistory.isValid() && m_pendingSelectionHistory != m_selectionHistory)
        {
            static_cast<void>(pool.releaseExtractedTexture(m_pendingSelectionHistory));
        }
        if (m_hzbHistory.isValid())
        {
            static_cast<void>(pool.releaseExtractedTexture(m_hzbHistory));
        }
        if (m_pendingHzbHistory.isValid() && m_pendingHzbHistory != m_hzbHistory)
        {
            static_cast<void>(pool.releaseExtractedTexture(m_pendingHzbHistory));
        }
        if (m_ptHistory.isValid())
        {
            static_cast<void>(pool.releaseExtractedTexture(m_ptHistory));
        }
        if (m_pendingPtHistory.isValid() && m_pendingPtHistory != m_ptHistory)
        {
            static_cast<void>(pool.releaseExtractedTexture(m_pendingPtHistory));
        }
    }
    m_taaHistory = gp::rdg::RDGPooledTextureHandle{};
    m_pendingTaaHistory = gp::rdg::RDGPooledTextureHandle{};
    m_taaHistoryWidth = 0u;
    m_taaHistoryHeight = 0u;
    m_exposureHistory = gp::rdg::RDGPooledBufferHandle{};
    m_pendingExposureHistory = gp::rdg::RDGPooledBufferHandle{};
    m_selectionHistory = gp::rdg::RDGPooledTextureHandle{};
    m_pendingSelectionHistory = gp::rdg::RDGPooledTextureHandle{};
    m_selectionHistoryWidth = 0u;
    m_selectionHistoryHeight = 0u;
    m_hzbHistory = gp::rdg::RDGPooledTextureHandle{};
    m_pendingHzbHistory = gp::rdg::RDGPooledTextureHandle{};
    m_hzbHistoryWidth = 0u;
    m_hzbHistoryHeight = 0u;
    m_ptHistory = gp::rdg::RDGPooledTextureHandle{};
    m_pendingPtHistory = gp::rdg::RDGPooledTextureHandle{};
    m_ptHistoryWidth = 0u;
    m_ptHistoryHeight = 0u;
    m_ptAccumFrameCount = 0u;
}

bool DeferredRenderer::ensurePipelines() noexcept
{
    if (m_host == nullptr || !m_settings.shaders.isComplete())
    {
        return false;
    }
    if (m_lightingPipeline.isValid() &&
        gp::memory::compareMemory(&m_builtShaders, &m_settings.shaders, sizeof(DeferredRendererShaders)) == 0)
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
    m_opaqueBlend = rhi->createBlendState(BlendStateDesc{});
    m_rasterizerStates[0] =
        rhi->createRasterizerState(RasterizerStateDesc(RasterizerFillMode::Solid, RasterizerCullMode::None, false));
    m_rasterizerStates[1] =
        rhi->createRasterizerState(RasterizerStateDesc(RasterizerFillMode::Wireframe, RasterizerCullMode::None, false));

    RasterizerStateDesc shadowRasterDesc(RasterizerFillMode::Solid, RasterizerCullMode::None, false);
    shadowRasterDesc.depthBias = -1.5f;
    shadowRasterDesc.slopeScaleDepthBias = -1.75f;
    m_shadowRasterizerState = rhi->createRasterizerState(shadowRasterDesc);

    m_depthWriteState = rhi->createDepthStencilState(DepthStencilStateDesc(true, CompareFunction::DepthNearOrEqual));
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
    if (!m_opaqueBlend.isValid() || !m_rasterizerStates[0].isValid() || !m_rasterizerStates[1].isValid() ||
        !m_shadowRasterizerState.isValid() || !m_depthWriteState.isValid() || !m_depthEqualState.isValid() ||
        !m_depthDisabledState.isValid() || !m_materialSampler.isValid() || !m_clampLinearSampler.isValid() ||
        !m_clampPointSampler.isValid())
    {
        GP_LOG_ERROR(LogRenderer, "DeferredRenderer: failed to create fixed-function states.");
        releasePipelines();
        return false;
    }

    // No vertex declaration: the scene vertex stages pull their attributes from the `GeometryPool` streams.
    GraphicsPipelineStateInitializer geometry{};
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
    if (m_settings.shaders.clusterGeometryVS.isValid())
    {
        m_clusterShadowPipeline = cache.registerGraphicsPipeline(
            shadowInit, m_settings.shaders.clusterGeometryVS, m_settings.shaders.depthPrePassPS
        );
    }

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

        GraphicsPipelineStateInitializer depthPrePassLoad = depthPrePass;
        depthPrePassLoad.depthTargetLoadAction = RenderTargetLoadAction::Load;
        m_depthPrePassLoadPipelines[fill] = cache.registerGraphicsPipeline(
            depthPrePassLoad, m_settings.shaders.depthPrePassVS, m_settings.shaders.depthPrePassPS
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

        if (m_settings.shaders.clusterGeometryVS.isValid())
        {
            m_clusterDepthPrePassPipelines[fill] = cache.registerGraphicsPipeline(
                depthPrePass, m_settings.shaders.clusterGeometryVS, m_settings.shaders.depthPrePassPS
            );
            m_clusterDepthPrePassLoadPipelines[fill] = cache.registerGraphicsPipeline(
                depthPrePassLoad, m_settings.shaders.clusterGeometryVS, m_settings.shaders.depthPrePassPS
            );
            m_clusterGbufferPipelines[fill] = cache.registerGraphicsPipeline(
                gbuffer, m_settings.shaders.clusterGeometryVS, m_settings.shaders.gbufferPS
            );
        }
        if (m_settings.shaders.clusterVelocityVS.isValid())
        {
            m_clusterVelocityPipelines[fill] = cache.registerGraphicsPipeline(
                velocity, m_settings.shaders.clusterVelocityVS, m_settings.shaders.velocityPS
            );
        }
        if (gp::rhi::getRHIGlobals().supportsMeshShadersTier0 && m_settings.shaders.clusterGeometryMS.isValid())
        {
            m_meshDepthPrePassPipelines[fill] = cache.registerMeshGraphicsPipeline(
                depthPrePass, m_settings.shaders.clusterGeometryMS, m_settings.shaders.depthPrePassPS
            );
            m_meshDepthPrePassLoadPipelines[fill] = cache.registerMeshGraphicsPipeline(
                depthPrePassLoad, m_settings.shaders.clusterGeometryMS, m_settings.shaders.depthPrePassPS
            );
            m_meshGbufferPipelines[fill] = cache.registerMeshGraphicsPipeline(
                gbuffer, m_settings.shaders.clusterGeometryMS, m_settings.shaders.gbufferPS
            );
        }
        if (gp::rhi::getRHIGlobals().supportsMeshShadersTier0 && m_settings.shaders.clusterVelocityMS.isValid())
        {
            m_meshVelocityPipelines[fill] = cache.registerMeshGraphicsPipeline(
                velocity, m_settings.shaders.clusterVelocityMS, m_settings.shaders.velocityPS
            );
        }

        GraphicsPipelineStateInitializer visBuffer = depthPrePass;
        visBuffer.renderTargetsEnabled = 1u;
        visBuffer.renderTargetFormats[0] = kVisBufferFormat;
        GraphicsPipelineStateInitializer visBufferLoad = visBuffer;
        visBufferLoad.depthTargetLoadAction = RenderTargetLoadAction::Load;

        if (m_settings.shaders.visBufferVS.isValid() && m_settings.shaders.visBufferPS.isValid())
        {
            m_visBufferPipelines[fill] = cache.registerGraphicsPipeline(
                visBuffer, m_settings.shaders.visBufferVS, m_settings.shaders.visBufferPS
            );
            m_visBufferLoadPipelines[fill] = cache.registerGraphicsPipeline(
                visBufferLoad, m_settings.shaders.visBufferVS, m_settings.shaders.visBufferPS
            );
        }
        if (gp::rhi::getRHIGlobals().supportsMeshShadersTier0 && m_settings.shaders.visBufferMS.isValid() &&
            m_settings.shaders.visBufferMeshPS.isValid())
        {
            m_meshVisBufferPipelines[fill] = cache.registerMeshGraphicsPipeline(
                visBuffer, m_settings.shaders.visBufferMS, m_settings.shaders.visBufferMeshPS
            );
            m_meshVisBufferLoadPipelines[fill] = cache.registerMeshGraphicsPipeline(
                visBufferLoad, m_settings.shaders.visBufferMS, m_settings.shaders.visBufferMeshPS
            );
        }
    }

    m_sceneScatterUploadPipeline = cache.registerComputePipeline(m_settings.shaders.sceneScatterUploadCS);
    m_instanceCullPipeline = cache.registerComputePipeline(m_settings.shaders.instanceCullCS);
    if (m_settings.shaders.clusterCullCS.isValid())
    {
        m_clusterCullPipeline = cache.registerComputePipeline(m_settings.shaders.clusterCullCS);
    }
    if (m_settings.shaders.clusterDagClearQueueCS.isValid())
    {
        m_clusterDagClearQueuePipeline = cache.registerComputePipeline(m_settings.shaders.clusterDagClearQueueCS);
    }
    if (m_settings.shaders.clusterDagSeedCS.isValid())
    {
        m_clusterDagSeedPipeline = cache.registerComputePipeline(m_settings.shaders.clusterDagSeedCS);
    }
    if (m_settings.shaders.clusterDagTraverseCS.isValid())
    {
        m_clusterDagTraversePipeline = cache.registerComputePipeline(m_settings.shaders.clusterDagTraverseCS);
    }
    if (m_settings.shaders.clusterDagPersistentCS.isValid())
    {
        m_clusterDagPersistentPipeline = cache.registerComputePipeline(m_settings.shaders.clusterDagPersistentCS);
    }
    m_buildHzbPipeline = cache.registerComputePipeline(m_settings.shaders.buildHzbCS);
    m_skyIBLPipeline = cache.registerComputePipeline(m_settings.shaders.skyIBLCS);
    m_lightCullPipeline = cache.registerComputePipeline(m_settings.shaders.lightCullCS);
    m_ssaoPipeline = cache.registerComputePipeline(m_settings.shaders.ssaoCS);
    m_ssaoBlurPipeline = cache.registerComputePipeline(m_settings.shaders.ssaoBlurCS);
    m_lightingPipeline = cache.registerComputePipeline(m_settings.shaders.lightingCS);
    if (m_settings.shaders.visTileClearCS.isValid())
    {
        m_visTileClearPipeline = cache.registerComputePipeline(m_settings.shaders.visTileClearCS);
    }
    if (m_settings.shaders.visTileClassifyCS.isValid())
    {
        m_visTileClassifyPipeline = cache.registerComputePipeline(m_settings.shaders.visTileClassifyCS);
    }
    if (m_settings.shaders.visBufferShadeCS.isValid())
    {
        m_visBufferShadePipeline = cache.registerComputePipeline(m_settings.shaders.visBufferShadeCS);
    }
    if (m_settings.shaders.swRasterClearCS.isValid())
    {
        m_swRasterClearPipeline = cache.registerComputePipeline(m_settings.shaders.swRasterClearCS);
    }
    if (m_settings.shaders.swRasterCS.isValid())
    {
        m_swRasterPipeline = cache.registerComputePipeline(m_settings.shaders.swRasterCS);
    }
    if (m_settings.shaders.visBufferMergePS.isValid())
    {
        GraphicsPipelineStateInitializer visMerge = geometry;
        visMerge.rasterizerState = m_rasterizerStates[0].get();
        visMerge.depthStencilState = m_depthWriteState.get();
        visMerge.depthTargetLoadAction = RenderTargetLoadAction::Load;
        visMerge.depthStencilAccess = gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;
        visMerge.renderTargetsEnabled = 1u;
        visMerge.renderTargetFormats[0] = kVisBufferFormat;
        visMerge.renderTargetFlags[0] = kRenderTarget;
        m_visBufferMergePipeline =
            cache.registerGraphicsPipeline(visMerge, m_settings.shaders.tonemapVS, m_settings.shaders.visBufferMergePS);
    }
    if (m_settings.shaders.pathTraceLiveCS.isValid())
    {
        m_pathTraceLivePipeline = cache.registerComputePipeline(m_settings.shaders.pathTraceLiveCS);
    }
    m_taaPipeline = cache.registerComputePipeline(m_settings.shaders.taaCS);
    m_histogramClearPipeline = cache.registerComputePipeline(m_settings.shaders.histogramClearCS);
    m_histogramPipeline = cache.registerComputePipeline(m_settings.shaders.histogramCS);
    m_autoExposurePipeline = cache.registerComputePipeline(m_settings.shaders.autoExposureCS);
    m_bloomDownsamplePipeline = cache.registerComputePipeline(m_settings.shaders.bloomDownsampleCS);
    m_bloomUpsamplePipeline = cache.registerComputePipeline(m_settings.shaders.bloomUpsampleCS);

    // Pre-warm pipelines on the render thread (OS stack) so first-frame driver compilation never runs on a 64 KiB
    // parallel-recording worker fiber.
    static_cast<void>(cache.resolveGraphicsPipeline(m_shadowPipeline));
    static_cast<void>(cache.resolveGraphicsPipeline(m_clusterShadowPipeline));
    for (gp::UInt32 fill = 0u; fill < 2u; ++fill)
    {
        static_cast<void>(cache.resolveGraphicsPipeline(m_depthPrePassPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_depthPrePassLoadPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_gbufferPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_velocityPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_clusterDepthPrePassPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_clusterDepthPrePassLoadPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_clusterGbufferPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_clusterVelocityPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_meshDepthPrePassPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_meshDepthPrePassLoadPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_meshGbufferPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_meshVelocityPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_visBufferPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_visBufferLoadPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_meshVisBufferPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_meshVisBufferLoadPipelines[fill]));
    }
    static_cast<void>(cache.resolveGraphicsPipeline(m_visBufferMergePipeline));
    for (const PipelineHandle computePipe: { m_sceneScatterUploadPipeline,
                                             m_instanceCullPipeline,
                                             m_clusterCullPipeline,
                                             m_clusterDagClearQueuePipeline,
                                             m_clusterDagSeedPipeline,
                                             m_clusterDagTraversePipeline,
                                             m_clusterDagPersistentPipeline,
                                             m_buildHzbPipeline,
                                             m_skyIBLPipeline,
                                             m_lightCullPipeline,
                                             m_ssaoPipeline,
                                             m_ssaoBlurPipeline,
                                             m_lightingPipeline,
                                             m_visTileClearPipeline,
                                             m_visTileClassifyPipeline,
                                             m_visBufferShadePipeline,
                                             m_swRasterClearPipeline,
                                             m_swRasterPipeline,
                                             m_pathTraceLivePipeline,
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
        static_cast<void>(cache.unregisterPipeline(m_clusterShadowPipeline));
        for (gp::UInt32 fill = 0u; fill < 2u; ++fill)
        {
            static_cast<void>(cache.unregisterPipeline(m_depthPrePassPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_depthPrePassLoadPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_gbufferPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_velocityPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_clusterDepthPrePassPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_clusterDepthPrePassLoadPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_clusterGbufferPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_clusterVelocityPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_meshDepthPrePassPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_meshDepthPrePassLoadPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_meshGbufferPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_meshVelocityPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_visBufferPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_visBufferLoadPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_meshVisBufferPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_meshVisBufferLoadPipelines[fill]));
        }
        static_cast<void>(cache.unregisterPipeline(m_sceneScatterUploadPipeline));
        static_cast<void>(cache.unregisterPipeline(m_instanceCullPipeline));
        static_cast<void>(cache.unregisterPipeline(m_clusterCullPipeline));
        static_cast<void>(cache.unregisterPipeline(m_clusterDagClearQueuePipeline));
        static_cast<void>(cache.unregisterPipeline(m_clusterDagSeedPipeline));
        static_cast<void>(cache.unregisterPipeline(m_clusterDagTraversePipeline));
        static_cast<void>(cache.unregisterPipeline(m_clusterDagPersistentPipeline));
        static_cast<void>(cache.unregisterPipeline(m_buildHzbPipeline));
        static_cast<void>(cache.unregisterPipeline(m_skyIBLPipeline));
        static_cast<void>(cache.unregisterPipeline(m_lightCullPipeline));
        static_cast<void>(cache.unregisterPipeline(m_ssaoPipeline));
        static_cast<void>(cache.unregisterPipeline(m_ssaoBlurPipeline));
        static_cast<void>(cache.unregisterPipeline(m_lightingPipeline));
        static_cast<void>(cache.unregisterPipeline(m_visTileClearPipeline));
        static_cast<void>(cache.unregisterPipeline(m_visTileClassifyPipeline));
        static_cast<void>(cache.unregisterPipeline(m_visBufferShadePipeline));
        static_cast<void>(cache.unregisterPipeline(m_swRasterClearPipeline));
        static_cast<void>(cache.unregisterPipeline(m_swRasterPipeline));
        static_cast<void>(cache.unregisterPipeline(m_visBufferMergePipeline));
        static_cast<void>(cache.unregisterPipeline(m_pathTraceLivePipeline));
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
    m_clusterShadowPipeline = PipelineHandle{};
    for (gp::UInt32 fill = 0u; fill < 2u; ++fill)
    {
        m_depthPrePassPipelines[fill] = PipelineHandle{};
        m_depthPrePassLoadPipelines[fill] = PipelineHandle{};
        m_gbufferPipelines[fill] = PipelineHandle{};
        m_velocityPipelines[fill] = PipelineHandle{};
        m_clusterDepthPrePassPipelines[fill] = PipelineHandle{};
        m_clusterDepthPrePassLoadPipelines[fill] = PipelineHandle{};
        m_clusterGbufferPipelines[fill] = PipelineHandle{};
        m_clusterVelocityPipelines[fill] = PipelineHandle{};
        m_meshDepthPrePassPipelines[fill] = PipelineHandle{};
        m_meshDepthPrePassLoadPipelines[fill] = PipelineHandle{};
        m_meshGbufferPipelines[fill] = PipelineHandle{};
        m_meshVelocityPipelines[fill] = PipelineHandle{};
        m_visBufferPipelines[fill] = PipelineHandle{};
        m_visBufferLoadPipelines[fill] = PipelineHandle{};
        m_meshVisBufferPipelines[fill] = PipelineHandle{};
        m_meshVisBufferLoadPipelines[fill] = PipelineHandle{};
        m_rasterizerStates[fill].reset();
    }
    m_shadowRasterizerState.reset();
    m_sceneScatterUploadPipeline = PipelineHandle{};
    m_instanceCullPipeline = PipelineHandle{};
    m_clusterCullPipeline = PipelineHandle{};
    m_clusterDagClearQueuePipeline = PipelineHandle{};
    m_clusterDagSeedPipeline = PipelineHandle{};
    m_clusterDagTraversePipeline = PipelineHandle{};
    m_clusterDagPersistentPipeline = PipelineHandle{};
    m_buildHzbPipeline = PipelineHandle{};
    m_skyIBLPipeline = PipelineHandle{};
    m_lightCullPipeline = PipelineHandle{};
    m_ssaoPipeline = PipelineHandle{};
    m_ssaoBlurPipeline = PipelineHandle{};
    m_lightingPipeline = PipelineHandle{};
    m_visTileClearPipeline = PipelineHandle{};
    m_visTileClassifyPipeline = PipelineHandle{};
    m_visBufferShadePipeline = PipelineHandle{};
    m_swRasterClearPipeline = PipelineHandle{};
    m_swRasterPipeline = PipelineHandle{};
    m_visBufferMergePipeline = PipelineHandle{};
    m_pathTraceLivePipeline = PipelineHandle{};
    m_taaPipeline = PipelineHandle{};
    m_histogramClearPipeline = PipelineHandle{};
    m_histogramPipeline = PipelineHandle{};
    m_autoExposurePipeline = PipelineHandle{};
    m_bloomDownsamplePipeline = PipelineHandle{};
    m_bloomUpsamplePipeline = PipelineHandle{};
    m_outputPipelineCount = 0u;
    m_builtShaders = DeferredRendererShaders{};
    m_opaqueBlend.reset();
    m_depthWriteState.reset();
    m_depthEqualState.reset();
    m_depthDisabledState.reset();
    m_materialSampler.reset();
    m_clampLinearSampler.reset();
    m_clampPointSampler.reset();
    m_gpuScene->release();
    if (m_rayTracingScene)
    {
        m_rayTracingScene->release();
        m_rayTracingScene.reset();
    }
    if (m_lightTree)
    {
        m_lightTree->releaseGpuBuffers();
        m_lightTree.reset();
    }
    m_ptLastLightsHash = 0u;
    for (gp::UInt32 i = 0u; i < kDagStatsReadbackSlots; ++i)
    {
        m_dagStatsReadback[i].reset();
        m_dagStatsReadbackWritten[i] = false;
    }
    m_dagStatsFrameCursor = 0u;
    m_clusterDagStats = ClusterDagLiveStats{};
}

void DeferredRenderer::addFrameSetup(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    DeferredRenderer& renderer = *static_cast<DeferredRenderer*>(userData);
    DeferredViewData& viewData = builder.getBlackboard().create<DeferredViewData>();
    viewData.settings = renderer.m_settings;
    const DeferredRendererSettings& settings = viewData.settings;
    viewData.width = (settings.renderWidth > 0u) ? settings.renderWidth : 1u;
    viewData.height = (settings.renderHeight > 0u) ? settings.renderHeight : 1u;
    viewData.shadowMapSize = (settings.shadowMapSize >= 64u) ? settings.shadowMapSize : 256u;
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 shadowMapSize = viewData.shadowMapSize;

    const RenderFrameInputs* const inputs = builder.getBlackboard().tryGet<RenderFrameInputs>();
    const bool hasInputs = (inputs != nullptr) && (inputs->scene != nullptr) && (inputs->resources != nullptr);
    const bool canShade = hasInputs && renderer.ensurePipelines();
    ShadedView* view = nullptr;
    if (canShade)
    {
        viewData.resources.shaders = &renderer.m_host->getShaderRegistry();
        viewData.resources.pipelines = &renderer.m_host->getPSOCache();
        view = &builder.getBlackboard().create<ShadedView>();
        resolveShadedView(*inputs, *renderer.m_gpuScene, *view);
        if (settings.freezeCulling)
        {
            if (!renderer.m_hasFrozenCullCamera)
            {
                gp::memory::copyMemory(
                    renderer.m_frozenCullViewProj, view->viewProjection, sizeof(renderer.m_frozenCullViewProj)
                );
                gp::memory::copyMemory(
                    renderer.m_frozenCullCameraPos, view->cameraPosition, sizeof(renderer.m_frozenCullCameraPos)
                );
                renderer.m_frozenTanHalfFov = view->tanHalfFov;
                renderer.m_hasFrozenCullCamera = true;
            }
        }
        else
        {
            renderer.m_hasFrozenCullCamera = false;
        }
    }
    viewData.view = view;
    const ShadedView* const shadedView = viewData.view;
    viewData.fill = (canShade && view->isWireframe) ? 1u : 0u;
    viewData.isVisualizing =
        canShade && view->visualization != BufferVisualization::Off && settings.shaders.bufferVisualizationPS.isValid();
    viewData.hasDebugInspectRequest =
        canShade && !view->debugInspectTexture.isNone() && settings.shaders.debugInspectPS.isValid();
    viewData.useClusterMeshShaders =
        (settings.useClusterMeshShaders || g_cvarClusterUseMeshShaders.getValueOnRenderThread()) &&
        gp::rhi::getRHIGlobals().supportsMeshShadersTier0 && settings.shaders.clusterGeometryMS.isValid() &&
        settings.shaders.clusterVelocityMS.isValid();
    const bool visBufferDebugRequested = canShade && (view->visualization == BufferVisualization::ClusterID ||
                                                      view->visualization == BufferVisualization::TriangleID ||
                                                      view->visualization == BufferVisualization::RasterizerPath ||
                                                      view->visualization == BufferVisualization::LodLevel ||
                                                      view->visualization == BufferVisualization::Overdraw ||
                                                      view->visualization == BufferVisualization::ClusterGroup ||
                                                      view->visualization == BufferVisualization::PageResidency);
    viewData.useVisibilityBuffer =
        settings.useVisibilityBuffer || g_cvarUseVisBuffer.getValueOnRenderThread() || visBufferDebugRequested;
    viewData.useSwRaster = viewData.useVisibilityBuffer && settings.enableSwRaster &&
                           g_cvarUseSwRaster.getValueOnRenderThread() && viewData.fill == 0u &&
                           gp::rhi::getRHIGlobals().supportsBufferAtomicInt64 &&
                           settings.shaders.swRasterClearCS.isValid() && settings.shaders.swRasterCS.isValid() &&
                           settings.shaders.visBufferMergePS.isValid();
    const bool ptReferenceMode = settings.pathTracingReferenceMode || isPathTracingReferenceModeEnabled();
    // Disable Halton jitter + TAA blending while inspecting buffers or when Path Tracing accumulates
    // (Reference/Denoiser).
    viewData.useCameraJitter = settings.enableTAA && !viewData.isVisualizing && !viewData.hasDebugInspectRequest &&
                               !(settings.enablePathTracing && (ptReferenceMode || settings.enableDenoiser));
    const bool useCameraJitter = viewData.useCameraJitter;

    // Camera jitter for TAA (Halton 2,3 over 16 frames) and cascade matrices.
    gp::Float32(&jitteredVP)[16] = viewData.jitteredViewProj;
    gp::Float32(&invJitteredVP)[16] = viewData.invJitteredViewProj;
    gp::Float32(&unjitteredInvVP)[16] = viewData.unjitteredInvViewProj;
    gp::Float32(&prevUnjitteredVP)[16] = viewData.prevUnjitteredViewProj;
    gp::Float32(&cascadeVP)[kShadowCascadeCount][16] = viewData.cascadeViewProj;
    gp::Float32(&cascadeSplits)[4] = viewData.cascadeSplits;
    if (shadedView != nullptr)
    {
        gp::memory::copyMemory(unjitteredInvVP, shadedView->inverseViewProjection, sizeof(unjitteredInvVP));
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
            gp::memory::copyMemory(jitteredVP, shadedView->viewProjection, sizeof(jitteredVP));
            gp::memory::copyMemory(invJitteredVP, shadedView->inverseViewProjection, sizeof(invJitteredVP));
        }

        if (shadedView->hasPrevViewProjection)
        {
            gp::memory::copyMemory(prevUnjitteredVP, shadedView->prevViewProjection, sizeof(prevUnjitteredVP));
        }
        else
        {
            gp::memory::copyMemory(prevUnjitteredVP, shadedView->viewProjection, sizeof(prevUnjitteredVP));
        }

        computeShadowCascades(*shadedView, shadowMapSize, settings.shadowMaxDistance, cascadeVP, cascadeSplits);
    }
}

}   // namespace gp::renderer
