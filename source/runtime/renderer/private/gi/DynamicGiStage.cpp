// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/DynamicGiStage.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "deferred/DeferredRenderer.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "deferred/SceneTextures.hpp"
#include "device/DynamicRHI.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "execution/RDGHost.hpp"
#include "gi/GiSceneData.hpp"
#include "gi/GiTypes.hpp"
#include "gi/probes/ScreenProbeGather.hpp"
#include "gi/radiancecache/RadianceCache.hpp"
#include "gi/reflections/GiReflections.hpp"
#include "gi/sdf/MeshSdfTypes.hpp"
#include "gi/surfacecache/SurfaceCacheCardPass.hpp"
#include "gi/tracing/GiRayLights.hpp"
#include "gi/translucency/TranslucencyVolume.hpp"
#include "lighting/lightgrid/LightGrid.hpp"
#include "lighting/stochastic/StochasticLightingFrontEnd.hpp"
#include "lighting/stochastic/StochasticManyLights.hpp"
#include "maths/vector/Vector3.hpp"
#include "resources/BufferDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Most instances owning cards. The count fits the atlas (6 cards each, 64 pages): more owners than pages would
///        evict and recapture each other every frame.
constexpr gp::UInt32 kMaxSurfaceCacheLiveInstances = 10u;

/// @brief Brightest radiance a GI or reflection ray may return, as a multiple of display white.
constexpr gp::Float32 kMaxRayWhites = 128.0f;

/// @brief Pass data of the emissive draw upload.
struct GiEmissiveDrawsPassData
{
    gp::rdg::RDGBufferHandle buffer{};
    const GiEmissiveDraw* source{ nullptr };
    gp::UInt32 count{ 0u };
};

/// @brief Lists the draws that emit light and uploads them for the GI ray hits.
/// @param[in,out] builder Graph the pass is added to.
/// @param[in] gpuScene Synchronized GPU Scene.
/// @param[in,out] staging Storage of the list until the graph has run.
/// @param[in,out] rayLights Receives the buffer and its count.
void addGiEmissiveDrawsPass(
    gp::rdg::RDGBuilder& builder, const GpuScene& gpuScene, gp::Vector<GiEmissiveDraw>& staging, GiRayLights& rayLights
) noexcept
{
    collectGiEmissiveDraws(gpuScene, staging);
    const gp::UInt32 count = static_cast<gp::UInt32>(staging.size());
    constexpr gp::UInt32 kStride = static_cast<gp::UInt32>(sizeof(GiEmissiveDraw));
    gp::rhi::resource::BufferDesc desc{};
    desc.size = gp::math::max(count, 1u) * kStride;
    desc.stride = kStride;
    desc.usage =
        gp::rhi::resource::BufferUsageFlags::StructuredBuffer | gp::rhi::resource::BufferUsageFlags::ShaderResource;
    const gp::rdg::RDGBufferHandle buffer = builder.createBuffer("GiEmissiveDraws", desc);
    rayLights.emissiveDraws = buffer;
    rayLights.emissiveDrawCount = count;

    const GiEmissiveDraw* const source = staging.data();
    static_cast<void>(builder.addPass<GiEmissiveDrawsPassData>(
        "GiEmissiveDraws",
        gp::rdg::RDGPassFlags::Copy,
        [buffer, source, count](gp::rdg::RDGPassBuilder& passBuilder, GiEmissiveDrawsPassData& passData) -> void
    {
        static_cast<void>(passBuilder.writeBuffer(buffer, gp::rhi::sync::ResourceAccess::CopyDest));
        passData.buffer = buffer;
        passData.source = source;
        passData.count = count;
    },
        [](const gp::rdg::RDGPassExecutionContext& ctx, const GiEmissiveDrawsPassData& passData) -> void
    {
        gp::rhi::resource::Buffer* const target = ctx.resources.getBuffer(passData.buffer);
        if (target == nullptr || passData.count == 0u)
        {
            return;
        }
        const gp::UInt32 bytes = passData.count * static_cast<gp::UInt32>(sizeof(GiEmissiveDraw));
        void* const mapped = ctx.cmdList.lockBuffer(target, 0u, bytes, gp::rhi::resource::ResourceLockMode::WriteOnly);
        if (mapped != nullptr)
        {
            gp::memory::copyMemory(mapped, passData.source, bytes);
            ctx.cmdList.unlockBuffer(target);
        }
    }
    ));
}

/// @brief `$Globals` of `GlobalSdfCompose.hlsl` (112 bytes).
struct alignas(16) GlobalSdfComposeGlobals
{
    Clipmap3DLevelGpuData level{};
    gp::UInt32 slabMin[4]{};       ///< `xyz` = slab logical min, `w` = levelIndex.
    gp::UInt32 slabMax[4]{};       ///< `xyz` = slab logical max, `w` = instanceCount.
    gp::UInt32 atlasParams[4]{};   ///< `x` = atlasEdgeBricks.
};

static_assert(sizeof(GlobalSdfComposeGlobals) == 112u, "GlobalSdfComposeGlobals must be 112 bytes.");

GP_BEGIN_SHADER_PARAMS(GlobalSdfComposeParams)
GP_CONSTANTS(GlobalSdfComposeGlobals, globals)
GP_SRV_BUFFER(gInstances)
GP_SRV_BUFFER(gMeshHeaders)
GP_SRV_BUFFER(gIndirectionTable)
GP_TEXTURE(gBrickAtlas)
GP_SAMPLER(gLinearClampSampler)
GP_UAV_TEXTURE(gGlobalSdfVolume)
GP_END_SHADER_PARAMS()

/// @brief `$Globals` of `SurfaceCacheCapture.hlsl` (64 bytes).
struct alignas(16) SurfaceCacheCaptureGlobals
{
    gp::UInt32 tileRect[4]{};           ///< `xy` = atlas pixel origin, `zw` = tile width/height.
    gp::Float32 surfaceAlbedo[4]{};     ///< `rgb` = linear albedo, `a` = opacity.
    gp::Float32 surfaceNormal[4]{};     ///< `xyz` = unit world normal, `w` = linear depth.
    gp::Float32 surfaceEmissive[4]{};   ///< `rgb` = linear emissive radiance.
};

static_assert(sizeof(SurfaceCacheCaptureGlobals) == 64u, "SurfaceCacheCaptureGlobals must be 64 bytes.");

GP_BEGIN_SHADER_PARAMS(SurfaceCacheCaptureParams)
GP_CONSTANTS(SurfaceCacheCaptureGlobals, globals)
GP_UAV_TEXTURE(gOutAlbedoAtlas)
GP_UAV_TEXTURE(gOutNormalAtlas)
GP_UAV_TEXTURE(gOutEmissiveAtlas)
GP_UAV_TEXTURE(gOutDepthAtlas)
GP_END_SHADER_PARAMS()

/// @brief `$Globals` of `SurfaceCacheDirectLighting.hlsl` (592 bytes).
struct alignas(16) SurfaceCacheDirectLightingGlobals
{
    gp::UInt32 atlasAndCardParams[4]{};
    gp::UInt32 sdfParams[4]{};
    gp::Float32 lightDirectionAndShadowBias[4]{};
    gp::Float32 lightRadianceAndMaxDist[4]{};
    gp::Float32 skyRadianceAndShadowMode[4]{};
    Clipmap3DLevelGpuData levels[kClipmap3DMaxLevels]{};
};

static_assert(
    sizeof(SurfaceCacheDirectLightingGlobals) == 592u, "SurfaceCacheDirectLightingGlobals must be 592 bytes."
);

GP_BEGIN_SHADER_PARAMS(SurfaceCacheDirectLightingParams)
GP_CONSTANTS(SurfaceCacheDirectLightingGlobals, globals)
GP_SRV_BUFFER(gCards)
GP_TEXTURE(gAlbedoAtlas)
GP_TEXTURE(gNormalAtlas)
GP_TEXTURE(gEmissiveAtlas)
GP_TEXTURE(gDepthAtlas)
GP_TEXTURE(gGlobalSdfVolume)
GP_SAMPLER(gLinearWrapSampler)
GP_UAV_TEXTURE(gOutDirectLighting)
GP_UAV_TEXTURE(gOutFinalLighting)
GP_TEXTURE(gEnergyLut)
GP_SAMPLER(gLinearClampSampler)
GP_END_SHADER_PARAMS()

