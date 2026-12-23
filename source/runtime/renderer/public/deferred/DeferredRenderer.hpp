// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../Renderer.hpp"
#include "atmosphere/AtmospherePasses.hpp"
#include "atmosphere/AtmosphereTypes.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "culling/HzbPyramid.hpp"
#include "culling/spatialhash/SceneCullingExtension.hpp"
#include "debug/GpuMessaging.hpp"
#include "debug/GpuOverflowReporter.hpp"
#include "debug/virtualgeometry/VirtualGeometryInspect.hpp"
#include "debug/VisualizeTexture.hpp"
#include "deferred/SceneTextures.hpp"
#include "gi/GiSceneExtension.hpp"
#include "gi/probes/ScreenProbeGather.hpp"
#include "gi/radiancecache/RadianceCache.hpp"
#include "gi/reflections/GiReflections.hpp"
#include "gi/sdf/GlobalSdfClipmap.hpp"
#include "gi/sdf/MeshSdfAtlas.hpp"
#include "gi/surfacecache/SurfaceCacheAtlas.hpp"
#include "gi/tracing/GiRayLights.hpp"
#include "hotreload/IRenderFeatureModule.hpp"
#include "lighting/stochastic/StochasticLightingFrontEnd.hpp"
#include "lighting/stochastic/StochasticManyLights.hpp"
#include "materials/EnergyConservationLut.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "memory/pointers/UniquePtr.hpp"
#include "pathtracing/PathTracingTerm.hpp"
#include "pathtracing/RayTracingSceneExtension.hpp"
#include "pipeline/BlendState.hpp"                  // IWYU pragma: keep
#include "pipeline/DepthStencilState.hpp"           // IWYU pragma: keep
#include "pipeline/GraphicsPipelineStateDesc.hpp"   // IWYU pragma: keep
#include "pipeline/RasterizerState.hpp"             // IWYU pragma: keep
#include "pipeline/SamplerState.hpp"                // IWYU pragma: keep
#include "postprocess/CachedTexture.hpp"
#include "postprocess/CameraExposure.hpp"
#include "RDGForward.hpp"
#include "resources/Buffer.hpp"   // IWYU pragma: keep
#include "resources/TextureEnums.hpp"
#include "RHIPixelFormat.hpp"
#include "scene/extensions/SceneExtensionRegistry.hpp"
#include "scene/GpuLight.hpp"
#include "shadows/vsm/VsmClipmap.hpp"
#include "shadows/vsm/VsmPageMarking.hpp"
#include "shadows/vsm/VsmTypes.hpp"
#include "skinning/SkinningSceneExtension.hpp"
#include "transfer/RDGReadbackRing.hpp"
#include "virtualgeometry/ClusterCulling.hpp"   // IWYU pragma: keep
#include "virtualgeometry/ClusterDagPermutations.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include "virtualgeometry/raster/RasterBins.hpp"           // IWYU pragma: keep
#include "virtualgeometry/streaming/PageStreamingExtension.hpp"
#include "visbuffer/shading/ShadingBinPipelineCache.hpp"   // IWYU pragma: keep

namespace gp::renderer
{

class DeferredRenderer;
class GpuScene;
struct GpuSceneLodStats;
struct GpuScenePayloadStats;
class LightTreeManager;
class VsmPhysicalPagePool;

namespace deferred
{
struct ClusterDagTraversalShaders;
struct CullingData;
struct DeferredViewData;
void addDynamicGiAndStochasticLightingStage(
    gp::rdg::RDGBuilder&,
    DeferredRenderer&,
    gp::rdg::RDGTextureHandle,
    gp::rdg::RDGTextureHandle,
    gp::rdg::RDGTextureHandle,
    gp::rdg::RDGTextureHandle,
    gp::rdg::RDGTextureHandle,
    gp::rdg::RDGTextureHandle,
    gp::rdg::RDGTextureHandle,
    gp::rdg::RDGBufferHandle,
    gp::UInt32,
    gp::rdg::RDGTextureHandle
) noexcept;
}   // namespace deferred

/// @brief Live GPU readback telemetry from `ClusterDagTraverse.hlsl` (non-blocking ring-buffered readback).
struct ClusterDagLiveStats
{
public:
    ClusterDagTraverseStats traverse{};   ///< GPU atomic counters (`nodesVisited`, `nodesPrunedByError`, etc.).
    gp::UInt32 hwClusters{ 0u };          ///< Total hardware-rasterized clusters (`gClusterIndirectCounts[0]`).
    gp::UInt32 swClusters{ 0u };          ///< Pass 1 SW cluster appends, overflow included (`gSwIndirectArgs[3]`).
    bool isActive{ false };   ///< True when continuous Cluster DAG traversal ran on the last readback frame.
};

/// @brief `RuntimeShaderRegistry` entries the deferred passes draw with, registered by the host.
/// @details The renderer never compiles shaders: `rdg` and `renderer` stay free of the shader compiler, so a
/// development
///          host compiles the sources below and registers the bytecode in `RDGHost::getShaderRegistry()`. Hot reloads
///          swap the bytecode behind the same handles, and `RuntimePSOCache` rebuilds the dependent pipelines.
///
///          | Member                         | Source                    | Entry                     |
///          | :----------------------------- | :------------------------ | :------------------------ |
///          | `depthPrePassVS / PS`          | `DepthPrePass.hlsl`       | `mainVS` / `mainPS`       |
///          | `gbufferVS / PS`               | `GBuffer.hlsl`            | `mainVS` / `mainPS`       |
///          | `velocityVS / PS`              | `Velocity.hlsl`           | `mainVS` / `mainPS`       |
///          | `atmosphereTransmittanceCS`    | `AtmosphereTransmittance.hlsl` | `mainCS`             |
///          | `atmosphereMultiScatteringCS`  | `AtmosphereMultiScattering.hlsl` | `mainCS`           |
///          | `atmosphereDistantSkyLightCS`  | `AtmosphereDistantSkyLight.hlsl` | `mainCS`           |
///          | `atmosphereSkyViewCS`          | `AtmosphereSkyView.hlsl`  | `mainCS`                  |
///          | `atmosphereAerialBuildCS`      | `AtmosphereAerialPerspective.hlsl` | `buildCS`        |
///          | `atmosphereAerialApplyCS`      | `AtmosphereAerialPerspective.hlsl` | `applyCS`        |
///          | `atmosphereSkyCaptureCS`       | `AtmosphereSkyCapture.hlsl` | `mainCS`                |
///          | `buildEnergyLutCS`             | `BuildEnergyLut.hlsl`     | `mainCS`                  |
///          | `lightGridCountCS`             | `LightGridBuild.hlsl`     | `countCS`                 |
///          | `lightGridPrefixSumCS`         | `LightGridBuild.hlsl`     | `prefixSumCS`             |
///          | `lightGridScatterCS`           | `LightGridBuild.hlsl`     | `scatterCS`               |
///          | `bentNormalAoCS`               | `ScreenSpaceBentNormalAO.hlsl` | `mainCS`             |
///          | `lightingCS`                   | `DeferredLighting.hlsl`   | `mainCS`                  |
///          | `taaCS`                        | `TAA.hlsl`                | `mainCS`                  |
///          | `histogramCS`                  | `LuminanceHistogram.hlsl` | `mainCS`                  |
///          | `autoExposureCS`               | `AutoExposure.hlsl`       | `mainCS`                  |
///          | `bloomDownsampleCS / Upsample` | `Bloom.hlsl`              | `downsampleCS` / `upsampleCS` |
///          | `localExposureBuildCS / Blur`  | `LocalExposure.hlsl`      | `buildGridCS` / `blurGridCS` |
///          | `combineLutsCS`                | `CombineLuts.hlsl`        | `mainCS`                  |
///          | `fftBloom*CS`                  | `FftBloom.hlsl`           | `kernelCS` / `spectrumCS` / `resolveCS` |
///          | `tonemapVS / PS`               | `Tonemap.hlsl`            | `mainVS` / `mainPS`       |
struct DeferredRendererShaders
{
    /// @brief Depth pre-pass and shadow-cascade vertex shader.
    gp::rdg::ShaderAssetHandle depthPrePassVS{};

    /// @brief Depth pre-pass and shadow-cascade pixel shader (alpha-mask clip only).
    gp::rdg::ShaderAssetHandle depthPrePassPS{};

    /// @brief G-buffer vertex shader.
    gp::rdg::ShaderAssetHandle gbufferVS{};

    /// @brief G-buffer pixel shader (3 MRT).
    gp::rdg::ShaderAssetHandle gbufferPS{};

    /// @brief Per-object and camera screen-space velocity vertex shader.
    gp::rdg::ShaderAssetHandle velocityVS{};

    /// @brief Per-object and camera screen-space velocity pixel shader.
    gp::rdg::ShaderAssetHandle velocityPS{};

    /// @brief Procedural atmospheric sky and prefiltered IBL atlas compute shader.
    gp::rdg::ShaderAssetHandle atmosphereTransmittanceCS{};
    gp::rdg::ShaderAssetHandle atmosphereMultiScatteringCS{};
    gp::rdg::ShaderAssetHandle atmosphereDistantSkyLightCS{};
    gp::rdg::ShaderAssetHandle atmosphereSkyViewCS{};
    gp::rdg::ShaderAssetHandle atmosphereAerialBuildCS{};
    gp::rdg::ShaderAssetHandle atmosphereAerialApplyCS{};
    gp::rdg::ShaderAssetHandle atmosphereSkyCaptureCS{};

    /// @brief Layered BSDF multi-scatter energy LUT build compute shader (runs once, the first shaded frame).
    gp::rdg::ShaderAssetHandle buildEnergyLutCS{};

    /// @brief Froxel light grid build, step 1: per-cell light counts.
    gp::rdg::ShaderAssetHandle lightGridCountCS{};

    /// @brief Froxel light grid build, step 2: counts to offsets (single group).
    gp::rdg::ShaderAssetHandle lightGridPrefixSumCS{};

    /// @brief Froxel light grid build, step 3: per-cell light index lists.
    gp::rdg::ShaderAssetHandle lightGridScatterCS{};

    /// @brief Short-range screen-space bent-normal AO compute shader (replaces SSAO + SSAOBlur).
    gp::rdg::ShaderAssetHandle bentNormalAoCS{};

    /// @brief Deferred PBR lighting compute shader (sun CSM, tiled point lights, IBL, SSAO).
    gp::rdg::ShaderAssetHandle lightingCS{};

    /// @brief Temporal anti-aliasing resolve compute shader.
    gp::rdg::ShaderAssetHandle taaCS{};

    /// @brief Log2-luminance histogram accumulation compute shader.
    gp::rdg::ShaderAssetHandle histogramCS{};

    /// @brief Histogram reduction and smooth eye-adaptation compute shader.
    gp::rdg::ShaderAssetHandle autoExposureCS{};

    /// @brief Bilateral grid of local exposure: accumulation (`LocalExposure.hlsl`, `buildGridCS`).
    gp::rdg::ShaderAssetHandle localExposureBuildCS{};

    /// @brief Bilateral grid of local exposure: blur (`LocalExposure.hlsl`, `blurGridCS`).
    gp::rdg::ShaderAssetHandle localExposureBlurCS{};

    /// @brief Color grading and tone curve baked into a 3D table (`CombineLuts.hlsl`).
    gp::rdg::ShaderAssetHandle combineLutsCS{};

    /// @brief Lens glare drawn for the frequency domain bloom (`FftBloom.hlsl`, `kernelCS`).
    gp::rdg::ShaderAssetHandle fftBloomKernelCS{};

    /// @brief Fourier transform of rows or columns (`FftBloom.hlsl`, `spectrumCS`).
    gp::rdg::ShaderAssetHandle fftBloomSpectrumCS{};

    /// @brief Last inverse transform of the frequency domain bloom (`FftBloom.hlsl`, `resolveCS`).
    gp::rdg::ShaderAssetHandle fftBloomResolveCS{};

    /// @brief Karis-weighted bloom downsample compute shader.
    gp::rdg::ShaderAssetHandle bloomDownsampleCS{};

    /// @brief Tent-filter bloom upsample compute shader.
    gp::rdg::ShaderAssetHandle bloomUpsampleCS{};

    /// @brief Fullscreen-triangle vertex shader.
    gp::rdg::ShaderAssetHandle tonemapVS{};

    /// @brief Tonemap pixel shader (bloom composite, auto-exposure, ACES, sRGB encode).
    gp::rdg::ShaderAssetHandle tonemapPS{};

