// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file RasterBinPasses.cpp
/// @brief Records GPU-driven HW and SW raster binning passes (`RasterBinBuild.hlsl`) separating fixed-function opaque
///        clusters from alpha-masked clusters (P3.7).

#include "virtualgeometry/raster/RasterBinPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandTypes.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "maths/base/Arithmetic.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"

namespace gp::renderer::deferred
{

namespace
{

constexpr gp::UInt32 kUintStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
constexpr gp::UInt32 kDrawIndirectStride = static_cast<gp::UInt32>(sizeof(gp::rhi::command::DrawIndirectParameters));
constexpr gp::UInt32 kBinDispatchArgsUintCount = 6u;   // [0..2]: binHwCS, [3..5]: binSwCS.

/// @brief Shader parameters of `RasterBinBuild.hlsl:prepareCS`.
GP_BEGIN_SHADER_PARAMS(RasterBinPrepareParams)
GP_CONSTANTS(RasterBinBuildParams, globals)
GP_SRV_BUFFER(gInHwClusterCounts)
GP_SRV_BUFFER(gInSwIndirectArgs)
GP_UAV_BUFFER(gOutHwBinCounts)
GP_UAV_BUFFER(gOutSwBinArgs)
GP_UAV_BUFFER(gOutBinDispatchArgs)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `RasterBinBuild.hlsl:binHwCS`.
GP_BEGIN_SHADER_PARAMS(RasterBinHwParams)
GP_CONSTANTS(RasterBinBuildParams, globals)
GP_SRV_BUFFER(gInHwClusterArgs)
GP_SRV_BUFFER(gInHwClusterCounts)
GP_SRV_BUFFER(gVisibleClusters)
GP_SRV_BUFFER(gMaterialTable)
GP_UAV_BUFFER(gOutHwFixedArgs)
GP_UAV_BUFFER(gOutHwMaskedArgs)
GP_UAV_BUFFER(gOutHwBinCounts)
GP_UAV_BUFFER(gOutHwCompiledArgs)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `RasterBinBuild.hlsl:binSwCS`.
GP_BEGIN_SHADER_PARAMS(RasterBinSwParams)
GP_CONSTANTS(RasterBinBuildParams, globals)
GP_SRV_BUFFER(gInSwClusterIndices)
GP_SRV_BUFFER(gInSwIndirectArgs)
GP_SRV_BUFFER(gVisibleClusters)
GP_SRV_BUFFER(gMaterialTable)
GP_UAV_BUFFER(gOutSwFixedIndices)
GP_UAV_BUFFER(gOutSwMaskedIndices)
GP_UAV_BUFFER(gOutSwBinArgs)
GP_UAV_BUFFER(gOutHwCompiledArgs)
GP_UAV_BUFFER(gOutHwBinCounts)
GP_END_SHADER_PARAMS()

}   // namespace

RasterBinOutputs addRasterBinPasses(gp::rdg::RDGBuilder& builder, const RasterBinPassInputs& inputs) noexcept
{
    const DeferredViewData& viewData = *inputs.viewData;
    const DeferredRendererSettings& settings = viewData.settings;
    const PassResources& passResources = viewData.resources;
    const CullingData& culling = *inputs.culling;
    const gp::UInt32 maxClusters = gp::math::max(culling.maxVisibleClusters, 1u);
    const gp::UInt32 visibleCapacity = culling.getVisibleClusterCapacity();
    const gp::UInt32 hwCountCapacity = kClusterCullCountSlotCount;
    const bool hasView = viewData.view != nullptr && culling.materialTable.isValid();

    RasterBinOutputs out{};
    out.hwFixedArgs = builder.createBuffer(
        "RasterBinHwFixedArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "RasterBinHwFixedArgs", maxClusters * kDrawIndirectStride, kDrawIndirectStride, kIndirectRW
        )
    );
    out.hwMaskedArgs = builder.createBuffer(
        "RasterBinHwMaskedArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "RasterBinHwMaskedArgs", maxClusters * kDrawIndirectStride, kDrawIndirectStride, kIndirectRW
        )
    );
    out.hwCompiledArgs = builder.createBuffer(
        "RasterBinHwCompiledArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "RasterBinHwCompiledArgs", maxClusters * kDrawIndirectStride, kDrawIndirectStride, kIndirectRW
        )
    );
    out.hwBinCounts = builder.createBuffer(
        "RasterBinHwCounts",
        gp::rhi::resource::BufferCreateDesc::create(
            "RasterBinHwCounts", kHwRasterBinCountUintCount * kUintStride, kUintStride, kIndirectRW
        )
    );
    out.swFixedIndices = builder.createBuffer(
        "RasterBinSwFixedIndices",
        gp::rhi::resource::BufferCreateDesc::create(
            "RasterBinSwFixedIndices", maxClusters * kUintStride, kUintStride, kStructuredRW
        )
    );
    out.swMaskedIndices = builder.createBuffer(
        "RasterBinSwMaskedIndices",
        gp::rhi::resource::BufferCreateDesc::create(
            "RasterBinSwMaskedIndices", maxClusters * kUintStride, kUintStride, kStructuredRW
        )
    );
    out.swBinArgs = builder.createBuffer(
        "RasterBinSwArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "RasterBinSwArgs", kSwRasterBinArgsUintCount * kUintStride, kUintStride, kIndirectRW
        )
    );
    const RDGBufferHandle binDispatchArgs = builder.createBuffer(
        "RasterBinDispatchArgs",
        gp::rhi::resource::BufferCreateDesc::create(
            "RasterBinDispatchArgs", kBinDispatchArgsUintCount * kUintStride, kUintStride, kIndirectRW
        )
    );

    const RDGSRVHandle inHwCountsSRV =
        builder.createSRV(inputs.inHwClusterCounts, makeStructuredBufferSRVDesc(kUintStride, hwCountCapacity));
    const RDGSRVHandle inSwArgsSRV = builder.createSRV(
        culling.swIndirectArgs, makeStructuredBufferSRVDesc(kUintStride, kSwClusterIndirectArgsUintCount)
    );
    const RDGSRVHandle visibleClustersSRV = builder.createSRV(
        culling.visibleClusters,
        makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), visibleCapacity)
    );
    const RDGSRVHandle materialTableSRV =
        culling.materialTable.isValid()
            ? builder.createSRV(
                  culling.materialTable,
                  makeStructuredBufferSRVDesc(
                      static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity
                  )
              )
            : RDGSRVHandle{};

    const RDGUAVHandle outHwCountsUAV =
        builder.createUAV(out.hwBinCounts, makeStructuredBufferUAVDesc(kUintStride, kHwRasterBinCountUintCount));
    const RDGUAVHandle outSwArgsUAV =
        builder.createUAV(out.swBinArgs, makeStructuredBufferUAVDesc(kUintStride, kSwRasterBinArgsUintCount));

    RasterBinBuildParams buildParams{};
    buildParams.params[0] = maxClusters;
    buildParams.params[1] = inputs.hwCountSlot;
    buildParams.params[2] = inputs.swArgsRecordOffset;
    for (gp::UInt32 i = 0u; i < kMaxCompiledRasterShaders; ++i)
    {
        buildParams.compiledShaders[i] = inputs.compiledShaders[i];
    }
    const RDGUAVHandle outHwCompiledUAV =
        builder.createUAV(out.hwCompiledArgs, makeStructuredBufferUAVDesc(kDrawIndirectStride, maxClusters));

    // 1. Prepare: reset per-bin counters and write indirect dispatch args for HW and SW binning.
    RasterBinPrepareParams prepParams{};
    prepParams.globals = buildParams;
    prepParams.gInHwClusterCounts = inHwCountsSRV;
    prepParams.gInSwIndirectArgs = inSwArgsSRV;
    prepParams.gOutHwBinCounts = outHwCountsUAV;
    prepParams.gOutSwBinArgs = outSwArgsUAV;
    prepParams.gOutBinDispatchArgs =
        builder.createUAV(binDispatchArgs, makeStructuredBufferUAVDesc(kUintStride, kBinDispatchArgsUintCount));
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "RasterBinPrepare",
        prepParams,
        gp::rdg::RDGComputeShader{
          passResources.shaders, passResources.pipelines, settings.shaders.rasterBinPrepareCS, inputs.preparePipeline },
        gp::rdg::RDGGroupCount{ hasView ? 1u : 0u, 1u, 1u }
    ));

    // 2. Partition HW clusters into fixed-function opaque vs alpha-masked draw indirect buffers.
    RasterBinHwParams hwParams{};
    hwParams.globals = buildParams;
    hwParams.gInHwClusterArgs =
        builder.createSRV(inputs.inHwClusterArgs, makeStructuredBufferSRVDesc(kDrawIndirectStride, maxClusters));
    hwParams.gInHwClusterCounts = inHwCountsSRV;
    hwParams.gVisibleClusters = visibleClustersSRV;
    hwParams.gMaterialTable = materialTableSRV;
    hwParams.gOutHwFixedArgs =
        builder.createUAV(out.hwFixedArgs, makeStructuredBufferUAVDesc(kDrawIndirectStride, maxClusters));
    hwParams.gOutHwMaskedArgs =
        builder.createUAV(out.hwMaskedArgs, makeStructuredBufferUAVDesc(kDrawIndirectStride, maxClusters));
    hwParams.gOutHwBinCounts = outHwCountsUAV;
    hwParams.gOutHwCompiledArgs = outHwCompiledUAV;
    static_cast<void>(gp::rdg::addIndirectComputePass(
        builder,
        "RasterBinHw",
        hwParams,
        gp::rdg::RDGComputeShader{
          passResources.shaders, passResources.pipelines, settings.shaders.rasterBinHwCS, inputs.binHwPipeline },
        gp::rdg::RDGIndirectDispatch{ hasView ? binDispatchArgs : RDGBufferHandle{}, 0u },
        RDGPassFlags::None,
        hasView ? gp::rdg::RDGNullParameterPolicy::Reject : gp::rdg::RDGNullParameterPolicy::Skip
    ));

    // 3. Partition SW clusters into fixed-function opaque vs alpha-masked SW cluster index lists.
    if (inputs.binSwClusters && inputs.inSwClusterIndices.isValid())
    {
        RasterBinSwParams swParams{};
        swParams.globals = buildParams;
        swParams.gInSwClusterIndices =
            builder.createSRV(inputs.inSwClusterIndices, makeStructuredBufferSRVDesc(kUintStride, maxClusters));
        swParams.gInSwIndirectArgs = inSwArgsSRV;
        swParams.gVisibleClusters = visibleClustersSRV;
        swParams.gMaterialTable = materialTableSRV;
        swParams.gOutSwFixedIndices =
            builder.createUAV(out.swFixedIndices, makeStructuredBufferUAVDesc(kUintStride, maxClusters));
        swParams.gOutSwMaskedIndices =
            builder.createUAV(out.swMaskedIndices, makeStructuredBufferUAVDesc(kUintStride, maxClusters));
        swParams.gOutSwBinArgs = outSwArgsUAV;
        swParams.gOutHwCompiledArgs = outHwCompiledUAV;
        swParams.gOutHwBinCounts = outHwCountsUAV;
        static_cast<void>(gp::rdg::addIndirectComputePass(
            builder,
            "RasterBinSw",
            swParams,
            gp::rdg::RDGComputeShader{
              passResources.shaders, passResources.pipelines, settings.shaders.rasterBinSwCS, inputs.binSwPipeline },
            gp::rdg::RDGIndirectDispatch{ hasView ? binDispatchArgs : RDGBufferHandle{}, 3u * kUintStride },
            RDGPassFlags::None,
            hasView ? gp::rdg::RDGNullParameterPolicy::Reject : gp::rdg::RDGNullParameterPolicy::Skip
        ));
    }

    return out;
}

}   // namespace gp::renderer::deferred
