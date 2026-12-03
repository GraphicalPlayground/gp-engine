// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "DeferredRenderer.hpp"
#include "commands/CommandList.hpp"
#include "core/ClearValueBinding.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "maths/vector/Vector4.hpp"
#include "RDGBuilder.hpp"
#include "RDGHost.hpp"
#include "RDGResourceResolver.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "SceneTextures.hpp"
#include <cstring>

namespace gp::renderer
{

namespace
{

using gp::rdg::RDGBufferHandle;
using gp::rdg::RDGPassBuilder;
using gp::rdg::RDGPassExecutionContext;
using gp::rdg::RDGPassFlags;
using gp::rdg::RDGTextureHandle;
using gp::rhi::command::RenderTargetLoadAction;
using gp::rhi::command::RenderTargetStoreAction;
using gp::rhi::resource::TextureCreateDesc;
using gp::rhi::resource::TextureCreateFlags;
using gp::rhi::sync::ResourceAccess;

/// @brief Screen tile edge, in pixels, of the light culling grid.
constexpr gp::UInt32 kLightTileSize = 16u;

/// @brief Light indices stored per tile (one `UInt32` each, slot 0 holding the count).
constexpr gp::UInt32 kMaxLightsPerTile = 64u;

struct EmptyPassData
{};

/// @brief Pass data of a pass that writes one texture through a UAV.
struct UAVPassData
{
    gp::rdg::RDGUAVHandle output{};
};

[[nodiscard]] gp::rhi::view::ViewDesc makeTexture2DUAVDesc() noexcept
{
    return gp::rhi::view::ViewDesc::createTextureUAV()
        .setDimension(gp::rhi::resource::TextureDimension::Texture2D)
        .asViewDesc();
}

[[nodiscard]] gp::rhi::resource::TextureDesc makeTargetDesc(
    const char* const name,
    const DeferredRendererSettings& settings,
    const gp::rhi::PixelFormat format,
    const TextureCreateFlags flags
) noexcept
{
    return TextureCreateDesc::create2D(
               name, static_cast<gp::Int32>(settings.renderWidth), static_cast<gp::Int32>(settings.renderHeight), format
    )
        .setFlags(flags)
        .setClearValue(gp::rhi::resource::ClearValueBinding::kBlack);
}

}   // namespace

bool DeferredRenderer::supportsDynamicReloading() const noexcept
{
    return true;
}

void DeferredRenderer::registerPasses(gp::rdg::RDGHost& host, const gp::rdg::RDGFeatureId feature) noexcept
{
    host.getPassRegistry().registerPass(feature, &DeferredRenderer::buildGraph, this);
}

gp::UInt32 DeferredRenderer::getSettingsVersion() const noexcept
{
    return kSettingsVersion;
}

gp::ConstVectorView<gp::UInt8> DeferredRenderer::getSettings() const noexcept
{
    return gp::ConstVectorView<gp::UInt8>(reinterpret_cast<const gp::UInt8*>(&m_settings), sizeof(m_settings));
}

void DeferredRenderer::restoreSettings(const gp::ConstVectorView<gp::UInt8> settings) noexcept
{
    if (settings.size() == sizeof(m_settings))
    {
        std::memcpy(&m_settings, settings.data(), sizeof(m_settings));
    }
}

void DeferredRenderer::buildGraph(
    gp::rdg::RDGBuilder& builder, const RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    const DeferredRendererSettings settings = static_cast<const DeferredRenderer*>(userData)->m_settings;
    constexpr TextureCreateFlags kRenderTarget =
        TextureCreateFlags::RenderTargetable | TextureCreateFlags::ShaderResource;
    constexpr TextureCreateFlags kStorage = TextureCreateFlags::ShaderResource | TextureCreateFlags::UAV;

    const gp::rhi::resource::TextureDesc depthDesc =
        TextureCreateDesc::create2D(
            "SceneDepth",
            static_cast<gp::Int32>(settings.renderWidth),
            static_cast<gp::Int32>(settings.renderHeight),
            gp::rhi::PixelFormat::D32_Float
        )
            .setFlags(TextureCreateFlags::DepthStencilTargetable | TextureCreateFlags::ShaderResource)
            .setClearValue(gp::rhi::resource::ClearValueBinding::kDepthOne);
    const RDGTextureHandle sceneDepth = builder.createTexture("SceneDepth", depthDesc);
    const RDGTextureHandle gbufferA = builder.createTexture(
        "GBufferA", makeTargetDesc("GBufferA", settings, gp::rhi::PixelFormat::R8G8B8A8_UNorm, kRenderTarget)
    );
    const RDGTextureHandle gbufferB = builder.createTexture(
        "GBufferB", makeTargetDesc("GBufferB", settings, gp::rhi::PixelFormat::R10G10B10A2_UNorm, kRenderTarget)
    );
    const RDGTextureHandle gbufferC = builder.createTexture(
        "GBufferC", makeTargetDesc("GBufferC", settings, gp::rhi::PixelFormat::R8G8B8A8_UNorm, kRenderTarget)
    );
    const RDGTextureHandle sceneColorHDR = builder.createTexture(
        "SceneColorHDR", makeTargetDesc("SceneColorHDR", settings, gp::rhi::PixelFormat::R16G16B16A16_Float, kStorage)
    );
    const gp::UInt32 tileCount = ((settings.renderWidth + kLightTileSize - 1u) / kLightTileSize) *
                                 ((settings.renderHeight + kLightTileSize - 1u) / kLightTileSize);
    const RDGBufferHandle lightGrid = builder.createBuffer(
        "LightGrid",
        gp::rhi::resource::BufferCreateDesc::create(
            "LightGrid",
            tileCount * kMaxLightsPerTile * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            gp::rhi::resource::BufferUsageFlags::StructuredBuffer |
                gp::rhi::resource::BufferUsageFlags::UnorderedAccess |
                gp::rhi::resource::BufferUsageFlags::ShaderResource
        )
    );

    static_cast<void>(builder.addPass<EmptyPassData>(
        "DepthPrePass",
        RDGPassFlags::Raster,
        [sceneDepth](RDGPassBuilder& passBuilder, EmptyPassData&) -> void
    {
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            RenderTargetLoadAction::Clear,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        ));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));

