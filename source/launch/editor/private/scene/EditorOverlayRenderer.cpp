// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "EditorOverlayRenderer.hpp"
#include "builder/RDGBuilder.hpp"
#include "builder/RDGPassBuilder.hpp"
#include "commands/CommandEnums.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "core/ClearValueBinding.hpp"
#include "deferred/RenderFrameInputs.hpp"   // IWYU pragma: keep
#include "device/DynamicRHI.hpp"
#include "EditorLog.hpp"
#include "execution/RDGHost.hpp"
#include "memory/Memory.hpp"
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/BoundShaderState.hpp"
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/PipelineEnums.hpp"
#include "pipeline/RasterizerStateDesc.hpp"
#include "pipeline/VertexDeclarationDesc.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "shaders/ShaderParameters.hpp"
#include "shaders/VertexShader.hpp"
#include "sync/SyncEnums.hpp"
#include <cmath>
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

/// @brief Segments around the cone base.
constexpr gp::UInt32 kConeSegments = 16u;

/// @brief Segments around the torus ring (major circle).
constexpr gp::UInt32 kTorusMajorSegments = 48u;

/// @brief Segments around the torus tube (minor circle).
constexpr gp::UInt32 kTorusMinorSegments = 8u;

/// @brief Torus tube radius, relative to its unit major radius.
constexpr gp::Float32 kTorusTubeRadius = 0.02f;

/// @brief Vertex count of the cone: apex, base center, base ring.
constexpr gp::UInt32 kConeVertexCount = 2u + kConeSegments;

/// @brief Vertex count of the torus grid.
constexpr gp::UInt32 kTorusVertexCount = kTorusMajorSegments * kTorusMinorSegments;

/// @brief Vertex count of every mesh, back to back.
constexpr gp::UInt32 kGizmoVertexCount = 8u + kConeVertexCount + kTorusVertexCount;

/// @brief Index count of the cone: one side and one base triangle per segment.
constexpr gp::UInt32 kConeIndexCount = kConeSegments * 6u;

/// @brief Index count of the torus: two triangles per grid cell.
constexpr gp::UInt32 kTorusIndexCount = kTorusMajorSegments * kTorusMinorSegments * 6u;

/// @brief Index count of every mesh, back to back.
constexpr gp::UInt32 kGizmoIndexCount = 36u + kConeIndexCount + kTorusIndexCount;

static_assert(kGizmoVertexCount <= 0xFFFFu, "Gizmo meshes use 16-bit indices.");

/// @brief Index range of one `GizmoMesh` inside the shared index buffer.
struct GizmoMeshRange
{
    gp::UInt32 firstIndex;
    gp::UInt32 indexCount;
};

/// @brief Index ranges, in `GizmoMesh` order (cube, cone, torus).
constexpr GizmoMeshRange kGizmoMeshRanges[static_cast<gp::UInt32>(GizmoMesh::Count)] = {
    {                    0u,              36u },
    {                   36u,  kConeIndexCount },
    { 36u + kConeIndexCount, kTorusIndexCount }
};

/// @brief Edge length of a light marker, in world units.
constexpr gp::Float32 kLightMarkerSize = 0.14f;

/// @brief `$Globals` of `EditorGizmo.hlsl`.
struct GizmoGlobals
{
    gp::Float32 mvp[16];
    gp::Float32 color[4];
};

/// @brief One recorded draw: shader constants and the mesh they apply to.
struct GizmoDrawCommand
{
    GizmoGlobals globals{};
    GizmoMesh mesh{ GizmoMesh::Cube };
};

/// @brief Per-frame snapshot carried by the `EditorGizmos` pass.
struct GizmoPassData
{
    const gp::rdg::RuntimeShaderRegistry* shaders{ nullptr };
    gp::rdg::RuntimePSOCache* pipelines{ nullptr };
    gp::rdg::PipelineHandle pipeline{};
    gp::rdg::PipelineHandle onTopPipeline{};
    gp::rdg::ShaderAssetHandle vertexShader{};
    gp::rdg::ShaderAssetHandle pixelShader{};
    gp::rhi::resource::Buffer* vertexBuffer{ nullptr };
    gp::rhi::resource::Buffer* indexBuffer{ nullptr };
    gp::UInt32 width{ 0u };
    gp::UInt32 height{ 0u };
    gp::UInt32 markerCount{ 0u };
    gp::UInt32 handleCount{ 0u };
    GizmoDrawCommand markers[EditorOverlayRenderer::kMaxLightMarkers]{};
    GizmoDrawCommand handles[EditorOverlayRenderer::kMaxHandleDraws]{};
};

