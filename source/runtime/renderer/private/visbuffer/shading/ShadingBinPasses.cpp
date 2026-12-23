// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file ShadingBinPasses.cpp
/// @brief Per-material Visibility Buffer shading-bin passes (P3.6): count -> prefix-sum reserve -> scatter ->
///        per-bin indirect compute shading with background PSO precompilation and fallback material.

#include "visbuffer/shading/ShadingBinPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandTypes.hpp"   // IWYU pragma: keep
#include "console/AutoConsoleVariable.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "lighting/lightgrid/LightGridPasses.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/GpuScene.hpp"
#include "shaders/RDGShaderParameterBinder.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "transfer/RDGClearPasses.hpp"
#include "visbuffer/VisibilityBuffer.hpp"   // IWYU pragma: keep
#include <bit>

namespace gp::renderer::deferred
{

namespace
{

/// @brief Shades material bins through their compiled material shader once it is ready (P8.1); 0 keeps every bin on
///        the fixed-function uber shader.
gp::console::AutoConsoleVariable<bool> g_cvarMaterialUseCompiled(
    "r.Material.UseCompiled",
    true,
    "Shade materials with their compiled material shader once ready (0 = fixed-function uber shader for every bin)."
);

constexpr gp::UInt32 kIBLQuadrantSize = 256u;

/// @brief `$Globals` of `VisBufferShadeBin.hlsl` (544 bytes).
struct VisShadeBinGlobals
{
    gp::Float32 viewProjection[16]{};
    gp::Float32 inverseViewProjection[16]{};
    gp::Float32 currUnjitteredViewProj[16]{};
    gp::Float32 prevUnjitteredViewProj[16]{};
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};
    gp::Float32 cascadeSplits[DeferredRenderer::kShadowCascadeCount]{};
    gp::Float32 shadowParams[4]{};
    gp::Float32 cameraPosition[4]{};
    gp::UInt32 targetSize[4]{};
    gp::UInt32 shadeParams[4]{};
    GeometryPoolAddresses geometryPool{};
    LightGridParams lightGrid{};
    gp::Float32 exposure[4]{};
};

/// @brief Shader parameters of `ShadingBinBuild.hlsl:countCS`.
GP_BEGIN_SHADER_PARAMS(ShadingBinCountParams)
GP_CONSTANTS(ShadingBinBuildParams, globals)
GP_TEXTURE(gVisibilityBuffer)
GP_SRV_BUFFER(gVisibleClusters)
GP_UAV_BUFFER(gShadingBinCounts)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `ShadingBinBuild.hlsl:reserveCS`.
GP_BEGIN_SHADER_PARAMS(ShadingBinReserveParams)
GP_CONSTANTS(ShadingBinBuildParams, globals)
GP_SRV_BUFFER(gShadingBinCounts)
GP_UAV_BUFFER(gShadingBinMeta)
GP_UAV_BUFFER(gShadingBinWriteCursors)
GP_UAV_BUFFER(gShadingBinIndirectArgs)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `ShadingBinBuild.hlsl:scatterCS`.
GP_BEGIN_SHADER_PARAMS(ShadingBinScatterParams)
GP_CONSTANTS(ShadingBinBuildParams, globals)
GP_TEXTURE(gVisibilityBuffer)
GP_SRV_BUFFER(gVisibleClusters)
GP_SRV_BUFFER(gShadingBinMeta)
GP_UAV_BUFFER(gShadingBinWriteCursors)
GP_UAV_BUFFER(gShadingBinPixels)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `VisBufferShadeBin.hlsl:mainCS`.
GP_BEGIN_SHADER_PARAMS(VisShadeBinShaderParams)
GP_CONSTANTS(VisShadeBinGlobals, globals)
GP_TEXTURE(gVisibilityBuffer)
GP_SRV_BUFFER(gVisibleClusters)
GP_SRV_BUFFER(gWorldFromLocal)
GP_SRV_BUFFER(gInstancePayload)
GP_SRV_BUFFER(gInstanceData)
GP_SRV_BUFFER(gMaterialTable)
GP_SRV_BUFFER(gShadingBinMeta)
GP_SRV_BUFFER(gShadingBinPixels)
GP_SRV_BUFFER(gLightGridCells)
GP_TEXTURE(gShadowCascade0)
GP_TEXTURE(gShadowCascade1)
GP_TEXTURE(gShadowCascade2)
GP_TEXTURE(gShadowCascade3)
GP_TEXTURE(gSSAO)
GP_TEXTURE(gSkyIBL)
GP_TEXTURE(gEnergyLut)
GP_SAMPLER(gMaterialSampler)
GP_SAMPLER(gLinearClampSampler)
GP_UAV_TEXTURE(gSceneColor)
GP_UAV_TEXTURE(gAovBaseColor)
GP_UAV_TEXTURE(gAovWorldNormal)
GP_UAV_TEXTURE(gAovRoughnessMetallic)
GP_UAV_TEXTURE(gAovLinearDepth)
GP_UAV_TEXTURE(gAovMotionVectors)
GP_UAV_TEXTURE(gAovMaterial)
GP_SRV_BUFFER(gGeometryPagePool)
GP_SRV_BUFFER(gClusterPageFixups)
GP_SRV_BUFFER(gPageResidencyTable)
GP_SRV_BUFFER(gLightGridIndices)
GP_SRV_BUFFER(gLights)
GP_UAV_TEXTURE(gAovEmissive)
GP_TEXTURE(gVsmShadowMask)
GP_SRV_BUFFER(gMaterialParameters)   // Compiled-material builds only; the uber binding table has no slot for it.
GP_END_SHADER_PARAMS()

/// @brief Pass payload of `VisBufferShade` per-material indirect dispatch loop.
struct VisShadeBinPassData
{
    VisShadeBinShaderParams params{};
    const gp::rdg::RuntimeShaderRegistry* shaders{ nullptr };
    ShaderAssetHandle shadeShader{};
    ShadingBinPipelineCache* pipelineCache{ nullptr };
    RDGBufferHandle indirectArgs{};
    gp::UInt32 binCount{ 0u };
    ShadingBinFeatureDomain binDomains[kMaxShadingBins]{};
    ShaderAssetHandle binShaders[kMaxShadingBins]{};   ///< Ready compiled material shader per bin, else invalid.
    bool canShade{ false };
};

}   // namespace

