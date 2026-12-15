// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/PathTracerDiff.hpp"
#include "builder/RDGBuilder.hpp"
#include "core/RDGEnums.hpp"
#include "maths/base/Arithmetic.hpp"
#include "resources/BufferDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "transfer/RDGClearPasses.hpp"
#include "views/ViewDesc.hpp"
#include <cmath>

namespace gp::renderer
{

namespace
{

constexpr rhi::resource::TextureCreateFlags kDiffTexFlags =
    rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;

constexpr rhi::resource::BufferUsageFlags kDiffBufFlags = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                          rhi::resource::BufferUsageFlags::ShaderResource |
                                                          rhi::resource::BufferUsageFlags::UnorderedAccess;

GP_BEGIN_SHADER_PARAMS(PathTracerDiffParams)
GP_CONSTANTS(PathTracerDiffParamsGpu, globals)
GP_TEXTURE(gCandidateImage)
GP_TEXTURE(gReferenceImage)
GP_UAV_TEXTURE(gDiffOut)
GP_UAV_BUFFER(gDiffMetrics)
GP_END_SHADER_PARAMS()

}   // namespace

PathTracerDiffSummary decodePathTracerDiffMetrics(const PathTracerDiffMetricsGpu& gpuMetrics) noexcept
{
    PathTracerDiffSummary summary{};
    summary.pixelCount = gpuMetrics.comparedPixelCount;
    if (gpuMetrics.comparedPixelCount == 0u)
    {
        return summary;
    }

    const Float32 invPixels = 1.0f / static_cast<Float32>(gpuMetrics.comparedPixelCount);
    summary.meanAbsError = (static_cast<Float32>(gpuMetrics.sumAbsErrorFixed) / 1024.0f) * invPixels;
    const Float32 mse = (static_cast<Float32>(gpuMetrics.sumSqErrorFixed) / 1024.0f) * invPixels;
    summary.rmse = std::sqrt(math::max(mse, 0.0f));
    summary.maxAbsError = static_cast<Float32>(gpuMetrics.maxErrorFixed) / 65535.0f;
    return summary;
}

PathTracerDiffOutputs addPathTracerDiffPass(rdg::RDGBuilder& builder, const PathTracerDiffInputs& inputs) noexcept
{
    PathTracerDiffOutputs outputs{};
    if (!inputs.candidateImage.isValid() || !inputs.referenceImage.isValid() || inputs.width == 0u ||
        inputs.height == 0u)
    {
        return outputs;
    }

    const rhi::resource::TextureCreateDesc diffTexDesc = rhi::resource::TextureCreateDesc::create2D(
                                                             "PathTracerDiffView",
                                                             static_cast<Int32>(inputs.width),
                                                             static_cast<Int32>(inputs.height),
                                                             rhi::PixelFormat::R16G16B16A16_Float
    )
                                                             .setFlags(kDiffTexFlags)
                                                             .setInitialState(rhi::sync::ResourceAccess::SRVCompute);
    outputs.diffImage = builder.createTexture("PathTracerDiffView", diffTexDesc);

    rhi::resource::BufferDesc metricsDesc{};
    metricsDesc.size = static_cast<UInt32>(sizeof(PathTracerDiffMetricsGpu));
    metricsDesc.stride = static_cast<UInt32>(sizeof(UInt32));
    metricsDesc.usage = kDiffBufFlags;
    outputs.metricsBuffer = builder.createBuffer("PathTracerDiffMetrics", metricsDesc);
    static_cast<void>(rdg::addClearUavPass(builder, outputs.metricsBuffer, 0u));

    PathTracerDiffParams params{};
    params.globals.imageDims[0] = inputs.width;
    params.globals.imageDims[1] = inputs.height;
    params.globals.imageDims[2] = inputs.visualizationMode;
    params.globals.scaleAndTolerance[0] = inputs.errorGain;
    params.globals.scaleAndTolerance[1] = inputs.tolerance;
    params.gCandidateImage = inputs.candidateImage;
    params.gReferenceImage = inputs.referenceImage;
    params.gDiffOut = builder.createUAV(
        outputs.diffImage,
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    params.gDiffMetrics = builder.createUAV(
        outputs.metricsBuffer,
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<UInt32>(sizeof(UInt32)))
            .setNumElements(4u)
            .asViewDesc()
    );

    const UInt32 groupsX = (inputs.width + 7u) / 8u;
    const UInt32 groupsY = (inputs.height + 7u) / 8u;
    static_cast<void>(rdg::addComputePass(
        builder,
        "PathTracerDiff",
        params,
        inputs.shader,
        rdg::RDGGroupCount{ groupsX, groupsY, 1u },
        rdg::RDGPassFlags::Compute
    ));
    return outputs;
}

}   // namespace gp::renderer
