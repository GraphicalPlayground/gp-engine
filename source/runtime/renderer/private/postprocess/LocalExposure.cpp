// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "postprocess/LocalExposure.hpp"
#include "builder/RDGBuilder.hpp"
#include "maths/base/Arithmetic.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

/// @brief `$Globals` of `LocalExposure.hlsl`.
struct LocalExposureGlobals
{
    gp::UInt32 size[4];
    gp::Float32 scale[4];
};

/// @brief Shader parameters of `buildGridCS`.
GP_BEGIN_SHADER_PARAMS(BuildGridParams)
GP_CONSTANTS(LocalExposureGlobals, globals)
GP_TEXTURE(gSceneColor)
GP_UAV_TEXTURE(gGridOut)
GP_END_SHADER_PARAMS()

/// @brief Shader parameters of `blurGridCS`.
GP_BEGIN_SHADER_PARAMS(BlurGridParams)
GP_CONSTANTS(LocalExposureGlobals, globals)
GP_TEXTURE(gGridIn)
GP_UAV_TEXTURE(gGridOut)
GP_END_SHADER_PARAMS()

}   // namespace

gp::rdg::RDGTextureHandle
    addLocalExposurePasses(gp::rdg::RDGBuilder& builder, const LocalExposureInputs& inputs) noexcept
{
    const gp::UInt32 tilesX = gp::math::divideAndRoundUp(gp::math::max(inputs.width, 1u), kLocalExposureTileSize);
    const gp::UInt32 tilesY = gp::math::divideAndRoundUp(gp::math::max(inputs.height, 1u), kLocalExposureTileSize);
    const auto createGrid = [&builder, tilesX, tilesY](const char* const name) -> gp::rdg::RDGTextureHandle
    {
        return builder.createTexture(
            name,
            rhi::resource::TextureCreateDesc::create3D(
                name,
                static_cast<gp::Int32>(tilesX),
                static_cast<gp::Int32>(tilesY),
                static_cast<gp::Int32>(kLocalExposureSliceCount),
                rhi::PixelFormat::R16G16_Float
            )
                .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
        );
    };
    const rhi::view::ViewDesc volumeUav = rhi::view::ViewDesc::createTextureUAV()
                                              .setDimension(rhi::resource::TextureDimension::Texture3D)
                                              .setMipLevel(0u)
                                              .asViewDesc();
    const gp::rdg::RDGTextureHandle rawGrid = createGrid("LocalExposureGridRaw");
    const gp::rdg::RDGTextureHandle grid = createGrid("LocalExposureGrid");

    BuildGridParams build{};
    build.globals.size[0] = inputs.width;
    build.globals.size[1] = inputs.height;
    build.globals.scale[0] = inputs.exposedScale;
    build.gSceneColor = inputs.sceneColor;
    build.gGridOut = builder.createUAV(rawGrid, volumeUav);
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "LocalExposureBuild",
        build,
        inputs.buildShader,
        gp::rdg::RDGGroupCount{ inputs.isActive ? tilesX : 0u, tilesY, 1u },
        gp::rdg::RDGPassFlags::AsyncCompute
    ));

    BlurGridParams blur{};
    blur.globals.size[0] = tilesX;
    blur.globals.size[1] = tilesY;
    blur.gGridIn = rawGrid;
    blur.gGridOut = builder.createUAV(grid, volumeUav);
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "LocalExposureBlur",
        blur,
        inputs.blurShader,
        gp::rdg::RDGGroupCount{ inputs.isActive ? gp::math::divideAndRoundUp(tilesX, 4u) : 0u,
                                gp::math::divideAndRoundUp(tilesY, 4u),
                                kLocalExposureSliceCount / 4u },
        gp::rdg::RDGPassFlags::AsyncCompute
    ));
    return grid;
}

}   // namespace gp::renderer
