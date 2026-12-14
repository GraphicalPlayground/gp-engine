// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file VirtualGeometryInspectPasses.cpp
/// @brief Records the GPU pixel-pick + hierarchy-depth histogram inspection pass (`VirtualGeometryInspect.hlsl`).

#include "debug/virtualgeometry/VirtualGeometryInspectPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "debug/ShaderPrint.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "geometry/ClusterPageResidency.hpp"
#include "maths/base/Arithmetic.hpp"
#include "resources/GeometryPool.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "transfer/RDGClearPasses.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Shader parameters of `VirtualGeometryInspect.hlsl:mainCS`.
GP_BEGIN_SHADER_PARAMS(VirtualGeometryInspectShaderParams)
GP_CONSTANTS(VirtualGeometryInspectParams, globals)
GP_SRV_TEXTURE(gVisibilityBuffer)
GP_SRV_BUFFER(gVisibleClusters)
GP_SRV_BUFFER(gClusterPageFixups)
GP_SRV_BUFFER(gPageResidencyTable)
GP_SRV_BUFFER(gMaterialTable)
GP_UAV_BUFFER(gOutInspect)
GP_UAV_BUFFER(gShaderPrint)
GP_END_SHADER_PARAMS()

}   // namespace

void addVirtualGeometryInspectPass(
    gp::rdg::RDGBuilder& builder,
    const PipelineHandle pipeline,
    const DeferredViewData& viewData,
    const CullingData& culling,
    const RDGTextureHandle visibilityBuffer,
    const gp::UInt32 pickX,
    const gp::UInt32 pickY,
    gp::rdg::RDGReadbackRing<VirtualGeometryInspectData>& readbackRing
) noexcept
{
    if (!pipeline.isValid() || !visibilityBuffer.isValid() || !culling.visibleClusters.isValid() ||
        !culling.materialTable.isValid() || viewData.view == nullptr)
    {
        return;
    }

    const gp::UInt32 width = gp::math::max(viewData.width, 1u);
    const gp::UInt32 height = gp::math::max(viewData.height, 1u);
    const gp::UInt32 clampedX = gp::math::min(pickX, width - 1u);
    const gp::UInt32 clampedY = gp::math::min(pickY, height - 1u);
    const bool hasPageFixups = culling.clusterPageFixups.isValid() && culling.pageResidencyTable.isValid();
    const bool hasShaderPrint = viewData.shaderPrint.isValid();

    const RDGBufferHandle outInspect = builder.createBuffer(
        "VirtualGeometryInspectOut",
        gp::rhi::resource::BufferCreateDesc::createStructured(
            "VirtualGeometryInspectOut",
            static_cast<gp::UInt32>(sizeof(VirtualGeometryInspectData)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32))
        )
            .setUsage(kStructuredRW)
    );
    static_cast<void>(gp::rdg::addClearUavPass(builder, outInspect, 0u));

    VirtualGeometryInspectShaderParams params{};
    params.globals.dimensions[0] = width;
    params.globals.dimensions[1] = height;
    params.globals.dimensions[2] = clampedX;
    params.globals.dimensions[3] = clampedY;
    params.globals.flags[0] = hasShaderPrint ? 1u : 0u;
    params.globals.flags[1] = hasPageFixups ? 1u : 0u;

    params.gVisibilityBuffer = builder.createSRV(
        visibilityBuffer,
        gp::rhi::view::ViewDesc::createTextureSRV()
            .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
            .asViewDesc()
    );
    params.gVisibleClusters = builder.createSRV(
        culling.visibleClusters,
        makeStructuredBufferSRVDesc(
            static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), culling.getVisibleClusterCapacity()
        )
    );
    if (hasPageFixups)
    {
        params.gClusterPageFixups = builder.createSRV(
            culling.clusterPageFixups,
            makeStructuredBufferSRVDesc(
                GeometryPool::getArenaStride(GeometryArena::ClusterPageFixup), culling.clusterPageFixupCapacity
            )
        );
        params.gPageResidencyTable = builder.createSRV(
            culling.pageResidencyTable,
            makeStructuredBufferSRVDesc(
                static_cast<gp::UInt32>(sizeof(rendercore::PageResidencyEntry)), culling.pageResidencyCapacity
            )
        );
    }
    else
    {
        const RDGBufferHandle dummyFixup = builder.createBuffer(
            "VgInspectDummyFixup",
            gp::rhi::resource::BufferCreateDesc::createStructured("VgInspectDummyFixup", 16u, 16u)
                .setUsage(kStructuredRW)
        );
        static_cast<void>(gp::rdg::addClearUavPass(builder, dummyFixup, 0u));
        params.gClusterPageFixups = builder.createSRV(dummyFixup, makeStructuredBufferSRVDesc(16u, 1u));
        params.gPageResidencyTable = builder.createSRV(dummyFixup, makeStructuredBufferSRVDesc(16u, 1u));
    }
    params.gMaterialTable = builder.createSRV(
        culling.materialTable,
        makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuMaterial)), culling.materialTableCapacity)
    );
    params.gOutInspect = builder.createUAV(
        outInspect,
        makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kVirtualGeometryInspectUintCount)
    );
    if (hasShaderPrint)
    {
        params.gShaderPrint = builder.createUAV(
            viewData.shaderPrint,
            makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), kShaderPrintBufferWords)
        );
    }
    else
    {
        const RDGBufferHandle dummyPrint = builder.createBuffer(
            "VgInspectDummyPrint",
            gp::rhi::resource::BufferCreateDesc::createStructured("VgInspectDummyPrint", 16u, 4u)
                .setUsage(kStructuredRW)
        );
        params.gShaderPrint =
            builder.createUAV(dummyPrint, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt32)), 4u));
    }

    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "VirtualGeometryInspect",
        params,
        gp::rdg::RDGComputeShader{
          viewData.resources.shaders, viewData.resources.pipelines, viewData.settings.shaders.vgInspectCS, pipeline },
        gp::rdg::RDGGroupCount{ getGroupCount(width, kVirtualGeometryInspectTileSize),
                                getGroupCount(height, kVirtualGeometryInspectTileSize),
                                1u }
    ));

    if (!readbackRing.isValid())
    {
        static_cast<void>(
            readbackRing.initialize(gp::rhi::command::getImmediateCommandList(), gp::Name("VgInspectReadback"))
        );
    }
    if (readbackRing.isValid())
    {
        static_cast<void>(readbackRing.enqueue(builder, outInspect));
    }
}

}   // namespace gp::renderer::deferred
