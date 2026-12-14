// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "core/ResourceTypes.hpp"              // IWYU pragma: keep
#include "CoreMinimal.hpp"                     // IWYU pragma: keep
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "pipeline/BlendState.hpp"             // IWYU pragma: keep
#include "pipeline/DepthStencilState.hpp"      // IWYU pragma: keep
#include "pipeline/RasterizerState.hpp"        // IWYU pragma: keep
#include "pipeline/VertexDeclaration.hpp"      // IWYU pragma: keep
#include "RDGForward.hpp"
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/Texture.hpp"               // IWYU pragma: keep
#include "RHIPixelFormat.hpp"
#include "scene/GpuLight.hpp"

namespace gp::editor
{

/// @brief Unit meshes baked into the gizmo vertex buffer, placed and sized by `GizmoDraw::worldFromModel`.
enum class GizmoMesh : gp::UInt8
{
    Cube = 0,   ///< Unit cube centered on the origin (light markers, handle shafts, scale tips).
    Cone,       ///< Unit-radius base at `z = 0`, apex at `z = 1` (translation arrow heads).
    Torus,      ///< Unit major radius in the XY plane, thin tube (rotation rings).
    Count
};

/// @brief One unlit, flat-colored gizmo mesh instance drawn on top of the scene (never depth-tested).
struct GizmoDraw
{
    /// @brief Column-major world-from-model matrix (columns 0..2 may be scaled, column 3 is the position).
    gp::Float32 worldFromModel[16]{};

    /// @brief Display-referred RGBA color.
    gp::Float32 color[4]{};

    /// @brief Unit mesh to draw.
    GizmoMesh mesh{ GizmoMesh::Cube };
};

/// @brief Editor-only forward rendering: the Viewport panel's color target and the gizmo pass drawn over the
///        deferred renderer's tonemapped output.
/// @details The scene itself is the deferred renderer's job. What stays forward is what has no place in a G-buffer:
///          unlit, display-referred overlays: one small cube marking each point light (occluded by the scene depth from
///          `renderer::SceneTextures`) and the transform gizmo handles (drawn on top, as every DCC tool does, so a
///          handle buried in a mesh stays grabbable).
/// @note Main / render thread only, except the pass body, which RDG may record on a worker command list.
class EditorOverlayRenderer
{
public:
    /// @brief Creates the gizmo geometry and fixed-function states.
    /// @param[in,out] host Host whose PSO cache and shader registry the gizmo pipeline lives in.
    /// @param[in] vertexShader `EditorGizmo.hlsl` vertex shader handle.
    /// @param[in] pixelShader `EditorGizmo.hlsl` pixel shader handle.
    /// @return True on success.
    [[nodiscard]] bool initialize(
        gp::rdg::RDGHost& host, gp::rdg::ShaderAssetHandle vertexShader, gp::rdg::ShaderAssetHandle pixelShader
    ) noexcept;

    /// @brief Unregisters the pipeline and releases every RHI object. Safe to call repeatedly.
    void shutdown() noexcept;

    /// @brief Creates, resizes or drops the offscreen scene color target; call before the UI samples it.
    /// @details The previous target may still be referenced by GPU work in flight: dropping the last reference hands
    ///          it to the deferred deletion queue.
    /// @param[in] width Target width in pixels (`0` drops it, so the scene renders straight into the swapchain).
    /// @param[in] height Target height in pixels (`0` drops it, so the scene renders straight into the swapchain).
    void updateSceneTarget(gp::UInt32 width, gp::UInt32 height) noexcept;

    /// @brief Maximum number of transform-gizmo handle draws `addGizmoPass()` accepts per frame.
    static constexpr gp::UInt32 kMaxHandleDraws = 16u;

    /// @brief Maximum number of point-light marker cubes `addGizmoPass()` draws per frame.
    static constexpr gp::UInt32 kMaxLightMarkers = 32u;