/// @brief Writes `viewProjection * model` (both column-major) into `outMvp`.
/// @param[in] viewProjection Column-major view-projection.
/// @param[in] model Column-major world-from-model matrix.
/// @param[out] outMvp Column-major product.
void multiplyColumnMajor(
    const gp::Float32 (&viewProjection)[16], const gp::Float32 (&model)[16], gp::Float32 (&outMvp)[16]
) noexcept
{
    for (gp::UInt32 column = 0u; column < 4u; ++column)
    {
        for (gp::UInt32 row = 0u; row < 4u; ++row)
        {
            gp::Float32 sum = 0.0f;
            for (gp::UInt32 k = 0u; k < 4u; ++k)
            {
                sum += viewProjection[k * 4u + row] * model[column * 4u + k];
            }
            outMvp[column * 4u + row] = sum;
        }
    }
}

/// @brief Records draws in one pipeline, one constant upload and indexed draw each.
/// @param[in] ctx Pass execution context.
/// @param[in] passData Pass snapshot (buffers, shaders).
/// @param[in] pipeline Resolved pipeline to bind.
/// @param[in] vertexShader Resolved vertex shader receiving `$Globals`.
/// @param[in] commands First draw.
/// @param[in] count Draw count.
void recordDraws(
    const gp::rdg::RDGPassExecutionContext& ctx,
    const GizmoPassData& passData,
    gp::rhi::pipeline::GraphicsPipelineState* const pipeline,
    gp::rhi::shader::VertexShader* const vertexShader,
    const GizmoDrawCommand* const commands,
    const gp::UInt32 count
) noexcept
{
    if (count == 0u)
    {
        return;
    }
    ctx.cmdList.setGraphicsPipelineState(pipeline, 0u, true);
    ctx.cmdList.setStreamSource(0u, passData.vertexBuffer, 0u);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        const GizmoMeshRange& range = kGizmoMeshRanges[static_cast<gp::UInt32>(commands[i].mesh)];
        gp::rhi::shader::BatchedShaderParameters& params = ctx.cmdList.getScratchShaderParameters();
        params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(GizmoGlobals)), &commands[i].globals);
        ctx.cmdList.setBatchedShaderParameters(vertexShader, params);
        ctx.cmdList.drawIndexedPrimitive(
            passData.indexBuffer, 0, 0u, kGizmoVertexCount, range.firstIndex, range.indexCount / 3u, 1u
        );
    }
}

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

    // Bake every unit mesh into one vertex and one index buffer: cube, then cone, then torus.
    gp::Float32 vertices[kGizmoVertexCount][3]{};
    gp::UInt16 indices[kGizmoIndexCount]{};
    gp::memory::copyMemory(vertices, kCubeCorners, sizeof(kCubeCorners));
    gp::memory::copyMemory(indices, kCubeIndices, sizeof(kCubeIndices));
    constexpr gp::Float32 kTwoPi = 6.28318530718f;

    constexpr gp::UInt32 kConeApex = 8u;
    constexpr gp::UInt32 kConeCenter = 9u;
    constexpr gp::UInt32 kConeRing = 10u;
    vertices[kConeApex][2] = 1.0f;
    gp::UInt32 index = 36u;
    for (gp::UInt32 segment = 0u; segment < kConeSegments; ++segment)
    {
        const gp::Float32 angle = kTwoPi * static_cast<gp::Float32>(segment) / static_cast<gp::Float32>(kConeSegments);
        vertices[kConeRing + segment][0] = std::cos(angle);
        vertices[kConeRing + segment][1] = std::sin(angle);
        const gp::UInt16 current = static_cast<gp::UInt16>(kConeRing + segment);
        const gp::UInt16 next = static_cast<gp::UInt16>(kConeRing + (segment + 1u) % kConeSegments);
        indices[index++] = static_cast<gp::UInt16>(kConeApex);
        indices[index++] = current;
        indices[index++] = next;
        indices[index++] = static_cast<gp::UInt16>(kConeCenter);
        indices[index++] = next;
        indices[index++] = current;
    }

    constexpr gp::UInt32 kTorusFirst = kConeRing + kConeSegments;
    for (gp::UInt32 major = 0u; major < kTorusMajorSegments; ++major)
    {
        const gp::Float32 majorAngle =
            kTwoPi * static_cast<gp::Float32>(major) / static_cast<gp::Float32>(kTorusMajorSegments);
        for (gp::UInt32 minor = 0u; minor < kTorusMinorSegments; ++minor)
        {
            const gp::Float32 minorAngle =
                kTwoPi * static_cast<gp::Float32>(minor) / static_cast<gp::Float32>(kTorusMinorSegments);
            const gp::Float32 radius = 1.0f + kTorusTubeRadius * std::cos(minorAngle);
            gp::Float32(&vertex)[3] = vertices[kTorusFirst + major * kTorusMinorSegments + minor];
            vertex[0] = radius * std::cos(majorAngle);
            vertex[1] = radius * std::sin(majorAngle);
            vertex[2] = kTorusTubeRadius * std::sin(minorAngle);

            const gp::UInt32 nextMajor = (major + 1u) % kTorusMajorSegments;
            const gp::UInt32 nextMinor = (minor + 1u) % kTorusMinorSegments;
            const gp::UInt16 a = static_cast<gp::UInt16>(kTorusFirst + major * kTorusMinorSegments + minor);
            const gp::UInt16 b = static_cast<gp::UInt16>(kTorusFirst + nextMajor * kTorusMinorSegments + minor);
            const gp::UInt16 c = static_cast<gp::UInt16>(kTorusFirst + nextMajor * kTorusMinorSegments + nextMinor);
            const gp::UInt16 d = static_cast<gp::UInt16>(kTorusFirst + major * kTorusMinorSegments + nextMinor);
            indices[index++] = a;
            indices[index++] = b;
            indices[index++] = c;
            indices[index++] = a;
            indices[index++] = c;
            indices[index++] = d;
        }
    }

    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    gp::rhi::resource::ResourceArrayUploadView vertexUpload(vertices, static_cast<gp::UInt32>(sizeof(vertices)));
    gp::rhi::resource::BufferCreateDesc vertexDesc =
        gp::rhi::resource::BufferCreateDesc::createVertex<gp::Float32[3]>("GizmoVertexBuffer", kGizmoVertexCount);
    vertexDesc.setInitActionResourceArray(&vertexUpload);
    m_vertexBuffer = cmdList.createBuffer(vertexDesc);

    gp::rhi::resource::ResourceArrayUploadView indexUpload(indices, static_cast<gp::UInt32>(sizeof(indices)));
    gp::rhi::resource::BufferCreateDesc indexDesc =
        gp::rhi::resource::BufferCreateDesc::createIndex<gp::UInt16>("GizmoIndexBuffer", kGizmoIndexCount);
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
    m_onTopDepthState = rhi->createDepthStencilState(DepthStencilStateDesc(false, CompareFunction::Always));

    if (!m_vertexBuffer.isValid() || !m_indexBuffer.isValid() || !m_vertexDeclaration.isValid() ||
        !m_blendState.isValid() || !m_rasterizerState.isValid() || !m_depthState.isValid() ||
        !m_onTopDepthState.isValid())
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
        static_cast<void>(m_host->getPSOCache().unregisterPipeline(m_onTopPipeline));
    }
    m_host = nullptr;
    m_pipeline = gp::rdg::PipelineHandle{};
    m_onTopPipeline = gp::rdg::PipelineHandle{};
    m_pipelineFormat = gp::rhi::PixelFormat::Unknown;
    m_vertexBuffer.reset();
    m_indexBuffer.reset();
    m_vertexDeclaration.reset();
    m_blendState.reset();
    m_rasterizerState.reset();
    m_depthState.reset();
    m_onTopDepthState.reset();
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

