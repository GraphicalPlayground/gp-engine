// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/ResourceTypes.hpp"              // IWYU pragma: keep
#include "CoreMinimal.hpp"                     // IWYU pragma: keep
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "pipeline/BlendState.hpp"             // IWYU pragma: keep
#include "pipeline/DepthStencilState.hpp"      // IWYU pragma: keep
#include "pipeline/RasterizerState.hpp"        // IWYU pragma: keep
#include "pipeline/VertexDeclaration.hpp"      // IWYU pragma: keep
#include "RDGForward.hpp"
#include "RDGHandle.hpp"
#include "resources/Buffer.hpp"    // IWYU pragma: keep
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "RHIPixelFormat.hpp"
#include "scene/GpuLight.hpp"

namespace gp::editor
{

/// @brief Editor-only forward rendering: the Viewport panel's color target and the gizmo pass drawn over the
///        deferred renderer's tonemapped output.
/// @details The scene itself is the deferred renderer's job. What stays forward is what has no place in a G-buffer:
///          unlit, display-referred overlays (one small cube marking each point light). The pass loads the final color
///          and the scene depth from `renderer::SceneTextures`, so overlays are occluded by scene geometry.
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

    /// @brief Declares the `EditorGizmos` raster pass: one unlit cube per point light (the first `kMaxSceneLights`).
    /// @param[in,out] builder Graph of the current frame.
    /// @param[in] colorTarget Tonemapped scene color (loaded, drawn over).
    /// @param[in] sceneDepth Scene depth of the same size (loaded, tested, not written).
    /// @param[in] viewProjection Column-major unjittered view-projection of the frame (copied now).
    /// @param[in] lights Scene lights (copied now); non-point lights get no marker.
    void addGizmoPass(
        gp::rdg::RDGBuilder& builder,
        gp::rdg::RDGTextureHandle colorTarget,
        gp::rdg::RDGTextureHandle sceneDepth,
        const gp::Float32 (&viewProjection)[16],
        gp::ConstVectorView<gp::renderer::GpuLight> lights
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
    /// @brief Returns the gizmo pipeline for a color target format, re-registering it when the format changed.
    /// @param[in] format Color target format.
    /// @param[in] flags Color target creation flags.
    /// @return Pipeline handle (invalid on failure).
    [[nodiscard]] gp::rdg::PipelineHandle
        getPipeline(gp::rhi::PixelFormat format, gp::rhi::resource::TextureCreateFlags flags) noexcept;

    /// @brief Host the pipeline is registered in (`nullptr` until initialized).
    gp::rdg::RDGHost* m_host{ nullptr };

    /// @brief Gizmo vertex shader.
    gp::rdg::ShaderAssetHandle m_vertexShader{};

    /// @brief Gizmo pixel shader.
    gp::rdg::ShaderAssetHandle m_pixelShader{};

    /// @brief Gizmo pipeline for `m_pipelineFormat`.
    gp::rdg::PipelineHandle m_pipeline{};

    /// @brief Color format `m_pipeline` was built for.
    gp::rhi::PixelFormat m_pipelineFormat{ gp::rhi::PixelFormat::Unknown };

    /// @brief Color flags `m_pipeline` was built for.
    gp::rhi::resource::TextureCreateFlags m_pipelineFlags{ gp::rhi::resource::TextureCreateFlags::None };

    /// @brief 8 unit-cube corner positions.
    gp::rhi::resource::BufferRef m_vertexBuffer{};

    /// @brief 36 triangle-list indices of the unit cube.
    gp::rhi::resource::BufferRef m_indexBuffer{};

    /// @brief Position-only input layout.
    gp::rhi::pipeline::VertexDeclarationRef m_vertexDeclaration{};

    /// @brief Opaque blend state.
    gp::rhi::pipeline::BlendStateRef m_blendState{};

    /// @brief Solid, unculled rasterizer state.
    gp::rhi::pipeline::RasterizerStateRef m_rasterizerState{};

    /// @brief Depth-tested (`LessEqual`), non-writing state.
    gp::rhi::pipeline::DepthStencilStateRef m_depthState{};

    /// @brief Offscreen scene color target (`R8G8B8A8_UNorm`) shown by the editor Viewport panel.
    gp::rhi::resource::TextureRef m_sceneColorTexture{};
};

}   // namespace gp::editor