    // Depth is complete after the pre-pass: the G-buffer tests against it read-only (depth-equal, no writes).
    static_cast<void>(builder.addPass<EmptyPassData>(
        "GBuffer",
        RDGPassFlags::Raster,
        [sceneDepth, gbufferA, gbufferB, gbufferC](RDGPassBuilder& passBuilder, EmptyPassData&) -> void
    {
        static_cast<void>(
            passBuilder.writeRenderTarget(0u, gbufferA, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(
            passBuilder.writeRenderTarget(1u, gbufferB, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(
            passBuilder.writeRenderTarget(2u, gbufferC, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            RenderTargetLoadAction::Load,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop
        ));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));

    // Only needs depth, so it runs on the async queue while the G-buffer rasterizes.
    static_cast<void>(builder.addPass<EmptyPassData>(
        "LightCull",
        RDGPassFlags::Compute | RDGPassFlags::AsyncCompute,
        [sceneDepth, lightGrid](RDGPassBuilder& passBuilder, EmptyPassData&) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneDepth, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeBuffer(lightGrid, ResourceAccess::UAVCompute));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));

    static_cast<void>(builder.addPass<UAVPassData>(
        "DeferredLighting",
        RDGPassFlags::Compute,
        [sceneDepth, gbufferA, gbufferB, gbufferC, lightGrid, sceneColorHDR](
            RDGPassBuilder& passBuilder, UAVPassData& passData
        ) -> void
    {
        for (const RDGTextureHandle gbuffer: { gbufferA, gbufferB, gbufferC, sceneDepth })
        {
            static_cast<void>(passBuilder.readTexture(gbuffer, ResourceAccess::SRVCompute));
        }
        static_cast<void>(passBuilder.readBuffer(lightGrid, ResourceAccess::SRVCompute));
        static_cast<void>(passBuilder.writeTexture(sceneColorHDR, ResourceAccess::UAVCompute));
        passData.output = passBuilder.createUAV(sceneColorHDR, makeTexture2DUAVDesc());
    },
        [](const RDGPassExecutionContext& ctx, const UAVPassData& passData) -> void
    {
        ctx.cmdList.clearUAVFloat(
            ctx.resources.getUAV(passData.output), gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 1.0f)
        );
    }
    ));

    // A host-provided view target (e.g. an editor viewport texture) replaces the backbuffer.
    const SceneViewOutput* const viewOutput = builder.getBlackboard().tryGet<SceneViewOutput>();
    const RDGTextureHandle target =
        (viewOutput != nullptr && viewOutput->colorTarget.isValid()) ? viewOutput->colorTarget : backBuffer;

    // Headless frames have no swapchain root, so the output is kept alive explicitly.
    const bool isHeadless = !target.isValid();
    const RDGTextureHandle output =
        isHeadless ? builder.createTexture(
                         "SceneColorLDR",
                         makeTargetDesc("SceneColorLDR", settings, gp::rhi::PixelFormat::R8G8B8A8_UNorm, kRenderTarget)
                     )
                   : target;
    static_cast<void>(builder.addPass<EmptyPassData>(
        "Tonemap",
        isHeadless ? RDGPassFlags::Raster | RDGPassFlags::NeverCull : RDGPassFlags::Raster,
        [sceneColorHDR, output](RDGPassBuilder& passBuilder, EmptyPassData&) -> void
    {
        static_cast<void>(passBuilder.readTexture(sceneColorHDR, ResourceAccess::SRVGraphicsPixel));
        // shortcut: clears in place of the tonemap shader so passes composited later load defined pixels; drop the
        // clear once a fullscreen tonemap writes every pixel.
        static_cast<void>(
            passBuilder.writeRenderTarget(0u, output, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));

    SceneTextures& sceneTextures = builder.getBlackboard().create<SceneTextures>();
    sceneTextures.sceneDepth = sceneDepth;
    sceneTextures.sceneColor = output;
}

}   // namespace gp::renderer
