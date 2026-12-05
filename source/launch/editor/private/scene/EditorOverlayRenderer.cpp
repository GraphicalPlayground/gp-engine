// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "EditorOverlayRenderer.hpp"
#include "commands/CommandEnums.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/ClearValueBinding.hpp"
#include "device/DynamicRHI.hpp"
#include "EditorLog.hpp"
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/BoundShaderState.hpp"
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/PipelineEnums.hpp"
#include "pipeline/RasterizerStateDesc.hpp"
#include "pipeline/VertexDeclarationDesc.hpp"
#include "RDGBuilder.hpp"
#include "RDGHost.hpp"
#include "RDGPassBuilder.hpp"
#include "RenderFrameInputs.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RuntimeShaderRegistry.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "shaders/ShaderParameters.hpp"
#include "shaders/VertexShader.hpp"
#include "sync/SyncEnums.hpp"
#include <cstring>   // IWYU pragma: keep

namespace gp::editor
{

namespace
{

/// @brief Unit cube corners (`x`, `y`, `z` in `{-0.5, 0.5}`), indexed by `x | y << 1 | z << 2`.
constexpr gp::Float32 kCubeCorners[8u][3u] = {
    { -0.5f, -0.5f, -0.5f },
    {  0.5f, -0.5f, -0.5f },
    { -0.5f,  0.5f, -0.5f },
    {  0.5f,  0.5f, -0.5f },
    { -0.5f, -0.5f,  0.5f },
    {  0.5f, -0.5f,  0.5f },
    { -0.5f,  0.5f,  0.5f },
    {  0.5f,  0.5f,  0.5f }
};

/// @brief 12 triangles over the 8 corners (the pipeline does not cull, so winding is irrelevant).
constexpr gp::UInt16 kCubeIndices[36u] = {
    0u, 1u, 3u, 0u, 3u, 2u,   // -Z
    4u, 6u, 7u, 4u, 7u, 5u,   // +Z
    0u, 2u, 6u, 0u, 6u, 4u,   // -X
    1u, 5u, 7u, 1u, 7u, 3u,   // +X
    0u, 4u, 5u, 0u, 5u, 1u,   // -Y
    2u, 3u, 7u, 2u, 7u, 6u    // +Y
};

/// @brief Edge length of a light marker, in world units.
constexpr gp::Float32 kLightMarkerSize = 0.14f;

/// @brief `$Globals` of `EditorGizmo.hlsl`.
struct GizmoGlobals
{
    gp::Float32 mvp[16];
    gp::Float32 color[4];
};

/// @brief Per-frame snapshot carried by the `EditorGizmos` pass.
struct GizmoPassData
{
    const gp::rdg::RuntimeShaderRegistry* shaders{ nullptr };
    gp::rdg::RuntimePSOCache* pipelines{ nullptr };
    gp::rdg::PipelineHandle pipeline{};
    gp::rdg::ShaderAssetHandle vertexShader{};
    gp::rdg::ShaderAssetHandle pixelShader{};
    gp::rhi::resource::Buffer* vertexBuffer{ nullptr };
    gp::rhi::resource::Buffer* indexBuffer{ nullptr };
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
    gp::UInt32 markerCount{ 0u };
    GizmoGlobals markers[gp::renderer::kMaxSceneLights]{};
};

}   // namespace

bool EditorOverlayRenderer::initialize(
    gp::rdg::RDGHost& host, const gp::rdg::ShaderAssetHandle vertexShader, const gp::rdg::ShaderAssetHandle pixelShader
) noexcept
{
    gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    if (rhi == nullptr)
    {
        return false;
    }

    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    gp::rhi::resource::ResourceArrayUploadView vertexUpload(
        kCubeCorners, static_cast<gp::UInt32>(sizeof(kCubeCorners))
    );
    gp::rhi::resource::BufferCreateDesc vertexDesc =
        gp::rhi::resource::BufferCreateDesc::createVertex<gp::Float32[3]>("GizmoVertexBuffer", 8u);
    vertexDesc.setInitActionResourceArray(&vertexUpload);
    m_vertexBuffer = cmdList.createBuffer(vertexDesc);

    gp::rhi::resource::ResourceArrayUploadView indexUpload(kCubeIndices, static_cast<gp::UInt32>(sizeof(kCubeIndices)));
    gp::rhi::resource::BufferCreateDesc indexDesc =
        gp::rhi::resource::BufferCreateDesc::createIndex<gp::UInt16>("GizmoIndexBuffer", 36u);
    indexDesc.setInitActionResourceArray(&indexUpload);
    m_indexBuffer = cmdList.createBuffer(indexDesc);

    using namespace gp::rhi::pipeline;
    VertexDeclarationElementList elements{};
    elements.pushBack(
        VertexElement(0u, 0u, VertexElementType::Float3, 0u, static_cast<gp::UInt16>(sizeof(kCubeCorners[0])))
    );
    m_vertexDeclaration = rhi->createVertexDeclaration(elements);
    m_blendState = rhi->createBlendState(BlendStateDesc{});
    m_rasterizerState =
        rhi->createRasterizerState(RasterizerStateDesc(RasterizerFillMode::Solid, RasterizerCullMode::None, false));
    m_depthState = rhi->createDepthStencilState(DepthStencilStateDesc(false, CompareFunction::DepthNearOrEqual));

    if (!m_vertexBuffer.isValid() || !m_indexBuffer.isValid() || !m_vertexDeclaration.isValid() ||
        !m_blendState.isValid() || !m_rasterizerState.isValid() || !m_depthState.isValid())
    {
        GP_LOG_ERROR(LogEditor, "Failed to create the editor gizmo resources.");
        shutdown();
        return false;
    }

    m_host = &host;
    m_vertexShader = vertexShader;
    m_pixelShader = pixelShader;
    return true;
}

void EditorOverlayRenderer::shutdown() noexcept
{
    if (m_host != nullptr)
    {
        static_cast<void>(m_host->getPSOCache().unregisterPipeline(m_pipeline));
    }
    m_host = nullptr;
    m_pipeline = gp::rdg::PipelineHandle{};
    m_pipelineFormat = gp::rhi::PixelFormat::Unknown;
    m_vertexBuffer.reset();
    m_indexBuffer.reset();
    m_vertexDeclaration.reset();
    m_blendState.reset();
    m_rasterizerState.reset();
    m_depthState.reset();
    m_sceneColorTexture.reset();
}

void EditorOverlayRenderer::updateSceneTarget(const gp::UInt32 width, const gp::UInt32 height) noexcept
{
    if (!isReady() || width == 0u || height == 0u)
    {
        m_sceneColorTexture.reset();
        return;
    }
    if (m_sceneColorTexture.isValid() && m_sceneColorTexture->getSizeX() == width &&
        m_sceneColorTexture->getSizeY() == height)
    {
        return;
    }

    // Starts in the SRV state every frame ends in, so RDG's import has a valid source state.
    const gp::rhi::resource::TextureCreateDesc colorDesc =
        gp::rhi::resource::TextureCreateDesc::create2D(
            "SceneViewportColor",
            static_cast<gp::Int32>(width),
            static_cast<gp::Int32>(height),
            gp::rhi::PixelFormat::R8G8B8A8_UNorm
        )
            .setFlags(
                gp::rhi::resource::TextureCreateFlags::RenderTargetable |
                gp::rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(gp::rhi::resource::ClearValueBinding::kBlack)
            .setInitialState(gp::rhi::sync::ResourceAccess::SRVGraphics);

    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    m_sceneColorTexture = cmdList.createTexture(colorDesc);
    if (!m_sceneColorTexture.isValid())
    {
        GP_LOG_ERROR(LogEditor, "Failed to create scene viewport color target ({}x{}).", width, height);
        return;
    }
    cmdList.immediateFlush(gp::rhi::command::ImmediateFlushType::FlushRHIThread);
}

gp::rdg::PipelineHandle EditorOverlayRenderer::getPipeline(
    const gp::rhi::PixelFormat format, const gp::rhi::resource::TextureCreateFlags flags
) noexcept
{
    using gp::rhi::pipeline::GraphicsPipelineStateInitializer;
    const gp::rhi::resource::TextureCreateFlags relevantFlags =
        flags & GraphicsPipelineStateInitializer::kRelevantRenderTargetFlagMask;
    if (m_pipeline.isValid() && m_pipelineFormat == format && m_pipelineFlags == relevantFlags)
    {
        return m_pipeline;
    }

    gp::rdg::RuntimePSOCache& cache = m_host->getPSOCache();
    static_cast<void>(cache.unregisterPipeline(m_pipeline));

    // Mirrors the render pass `addGizmoPass()` opens: one loaded color target, depth loaded read-only.
    GraphicsPipelineStateInitializer initializer{};
    initializer.boundShaderState =
        gp::rhi::pipeline::BoundShaderStateInput(m_vertexDeclaration.get(), nullptr, nullptr);
    initializer.blendState = m_blendState.get();
    initializer.rasterizerState = m_rasterizerState.get();
    initializer.depthStencilState = m_depthState.get();
    initializer.primitiveType = gp::rhi::pipeline::PrimitiveType::TriangleList;
    initializer.renderTargetsEnabled = 1u;
    initializer.renderTargetFormats[0] = format;
    initializer.renderTargetFlags[0] = relevantFlags;
    initializer.depthStencilTargetFormat = gp::rhi::PixelFormat::D32_Float;
    initializer.depthStencilTargetFlag = gp::rhi::resource::TextureCreateFlags::DepthStencilTargetable;
    initializer.depthTargetLoadAction = gp::rhi::command::RenderTargetLoadAction::Load;
    initializer.depthTargetStoreAction = gp::rhi::command::RenderTargetStoreAction::Store;
    initializer.depthStencilAccess = gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop;

    m_pipeline = cache.registerGraphicsPipeline(initializer, m_vertexShader, m_pixelShader);
    m_pipelineFormat = format;
    m_pipelineFlags = relevantFlags;
    return m_pipeline;
}

void EditorOverlayRenderer::addGizmoPass(
    gp::rdg::RDGBuilder& builder,
    const gp::rdg::RDGTextureHandle colorTarget,
    const gp::rdg::RDGTextureHandle sceneDepth,
    const gp::Float32 (&viewProjection)[16],
    const gp::ConstVectorView<gp::renderer::GpuLight> lights
) noexcept
{
    const gp::rdg::RDGTextureNode* const targetNode = builder.getTextureNode(colorTarget);
    if (!isReady() || targetNode == nullptr || !sceneDepth.isValid() || lights.isEmpty())
    {
        return;
    }

    GizmoPassData gizmoData{};
    gizmoData.shaders = &m_host->getShaderRegistry();
    gizmoData.pipelines = &m_host->getPSOCache();
    gizmoData.pipeline = getPipeline(targetNode->desc.format, targetNode->desc.flags);
    gizmoData.vertexShader = m_vertexShader;
    gizmoData.pixelShader = m_pixelShader;
    gizmoData.vertexBuffer = m_vertexBuffer.get();
    gizmoData.indexBuffer = m_indexBuffer.get();
    gizmoData.width = static_cast<gp::UInt32>(targetNode->desc.extent.x);
    gizmoData.height = static_cast<gp::UInt32>(targetNode->desc.extent.y);
    for (const gp::renderer::GpuLight& light: lights)
    {
        if (gizmoData.markerCount == gp::renderer::kMaxSceneLights)
        {
            break;
        }
        if (light.type != gp::renderer::GpuLightType::Point)
        {
            continue;
        }
        // `viewProjection * translate(position) * scale(size)`, built column by column.
        const gp::Float32 model[16] = { kLightMarkerSize,
                                        0.0f,
                                        0.0f,
                                        0.0f,
                                        0.0f,
                                        kLightMarkerSize,
                                        0.0f,
                                        0.0f,
                                        0.0f,
                                        0.0f,
                                        kLightMarkerSize,
                                        0.0f,
                                        light.position[0],
                                        light.position[1],
                                        light.position[2],
                                        1.0f };
        GizmoGlobals& marker = gizmoData.markers[gizmoData.markerCount++];
        for (gp::UInt32 column = 0u; column < 4u; ++column)
        {
            for (gp::UInt32 row = 0u; row < 4u; ++row)
            {
                gp::Float32 sum = 0.0f;
                for (gp::UInt32 k = 0u; k < 4u; ++k)
                {
                    sum += viewProjection[k * 4u + row] * model[column * 4u + k];
                }
                marker.mvp[column * 4u + row] = sum;
            }
        }
        // `GpuLight::color` is scaled by the intensity: show its hue at full brightness.
        const gp::Float32 maxRG = (light.color[0] > light.color[1]) ? light.color[0] : light.color[1];
        const gp::Float32 maxChannel = (maxRG > light.color[2]) ? maxRG : light.color[2];
        const gp::Float32 invMax = (maxChannel > 0.0f) ? 1.0f / maxChannel : 0.0f;
        for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
        {
            marker.color[channel] = light.color[channel] * invMax;
        }
        marker.color[3] = 1.0f;
    }

    static_cast<void>(builder.addPass<GizmoPassData>(
        "EditorGizmos",
        gp::rdg::RDGPassFlags::Raster,
        [colorTarget, sceneDepth, &gizmoData](gp::rdg::RDGPassBuilder& passBuilder, GizmoPassData& passData) -> void
    {
        static_cast<void>(passBuilder.writeRenderTarget(
            0u,
            colorTarget,
            gp::rhi::command::RenderTargetLoadAction::Load,
            gp::rhi::command::RenderTargetStoreAction::Store
        ));
        static_cast<void>(passBuilder.writeDepthStencil(
            sceneDepth,
            gp::rhi::command::RenderTargetLoadAction::Load,
            gp::rhi::command::RenderTargetStoreAction::Store,
            gp::rhi::command::RenderTargetLoadAction::NoAction,
            gp::rhi::command::RenderTargetStoreAction::NoAction,
            gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop
        ));
        passData = gizmoData;
    },
        [](const gp::rdg::RDGPassExecutionContext& ctx, const GizmoPassData& passData) -> void
    {
        gp::rhi::pipeline::GraphicsPipelineState* const pipeline =
            passData.pipelines->resolveGraphicsPipeline(passData.pipeline);
        gp::rhi::shader::VertexShader* const vertexShader =
            passData.shaders->getShaderAs<gp::rhi::shader::VertexShader>(passData.vertexShader);
        if (pipeline == nullptr || vertexShader == nullptr)
        {
            return;
        }

        ctx.cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(passData.width), static_cast<gp::Float32>(passData.height), 1.0f
        );
        ctx.cmdList.setGraphicsPipelineState(pipeline, 0u, true);
        ctx.cmdList.setStreamSource(0u, passData.vertexBuffer, 0u);
        for (gp::UInt32 i = 0u; i < passData.markerCount; ++i)
        {
            gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(GizmoGlobals)), &passData.markers[i]);
            ctx.cmdList.setBatchedShaderParameters(vertexShader, params);
            ctx.cmdList.drawIndexedPrimitive(passData.indexBuffer, 0, 0u, 8u, 0u, 12u, 1u);
        }
    }
    ));
}

}   // namespace gp::editor