/// @brief `$Globals` of `SurfaceCacheRadiosity.hlsl` (576 bytes).
struct alignas(16) SurfaceCacheRadiosityGlobals
{
    gp::UInt32 atlasAndCardParams[4]{};
    gp::UInt32 traceAndBounceParams[4]{};
    gp::Float32 skyRadianceAndRayBias[4]{};
    gp::Float32 maxTraceDistAndClamp[4]{};
    Clipmap3DLevelGpuData levels[kClipmap3DMaxLevels]{};
};

static_assert(sizeof(SurfaceCacheRadiosityGlobals) == 576u, "SurfaceCacheRadiosityGlobals must be 576 bytes.");

GP_BEGIN_SHADER_PARAMS(SurfaceCacheRadiosityParams)
GP_CONSTANTS(SurfaceCacheRadiosityGlobals, globals)
GP_SRV_BUFFER(gCards)
GP_TEXTURE(gAlbedoAtlas)
GP_TEXTURE(gNormalAtlas)
GP_TEXTURE(gDepthAtlas)
GP_TEXTURE(gPrevFinalLighting)
GP_TEXTURE(gGlobalSdfVolume)
GP_SAMPLER(gLinearWrapSampler)
GP_SAMPLER(gLinearClampSampler)
GP_UAV_TEXTURE(gOutIndirectLighting)
GP_END_SHADER_PARAMS()

/// @brief `$Globals` of `SurfaceCacheCombine.hlsl` (16 bytes).
struct alignas(16) SurfaceCacheCombineGlobals
{
    gp::UInt32 atlasAndCardParams[4]{};
};

static_assert(sizeof(SurfaceCacheCombineGlobals) == 16u, "SurfaceCacheCombineGlobals must be 16 bytes.");

GP_BEGIN_SHADER_PARAMS(SurfaceCacheCombineParams)
GP_CONSTANTS(SurfaceCacheCombineGlobals, globals)
GP_SRV_BUFFER(gCards)
GP_TEXTURE(gDirectLighting)
GP_TEXTURE(gIndirectLighting)
GP_TEXTURE(gEmissiveAtlas)
GP_UAV_TEXTURE(gOutFinalLighting)
GP_END_SHADER_PARAMS()

/// @brief `$Globals` of `DynamicGiComposite.hlsl` (128 bytes).
struct alignas(16) DynamicGiCompositeGlobals
{
    gp::Float32 invViewProj[16]{};
    gp::Float32 cameraPosAndAmbient[4]{};
    gp::Float32 iblAndWeights[4]{};
    gp::UInt32 targetSizeAndFlags[4]{};
    gp::Float32 reflParams[4]{};   ///< `x` = reflection max roughness, `yzw` = reserved.
};

static_assert(sizeof(DynamicGiCompositeGlobals) == 128u, "DynamicGiCompositeGlobals must be 128 bytes.");

GP_BEGIN_SHADER_PARAMS(DynamicGiCompositeParams)
GP_CONSTANTS(DynamicGiCompositeGlobals, globals)
GP_TEXTURE(gSceneDepth)
GP_TEXTURE(gGBufferA)
GP_TEXTURE(gGBufferB)
GP_TEXTURE(gGBufferC)
GP_TEXTURE(gBentNormalAO)
GP_SAMPLER(gLinearClampSampler)
GP_TEXTURE(gScreenProbeDiffuseGI)
GP_TEXTURE(gGiReflections)
GP_TEXTURE(gStochasticDirectLighting)
GP_UAV_TEXTURE(gSceneColorHDR)
GP_TEXTURE(gEnergyLut)
GP_SRV_BUFFER(gMaterialTable)
GP_TEXTURE(gAovMaterial)
GP_TEXTURE(gRoughSpecular)
GP_END_SHADER_PARAMS()

}   // namespace

bool replacesSkyLight(gp::rdg::RDGBuilder& builder) noexcept
{
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const GiFrameData* const giFrame = builder.getBlackboard().tryGet<GiFrameData>();
    const DeferredRendererShaders& shaders = viewData.settings.shaders;
    return !viewData.usePathTracing && viewData.view != nullptr && giFrame != nullptr && giFrame->isActive &&
           shaders.screenProbePlaceCS.isValid() && shaders.screenProbeTraceCS.isValid() &&
           shaders.screenProbeFilterCS.isValid() && shaders.screenProbeInterpolateCS.isValid() &&
           shaders.dynamicGiCompositeCS.isValid();
}