    /// @brief Buffer visualization pixel shader, drawn with `tonemapVS` (optional: invalid keeps the lit output).
    gp::rdg::ShaderAssetHandle bufferVisualizationPS{};

    /// @brief Single-pass full-chain conservative Hi-Z pyramid builder compute shader (up to 13 mips down to 1x1).
    gp::rdg::ShaderAssetHandle buildHzbCS{};

    /// @brief GPU Scene scatter-upload compute shader: writes each dirty instance into its slot.
    gp::rdg::ShaderAssetHandle sceneScatterUploadCS{};

    /// @brief GPU TLSF compaction copy compute shader (`GpuTlsfCopy.hlsl:mainCS`); optional: no shader, no defrag.
    gp::rdg::ShaderAssetHandle gpuTlsfCopyCS{};

    /// @brief Ray tracing cut stream-out compute shader (`ClusterStreamOut.hlsl:mainCS`); optional: no shader, the
    ///        Cluster DAG meshes trace their fallback-LOD BLAS.
    gp::rdg::ShaderAssetHandle clusterStreamOutCS{};

    /// @brief GPU skinning compute shader (`SkinVertices.hlsl:mainCS`); optional: no shader, skinned meshes draw their
    ///        bind pose.
    gp::rdg::ShaderAssetHandle skinVerticesCS{};

    /// @brief GPU hierarchical spatial-hash block/cell culling compute shader (`SpatialHashCull.hlsl:mainCS`).
    gp::rdg::ShaderAssetHandle spatialHashCullCS{};

    /// @brief GPU frustum + Hi-Z instance culling compute shader producing indirect draw arguments.
    gp::rdg::ShaderAssetHandle instanceCullCS{};

    /// @brief GPU two-level cluster culling compute shader expanding visible instances into meshlets (optional until
    ///        RND-805).
    gp::rdg::ShaderAssetHandle clusterCullCS{};

    /// @brief Cluster DAG seed compute shader: instance-list args and per-pass counter reset
    ///        (`ClusterDagTraverse.hlsl:seedCS`, optional).
    gp::rdg::ShaderAssetHandle clusterDagSeedCS{};

    /// @brief Cluster DAG seed culling compute shader: compacts the DAG instance list to the spatial-hash survivors
    ///        (`ClusterDagSeedCull.hlsl:mainCS`, optional).
    gp::rdg::ShaderAssetHandle clusterDagSeedCullCS{};

    /// @brief Cluster DAG level-batched BVH traversal and continuous LOD cut compute shader
    ///        (`ClusterDagTraverse.hlsl:traverseNodeCS`, optional).
    gp::rdg::ShaderAssetHandle clusterDagTraverseCS{};

    /// @brief Cluster DAG Pass-2 occluded-cluster Hi-Z re-test compute shader
    ///        (`ClusterDagTraverse.hlsl:retestOccludedClustersCS`, optional).
    gp::rdg::ShaderAssetHandle clusterDagRetestClustersCS{};

    /// @brief Vertex-pulling cluster geometry vertex shader (`ClusterGeometry.hlsl:mainVS`, optional).
    gp::rdg::ShaderAssetHandle clusterGeometryVS{};

    /// @brief `VK_EXT_mesh_shader` cluster geometry mesh shader (`ClusterGeometry.hlsl:mainMS`, optional).
    gp::rdg::ShaderAssetHandle clusterGeometryMS{};

    /// @brief Vertex-pulling cluster velocity vertex shader (`ClusterVelocity.hlsl:mainVS`, optional).
    gp::rdg::ShaderAssetHandle clusterVelocityVS{};

    /// @brief `VK_EXT_mesh_shader` cluster velocity mesh shader (`ClusterVelocity.hlsl:mainMS`, optional).
    gp::rdg::ShaderAssetHandle clusterVelocityMS{};

    /// @brief Vertex-pulling Visibility Buffer vertex shader (`VisBufferRaster.hlsl:mainVS`, optional).
    gp::rdg::ShaderAssetHandle visBufferVS{};

    /// @brief Visibility Buffer pixel shader paired with `visBufferVS` (`VisBufferRaster.hlsl:mainPS`, optional).
    gp::rdg::ShaderAssetHandle visBufferPS{};

    /// @brief Fixed-function opaque Visibility Buffer pixel shader (`VisBufferRaster.hlsl:mainPSOpaque`, optional).
    gp::rdg::ShaderAssetHandle visBufferOpaquePS{};

    /// @brief `VK_EXT_mesh_shader` Visibility Buffer mesh shader (`VisBufferRaster.hlsl:mainMS`, optional).
    gp::rdg::ShaderAssetHandle visBufferMS{};

    /// @brief Visibility Buffer pixel shader paired with `visBufferMS` (`VisBufferRaster.hlsl:mainPSMesh`, optional).
    gp::rdg::ShaderAssetHandle visBufferMeshPS{};

    /// @brief Fixed-function opaque `VK_EXT_mesh_shader` Visibility Buffer pixel shader
    ///        (`VisBufferRaster.hlsl:mainPSMeshOpaque`, optional).
    gp::rdg::ShaderAssetHandle visBufferMeshOpaquePS{};

    /// @brief Raster-binning prepare compute shader (`RasterBinBuild.hlsl:prepareCS`, optional).
    gp::rdg::ShaderAssetHandle rasterBinPrepareCS{};

    /// @brief Raster-binning HW cluster partition compute shader (`RasterBinBuild.hlsl:binHwCS`, optional).
    gp::rdg::ShaderAssetHandle rasterBinHwCS{};

    /// @brief Raster-binning SW cluster partition compute shader (`RasterBinBuild.hlsl:binSwCS`, optional).
    gp::rdg::ShaderAssetHandle rasterBinSwCS{};

    /// @brief Visibility Buffer tile indirect-args clear compute shader (`VisBufferTileClassify.hlsl:clearCS`,
    /// optional).
    gp::rdg::ShaderAssetHandle visTileClearCS{};

    /// @brief Visibility Buffer 8x8 tile material classification compute shader (`VisBufferTileClassify.hlsl:mainCS`,
    ///        optional).
    gp::rdg::ShaderAssetHandle visTileClassifyCS{};

    /// @brief Visibility Buffer tile/material-binned indirect compute shading shader (`VisBufferShade.hlsl:mainCS`,
    ///        optional).
    gp::rdg::ShaderAssetHandle visBufferShadeCS{};

    /// @brief Per-material shading-bin pixel count compute shader (`ShadingBinBuild.hlsl:countCS`, optional).
    gp::rdg::ShaderAssetHandle shadingBinCountCS{};

    /// @brief Per-material shading-bin prefix-sum reserve compute shader (`ShadingBinBuild.hlsl:reserveCS`, optional).
    gp::rdg::ShaderAssetHandle shadingBinReserveCS{};

    /// @brief Per-material shading-bin pixel scatter compute shader (`ShadingBinBuild.hlsl:scatterCS`, optional).
    gp::rdg::ShaderAssetHandle shadingBinScatterCS{};

    /// @brief Per-material pixel-binned Visibility Buffer shading compute shader (`VisBufferShadeBin.hlsl:mainCS`,
    ///        optional).
    gp::rdg::ShaderAssetHandle visBufferShadeBinCS{};

    /// @brief Compute software rasterizer 64-bit buffer clear shader (`MicropolyRaster.hlsl:clearCS`, optional).
    gp::rdg::ShaderAssetHandle swRasterClearCS{};

    /// @brief Compute software rasterizer micropolygon shader (`MicropolyRaster.hlsl:mainCS`, optional).
    gp::rdg::ShaderAssetHandle swRasterCS{};

    /// @brief Compute HW + SW Visibility Buffer depth export shader (`VisBufferDepthExport.hlsl:mainCS`, optional).
    gp::rdg::ShaderAssetHandle visBufferDepthExportCS{};

    /// @brief Live RDG texture inspector pixel shader, drawn with `tonemapVS` (optional).
    gp::rdg::ShaderAssetHandle debugInspectPS{};

    /// @brief Virtual Geometry GPU pixel-pick and hierarchy-depth histogram compute shader
    ///        (`VirtualGeometryInspect.hlsl:mainCS`, optional).
    gp::rdg::ShaderAssetHandle vgInspectCS{};

    /// @brief Virtual Shadow Map per-frame requested-flag clear compute shader (`VsmMarkPages.hlsl:clearRequestedCS`,
    ///        optional).
    gp::rdg::ShaderAssetHandle vsmClearRequestedCS{};

    /// @brief Virtual Shadow Map screen-space page marking compute shader (`VsmMarkPages.hlsl:mainCS`, optional).
    gp::rdg::ShaderAssetHandle vsmMarkPagesCS{};

    /// @brief Virtual Shadow Map hardware page raster vertex shader (`VsmPageRasterHw.hlsl:mainVS`, optional).
    gp::rdg::ShaderAssetHandle vsmRasterHwVS{};

    /// @brief Virtual Shadow Map hardware page raster pixel shader (`VsmPageRasterHw.hlsl:mainPS`, optional).
    gp::rdg::ShaderAssetHandle vsmRasterHwPS{};

    /// @brief Virtual Shadow Map software micropolygon shadow raster compute shader (`VsmRasterShadow.hlsl:mainCS`,
    ///        optional).
    gp::rdg::ShaderAssetHandle vsmRasterSwCS{};

    /// @brief Virtual Shadow Map per-page 7-mip HZB builder compute shader (`VsmPageHzb.hlsl:mainCS`, optional).
    gp::rdg::ShaderAssetHandle vsmPageHzbCS{};

    /// @brief Virtual Shadow Map GPU cache invalidation compute shader (`VsmCacheInvalidation.hlsl:mainCS`, optional).
    gp::rdg::ShaderAssetHandle vsmCacheInvalidateCS{};

    /// @brief Virtual Shadow Map SMRT contact-hardening projection compute shader (`VsmProjection.hlsl:mainCS`,
    ///        optional).
    gp::rdg::ShaderAssetHandle vsmProjectCS{};

    /// @brief `vsmProjectCS` that traces rays toward the sun where no clipmap level reaches (SM 6.6, optional).
    gp::rdg::ShaderAssetHandle vsmProjectHwrtCS{};

    /// @brief Virtual Shadow Map dirty-page depth commit compute shader (`VsmPageCommit.hlsl:commitPageCS`, optional).
    gp::rdg::ShaderAssetHandle vsmPageCommitCS{};

    /// @brief Shader print line rasterizer (`ShaderPrintDraw.hlsl:rasterLinesCS`, optional, with the two below).
    gp::rdg::ShaderAssetHandle shaderPrintLinesCS{};

    /// @brief Shader print character rasterizer (`ShaderPrintDraw.hlsl:rasterGlyphsCS`, optional).
    gp::rdg::ShaderAssetHandle shaderPrintGlyphsCS{};

    /// @brief Shader print overlay composite pixel shader (`ShaderPrintDraw.hlsl:compositePS`), drawn with
    ///        `tonemapVS` (optional).
    gp::rdg::ShaderAssetHandle shaderPrintCompositePS{};

    /// @brief Checks whether the three shader print stages have a handle.
    /// @return True when the overlay can be drawn.
    [[nodiscard]] bool hasShaderPrint() const noexcept
    {
        return shaderPrintLinesCS.isValid() && shaderPrintGlyphsCS.isValid() && shaderPrintCompositePS.isValid();
    }

    /// @brief Editor selection outline pixel shader (`SelectionOutline.hlsl`, `mainPS`), drawn with `tonemapVS`
    ///        (optional, with `selectionMaskResolvePS`).
    gp::rdg::ShaderAssetHandle selectionOutlinePS{};

    /// @brief Temporal selection mask resolve pixel shader (`SelectionOutline.hlsl`, `resolvePS`), drawn with
    ///        `tonemapVS` (optional, with `selectionOutlinePS`).
    gp::rdg::ShaderAssetHandle selectionMaskResolvePS{};

    /// @brief Live hybrid `VK_KHR_ray_query` Path Tracer + ReSTIR + Denoiser compute shader (`DeferredPathTrace.hlsl`,
    ///        optional).
    gp::rdg::ShaderAssetHandle pathTraceLiveCS{};

    /// @brief P5.3 Global SDF clipmap partial-slab composition compute shader (`GlobalSdfCompose.hlsl:composeSlabCS`,
    ///        optional).
    gp::rdg::ShaderAssetHandle globalSdfComposeCS{};

