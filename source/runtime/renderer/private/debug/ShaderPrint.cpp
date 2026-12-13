// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/ShaderPrint.hpp"
#include "builder/RDGBuilder.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/vector/Vector4.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "transfer/RDGClearPasses.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Shader parameters of `ShaderPrintDraw.hlsl:rasterLinesCS` and `rasterGlyphsCS`.
GP_BEGIN_SHADER_PARAMS(ShaderPrintRasterParams)
GP_CONSTANTS(ShaderPrintDrawGlobals, globals)
GP_SRV_BUFFER(gShaderPrint)
GP_UAV_TEXTURE(gShaderPrintOverlay)
GP_END_SHADER_PARAMS()

constexpr gp::UInt32 kWordStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));

}   // namespace

ShaderPrintDrawGlobals makeShaderPrintDrawGlobals(
    const gp::math::Matrix4x4F& viewProjection, const gp::UInt32 width, const gp::UInt32 height, const bool isSRGBOutput
) noexcept
{
    ShaderPrintDrawGlobals globals{};
    rendercore::toGpuColumnMajor(viewProjection, globals.viewProjection);
    globals.outputSize[0] = width;
    globals.outputSize[1] = height;
    globals.outputSize[2] = isSRGBOutput ? 1u : 0u;
    packShaderPrintFont(globals.font);
    return globals;
}

gp::rdg::RDGBufferHandle createShaderPrintBuffer(gp::rdg::RDGBuilder& builder) noexcept
{
    const gp::rdg::RDGBufferHandle buffer = builder.createBuffer(
        "ShaderPrint",
        gp::rhi::resource::BufferCreateDesc::create(
            "ShaderPrint",
            kShaderPrintBufferWords * kWordStride,
            kWordStride,
            gp::rhi::resource::BufferUsageFlags::StructuredBuffer |
                gp::rhi::resource::BufferUsageFlags::ShaderResource |
                gp::rhi::resource::BufferUsageFlags::UnorderedAccess
        )
    );
    static_cast<void>(gp::rdg::addClearUavPass(builder, buffer, 0u));
    return buffer;
}

gp::rdg::RDGTextureHandle addShaderPrintOverlayPasses(
    gp::rdg::RDGBuilder& builder,
    const ShaderPrintShaders& shaders,
    const gp::rdg::RDGBufferHandle printBuffer,
    const ShaderPrintDrawGlobals& globals
) noexcept
{
    if (!printBuffer.isValid())
    {
        return gp::rdg::RDGTextureHandle{};
    }
    const gp::rdg::RDGTextureHandle overlay = builder.createTexture(
        "ShaderPrintOverlay",
        gp::rhi::resource::TextureCreateDesc::create2D(
            "ShaderPrintOverlay",
            static_cast<gp::Int32>(gp::math::max(globals.outputSize[0], 1u)),
            static_cast<gp::Int32>(gp::math::max(globals.outputSize[1], 1u)),
            gp::rhi::PixelFormat::R8G8B8A8_UNorm
        )
            .setFlags(
                gp::rhi::resource::TextureCreateFlags::ShaderResource | gp::rhi::resource::TextureCreateFlags::UAV
            )
    );
    static_cast<void>(
        gp::rdg::addClearUavPass(builder, overlay, gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 0.0f))
    );

    ShaderPrintRasterParams params{};
    params.globals = globals;
    params.gShaderPrint = builder.createSRV(
        printBuffer,
        gp::rhi::view::ViewDesc::createBufferSRV()
            .setType(gp::rhi::view::BufferViewType::Structured)
            .setStride(kWordStride)
            .setNumElements(kShaderPrintBufferWords)
            .asViewDesc()
    );
    params.gShaderPrintOverlay = builder.createUAV(
        overlay,
        gp::rhi::view::ViewDesc::createTextureUAV()
            .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
            .asViewDesc()
    );
    // Both passes cover the full capacity and skip the unused slots: the counts live on the GPU.
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "ShaderPrintLines",
        params,
        shaders.lines,
        gp::rdg::RDGGroupCount{ kShaderPrintMaxLines / kShaderPrintLinesPerGroup, 1u, 1u }
    ));
    static_cast<void>(gp::rdg::addComputePass(
        builder, "ShaderPrintGlyphs", params, shaders.glyphs, gp::rdg::RDGGroupCount{ kShaderPrintMaxGlyphs, 1u, 1u }
    ));
    return overlay;
}

}   // namespace gp::renderer