void addVisBufferShadingBinPasses(gp::rdg::RDGBuilder& builder, const VisBufferShadingBinInputs& inputs) noexcept
{
    const DeferredRendererSettings& settings = *inputs.settings;
    const PassResources& passResources = *inputs.passResources;
    const CullingData& culling = *inputs.culling;
    const gp::UInt32 materialCount = (inputs.gpuScene != nullptr) ? inputs.gpuScene->getMaterialCount() : 0u;
    const gp::UInt32 binCount = getShadingBinCount(materialCount);
    const gp::UInt32 pixelCapacity = gp::math::max(inputs.width * inputs.height, 1u);
    const gp::UInt32 kUintStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
    const gp::UInt32 kMetaStride = static_cast<gp::UInt32>(sizeof(ShadingBinMeta));
    const gp::UInt32 kIndirectUintCount = binCount * 3u;

    const RDGBufferHandle binCountsBuf = builder.createBuffer(
        "ShadingBinCounts",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadingBinCounts", binCount * kUintStride, kUintStride, kStructuredRW
        )
    );
    const RDGBufferHandle binMetaBuf = builder.createBuffer(
        "ShadingBinMeta",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadingBinMeta", binCount * kMetaStride, kMetaStride, kStructuredRW
        )
    );
    const RDGBufferHandle binWriteCursorsBuf = builder.createBuffer(
        "ShadingBinWriteCursors",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadingBinWriteCursors", binCount * kUintStride, kUintStride, kStructuredRW
        )
    );
    const RDGBufferHandle binIndirectArgsBuf = builder.createBuffer(
        "ShadingBinIndirectArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadingBinIndirectArgs", kIndirectUintCount * kUintStride, kUintStride, kIndirectRW
        )
    );
    const RDGBufferHandle binPixelsBuf = builder.createBuffer(
        "ShadingBinPixels",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShadingBinPixels", pixelCapacity * kUintStride, kUintStride, kStructuredRW
        )
    );

    const RDGSRVHandle visibleClusters = builder.createSRV(
        culling.visibleClusters,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), culling.getVisibleClusterCapacity()
        )
    );
    const gp::UInt32 groupsX = getGroupCount(inputs.width, kShadingBinBuildTileSize);
    const gp::UInt32 groupsY = getGroupCount(inputs.height, kShadingBinBuildTileSize);

    // 1. Clear bin counts.
    static_cast<void>(gp::rdg::addClearUavPass(builder, binCountsBuf, 0u, RDGPassFlags::AsyncCompute));

    // 2. Count pixels per material bin.
    ShadingBinCountParams countParams{};
    countParams.globals.params[0] = inputs.width;
    countParams.globals.params[1] = inputs.height;
    countParams.globals.params[2] = binCount;
    countParams.gVisibilityBuffer = inputs.visibilityBuffer;
    countParams.gVisibleClusters = visibleClusters;
    countParams.gShadingBinCounts = builder.createUAV(binCountsBuf, makeStructuredBufferUAVDesc(kUintStride, binCount));
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "ShadingBinCount",
        countParams,
        gp::rdg::RDGComputeShader{
          passResources.shaders, passResources.pipelines, settings.shaders.shadingBinCountCS, inputs.countPipeline },
        gp::rdg::RDGGroupCount{ inputs.hasView ? groupsX : 0u, groupsY, 1u },
        RDGPassFlags::AsyncCompute
    ));

    // 3. Exclusive prefix sum + indirect dispatch args per bin.
    ShadingBinReserveParams reserveParams{};
    reserveParams.globals.params[0] = inputs.width;
    reserveParams.globals.params[1] = inputs.height;
    reserveParams.globals.params[2] = binCount;
    reserveParams.gShadingBinCounts =
        builder.createSRV(binCountsBuf, makeStructuredBufferSRVDesc(kUintStride, binCount));
    reserveParams.gShadingBinMeta = builder.createUAV(binMetaBuf, makeStructuredBufferUAVDesc(kMetaStride, binCount));
    reserveParams.gShadingBinWriteCursors =
        builder.createUAV(binWriteCursorsBuf, makeStructuredBufferUAVDesc(kUintStride, binCount));
    reserveParams.gShadingBinIndirectArgs =
        builder.createUAV(binIndirectArgsBuf, makeStructuredBufferUAVDesc(kUintStride, kIndirectUintCount));
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "ShadingBinReserve",
        reserveParams,
        gp::rdg::RDGComputeShader{ passResources.shaders,
                                   passResources.pipelines,
                                   settings.shaders.shadingBinReserveCS,
                                   inputs.reservePipeline },
        gp::rdg::RDGGroupCount{ inputs.hasView ? 1u : 0u, 1u, 1u },
        RDGPassFlags::AsyncCompute
    ));

    // 4. Scatter packed pixel coordinates into compacted per-bin ranges.
    const RDGSRVHandle binMetaSRV = builder.createSRV(binMetaBuf, makeStructuredBufferSRVDesc(kMetaStride, binCount));
    ShadingBinScatterParams scatterParams{};
    scatterParams.globals.params[0] = inputs.width;
    scatterParams.globals.params[1] = inputs.height;
    scatterParams.globals.params[2] = binCount;
    scatterParams.gVisibilityBuffer = inputs.visibilityBuffer;
    scatterParams.gVisibleClusters = visibleClusters;
    scatterParams.gShadingBinMeta = binMetaSRV;
    scatterParams.gShadingBinWriteCursors =
        builder.createUAV(binWriteCursorsBuf, makeStructuredBufferUAVDesc(kUintStride, binCount));
    scatterParams.gShadingBinPixels =
        builder.createUAV(binPixelsBuf, makeStructuredBufferUAVDesc(kUintStride, pixelCapacity));
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "ShadingBinScatter",
        scatterParams,
        gp::rdg::RDGComputeShader{ passResources.shaders,
                                   passResources.pipelines,
                                   settings.shaders.shadingBinScatterCS,
                                   inputs.scatterPipeline },
        gp::rdg::RDGGroupCount{ inputs.hasView ? groupsX : 0u, groupsY, 1u },
        RDGPassFlags::AsyncCompute
    ));

    // 5. Per-material indirect compute shading with background PSO precompilation and fallback material.
    VisShadeBinShaderParams shade{};
    VisShadeBinGlobals& globals = shade.globals;
    rendercore::toGpuColumnMajor(inputs.jitteredVP, globals.viewProjection);
    rendercore::toGpuColumnMajor(inputs.invJitteredVP, globals.inverseViewProjection);
    rendercore::toGpuColumnMajor(inputs.prevUnjitteredVP, globals.prevUnjitteredViewProj);
    rendercore::toGpuColumnMajor(inputs.cascadeVP, globals.cascadeViewProj);
    gp::memory::copyMemory(globals.cascadeSplits, inputs.cascadeSplits, sizeof(globals.cascadeSplits));
    globals.shadowParams[0] = inputs.enableShadows ? (1.0f / static_cast<gp::Float32>(inputs.shadowMapSize)) : 0.0f;
    globals.shadowParams[1] = 0.015f;
    globals.shadowParams[2] = 0.0005f;
    globals.shadowParams[3] = static_cast<gp::Float32>(kIBLQuadrantSize);
    globals.targetSize[0] = inputs.width;
    globals.targetSize[1] = inputs.height;
    globals.targetSize[2] = inputs.useVsmShadowMask ? 1u : 0u;
    globals.lightGrid = inputs.lightGrid->params;
    globals.exposure[0] = inputs.preExposure;
    globals.shadeParams[2] = culling.gpuSceneFrame;
    if (inputs.shadedView != nullptr)
    {
        globals.shadeParams[1] = std::bit_cast<gp::UInt32>(inputs.shadedView->timeSeconds);
        globals.shadeParams[3] = std::bit_cast<gp::UInt32>(inputs.shadedView->materialTextureMipBias);
        globals.targetSize[3] =
            std::bit_cast<gp::UInt32>(inputs.shadedView->timeSeconds - inputs.shadedView->deltaTime);
    }
    if (inputs.hasView && inputs.shadedView != nullptr)
    {
        rendercore::toGpuColumnMajor(inputs.shadedView->viewProjection, globals.currUnjitteredViewProj);
        gp::memory::copyMemory(
            globals.cameraPosition, inputs.shadedView->cameraPosition, sizeof(inputs.shadedView->cameraPosition)
        );
        globals.cameraPosition[3] = inputs.shadedView->ambientIntensity;
        if (inputs.shadedView->resources != nullptr)
        {
            globals.geometryPool = inputs.shadedView->resources->getGeometryPool().getBufferDeviceAddresses();
        }
    }

    const RDGBufferHandle worldBuf = culling.getGpuScene(GpuSceneBuffer::WorldFromLocal);
    const RDGBufferHandle payloadBuf = culling.instancePayload;
    const RDGBufferHandle instBuf = culling.getGpuScene(GpuSceneBuffer::InstanceData);
    const bool hasMaterialTable = culling.materialTable.isValid();
    const bool hasSceneInputs = worldBuf.isValid() && payloadBuf.isValid() && instBuf.isValid() && hasMaterialTable;
    shade.gVisibilityBuffer = inputs.visibilityBuffer;
    shade.gVisibleClusters = visibleClusters;
    if (hasSceneInputs)
    {
        shade.gWorldFromLocal = builder.createSRV(
            worldBuf,
            makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::WorldFromLocal), culling.gpuSceneCapacity)
        );
        shade.gInstancePayload = builder.createSRV(
            payloadBuf,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(GpuSceneInstancePayloadElement)), culling.instancePayloadCapacity
            )
        );
        shade.gInstanceData = builder.createSRV(
            instBuf,
            makeStructuredBufferSRVDesc(GpuScene::getStride(GpuSceneBuffer::InstanceData), culling.gpuSceneCapacity)
        );
        shade.gMaterialTable = builder.createSRV(
            culling.materialTable,
            makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity)
        );
    }
    if (culling.materialParameters.isValid())
    {
        shade.gMaterialParameters = builder.createSRV(
            culling.materialParameters,
            gp::rhi::view::ViewDesc::createBufferSRV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc()
        );
    }
    const MaterialShaderManager* const materialShaders =
        (isCompiledMaterialEnabled() && inputs.shadedView != nullptr && inputs.shadedView->resources != nullptr)
            ? &inputs.shadedView->resources->getMaterialShaders()
            : nullptr;
    shade.gShadingBinMeta = binMetaSRV;
    shade.gShadingBinPixels = builder.createSRV(binPixelsBuf, makeStructuredBufferSRVDesc(kUintStride, pixelCapacity));

    const LightGridShaderViews shadeGrid = createLightGridViews(builder, *inputs.lightGrid);
    shade.gLightGridCells = shadeGrid.cells;
    shade.gLightGridIndices = shadeGrid.indices;
    shade.gLights = shadeGrid.lights;
    shade.gShadowCascade0 = inputs.shadowCascades[0];
    shade.gShadowCascade1 = inputs.shadowCascades[1];
    shade.gShadowCascade2 = inputs.shadowCascades[2];
    shade.gShadowCascade3 = inputs.shadowCascades[3];
    shade.gVsmShadowMask = inputs.vsmShadowMask.isValid() ? inputs.vsmShadowMask : inputs.shadowCascades[0];
    shade.gSSAO = inputs.ssaoBlurred;
    shade.gSkyIBL = inputs.skyIBL;
    shade.gEnergyLut = inputs.energyLut;
    shade.gMaterialSampler = inputs.materialSampler;
    shade.gLinearClampSampler = inputs.linearClampSampler;
    shade.gSceneColor = builder.createUAV(inputs.sceneColorHDR, makeTexture2DUAVDesc());
    shade.gAovBaseColor = builder.createUAV(inputs.gbufferA, makeTexture2DUAVDesc());
    shade.gAovWorldNormal = builder.createUAV(inputs.gbufferB, makeTexture2DUAVDesc());
    shade.gAovRoughnessMetallic = builder.createUAV(inputs.gbufferC, makeTexture2DUAVDesc());
    shade.gAovLinearDepth = builder.createUAV(inputs.linearDepth, makeTexture2DUAVDesc());
    shade.gAovMotionVectors = builder.createUAV(inputs.velocityBuffer, makeTexture2DUAVDesc());
    shade.gAovEmissive = builder.createUAV(inputs.primaryEmissive, makeTexture2DUAVDesc());
    shade.gAovMaterial = builder.createUAV(inputs.materialAov, makeTexture2DUAVDesc());

    const bool hasPageStreaming =
        culling.pagePoolBuffer.isValid() && culling.clusterPageFixups.isValid() && culling.pageResidencyTable.isValid();
    if (hasPageStreaming)
    {
        shade.gGeometryPagePool = builder.createSRV(
            culling.pagePoolBuffer,
            gp::rhi::view::ViewDesc::createBufferSRV().setType(gp::rhi::view::BufferViewType::Raw).asViewDesc()
        );
        shade.gClusterPageFixups = builder.createSRV(
            culling.clusterPageFixups,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
            )
        );
        shade.gPageResidencyTable = builder.createSRV(
            culling.pageResidencyTable,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry)), culling.pageResidencyCapacity
            )
        );
    }

    const bool canShade = inputs.hasView && hasSceneInputs && inputs.pipelineCache != nullptr;
    const gp::rdg::RDGShaderBindingTable* const bindings =
        (passResources.shaders != nullptr)
            ? passResources.shaders->getBindingTable(settings.shaders.visBufferShadeBinCS)
            : nullptr;
    const gp::rdg::RDGNullParameterPolicy nullPolicy = (canShade && hasPageStreaming)
                                                           ? gp::rdg::RDGNullParameterPolicy::Reject
                                                           : gp::rdg::RDGNullParameterPolicy::Skip;

    static_cast<void>(builder.addPass<VisShadeBinPassData>(
        "VisBufferShade",
        RDGPassFlags::Compute,
        [&shade,
         &passResources,
         &settings,
         &inputs,
         binIndirectArgsBuf,
         binCount,
         materialCount,
         hasPageStreaming,
         canShade,
         bindings,
         nullPolicy,
         materialShaders,
         materialParameters =
             culling.materialParameters](RDGPassBuilder& passBuilder, VisShadeBinPassData& passData) -> void
    {
        passData.params = shade;
        passData.shaders = passResources.shaders;
        passData.shadeShader = settings.shaders.visBufferShadeBinCS;
        passData.pipelineCache = inputs.pipelineCache;
        passData.indirectArgs = binIndirectArgsBuf;
        passData.binCount = binCount;
        passData.canShade = canShade;

        passData.binDomains[kShadingBinSky] = makeSkyShadingBinDomain();
        for (gp::UInt32 bin = 1u; bin < binCount; ++bin)
        {
            const gp::UInt32 matIdx = bin - 1u;
            const gp::UInt32 matFlags = (inputs.gpuScene != nullptr && matIdx < materialCount)
                                            ? inputs.gpuScene->getMaterial(matIdx).textures2AndFlags[1]
                                            : 0u;
            passData.binDomains[bin] = makeMaterialShadingBinDomain(matFlags, hasPageStreaming);
            const MaterialShaderId compiledShader = (inputs.gpuScene != nullptr && matIdx < materialCount)
                                                        ? inputs.gpuScene->getMaterial(matIdx).reserved[1]
                                                        : kInvalidMaterialShaderId;
            passData.binShaders[bin] =
                materialShaders != nullptr ? materialShaders->getShader(compiledShader) : ShaderAssetHandle{};
            if (inputs.pipelineCache != nullptr)
            {
                inputs.pipelineCache->requestPrecompile(passData.binDomains[bin]);
            }
        }

        static_cast<void>(passBuilder.useIndirectArgsBuffer(binIndirectArgsBuf));
        static_cast<void>(passBuilder.declareShaderParameters(shade, bindings, nullPolicy));
        // The uber binding table has no `gMaterialParameters`, so the compiled builds' read is declared here.
        if (materialParameters.isValid())
        {
            static_cast<void>(passBuilder.readBuffer(materialParameters, gp::rhi::sync::ResourceAccess::SRVCompute));
        }
    },
        [](const RDGPassExecutionContext& ctx, const VisShadeBinPassData& passData) -> void
    {
        gp::rhi::shader::ComputeShader* const computeShader =
            (passData.canShade && passData.shaders != nullptr)
                ? passData.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.shadeShader)
                : nullptr;
        const gp::rdg::RDGShaderBindingTable* const activeBindings =
            (computeShader != nullptr) ? passData.shaders->getBindingTable(passData.shadeShader) : nullptr;
        if (activeBindings == nullptr || passData.pipelineCache == nullptr || !passData.pipelineCache->isInitialized())
        {
            ctx.cmdList.clearUAVFloat(
                ctx.resources.getUAV(passData.params.gSceneColor),
                gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f)
            );
            return;
        }
        gp::rhi::resource::Buffer* const indirectArgs = ctx.resources.getBuffer(passData.indirectArgs);
        if (indirectArgs == nullptr)
        {
            return;
        }

        constexpr gp::UInt32 kDispatchArgsBytes = 3u * static_cast<gp::UInt32>(sizeof(gp::UInt32));
        gp::rhi::pipeline::ComputePipelineState* lastPipeline = nullptr;
        VisShadeBinShaderParams binParams = passData.params;
        for (gp::UInt32 bin = 0u; bin < passData.binCount; ++bin)
        {
            // A ready compiled material shades with its own build and binding table; anything else, the uber shader.
            gp::rhi::shader::ComputeShader* binShader = computeShader;
            const gp::rdg::RDGShaderBindingTable* binBindings = activeBindings;
            gp::rhi::pipeline::ComputePipelineState* pipeline = nullptr;
            if (passData.binShaders[bin].isValid())
            {
                gp::rhi::shader::ComputeShader* const compiled =
                    passData.shaders->getShaderAs<gp::rhi::shader::ComputeShader>(passData.binShaders[bin]);
                const gp::rdg::RDGShaderBindingTable* const compiledBindings =
                    passData.shaders->getBindingTable(passData.binShaders[bin]);
                pipeline = (compiled != nullptr && compiledBindings != nullptr)
                               ? passData.pipelineCache->resolveCompiledPipeline(compiled, passData.binDomains[bin])
                               : nullptr;
                if (pipeline != nullptr)
                {
                    binShader = compiled;
                    binBindings = compiledBindings;
                }
            }
            if (pipeline == nullptr)
            {
                bool usedFallback = false;
                pipeline = passData.pipelineCache->resolvePipeline(passData.binDomains[bin], usedFallback);
            }
            if (pipeline == nullptr)
            {
                continue;
            }
            if (pipeline != lastPipeline)
            {
                ctx.cmdList.setComputePipelineState(pipeline);
                lastPipeline = pipeline;
            }
            binParams.globals.shadeParams[0] = bin;
            gp::rhi::shader::BatchedShaderParameters& batched = ctx.cmdList.getScratchShaderParameters();
            static_cast<void>(gp::rdg::bindShaderParameters(ctx.resources, *binBindings, binParams, batched));
            ctx.cmdList.setBatchedShaderParameters(binShader, batched);
            ctx.cmdList.dispatchIndirectComputeShader(indirectArgs, bin * kDispatchArgsBytes);
        }
    }
    ));
}

bool isCompiledMaterialEnabled() noexcept
{
    return g_cvarMaterialUseCompiled.getValueOnRenderThread();
}

}   // namespace gp::renderer::deferred