    /// @brief P5.4 Surface Cache card capture compute shader (`SurfaceCacheCapture.hlsl:captureCardCS`, optional).
    ///        Clears a tile before `surfaceCacheCardPS` rasterizes the owner's mesh into it.
    gp::rdg::ShaderAssetHandle surfaceCacheCaptureCS{};

    /// @brief P8.6 Surface Cache card raster vertex shader (`SurfaceCacheCardRaster.hlsl:captureCardVS`, optional).
    gp::rdg::ShaderAssetHandle surfaceCacheCardVS{};

    /// @brief P8.6 Surface Cache card raster pixel shader (`SurfaceCacheCardRaster.hlsl:captureCardPS`, optional):
    ///        the uber material path, used until the material switch is compiled.
    gp::rdg::ShaderAssetHandle surfaceCacheCardPS{};

    /// @brief P5.5 Surface Cache SDF-shadowed direct lighting compute shader
    ///        (`SurfaceCacheDirectLighting.hlsl:directLightingCS`, optional).
    gp::rdg::ShaderAssetHandle surfaceCacheDirectLightingCS{};

    /// @brief P5.5 Surface Cache multi-bounce radiosity compute shader
    ///        (`SurfaceCacheRadiosity.hlsl:traceRadiosityCS`, optional).
    gp::rdg::ShaderAssetHandle surfaceCacheRadiosityCS{};

    /// @brief P5.5 Surface Cache direct + indirect + emissive combine compute shader
    ///        (`SurfaceCacheCombine.hlsl:combineLightingCS`, optional).
    gp::rdg::ShaderAssetHandle surfaceCacheCombineCS{};

    /// @brief P5.8 shared stochastic lighting 8x8 tile classification compute shader (`StochasticTileClassify.hlsl`,
    ///        optional).
    gp::rdg::ShaderAssetHandle stochasticTileClassifyCS{};

    /// @brief P6.1 adaptive screen-probe placement compute shader (`ScreenProbePlace.hlsl`, optional).
    gp::rdg::ShaderAssetHandle screenProbePlaceCS{};

    /// @brief P6.1 BRDF x lighting importance-sampled screen-probe trace compute shader (`ScreenProbeTrace.hlsl`,
    ///        optional).
    gp::rdg::ShaderAssetHandle screenProbeTraceCS{};

    /// @brief P6.1 screen-probe trace compute shader with inline HWRT off-screen fallback (SM 6.6, optional).
    gp::rdg::ShaderAssetHandle screenProbeTraceHwrtCS{};

    /// @brief P6.1 screen-probe spatial filter compute shader (`ScreenProbeFilter.hlsl:spatialFilterCS`, optional).
    gp::rdg::ShaderAssetHandle screenProbeFilterCS{};

    /// @brief P6.1 screen-probe temporal interpolation compute shader (`ScreenProbeFilter.hlsl:interpolateGiCS`,
    ///        optional).
    gp::rdg::ShaderAssetHandle screenProbeInterpolateCS{};

    /// @brief P6.2 world radiance-cache probe trace compute shader (`RadianceCacheTrace.hlsl`, optional).
    gp::rdg::ShaderAssetHandle radianceCacheTraceCS{};

    /// @brief P6.3 mirror & GGX glossy reflection trace compute shader (`GiReflectionTrace.hlsl`, optional).
    gp::rdg::ShaderAssetHandle giReflectionTraceCS{};

    /// @brief P6.3 reflection trace compute shader with inline HWRT off-screen fallback (SM 6.6, optional).
    gp::rdg::ShaderAssetHandle giReflectionTraceHwrtCS{};

    /// @brief P6.3 spatiotemporal reflection denoiser compute shader (`GiReflectionDenoise.hlsl`, optional).
    gp::rdg::ShaderAssetHandle giReflectionDenoiseCS{};

    /// @brief P6.4 froxel SH2 translucency volume injection compute shader (`TranslucencyVolumeInject.hlsl`,
    ///        optional).
    gp::rdg::ShaderAssetHandle translucencyVolumeInjectCS{};

    /// @brief P6.5 stochastic many-lights RIS sample compute shader (`StochasticManyLightsSample.hlsl`, optional).
    gp::rdg::ShaderAssetHandle stochasticLightsSampleCS{};

    /// @brief P6.5 stochastic many-lights visibility trace compute shader (`StochasticManyLightsTrace.hlsl`,
    ///        optional).
    gp::rdg::ShaderAssetHandle stochasticLightsTraceCS{};

    /// @brief P6.5 stochastic many-lights visibility trace with inline HWRT shadows (SM 6.6, optional).
    gp::rdg::ShaderAssetHandle stochasticLightsTraceHwrtCS{};

    /// @brief P6.5 stochastic many-lights shade & denoise compute shader (`StochasticManyLightsDenoise.hlsl`,
    ///        optional).
    gp::rdg::ShaderAssetHandle stochasticLightsDenoiseCS{};

    /// @brief Dynamic GI + reflections + stochastic lights composite compute shader (`DynamicGiComposite.hlsl`,
    ///        optional).
    gp::rdg::ShaderAssetHandle dynamicGiCompositeCS{};

    /// @brief Checks whether every required stage has a handle (`bufferVisualizationPS` and `debugInspectPS` optional).
    /// @return True when the renderer can build all its pipelines.
    [[nodiscard]] bool isComplete() const noexcept
    {
        return depthPrePassVS.isValid() && depthPrePassPS.isValid() && gbufferVS.isValid() && gbufferPS.isValid() &&
               velocityVS.isValid() && velocityPS.isValid() && atmosphereTransmittanceCS.isValid() &&
               atmosphereMultiScatteringCS.isValid() && atmosphereDistantSkyLightCS.isValid() &&
               atmosphereSkyViewCS.isValid() && atmosphereAerialBuildCS.isValid() &&
               atmosphereAerialApplyCS.isValid() && atmosphereSkyCaptureCS.isValid() && buildEnergyLutCS.isValid() &&
               lightGridCountCS.isValid() && lightGridPrefixSumCS.isValid() && lightGridScatterCS.isValid() &&
               bentNormalAoCS.isValid() && lightingCS.isValid() && taaCS.isValid() && histogramCS.isValid() &&
               autoExposureCS.isValid() && bloomDownsampleCS.isValid() && bloomUpsampleCS.isValid() &&
               localExposureBuildCS.isValid() && localExposureBlurCS.isValid() && combineLutsCS.isValid() &&
               fftBloomKernelCS.isValid() && fftBloomSpectrumCS.isValid() && fftBloomResolveCS.isValid() &&
               buildHzbCS.isValid() && instanceCullCS.isValid() && sceneScatterUploadCS.isValid() &&
               tonemapVS.isValid() && tonemapPS.isValid();
    }
};

/// @brief POD configuration of `DeferredRenderer`, carried across hot-reloads by `RDGHost`.
/// @details The shader handles live here on purpose: they are plain values into the host's persistent registry, so a
///          reloaded renderer gets them back with the rest of the blob and rebuilds its pipelines on its own.
struct DeferredRendererSettings
{
    /// @brief Internal render width in pixels (the tonemap pass scales into the backbuffer).
    gp::UInt32 renderWidth{ 1280u };

    /// @brief Internal render height in pixels.
    gp::UInt32 renderHeight{ 720u };

    /// @brief Linear exposure multiplier (acts as EV bias when auto-exposure is active).
    gp::Float32 exposure{ 1.0f };

    /// @brief Edge resolution in texels of each directional shadow cascade.
    gp::UInt32 shadowMapSize{ 1024u };

    /// @brief Maximum world-space distance from the camera covered by the shadow cascades.
    gp::Float32 shadowMaxDistance{ 35.0f };

    /// @brief World-space hemisphere sampling radius for SSAO.
    gp::Float32 ssaoRadius{ 0.5f };

    /// @brief Occlusion contrast power applied to SSAO (`0` disables darkening).
    gp::Float32 ssaoIntensity{ 1.25f };

    /// @brief Share of the light the lens scatters around its source (`0` disables bloom); the total stays the same.
    gp::Float32 bloomIntensity{ 0.04f };

    /// @brief Contrast local exposure keeps between areas brighter than middle gray (`1`: all of it).
    gp::Float32 localExposureHighlights{ 0.8f };

    /// @brief Contrast local exposure keeps between areas darker than middle gray (`1`: all of it).
    gp::Float32 localExposureShadows{ 0.8f };

    /// @brief Color temperature, in kelvins, that shows as white.
    gp::Float32 colorTemperature{ 6500.0f };

    /// @brief White balance across the temperature axis, `[-1, 1]`: green to magenta.
    gp::Float32 colorTint{ 0.0f };

    /// @brief Color saturation (`0`: gray).
    gp::Float32 colorSaturation{ 1.0f };

    /// @brief Contrast around middle gray.
    gp::Float32 colorContrast{ 1.0f };

    /// @brief Gain applied before the tone curve.
    gp::Float32 colorGain{ 1.0f };

    /// @brief Gamma applied after the tone curve; above 1 lifts the midtones.
    gp::Float32 colorGamma{ 1.0f };

    /// @brief Shows colors as lit and only rolls off highlights, instead of the filmic tone curve.
    /// @details For comparisons with photos or path traced references; pair it with a fixed exposure
    ///          (`ExposureMode::Manual`).
    bool useNeutralToneCurve{ false };

    /// @brief Luminance in nits of paper white on a high dynamic range display.
    gp::Float32 displayPaperWhiteNits{ 200.0f };

    /// @brief Peak luminance in nits of a high dynamic range display.
    gp::Float32 displayPeakNits{ 1000.0f };

    /// @brief Darkest scene auto-exposure adapts to, as an exposure value at ISO 100; darker scenes stay dark.
    gp::Float32 autoExposureMinEV100{ -8.0f };

    /// @brief Brightest scene auto-exposure adapts to, as an exposure value at ISO 100.
    gp::Float32 autoExposureMaxEV100{ 20.0f };

    /// @brief Factor scene color is stored with; `0` follows the exposure of the last frame read back.
    /// @note The picture does not depend on it (tests force it to prove so): it only places scene color in the range
    ///       16-bit floats can hold. Far from the exposure, TAA weights bright samples differently.
    gp::Float32 preExposureOverride{ 0.0f };

    /// @brief Temporal eye-adaptation rate (higher values adapt faster).
    gp::Float32 autoExposureSpeed{ 2.5f };

    /// @brief True to render the physical atmosphere; both it and `r.Atmosphere.Enable` must be on.
    /// @details The first two directional lights are then the sun and the moon: their intensity is the illuminance
    /// above
    ///          the air, which filters it on the way down. Off: the procedural sky, and lights arrive as authored.
    bool enableAtmosphere{ true };

    /// @brief Medium and planet of the physical atmosphere; the Earth by default.
    /// @note Scale heights and `ozoneHalfWidth` must stay positive, and `miePhaseG` below 1.
    rendercore::AtmosphereMediumParams atmosphereMedium{};

    /// @brief True to evaluate directional cascaded shadow maps in lighting.
    bool enableShadows{ true };

    /// @brief True to enable the Virtual Shadow Maps page pool and page tables; both it and `r.Shadow.Virtual.Enable`
    ///        must be on. Off: cascaded shadow maps.
    bool enableVirtualShadowMaps{ true };

    /// @brief True to enable Halton camera jitter and temporal accumulation in TAA.
    bool enableTAA{ true };

    /// @brief True to apply screen-space ambient occlusion to indirect lighting.
    bool enableSSAO{ true };

    /// @brief True to scatter light around bright areas (lens bloom).
    bool enableBloom{ true };

    /// @brief True to convolve the image with the glare of a lens in the frequency domain instead of blurring mips.
    bool enableFftBloom{ false };

    /// @brief True to compress the contrast between large areas while keeping the detail inside them.
    bool enableLocalExposure{ true };

    /// @brief True to modulate tonemap exposure using the GPU luminance histogram.
    bool enableAutoExposure{ true };

    /// @brief True to cull draws against the camera and shadow cascade frustums on the GPU.
    bool enableGPUCulling{ true };

    /// @brief True to test bounding spheres against the previous frame's Hi-Z depth pyramid (requires
    /// `enableGPUCulling`).
    bool enableHZBOcclusion{ true };

    /// @brief True to rasterize meshlet-bearing scenes through the compacted cluster path (`RND-805`).
    bool enableClusterRasterization{ true };

