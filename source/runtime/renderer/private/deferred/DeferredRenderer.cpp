// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "deferred/DeferredRenderer.hpp"
#include "atmosphere/AtmosphereLighting.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"    // IWYU pragma: keep
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "commands/CommandTypes.hpp"           // IWYU pragma: keep
#include "console/AutoConsoleVariable.hpp"
#include "core/ClearValueBinding.hpp"
#include "debug/RDGEventScope.hpp"
#include "debug/ShaderPrint.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "deferred/RenderFrameInputs.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "execution/RDGHost.hpp"
#include "gi/surfacecache/SurfaceCacheCardPass.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "lighting/LightTree.hpp"
#include "materials/MaterialShaderManager.hpp"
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
#include "resources/GpuResourceManager.hpp"
#include "resources/RDGResourcePool.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/RenderScene.hpp"
#include "shadows/vsm/VsmPagePool.hpp"
#include "visbuffer/VisibilityBuffer.hpp"
#include <cmath>   // IWYU pragma: keep

namespace gp::renderer::deferred
{

namespace
{

/// @brief Allows `VK_EXT_mesh_shader`; `0` forces the vertex-pulling cluster rasterization baseline.
gp::console::AutoConsoleVariable<bool> g_cvarClusterUseMeshShaders(
    "r.Cluster.UseMeshShaders",
    true,
    "Use VK_EXT_mesh_shader for cluster rasterization where the GPU has it (0 = vertex-pulling baseline)."
);

/// @brief Allows Visibility Buffer rasterization (`R32_UInt` + Reverse-Z `D32_Float`); `0` forces the legacy GBuffer.
gp::console::AutoConsoleVariable<bool> g_cvarUseVisBuffer(
    "r.Renderer.UseVisBuffer", true, "Rasterize packed Instance/Cluster/Triangle IDs, then shade (0 = legacy GBuffer)."
);

/// @brief Toggle HW + SW hybrid micropolygon compute rasterization (`MicropolyRaster.hlsl` + `VisBufferMerge.hlsl`).
gp::console::AutoConsoleVariable<bool> g_cvarUseSwRaster(
    "r.Cluster.UseSwRaster",
    true,
    "Route sub-pixel / 1-4 px clusters to the compute software rasterizer and merge into the unified Visibility Buffer."
);

/// @brief Allows the Virtual Shadow Maps page pool and page tables; `0` forces cascaded shadow maps.
gp::console::AutoConsoleVariable<bool> g_cvarShadowVirtualEnable(
    "r.Shadow.Virtual.Enable", true, "Render Virtual Shadow Maps (0 = cascaded shadow maps)."
);

/// @brief Maximum physical 128x128 pages allocated in the Virtual Shadow Map `Texture2DArray` pool.
gp::console::AutoConsoleVariable<gp::Int32> g_cvarShadowVirtualMaxPhysicalPages(
    "r.Shadow.Virtual.MaxPhysicalPages",
    2048,
    "Maximum physical 128x128 pages in the Virtual Shadow Map Texture2DArray pool (clamped to [16, 4096])."
);

/// @brief Toggle the physical atmosphere (0 = procedural sky).
gp::console::AutoConsoleVariable<bool> g_cvarAtmosphereEnable(
    "r.Atmosphere.Enable",
    true,
    "Render the physical atmosphere: sky, sun and moon color, aerial perspective (0 = procedural sky)."
);

/// @brief The atmosphere's shaders, in the order of `m_atmospherePipelines`.
constexpr gp::rdg::ShaderAssetHandle DeferredRendererShaders::* kAtmosphereShaders[] = {
    &DeferredRendererShaders::atmosphereTransmittanceCS,   &DeferredRendererShaders::atmosphereMultiScatteringCS,
    &DeferredRendererShaders::atmosphereDistantSkyLightCS, &DeferredRendererShaders::atmosphereSkyViewCS,
    &DeferredRendererShaders::atmosphereAerialBuildCS,     &DeferredRendererShaders::atmosphereAerialApplyCS,
    &DeferredRendererShaders::atmosphereSkyCaptureCS,
};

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

/// @brief Resolves the host's frame inputs into the view the passes shade.
/// @details The sun is the scene's first directional light (the one `LightGrid` packs first and shadows).
/// @param[in] inputs Host inputs with a scene and resources.
/// @param[in] lights Lights to shade with: the scene's, or what the atmosphere leaves of them.
/// @param[in] gpuScene The renderer's GPU Scene.
/// @param[out] outView View to fill.
void resolveShadedView(
    const RenderFrameInputs& inputs,
    const gp::ConstVectorView<GpuLight> lights,
    const GpuScene& gpuScene,
    ShadedView& outView
) noexcept
{
    const RenderView& view = inputs.view;
    outView.viewProjection = view.clipFromView * view.viewFromWorld;
    outView.inverseViewProjection = outView.viewProjection.inversed();
    outView.prevViewProjection = view.hasPrevClipFromWorld ? view.prevClipFromWorld : outView.viewProjection;
    outView.hasPrevViewProjection = view.hasPrevClipFromWorld;
    outView.nearPlane = view.nearPlane;
    outView.farPlane = view.farPlane;
    const gp::Float32 projY = gp::math::abs(view.clipFromView.m11);
    outView.tanHalfFov = (projY > 1e-4f) ? (1.0f / projY) : 0.57735f;
    outView.deltaTime = view.deltaTime;
    outView.timeSeconds = view.timeSeconds;
    outView.exposureMode = view.exposureMode;
    outView.manualEV100 = view.manualEV100;
    outView.materialTextureMipBias = view.materialTextureMipBias;
    outView.frameIndex = view.frameIndex;
    gp::memory::copyMemory(outView.cameraPosition, view.cameraPosition, sizeof(outView.cameraPosition));
    outView.ambientIntensity = view.ambientIntensity;
    outView.isWireframe = view.isWireframe;
    outView.visualization = view.visualization;
    outView.visualizationDepthRange = view.visualizationDepthRange;
    outView.debugInspectTexture = view.debugInspectTexture;
    outView.debugInspectVersion = view.debugInspectVersion;
    outView.selectedInstance = view.selectedInstance;

    // Direct lighting reads every light from the light buffer; the view keeps a copy of the first directional one for
    // the shadow maps, global illumination and the procedural sky.
    outView.analyticLights = lights;
    for (const GpuLight& light: outView.analyticLights)
    {
        if (light.type == GpuLightType::Directional)
        {
            for (gp::UInt32 axis = 0u; axis < 3u; ++axis)
            {
                outView.sunDirection[axis] = -light.direction[axis];
                outView.sunIrradiance[axis] = light.color[axis];
            }
            break;
        }
    }
    outView.scene = inputs.scene;
    outView.resources = inputs.resources;
    outView.gpuScene = &gpuScene;
}

}   // namespace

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
{
    static_cast<void>(m_overflowReporter.registerHandlers(m_gpuMessaging.getDispatcher()));
    static_cast<void>(m_sceneExtensions.registerExtension(m_sceneCullingExtension));
    static_cast<void>(m_sceneExtensions.registerExtension(m_pageStreamingExtension));
    static_cast<void>(m_sceneExtensions.registerExtension(m_rayTracingSceneExtension));
    m_rayTracingSceneExtension.setSkinning(&m_skinning);
    static_cast<void>(m_sceneExtensions.registerExtension(m_giSceneExtension));
}

DeferredRenderer::~DeferredRenderer() noexcept = default;

const GpuSceneLodStats& DeferredRenderer::getLodStats() const noexcept
{
    static constexpr GpuSceneLodStats kEmpty{};
    return m_gpuScene ? m_gpuScene->getLodStats() : kEmpty;
}

const GpuScenePayloadStats& DeferredRenderer::getPayloadStats() const noexcept
{
    static constexpr GpuScenePayloadStats kEmpty{};
    return m_gpuScene ? m_gpuScene->getPayloadStats() : kEmpty;
}

const ClusterDagLiveStats& DeferredRenderer::getClusterDagStats() const noexcept
{
    return m_clusterDagStats;
}

const VsmPoolStats& DeferredRenderer::getVsmPoolStats() const noexcept
{
    return m_vsmPoolStats;
}

const GiSceneStats& DeferredRenderer::getGiStats() const noexcept
{
    return m_giSceneExtension.getStats();
}

const SurfaceCacheAtlas& DeferredRenderer::getSurfaceCacheAtlas() const noexcept
{
    return m_surfaceCacheAtlas;
}

const SpatialHashStats& DeferredRenderer::getSpatialHashStats() const noexcept
{
    return m_sceneCullingExtension.getStats();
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
        gbuffer.renderTargetsEnabled = kGBufferTargetCount;
        for (gp::UInt32 target = 0u; target < kGBufferTargetCount; ++target)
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
        m_visBufferLoadInitializers[fill] = visBufferLoad;

        if (m_settings.shaders.visBufferVS.isValid() && m_settings.shaders.visBufferPS.isValid())
        {
            m_visBufferPipelines[fill] = cache.registerGraphicsPipeline(
                visBuffer, m_settings.shaders.visBufferVS, m_settings.shaders.visBufferPS
            );
            m_visBufferLoadPipelines[fill] = cache.registerGraphicsPipeline(
                visBufferLoad, m_settings.shaders.visBufferVS, m_settings.shaders.visBufferPS
            );
        }
        if (m_settings.shaders.visBufferVS.isValid() && m_settings.shaders.visBufferOpaquePS.isValid())
        {
            m_visBufferOpaquePipelines[fill] = cache.registerGraphicsPipeline(
                visBuffer, m_settings.shaders.visBufferVS, m_settings.shaders.visBufferOpaquePS
            );
            m_visBufferOpaqueLoadPipelines[fill] = cache.registerGraphicsPipeline(
                visBufferLoad, m_settings.shaders.visBufferVS, m_settings.shaders.visBufferOpaquePS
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
        if (gp::rhi::getRHIGlobals().supportsMeshShadersTier0 && m_settings.shaders.visBufferMS.isValid() &&
            m_settings.shaders.visBufferMeshOpaquePS.isValid())
        {
            m_meshVisBufferOpaquePipelines[fill] = cache.registerMeshGraphicsPipeline(
                visBuffer, m_settings.shaders.visBufferMS, m_settings.shaders.visBufferMeshOpaquePS
            );
            m_meshVisBufferOpaqueLoadPipelines[fill] = cache.registerMeshGraphicsPipeline(
                visBufferLoad, m_settings.shaders.visBufferMS, m_settings.shaders.visBufferMeshOpaquePS
            );
        }
    }

    m_sceneScatterUploadPipeline = cache.registerComputePipeline(m_settings.shaders.sceneScatterUploadCS);
    if (m_settings.shaders.gpuTlsfCopyCS.isValid())
    {
        m_gpuTlsfCopyPipeline = cache.registerComputePipeline(m_settings.shaders.gpuTlsfCopyCS);
    }
    if (m_settings.shaders.clusterStreamOutCS.isValid())
    {
        m_clusterStreamOutPipeline = cache.registerComputePipeline(m_settings.shaders.clusterStreamOutCS);
    }
    if (m_settings.shaders.skinVerticesCS.isValid())
    {
        m_skinVerticesPipeline = cache.registerComputePipeline(m_settings.shaders.skinVerticesCS);
    }
    if (m_settings.shaders.spatialHashCullCS.isValid())
    {
        m_spatialHashCullPipeline = cache.registerComputePipeline(m_settings.shaders.spatialHashCullCS);
    }
    m_instanceCullPipeline = cache.registerComputePipeline(m_settings.shaders.instanceCullCS);
    if (m_settings.shaders.clusterCullCS.isValid())
    {
        m_clusterCullPipeline = cache.registerComputePipeline(m_settings.shaders.clusterCullCS);
    }
    if (m_settings.shaders.clusterDagSeedCS.isValid())
    {
        m_clusterDagSeedPipeline = cache.registerComputePipeline(m_settings.shaders.clusterDagSeedCS);
    }
    if (m_settings.shaders.clusterDagSeedCullCS.isValid())
    {
        m_clusterDagSeedCullPipeline = cache.registerComputePipeline(m_settings.shaders.clusterDagSeedCullCS);
    }
    m_buildHzbPipeline = cache.registerComputePipeline(m_settings.shaders.buildHzbCS);
    for (gp::USize i = 0u; i < m_atmospherePipelines.size(); ++i)
    {
        m_atmospherePipelines[i] = cache.registerComputePipeline(m_settings.shaders.*kAtmosphereShaders[i]);
    }
    m_buildEnergyLutPipeline = cache.registerComputePipeline(m_settings.shaders.buildEnergyLutCS);
    m_lightGridCountPipeline = cache.registerComputePipeline(m_settings.shaders.lightGridCountCS);
    m_lightGridPrefixSumPipeline = cache.registerComputePipeline(m_settings.shaders.lightGridPrefixSumCS);
    m_lightGridScatterPipeline = cache.registerComputePipeline(m_settings.shaders.lightGridScatterCS);
    m_bentNormalAoPipeline = cache.registerComputePipeline(m_settings.shaders.bentNormalAoCS);
    if (m_settings.shaders.globalSdfComposeCS.isValid())
    {
        m_globalSdfComposePipeline = cache.registerComputePipeline(m_settings.shaders.globalSdfComposeCS);
    }
    if (m_settings.shaders.surfaceCacheCaptureCS.isValid())
    {
        m_surfaceCacheCapturePipeline = cache.registerComputePipeline(m_settings.shaders.surfaceCacheCaptureCS);
    }
    m_surfaceCacheCardInitializer = geometry;
    m_surfaceCacheCardInitializer.rasterizerState = m_rasterizerStates[0].get();
    m_surfaceCacheCardInitializer.depthStencilState = m_depthWriteState.get();
    m_surfaceCacheCardInitializer.depthTargetLoadAction = RenderTargetLoadAction::Clear;
    m_surfaceCacheCardInitializer.depthTargetStoreAction = RenderTargetStoreAction::NoAction;
    m_surfaceCacheCardInitializer.depthStencilAccess = gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;
    m_surfaceCacheCardInitializer.renderTargetsEnabled = kSurfaceCacheCardTargetCount;
    for (gp::UInt32 target = 0u; target < kSurfaceCacheCardTargetCount; ++target)
    {
        m_surfaceCacheCardInitializer.renderTargetFormats[target] = kSurfaceCacheCardFormats[target];
    }
    if (m_settings.shaders.surfaceCacheCardVS.isValid() && m_settings.shaders.surfaceCacheCardPS.isValid())
    {
        m_surfaceCacheCardPipeline = cache.registerGraphicsPipeline(
            m_surfaceCacheCardInitializer, m_settings.shaders.surfaceCacheCardVS, m_settings.shaders.surfaceCacheCardPS
        );
        static_cast<void>(cache.resolveGraphicsPipeline(m_surfaceCacheCardPipeline));
    }
    if (m_settings.shaders.surfaceCacheDirectLightingCS.isValid())
    {
        m_surfaceCacheDirectLightingPipeline =
            cache.registerComputePipeline(m_settings.shaders.surfaceCacheDirectLightingCS);
    }
    if (m_settings.shaders.surfaceCacheRadiosityCS.isValid())
    {
        m_surfaceCacheRadiosityPipeline = cache.registerComputePipeline(m_settings.shaders.surfaceCacheRadiosityCS);
    }
    if (m_settings.shaders.surfaceCacheCombineCS.isValid())
    {
        m_surfaceCacheCombinePipeline = cache.registerComputePipeline(m_settings.shaders.surfaceCacheCombineCS);
    }
    if (m_settings.shaders.stochasticTileClassifyCS.isValid())
    {
        m_stochasticTileClassifyPipeline = cache.registerComputePipeline(m_settings.shaders.stochasticTileClassifyCS);
    }
    if (m_settings.shaders.screenProbePlaceCS.isValid())
    {
        m_screenProbePlacePipeline = cache.registerComputePipeline(m_settings.shaders.screenProbePlaceCS);
    }
    if (m_settings.shaders.screenProbeTraceCS.isValid())
    {
        m_screenProbeTracePipeline = cache.registerComputePipeline(m_settings.shaders.screenProbeTraceCS);
    }
    if (m_settings.shaders.screenProbeTraceHwrtCS.isValid())
    {
        m_screenProbeTraceHwrtPipeline = cache.registerComputePipeline(m_settings.shaders.screenProbeTraceHwrtCS);
    }
    if (m_settings.shaders.screenProbeFilterCS.isValid())
    {
        m_screenProbeFilterPipeline = cache.registerComputePipeline(m_settings.shaders.screenProbeFilterCS);
    }
    if (m_settings.shaders.screenProbeInterpolateCS.isValid())
    {
        m_screenProbeInterpolatePipeline = cache.registerComputePipeline(m_settings.shaders.screenProbeInterpolateCS);
    }
    if (m_settings.shaders.radianceCacheTraceCS.isValid())
    {
        m_radianceCacheTracePipeline = cache.registerComputePipeline(m_settings.shaders.radianceCacheTraceCS);
    }
    if (m_settings.shaders.giReflectionTraceCS.isValid())
    {
        m_giReflectionTracePipeline = cache.registerComputePipeline(m_settings.shaders.giReflectionTraceCS);
    }
    if (m_settings.shaders.giReflectionTraceHwrtCS.isValid())
    {
        m_giReflectionTraceHwrtPipeline = cache.registerComputePipeline(m_settings.shaders.giReflectionTraceHwrtCS);
    }
    if (m_settings.shaders.giReflectionDenoiseCS.isValid())
    {
        m_giReflectionDenoisePipeline = cache.registerComputePipeline(m_settings.shaders.giReflectionDenoiseCS);
    }
    if (m_settings.shaders.translucencyVolumeInjectCS.isValid())
    {
        m_translucencyVolumeInjectPipeline =
            cache.registerComputePipeline(m_settings.shaders.translucencyVolumeInjectCS);
    }
    if (m_settings.shaders.stochasticLightsSampleCS.isValid())
    {
        m_stochasticLightsSamplePipeline = cache.registerComputePipeline(m_settings.shaders.stochasticLightsSampleCS);
    }
    if (m_settings.shaders.stochasticLightsTraceCS.isValid())
    {
        m_stochasticLightsTracePipeline = cache.registerComputePipeline(m_settings.shaders.stochasticLightsTraceCS);
    }
    if (m_settings.shaders.stochasticLightsTraceHwrtCS.isValid())
    {
        m_stochasticLightsTraceHwrtPipeline =
            cache.registerComputePipeline(m_settings.shaders.stochasticLightsTraceHwrtCS);
    }
    if (m_settings.shaders.stochasticLightsDenoiseCS.isValid())
    {
        m_stochasticLightsDenoisePipeline = cache.registerComputePipeline(m_settings.shaders.stochasticLightsDenoiseCS);
    }
    if (m_settings.shaders.dynamicGiCompositeCS.isValid())
    {
        m_dynamicGiCompositePipeline = cache.registerComputePipeline(m_settings.shaders.dynamicGiCompositeCS);
    }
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
    if (m_settings.shaders.shadingBinCountCS.isValid())
    {
        m_shadingBinCountPipeline = cache.registerComputePipeline(m_settings.shaders.shadingBinCountCS);
    }
    if (m_settings.shaders.shadingBinReserveCS.isValid())
    {
        m_shadingBinReservePipeline = cache.registerComputePipeline(m_settings.shaders.shadingBinReserveCS);
    }
    if (m_settings.shaders.shadingBinScatterCS.isValid())
    {
        m_shadingBinScatterPipeline = cache.registerComputePipeline(m_settings.shaders.shadingBinScatterCS);
    }
    if (m_settings.shaders.visBufferShadeBinCS.isValid())
    {
        gp::rhi::shader::ComputeShader* const shadeBinShader =
            m_host->getShaderRegistry().getShaderAs<gp::rhi::shader::ComputeShader>(
                m_settings.shaders.visBufferShadeBinCS
            );
        static_cast<void>(m_shadingBinPipelines.initialize(shadeBinShader));
    }
    if (m_settings.shaders.swRasterClearCS.isValid())
    {
        m_swRasterClearPipeline = cache.registerComputePipeline(m_settings.shaders.swRasterClearCS);
    }
    if (m_settings.shaders.swRasterCS.isValid())
    {
        gp::rhi::shader::SpecializationContainer opaqueSpec{};
        makeSwRasterDomain(RasterBinKind::FixedFunction).collectSpecializationConstants(opaqueSpec);
        m_swRasterPipeline = cache.registerComputePipeline(
            m_settings.shaders.swRasterCS, gp::rhi::shader::SpecializationView(opaqueSpec.data(), opaqueSpec.size())
        );

        gp::rhi::shader::SpecializationContainer maskedSpec{};
        makeSwRasterDomain(RasterBinKind::Masked).collectSpecializationConstants(maskedSpec);
        m_swRasterMaskedPipeline = cache.registerComputePipeline(
            m_settings.shaders.swRasterCS, gp::rhi::shader::SpecializationView(maskedSpec.data(), maskedSpec.size())
        );
    }
    if (m_settings.shaders.rasterBinPrepareCS.isValid())
    {
        m_rasterBinPreparePipeline = cache.registerComputePipeline(m_settings.shaders.rasterBinPrepareCS);
    }
    if (m_settings.shaders.rasterBinHwCS.isValid())
    {
        m_rasterBinHwPipeline = cache.registerComputePipeline(m_settings.shaders.rasterBinHwCS);
    }
    if (m_settings.shaders.rasterBinSwCS.isValid())
    {
        m_rasterBinSwPipeline = cache.registerComputePipeline(m_settings.shaders.rasterBinSwCS);
    }
    if (m_settings.shaders.visBufferDepthExportCS.isValid())
    {
        m_visBufferDepthExportPipeline = cache.registerComputePipeline(m_settings.shaders.visBufferDepthExportCS);
    }
    if (m_settings.shaders.vgInspectCS.isValid())
    {
        m_vgInspectPipeline = cache.registerComputePipeline(m_settings.shaders.vgInspectCS);
    }
    if (m_settings.shaders.vsmClearRequestedCS.isValid())
    {
        m_vsmClearRequestedPipeline = cache.registerComputePipeline(m_settings.shaders.vsmClearRequestedCS);
    }
    if (m_settings.shaders.vsmMarkPagesCS.isValid())
    {
        m_vsmMarkPagesPipeline = cache.registerComputePipeline(m_settings.shaders.vsmMarkPagesCS);
    }
    if (m_settings.shaders.vsmRasterHwVS.isValid() && m_settings.shaders.vsmRasterHwPS.isValid())
    {
        GraphicsPipelineStateInitializer vsmHwInit = geometry;
        vsmHwInit.rasterizerState = m_rasterizerStates[0].get();
        vsmHwInit.depthStencilState = m_depthDisabledState.get();
        vsmHwInit.depthTargetLoadAction = RenderTargetLoadAction::Clear;
        vsmHwInit.depthStencilAccess = gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;
        m_vsmRasterHwPipeline = cache.registerGraphicsPipeline(
            vsmHwInit, m_settings.shaders.vsmRasterHwVS, m_settings.shaders.vsmRasterHwPS
        );
    }
    if (m_settings.shaders.vsmRasterSwCS.isValid())
    {
        m_vsmRasterSwPipeline = cache.registerComputePipeline(m_settings.shaders.vsmRasterSwCS);
    }
    if (m_settings.shaders.vsmPageHzbCS.isValid())
    {
        m_vsmPageHzbPipeline = cache.registerComputePipeline(m_settings.shaders.vsmPageHzbCS);
    }
    if (m_settings.shaders.vsmCacheInvalidateCS.isValid())
    {
        m_vsmCacheInvalidatePipeline = cache.registerComputePipeline(m_settings.shaders.vsmCacheInvalidateCS);
    }
    if (m_settings.shaders.vsmPageCommitCS.isValid())
    {
        m_vsmPageCommitPipeline = cache.registerComputePipeline(m_settings.shaders.vsmPageCommitCS);
    }
    if (m_settings.shaders.vsmProjectCS.isValid())
    {
        m_vsmProjectPipeline = cache.registerComputePipeline(m_settings.shaders.vsmProjectCS);
    }
    if (m_settings.shaders.vsmProjectHwrtCS.isValid())
    {
        m_vsmProjectHwrtPipeline = cache.registerComputePipeline(m_settings.shaders.vsmProjectHwrtCS);
    }
    if (m_settings.shaders.pathTraceLiveCS.isValid())
    {
        m_pathTraceLivePipeline = cache.registerComputePipeline(m_settings.shaders.pathTraceLiveCS);
    }
    if (m_settings.shaders.hasShaderPrint())
    {
        m_shaderPrintLinesPipeline = cache.registerComputePipeline(m_settings.shaders.shaderPrintLinesCS);
        m_shaderPrintGlyphsPipeline = cache.registerComputePipeline(m_settings.shaders.shaderPrintGlyphsCS);
    }
    m_taaPipeline = cache.registerComputePipeline(m_settings.shaders.taaCS);
    m_histogramPipeline = cache.registerComputePipeline(m_settings.shaders.histogramCS);
    m_autoExposurePipeline = cache.registerComputePipeline(m_settings.shaders.autoExposureCS);
    m_bloomDownsamplePipeline = cache.registerComputePipeline(m_settings.shaders.bloomDownsampleCS);
    m_bloomUpsamplePipeline = cache.registerComputePipeline(m_settings.shaders.bloomUpsampleCS);
    m_localExposureBuildPipeline = cache.registerComputePipeline(m_settings.shaders.localExposureBuildCS);
    m_localExposureBlurPipeline = cache.registerComputePipeline(m_settings.shaders.localExposureBlurCS);
    m_combineLutsPipeline = cache.registerComputePipeline(m_settings.shaders.combineLutsCS);
    m_fftBloomKernelPipeline = cache.registerComputePipeline(m_settings.shaders.fftBloomKernelCS);
    m_fftBloomSpectrumPipeline = cache.registerComputePipeline(m_settings.shaders.fftBloomSpectrumCS);
    m_fftBloomResolvePipeline = cache.registerComputePipeline(m_settings.shaders.fftBloomResolveCS);

    // Pre-warm pipelines on the render thread (OS stack) so first-frame driver compilation never runs on a 64 KiB
    // parallel-recording worker fiber.
    static_cast<void>(cache.resolveGraphicsPipeline(m_shadowPipeline));
    static_cast<void>(cache.resolveGraphicsPipeline(m_clusterShadowPipeline));
    static_cast<void>(cache.resolveGraphicsPipeline(m_vsmRasterHwPipeline));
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
        static_cast<void>(cache.resolveGraphicsPipeline(m_visBufferOpaquePipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_visBufferOpaqueLoadPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_meshVisBufferPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_meshVisBufferLoadPipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_meshVisBufferOpaquePipelines[fill]));
        static_cast<void>(cache.resolveGraphicsPipeline(m_meshVisBufferOpaqueLoadPipelines[fill]));
    }
    for (const PipelineHandle atmospherePipe: m_atmospherePipelines)
    {
        static_cast<void>(cache.resolveComputePipeline(atmospherePipe));
    }
    for (const PipelineHandle computePipe: { m_sceneScatterUploadPipeline,
                                             m_gpuTlsfCopyPipeline,
                                             m_clusterStreamOutPipeline,
                                             m_spatialHashCullPipeline,
                                             m_instanceCullPipeline,
                                             m_clusterCullPipeline,
                                             m_clusterDagSeedPipeline,
                                             m_clusterDagSeedCullPipeline,
                                             m_buildHzbPipeline,
                                             m_lightGridCountPipeline,
                                             m_lightGridPrefixSumPipeline,
                                             m_lightGridScatterPipeline,
                                             m_bentNormalAoPipeline,
                                             m_globalSdfComposePipeline,
                                             m_surfaceCacheCapturePipeline,
                                             m_surfaceCacheDirectLightingPipeline,
                                             m_surfaceCacheRadiosityPipeline,
                                             m_surfaceCacheCombinePipeline,
                                             m_stochasticTileClassifyPipeline,
                                             m_screenProbePlacePipeline,
                                             m_screenProbeTracePipeline,
                                             m_screenProbeTraceHwrtPipeline,
                                             m_screenProbeFilterPipeline,
                                             m_screenProbeInterpolatePipeline,
                                             m_radianceCacheTracePipeline,
                                             m_giReflectionTracePipeline,
                                             m_giReflectionTraceHwrtPipeline,
                                             m_giReflectionDenoisePipeline,
                                             m_translucencyVolumeInjectPipeline,
                                             m_stochasticLightsSamplePipeline,
                                             m_stochasticLightsTracePipeline,
                                             m_stochasticLightsTraceHwrtPipeline,
                                             m_stochasticLightsDenoisePipeline,
                                             m_dynamicGiCompositePipeline,
                                             m_lightingPipeline,
                                             m_visTileClearPipeline,
                                             m_visTileClassifyPipeline,
                                             m_visBufferShadePipeline,
                                             m_shadingBinCountPipeline,
                                             m_shadingBinReservePipeline,
                                             m_shadingBinScatterPipeline,
                                             m_swRasterClearPipeline,
                                             m_swRasterPipeline,
                                             m_swRasterMaskedPipeline,
                                             m_rasterBinPreparePipeline,
                                             m_rasterBinHwPipeline,
                                             m_rasterBinSwPipeline,
                                             m_visBufferDepthExportPipeline,
                                             m_vgInspectPipeline,
                                             m_vsmClearRequestedPipeline,
                                             m_vsmMarkPagesPipeline,
                                             m_vsmRasterSwPipeline,
                                             m_vsmPageHzbPipeline,
                                             m_vsmCacheInvalidatePipeline,
                                             m_vsmPageCommitPipeline,
                                             m_vsmProjectPipeline,
                                             m_vsmProjectHwrtPipeline,
                                             m_pathTraceLivePipeline,
                                             m_shaderPrintLinesPipeline,
                                             m_shaderPrintGlyphsPipeline,
                                             m_taaPipeline,
                                             m_histogramPipeline,
                                             m_autoExposurePipeline,
                                             m_bloomDownsamplePipeline,
                                             m_bloomUpsamplePipeline,
                                             m_localExposureBuildPipeline,
                                             m_localExposureBlurPipeline,
                                             m_combineLutsPipeline,
                                             m_fftBloomKernelPipeline,
                                             m_fftBloomSpectrumPipeline,
                                             m_fftBloomResolvePipeline })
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

gp::rdg::PipelineHandle DeferredRenderer::getCompiledRasterPipeline(
    const gp::UInt32 shaderId,
    const gp::rdg::ShaderAssetHandle vertexStage,
    const gp::rdg::ShaderAssetHandle pixelStage,
    const gp::UInt32 fill,
    const bool isMesh
) noexcept
{
    for (const CompiledRasterPipeline& entry: m_compiledRasterPipelines)
    {
        if (entry.shaderId == shaderId && entry.fill == fill && entry.isMesh == isMesh)
        {
            return entry.pipeline;
        }
    }
    if (m_host == nullptr || !vertexStage.isValid() || !pixelStage.isValid() || fill > 1u)
    {
        return gp::rdg::PipelineHandle{};
    }
    RuntimePSOCache& cache = m_host->getPSOCache();
    CompiledRasterPipeline entry{};
    entry.shaderId = shaderId;
    entry.fill = fill;
    entry.isMesh = isMesh;
    entry.pipeline =
        isMesh ? cache.registerMeshGraphicsPipeline(m_visBufferLoadInitializers[fill], vertexStage, pixelStage)
               : cache.registerGraphicsPipeline(m_visBufferLoadInitializers[fill], vertexStage, pixelStage);
    m_compiledRasterPipelines.pushBack(entry);
    return entry.pipeline;
}

DeferredRenderer::MaterialSwitchPipeline DeferredRenderer::resolveMaterialSwitchPipeline(
    const GpuResourceManager& resources, const bool isPathTrace
) noexcept
{
    const MaterialSwitchPipeline uber =
        isPathTrace ? MaterialSwitchPipeline{ m_builtShaders.pathTraceLiveCS, m_pathTraceLivePipeline }
                    : MaterialSwitchPipeline{ m_builtShaders.surfaceCacheCardPS, m_surfaceCacheCardPipeline };
    const MaterialSwitchStages& stages = resources.getMaterialShaders().getSwitchStages();
    const ShaderAssetHandle shader = isPathTrace ? stages.pathTraceCS : stages.cardCapturePS;
    if (!isCompiledMaterialEnabled() || !shader.isValid() || !uber.pipeline.isValid())
    {
        return uber;
    }

    MaterialSwitchPipeline& entry = isPathTrace ? m_pathTraceSwitch : m_surfaceCacheCardSwitch;
    if (entry.shader != shader)
    {
        RuntimePSOCache& cache = m_host->getPSOCache();
        static_cast<void>(cache.unregisterPipeline(entry.pipeline));
        entry.shader = shader;
        // Resolved here, on the render thread's stack, like every warmed pipeline.
        if (isPathTrace)
        {
            entry.pipeline = cache.registerComputePipeline(shader);
            static_cast<void>(cache.resolveComputePipeline(entry.pipeline));
        }
        else
        {
            entry.pipeline = cache.registerGraphicsPipeline(
                m_surfaceCacheCardInitializer, m_builtShaders.surfaceCacheCardVS, shader
            );
            static_cast<void>(cache.resolveGraphicsPipeline(entry.pipeline));
        }
    }
    return entry.pipeline.isValid() ? entry : uber;
}

void DeferredRenderer::releasePipelines() noexcept
{
    if (m_host != nullptr)
    {
        RuntimePSOCache& cache = m_host->getPSOCache();
        for (const CompiledRasterPipeline& entry: m_compiledRasterPipelines)
        {
            static_cast<void>(cache.unregisterPipeline(entry.pipeline));
        }
        static_cast<void>(cache.unregisterPipeline(m_shadowPipeline));
        static_cast<void>(cache.unregisterPipeline(m_clusterShadowPipeline));
        static_cast<void>(cache.unregisterPipeline(m_vsmRasterHwPipeline));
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
            static_cast<void>(cache.unregisterPipeline(m_visBufferOpaquePipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_visBufferOpaqueLoadPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_meshVisBufferPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_meshVisBufferLoadPipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_meshVisBufferOpaquePipelines[fill]));
            static_cast<void>(cache.unregisterPipeline(m_meshVisBufferOpaqueLoadPipelines[fill]));
        }
        static_cast<void>(cache.unregisterPipeline(m_sceneScatterUploadPipeline));
        static_cast<void>(cache.unregisterPipeline(m_gpuTlsfCopyPipeline));
        static_cast<void>(cache.unregisterPipeline(m_clusterStreamOutPipeline));
        static_cast<void>(cache.unregisterPipeline(m_skinVerticesPipeline));
        static_cast<void>(cache.unregisterPipeline(m_spatialHashCullPipeline));
        static_cast<void>(cache.unregisterPipeline(m_instanceCullPipeline));
        static_cast<void>(cache.unregisterPipeline(m_clusterCullPipeline));
        static_cast<void>(cache.unregisterPipeline(m_clusterDagSeedPipeline));
        static_cast<void>(cache.unregisterPipeline(m_clusterDagSeedCullPipeline));
        for (const PipelineHandle pipe: m_clusterDagTraversePipelines)
        {
            if (pipe.isValid())
            {
                static_cast<void>(cache.unregisterPipeline(pipe));
            }
        }
        for (const PipelineHandle pipe: m_clusterDagRetestClustersPipelines)
        {
            if (pipe.isValid())
            {
                static_cast<void>(cache.unregisterPipeline(pipe));
            }
        }
        static_cast<void>(cache.unregisterPipeline(m_buildHzbPipeline));
        for (const PipelineHandle pipe: m_atmospherePipelines)
        {
            static_cast<void>(cache.unregisterPipeline(pipe));
        }
        static_cast<void>(cache.unregisterPipeline(m_buildEnergyLutPipeline));
        static_cast<void>(cache.unregisterPipeline(m_lightGridCountPipeline));
        static_cast<void>(cache.unregisterPipeline(m_lightGridPrefixSumPipeline));
        static_cast<void>(cache.unregisterPipeline(m_lightGridScatterPipeline));
        static_cast<void>(cache.unregisterPipeline(m_bentNormalAoPipeline));
        static_cast<void>(cache.unregisterPipeline(m_globalSdfComposePipeline));
        static_cast<void>(cache.unregisterPipeline(m_surfaceCacheCapturePipeline));
        static_cast<void>(cache.unregisterPipeline(m_surfaceCacheCardPipeline));
        static_cast<void>(cache.unregisterPipeline(m_surfaceCacheCardSwitch.pipeline));
        static_cast<void>(cache.unregisterPipeline(m_pathTraceSwitch.pipeline));
        static_cast<void>(cache.unregisterPipeline(m_surfaceCacheDirectLightingPipeline));
        static_cast<void>(cache.unregisterPipeline(m_surfaceCacheRadiosityPipeline));
        static_cast<void>(cache.unregisterPipeline(m_surfaceCacheCombinePipeline));
        static_cast<void>(cache.unregisterPipeline(m_stochasticTileClassifyPipeline));
        static_cast<void>(cache.unregisterPipeline(m_screenProbePlacePipeline));
        static_cast<void>(cache.unregisterPipeline(m_screenProbeTracePipeline));
        static_cast<void>(cache.unregisterPipeline(m_screenProbeTraceHwrtPipeline));
        static_cast<void>(cache.unregisterPipeline(m_screenProbeFilterPipeline));
        static_cast<void>(cache.unregisterPipeline(m_screenProbeInterpolatePipeline));
        static_cast<void>(cache.unregisterPipeline(m_radianceCacheTracePipeline));
        static_cast<void>(cache.unregisterPipeline(m_giReflectionTracePipeline));
        static_cast<void>(cache.unregisterPipeline(m_giReflectionTraceHwrtPipeline));
        static_cast<void>(cache.unregisterPipeline(m_giReflectionDenoisePipeline));
        static_cast<void>(cache.unregisterPipeline(m_translucencyVolumeInjectPipeline));
        static_cast<void>(cache.unregisterPipeline(m_stochasticLightsSamplePipeline));
        static_cast<void>(cache.unregisterPipeline(m_stochasticLightsTracePipeline));
        static_cast<void>(cache.unregisterPipeline(m_stochasticLightsTraceHwrtPipeline));
        static_cast<void>(cache.unregisterPipeline(m_stochasticLightsDenoisePipeline));
        static_cast<void>(cache.unregisterPipeline(m_dynamicGiCompositePipeline));
        static_cast<void>(cache.unregisterPipeline(m_lightingPipeline));
        static_cast<void>(cache.unregisterPipeline(m_visTileClearPipeline));
        static_cast<void>(cache.unregisterPipeline(m_visTileClassifyPipeline));
        static_cast<void>(cache.unregisterPipeline(m_visBufferShadePipeline));
        static_cast<void>(cache.unregisterPipeline(m_shadingBinCountPipeline));
        static_cast<void>(cache.unregisterPipeline(m_shadingBinReservePipeline));
        static_cast<void>(cache.unregisterPipeline(m_shadingBinScatterPipeline));
        static_cast<void>(cache.unregisterPipeline(m_swRasterClearPipeline));
        static_cast<void>(cache.unregisterPipeline(m_swRasterPipeline));
        static_cast<void>(cache.unregisterPipeline(m_swRasterMaskedPipeline));
        static_cast<void>(cache.unregisterPipeline(m_rasterBinPreparePipeline));
        static_cast<void>(cache.unregisterPipeline(m_rasterBinHwPipeline));
        static_cast<void>(cache.unregisterPipeline(m_rasterBinSwPipeline));
        static_cast<void>(cache.unregisterPipeline(m_visBufferDepthExportPipeline));
        static_cast<void>(cache.unregisterPipeline(m_vgInspectPipeline));
        static_cast<void>(cache.unregisterPipeline(m_vsmClearRequestedPipeline));
        static_cast<void>(cache.unregisterPipeline(m_vsmMarkPagesPipeline));
        static_cast<void>(cache.unregisterPipeline(m_vsmRasterSwPipeline));
        static_cast<void>(cache.unregisterPipeline(m_vsmPageHzbPipeline));
        static_cast<void>(cache.unregisterPipeline(m_vsmCacheInvalidatePipeline));
        static_cast<void>(cache.unregisterPipeline(m_vsmPageCommitPipeline));
        static_cast<void>(cache.unregisterPipeline(m_vsmProjectPipeline));
        static_cast<void>(cache.unregisterPipeline(m_vsmProjectHwrtPipeline));
        static_cast<void>(cache.unregisterPipeline(m_pathTraceLivePipeline));
        static_cast<void>(cache.unregisterPipeline(m_shaderPrintLinesPipeline));
        static_cast<void>(cache.unregisterPipeline(m_shaderPrintGlyphsPipeline));
        static_cast<void>(cache.unregisterPipeline(m_taaPipeline));
        static_cast<void>(cache.unregisterPipeline(m_histogramPipeline));
        static_cast<void>(cache.unregisterPipeline(m_autoExposurePipeline));
        static_cast<void>(cache.unregisterPipeline(m_bloomDownsamplePipeline));
        static_cast<void>(cache.unregisterPipeline(m_bloomUpsamplePipeline));
        static_cast<void>(cache.unregisterPipeline(m_localExposureBuildPipeline));
        static_cast<void>(cache.unregisterPipeline(m_localExposureBlurPipeline));
        static_cast<void>(cache.unregisterPipeline(m_combineLutsPipeline));
        static_cast<void>(cache.unregisterPipeline(m_fftBloomKernelPipeline));
        static_cast<void>(cache.unregisterPipeline(m_fftBloomSpectrumPipeline));
        static_cast<void>(cache.unregisterPipeline(m_fftBloomResolvePipeline));
        for (gp::UInt32 i = 0u; i < m_outputPipelineCount; ++i)
        {
            static_cast<void>(cache.unregisterPipeline(m_outputPipelines[i].pipeline));
        }
    }

    m_shadowPipeline = PipelineHandle{};
    m_clusterShadowPipeline = PipelineHandle{};
    m_vsmRasterHwPipeline = PipelineHandle{};
    m_compiledRasterPipelines.clear();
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
        m_visBufferOpaquePipelines[fill] = PipelineHandle{};
        m_visBufferOpaqueLoadPipelines[fill] = PipelineHandle{};
        m_meshVisBufferPipelines[fill] = PipelineHandle{};
        m_meshVisBufferLoadPipelines[fill] = PipelineHandle{};
        m_meshVisBufferOpaquePipelines[fill] = PipelineHandle{};
        m_meshVisBufferOpaqueLoadPipelines[fill] = PipelineHandle{};
        m_rasterizerStates[fill].reset();
    }
    m_shadowRasterizerState.reset();
    m_sceneScatterUploadPipeline = PipelineHandle{};
    m_gpuTlsfCopyPipeline = PipelineHandle{};
    m_clusterStreamOutPipeline = PipelineHandle{};
    m_skinVerticesPipeline = PipelineHandle{};
    m_spatialHashCullPipeline = PipelineHandle{};
    m_instanceCullPipeline = PipelineHandle{};
    m_clusterCullPipeline = PipelineHandle{};
    m_clusterDagSeedPipeline = PipelineHandle{};
    m_clusterDagSeedCullPipeline = PipelineHandle{};
    for (PipelineHandle& pipe: m_clusterDagTraversePipelines)
    {
        pipe = PipelineHandle{};
    }
    for (PipelineHandle& pipe: m_clusterDagRetestClustersPipelines)
    {
        pipe = PipelineHandle{};
    }
    m_buildHzbPipeline = PipelineHandle{};
    for (PipelineHandle& pipe: m_atmospherePipelines)
    {
        pipe = PipelineHandle{};
    }
    m_buildEnergyLutPipeline = PipelineHandle{};
    m_lightGridCountPipeline = PipelineHandle{};
    m_lightGridPrefixSumPipeline = PipelineHandle{};
    m_lightGridScatterPipeline = PipelineHandle{};
    m_bentNormalAoPipeline = PipelineHandle{};
    m_globalSdfComposePipeline = PipelineHandle{};
    m_surfaceCacheCapturePipeline = PipelineHandle{};
    m_surfaceCacheCardPipeline = PipelineHandle{};
    m_surfaceCacheCardSwitch = MaterialSwitchPipeline{};
    m_pathTraceSwitch = MaterialSwitchPipeline{};
    m_surfaceCacheDirectLightingPipeline = PipelineHandle{};
    m_surfaceCacheRadiosityPipeline = PipelineHandle{};
    m_surfaceCacheCombinePipeline = PipelineHandle{};
    m_stochasticTileClassifyPipeline = PipelineHandle{};
    m_screenProbePlacePipeline = PipelineHandle{};
    m_screenProbeTracePipeline = PipelineHandle{};
    m_screenProbeTraceHwrtPipeline = PipelineHandle{};
    m_screenProbeFilterPipeline = PipelineHandle{};
    m_screenProbeInterpolatePipeline = PipelineHandle{};
    m_radianceCacheTracePipeline = PipelineHandle{};
    m_giReflectionTracePipeline = PipelineHandle{};
    m_giReflectionTraceHwrtPipeline = PipelineHandle{};
    m_giReflectionDenoisePipeline = PipelineHandle{};
    m_translucencyVolumeInjectPipeline = PipelineHandle{};
    m_stochasticLightsSamplePipeline = PipelineHandle{};
    m_stochasticLightsTracePipeline = PipelineHandle{};
    m_stochasticLightsTraceHwrtPipeline = PipelineHandle{};
    m_stochasticLightsDenoisePipeline = PipelineHandle{};
    m_dynamicGiCompositePipeline = PipelineHandle{};
    m_lightingPipeline = PipelineHandle{};
    m_visTileClearPipeline = PipelineHandle{};
    m_visTileClassifyPipeline = PipelineHandle{};
    m_visBufferShadePipeline = PipelineHandle{};
    m_shadingBinCountPipeline = PipelineHandle{};
    m_shadingBinReservePipeline = PipelineHandle{};
    m_shadingBinScatterPipeline = PipelineHandle{};
    m_shadingBinPipelines.shutdown();
    m_swRasterClearPipeline = PipelineHandle{};
    m_swRasterPipeline = PipelineHandle{};
    m_swRasterMaskedPipeline = PipelineHandle{};
    m_rasterBinPreparePipeline = PipelineHandle{};
    m_rasterBinHwPipeline = PipelineHandle{};
    m_rasterBinSwPipeline = PipelineHandle{};
    m_visBufferDepthExportPipeline = PipelineHandle{};
    m_vgInspectPipeline = PipelineHandle{};
    m_vsmClearRequestedPipeline = PipelineHandle{};
    m_vsmMarkPagesPipeline = PipelineHandle{};
    m_vsmRasterSwPipeline = PipelineHandle{};
    m_vsmPageHzbPipeline = PipelineHandle{};
    m_vsmCacheInvalidatePipeline = PipelineHandle{};
    m_vsmPageCommitPipeline = PipelineHandle{};
    m_vsmProjectPipeline = PipelineHandle{};
    m_vsmProjectHwrtPipeline = PipelineHandle{};
    m_pathTraceLivePipeline = PipelineHandle{};
    m_shaderPrintLinesPipeline = PipelineHandle{};
    m_shaderPrintGlyphsPipeline = PipelineHandle{};
    m_taaPipeline = PipelineHandle{};
    m_histogramPipeline = PipelineHandle{};
    m_autoExposurePipeline = PipelineHandle{};
    m_bloomDownsamplePipeline = PipelineHandle{};
    m_bloomUpsamplePipeline = PipelineHandle{};
    m_localExposureBuildPipeline = PipelineHandle{};
    m_localExposureBlurPipeline = PipelineHandle{};
    m_combineLutsPipeline = PipelineHandle{};
    m_fftBloomKernelPipeline = PipelineHandle{};
    m_fftBloomSpectrumPipeline = PipelineHandle{};
    m_fftBloomResolvePipeline = PipelineHandle{};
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
    m_sceneExtensions.release();
    m_skinning.release();
    if (m_lightTree)
    {
        m_lightTree->releaseGpuBuffers();
        m_lightTree.reset();
    }
    m_ptLastLightsHash = 0u;
    m_dagStatsReadback.release();
    m_vgInspectReadback.release();
    m_clusterDagStats = ClusterDagLiveStats{};
    m_gpuMessaging.release();
    if (m_vsmPagePool)
    {
        m_vsmPagePool->releaseGpuResources();
        m_vsmPagePool.reset();
    }
    for (VsmClipmapLevelState& state: m_vsmClipmapStates)
    {
        state = VsmClipmapLevelState{};
    }
    m_vsmMarkStatsReadback.release();
    m_lastVsmMarkFeedback = VsmMarkFeedback{};
    m_vsmPoolStats = VsmPoolStats{};
    m_stochasticFrontEndHistory.release();
    m_meshSdfAtlas.release();
    m_globalSdfClipmap.release();
    m_surfaceCacheAtlas.release();
    m_screenProbeHistory.release();
    m_radianceCache.release();
    m_energyLut.release();
    m_atmosphere.release();
    m_distantSkyReadback.release();
    m_distantSkyLight = DistantSkyLight{};
    m_exposureReadback.release();
    m_colorLut.release();
    m_fftBloomKernel.release();
    m_exposureData = ExposureData{};
    m_preExposure = 1.0f;
    m_prevPreExposure = 1.0f;
    m_giReflectionsHistory.release();
    m_stochasticManyLightsHistory.release();
    if (m_host != nullptr)
    {
        if (m_giPrevSceneColor.isValid())
        {
            m_host->getResourcePool().releaseExtractedTexture(m_giPrevSceneColor);
        }
        if (m_pendingGiPrevSceneColor.isValid())
        {
            m_host->getResourcePool().releaseExtractedTexture(m_pendingGiPrevSceneColor);
        }
        if (m_giPrevSceneDepth.isValid())
        {
            m_host->getResourcePool().releaseExtractedTexture(m_giPrevSceneDepth);
        }
        if (m_pendingGiPrevSceneDepth.isValid())
        {
            m_host->getResourcePool().releaseExtractedTexture(m_pendingGiPrevSceneDepth);
        }
    }
    m_giPrevSceneColor = {};
    m_pendingGiPrevSceneColor = {};
    m_giPrevSceneDepth = {};
    m_pendingGiPrevSceneDepth = {};
    m_giPrevSceneColorWidth = 0u;
    m_giPrevSceneColorHeight = 0u;
}

