// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "deferred/DeferredRendererShaderManifest.hpp"
#include "device/RHIGlobals.hpp"

namespace gp::renderer
{

namespace
{

using gp::rhi::shader::ShaderFrequency;
using Shaders = DeferredRendererShaders;
using Requirement = DeferredShaderRequirement;

/// @brief The renderer's shaders, in the order hosts register them.
constexpr DeferredRendererShaderEntry kManifest[] = {
    { &Shaders::depthPrePassVS, "deferred/DepthPrePass.hlsl", "mainVS", ShaderFrequency::Vertex },
    { &Shaders::depthPrePassPS, "deferred/DepthPrePass.hlsl", "mainPS", ShaderFrequency::Pixel },
    { &Shaders::gbufferVS, "deferred/GBuffer.hlsl", "mainVS", ShaderFrequency::Vertex },
    { &Shaders::gbufferPS, "deferred/GBuffer.hlsl", "mainPS", ShaderFrequency::Pixel },
    { &Shaders::velocityVS, "deferred/Velocity.hlsl", "mainVS", ShaderFrequency::Vertex },
    { &Shaders::velocityPS, "deferred/Velocity.hlsl", "mainPS", ShaderFrequency::Pixel },
    { &Shaders::skyIBLCS, "lighting/SkyIBL.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::buildEnergyLutCS, "materials/BuildEnergyLut.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::lightGridCountCS, "lighting/LightGridBuild.hlsl", "countCS", ShaderFrequency::Compute },
    { &Shaders::lightGridPrefixSumCS, "lighting/LightGridBuild.hlsl", "prefixSumCS", ShaderFrequency::Compute },
    { &Shaders::lightGridScatterCS, "lighting/LightGridBuild.hlsl", "scatterCS", ShaderFrequency::Compute },
    { &Shaders::bentNormalAoCS, "gi/probes/ScreenSpaceBentNormalAO.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::lightingCS, "lighting/DeferredLighting.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::taaCS, "postprocess/TAA.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::histogramCS, "postprocess/LuminanceHistogram.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::autoExposureCS, "postprocess/AutoExposure.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::bloomDownsampleCS, "postprocess/Bloom.hlsl", "downsampleCS", ShaderFrequency::Compute },
    { &Shaders::bloomUpsampleCS, "postprocess/Bloom.hlsl", "upsampleCS", ShaderFrequency::Compute },
    { &Shaders::buildHzbCS, "culling/BuildHZB.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::sceneScatterUploadCS, "scene/SceneScatterUpload.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::gpuTlsfCopyCS, "transfer/GpuTlsfCopy.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::clusterStreamOutCS, "virtualgeometry/ClusterStreamOut.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::skinVerticesCS, "skinning/SkinVertices.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::spatialHashCullCS, "culling/SpatialHashCull.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::instanceCullCS, "culling/InstanceCull.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::clusterCullCS, "virtualgeometry/ClusterCull.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::clusterDagSeedCS,
     "virtualgeometry/ClusterDagTraverse.hlsl", "seedCS",
     ShaderFrequency::Compute,
     false, "GP_DAG_ENTRY_SEED" },
    { &Shaders::clusterDagSeedCullCS, "virtualgeometry/ClusterDagSeedCull.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::clusterDagTraverseCS,
     "virtualgeometry/ClusterDagTraverse.hlsl", "traverseNodeCS",
     ShaderFrequency::Compute },
    { &Shaders::clusterDagRetestClustersCS,
     "virtualgeometry/ClusterDagTraverse.hlsl", "retestOccludedClustersCS",
     ShaderFrequency::Compute,
     false, "GP_DAG_ENTRY_RETEST_CLUSTERS" },
    { &Shaders::clusterGeometryVS, "virtualgeometry/ClusterGeometry.hlsl", "mainVS", ShaderFrequency::Vertex },
    { &Shaders::clusterVelocityVS, "virtualgeometry/ClusterVelocity.hlsl", "mainVS", ShaderFrequency::Vertex },
    { &Shaders::visBufferVS, "visbuffer/VisBufferRaster.hlsl", "mainVS", ShaderFrequency::Vertex },
    { &Shaders::visBufferPS, "visbuffer/VisBufferRaster.hlsl", "mainPS", ShaderFrequency::Pixel },
    { &Shaders::visBufferOpaquePS, "visbuffer/VisBufferRaster.hlsl", "mainPSOpaque", ShaderFrequency::Pixel },
    { &Shaders::rasterBinPrepareCS,
     "virtualgeometry/raster/RasterBinBuild.hlsl", "prepareCS",
     ShaderFrequency::Compute,
     false, "GP_RASTER_BIN_ENTRY_PREPARE" },
    { &Shaders::rasterBinHwCS, "virtualgeometry/raster/RasterBinBuild.hlsl", "binHwCS", ShaderFrequency::Compute },
    { &Shaders::rasterBinSwCS,
     "virtualgeometry/raster/RasterBinBuild.hlsl", "binSwCS",
     ShaderFrequency::Compute,
     false, "GP_RASTER_BIN_ENTRY_SW" },
    { &Shaders::visTileClearCS, "visbuffer/VisBufferTileClassify.hlsl", "clearCS", ShaderFrequency::Compute, true },
    { &Shaders::visTileClassifyCS, "visbuffer/VisBufferTileClassify.hlsl", "mainCS", ShaderFrequency::Compute, true },
    { &Shaders::visBufferShadeCS, "visbuffer/VisBufferShade.hlsl", "mainCS", ShaderFrequency::Compute, true },
    { &Shaders::shadingBinCountCS,
     "visbuffer/shading/ShadingBinBuild.hlsl", "countCS",
     ShaderFrequency::Compute,
     true },
    { &Shaders::shadingBinReserveCS,
     "visbuffer/shading/ShadingBinBuild.hlsl", "reserveCS",
     ShaderFrequency::Compute,
     true, "GP_SHADING_BIN_ENTRY_RESERVE" },
    { &Shaders::shadingBinScatterCS,
     "visbuffer/shading/ShadingBinBuild.hlsl", "scatterCS",
     ShaderFrequency::Compute,
     true, "GP_SHADING_BIN_ENTRY_SCATTER" },
    { &Shaders::visBufferShadeBinCS,
     "visbuffer/shading/VisBufferShadeBin.hlsl", "mainCS",
     ShaderFrequency::Compute,
     true },
    { &Shaders::swRasterClearCS,
     "virtualgeometry/raster/MicropolyRaster.hlsl", "clearCS",
     ShaderFrequency::Compute,
     true, nullptr,
     Requirement::BufferAtomicInt64 },
    { &Shaders::swRasterCS,
     "virtualgeometry/raster/MicropolyRaster.hlsl", "mainCS",
     ShaderFrequency::Compute,
     true, nullptr,
     Requirement::BufferAtomicInt64 },
    { &Shaders::visBufferDepthExportCS,
     "visbuffer/VisBufferDepthExport.hlsl", "mainCS",
     ShaderFrequency::Compute,
     true, nullptr,
     Requirement::BufferAtomicInt64 },
    { &Shaders::clusterGeometryMS,
     "virtualgeometry/ClusterGeometry.hlsl", "mainMS",
     ShaderFrequency::Mesh,
     true, nullptr,
     Requirement::MeshShaders },
    { &Shaders::clusterVelocityMS,
     "virtualgeometry/ClusterVelocity.hlsl", "mainMS",
     ShaderFrequency::Mesh,
     true, nullptr,
     Requirement::MeshShaders },
    { &Shaders::visBufferMS,
     "visbuffer/VisBufferRaster.hlsl", "mainMS",
     ShaderFrequency::Mesh,
     true, nullptr,
     Requirement::MeshShaders },
    { &Shaders::visBufferMeshPS,
     "visbuffer/VisBufferRaster.hlsl", "mainPSMesh",
     ShaderFrequency::Pixel,
     false, nullptr,
     Requirement::MeshShaders },
    { &Shaders::visBufferMeshOpaquePS,
     "visbuffer/VisBufferRaster.hlsl", "mainPSMeshOpaque",
     ShaderFrequency::Pixel,
     false, nullptr,
     Requirement::MeshShaders },
    { &Shaders::pathTraceLiveCS,
     "pathtracing/DeferredPathTrace.hlsl", "mainCS",
     ShaderFrequency::Compute,
     true, nullptr,
     Requirement::InlineRayTracing },
    { &Shaders::tonemapVS, "postprocess/Tonemap.hlsl", "mainVS", ShaderFrequency::Vertex },
    { &Shaders::tonemapPS, "postprocess/Tonemap.hlsl", "mainPS", ShaderFrequency::Pixel },
    { &Shaders::bufferVisualizationPS, "debug/BufferVisualization.hlsl", "mainPS", ShaderFrequency::Pixel },
    { &Shaders::debugInspectPS, "debug/DebugInspect.hlsl", "mainPS", ShaderFrequency::Pixel },
    { &Shaders::vgInspectCS, "debug/virtualgeometry/VirtualGeometryInspect.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::vsmClearRequestedCS,
     "shadows/vsm/VsmMarkPages.hlsl", "clearRequestedCS",
     ShaderFrequency::Compute,
     false, "GP_VSM_ENTRY_CLEAR_REQUESTED" },
    { &Shaders::vsmMarkPagesCS, "shadows/vsm/VsmMarkPages.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::vsmRasterHwVS, "shadows/vsm/VsmPageRasterHw.hlsl", "mainVS", ShaderFrequency::Vertex },
    { &Shaders::vsmRasterHwPS, "shadows/vsm/VsmPageRasterHw.hlsl", "mainPS", ShaderFrequency::Pixel },
    { &Shaders::vsmRasterSwCS, "shadows/vsm/VsmRasterShadow.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::vsmPageHzbCS, "shadows/vsm/VsmPageHzb.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::vsmCacheInvalidateCS, "shadows/vsm/VsmCacheInvalidation.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::vsmProjectCS, "shadows/vsm/VsmProjection.hlsl", "mainCS", ShaderFrequency::Compute },
    { &Shaders::vsmPageCommitCS, "shadows/vsm/VsmPageCommit.hlsl", "commitPageCS", ShaderFrequency::Compute },
    { &Shaders::shaderPrintLinesCS, "debug/ShaderPrintDraw.hlsl", "rasterLinesCS", ShaderFrequency::Compute },
    { &Shaders::shaderPrintGlyphsCS, "debug/ShaderPrintDraw.hlsl", "rasterGlyphsCS", ShaderFrequency::Compute },
    { &Shaders::shaderPrintCompositePS, "debug/ShaderPrintDraw.hlsl", "compositePS", ShaderFrequency::Pixel },
    { &Shaders::selectionOutlinePS, "editor/SelectionOutline.hlsl", "mainPS", ShaderFrequency::Pixel },
    { &Shaders::selectionMaskResolvePS, "editor/SelectionOutline.hlsl", "resolvePS", ShaderFrequency::Pixel },
    { &Shaders::globalSdfComposeCS, "gi/sdf/GlobalSdfCompose.hlsl", "composeSlabCS", ShaderFrequency::Compute },
    { &Shaders::surfaceCacheCaptureCS,
     "gi/surfacecache/SurfaceCacheCapture.hlsl", "captureCardCS",
     ShaderFrequency::Compute },
    { &Shaders::surfaceCacheCardVS,
     "gi/surfacecache/SurfaceCacheCardRaster.hlsl", "captureCardVS",
     ShaderFrequency::Vertex },
    { &Shaders::surfaceCacheCardPS,
     "gi/surfacecache/SurfaceCacheCardRaster.hlsl", "captureCardPS",
     ShaderFrequency::Pixel },
    { &Shaders::surfaceCacheDirectLightingCS,
     "gi/surfacecache/SurfaceCacheDirectLighting.hlsl", "directLightingCS",
     ShaderFrequency::Compute },
    { &Shaders::surfaceCacheRadiosityCS,
     "gi/surfacecache/SurfaceCacheRadiosity.hlsl", "traceRadiosityCS",
     ShaderFrequency::Compute },
    { &Shaders::surfaceCacheCombineCS,
     "gi/surfacecache/SurfaceCacheCombine.hlsl", "combineLightingCS",
     ShaderFrequency::Compute },
    { &Shaders::stochasticTileClassifyCS,
     "lighting/stochastic/StochasticTileClassify.hlsl", "classifyAndDownsampleCS",
     ShaderFrequency::Compute },
    { &Shaders::screenProbePlaceCS, "gi/probes/ScreenProbePlace.hlsl", "placeProbesCS", ShaderFrequency::Compute },
    { &Shaders::screenProbeTraceCS, "gi/probes/ScreenProbeTrace.hlsl", "traceProbesCS", ShaderFrequency::Compute },
    { &Shaders::screenProbeTraceHwrtCS,
     "gi/probes/ScreenProbeTrace.hlsl", "traceProbesCS",
     ShaderFrequency::Compute,
     true, "GP_GI_ENABLE_HWRT",
     Requirement::InlineRayTracing },
    { &Shaders::screenProbeFilterCS,
     "gi/probes/ScreenProbeFilter.hlsl", "spatialFilterCS",
     ShaderFrequency::Compute,
     false, "GP_PROBE_ENTRY_SPATIAL_FILTER" },
    { &Shaders::screenProbeInterpolateCS,
     "gi/probes/ScreenProbeFilter.hlsl", "interpolateGiCS",
     ShaderFrequency::Compute },
    { &Shaders::radianceCacheTraceCS,
     "gi/radiancecache/RadianceCacheTrace.hlsl", "traceWorldProbesCS",
     ShaderFrequency::Compute },
    { &Shaders::giReflectionTraceCS,
     "gi/reflections/GiReflectionTrace.hlsl", "traceReflectionsCS",
     ShaderFrequency::Compute },
    { &Shaders::giReflectionTraceHwrtCS,
     "gi/reflections/GiReflectionTrace.hlsl", "traceReflectionsCS",
     ShaderFrequency::Compute,
     true, "GP_GI_ENABLE_HWRT",
     Requirement::InlineRayTracing },
    { &Shaders::giReflectionDenoiseCS,
     "gi/reflections/GiReflectionDenoise.hlsl", "denoiseReflectionsCS",
     ShaderFrequency::Compute },
    { &Shaders::translucencyVolumeInjectCS,
     "gi/translucency/TranslucencyVolumeInject.hlsl", "injectSh2VolumeCS",
     ShaderFrequency::Compute },
    { &Shaders::stochasticLightsSampleCS,
     "lighting/stochastic/StochasticManyLightsSample.hlsl", "sampleLightsCS",
     ShaderFrequency::Compute },
    { &Shaders::stochasticLightsTraceCS,
     "lighting/stochastic/StochasticManyLightsTrace.hlsl", "traceVisibilityCS",
     ShaderFrequency::Compute },
    { &Shaders::stochasticLightsTraceHwrtCS,
     "lighting/stochastic/StochasticManyLightsTrace.hlsl", "traceVisibilityCS",
     ShaderFrequency::Compute,
     true, "GP_GI_ENABLE_HWRT",
     Requirement::InlineRayTracing },
    { &Shaders::stochasticLightsDenoiseCS,
     "lighting/stochastic/StochasticManyLightsDenoise.hlsl", "shadeAndDenoiseCS",
     ShaderFrequency::Compute },
    { &Shaders::dynamicGiCompositeCS, "gi/DynamicGiComposite.hlsl", "mainCS", ShaderFrequency::Compute },
};

}   // namespace

gp::ConstVectorView<DeferredRendererShaderEntry> getDeferredRendererShaderManifest() noexcept
{
    return gp::ConstVectorView<DeferredRendererShaderEntry>(kManifest, sizeof(kManifest) / sizeof(kManifest[0]));
}

bool isShaderRequirementMet(const DeferredShaderRequirement requirement) noexcept
{
    const gp::rhi::RHIGlobals& globals = gp::rhi::getRHIGlobals();
    switch (requirement)
    {
    case DeferredShaderRequirement::None:
        return true;
    case DeferredShaderRequirement::BufferAtomicInt64:
        return globals.supportsBufferAtomicInt64;
    case DeferredShaderRequirement::MeshShaders:
        return globals.supportsMeshShadersTier0;
    case DeferredShaderRequirement::InlineRayTracing:
        return globals.rayTracing.supported && globals.rayTracing.supportsInlineRayTracing;
    default:
        break;
    }
    return false;
}

const char* getDeviceShaderDefine() noexcept
{
    return rhi::getRHIGlobals().rayTracing.supportsClusterOps ? "GP_RT_CLUSTER_OPS" : nullptr;
}

}   // namespace gp::renderer