    /// @brief True to select `VK_EXT_mesh_shader` over the vertex-pulling cluster baseline where the GPU has it; both
    /// it
    ///        and `r.Cluster.UseMeshShaders` must be on.
    bool useClusterMeshShaders{ true };

    /// @brief True to rasterize packed Visibility Buffer IDs (`R32_UInt` + `D32_Float`); both it and
    ///        `r.Renderer.UseVisBuffer` must be on. Off: the legacy GBuffer.
    bool useVisibilityBuffer{ true };

    /// @brief True to route sub-pixel / 1-4 px clusters to the compute software rasterizer (`MicropolyRaster.hlsl`)
    ///        and resolve them into `VisibilityBuffer` + `SceneDepth` (`VisBufferDepthExport.hlsl`) when supported.
    bool enableSwRaster{ true };

    /// @brief True to dynamically select coarser meshlet/cluster LODs based on camera distance and screen-space error.
    bool enableClusterLod{ true };

    /// @brief True to traverse cooked Cluster DAGs on the GPU for continuous per-cluster virtual geometry LOD (`NG-2`).
    bool useClusterDag{ true };

    /// @brief True to drive directional shadow cascades via `ClusterDagTraverse` micropolygon LOD cuts (`NG-502`).
    bool useClusterDagShadows{ true };

    /// @brief Maximum projected geometric error in pixels per cluster edge for continuous DAG LOD (`0.25 .. 16 px`).
    gp::Float32 clusterDagMaxPixelsPerEdge{ 1.0f };

    /// @brief Screen-space geometric error threshold in pixels driving cluster/meshlet LOD transitions (`0.5 .. 32
    /// px`).
    gp::Float32 lodErrorThresholdPx{ 2.0f };

    /// @brief Force all meshes to a specific LOD level (`-1` = automatic distance/error LOD, `0..3` = forced LOD).
    gp::Int32 forcedClusterLod{ -1 };

    /// @brief Freeze frustum/HZB/cluster culling and LOD camera so the user can fly around and inspect culled geometry.
    bool freezeCulling{ false };

    /// @brief Enable per-cluster frustum culling inside `ClusterCull.hlsl`.
    bool enableClusterFrustumCull{ true };

    /// @brief Enable per-cluster normal-cone backface culling inside `ClusterCull.hlsl`.
    bool enableClusterConeCull{ true };

    /// @brief Enable per-cluster subpixel coverage culling inside `ClusterCull.hlsl`.
    bool enableClusterSubpixelCull{ true };

    /// @brief True to run the live hybrid `VK_KHR_ray_query` Path Tracer over Phase 9 AOVs into `SceneColorHDR`.
    bool enablePathTracing{ false };

    /// @brief Maximum secondary bounces for live hybrid path tracing (`1..6`).
    gp::UInt32 pathTracingMaxBounces{ 2u };

    /// @brief Samples per pixel per frame for live hybrid path tracing (`1..8`).
    gp::UInt32 pathTracingSpp{ 1u };

    /// @brief True to enable multi-candidate ReSTIR LightTree RIS inside live path tracing.
    bool enableRestir{ true };

    /// @brief True to enable SVGF/ReBLUR temporal accumulation & denoising in live path tracing.
    bool enableDenoiser{ true };

    /// @brief True to trace the unbiased reference (`r.PathTracing.ReferenceMode`): own primary rays, full-detail
    /// meshes,
    ///        alpha masks, no clamp, no resampling, paths ended by Russian roulette, averaged over every frame.
    /// @note `pathTracingMaxBounces`, `enableRestir` and `enableDenoiser` do not apply to it. Accumulation restarts
    /// when
    ///       the camera, a light, a material, an instance or a path tracing setting changes.
    bool pathTracingReferenceMode{ false };

    /// @brief Lighting term the path tracer outputs (`PathTracingTerm`), so a real-time term can be scored alone.
    gp::UInt32 pathTracingTerm{ static_cast<gp::UInt32>(PathTracingTerm::All) };

    /// @brief True to replace the path traced image by the outcome of each pixel's first bounce ray.
    /// @details Green: escaped to the sky. Red: hit a surface. Magenta: hit a surface closer than 5 cm (the ray left
    ///          from under the ray tracing mesh). Blue: hit an instance outside the GPU scene. Yellow: no bounce
    ///          sampled.
    bool pathTracingDebugBounce{ false };

    /// @brief True to show only this frame's indirect light (everything past the first surface's direct light), before
    ///        temporal accumulation and denoising.
    bool pathTracingDebugIndirect{ false };

    /// @brief True to draw what shaders sent through shader print (`ShaderPrint.hlsli`) over the final image.
    bool enableShaderPrint{ false };

    /// @brief Multiplier applied to P6.1 dynamic indirect diffuse GI (`0.0 .. 4.0`).
    gp::Float32 giDiffuseIntensity{ 1.0f };

    /// @brief Multiplier applied to P6.3 dynamic mirror/glossy GI reflections (`0.0 .. 4.0`).
    gp::Float32 giReflectionIntensity{ 1.0f };

    /// @brief Maximum surface roughness evaluated by P6.3 glossy reflections (`0.05 .. 1.0`).
    gp::Float32 giReflectionMaxRoughness{ 0.45f };

    /// @brief True to use inline hardware ray tracing (`VK_KHR_ray_query`) as off-screen GI & shadow fallback.
    bool enableGiHardwareRayTracing{ true };

    /// @brief True to evaluate P6.5 stochastic shadowed many-lights inside the Dynamic GI stage.
    bool enableStochasticManyLights{ true };

    /// @brief Blend factor for P6.5 stochastic shadowed direct lighting in `DynamicGiComposite` (`0.0 .. 1.0`).
    gp::Float32 stochasticManyLightsBlend{ 0.0f };

    /// @brief Shaders to draw with (all invalid: the passes record clears instead of shading).
    DeferredRendererShaders shaders{};

    /// @brief Checks whether these settings let culling test against a Hi-Z pyramid.
    /// @details A frozen culling camera never tests Hi-Z: the pyramid follows the live camera, not the frozen one.
    /// @return True when GPU culling and Hi-Z occlusion are on and culling is not frozen.
    [[nodiscard]] bool canCullWithHzb() const noexcept
    {
        return enableGPUCulling && enableHZBOcclusion && !freezeCulling;
    }

    /// @brief Returns the cluster tests these settings enable (frustum, normal cone, subpixel, Hi-Z).
    /// @param[in] hasUsableHzb True when the pass binds a Hi-Z it may test against (Pass 1: a valid history built
    ///            with a known previous view-projection).
    /// @return The test flags; `None` when GPU culling is off. Raster routing bits (`SplitSwRaster`,
    ///         `PageStreaming`) are frame state, added by the caller.
    [[nodiscard]] ClusterCullFlags getClusterCullFlags(const bool hasUsableHzb) const noexcept
    {
        ClusterCullFlags flags = ClusterCullFlags::None;
        if (!enableGPUCulling)
        {
            return flags;
        }
        if (enableClusterFrustumCull)
        {
            flags |= ClusterCullFlags::Frustum;
        }
        if (enableClusterConeCull)
        {
            flags |= ClusterCullFlags::NormalCone;
        }
        if (enableClusterSubpixelCull)
        {
            flags |= ClusterCullFlags::Subpixel;
        }
        if (hasUsableHzb && canCullWithHzb())
        {
            flags |= ClusterCullFlags::HZB;
        }
        return flags;
    }
};

/// @brief Classic deferred shading pipeline, contributed to `RDGHost` as a hot-reloadable render feature.
/// @details Registers `kFeatureStageCount` graph-building callbacks, one per stage. Each stage lives in its own
///          translation unit and talks to the others only through POD blackboard contracts:
///
///          | Stage (`private/...`)            | Passes                                         | Publishes          |
///          | :------------------------------- | :--------------------------------------------- | :----------------- |
///          | Frame setup (`DeferredRenderer`) | none: jitter, cascade matrices, pipelines       | `DeferredViewData` |
///          | Culling (`culling/`)             | `SceneUpload`, `InstanceCull`, `ClusterCull`   | `CullingData`      |
///          | Shadow (`passes/Shadow`)         | `ShadowCascade0..3`                            | `ShadowData`       |
///          | Geometry (`passes/Geometry`)     | `DepthPrePass`, `GBuffer`, `Velocity`          | `SceneTextures`    |
///          | Hi-Z (`culling/HzbPasses`)       | `BuildHZB` (next frame's occlusion)            |                    |
///          | Lighting (`passes/Lighting`)     | `Atmosphere*`, `RasterLights`, `LightGrid*`, `SSAO`, `SSAOBlur`,
///          `DeferredLighting` | `LightingData` | | Post (`passes/PostProcess`)      | `TAA`, luminance histogram,
///          `AutoExposure`, bloom | `PostProcessData` | | Output (`passes/DebugOutput`)    | `Tonemap`,
///          `BufferVisualization`, or `DebugTextureInspect` | `SceneTextures::sceneColor` |
///
///          The core of the frame:
///
///          | Pass               | Queue          | Reads                         | Writes                    |
///          | :----------------- | :------------- | :---------------------------- | :------------------------ |
///          | `DepthPrePass`     | Graphics       |                               | `SceneDepth` (DSV)        |
///          | `GBuffer`          | Graphics       | `SceneDepth` (DSV read)       | `GBufferA/B/C/D` (4 RTVs) |
///          | `LightGrid*`       | Async compute  | `RasterLights` (SRV)          | `LightGridCells/Indices`  |
///          | `DeferredLighting` | Graphics       | G-buffer, depth, light grid   | `SceneColorHDR` (UAV)     |
///          | `Tonemap`          | Graphics       | `SceneColorTAA` (SRV)         | backbuffer (RTV)          |
///
///          When the `RenderFrameInputs` view asks for a `BufferVisualization` (and the shader exists), a
///          `BufferVisualization` pass replaces `Tonemap`: it reads every intermediate above (G-buffer, depth, light
///          grid, scene color) and draws one of them, or all six in a grid, into the same output.
///
///          The froxel light grid (`LightGridCount -> LightGridPrefixSum -> LightGridScatter`) reads no depth, so on a
///          GPU with an async compute queue it overlaps the whole geometry phase; RDG inserts the fork/join barriers.
///          Every intermediate is transient and dies inside the frame, so the aliasing solver can pack them. The
///          tonemap writes the blackboard's `SceneViewOutput` target when a host published one, else the backbuffer;
///          headless (neither), it writes a transient `SceneColorLDR` kept alive with `NeverCull`. `SceneTextures`
///          (depth + final color) is published for passes composited later.
///
///          Persistent per-feature scene state lives in scene extensions (`SceneExtensionRegistry`): the culling stage
///          runs their `onSceneUpdate` + `preRender` right after the GPU Scene sync, the output stage their
///          `postRender`. The renderer registers its own two (`PageStreamingExtension`, `RayTracingSceneExtension`);
///          a host adds more through `getSceneExtensions()`.
///
///          The passes shade when the settings carry a complete `DeferredRendererShaders` set and the host published a
///          `RenderFrameInputs` with a scene; otherwise they keep the same graph shape and record clears (headless
///          tests, NullRHI).
/// @note Pipelines are registered in the host's `RuntimePSOCache` lazily on the render thread (inside `buildGraph`)
///       and released by `unregisterPasses()`; pass bodies only resolve them, which is safe on recording workers.
class GP_RENDERER_API DeferredRenderer final : public gp::rdg::IRenderFeatureModule
{
public:
    /// @brief Layout version of `DeferredRendererSettings`; bump it whenever the struct changes.
    static constexpr gp::UInt32 kSettingsVersion = 26u;

    /// @brief Number of directional shadow cascades rendered per frame.
    static constexpr gp::UInt32 kShadowCascadeCount = ShadowData::kCascadeCount;

    /// @brief Directional clipmap levels of the virtual shadow maps, each twice as wide as the one before.
    /// @details With the default `shadowMaxDistance` the last level reaches 1120 m from the camera.
    static constexpr gp::UInt32 kVsmClipmapCount = kVsmMaxClipmapLevels;

    /// @brief Maximum mip levels generated in a single compute dispatch by `BuildHZB` (`4096x4096` down to `1x1`).
    static constexpr gp::UInt32 kMaxHzbMipCount = gp::renderer::kMaxHzbMipCount;

