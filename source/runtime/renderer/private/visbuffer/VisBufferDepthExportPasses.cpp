// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file VisBufferDepthExportPasses.cpp
/// @brief Compute Visibility Buffer + Depth Export pass (`VisBufferDepthExport.hlsl`) replacing the fullscreen
///        `VisBufferMerge` graphics pass (P3.8).

#include "visbuffer/VisBufferDepthExportPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "transfer/RDGCopyPasses.hpp"
#include "visbuffer/VisibilityBuffer.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Shader parameters of `VisBufferDepthExport.hlsl:mainCS`.
GP_BEGIN_SHADER_PARAMS(VisBufferDepthExportShaderParams)
GP_CONSTANTS(VisBufferDepthExportParams, globals)
GP_SRV_BUFFER(gSwVisBuffer64)
GP_SRV_TEXTURE(gHwSceneDepth)
GP_UAV_TEXTURE(gVisibilityBuffer)
GP_UAV_BUFFER(gExportedDepth)
GP_END_SHADER_PARAMS()

}   // namespace

void addVisBufferDepthExportPass(
    gp::rdg::RDGBuilder& builder,
    const PipelineHandle pipeline,
    const DeferredViewData& viewData,
    const RDGBufferHandle swVisBuffer64,
    const RDGTextureHandle visibilityBuffer,
    const RDGTextureHandle sceneDepth,
    const gp::StringView passName
) noexcept
{
    const gp::UInt32 width = viewData.width;
    const gp::UInt32 height = viewData.height;
    const gp::UInt32 pixelCount = width * height;

    const RDGBufferHandle exportedDepth = builder.createBuffer(
        "VisBufferExportedDepth",
        gp::rhi::resource::BufferCreateDesc::createStructured(
            "VisBufferExportedDepth",
            pixelCount * static_cast<gp::UInt32>(sizeof(gp::Float32)),
            static_cast<gp::UInt32>(sizeof(gp::Float32))
        )
            .setUsage(kStructuredRW)
    );

    VisBufferDepthExportShaderParams params{};
    params.globals.params[0] = width;
    params.globals.params[1] = height;
    params.gSwVisBuffer64 = builder.createSRV(
        swVisBuffer64, makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(gp::UInt64)), pixelCount)
    );
    params.gHwSceneDepth = builder.createSRV(
        sceneDepth,
        gp::rhi::view::ViewDesc::createTextureSRV()
            .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
            .asViewDesc()
    );
    params.gVisibilityBuffer = builder.createUAV(
        visibilityBuffer,
        gp::rhi::view::ViewDesc::createTextureUAV()
            .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
            .asViewDesc()
    );
    params.gExportedDepth = builder.createUAV(
        exportedDepth, makeStructuredBufferUAVDesc(static_cast<gp::UInt32>(sizeof(gp::Float32)), pixelCount)
    );

    const bool canExport = viewData.view != nullptr && pipeline.isValid();
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        passName,
        params,
        gp::rdg::RDGComputeShader{ viewData.resources.shaders,
                                   viewData.resources.pipelines,
                                   viewData.settings.shaders.visBufferDepthExportCS,
                                   pipeline },
        gp::rdg::RDGGroupCount{ canExport ? getGroupCount(width, kVisBufferDepthExportTileSize) : 0u,
                                getGroupCount(height, kVisBufferDepthExportTileSize),
                                1u }
    ));

    if (canExport)
    {
        static_cast<void>(gp::rdg::addCopyBufferToTexturePass(builder, exportedDepth, sceneDepth));
    }
}

}   // namespace gp::renderer::deferred
