// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "postprocess/FftBloom.hpp"
#include "builder/RDGBuilder.hpp"
#include "maths/base/Arithmetic.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"
#include <bit>

namespace gp::renderer
{

namespace
{

/// @brief Pass switches of `FftBloom.hlsl`.
/// @note Mirrors `kFft*` in the shader.
enum FftFlags : gp::UInt32
{
    kFftVertical = 1u,
    kFftInverse = 2u,
    kFftLoadsImage = 4u,
    kFftConvolves = 8u
};

/// @brief Half width of the bright core of the glare, in texels.
constexpr gp::Float32 kGlareCoreTexels = 1.5f;

/// @brief `$Globals` of `FftBloom.hlsl`.
struct FftBloomGlobals
{
    gp::UInt32 fft[4];
    gp::Float32 image[4];
};

/// @brief Shader parameters of every entry point of `FftBloom.hlsl`.
GP_BEGIN_SHADER_PARAMS(FftBloomParams)
GP_CONSTANTS(FftBloomGlobals, globals)
GP_TEXTURE(gImage)
GP_SAMPLER(gLinearClampSampler)
GP_TEXTURE(gSpectrum)
GP_TEXTURE(gKernelSpectrum)
GP_UAV_TEXTURE(gOutSpectrum)
GP_UAV_TEXTURE(gOutBloom)
GP_END_SHADER_PARAMS()

}   // namespace

gp::rdg::RDGTextureHandle addFftBloomPasses(
    gp::rdg::RDGBuilder& builder, CachedTexture& kernelSpectrum, const FftBloomInputs& inputs
) noexcept
{
    GP_CHECKF(
        inputs.width > 0u && inputs.height > 0u && inputs.width <= kFftBloomMaxImageSize &&
            inputs.height <= kFftBloomMaxImageSize,
        "The bloom image must fit half of the longest line."
    );
    // Twice the image, rounded up: the padding holds the glare that leaves the picture.
    const gp::UInt32 sizeX = std::bit_ceil(inputs.width * 2u);
    const gp::UInt32 sizeY = std::bit_ceil(inputs.height * 2u);

    const auto makeSpectrumDesc = [sizeX, sizeY](const char* const name) -> rhi::resource::TextureCreateDesc
    {
        return rhi::resource::TextureCreateDesc::create2D(
                   name,
                   static_cast<gp::Int32>(sizeX),
                   static_cast<gp::Int32>(sizeY),
                   rhi::PixelFormat::R32G32B32A32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV);
    };
    const auto createSpectrum = [&builder, &makeSpectrumDesc](const char* const name) -> gp::rdg::RDGTextureHandle
    {
        return builder.createTexture(name, makeSpectrumDesc(name));
    };
    const rhi::view::ViewDesc uav = rhi::view::ViewDesc::createTextureUAV()
                                        .setDimension(rhi::resource::TextureDimension::Texture2D)
                                        .setMipLevel(0u)
                                        .asViewDesc();

    FftBloomParams shared{};
    shared.globals.fft[2] = sizeX;
    shared.globals.fft[3] = sizeY;
    shared.globals.image[0] = static_cast<gp::Float32>(inputs.width);
    shared.globals.image[1] = static_cast<gp::Float32>(inputs.height);
    shared.globals.image[2] = 1.0f / shared.globals.image[0];
    shared.globals.image[3] = 1.0f / shared.globals.image[1];
    shared.gImage = inputs.image;
    shared.gLinearClampSampler = inputs.sampler;

    // One transform of every row or every column of `source`.
    const auto addTransform = [&builder, &inputs, &shared, &uav, sizeX, sizeY](
                                  const char* const name,
                                  const gp::UInt32 flags,
                                  const gp::rdg::RDGTextureHandle source,
                                  const gp::rdg::RDGTextureHandle glare,
                                  const gp::rdg::RDGTextureHandle target
                              ) -> void
    {
        const bool isVertical = (flags & kFftVertical) != 0u;
        FftBloomParams params = shared;
        params.globals.fft[0] = static_cast<gp::UInt32>(std::countr_zero(isVertical ? sizeY : sizeX));
        params.globals.fft[1] = flags;
        params.gSpectrum = source;
        params.gKernelSpectrum = glare;
        params.gOutSpectrum = builder.createUAV(target, uav);
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            name,
            params,
            inputs.spectrumShader,
            gp::rdg::RDGGroupCount{ 1u, isVertical ? sizeX : sizeY, 1u },
            gp::rdg::RDGPassFlags::AsyncCompute
        ));
    };

    bool needsKernel = false;
    const gp::UInt32 sizes[2] = { inputs.width, inputs.height };
    const gp::rdg::RDGTextureHandle glare = kernelSpectrum.import(
        builder, makeSpectrumDesc("FftBloomKernel"), CachedTexture::hashInputs(sizes, sizeof(sizes)), needsKernel
    );
    if (!glare.isValid())
    {
        return gp::rdg::RDGTextureHandle{};
    }
    if (needsKernel)
    {
        const gp::rdg::RDGTextureHandle spatial = createSpectrum("FftBloomKernelSpatial");
        const gp::rdg::RDGTextureHandle rows = createSpectrum("FftBloomKernelRows");
        FftBloomParams kernel = shared;
        kernel.globals.image[0] = static_cast<gp::Float32>(gp::math::min(sizeX - inputs.width, sizeY - inputs.height));
        kernel.globals.image[1] = kGlareCoreTexels;
        kernel.gOutSpectrum = builder.createUAV(spatial, uav);
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "FftBloomKernel",
            kernel,
            inputs.kernelShader,
            gp::rdg::RDGGroupCount{ gp::math::divideAndRoundUp(sizeX, 8u), gp::math::divideAndRoundUp(sizeY, 8u), 1u },
            gp::rdg::RDGPassFlags::AsyncCompute
        ));
        addTransform("FftBloomKernelRows", 0u, spatial, spatial, rows);
        addTransform("FftBloomKernelColumns", kFftVertical, rows, rows, glare);
    }

    const gp::rdg::RDGTextureHandle rows = createSpectrum("FftBloomRows");
    const gp::rdg::RDGTextureHandle spectrum = createSpectrum("FftBloomSpectrum");
    const gp::rdg::RDGTextureHandle convolved = createSpectrum("FftBloomConvolved");
    addTransform("FftBloomRows", kFftLoadsImage, glare, glare, rows);
    addTransform("FftBloomColumns", kFftVertical, rows, glare, spectrum);
    addTransform("FftBloomConvolve", kFftVertical | kFftInverse | kFftConvolves, spectrum, glare, convolved);

    const gp::rdg::RDGTextureHandle bloom = builder.createTexture(
        "FftBloom",
        rhi::resource::TextureCreateDesc::create2D(
            "FftBloom",
            static_cast<gp::Int32>(inputs.width),
            static_cast<gp::Int32>(inputs.height),
            rhi::PixelFormat::R16G16B16A16_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
    );
    FftBloomParams resolve = shared;
    resolve.globals.fft[0] = static_cast<gp::UInt32>(std::countr_zero(sizeX));
    resolve.globals.fft[1] = kFftInverse;
    resolve.gSpectrum = convolved;
    resolve.gKernelSpectrum = glare;
    resolve.gOutBloom = builder.createUAV(bloom, uav);
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "FftBloomResolve",
        resolve,
        inputs.resolveShader,
        gp::rdg::RDGGroupCount{ 1u, inputs.height, 1u },
        gp::rdg::RDGPassFlags::AsyncCompute
    ));
    return bloom;
}

}   // namespace gp::renderer
