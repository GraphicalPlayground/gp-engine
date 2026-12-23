// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "postprocess/CombineLuts.hpp"
#include "builder/RDGBuilder.hpp"
#include "maths/base/Arithmetic.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

/// @brief `$Globals` of `CombineLuts.hlsl`.
struct CombineLutsGlobals
{
    gp::Float32 whiteBalance[4];
    gp::Float32 grade[4];
    gp::Float32 curve[4];
};

/// @brief Shader parameters of `CombineLuts.hlsl`.
GP_BEGIN_SHADER_PARAMS(CombineLutsParams)
GP_CONSTANTS(CombineLutsGlobals, globals)
GP_UAV_TEXTURE(gOutLut)
GP_END_SHADER_PARAMS()

/// @brief Cone responses to light on the Planckian locus (cubic fit of Kim et al. 2002), at luminance 1.
/// @param[in] temperature Color temperature in kelvins.
/// @param[in] tint Offset across the locus.
/// @return Long, medium and short cone response.
[[nodiscard]] math::Vector3<gp::Float32>
    computeConeResponse(const gp::Float32 temperature, const gp::Float32 tint) noexcept
{
    const gp::Float32 t = 1000.0f / gp::math::clamp(temperature, 1667.0f, 25000.0f);
    const gp::Float32 x = (t > 0.25f) ? ((-0.2661239f * t - 0.2343589f) * t + 0.8776956f) * t + 0.179910f
                                      : ((-3.0258469f * t + 2.1070379f) * t + 0.2226347f) * t + 0.240390f;
    gp::Float32 y = ((3.0817580f * x - 5.87338670f) * x + 3.75112997f) * x - 0.37001483f;
    if (t > 1000.0f / 2222.0f)
    {
        y = ((-1.1063814f * x - 1.34811020f) * x + 2.18555832f) * x - 0.20219683f;
    }
    else if (t > 0.25f)
    {
        y = ((-0.9549476f * x - 1.37418593f) * x + 2.09137015f) * x - 0.16748867f;
    }
    // Light that is greener than white shows as white when the picture is pushed to magenta.
    y += tint * 0.05f;
    const gp::Float32 tristimulusX = x / y;
    const gp::Float32 tristimulusZ = (1.0f - x - y) / y;
    return math::Vector3<gp::Float32>(
        0.7328f * tristimulusX + 0.4296f - 0.1624f * tristimulusZ,
        -0.7036f * tristimulusX + 1.6975f + 0.0061f * tristimulusZ,
        0.0030f * tristimulusX + 0.0136f + 0.9834f * tristimulusZ
    );
}

}   // namespace

math::Vector3<gp::Float32> computeWhiteBalance(const gp::Float32 temperature, const gp::Float32 tint) noexcept
{
    const math::Vector3<gp::Float32> white = computeConeResponse(6500.0f, 0.0f);
    const math::Vector3<gp::Float32> source = computeConeResponse(temperature, tint);
    return math::Vector3<gp::Float32>(white.x / source.x, white.y / source.y, white.z / source.z);
}

gp::rdg::RDGTextureHandle addCombineLutsPass(
    gp::rdg::RDGBuilder& builder,
    CachedTexture& lut,
    const ColorGrading& grading,
    const gp::rdg::RDGComputeShader& shader
) noexcept
{
    const math::Vector3<gp::Float32> whiteBalance = computeWhiteBalance(grading.temperature, grading.tint);
    CombineLutsParams params{};
    params.globals.whiteBalance[0] = whiteBalance.x;
    params.globals.whiteBalance[1] = whiteBalance.y;
    params.globals.whiteBalance[2] = whiteBalance.z;
    params.globals.whiteBalance[3] = gp::math::max(grading.saturation, 0.0f);
    params.globals.grade[0] = gp::math::max(grading.contrast, 0.01f);
    params.globals.grade[1] = gp::math::max(grading.gain, 0.0f);
    params.globals.grade[2] = gp::math::max(grading.gamma, 0.01f);
    params.globals.grade[3] = gp::math::max(grading.peakWhites, 1.0f);
    params.globals.curve[0] = grading.useNeutralToneCurve ? 1.0f : 0.0f;

    constexpr gp::Int32 kSize = static_cast<gp::Int32>(kColorLutSize);
    bool needsBake = false;
    const gp::rdg::RDGTextureHandle handle = lut.import(
        builder,
        rhi::resource::TextureCreateDesc::create3D(
            "ColorLut", kSize, kSize, kSize, rhi::PixelFormat::R16G16B16A16_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV),
        CachedTexture::hashInputs(&params.globals, sizeof(params.globals)),
        needsBake
    );
    if (needsBake && handle.isValid())
    {
        params.gOutLut = builder.createUAV(
            handle,
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture3D)
                .setMipLevel(0u)
                .asViewDesc()
        );
        constexpr gp::UInt32 kGroups = kColorLutSize / 4u;
        static_cast<void>(gp::rdg::addComputePass(
            builder,
            "CombineLuts",
            params,
            shader,
            gp::rdg::RDGGroupCount{ kGroups, kGroups, kGroups },
            gp::rdg::RDGPassFlags::AsyncCompute
        ));
    }
    return handle;
}

}   // namespace gp::renderer