    /// @brief Number of passes added per frame (`SceneUpload + SceneScatterUpload + InstanceCull + ClusterCull +
    ///        AtmosphereSkyCapture + 4 CSM + DepthPrePass + BuildHZBPass1 + InstanceCullPass2 + ClusterCullPass2 +
    ///        DepthPrePassPass2 + BuildHZB + GBuffer + Velocity + RasterLights + 3 LightGrid + BentNormalAO +
    ///        Lighting + TAA + 3 AutoExposure + 2 LocalExposure + 11 Bloom + Tonemap`), without the passes that only
    ///        run when a cached table is stale (`BuildEnergyLut`, `CombineLuts`).
    static constexpr gp::UInt32 kPassCount = 41u;

    /// @brief Number of graph-building callbacks registered in `RDGPassRegistry` (one per stage, see the class docs).
    static constexpr gp::UInt32 kFeatureStageCount = 8u;

public:
    /// @brief Default constructor.
    DeferredRenderer() noexcept;

    /// @brief Returns live per-LOD instance, meshlet, and triangle telemetry from `GpuScene`.
    /// @return Const reference to the latest LOD stats.
    [[nodiscard]] const GpuSceneLodStats& getLodStats() const noexcept;

    /// @brief Returns the GPU Scene instance payload memory telemetry (reserved vs. committed, fragmentation).
    /// @return Const reference to the latest payload stats (all zero before the first frame).
    [[nodiscard]] const GpuScenePayloadStats& getPayloadStats() const noexcept;

    /// @brief Returns the counters of the ray tracing virtual geometry cuts (`ClusterRayTracing`).
    /// @return Statistics of the last frames (all zero while no pass traces rays).
    [[nodiscard]] ClusterRayTracingStats getClusterRayTracingStats() const noexcept
    {
        return m_rayTracingSceneExtension.getClusterRayTracing().getStats();
    }

    /// @brief Returns the GPU skinning counters of the last frame.
    /// @return Statistics (all zero while the scene has no skinned instance).
    [[nodiscard]] const SkinningStats& getSkinningStats() const noexcept
    {
        return m_skinning.getStats();
    }

    /// @brief Returns the latest non-blocking GPU readback telemetry from continuous Cluster DAG traversal.
    /// @return Const reference to the latest Cluster DAG live stats.
    [[nodiscard]] const ClusterDagLiveStats& getClusterDagStats() const noexcept;

    /// @brief Returns the latest Virtual Shadow Map physical page pool telemetry snapshot.
    /// @return Const reference to the latest VSM pool stats (`isEnabled == false` while CSM is active).
    [[nodiscard]] const VsmPoolStats& getVsmPoolStats() const noexcept;

    /// @brief Returns the latest dynamic global illumination scene extension telemetry snapshot.
    /// @return Const reference to the latest `GiSceneStats`.
    [[nodiscard]] const GiSceneStats& getGiStats() const noexcept;

    /// @brief Returns the surface cache: its card table, atlases and capture statistics.
    /// @return The atlas; its textures are null until Dynamic GI has rendered a frame.
    [[nodiscard]] const SurfaceCacheAtlas& getSurfaceCacheAtlas() const noexcept;

    /// @brief Returns the latest hierarchical spatial-hash culling telemetry snapshot.
    /// @return Const reference to the latest `SpatialHashStats`.
    [[nodiscard]] const SpatialHashStats& getSpatialHashStats() const noexcept;

    /// @brief Configures the P3.9 Virtual Geometry pixel picker and hierarchy-depth histogram pass.
    /// @param[in] enabled True while the Virtual Geometry inspector panel is visible.
    /// @param[in] pickX Picked viewport X coordinate in render-target pixels.
    /// @param[in] pickY Picked viewport Y coordinate in render-target pixels.
    void setVirtualGeometryInspectState(const bool enabled, const gp::UInt32 pickX, const gp::UInt32 pickY) noexcept
    {
        m_vgInspectEnabled = enabled;
        m_vgInspectPickX = pickX;
        m_vgInspectPickY = pickY;
    }

    /// @brief Returns the latest non-blocking GPU readback of the Virtual Geometry pixel pick and LOD histogram.
    /// @return Most recent `VirtualGeometryInspectData` snapshot.
    [[nodiscard]] const VirtualGeometryInspectData& getLastVirtualGeometryInspectData() const noexcept
    {
        return m_lastVgInspectData;
    }

    /// @brief Virtual destructor.
    virtual ~DeferredRenderer() noexcept override;

    DeferredRenderer(const DeferredRenderer&) = delete;
    DeferredRenderer& operator=(const DeferredRenderer&) = delete;
    DeferredRenderer(DeferredRenderer&&) = delete;
    DeferredRenderer& operator=(DeferredRenderer&&) = delete;

public:
    /// @copydoc gp::modules::IModule::supportsDynamicReloading()
    /// @note Always true: GPU objects are rebuilt from the POD settings, which the host persists.
    [[nodiscard]] virtual bool supportsDynamicReloading() const noexcept override;

    /// @copydoc gp::rdg::IRenderFeatureModule::registerPasses()
    virtual void registerPasses(gp::rdg::RDGHost& host, gp::rdg::RDGFeatureId feature) noexcept override;

    /// @copydoc gp::rdg::IRenderFeatureModule::unregisterPasses()
    /// @note Unregisters the pipelines from the host's PSO cache and drops the fixed-function states.
    virtual void unregisterPasses(gp::rdg::RDGHost& host, gp::rdg::RDGFeatureId feature) noexcept override;

    /// @copydoc gp::rdg::IRenderFeatureModule::getSettingsVersion()
    [[nodiscard]] virtual gp::UInt32 getSettingsVersion() const noexcept override;

    /// @copydoc gp::rdg::IRenderFeatureModule::getSettings()
    [[nodiscard]] virtual gp::ConstVectorView<gp::UInt8> getSettings() const noexcept override;

    /// @copydoc gp::rdg::IRenderFeatureModule::restoreSettings()
    /// @note Ignores a blob whose size does not match `DeferredRendererSettings`.
    virtual void restoreSettings(gp::ConstVectorView<gp::UInt8> settings) noexcept override;

    /// @brief Returns the scene extensions driven each shaded frame, to register a host feature's own.
    /// @return The registry (already holding the renderer's page streaming, ray tracing, and GI scene extensions).
    [[nodiscard]] SceneExtensionRegistry& getSceneExtensions() noexcept
    {
        return m_sceneExtensions;
    }

    /// @brief Gives the ray tracing scene the writable pool its virtual geometry cuts stream into.
    /// @param[in] pool `GpuResourceManager::getGeometryPool()` of the manager the frames pass, or null before that
    ///            manager is destroyed (traces the fallback LODs only).
    void setGeometryPool(GeometryPool* const pool) noexcept
    {
        m_rayTracingSceneExtension.setGeometryPool(pool);
        m_skinning.setGeometryPool(pool);
    }

    /// @brief Returns the factor the scene color of the last built frame is stored with.
    /// @return Pre-exposure (`> 0`); divide `SceneColorHDR` and `SceneColorTAA` by it to get radiance.
    [[nodiscard]] gp::Float32 getPreExposure() const noexcept
    {
        return m_preExposure;
    }

    /// @brief Returns the exposure of the last frame read back, a few frames old.
    /// @return Contents of `ExposureBuffer`; defaults until the first one arrives.
    [[nodiscard]] const ExposureData& getExposureData() const noexcept
    {
        return m_exposureData;
    }

    /// @brief Returns how many samples per pixel the path traced image of the last built frame averages.
    /// @return Accumulated samples per pixel in reference mode, one frame's samples otherwise; `0` without path
    /// tracing.
    [[nodiscard]] gp::UInt32 getPathTracingSampleCount() const noexcept
    {
        return m_ptSampleCount;
    }