    /// @brief Declares the `EditorGizmos` raster pass: one unlit cube per point light (the first `kMaxLightMarkers`),
    ///        then the transform-gizmo handles over everything.
    /// @param[in,out] builder Graph of the current frame.
    /// @param[in] colorTarget Tonemapped scene color (loaded, drawn over).
    /// @param[in] sceneDepth Scene depth of the same size (loaded, tested, not written).
    /// @param[in] viewProjection Column-major unjittered view-projection of the frame (copied now).
    /// @param[in] lights Scene lights (copied now); non-point lights get no marker.
    /// @param[in] handles Transform-gizmo handle draws (copied now; the first `kMaxHandleDraws`).
    void addGizmoPass(
        gp::rdg::RDGBuilder& builder,
        gp::rdg::RDGTextureHandle colorTarget,
        gp::rdg::RDGTextureHandle sceneDepth,
        const gp::Float32 (&viewProjection)[16],
        gp::ConstVectorView<gp::renderer::GpuLight> lights,
        gp::ConstVectorView<GizmoDraw> handles
    ) noexcept;

    /// @brief Returns the offscreen scene color target, in the `SRVGraphics` state between frames.
    /// @return Texture to sample (e.g. `ImGui::Image()`), or `nullptr` when the scene renders into the swapchain.
    [[nodiscard]] gp::rhi::resource::Texture* getSceneTexture() const noexcept
    {
        return m_sceneColorTexture.get();
    }

    /// @brief Checks whether `initialize()` succeeded.
    /// @return True once the gizmo resources exist.
    [[nodiscard]] bool isReady() const noexcept
    {
        return m_host != nullptr;
    }

private:
    /// @brief Registers both gizmo pipelines (depth-tested, on-top) for a color target format, when it changed.
    /// @param[in] format Color target format.
    /// @param[in] flags Color target creation flags.
    /// @return True when both pipelines are valid.
    [[nodiscard]] bool
        updatePipelines(gp::rhi::PixelFormat format, gp::rhi::resource::TextureCreateFlags flags) noexcept;

    /// @brief Registers one gizmo pipeline for the current `m_pipelineFormat` / `m_pipelineFlags`.
    /// @param[in] depthState Depth-stencil state baked into the pipeline.
    /// @return Pipeline handle (invalid on failure).
    [[nodiscard]] gp::rdg::PipelineHandle registerPipeline(gp::rhi::pipeline::DepthStencilState* depthState) noexcept;

    /// @brief Host the pipeline is registered in (`nullptr` until initialized).
    gp::rdg::RDGHost* m_host{ nullptr };

    /// @brief Gizmo vertex shader.
    gp::rdg::ShaderAssetHandle m_vertexShader{};

    /// @brief Gizmo pixel shader.
    gp::rdg::ShaderAssetHandle m_pixelShader{};

    /// @brief Depth-tested gizmo pipeline (light markers) for `m_pipelineFormat`.
    gp::rdg::PipelineHandle m_pipeline{};

    /// @brief Always-on-top gizmo pipeline (transform handles) for `m_pipelineFormat`.
    gp::rdg::PipelineHandle m_onTopPipeline{};

    /// @brief Color format `m_pipeline` was built for.
    gp::rhi::PixelFormat m_pipelineFormat{ gp::rhi::PixelFormat::Unknown };

    /// @brief Color flags `m_pipeline` was built for.
    gp::rhi::resource::TextureCreateFlags m_pipelineFlags{ gp::rhi::resource::TextureCreateFlags::None };

    /// @brief Positions of every `GizmoMesh`, back to back.
    gp::rhi::resource::BufferRef m_vertexBuffer{};

    /// @brief Triangle-list indices of every `GizmoMesh`, back to back (absolute into `m_vertexBuffer`).
    gp::rhi::resource::BufferRef m_indexBuffer{};

    /// @brief Position-only input layout.
    gp::rhi::pipeline::VertexDeclarationRef m_vertexDeclaration{};

    /// @brief Opaque blend state.
    gp::rhi::pipeline::BlendStateRef m_blendState{};

    /// @brief Solid, unculled rasterizer state.
    gp::rhi::pipeline::RasterizerStateRef m_rasterizerState{};

    /// @brief Depth-tested (`LessEqual`), non-writing state.
    gp::rhi::pipeline::DepthStencilStateRef m_depthState{};

    /// @brief Untested, non-writing state (handles drawn over the scene).
    gp::rhi::pipeline::DepthStencilStateRef m_onTopDepthState{};

    /// @brief Offscreen scene color target (`R8G8B8A8_UNorm`) shown by the editor Viewport panel.
    gp::rhi::resource::TextureRef m_sceneColorTexture{};
};

}   // namespace gp::editor