void DeferredRenderer::addFrameSetup(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    GP_RDG_EVENT_SCOPE(builder, "FrameSetup");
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
        gp::ConstVectorView<GpuLight> lights = inputs->scene->getLights();
        if (settings.enableAtmosphere && g_cvarAtmosphereEnable.getValueOnRenderThread())
        {
            viewData.sky.atmosphere = resolveAtmosphere(
                settings.atmosphereMedium, lights, inputs->view.cameraPosition[1], renderer.m_atmosphereLights
            );
            lights =
                gp::ConstVectorView<GpuLight>(renderer.m_atmosphereLights.data(), renderer.m_atmosphereLights.size());
        }
        resolveShadedView(*inputs, lights, *renderer.m_gpuScene, *view);
        if (viewData.sky.atmosphere.isEnabled == 0u)
        {
            gp::memory::copyMemory(viewData.sky.proceduralSun, view->sunDirection, sizeof(view->sunDirection));
            viewData.sky.proceduralSun[3] =
                gp::math::max(view->sunIrradiance[0], view->sunIrradiance[1], view->sunIrradiance[2]);
        }
        if (settings.freezeCulling)
        {
            if (!renderer.m_hasFrozenCullCamera)
            {
                renderer.m_frozenCullViewProj = view->viewProjection;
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
        const bool isCullingFrozen = renderer.m_hasFrozenCullCamera;
        viewData.cullViewProj = isCullingFrozen ? renderer.m_frozenCullViewProj : view->viewProjection;
        gp::memory::copyMemory(
            viewData.cullCameraPosition,
            isCullingFrozen ? renderer.m_frozenCullCameraPos : view->cameraPosition,
            sizeof(viewData.cullCameraPosition)
        );
        viewData.cullTanHalfFov = isCullingFrozen ? renderer.m_frozenTanHalfFov : view->tanHalfFov;

        // The picture does not depend on the age of this value: whoever reads scene color divides by the same factor.
        static_cast<void>(renderer.m_exposureReadback.tryRead(builder.getFrameIndex(), renderer.m_exposureData));
        renderer.m_prevPreExposure = renderer.m_preExposure;
        viewData.lastExposureScale = gp::math::clamp(renderer.m_exposureData.exposureScale, 1e-8f, 1e8f);
        renderer.m_preExposure =
            (settings.preExposureOverride > 0.0f) ? settings.preExposureOverride : viewData.lastExposureScale;
        viewData.preExposure = renderer.m_preExposure;
        viewData.prevPreExposure = renderer.m_prevPreExposure;

        // Messages of frames the GPU finished are delivered before this frame's ring is cleared.
        static_cast<void>(renderer.m_gpuMessaging.processCompletedFrames(builder.getFrameIndex()));
        viewData.gpuMessages = renderer.m_gpuMessaging.beginFrame(builder);
        if (settings.enableShaderPrint && settings.shaders.hasShaderPrint())
        {
            viewData.shaderPrint = createShaderPrintBuffer(builder);
        }
        // Built on the first shaded frame, then only imported: every shading pass reads it.
        viewData.energyLut = addEnergyLutPass(
            builder,
            renderer.m_energyLut,
            gp::rdg::RDGComputeShader{ viewData.resources.shaders,
                                       viewData.resources.pipelines,
                                       settings.shaders.buildEnergyLutCS,
                                       renderer.m_buildEnergyLutPipeline }
        );
    }
    viewData.view = view;
    const ShadedView* const shadedView = viewData.view;
    viewData.fill = (canShade && view->isWireframe) ? 1u : 0u;
    viewData.isVisualizing =
        canShade && view->visualization != BufferVisualization::Off && settings.shaders.bufferVisualizationPS.isValid();
    viewData.hasDebugInspectRequest =
        canShade && !view->debugInspectTexture.isNone() && settings.shaders.debugInspectPS.isValid();
    // Armed before any other stage declares a pass, so every writer of the inspected texture is counted.
    renderer.m_visualizeCapture.begin(
        builder,
        viewData.hasDebugInspectRequest ? view->debugInspectTexture : gp::Name{},
        viewData.hasDebugInspectRequest ? view->debugInspectVersion : 0u
    );
    viewData.useClusterMeshShaders =
        settings.useClusterMeshShaders && g_cvarClusterUseMeshShaders.getValueOnRenderThread() &&
        gp::rhi::getRHIGlobals().supportsMeshShadersTier0 && settings.shaders.clusterGeometryMS.isValid() &&
        settings.shaders.clusterVelocityMS.isValid();
    const bool visBufferDebugRequested = canShade && (view->visualization == BufferVisualization::ClusterID ||
                                                      view->visualization == BufferVisualization::TriangleID ||
                                                      view->visualization == BufferVisualization::RasterizerPath ||
                                                      view->visualization == BufferVisualization::LodLevel ||
                                                      view->visualization == BufferVisualization::Overdraw ||
                                                      view->visualization == BufferVisualization::ClusterGroup ||
                                                      view->visualization == BufferVisualization::PageResidency ||
                                                      view->visualization == BufferVisualization::RasterBin ||
                                                      view->visualization == BufferVisualization::ShadingBin);
    viewData.useVisibilityBuffer =
        (settings.useVisibilityBuffer && g_cvarUseVisBuffer.getValueOnRenderThread()) || visBufferDebugRequested;
    viewData.useSwRaster = viewData.useVisibilityBuffer && settings.enableSwRaster &&
                           g_cvarUseSwRaster.getValueOnRenderThread() && viewData.fill == 0u &&
                           gp::rhi::getRHIGlobals().supportsBufferAtomicInt64 &&
                           settings.shaders.swRasterClearCS.isValid() && settings.shaders.swRasterCS.isValid() &&
                           settings.shaders.visBufferDepthExportCS.isValid();
    viewData.giMethod = getConfiguredGiMethod();
    const bool wantsPathTracing = settings.enablePathTracing || (viewData.giMethod == GiMethod::PathTraced);
    viewData.usePathTracing = canShade && wantsPathTracing && gp::rhi::getRHIGlobals().rayTracing.supported &&
                              gp::rhi::getRHIGlobals().rayTracing.supportsInlineRayTracing &&
                              settings.shaders.pathTraceLiveCS.isValid() && renderer.m_pathTraceLivePipeline.isValid();
    const bool vsmDebugRequested = canShade && (view->visualization == BufferVisualization::VsmMarkedPages);
    viewData.useVirtualShadowMaps =
        canShade && (vsmDebugRequested ||
                     (settings.enableShadows &&
                      (settings.enableVirtualShadowMaps && g_cvarShadowVirtualEnable.getValueOnRenderThread())));
    const gp::Int32 requestedVsmPages = g_cvarShadowVirtualMaxPhysicalPages.getValueOnRenderThread();
    viewData.vsmMaxPhysicalPages = static_cast<gp::UInt32>(gp::math::clamp(requestedVsmPages, 16, 4096));
    viewData.isPathTracingReference = settings.pathTracingReferenceMode || isPathTracingReferenceModeEnabled();
    // Disable Halton jitter + TAA blending while inspecting buffers or when Path Tracing accumulates
    // (Reference/Denoiser).
    viewData.useCameraJitter = settings.enableTAA && !viewData.isVisualizing && !viewData.hasDebugInspectRequest &&
                               !(wantsPathTracing && (viewData.isPathTracingReference || settings.enableDenoiser));
    const bool useCameraJitter = viewData.useCameraJitter;

    // Camera jitter for TAA (Halton 2,3 over 16 frames) and cascade matrices.
    if (shadedView != nullptr)
    {
        viewData.unjitteredInvViewProj = shadedView->inverseViewProjection;
        if (useCameraJitter)
        {
            const gp::UInt32 sampleIdx = (shadedView->frameIndex % 16u) + 1u;
            const gp::Float32 jx = computeHalton(sampleIdx, 2u) - 0.5f;
            const gp::Float32 jy = computeHalton(sampleIdx, 3u) - 0.5f;
            const gp::Float32 ndcX = (2.0f * jx) / static_cast<gp::Float32>(width);
            const gp::Float32 ndcY = (2.0f * jy) / static_cast<gp::Float32>(height);

            // The jitter is a sub-pixel NDC translation applied after the projection.
            viewData.jitteredViewProj =
                gp::math::Matrix4x4F::translation(ndcX, ndcY, 0.0f) * shadedView->viewProjection;
            viewData.invJitteredViewProj =
                shadedView->inverseViewProjection * gp::math::Matrix4x4F::translation(-ndcX, -ndcY, 0.0f);
        }
        else
        {
            viewData.jitteredViewProj = shadedView->viewProjection;
            viewData.invJitteredViewProj = shadedView->inverseViewProjection;
        }

        viewData.prevUnjitteredViewProj =
            shadedView->hasPrevViewProjection ? shadedView->prevViewProjection : shadedView->viewProjection;

        const gp::math::Vector3F sunDirection{ shadedView->sunDirection[0],
                                               shadedView->sunDirection[1],
                                               shadedView->sunDirection[2] };
        computeShadowCascades(
            shadedView->inverseViewProjection,
            shadedView->nearPlane,
            shadedView->farPlane,
            sunDirection,
            shadowMapSize,
            settings.shadowMaxDistance,
            viewData.cascadeViewProj,
            viewData.cascadeSplits
        );
        for (gp::UInt32 c = 0u; c < DeferredRenderer::kShadowCascadeCount; ++c)
        {
            viewData.shadowCullViewProj[c] = viewData.cascadeViewProj[c];
        }
        if (viewData.useVirtualShadowMaps)
        {
            const gp::math::Vector3F cameraPosition{ shadedView->cameraPosition[0],
                                                     shadedView->cameraPosition[1],
                                                     shadedView->cameraPosition[2] };
            const VsmProjectionData coarsest = buildDirectionalClipmapProjection(
                sunDirection,
                cameraPosition,
                DeferredRenderer::kVsmClipmapCount - 1u,
                getVsmBaseHalfExtent(settings.shadowMaxDistance),
                0u
            );
            viewData.shadowCullViewProj[DeferredRenderer::kShadowCascadeCount - 1u] =
                rendercore::fromGpuColumnMajor(coarsest.viewProj);
        }
    }
}

}   // namespace gp::renderer