bool EditorOverlayRenderer::updatePipelines(
    const gp::rhi::PixelFormat format, const gp::rhi::resource::TextureCreateFlags flags
) noexcept
{
    const gp::rhi::resource::TextureCreateFlags relevantFlags =
        flags & gp::rhi::pipeline::GraphicsPipelineStateInitializer::kRelevantRenderTargetFlagMask;
    if (m_pipelineFormat != format || m_pipelineFlags != relevantFlags || !m_pipeline.isValid() ||
        !m_onTopPipeline.isValid())
    {
        gp::rdg::RuntimePSOCache& cache = m_host->getPSOCache();
        static_cast<void>(cache.unregisterPipeline(m_pipeline));
        static_cast<void>(cache.unregisterPipeline(m_onTopPipeline));
        m_pipelineFormat = format;
        m_pipelineFlags = relevantFlags;
        m_pipeline = registerPipeline(m_depthState.get());
        m_onTopPipeline = registerPipeline(m_onTopDepthState.get());
    }
    return m_pipeline.isValid() && m_onTopPipeline.isValid();
}

gp::rdg::PipelineHandle
    EditorOverlayRenderer::registerPipeline(gp::rhi::pipeline::DepthStencilState* const depthState) noexcept
{
    // Mirrors the render pass `addGizmoPass()` opens: one loaded color target, depth loaded read-only.
    gp::rhi::pipeline::GraphicsPipelineStateInitializer initializer{};
    initializer.boundShaderState =
        gp::rhi::pipeline::BoundShaderStateInput(m_vertexDeclaration.get(), nullptr, nullptr);
    initializer.blendState = m_blendState.get();
    initializer.rasterizerState = m_rasterizerState.get();
    initializer.depthStencilState = depthState;
    initializer.primitiveType = gp::rhi::pipeline::PrimitiveType::TriangleList;
    initializer.renderTargetsEnabled = 1u;
    initializer.renderTargetFormats[0] = m_pipelineFormat;
    initializer.renderTargetFlags[0] = m_pipelineFlags;
    initializer.depthStencilTargetFormat = gp::rhi::PixelFormat::D32_Float;
    initializer.depthStencilTargetFlag = gp::rhi::resource::TextureCreateFlags::DepthStencilTargetable;
    initializer.depthTargetLoadAction = gp::rhi::command::RenderTargetLoadAction::Load;
    initializer.depthTargetStoreAction = gp::rhi::command::RenderTargetStoreAction::Store;
    initializer.depthStencilAccess = gp::rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop;
    return m_host->getPSOCache().registerGraphicsPipeline(initializer, m_vertexShader, m_pixelShader);
}

