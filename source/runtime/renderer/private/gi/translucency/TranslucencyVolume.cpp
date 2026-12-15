// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/translucency/TranslucencyVolume.hpp"
#include "builder/RDGBuilder.hpp"
#include "core/RDGEnums.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

constexpr rhi::resource::TextureCreateFlags kVolumeFlags =
    rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;

[[nodiscard]] constexpr UInt32 divideRoundUp(const UInt32 n, const UInt32 d) noexcept
{
    return (n + d - 1u) / d;
}

[[nodiscard]] rhi::resource::TextureCreateDesc
    makeVolume3DDesc(const char* const name, const UInt32 x, const UInt32 y, const UInt32 z) noexcept
{
    return rhi::resource::TextureCreateDesc::create3D(
               name,
               static_cast<Int32>(x),
               static_cast<Int32>(y),
               static_cast<Int32>(z),
               rhi::PixelFormat::R16G16B16A16_Float
    )
        .setFlags(kVolumeFlags)
        .setInitialState(rhi::sync::ResourceAccess::SRVCompute);
}

GP_BEGIN_SHADER_PARAMS(TranslucencyVolumeInjectParams)
GP_CONSTANTS(TranslucencyVolumeParamsGpu, globals)
GP_TEXTURE(gProbeRadianceAtlas)
GP_UAV_TEXTURE(gOutShVolumeR)
GP_UAV_TEXTURE(gOutShVolumeG)
GP_UAV_TEXTURE(gOutShVolumeB)
GP_END_SHADER_PARAMS()

}   // namespace

TranslucencyVolumeFrameData
    addTranslucencyVolumePass(rdg::RDGBuilder& builder, const TranslucencyVolumeInputs& inputs) noexcept
{
    TranslucencyVolumeFrameData frameData{};
    if (!inputs.radianceCache.isValid() || inputs.dimX == 0u || inputs.dimY == 0u || inputs.dimZ == 0u)
    {
        return frameData;
    }

    const rdg::RDGTextureHandle volR = builder.createTexture(
        "TranslucencyGiShR", makeVolume3DDesc("TranslucencyGiShR", inputs.dimX, inputs.dimY, inputs.dimZ)
    );
    const rdg::RDGTextureHandle volG = builder.createTexture(
        "TranslucencyGiShG", makeVolume3DDesc("TranslucencyGiShG", inputs.dimX, inputs.dimY, inputs.dimZ)
    );
    const rdg::RDGTextureHandle volB = builder.createTexture(
        "TranslucencyGiShB", makeVolume3DDesc("TranslucencyGiShB", inputs.dimX, inputs.dimY, inputs.dimZ)
    );

    const rhi::view::ViewDesc uav3dDesc = rhi::view::ViewDesc::createTextureUAV()
                                              .setDimension(rhi::resource::TextureDimension::Texture3D)
                                              .setMipLevel(0u)
                                              .asViewDesc();

    TranslucencyVolumeInjectParams params{};
    params.globals.radianceCache = inputs.radianceCache.gpuParams;
    rendercore::toGpuColumnMajor(inputs.invViewProj, params.globals.invViewProj);
    params.globals.volumeDimsAndFrame[0] = inputs.dimX;
    params.globals.volumeDimsAndFrame[1] = inputs.dimY;
    params.globals.volumeDimsAndFrame[2] = inputs.dimZ;
    params.globals.volumeDimsAndFrame[3] = inputs.frameIndex;
    params.globals.depthParams[0] = inputs.nearPlane;
    params.globals.depthParams[1] = inputs.farPlane;
    params.gProbeRadianceAtlas = inputs.radianceCache.probeRadianceAtlas;
    params.gOutShVolumeR = builder.createUAV(volR, uav3dDesc);
    params.gOutShVolumeG = builder.createUAV(volG, uav3dDesc);
    params.gOutShVolumeB = builder.createUAV(volB, uav3dDesc);

    static_cast<void>(rdg::addComputePass(
        builder,
        "TranslucencyVolumeInject",
        params,
        inputs.injectShader,
        rdg::RDGGroupCount{
          divideRoundUp(inputs.dimX, 4u), divideRoundUp(inputs.dimY, 4u), divideRoundUp(inputs.dimZ, 4u) },
        rdg::RDGPassFlags::AsyncCompute
    ));

    frameData.shVolumeR = volR;
    frameData.shVolumeG = volG;
    frameData.shVolumeB = volB;
    frameData.dimX = inputs.dimX;
    frameData.dimY = inputs.dimY;
    frameData.dimZ = inputs.dimZ;
    frameData.nearPlane = inputs.nearPlane;
    frameData.farPlane = inputs.farPlane;
    static_cast<void>(builder.getBlackboard().create<TranslucencyVolumeFrameData>(frameData));
    return frameData;
}

}   // namespace gp::renderer