    /// @brief Returns the mutable settings; changes apply from the next frame.
    /// @return Settings reference.
    [[nodiscard]] DeferredRendererSettings& getRendererSettings() noexcept
    {
        return m_settings;
    }

private:
    /// @brief Stage 1 (`DeferredRenderer.cpp`): snapshots the settings, ensures the pipelines, and publishes
    ///        `DeferredViewData` (jittered matrices, shadow cascade matrices).
    /// @param[in,out] builder Builder with an active graph.
    /// @param[in] backBuffer Imported swapchain backbuffer, or invalid when headless (unused).
    /// @param[in] userData The `DeferredRenderer` instance.
    static void
        addFrameSetup(gp::rdg::RDGBuilder& builder, gp::rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Stage 2 (`culling/CullingPasses.cpp`): rotates the Hi-Z history, uploads the GPU Scene, and adds the
    ///        Pass 1 instance and cluster culling.
    /// @copydetails addFrameSetup()
    static void
        addCullingPasses(gp::rdg::RDGBuilder& builder, gp::rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Stage 3 (`passes/ShadowPasses.cpp`): adds the four shadow cascade passes.
    /// @copydetails addFrameSetup()
    static void
        addShadowPasses(gp::rdg::RDGBuilder& builder, gp::rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Stage 4 (`passes/GeometryPasses.cpp`): adds `DepthPrePass`, `GBuffer`, and `Velocity`.
    /// @copydetails addFrameSetup()
    static void
        addGeometryPasses(gp::rdg::RDGBuilder& builder, gp::rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Stage 5 (`culling/HzbPasses.cpp`): adds final `BuildHZB` and queues the pyramid for the next frame.
    /// @copydetails addFrameSetup()
    static void
        addHZBPasses(gp::rdg::RDGBuilder& builder, gp::rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Adds one single-pass full-chain Hi-Z downsample (`BuildHZB.hlsl`) over `sceneDepth`
    ///        (`culling/HzbPasses.cpp`).
    /// @param[in,out] builder Active frame graph builder.
    /// @param[in,out] renderer Renderer owning the Hi-Z compute pipeline and history dimensions.
    /// @param[in] sceneDepth Depth texture (`D32_Float`) to downsample.
    /// @param[in] passName Graph pass name (`"BuildHZBPass1"` or `"BuildHZB"`).
    /// @param[in] textureName Graph texture name (`"HZBPass1"` or `"HZB"`).
    /// @param[out] outExtractTarget Optional cross-frame extraction slot (non-null for the final frame Hi-Z).
    /// @return Created full-chain Hi-Z texture handle.
    [[nodiscard]] static gp::rdg::RDGTextureHandle addBuildHzbPass(
        gp::rdg::RDGBuilder& builder,
        DeferredRenderer& renderer,
        gp::rdg::RDGTextureHandle sceneDepth,
        const char* passName,
        const char* textureName,
        gp::rdg::RDGPooledTextureHandle* outExtractTarget
    ) noexcept;

    /// @brief Adds Pass 2 Hi-Z disocclusion re-test (`InstanceCullPass2`) against `hzbPass1`
    ///        (`culling/InstanceCullingPasses.cpp`).
    /// @details Re-tests only Pass-1-occluded instances against current-frame `hzbPass1`, emitting newly disoccluded
    ///          draws into both `DisoccludedIndirectArgs` (for `DepthPrePassPass2`) and `IndirectDrawArgs` view 0 (for
    ///          `GBuffer` and `Velocity`).
    /// @param[in,out] builder Active frame graph builder.
    /// @param[in,out] renderer Renderer owning the culling compute pipeline and samplers.
    /// @param[in] hzbPass1 Current-frame Pass 1 Hi-Z pyramid produced by `BuildHZBPass1`.
    static void addInstanceCullPass2(
        gp::rdg::RDGBuilder& builder, DeferredRenderer& renderer, gp::rdg::RDGTextureHandle hzbPass1
    ) noexcept;

    /// @brief Adds Pass 2 cluster culling against `hzbPass1` (`virtualgeometry/ClusterCullingPasses.cpp`): the cluster
    ///        DAG's Pass 2 traversal when the DAG is active, else the flat `ClusterCullPass2`.
    /// @details The flat cull expands Pass-2-disoccluded instances and re-tests Pass-1-occluded clusters against
    /// current-frame
    ///          `hzbPass1`, appending surviving clusters to `VisibleClusters` / `ClusterIndirectArgs` (count slot 0)
    ///          and `DisoccludedClusterArgs` (count slot 1).
    /// @param[in,out] builder Active frame graph builder.
    /// @param[in,out] renderer Renderer owning the cluster culling compute pipeline and samplers.
    /// @param[in] hzbPass1 Current-frame Pass 1 Hi-Z pyramid produced by `BuildHZBPass1`.
    static void addClusterCullPass2(
        gp::rdg::RDGBuilder& builder, DeferredRenderer& renderer, gp::rdg::RDGTextureHandle hzbPass1
    ) noexcept;

    /// @brief Returns current telemetry of the per-material shading-bin background PSO precompiler.
    /// @return Ready/pending counts, background compile count, and fallback dispatch count.
    [[nodiscard]] ShadingBinPipelineStats getShadingBinPipelineStats() const noexcept
    {
        return m_shadingBinPipelines.getStats();
    }

    /// @brief Stage 6 (`passes/LightingPasses.cpp`): adds `Atmosphere*`, `RasterLights`, the `LightGrid*` build,
    /// `SSAO`,
    ///        `SSAOBlur`, and `DeferredLighting`.
    /// @copydetails addFrameSetup()
    static void
        addLightingPasses(gp::rdg::RDGBuilder& builder, gp::rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Stage 7 (`passes/PostProcessPasses.cpp`): rotates the TAA and exposure histories and adds TAA,
    ///        auto-exposure, and bloom.
    /// @copydetails addFrameSetup()
    static void addPostProcessPasses(
        gp::rdg::RDGBuilder& builder, gp::rdg::RDGTextureHandle backBuffer, void* userData
    ) noexcept;

    /// @brief Stage 8 (`passes/DebugOutputPasses.cpp`): adds `Tonemap`, `BufferVisualization`, or
    ///        `DebugTextureInspect` into the output target, and completes `SceneTextures`.
    /// @param[in,out] builder Builder with an active graph.
    /// @param[in] backBuffer Imported swapchain backbuffer, or invalid when headless (`SceneViewOutput` overrides it).
    /// @param[in] userData The `DeferredRenderer` instance.
    static void
        addOutputPasses(gp::rdg::RDGBuilder& builder, gp::rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Fullscreen output pipelines at once: (tonemap, buffer visualization, debug inspect) x target formats.
    static constexpr gp::UInt32 kMaxOutputPipelines = 12u;

    /// @brief Fullscreen pipeline writing one output format with one pixel shader.
    struct OutputPipeline
    {
        /// @brief Pixel shader (`tonemapPS` or `bufferVisualizationPS`).
        gp::rdg::ShaderAssetHandle pixelShader{};

        /// @brief Color target format.
        gp::rhi::PixelFormat format{ gp::rhi::PixelFormat::Unknown };

        /// @brief Pipeline-relevant color target flags (`SRGB`, `Shared`).
        gp::rhi::resource::TextureCreateFlags flags{ gp::rhi::resource::TextureCreateFlags::None };

        /// @brief Registered pipeline.
        gp::rdg::PipelineHandle pipeline{};
    };

    /// @brief Creates the fixed-function states and registers every pipeline but the fullscreen output ones.
    /// @details No-op when already built for the current shader set; rebuilds when the host changed the handles.
    /// @return True when the pipelines exist for `m_settings.shaders`.
    [[nodiscard]] bool ensurePipelines() noexcept;

    /// @brief Returns the fullscreen pipeline drawing `pixelShader` into a color target, registering it on first use.
    /// @param[in] format Color target format.
    /// @param[in] flags Color target creation flags.
    /// @param[in] pixelShader Pixel shader, paired with `tonemapVS`.
    /// @return Pipeline handle, or an invalid handle when every slot is taken.
    [[nodiscard]] gp::rdg::PipelineHandle findOrRegisterOutputPipeline(
        gp::rhi::PixelFormat format, gp::rhi::resource::TextureCreateFlags flags, gp::rdg::ShaderAssetHandle pixelShader
    ) noexcept;

    /// @brief Unregisters every pipeline and releases the fixed-function states.
    void releasePipelines() noexcept;

    /// @brief Returns the graphics pipeline drawing a compiled material's `Compiled` raster bin (P8.1).
    /// @details Registered on first use with the `VisBufferPass*Masked` state (depth load, visibility target).
    /// @note Render thread, while building the graph.
    /// @param[in] shaderId `MaterialShaderId` of a `Ready` shader that `needsCompiledRaster`.
    /// @param[in] vertexStage Its `rasterVS` or `rasterMS`.
    /// @param[in] pixelStage Its `rasterPS` or `rasterMeshPS`.
    /// @param[in] fill `0` solid, `1` wireframe.
    /// @param[in] isMesh True for the mesh-shader programs.
    /// @return The pipeline, or an invalid handle when either stage is invalid.
    [[nodiscard]] gp::rdg::PipelineHandle getCompiledRasterPipeline(
        gp::UInt32 shaderId,
        gp::rdg::ShaderAssetHandle vertexStage,
        gp::rdg::ShaderAssetHandle pixelStage,
        gp::UInt32 fill,
        bool isMesh
    ) noexcept;

    /// @brief A program linking the material switch (P8.6) and the pipeline built from it.
    struct MaterialSwitchPipeline
    {
        gp::rdg::ShaderAssetHandle shader{};   ///< Program the pipeline was built from.
        gp::rdg::PipelineHandle pipeline{};    ///< Registered pipeline.
    };

    /// @brief Picks the material switch build of the live path tracer or of the card pixel shader when
    ///        `r.Material.UseCompiled` is on and it is compiled, else the uber build.
    /// @details Registers and warms the pipeline when the host rebuilt the switch.
    /// @note Render thread, while building the graph.
    /// @param[in] resources Resource manager holding the material shaders.
    /// @param[in] isPathTrace True for the path tracer, false for the card pixel shader.
    /// @return Program and pipeline to use.
    [[nodiscard]] MaterialSwitchPipeline
        resolveMaterialSwitchPipeline(const GpuResourceManager& resources, bool isPathTrace) noexcept;

    /// @brief Releases any extracted cross-frame history resources back to the host pool.
    void releaseHistoryResources() noexcept;

    DeferredRendererSettings m_settings{};

    /// @brief Host whose shader registry and PSO cache the pipelines live in (set by `registerPasses()`).
    gp::rdg::RDGHost* m_host{ nullptr };

    /// @brief Shader set the registered pipelines were built from.
    DeferredRendererShaders m_builtShaders{};

    /// @brief Opaque blend state.
    gp::rhi::pipeline::BlendStateRef m_opaqueBlend{};

    /// @brief Solid (`[0]`) and wireframe (`[1]`) unculled rasterizer states.
    gp::rhi::pipeline::RasterizerStateRef m_rasterizerStates[2]{};

    /// @brief Depth-biased rasterizer state for directional shadow cascades.
    gp::rhi::pipeline::RasterizerStateRef m_shadowRasterizerState{};

    /// @brief Depth-writing `LessEqual` state of the pre-pass and shadow cascades.
    gp::rhi::pipeline::DepthStencilStateRef m_depthWriteState{};

    /// @brief Read-only `Equal` state of the G-buffer and velocity passes.
    gp::rhi::pipeline::DepthStencilStateRef m_depthEqualState{};

    /// @brief Depth-disabled state of the fullscreen output passes.
    gp::rhi::pipeline::DepthStencilStateRef m_depthDisabledState{};

    /// @brief Bilinear wrap sampler of the material textures.
    gp::rhi::pipeline::SamplerStateRef m_materialSampler{};

    /// @brief Bilinear clamp-to-edge sampler for IBL, TAA history, and bloom filtering.
    gp::rhi::pipeline::SamplerStateRef m_clampLinearSampler{};

    /// @brief Point clamp-to-edge sampler for shadow-map and depth sampling.
    gp::rhi::pipeline::SamplerStateRef m_clampPointSampler{};

    /// @brief Persistent instance buffers, updated by the `SceneUpload` + `SceneScatterUpload` passes.
    gp::UniquePtr<GpuScene> m_gpuScene{};

    /// @brief Gathers the seed and specialized traversal pipelines, shaders and Hi-Z sampler of
    ///        `ClusterDagTraverse.hlsl` for `domain`.
    /// @details Lazily registers the specialized compute pipelines in `RuntimePSOCache` on first use; bounded by
    ///          `ClusterDagTraverseDomain::kSpecializationVariantCount`.
    /// @param[in] settings Settings that own the shader handles.
    /// @param[in] domain Specialization domain matching this dispatch's views and cull pass.
    /// @return The shaders and specialized pipelines for this traversal.
    [[nodiscard]] deferred::ClusterDagTraversalShaders getClusterDagTraversalShaders(
        const DeferredRendererSettings& settings, const ClusterDagTraverseDomain& domain
    ) noexcept;

    /// @brief Looks up or lazily registers a specialized compute pipeline in `table` for `domain`.
    /// @param[in] shader Compute shader handle.
    /// @param[in] domain Specialization domain supplying `toSpecializationId()` and constants.
    /// @param[in,out] table Bounded table indexed by `domain.toSpecializationId()`.
    /// @return Specialized pipeline handle, or invalid when `shader` or `m_psoCache` is unavailable.
    [[nodiscard]] gp::rdg::PipelineHandle findOrRegisterClusterDagPipeline(
        gp::rdg::ShaderAssetHandle shader,
        const ClusterDagTraverseDomain& domain,
        gp::Array<gp::rdg::PipelineHandle, ClusterDagTraverseDomain::kSpecializationVariantCount>& table
    ) noexcept;

    /// @brief Shadow-cascade depth pipeline.
    gp::rdg::PipelineHandle m_shadowPipeline{};

    /// @brief Depth-only Cluster DAG shadow-cascade graphics pipeline (`NG-502`).
    gp::rdg::PipelineHandle m_clusterShadowPipeline{};

    /// @brief Depth pre-pass Pass 1 (`Clear`) pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_depthPrePassPipelines[2]{};

    /// @brief Depth pre-pass Pass 2 (`Load`, newly disoccluded geometry) pipelines, solid (`[0]`) and wireframe
    /// (`[1]`).
    gp::rdg::PipelineHandle m_depthPrePassLoadPipelines[2]{};

    /// @brief G-buffer pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_gbufferPipelines[2]{};

    /// @brief Screen-space velocity pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_velocityPipelines[2]{};

    /// @brief Vertex-pulling cluster depth pre-pass pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_clusterDepthPrePassPipelines[2]{};

    /// @brief Vertex-pulling cluster Pass 2 depth pre-pass pipelines (`Load`), solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_clusterDepthPrePassLoadPipelines[2]{};

    /// @brief Vertex-pulling cluster G-buffer pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_clusterGbufferPipelines[2]{};

    /// @brief Vertex-pulling cluster velocity pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_clusterVelocityPipelines[2]{};

    /// @brief `VK_EXT_mesh_shader` cluster depth pre-pass pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_meshDepthPrePassPipelines[2]{};

    /// @brief `VK_EXT_mesh_shader` cluster Pass 2 depth pre-pass pipelines (`Load`), solid (`[0]`) and wireframe
    /// (`[1]`).
    gp::rdg::PipelineHandle m_meshDepthPrePassLoadPipelines[2]{};

    /// @brief `VK_EXT_mesh_shader` cluster G-buffer pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_meshGbufferPipelines[2]{};

    /// @brief `VK_EXT_mesh_shader` cluster velocity pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_meshVelocityPipelines[2]{};

    /// @brief Vertex-pulling Visibility Buffer Pass 1 (`Clear`) pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_visBufferPipelines[2]{};

    /// @brief Vertex-pulling Visibility Buffer Pass 2 (`Load`) pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_visBufferLoadPipelines[2]{};

    /// @brief Fixed-function opaque vertex-pulling Visibility Buffer Pass 1 (`Clear`) pipelines, solid (`[0]`) and
    ///        wireframe (`[1]`).
    gp::rdg::PipelineHandle m_visBufferOpaquePipelines[2]{};

    /// @brief Fixed-function opaque vertex-pulling Visibility Buffer Pass 2 (`Load`) pipelines, solid (`[0]`) and
    ///        wireframe (`[1]`).
    gp::rdg::PipelineHandle m_visBufferOpaqueLoadPipelines[2]{};

    /// @brief `VK_EXT_mesh_shader` Visibility Buffer Pass 1 (`Clear`) pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_meshVisBufferPipelines[2]{};

    /// @brief `VK_EXT_mesh_shader` Visibility Buffer Pass 2 (`Load`) pipelines, solid (`[0]`) and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_meshVisBufferLoadPipelines[2]{};

    /// @brief Fixed-function opaque `VK_EXT_mesh_shader` Visibility Buffer Pass 1 (`Clear`) pipelines, solid (`[0]`)
    ///        and wireframe (`[1]`).
    gp::rdg::PipelineHandle m_meshVisBufferOpaquePipelines[2]{};

    /// @brief Fixed-function opaque `VK_EXT_mesh_shader` Visibility Buffer Pass 2 (`Load`) pipelines, solid (`[0]`) and
    ///        wireframe (`[1]`).
    gp::rdg::PipelineHandle m_meshVisBufferOpaqueLoadPipelines[2]{};

    /// @brief GPU Scene scatter-upload compute pipeline.
    gp::rdg::PipelineHandle m_sceneScatterUploadPipeline{};

    /// @brief GPU TLSF compaction copy compute pipeline (GPU Scene payload defrag).
    gp::rdg::PipelineHandle m_gpuTlsfCopyPipeline{};

    /// @brief Ray tracing cut stream-out compute pipeline.
    gp::rdg::PipelineHandle m_clusterStreamOutPipeline{};

    /// @brief GPU skinning compute pipeline.
    gp::rdg::PipelineHandle m_skinVerticesPipeline{};

    /// @brief GPU hierarchical spatial-hash block/cell culling compute pipeline.
    gp::rdg::PipelineHandle m_spatialHashCullPipeline{};

    /// @brief GPU instance frustum + Hi-Z culling compute pipeline.
    gp::rdg::PipelineHandle m_instanceCullPipeline{};

    /// @brief GPU two-level cluster culling compute pipeline.
    gp::rdg::PipelineHandle m_clusterCullPipeline{};

    /// @brief Cluster DAG seed compute pipeline.
    gp::rdg::PipelineHandle m_clusterDagSeedPipeline{};

    /// @brief Cluster DAG seed culling compute pipeline.
    gp::rdg::PipelineHandle m_clusterDagSeedCullPipeline{};

    /// @brief Bounded table of specialized Cluster DAG BVH traversal compute pipelines indexed by
    ///        `ClusterDagTraverseDomain::toSpecializationId()`.
    gp::Array<gp::rdg::PipelineHandle, ClusterDagTraverseDomain::kSpecializationVariantCount>
        m_clusterDagTraversePipelines{};

    /// @brief Bounded table of specialized Cluster DAG Pass-2 occluded-cluster Hi-Z re-test compute pipelines.
    gp::Array<gp::rdg::PipelineHandle, ClusterDagTraverseDomain::kSpecializationVariantCount>
        m_clusterDagRetestClustersPipelines{};

    /// @brief Single-pass full-chain conservative Hi-Z pyramid builder compute pipeline.
    gp::rdg::PipelineHandle m_buildHzbPipeline{};

    /// @brief Pipelines of the atmosphere shaders, in the order of `kAtmosphereShaders` (`DeferredRenderer.cpp`).
    gp::Array<gp::rdg::PipelineHandle, 7u> m_atmospherePipelines{};

    /// @brief `BuildEnergyLut.hlsl` pipeline.
    gp::rdg::PipelineHandle m_buildEnergyLutPipeline{};

    /// @brief Froxel light grid count compute pipeline (`LightGridBuild.hlsl:countCS`).
    gp::rdg::PipelineHandle m_lightGridCountPipeline{};

    /// @brief Froxel light grid prefix-sum compute pipeline (`LightGridBuild.hlsl:prefixSumCS`).
    gp::rdg::PipelineHandle m_lightGridPrefixSumPipeline{};

    /// @brief Froxel light grid scatter compute pipeline (`LightGridBuild.hlsl:scatterCS`).
    gp::rdg::PipelineHandle m_lightGridScatterPipeline{};

    /// @brief Short-range screen-space bent-normal AO compute pipeline.
    gp::rdg::PipelineHandle m_bentNormalAoPipeline{};

    /// @brief Lighting compute pipeline.
    gp::rdg::PipelineHandle m_lightingPipeline{};

    /// @brief Visibility Buffer tile indirect-args clear compute pipeline.
    gp::rdg::PipelineHandle m_visTileClearPipeline{};

    /// @brief Visibility Buffer 8x8 tile material classification compute pipeline.
    gp::rdg::PipelineHandle m_visTileClassifyPipeline{};

    /// @brief Visibility Buffer tile/material-binned indirect compute shading pipeline.
    gp::rdg::PipelineHandle m_visBufferShadePipeline{};

    /// @brief Per-material shading-bin pixel count compute pipeline.
    gp::rdg::PipelineHandle m_shadingBinCountPipeline{};

    /// @brief Per-material shading-bin prefix-sum reserve compute pipeline.
    gp::rdg::PipelineHandle m_shadingBinReservePipeline{};

    /// @brief Per-material shading-bin pixel scatter compute pipeline.
    gp::rdg::PipelineHandle m_shadingBinScatterPipeline{};

    /// @brief Background PSO precompiler for `VisBufferShadeBin.hlsl` with pre-warmed sky and fallback pipelines.
    ShadingBinPipelineCache m_shadingBinPipelines{};

    /// @brief Compute software rasterizer 64-bit buffer clear pipeline.
    gp::rdg::PipelineHandle m_swRasterClearPipeline{};

    /// @brief Compute software rasterizer micropolygon pipeline (`kSpecAlphaMasked = 0`, fixed-function opaque).
    gp::rdg::PipelineHandle m_swRasterPipeline{};

    /// @brief Compute software rasterizer micropolygon pipeline (`kSpecAlphaMasked = 1`, alpha-masked).
    gp::rdg::PipelineHandle m_swRasterMaskedPipeline{};

    /// @brief Raster-binning prepare compute pipeline (`RasterBinBuild.hlsl:prepareCS`).
    gp::rdg::PipelineHandle m_rasterBinPreparePipeline{};

    /// @brief Raster-binning HW cluster partition compute pipeline (`RasterBinBuild.hlsl:binHwCS`).
    gp::rdg::PipelineHandle m_rasterBinHwPipeline{};

    /// @brief Raster-binning SW cluster partition compute pipeline (`RasterBinBuild.hlsl:binSwCS`).
    gp::rdg::PipelineHandle m_rasterBinSwPipeline{};

    /// @brief One compiled material's raster pipeline (`getCompiledRasterPipeline`).
    struct CompiledRasterPipeline
    {
        gp::UInt32 shaderId{ 0u };            ///< `MaterialShaderId`.
        gp::UInt32 fill{ 0u };                ///< `0` solid, `1` wireframe.
        bool isMesh{ false };                 ///< Mesh-shader programs.
        gp::rdg::PipelineHandle pipeline{};   ///< Registered pipeline.
    };

    /// @brief Pipeline state of `m_visBufferLoadPipelines`, reused by the compiled raster pipelines.
    gp::rhi::pipeline::GraphicsPipelineStateInitializer m_visBufferLoadInitializers[2]{};

    /// @brief Compiled material raster pipelines; a handful of masked / WPO shapes, so lookups are linear.
    gp::Vector<CompiledRasterPipeline> m_compiledRasterPipelines{};

    /// @brief Compute HW + SW Visibility Buffer depth export pipeline (`VisBufferDepthExport.hlsl:mainCS`).
    gp::rdg::PipelineHandle m_visBufferDepthExportPipeline{};

    /// @brief Virtual Geometry pixel-pick and hierarchy-depth histogram compute pipeline.
    gp::rdg::PipelineHandle m_vgInspectPipeline{};

    /// @brief Virtual Shadow Map per-frame requested-flag clear compute pipeline.
    gp::rdg::PipelineHandle m_vsmClearRequestedPipeline{};

    /// @brief Virtual Shadow Map screen-space page marking compute pipeline.
    gp::rdg::PipelineHandle m_vsmMarkPagesPipeline{};

    /// @brief Virtual Shadow Map hardware page raster graphics pipeline (`VsmPageRasterHw.hlsl`).
    gp::rdg::PipelineHandle m_vsmRasterHwPipeline{};

    /// @brief Virtual Shadow Map software micropolygon shadow raster compute pipeline (`VsmRasterShadow.hlsl`).
    gp::rdg::PipelineHandle m_vsmRasterSwPipeline{};

    /// @brief Virtual Shadow Map per-page 7-mip HZB builder compute pipeline (`VsmPageHzb.hlsl`).
    gp::rdg::PipelineHandle m_vsmPageHzbPipeline{};

    /// @brief Virtual Shadow Map GPU cache invalidation compute pipeline (`VsmCacheInvalidation.hlsl`).
    gp::rdg::PipelineHandle m_vsmCacheInvalidatePipeline{};

    /// @brief Virtual Shadow Map dirty-page depth commit compute pipeline (`VsmPageCommit.hlsl`).
    gp::rdg::PipelineHandle m_vsmPageCommitPipeline{};

    /// @brief Virtual Shadow Map SMRT contact-hardening projection compute pipeline (`VsmProjection.hlsl`).
    gp::rdg::PipelineHandle m_vsmProjectPipeline{};

    /// @brief `m_vsmProjectPipeline` with ray traced shadows past the clipmaps.
    gp::rdg::PipelineHandle m_vsmProjectHwrtPipeline{};

    /// @brief Temporal anti-aliasing compute pipeline.
    gp::rdg::PipelineHandle m_taaPipeline{};

    /// @brief Luminance histogram accumulation compute pipeline.
    gp::rdg::PipelineHandle m_histogramPipeline{};

    /// @brief Auto-exposure adaptation compute pipeline.
    gp::rdg::PipelineHandle m_autoExposurePipeline{};

    /// @brief Bloom downsample compute pipeline.
    gp::rdg::PipelineHandle m_bloomDownsamplePipeline{};

    /// @brief Bloom upsample compute pipeline.
    gp::rdg::PipelineHandle m_bloomUpsamplePipeline{};
    gp::rdg::PipelineHandle m_localExposureBuildPipeline{};
    gp::rdg::PipelineHandle m_localExposureBlurPipeline{};
    gp::rdg::PipelineHandle m_combineLutsPipeline{};
    gp::rdg::PipelineHandle m_fftBloomKernelPipeline{};
    gp::rdg::PipelineHandle m_fftBloomSpectrumPipeline{};
    gp::rdg::PipelineHandle m_fftBloomResolvePipeline{};

    /// @brief Fullscreen output pipelines per (target format, pixel shader).
    OutputPipeline m_outputPipelines[kMaxOutputPipelines]{};

    /// @brief Live entries of `m_outputPipelines`.
    gp::UInt32 m_outputPipelineCount{ 0u };

    /// @brief Extracted HDR TAA color history from the previous frame.
    gp::rdg::RDGPooledTextureHandle m_taaHistory{};

    /// @brief Extraction slot populated when the active frame's TAA pass executes.
    gp::rdg::RDGPooledTextureHandle m_pendingTaaHistory{};

    /// @brief Width in pixels of `m_taaHistory`.
    gp::UInt32 m_taaHistoryWidth{ 0u };

    /// @brief Height in pixels of `m_taaHistory`.
    gp::UInt32 m_taaHistoryHeight{ 0u };

    /// @brief Extracted temporally resolved selection mask from the previous frame (`SelectionMask`).
    gp::rdg::RDGPooledTextureHandle m_selectionHistory{};

    /// @brief Extraction slot populated when the active frame's `SelectionMaskResolve` pass executes.
    gp::rdg::RDGPooledTextureHandle m_pendingSelectionHistory{};

    /// @brief Width in pixels of `m_selectionHistory`.
    gp::UInt32 m_selectionHistoryWidth{ 0u };

    /// @brief Height in pixels of `m_selectionHistory`.
    gp::UInt32 m_selectionHistoryHeight{ 0u };

    /// @brief Extracted auto-exposure buffer from the previous frame.
    gp::rdg::RDGPooledBufferHandle m_exposureHistory{};

    /// @brief Extraction slot populated when the active frame's auto-exposure pass executes.
    gp::rdg::RDGPooledBufferHandle m_pendingExposureHistory{};

    /// @brief Extracted full-chain Hi-Z depth pyramid from the previous frame.
    gp::rdg::RDGPooledTextureHandle m_hzbHistory{};

    /// @brief Extraction slot populated when the active frame's `BuildHZB` pass executes.
    gp::rdg::RDGPooledTextureHandle m_pendingHzbHistory{};

    /// @brief Mip-0 width in texels of `m_hzbHistory`.
    gp::UInt32 m_hzbHistoryWidth{ 0u };

    /// @brief Mip-0 height in texels of `m_hzbHistory`.
    gp::UInt32 m_hzbHistoryHeight{ 0u };

    /// @brief Live hybrid path tracing compute pipeline (`DeferredPathTrace.hlsl`).
    gp::rdg::PipelineHandle m_pathTraceLivePipeline{};

    /// @brief Hierarchical spatial-hash scene culling extension (registered first in `m_sceneExtensions`).
    SceneCullingExtension m_sceneCullingExtension{};

    /// @brief Virtual geometry page streaming bindings (registered in `m_sceneExtensions`).
    PageStreamingExtension m_pageStreamingExtension{};

    /// @brief Hardware ray tracing scene, synced while `DeferredViewData::usePathTracing` (registered in
    ///        `m_sceneExtensions`).
    RayTracingSceneExtension m_rayTracingSceneExtension{};

    /// @brief GPU skinning of `RenderInstanceFlags::Skinned` instances; driven by the culling stage around the GPU
    ///        Scene sync (not a registered scene extension: it must run before that sync).
    SkinningSceneExtension m_skinning{};

    /// @brief Global illumination scene state, driven by `r.Gi.Method` (registered in `m_sceneExtensions`).
    GiSceneExtension m_giSceneExtension{};

    /// @brief Scene extensions driven each shaded frame, in registration order.
    SceneExtensionRegistry m_sceneExtensions{};

    /// @brief Persistent GPU Light Tree / Alias Table manager for live path tracing & ReSTIR.
    gp::UniquePtr<LightTreeManager> m_lightTree{};

    /// @brief Raster lights packed at graph build and copied to the GPU by `RasterLights` (capacity kept per frame).
    gp::Vector<GpuLight> m_rasterLightStaging{};

    /// @brief Emissive draws uploaded for GI ray hits; kept until the graph has run.
    gp::Vector<GiEmissiveDraw> m_giEmissiveDraws{};

    /// @brief Extracted `R32G32B32A32_Float` path tracing temporal history texture from the previous frame.
    gp::rdg::RDGPooledTextureHandle m_ptHistory{};

    /// @brief Extraction slot populated when the active frame's `PathTracing` pass executes.
    gp::rdg::RDGPooledTextureHandle m_pendingPtHistory{};

    /// @brief Width/height in pixels of `m_ptHistory`.
    gp::UInt32 m_ptHistoryWidth{ 0u };
    gp::UInt32 m_ptHistoryHeight{ 0u };

    /// @brief Frames accumulated before the current one; `0` right after a reset.
    gp::UInt32 m_ptAccumFrameCount{ 0u };

    /// @brief Hash of everything the accumulated image depends on: a change restarts the accumulation.
    gp::UInt64 m_ptAccumulationKey{ 0u };

    /// @brief Samples per pixel in the path traced image of the last built frame.
    gp::UInt32 m_ptSampleCount{ 0u };

    /// @brief Cached FNV-1a hash of scene lights to trigger `LightTreeManager` re-upload when lights add/move/change.
    gp::UInt64 m_ptLastLightsHash{ 0u };

    /// @brief Frozen culling camera state (captured when `settings.freezeCulling` transitions from false to true).
    bool m_hasFrozenCullCamera{ false };
    gp::math::Matrix4x4F m_frozenCullViewProj{};
    gp::Float32 m_frozenCullCameraPos[3]{};
    gp::Float32 m_frozenTanHalfFov{ 0.57735f };

    /// @brief Readback ring of the cluster-DAG GPU stats (payload layout private to the culling stage).
    gp::rdg::RDGReadbackBufferRing m_dagStatsReadback{};

    /// @brief Non-blocking ring buffer reading back `VirtualGeometryInspectData` (pixel pick + LOD histogram).
    gp::rdg::RDGReadbackRing<VirtualGeometryInspectData> m_vgInspectReadback{};

    /// @brief Latest GPU readback of the Virtual Geometry pixel picker and hierarchy-depth histogram.
    VirtualGeometryInspectData m_lastVgInspectData{};

    /// @brief True while the Virtual Geometry inspection pass is requested.
    bool m_vgInspectEnabled{ false };

    /// @brief Requested pick pixel X in render-target coordinates.
    gp::UInt32 m_vgInspectPickX{ 0u };

    /// @brief Requested pick pixel Y in render-target coordinates.
    gp::UInt32 m_vgInspectPickY{ 0u };
    ClusterDagLiveStats m_clusterDagStats{};

    /// @brief `ShaderPrintDraw.hlsl:rasterLinesCS` pipeline (invalid without the shader).
    gp::rdg::PipelineHandle m_shaderPrintLinesPipeline{};

    /// @brief `ShaderPrintDraw.hlsl:rasterGlyphsCS` pipeline (invalid without the shader).
    gp::rdg::PipelineHandle m_shaderPrintGlyphsPipeline{};

    /// @brief GPU to CPU message ring; shaders send through `CullingData::gpuMessages`.
    GpuMessaging m_gpuMessaging{};

    /// @brief Logs each GPU overflow kind once (handlers registered on `m_gpuMessaging` by the constructor).
    GpuOverflowReporter m_overflowReporter{};

    /// @brief Copy of the inspected texture's requested version (armed by frame setup, read by the output stage).
    VisualizeTextureCapture m_visualizeCapture{};

    /// @brief Persistent Virtual Shadow Map physical page pool (`Texture2DArray`, lazily allocated when enabled).
    gp::UniquePtr<VsmPhysicalPagePool> m_vsmPagePool{};

    /// @brief Persistent per-level directional clipmap scroll states (P4.3).
    VsmClipmapLevelState m_vsmClipmapStates[kVsmClipmapCount]{};

    /// @brief Clipmap levels added to every pixel's choice, so the requested pages fit the pool.
    gp::UInt32 m_vsmLevelBias{ 0u };

    /// @brief First frame `m_vsmLevelBias` may change again: the page count answers a change some frames later.
    gp::UInt64 m_vsmLevelBiasHoldFrame{ 0u };

    /// @brief Non-blocking ring buffer reading back `VsmMarkFeedback` (stats + unique GPU-marked virtual pages).
    gp::rdg::RDGReadbackRing<VsmMarkFeedback> m_vsmMarkStatsReadback{};

    /// @brief Latest GPU readback of `VsmMarkFeedback`.
    VsmMarkFeedback m_lastVsmMarkFeedback{};

    /// @brief Latest per-frame Virtual Shadow Map page pool telemetry snapshot for the editor and diagnostics.
    VsmPoolStats m_vsmPoolStats{};

    /// @brief P5.3–P5.8 + P6.1–P6.5 Dynamic GI & Stochastic Many-Lights compute pipelines (optional, active under
    ///        `r.Gi.Method Dynamic|SSGI`).
    gp::rdg::PipelineHandle m_globalSdfComposePipeline{};
    gp::rdg::PipelineHandle m_surfaceCacheCapturePipeline{};
    gp::rdg::PipelineHandle m_surfaceCacheCardPipeline{};
    gp::rdg::PipelineHandle m_surfaceCacheDirectLightingPipeline{};
    gp::rdg::PipelineHandle m_surfaceCacheRadiosityPipeline{};
    gp::rdg::PipelineHandle m_surfaceCacheCombinePipeline{};
    gp::rdg::PipelineHandle m_stochasticTileClassifyPipeline{};
    gp::rdg::PipelineHandle m_screenProbePlacePipeline{};
    gp::rdg::PipelineHandle m_screenProbeTracePipeline{};
    gp::rdg::PipelineHandle m_screenProbeTraceHwrtPipeline{};
    gp::rdg::PipelineHandle m_screenProbeFilterPipeline{};
    gp::rdg::PipelineHandle m_screenProbeInterpolatePipeline{};
    gp::rdg::PipelineHandle m_radianceCacheTracePipeline{};
    gp::rdg::PipelineHandle m_giReflectionTracePipeline{};
    gp::rdg::PipelineHandle m_giReflectionTraceHwrtPipeline{};
    gp::rdg::PipelineHandle m_giReflectionDenoisePipeline{};
    gp::rdg::PipelineHandle m_translucencyVolumeInjectPipeline{};
    gp::rdg::PipelineHandle m_stochasticLightsSamplePipeline{};
    gp::rdg::PipelineHandle m_stochasticLightsTracePipeline{};
    gp::rdg::PipelineHandle m_stochasticLightsTraceHwrtPipeline{};
    gp::rdg::PipelineHandle m_stochasticLightsDenoisePipeline{};
    gp::rdg::PipelineHandle m_dynamicGiCompositePipeline{};

    /// @brief Persistent P5.3–P5.8 + P6.1–P6.5 temporal histories, SDF atlas/clipmap, surface cache, and world radiance
    ///        cache.
    MeshSdfAtlas m_meshSdfAtlas{};
    GlobalSdfClipmap m_globalSdfClipmap{};
    SurfaceCacheAtlas m_surfaceCacheAtlas{};

    /// @brief Material table revision and card pixel shader the cards were captured with; a change recaptures them.
    gp::UInt64 m_surfaceCacheMaterialRevision{ 0u };
    gp::rdg::ShaderAssetHandle m_surfaceCacheCardShader{};

    /// @brief Fixed-function state of the card raster pipelines, uber and switch.
    gp::rhi::pipeline::GraphicsPipelineStateInitializer m_surfaceCacheCardInitializer{};

    /// @brief Pipelines of the material switch programs.
    MaterialSwitchPipeline m_pathTraceSwitch{};
    MaterialSwitchPipeline m_surfaceCacheCardSwitch{};
    StochasticLightingHistory m_stochasticFrontEndHistory{};
    ScreenProbeHistory m_screenProbeHistory{};
    RadianceCache m_radianceCache{};

    /// @brief Layered BSDF multi-scatter energy tables, built on the first shaded frame.
    EnergyConservationLut m_energyLut{};

    /// @brief Medium tables and captured sky atlases.
    AtmosphereResources m_atmosphere{};

    /// @brief This frame's lights as they arrive through the atmosphere (`ShadedView::analyticLights` views it).
    gp::Vector<GpuLight> m_atmosphereLights{};

    /// @brief Readback of the sky and ground radiance, for the global illumination passes that take the sky as
    /// constants.
    gp::rdg::RDGReadbackRing<DistantSkyLight> m_distantSkyReadback{};

    /// @brief Last sky and ground radiance read back; black until the first one arrives.
    DistantSkyLight m_distantSkyLight{};

    /// @brief Readback of `ExposureBuffer`: the pre-exposure is a constant of every shader that writes scene color.
    gp::rdg::RDGReadbackRing<ExposureData> m_exposureReadback{};

    /// @brief Baked color grading and tone curve.
    CachedTexture m_colorLut{};

    /// @brief Spectrum of the lens glare of the frequency domain bloom.
    CachedTexture m_fftBloomKernel{};

    /// @brief Last exposure read back.
    ExposureData m_exposureData{};

    /// @brief Factor this frame's scene color is stored with.
    gp::Float32 m_preExposure{ 1.0f };

    /// @brief Factor the previous frame's scene color, and so every history of it, is stored with.
    gp::Float32 m_prevPreExposure{ 1.0f };
    GiReflectionsHistory m_giReflectionsHistory{};
    StochasticManyLightsHistory m_stochasticManyLightsHistory{};

    /// @brief Previous frame's extracted HDR scene color for multi-bounce screen-space GI & reflection traces.
    gp::rdg::RDGPooledTextureHandle m_giPrevSceneColor{};
    gp::rdg::RDGPooledTextureHandle m_pendingGiPrevSceneColor{};
    /// @brief Depth of the frame `m_giPrevSceneColor` comes from, to tell uncovered surfaces from reprojected ones.
    gp::rdg::RDGPooledTextureHandle m_giPrevSceneDepth{};
    gp::rdg::RDGPooledTextureHandle m_pendingGiPrevSceneDepth{};
    gp::UInt32 m_giPrevSceneColorWidth{ 0u };
    gp::UInt32 m_giPrevSceneColorHeight{ 0u };

    friend void deferred::addDynamicGiAndStochasticLightingStage(
        gp::rdg::RDGBuilder&,
        DeferredRenderer&,
        gp::rdg::RDGTextureHandle,
        gp::rdg::RDGTextureHandle,
        gp::rdg::RDGTextureHandle,
        gp::rdg::RDGTextureHandle,
        gp::rdg::RDGTextureHandle,
        gp::rdg::RDGTextureHandle,
        gp::rdg::RDGTextureHandle,
        gp::rdg::RDGBufferHandle,
        gp::UInt32,
        gp::rdg::RDGTextureHandle
    ) noexcept;
};

}   // namespace gp::renderer