void EditorOverlayRenderer::addGizmoPass(
    gp::rdg::RDGBuilder& builder,
    const gp::rdg::RDGTextureHandle colorTarget,
    const gp::rdg::RDGTextureHandle sceneDepth,
    const gp::Float32 (&viewProjection)[16],
    const gp::ConstVectorView<gp::renderer::GpuLight> lights,
    const gp::ConstVectorView<GizmoDraw> handles
) noexcept
{
    const gp::rdg::RDGTextureNode* const targetNode = builder.getTextureNode(colorTarget);
    if (!isReady() || targetNode == nullptr || !sceneDepth.isValid() || (lights.isEmpty() && handles.isEmpty()) ||
        !updatePipelines(targetNode->desc.format, targetNode->desc.flags))
    {
        return;
    }

    GizmoPassData gizmoData{};
    gizmoData.shaders = &m_host->getShaderRegistry();
    gizmoData.pipelines = &m_host->getPSOCache();
    gizmoData.pipeline = m_pipeline;
    gizmoData.onTopPipeline = m_onTopPipeline;
    gizmoData.vertexShader = m_vertexShader;
    gizmoData.pixelShader = m_pixelShader;
    gizmoData.vertexBuffer = m_vertexBuffer.get();
    gizmoData.indexBuffer = m_indexBuffer.get();
    gizmoData.width = static_cast<gp::UInt32>(targetNode->desc.extent.x);
    gizmoData.height = static_cast<gp::UInt32>(targetNode->desc.extent.y);
    for (const gp::renderer::GpuLight& light: lights)
    {
        if (gizmoData.markerCount == EditorOverlayRenderer::kMaxLightMarkers)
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
        GizmoGlobals& marker = gizmoData.markers[gizmoData.markerCount++].globals;
        multiplyColumnMajor(viewProjection, model, marker.mvp);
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
    for (const GizmoDraw& handle: handles)
    {
        if (gizmoData.handleCount == kMaxHandleDraws)
        {
            break;
        }
        GizmoDrawCommand& command = gizmoData.handles[gizmoData.handleCount++];
        multiplyColumnMajor(viewProjection, handle.worldFromModel, command.globals.mvp);
        gp::memory::copyMemory(command.globals.color, handle.color, sizeof(command.globals.color));
        command.mesh = handle.mesh;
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
        gp::rhi::pipeline::GraphicsPipelineState* const onTopPipeline =
            passData.pipelines->resolveGraphicsPipeline(passData.onTopPipeline);
        gp::rhi::shader::VertexShader* const vertexShader =
            passData.shaders->getShaderAs<gp::rhi::shader::VertexShader>(passData.vertexShader);
        if (pipeline == nullptr || onTopPipeline == nullptr || vertexShader == nullptr)
        {
            return;
        }

        ctx.cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(passData.width), static_cast<gp::Float32>(passData.height), 1.0f
        );
        // Markers first, occluded by the scene; handles last, over everything (including the markers).
        recordDraws(ctx, passData, pipeline, vertexShader, passData.markers, passData.markerCount);
        recordDraws(ctx, passData, onTopPipeline, vertexShader, passData.handles, passData.handleCount);
    }
    ));
}

}   // namespace gp::editor