void addDynamicGiAndStochasticLightingStage(
    gp::rdg::RDGBuilder& builder,
    DeferredRenderer& renderer,
    const gp::rdg::RDGTextureHandle sceneDepth,
    const gp::rdg::RDGTextureHandle gbufferA,
    const gp::rdg::RDGTextureHandle gbufferB,
    const gp::rdg::RDGTextureHandle gbufferC,
    const gp::rdg::RDGTextureHandle velocityBuffer,
    const gp::rdg::RDGTextureHandle bentNormalAo,
    const gp::rdg::RDGTextureHandle skyIBL,
    const gp::rdg::RDGBufferHandle lightsBuffer,
    const gp::UInt32 totalLightCount,
    const gp::rdg::RDGTextureHandle sceneColorHDR
) noexcept
{
    const DeferredViewData& viewData = builder.getBlackboard().get<DeferredViewData>();
    const GiFrameData* const giFrame = builder.getBlackboard().tryGet<GiFrameData>();
    if (!replacesSkyLight(builder))
    {
        return;
    }

    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const ShadedView& view = *viewData.view;
    GP_RDG_EVENT_SCOPE(builder, "DynamicGI");

    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 frameIndex = static_cast<gp::UInt32>(builder.getFrameIndex());
    // Sky and far ground: measured under the physical sky, the constants the passes were tuned with otherwise.
    gp::Float32 skyRadiance[3]{ 0.25f, 0.40f, 0.65f };
    gp::Float32 groundRadiance[3]{ 0.28f, 0.22f, 0.18f };
    if (viewData.sky.atmosphere.isEnabled != 0u)
    {
        gp::memory::copyMemory(skyRadiance, renderer.m_distantSkyLight.sky, sizeof(skyRadiance));
        gp::memory::copyMemory(groundRadiance, renderer.m_distantSkyLight.ground, sizeof(groundRadiance));
    }
    const math::Vector3F cameraPos(view.cameraPosition[0], view.cameraPosition[1], view.cameraPosition[2]);
    const CullingData& culling = builder.getBlackboard().get<CullingData>();
    // Hits resolve against the instances the TLAS was built from: the GPU scene's copy follows the raster's LOD, so a
    // ray would read another triangle than the one it hit.
    gp::rhi::resource::Buffer* const hitInstances = renderer.m_rayTracingSceneExtension.getHitInstanceBuffer();
    const gp::rdg::RDGBufferHandle instanceDataBuf = (hitInstances != nullptr)
                                                         ? builder.importExternalBuffer(
                                                               "GiRayHitInstances",
                                                               hitInstances,
                                                               gp::rhi::sync::ResourceAccess::SRVCompute,
                                                               gp::rhi::sync::ResourceAccess::SRVCompute
                                                           )
                                                         : gp::rdg::RDGBufferHandle{};
    const gp::rdg::RDGBufferHandle worldFromLocalBuf = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
    const GeometryPoolAddresses geometryPoolBda = (view.resources != nullptr)
                                                      ? view.resources->getGeometryPool().getBufferDeviceAddresses()
                                                      : GeometryPoolAddresses{};
    const bool useHwrt = settings.enableGiHardwareRayTracing && renderer.m_rayTracingSceneExtension.isTlasReady() &&
                         instanceDataBuf.isValid() && worldFromLocalBuf.isValid() && culling.materialTable.isValid() &&
                         (geometryPoolBda.arenas[static_cast<gp::UInt32>(GeometryArena::Position)] != 0ULL);
    const gp::UInt32 tlasIndex = useHwrt ? renderer.m_rayTracingSceneExtension.getTlasBindlessIndex() : 0xFFFFFFFFu;

    // Rotate previous-frame extracted HDR scene color for multi-bounce screen-space probe & reflection traces.
    if (renderer.m_pendingGiPrevSceneColor.isValid())
    {
        if (renderer.m_host != nullptr && renderer.m_giPrevSceneColor.isValid())
        {
            renderer.m_host->getResourcePool().releaseExtractedTexture(renderer.m_giPrevSceneColor);
        }
        renderer.m_giPrevSceneColor = renderer.m_pendingGiPrevSceneColor;
        renderer.m_pendingGiPrevSceneColor = {};
    }
    // The depth of that same frame tells whether a reprojected pixel showed the same surface.
    if (renderer.m_pendingGiPrevSceneDepth.isValid())
    {
        if (renderer.m_host != nullptr && renderer.m_giPrevSceneDepth.isValid())
        {
            renderer.m_host->getResourcePool().releaseExtractedTexture(renderer.m_giPrevSceneDepth);
        }
        renderer.m_giPrevSceneDepth = renderer.m_pendingGiPrevSceneDepth;
        renderer.m_pendingGiPrevSceneDepth = {};
    }

    gp::rdg::RDGTextureHandle prevSceneColor = sceneColorHDR;
    gp::rdg::RDGTextureHandle prevSceneDepth = sceneDepth;
    gp::Float32 prevInvPreExposure = 1.0f / viewData.preExposure;
    // Fireflies are judged on screen, so the limit follows the exposure instead of the light units of the scene.
    const gp::Float32 maxRayRadiance = kMaxRayWhites / viewData.lastExposureScale;
    if (renderer.m_host != nullptr && renderer.m_giPrevSceneColor.isValid() && renderer.m_giPrevSceneDepth.isValid() &&
        renderer.m_giPrevSceneColorWidth == width && renderer.m_giPrevSceneColorHeight == height)
    {
        gp::rhi::resource::Texture* const prevTex =
            renderer.m_host->getResourcePool().resolveTexture(renderer.m_giPrevSceneColor);
        gp::rhi::resource::Texture* const prevDepthTex =
            renderer.m_host->getResourcePool().resolveTexture(renderer.m_giPrevSceneDepth);
        if (prevTex != nullptr && prevDepthTex != nullptr)
        {
            prevInvPreExposure = 1.0f / viewData.prevPreExposure;
            prevSceneColor = builder.importExternalTexture(
                "GiPrevSceneColorHDR",
                prevTex,
                gp::rhi::sync::ResourceAccess::SRVCompute,
                gp::rhi::sync::ResourceAccess::SRVCompute
            );
            prevSceneDepth = builder.importExternalTexture(
                "GiPrevSceneDepth",
                prevDepthTex,
                gp::rhi::sync::ResourceAccess::SRVCompute,
                gp::rhi::sync::ResourceAccess::SRVCompute
            );
        }
    }

    // 1. P5.8: Shared stochastic lighting front-end (single 8x8 tile classification for GI, reflections, many-lights).
    StochasticLightingFrameData feData{};
    if (settings.shaders.stochasticTileClassifyCS.isValid())
    {
        StochasticLightingFrontEndInputs feInputs{};
        feInputs.sceneDepth = sceneDepth;
        feInputs.worldNormal = gbufferB;
        feInputs.metallicRoughness = gbufferC;
        feInputs.fullWidth = width;
        feInputs.fullHeight = height;
        feInputs.reflectionRoughnessThreshold = settings.giReflectionMaxRoughness;
        feInputs.classifyShader = { passResources.shaders,
                                    passResources.pipelines,
                                    settings.shaders.stochasticTileClassifyCS,
                                    renderer.m_stochasticTileClassifyPipeline };
        feData = getOrAddStochasticLightingFrontEndPass(builder, renderer.m_stochasticFrontEndHistory, feInputs);
    }

    // 2. P5.2–P5.5 Global SDF clipmap GPU composition, Surface Cache budgeted capture + lighting, and P6.2 World
    //    Radiance Cache (active under `GiMethod::Dynamic`).
    RadianceCacheFrameData rcData{};
    gp::rdg::RDGTextureHandle globalSdfVolume{};
    Clipmap3DLevelGpuData globalSdfLevels[kClipmap3DMaxLevels]{};
    gp::UInt32 globalSdfLevelCount = 0u;
    gp::rdg::RDGBufferHandle surfaceCacheCardsBuf{};
    gp::rdg::RDGTextureHandle surfaceCacheFinalTex{};
    gp::UInt32 surfaceCacheCardCount = 0u;

    if (giFrame->method == GiMethod::Dynamic)
    {
        // 2a. P5.3 Mesh SDF Atlas + Global SDF 3D clipmap dirty-slab GPU composition.
        const bool hasMeshSdfAtlas = renderer.m_meshSdfAtlas.initialize();
        if (renderer.m_globalSdfClipmap.initialize())
        {
            renderer.m_globalSdfClipmap.update(cameraPos);
            const Clipmap3D& sdfClipmap = renderer.m_globalSdfClipmap.getClipmap();
            const gp::ConstVectorView<Clipmap3DLevelGpuData> levelData = sdfClipmap.getAllLevelGpuData();
            globalSdfLevelCount = gp::math::min(static_cast<gp::UInt32>(levelData.size()), kClipmap3DMaxLevels);
            for (gp::UInt32 lv = 0u; lv < globalSdfLevelCount; ++lv)
            {
                globalSdfLevels[lv] = levelData[lv];
            }

            if (renderer.m_globalSdfClipmap.getVolumeTexture() != nullptr)
            {
                globalSdfVolume = builder.importExternalTexture(
                    "GlobalSdfVolume",
                    renderer.m_globalSdfClipmap.getVolumeTexture(),
                    gp::rhi::sync::ResourceAccess::SRVCompute,
                    gp::rhi::sync::ResourceAccess::SRVCompute
                );

                // Dispatch `GlobalSdfCompose.hlsl:composeSlabCS` for every dirty toroidal scroll slab.
                bool hasDirtySdfSlabs = false;
                for (gp::UInt32 lv = 0u; lv < globalSdfLevelCount; ++lv)
                {
                    if (sdfClipmap.getLevelUpdate(lv).slabCount > 0u)
                    {
                        hasDirtySdfSlabs = true;
                        break;
                    }
                }
                if (hasDirtySdfSlabs && hasMeshSdfAtlas && renderer.m_meshSdfAtlas.getBrickAtlasTexture() != nullptr &&
                    renderer.m_globalSdfComposePipeline.isValid() && settings.shaders.globalSdfComposeCS.isValid())
                {
                    constexpr rhi::resource::BufferUsageFlags kRwStructFlags =
                        rhi::resource::BufferUsageFlags::StructuredBuffer |
                        rhi::resource::BufferUsageFlags::ShaderResource |
                        rhi::resource::BufferUsageFlags::UnorderedAccess;

                    rhi::resource::BufferDesc instDesc{};
                    instDesc.size = static_cast<gp::UInt32>(sizeof(GlobalSdfInstanceGpu));
                    instDesc.stride = static_cast<gp::UInt32>(sizeof(GlobalSdfInstanceGpu));
                    instDesc.usage = kRwStructFlags;
                    const gp::rdg::RDGBufferHandle sdfInstBuf = builder.createBuffer("GlobalSdfInstances", instDesc);

                    gp::rdg::RDGBufferHandle headersBuf{};
                    gp::UInt32 headerCount = 1u;
                    if (renderer.m_meshSdfAtlas.getMeshHeadersBuffer() != nullptr &&
                        renderer.m_meshSdfAtlas.getMeshHeaderCount() > 0u)
                    {
                        headersBuf = builder.importExternalBuffer(
                            "MeshSdfHeaders",
                            renderer.m_meshSdfAtlas.getMeshHeadersBuffer(),
                            gp::rhi::sync::ResourceAccess::SRVCompute,
                            gp::rhi::sync::ResourceAccess::SRVCompute
                        );
                        headerCount = renderer.m_meshSdfAtlas.getMeshHeaderCount();
                    }
                    else
                    {
                        rhi::resource::BufferDesc hdrDesc{};
                        hdrDesc.size = static_cast<gp::UInt32>(sizeof(MeshSdfGpuHeader));
                        hdrDesc.stride = static_cast<gp::UInt32>(sizeof(MeshSdfGpuHeader));
                        hdrDesc.usage = kRwStructFlags;
                        headersBuf = builder.createBuffer("MeshSdfHeadersDummy", hdrDesc);
                    }

                    gp::rdg::RDGBufferHandle indirBuf{};
                    gp::UInt32 indirCount = 1u;
                    if (renderer.m_meshSdfAtlas.getIndirectionBuffer() != nullptr &&
                        renderer.m_meshSdfAtlas.getIndirectionCount() > 0u)
                    {
                        indirBuf = builder.importExternalBuffer(
                            "MeshSdfIndirection",
                            renderer.m_meshSdfAtlas.getIndirectionBuffer(),
                            gp::rhi::sync::ResourceAccess::SRVCompute,
                            gp::rhi::sync::ResourceAccess::SRVCompute
                        );
                        indirCount = renderer.m_meshSdfAtlas.getIndirectionCount();
                    }
                    else
                    {
                        rhi::resource::BufferDesc indDesc{};
                        indDesc.size = static_cast<gp::UInt32>(sizeof(gp::UInt32));
                        indDesc.stride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
                        indDesc.usage = kRwStructFlags;
                        indirBuf = builder.createBuffer("MeshSdfIndirectionDummy", indDesc);
                    }

                    const gp::rdg::RDGTextureHandle brickAtlasTex = builder.importExternalTexture(
                        "MeshSdfBrickAtlas",
                        renderer.m_meshSdfAtlas.getBrickAtlasTexture(),
                        gp::rhi::sync::ResourceAccess::SRVCompute,
                        gp::rhi::sync::ResourceAccess::SRVCompute
                    );
                    const gp::rdg::RDGUAVHandle sdfVolumeUav = builder.createUAV(
                        globalSdfVolume,
                        rhi::view::ViewDesc::createTextureUAV()
                            .setDimension(rhi::resource::TextureDimension::Texture3D)
                            .setMipLevel(0u)
                            .asViewDesc()
                    );

                    for (gp::UInt32 lv = 0u; lv < globalSdfLevelCount; ++lv)
                    {
                        const Clipmap3DLevelUpdate& update = sdfClipmap.getLevelUpdate(lv);
                        for (gp::UInt32 s = 0u; s < update.slabCount; ++s)
                        {
                            const Clipmap3DUpdateSlab& slab = update.slabs[s];
                            const gp::UInt32 sx = slab.maxVoxel[0] - slab.minVoxel[0];
                            const gp::UInt32 sy = slab.maxVoxel[1] - slab.minVoxel[1];
                            const gp::UInt32 sz = slab.maxVoxel[2] - slab.minVoxel[2];
                            if (sx == 0u || sy == 0u || sz == 0u)
                            {
                                continue;
                            }

                            GlobalSdfComposeParams sdfParams{};
                            sdfParams.globals.level = globalSdfLevels[lv];
                            sdfParams.globals.slabMin[0] = slab.minVoxel[0];
                            sdfParams.globals.slabMin[1] = slab.minVoxel[1];
                            sdfParams.globals.slabMin[2] = slab.minVoxel[2];
                            sdfParams.globals.slabMin[3] = lv;
                            sdfParams.globals.slabMax[0] = slab.maxVoxel[0];
                            sdfParams.globals.slabMax[1] = slab.maxVoxel[1];
                            sdfParams.globals.slabMax[2] = slab.maxVoxel[2];
                            sdfParams.globals.slabMax[3] = 0u;
                            sdfParams.globals.atlasParams[0] = renderer.m_meshSdfAtlas.getAtlasEdgeBricks();
                            sdfParams.gInstances = builder.createSRV(
                                sdfInstBuf, makeStructuredBufferSRVDesc(sizeof(GlobalSdfInstanceGpu), 1u)
                            );
                            sdfParams.gMeshHeaders = builder.createSRV(
                                headersBuf, makeStructuredBufferSRVDesc(sizeof(MeshSdfGpuHeader), headerCount)
                            );
                            sdfParams.gIndirectionTable = builder.createSRV(
                                indirBuf, makeStructuredBufferSRVDesc(sizeof(gp::UInt32), indirCount)
                            );
                            sdfParams.gBrickAtlas = brickAtlasTex;
                            sdfParams.gLinearClampSampler = renderer.m_clampLinearSampler.get();
                            sdfParams.gGlobalSdfVolume = sdfVolumeUav;

                            static_cast<void>(gp::rdg::addComputePass(
                                builder,
                                "GlobalSdfCompose",
                                sdfParams,
                                gp::rdg::RDGComputeShader{ passResources.shaders,
                                                           passResources.pipelines,
                                                           settings.shaders.globalSdfComposeCS,
                                                           renderer.m_globalSdfComposePipeline },
                                gp::rdg::RDGGroupCount{
                                  getGroupCount(sx, 4u), getGroupCount(sy, 4u), getGroupCount(sz, 4u) },
                                gp::rdg::RDGPassFlags::AsyncCompute
                            ));
                        }
                    }
                }
            }
        }

        // 2b. P5.4–P5.5 Surface Cache card sync, budgeted capture, SDF-shadowed direct lighting, radiosity & combine.
        if (renderer.m_surfaceCacheAtlas.initialize() && gp::rhi::hasValidDynamicRHI())
        {
            if (const GiSceneData* const giSceneData = renderer.m_giSceneExtension.getSceneData();
                giSceneData != nullptr)
            {
                const gp::ConstVectorView<GiInstanceRecord> tracked = giSceneData->getTrackedInstances();
                const gp::ConstVectorView<GpuSceneDirtyBoundsRecord> dirtyBounds = giSceneData->getDirtyBounds();
                gp::Vector<gp::UInt32> owners{};
                renderer.m_surfaceCacheAtlas.selectOwners(tracked, cameraPos, kMaxSurfaceCacheLiveInstances, owners);
                for (const gp::UInt32 owner: owners)
                {
                    const GiInstanceRecord& inst = tracked[owner];
                    const gp::UInt32 instKey = inst.handle.index;
                    bool needsCards = !renderer.m_surfaceCacheAtlas.hasInstanceCards(instKey);
                    for (const GpuSceneDirtyBoundsRecord& dirty: dirtyBounds)
                    {
                        // Moved: its cards follow the new bounds and are captured again.
                        needsCards = needsCards || (dirty.drawSlot - inst.firstDrawSlot) < inst.drawCount;
                    }
                    if (needsCards)
                    {
                        const math::Vector3F center(inst.worldBounds[0], inst.worldBounds[1], inst.worldBounds[2]);
                        static_cast<void>(
                            renderer.m_surfaceCacheAtlas.addInstanceBoxCards(instKey, center, inst.worldBounds[3])
                        );
                    }
                }
            }

            // Cards hold material results: recapture them (within the budget) when a texture streams in, a material is
            // edited, or the program evaluating them changes.
            const DeferredRenderer::MaterialSwitchPipeline cardProgram =
                renderer.resolveMaterialSwitchPipeline(*view.resources, false);
            const gp::UInt64 materialRevision = view.resources->getMaterialTableRevision();
            if (materialRevision != renderer.m_surfaceCacheMaterialRevision ||
                cardProgram.shader != renderer.m_surfaceCacheCardShader)
            {
                renderer.m_surfaceCacheMaterialRevision = materialRevision;
                renderer.m_surfaceCacheCardShader = cardProgram.shader;
                renderer.m_surfaceCacheAtlas.invalidateAllCards();
            }

            gp::Vector<SurfaceCacheCaptureJob> captureJobs{};
            renderer.m_surfaceCacheAtlas.selectCaptureJobs(cameraPos, builder.getFrameIndex(), captureJobs);
            const bool syncedCards =
                renderer.m_surfaceCacheAtlas.syncCardsToGpu(gp::rhi::command::getImmediateCommandList());
            const gp::UInt32 totalCards =
                static_cast<gp::UInt32>(renderer.m_surfaceCacheAtlas.getCardsGpuData().size());

            if (syncedCards && totalCards > 0u && renderer.m_surfaceCacheAtlas.getCardsGpuBuffer() != nullptr)
            {
                const SurfaceCacheAtlasDesc& scDesc = renderer.m_surfaceCacheAtlas.getDesc();
                const gp::rdg::RDGTextureHandle scAlbedo = builder.importExternalTexture(
                    "SurfaceCacheAlbedo",
                    renderer.m_surfaceCacheAtlas.getAlbedoAtlas(),
                    gp::rhi::sync::ResourceAccess::SRVCompute,
                    gp::rhi::sync::ResourceAccess::SRVCompute
                );
                const gp::rdg::RDGTextureHandle scNormal = builder.importExternalTexture(
                    "SurfaceCacheNormal",
                    renderer.m_surfaceCacheAtlas.getNormalAtlas(),
                    gp::rhi::sync::ResourceAccess::SRVCompute,
                    gp::rhi::sync::ResourceAccess::SRVCompute
                );
                const gp::rdg::RDGTextureHandle scEmissive = builder.importExternalTexture(
                    "SurfaceCacheEmissive",
                    renderer.m_surfaceCacheAtlas.getEmissiveAtlas(),
                    gp::rhi::sync::ResourceAccess::SRVCompute,
                    gp::rhi::sync::ResourceAccess::SRVCompute
                );
                const gp::rdg::RDGTextureHandle scDepth = builder.importExternalTexture(
                    "SurfaceCacheDepth",
                    renderer.m_surfaceCacheAtlas.getDepthAtlas(),
                    gp::rhi::sync::ResourceAccess::SRVCompute,
                    gp::rhi::sync::ResourceAccess::SRVCompute
                );
                const gp::rdg::RDGTextureHandle scDirect = builder.importExternalTexture(
                    "SurfaceCacheDirectLighting",
                    renderer.m_surfaceCacheAtlas.getDirectLightingAtlas(),
                    gp::rhi::sync::ResourceAccess::SRVCompute,
                    gp::rhi::sync::ResourceAccess::SRVCompute
                );
                const gp::rdg::RDGTextureHandle scIndirect = builder.importExternalTexture(
                    "SurfaceCacheIndirectLighting",
                    renderer.m_surfaceCacheAtlas.getIndirectLightingAtlas(),
                    gp::rhi::sync::ResourceAccess::SRVCompute,
                    gp::rhi::sync::ResourceAccess::SRVCompute
                );
                surfaceCacheFinalTex = builder.importExternalTexture(
                    "SurfaceCacheFinalLighting",
                    renderer.m_surfaceCacheAtlas.getFinalLightingAtlas(),
                    gp::rhi::sync::ResourceAccess::SRVCompute,
                    gp::rhi::sync::ResourceAccess::SRVCompute
                );
                surfaceCacheCardsBuf = builder.importExternalBuffer(
                    "SurfaceCacheCards",
                    renderer.m_surfaceCacheAtlas.getCardsGpuBuffer(),
                    gp::rhi::sync::ResourceAccess::SRVCompute,
                    gp::rhi::sync::ResourceAccess::SRVCompute
                );
                surfaceCacheCardCount = totalCards;

                const rhi::view::ViewDesc scTexUavDesc = rhi::view::ViewDesc::createTextureUAV()
                                                             .setDimension(rhi::resource::TextureDimension::Texture2D)
                                                             .setMipLevel(0u)
                                                             .asViewDesc();

                // Budgeted surface-card capture passes for newly allocated / dirty cards.
                if (!captureJobs.isEmpty() && renderer.m_surfaceCacheCapturePipeline.isValid() &&
                    settings.shaders.surfaceCacheCaptureCS.isValid())
                {
                    // 1. Clear the tiles: a texel no triangle covers stays empty (`albedo.a = 0`, back-face depth).
                    for (const SurfaceCacheCaptureJob& job: captureJobs)
                    {
                        SurfaceCacheCaptureParams capParams{};
                        capParams.globals.tileRect[0] = job.pageOriginX;
                        capParams.globals.tileRect[1] = job.pageOriginY;
                        capParams.globals.tileRect[2] = job.resolution;
                        capParams.globals.tileRect[3] = job.resolution;
                        capParams.globals.surfaceNormal[1] = 1.0f;
                        capParams.globals.surfaceNormal[3] = 1.0f;
                        capParams.gOutAlbedoAtlas = builder.createUAV(scAlbedo, scTexUavDesc);
                        capParams.gOutNormalAtlas = builder.createUAV(scNormal, scTexUavDesc);
                        capParams.gOutEmissiveAtlas = builder.createUAV(scEmissive, scTexUavDesc);
                        capParams.gOutDepthAtlas = builder.createUAV(scDepth, scTexUavDesc);
                        static_cast<void>(gp::rdg::addComputePass(
                            builder,
                            "SurfaceCacheTileClear",
                            capParams,
                            gp::rdg::RDGComputeShader{ passResources.shaders,
                                                       passResources.pipelines,
                                                       settings.shaders.surfaceCacheCaptureCS,
                                                       renderer.m_surfaceCacheCapturePipeline },
                            gp::rdg::RDGGroupCount{
                              getGroupCount(job.resolution, 8u), getGroupCount(job.resolution, 8u), 1u }
                        ));
                    }

                    // 2. Rasterize each owner's mesh and materials into its tile.
                    SurfaceCacheCardPassInputs cardInputs{};
                    cardInputs.jobs =
                        gp::ConstVectorView<SurfaceCacheCaptureJob>(captureJobs.data(), captureJobs.size());
                    cardInputs.cards = renderer.m_surfaceCacheAtlas.getCardsGpuData();
                    if (const GiSceneData* const giSceneData = renderer.m_giSceneExtension.getSceneData();
                        giSceneData != nullptr)
                    {
                        cardInputs.instances = giSceneData->getTrackedInstances();
                    }
                    cardInputs.targets[0] = scAlbedo;
                    cardInputs.targets[1] = scNormal;
                    cardInputs.targets[2] = scEmissive;
                    cardInputs.targets[3] = scDepth;
                    cardInputs.atlasWidth = scDesc.atlasWidth;
                    cardInputs.atlasHeight = scDesc.atlasHeight;
                    cardInputs.vertexShader = settings.shaders.surfaceCacheCardVS;
                    cardInputs.pixelShader = cardProgram.shader;
                    cardInputs.pipeline = cardProgram.pipeline;
                    cardInputs.materialSampler = renderer.m_materialSampler.get();
                    addSurfaceCacheCardPass(builder, viewData, culling, cardInputs);
                }

                // P5.5: Card direct lighting + multi-bounce radiosity + final combine over all resident cards.
                if (globalSdfVolume.isValid() && renderer.m_surfaceCacheDirectLightingPipeline.isValid() &&
                    renderer.m_surfaceCacheRadiosityPipeline.isValid() &&
                    renderer.m_surfaceCacheCombinePipeline.isValid() &&
                    settings.shaders.surfaceCacheDirectLightingCS.isValid() &&
                    settings.shaders.surfaceCacheRadiosityCS.isValid() &&
                    settings.shaders.surfaceCacheCombineCS.isValid())
                {
                    const gp::UInt32 tileGroups = getGroupCount(scDesc.pageSize, 8u);
                    const gp::rdg::RDGSRVHandle cardsSrv = builder.createSRV(
                        surfaceCacheCardsBuf, makeStructuredBufferSRVDesc(sizeof(SurfaceCacheCardGpu), totalCards)
                    );

                    // 1. Radiosity pass reads previous-frame `FinalLighting` before direct lighting overwrites it.
                    SurfaceCacheRadiosityParams radParams{};
                    radParams.globals.atlasAndCardParams[0] = scDesc.atlasWidth;
                    radParams.globals.atlasAndCardParams[1] = scDesc.atlasHeight;
                    radParams.globals.atlasAndCardParams[2] = scDesc.pageSize;
                    radParams.globals.atlasAndCardParams[3] = totalCards;
                    radParams.globals.traceAndBounceParams[0] = 4u;
                    radParams.globals.traceAndBounceParams[1] = 24u;
                    radParams.globals.traceAndBounceParams[2] = frameIndex;
                    radParams.globals.traceAndBounceParams[3] = globalSdfLevelCount;
                    radParams.globals.skyRadianceAndRayBias[0] = skyRadiance[0];
                    radParams.globals.skyRadianceAndRayBias[1] = skyRadiance[1];
                    radParams.globals.skyRadianceAndRayBias[2] = skyRadiance[2];
                    radParams.globals.skyRadianceAndRayBias[3] = 0.10f;
                    radParams.globals.maxTraceDistAndClamp[0] = 24.0f;
                    radParams.globals.maxTraceDistAndClamp[1] = maxRayRadiance;
                    for (gp::UInt32 lv = 0u; lv < globalSdfLevelCount; ++lv)
                    {
                        radParams.globals.levels[lv] = globalSdfLevels[lv];
                    }
                    radParams.gCards = cardsSrv;
                    radParams.gAlbedoAtlas = scAlbedo;
                    radParams.gNormalAtlas = scNormal;
                    radParams.gDepthAtlas = scDepth;
                    radParams.gPrevFinalLighting = surfaceCacheFinalTex;
                    radParams.gGlobalSdfVolume = globalSdfVolume;
                    radParams.gLinearWrapSampler = renderer.m_materialSampler.get();
                    radParams.gLinearClampSampler = renderer.m_clampLinearSampler.get();
                    radParams.gOutIndirectLighting = builder.createUAV(scIndirect, scTexUavDesc);

                    static_cast<void>(gp::rdg::addComputePass(
                        builder,
                        "SurfaceCacheRadiosity",
                        radParams,
                        gp::rdg::RDGComputeShader{ passResources.shaders,
                                                   passResources.pipelines,
                                                   settings.shaders.surfaceCacheRadiosityCS,
                                                   renderer.m_surfaceCacheRadiosityPipeline },
                        gp::rdg::RDGGroupCount{ tileGroups, tileGroups, totalCards },
                        gp::rdg::RDGPassFlags::AsyncCompute
                    ));

                    // 2. Direct lighting pass (Global-SDF shadowed sun + sky).
                    SurfaceCacheDirectLightingParams dlParams{};
                    dlParams.globals.atlasAndCardParams[0] = scDesc.atlasWidth;
                    dlParams.globals.atlasAndCardParams[1] = scDesc.atlasHeight;
                    dlParams.globals.atlasAndCardParams[2] = scDesc.pageSize;
                    dlParams.globals.atlasAndCardParams[3] = totalCards;
                    dlParams.globals.sdfParams[0] = globalSdfLevelCount;
                    dlParams.globals.sdfParams[1] = 24u;
                    dlParams.globals.lightDirectionAndShadowBias[0] = view.sunDirection[0];
                    dlParams.globals.lightDirectionAndShadowBias[1] = view.sunDirection[1];
                    dlParams.globals.lightDirectionAndShadowBias[2] = view.sunDirection[2];
                    dlParams.globals.lightDirectionAndShadowBias[3] = 0.10f;
                    for (gp::UInt32 c = 0u; c < 3u; ++c)
                    {
                        dlParams.globals.lightRadianceAndMaxDist[c] = view.sunIrradiance[c];
                        dlParams.globals.skyRadianceAndShadowMode[c] = skyRadiance[c] * 0.55f;
                    }
                    dlParams.globals.lightRadianceAndMaxDist[3] = 32.0f;
                    dlParams.globals.skyRadianceAndShadowMode[3] = 0.0f;
                    for (gp::UInt32 lv = 0u; lv < globalSdfLevelCount; ++lv)
                    {
                        dlParams.globals.levels[lv] = globalSdfLevels[lv];
                    }
                    dlParams.gCards = cardsSrv;
                    dlParams.gAlbedoAtlas = scAlbedo;
                    dlParams.gNormalAtlas = scNormal;
                    dlParams.gEmissiveAtlas = scEmissive;
                    dlParams.gDepthAtlas = scDepth;
                    dlParams.gGlobalSdfVolume = globalSdfVolume;
                    dlParams.gLinearWrapSampler = renderer.m_materialSampler.get();
                    dlParams.gOutDirectLighting = builder.createUAV(scDirect, scTexUavDesc);
                    dlParams.gOutFinalLighting = builder.createUAV(surfaceCacheFinalTex, scTexUavDesc);
                    dlParams.gEnergyLut = viewData.energyLut;
                    dlParams.gLinearClampSampler = renderer.m_clampLinearSampler.get();

                    static_cast<void>(gp::rdg::addComputePass(
                        builder,
                        "SurfaceCacheDirectLighting",
                        dlParams,
                        gp::rdg::RDGComputeShader{ passResources.shaders,
                                                   passResources.pipelines,
                                                   settings.shaders.surfaceCacheDirectLightingCS,
                                                   renderer.m_surfaceCacheDirectLightingPipeline },
                        gp::rdg::RDGGroupCount{ tileGroups, tileGroups, totalCards },
                        gp::rdg::RDGPassFlags::AsyncCompute
                    ));

                    // 3. Combine Direct + Indirect + Emissive -> FinalLighting.
                    SurfaceCacheCombineParams combParams{};
                    combParams.globals.atlasAndCardParams[0] = scDesc.atlasWidth;
                    combParams.globals.atlasAndCardParams[1] = scDesc.atlasHeight;
                    combParams.globals.atlasAndCardParams[2] = scDesc.pageSize;
                    combParams.globals.atlasAndCardParams[3] = totalCards;
                    combParams.gCards = cardsSrv;
                    combParams.gDirectLighting = scDirect;
                    combParams.gIndirectLighting = scIndirect;
                    combParams.gEmissiveAtlas = scEmissive;
                    combParams.gOutFinalLighting = builder.createUAV(surfaceCacheFinalTex, scTexUavDesc);

                    static_cast<void>(gp::rdg::addComputePass(
                        builder,
                        "SurfaceCacheCombine",
                        combParams,
                        gp::rdg::RDGComputeShader{ passResources.shaders,
                                                   passResources.pipelines,
                                                   settings.shaders.surfaceCacheCombineCS,
                                                   renderer.m_surfaceCacheCombinePipeline },
                        gp::rdg::RDGGroupCount{ tileGroups, tileGroups, totalCards },
                        gp::rdg::RDGPassFlags::AsyncCompute
                    ));
                }
            }
        }

        // 2c. P6.2 World Radiance Cache update.
        if (settings.shaders.radianceCacheTraceCS.isValid())
        {
            renderer.m_radianceCache.update(cameraPos, frameIndex);
            RadianceCacheUpdateInputs rcInputs{};
            gp::memory::copyMemory(rcInputs.skyRadiance, skyRadiance, sizeof(rcInputs.skyRadiance));
            gp::memory::copyMemory(rcInputs.groundRadiance, groundRadiance, sizeof(rcInputs.groundRadiance));
            rcInputs.traceShader = { passResources.shaders,
                                     passResources.pipelines,
                                     settings.shaders.radianceCacheTraceCS,
                                     renderer.m_radianceCacheTracePipeline };
            rcData = addRadianceCacheUpdatePass(builder, renderer.m_radianceCache, rcInputs);
        }
    }

    // Rays that hit geometry sample local lights and emissive meshes there.
    GiRayLights rayLights{};
    if (useHwrt && renderer.m_gpuScene != nullptr)
    {
        const RasterLightCounts lightCounts = countRasterLights(view.analyticLights);
        rayLights.lights = lightsBuffer;
        // The procedural sky's capture shows the sun's disk, and surfaces get the sun as a light already.
        if (viewData.sky.atmosphere.isEnabled != 0u)
        {
            rayLights.sky = skyIBL;
        }
        rayLights.firstLocalLight = lightCounts.directionalCount;
        rayLights.localLightCount = totalLightCount - gp::math::min(totalLightCount, lightCounts.directionalCount);
        addGiEmissiveDrawsPass(builder, *renderer.m_gpuScene, renderer.m_giEmissiveDraws, rayLights);
    }

    // 3. P6.1: Adaptive screen-probe gather (Place -> Trace -> SpatialFilter -> Interpolate + Temporal).
    ScreenProbeGatherInputs spInputs{};
    spInputs.sceneDepth = sceneDepth;
    spInputs.worldNormal = gbufferB;
    spInputs.metallicRoughness = gbufferC;
    spInputs.sceneColorPrev = prevSceneColor;
    spInputs.velocity = velocityBuffer;
    spInputs.prevSceneDepth = prevSceneDepth;
    spInputs.viewProj = viewData.jitteredViewProj;
    spInputs.invViewProj = viewData.invJitteredViewProj;
    spInputs.prevViewProj = view.prevViewProjection;
    spInputs.hasPrevViewProj = view.hasPrevViewProjection;
    spInputs.sunDirection[0] = view.sunDirection[0];
    spInputs.sunDirection[1] = view.sunDirection[1];
    spInputs.sunDirection[2] = view.sunDirection[2];
    gp::memory::copyMemory(spInputs.sunIrradiance, view.sunIrradiance, sizeof(spInputs.sunIrradiance));
    spInputs.prevInvPreExposure = prevInvPreExposure;
    spInputs.maxRayRadiance = maxRayRadiance;
    gp::memory::copyMemory(spInputs.skyRadiance, skyRadiance, sizeof(spInputs.skyRadiance));
    spInputs.width = width;
    spInputs.height = height;
    spInputs.frameIndex = frameIndex;
    const bool useProbeHwrt = useHwrt && settings.shaders.screenProbeTraceHwrtCS.isValid();
    spInputs.stochasticTileBitmask = feData.isValid() ? feData.tileBitmask : gp::rdg::RDGBufferHandle{};
    spInputs.stochasticTileCountX = feData.isValid() ? feData.tileCountX : 0u;
    spInputs.stochasticTileCountY = feData.isValid() ? feData.tileCountY : 0u;
    spInputs.globalSdfAtlas = globalSdfVolume;
    spInputs.sdfLevelCount = globalSdfLevelCount;
    for (gp::UInt32 lv = 0u; lv < globalSdfLevelCount; ++lv)
    {
        spInputs.sdfLevels[lv] = globalSdfLevels[lv];
    }
    spInputs.surfaceCacheCards = surfaceCacheCardsBuf;
    spInputs.surfaceCacheAtlas = surfaceCacheFinalTex;
    spInputs.rayLights = rayLights;
    spInputs.surfaceCacheCardCount = surfaceCacheCardCount;
    spInputs.linearWrapSampler = renderer.m_materialSampler.get();
    spInputs.radianceCacheAtlas = rcData.isValid() ? rcData.probeRadianceAtlas : gp::rdg::RDGTextureHandle{};
    spInputs.radianceCacheParams = rcData.gpuParams;
    spInputs.hasRadianceCache = rcData.isValid();
    spInputs.instanceData = useProbeHwrt ? instanceDataBuf : gp::rdg::RDGBufferHandle{};
    spInputs.worldFromLocal = useProbeHwrt ? worldFromLocalBuf : gp::rdg::RDGBufferHandle{};
    spInputs.materialTable = useProbeHwrt ? culling.materialTable : gp::rdg::RDGBufferHandle{};
    spInputs.linearClampSampler = renderer.m_clampLinearSampler.get();
    spInputs.geometryPool = geometryPoolBda;
    spInputs.instanceCapacity = culling.gpuSceneCapacity;
    spInputs.materialCapacity = culling.materialTableCapacity;
    spInputs.tlasIndex = useProbeHwrt ? tlasIndex : 0xFFFFFFFFu;
    spInputs.placeShader = { passResources.shaders,
                             passResources.pipelines,
                             settings.shaders.screenProbePlaceCS,
                             renderer.m_screenProbePlacePipeline };
    spInputs.traceShader = useProbeHwrt ? gp::rdg::RDGComputeShader{ passResources.shaders,
                                                                     passResources.pipelines,
                                                                     settings.shaders.screenProbeTraceHwrtCS,
                                                                     renderer.m_screenProbeTraceHwrtPipeline }
                                        : gp::rdg::RDGComputeShader{ passResources.shaders,
                                                                     passResources.pipelines,
                                                                     settings.shaders.screenProbeTraceCS,
                                                                     renderer.m_screenProbeTracePipeline };
    spInputs.filterShader = { passResources.shaders,
                              passResources.pipelines,
                              settings.shaders.screenProbeFilterCS,
                              renderer.m_screenProbeFilterPipeline };
    spInputs.interpolateShader = { passResources.shaders,
                                   passResources.pipelines,
                                   settings.shaders.screenProbeInterpolateCS,
                                   renderer.m_screenProbeInterpolatePipeline };
    const ScreenProbeFrameData probeData = addScreenProbeGatherPasses(builder, renderer.m_screenProbeHistory, spInputs);

    // 4. P6.3: Mirror & GGX glossy reflections + spatiotemporal denoiser.
    GiReflectionsFrameData reflData{};
    if (settings.shaders.giReflectionTraceCS.isValid() && settings.shaders.giReflectionDenoiseCS.isValid())
    {
        GiReflectionsInputs reflInputs{};
        reflInputs.sceneDepth = sceneDepth;
        reflInputs.worldNormal = gbufferB;
        reflInputs.metallicRoughness = gbufferC;
        reflInputs.sceneColorPrev = prevSceneColor;
        reflInputs.velocity = velocityBuffer;
        reflInputs.prevSceneDepth = prevSceneDepth;
        reflInputs.viewProj = viewData.jitteredViewProj;
        reflInputs.invViewProj = viewData.invJitteredViewProj;
        reflInputs.prevViewProj = view.prevViewProjection;
        reflInputs.hasPrevViewProj = view.hasPrevViewProjection;
        reflInputs.sunDirection[0] = view.sunDirection[0];
        reflInputs.sunDirection[1] = view.sunDirection[1];
        reflInputs.sunDirection[2] = view.sunDirection[2];
        gp::memory::copyMemory(reflInputs.sunIrradiance, view.sunIrradiance, sizeof(reflInputs.sunIrradiance));
        reflInputs.prevInvPreExposure = prevInvPreExposure;
        reflInputs.maxRayRadiance = maxRayRadiance;
        gp::memory::copyMemory(reflInputs.skyRadiance, skyRadiance, sizeof(reflInputs.skyRadiance));
        gp::memory::copyMemory(reflInputs.groundRadiance, groundRadiance, sizeof(reflInputs.groundRadiance));
        reflInputs.cameraPosition = cameraPos;
        reflInputs.width = width;
        reflInputs.height = height;
        reflInputs.frameIndex = frameIndex;
        const bool useReflHwrt = useHwrt && settings.shaders.giReflectionTraceHwrtCS.isValid();
        reflInputs.maxRoughness = settings.giReflectionMaxRoughness;
        reflInputs.stochasticTileBitmask = feData.isValid() ? feData.tileBitmask : gp::rdg::RDGBufferHandle{};
        reflInputs.stochasticTileCountX = feData.isValid() ? feData.tileCountX : 0u;
        reflInputs.stochasticTileCountY = feData.isValid() ? feData.tileCountY : 0u;
        reflInputs.globalSdfAtlas = globalSdfVolume;
        reflInputs.sdfLevelCount = globalSdfLevelCount;
        for (gp::UInt32 lv = 0u; lv < globalSdfLevelCount; ++lv)
        {
            reflInputs.sdfLevels[lv] = globalSdfLevels[lv];
        }
        reflInputs.surfaceCacheCards = surfaceCacheCardsBuf;
        reflInputs.surfaceCacheAtlas = surfaceCacheFinalTex;
        reflInputs.rayLights = rayLights;
        reflInputs.surfaceCacheCardCount = surfaceCacheCardCount;
        reflInputs.linearWrapSampler = renderer.m_materialSampler.get();
        reflInputs.instanceData = useReflHwrt ? instanceDataBuf : gp::rdg::RDGBufferHandle{};
        reflInputs.worldFromLocal = useReflHwrt ? worldFromLocalBuf : gp::rdg::RDGBufferHandle{};
        reflInputs.materialTable = useReflHwrt ? culling.materialTable : gp::rdg::RDGBufferHandle{};
        reflInputs.linearClampSampler = renderer.m_clampLinearSampler.get();
        reflInputs.geometryPool = geometryPoolBda;
        reflInputs.instanceCapacity = culling.gpuSceneCapacity;
        reflInputs.materialCapacity = culling.materialTableCapacity;
        reflInputs.tlasIndex = useReflHwrt ? tlasIndex : 0xFFFFFFFFu;
        reflInputs.traceShader = useReflHwrt ? gp::rdg::RDGComputeShader{ passResources.shaders,
                                                                          passResources.pipelines,
                                                                          settings.shaders.giReflectionTraceHwrtCS,
                                                                          renderer.m_giReflectionTraceHwrtPipeline }
                                             : gp::rdg::RDGComputeShader{ passResources.shaders,
                                                                          passResources.pipelines,
                                                                          settings.shaders.giReflectionTraceCS,
                                                                          renderer.m_giReflectionTracePipeline };
        reflInputs.denoiseShader = { passResources.shaders,
                                     passResources.pipelines,
                                     settings.shaders.giReflectionDenoiseCS,
                                     renderer.m_giReflectionDenoisePipeline };
        reflData = addGiReflectionsPasses(builder, renderer.m_giReflectionsHistory, reflInputs);
    }

    // 5. P6.4: Froxel SH2 translucency GI volume lit from the world radiance cache (publishes
    //    `TranslucencyVolumeFrameData` to the RDG blackboard for P9.2 Volumetric Fog & P11.1 Forward Translucency).
    if (rcData.isValid() && settings.shaders.translucencyVolumeInjectCS.isValid())
    {
        TranslucencyVolumeInputs volInputs{};
        volInputs.radianceCache = rcData;
        volInputs.invViewProj = viewData.invJitteredViewProj;
        volInputs.frameIndex = frameIndex;
        volInputs.injectShader = { passResources.shaders,
                                   passResources.pipelines,
                                   settings.shaders.translucencyVolumeInjectCS,
                                   renderer.m_translucencyVolumeInjectPipeline };
        const TranslucencyVolumeFrameData volData = addTranslucencyVolumePass(builder, volInputs);
        static_cast<void>(volData);
    }

    // 6. P6.5: Stochastic shadowed many-lights (fixed per-pixel cost for 1,000+ lights).
    StochasticManyLightsFrameData manyLightsData{};
    // A zero blend discards the result in the composite, so the passes would be pure cost.
    if (settings.enableStochasticManyLights && settings.stochasticManyLightsBlend > 0.0f && lightsBuffer.isValid() &&
        totalLightCount > 0u && settings.shaders.stochasticLightsSampleCS.isValid() &&
        settings.shaders.stochasticLightsTraceCS.isValid() && settings.shaders.stochasticLightsDenoiseCS.isValid())
    {
        const bool useLightsHwrt = useHwrt && settings.shaders.stochasticLightsTraceHwrtCS.isValid();
        StochasticManyLightsInputs mlInputs{};
        mlInputs.sceneDepth = sceneDepth;
        mlInputs.gbufferAlbedo = gbufferA;
        mlInputs.gbufferNormal = gbufferB;
        mlInputs.gbufferMatParams = gbufferC;
        mlInputs.velocity = velocityBuffer;
        mlInputs.prevSceneDepth = prevSceneDepth;
        mlInputs.materialAov = builder.getBlackboard().get<SceneTextures>().materialAov;
        mlInputs.materialTable = culling.materialTable;
        mlInputs.materialCapacity = culling.materialTableCapacity;
        mlInputs.energyLut = viewData.energyLut;
        mlInputs.linearClampSampler = renderer.m_clampLinearSampler.get();
        mlInputs.lightsBuffer = lightsBuffer;
        mlInputs.lightCount = totalLightCount;
        mlInputs.stochasticTileBitmask = feData.isValid() ? feData.tileBitmask : gp::rdg::RDGBufferHandle{};
        mlInputs.stochasticTileCountX = feData.isValid() ? feData.tileCountX : 0u;
        mlInputs.stochasticTileCountY = feData.isValid() ? feData.tileCountY : 0u;
        mlInputs.viewProj = viewData.jitteredViewProj;
        mlInputs.invViewProj = viewData.invJitteredViewProj;
        mlInputs.prevViewProj = view.prevViewProjection;
        mlInputs.hasPrevViewProj = view.hasPrevViewProjection;
        mlInputs.cameraPosition = cameraPos;
        mlInputs.width = width;
        mlInputs.height = height;
        mlInputs.frameIndex = frameIndex;
        mlInputs.tlasIndex = useLightsHwrt ? tlasIndex : 0xFFFFFFFFu;
        mlInputs.sampleShader = { passResources.shaders,
                                  passResources.pipelines,
                                  settings.shaders.stochasticLightsSampleCS,
                                  renderer.m_stochasticLightsSamplePipeline };
        mlInputs.traceShader = useLightsHwrt ? gp::rdg::RDGComputeShader{ passResources.shaders,
                                                                          passResources.pipelines,
                                                                          settings.shaders.stochasticLightsTraceHwrtCS,
                                                                          renderer.m_stochasticLightsTraceHwrtPipeline }
                                             : gp::rdg::RDGComputeShader{ passResources.shaders,
                                                                          passResources.pipelines,
                                                                          settings.shaders.stochasticLightsTraceCS,
                                                                          renderer.m_stochasticLightsTracePipeline };
        mlInputs.denoiseShader = { passResources.shaders,
                                   passResources.pipelines,
                                   settings.shaders.stochasticLightsDenoiseCS,
                                   renderer.m_stochasticLightsDenoisePipeline };
        manyLightsData = addStochasticManyLightsPasses(builder, renderer.m_stochasticManyLightsHistory, mlInputs);
    }

    // 7. Composite Dynamic GI diffuse + mirror/glossy reflections into SceneColorHDR.
    if (probeData.isValid())
    {
        DynamicGiCompositeParams comp{};
        rendercore::toGpuColumnMajor(viewData.invJitteredViewProj, comp.globals.invViewProj);
        comp.globals.cameraPosAndAmbient[0] = cameraPos.x;
        comp.globals.cameraPosAndAmbient[1] = cameraPos.y;
        comp.globals.cameraPosAndAmbient[2] = cameraPos.z;
        comp.globals.iblAndWeights[1] = settings.giDiffuseIntensity;
        comp.globals.iblAndWeights[2] = settings.giReflectionIntensity;
        comp.globals.iblAndWeights[3] = settings.enableStochasticManyLights ? settings.stochasticManyLightsBlend : 0.0f;
        comp.globals.targetSizeAndFlags[0] = width;
        comp.globals.targetSizeAndFlags[1] = height;
        comp.globals.targetSizeAndFlags[2] = reflData.isValid() ? 1u : 0u;
        comp.globals.targetSizeAndFlags[3] = manyLightsData.isValid() ? 1u : 0u;
        comp.globals.reflParams[0] = settings.giReflectionMaxRoughness;
        comp.globals.reflParams[1] = viewData.preExposure;

        comp.gSceneDepth = sceneDepth;
        comp.gGBufferA = gbufferA;
        comp.gGBufferB = gbufferB;
        comp.gGBufferC = gbufferC;
        comp.gBentNormalAO = bentNormalAo;
        comp.gEnergyLut = viewData.energyLut;
        comp.gMaterialTable = builder.createSRV(
            culling.materialTable,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity)
        );
        comp.gAovMaterial = builder.getBlackboard().get<SceneTextures>().materialAov;
        comp.gLinearClampSampler = renderer.m_clampLinearSampler.get();
        comp.gScreenProbeDiffuseGI = probeData.indirectDiffuse;
        comp.gRoughSpecular = probeData.roughSpecular;
        comp.gGiReflections = reflData.isValid() ? reflData.denoisedReflections : probeData.indirectDiffuse;
        comp.gStochasticDirectLighting =
            manyLightsData.isValid() ? manyLightsData.directLighting : probeData.indirectDiffuse;
        comp.gSceneColorHDR = builder.createUAV(
            sceneColorHDR,
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture2D)
                .setMipLevel(0u)
                .asViewDesc()
        );

        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "DynamicGiComposite",
            comp,
            gp::rdg::RDGComputeShader{ passResources.shaders,
                                       passResources.pipelines,
                                       settings.shaders.dynamicGiCompositeCS,
                                       renderer.m_dynamicGiCompositePipeline },
            gp::rdg::RDGGroupCount{ getGroupCount(width, 8u), getGroupCount(height, 8u), 1u }
        ));
    }

    // Extract composited HDR color and depth for next frame's multi-bounce screen-space traces and advance histories.
    builder.queueTextureExtraction(
        sceneColorHDR, &renderer.m_pendingGiPrevSceneColor, gp::rhi::sync::ResourceAccess::SRVCompute
    );
    builder.queueTextureExtraction(
        sceneDepth, &renderer.m_pendingGiPrevSceneDepth, gp::rhi::sync::ResourceAccess::SRVCompute
    );
    renderer.m_giPrevSceneColorWidth = width;
    renderer.m_giPrevSceneColorHeight = height;
    renderer.m_stochasticFrontEndHistory.advanceFrame();
    renderer.m_screenProbeHistory.advanceFrame();
    renderer.m_giReflectionsHistory.advanceFrame();
    renderer.m_stochasticManyLightsHistory.advanceFrame();
}

}   // namespace gp::renderer::deferred
