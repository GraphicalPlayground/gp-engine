// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/ResourceTypes.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"          // IWYU pragma: keep
#include "device/DeviceForward.hpp"
#include "FileSystemIncludeResolver.hpp"
#include "HALForward.hpp"
#include "hotreload/PollingShaderFileWatcher.hpp"
#include "hotreload/ShaderHotReloadManager.hpp"
#include "ImGuiForward.hpp"
#include "memory/pointers/RefCountedPtr.hpp"    // IWYU pragma: keep
#include "modules/ModuleForward.hpp"
#include "pipeline/BlendState.hpp"              // IWYU pragma: keep
#include "pipeline/DepthStencilState.hpp"       // IWYU pragma: keep
#include "pipeline/GraphicsPipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/RasterizerState.hpp"         // IWYU pragma: keep
#include "pipeline/VertexDeclaration.hpp"       // IWYU pragma: keep
#include "presentation/Viewport.hpp"            // IWYU pragma: keep
#include "resources/Buffer.hpp"                 // IWYU pragma: keep
#include "resources/Texture.hpp"                // IWYU pragma: keep
#include "RHIPixelFormat.hpp"
#include "ShaderCache.hpp"
#include "ShaderCompilerManager.hpp"
#include "ShaderDependencyGraph.hpp"
#include "shaders/PixelShader.hpp"    // IWYU pragma: keep
#include "shaders/VertexShader.hpp"   // IWYU pragma: keep
#include "threading/jobs/JobSystemForward.hpp"
#include "window/NativeWindow.hpp"

namespace gp::editor
{

struct SandboxScene;

/// @brief [TEMP] Vulkan orbit-cube renderer: swapchain, depth buffer, `gp::shaderc` compilation with hot-reload, and
///        the single render pass the Dear ImGui overlay composites into.
/// @details Stands in for the real scene renderer until the render graph lands. Compiles `Cube.hlsl` (`mainVS` /
///          `mainPS`) through `shaderc/dxc` + `shaderc/vulkan`, builds the vertex declaration from SPIR-V reflection,
///          and swaps shaders + PSOs atomically when `source/shaders` changes on disk.
/// @note Main / render thread only.
class CubeRenderer
{
public:
    /// @brief Creates the swapchain, geometry, pipeline states and compiled shaders.
    /// @param[in] window Window presenting the swapchain.
    /// @param[in,out] moduleManager Loads the shader-format module matching the active RHI.
    /// @param[in] jobSystem Optional job system for parallel compilation (`nullptr` compiles inline).
    /// @return True if initialization succeeded or was intentionally skipped (no Vulkan RHI, NullRHI, no window);
    ///         false if resource creation or shader compilation failed.
    [[nodiscard]] bool initialize(
        gp::hal::IWindow* window, gp::modules::ModuleManager& moduleManager, gp::thread::JobSystem* jobSystem
    ) noexcept;

    /// @brief Waits for GPU idle, releases every RHI handle and flushes deletion queues. Safe to call repeatedly.
    void shutdown() noexcept;

    /// @brief Polls the hot-reload manager and swaps updated shaders + PSOs.
    void updateHotReload() noexcept;

    /// @brief Records and presents one frame.
    /// @details With a scene target requested (`requestSceneTargetSize()`), the frame runs two passes: the cube scene
    ///          into the offscreen color target, left in an SRV state, then a swapchain pass holding only @p overlay,
    ///          which samples that target through the editor's Viewport panel. Without one, the scene and the overlay
    ///          share a single swapchain pass, as a game view would.
    /// @param[in] scene Camera, animation clock and rasterization mode.
    /// @param[in] window Window owning the swapchain (resize and VSync source).
    /// @param[in,out] overlay Dear ImGui layer whose pending draw data is composited last.
    void render(const SandboxScene& scene, gp::hal::IWindow& window, gp::imgui::ImGuiLayer& overlay) noexcept;

    /// @brief Sets the size of the offscreen scene target, applied on the next `render()`.
    /// @param[in] width Target width in pixels (`0` renders the scene straight into the swapchain).
    /// @param[in] height Target height in pixels (`0` renders the scene straight into the swapchain).
    void requestSceneTargetSize(const gp::UInt32 width, const gp::UInt32 height) noexcept
    {
        m_requestedSceneWidth = width;
        m_requestedSceneHeight = height;
    }

    /// @brief Returns the offscreen scene color target, in an SRV state between frames.
    /// @return Texture to sample (e.g. `ImGui::Image()`), or `nullptr` before the first offscreen frame.
    [[nodiscard]] gp::rhi::resource::Texture* getSceneTexture() const noexcept
    {
        return m_sceneColorTexture.get();
    }

    /// @brief Checks whether every RHI resource was created and validated.
    /// @return True once `initialize()` created the renderer.
    [[nodiscard]] bool isReady() const noexcept
    {
        return m_isReady;
    }

    /// @brief Returns the last applied swapchain width in pixels.
    /// @return Width, or `0` when not ready.
    [[nodiscard]] gp::UInt32 getViewportWidth() const noexcept
    {
        return m_viewportWidth;
    }

    /// @brief Returns the last applied swapchain height in pixels.
    /// @return Height, or `0` when not ready.
    [[nodiscard]] gp::UInt32 getViewportHeight() const noexcept
    {
        return m_viewportHeight;
    }

private:
    /// @brief Sets up the include resolver, DDC, compiler manager, file watcher and hot-reload manager, then compiles
    ///        and uploads both cube shader stages and the reflected vertex declaration.
    /// @param[in] activeRHI Active Vulkan DynamicRHI.
    /// @param[in,out] moduleManager Loads the shader-format module.
    /// @param[in] jobSystem Optional compilation job system.
    /// @return True on success.
    [[nodiscard]] bool initializeShaders(
        gp::rhi::DynamicRHI& activeRHI, gp::modules::ModuleManager& moduleManager, gp::thread::JobSystem* jobSystem
    ) noexcept;

    /// @brief Creates or recreates the depth buffer matching `width x height`; no-op when it already matches.
    /// @param[in] width Target width in pixels.
    /// @param[in] height Target height in pixels.
    /// @return True if `m_depthTexture` is valid after the call.
    [[nodiscard]] bool createOrResizeDepthTexture(const gp::UInt32 width, const gp::UInt32 height) noexcept;

    /// @brief Creates or recreates the offscreen scene color target matching `width x height`.
    /// @param[in] width Target width in pixels.
    /// @param[in] height Target height in pixels.
    /// @return True if `m_sceneColorTexture` is valid after the call.
    [[nodiscard]] bool createOrResizeSceneColorTexture(const gp::UInt32 width, const gp::UInt32 height) noexcept;

    /// @brief Records the floor, spinning cube and light-gizmo draws into the open render pass.
    /// @param[in] scene Scene state.
    /// @param[in] activeRHI Active DynamicRHI (PSO creation).
    /// @param[in] renderTarget Color target of the open pass (sets the PSO format and the aspect ratio).
    void drawScene(
        const SandboxScene& scene, gp::rhi::DynamicRHI& activeRHI, gp::rhi::resource::Texture& renderTarget
    ) noexcept;

    /// @brief Cached native OS window handle passed to `DynamicRHI::createViewport()`.
    gp::hal::NativeWindowHandle m_nativeWindowHandle{};

    /// @brief Swapchain presentation viewport bound to the window.
    gp::rhi::presentation::ViewportRef m_viewport{};

    /// @brief Vertex input declaration reflected from `mainVS`.
    gp::rhi::pipeline::VertexDeclarationRef m_vertexDeclaration{};

    /// @brief Vertex buffer holding the 24 cube vertices.
    gp::rhi::resource::BufferRef m_vertexBuffer{};

    /// @brief Index buffer holding the 36 cube triangle-list indices.
    gp::rhi::resource::BufferRef m_indexBuffer{};

    /// @brief Depth buffer texture (`D32_Float`) sized to whichever target the scene is drawn into.
    gp::rhi::resource::TextureRef m_depthTexture{};

    /// @brief Offscreen scene color target (`R8G8B8A8_UNorm`) shown by the editor Viewport panel.
    gp::rhi::resource::TextureRef m_sceneColorTexture{};

    /// @brief Compiled vertex stage of `Cube.hlsl`.
    gp::rhi::shader::VertexShaderRef m_vertexShader{};

    /// @brief Compiled pixel stage of `Cube.hlsl`.
    gp::rhi::shader::PixelShaderRef m_pixelShader{};

    /// @brief Virtual-to-physical `#include` resolver mounted onto `source/shaders`.
    gp::shaderc::FileSystemIncludeResolver m_shaderIncludeResolver{};

    /// @brief Two-tier L1 RAM + L2 disk Derived Data Cache for compiled shader artifacts.
    gp::shaderc::ShaderCache m_shaderCache{};

    /// @brief Bidirectional `#include` dependency graph for transitive hot-reload invalidation.
    gp::shaderc::ShaderDependencyGraph m_shaderDependencyGraph{};

    /// @brief Central shader compilation orchestrator.
    gp::shaderc::ShaderCompilerManager m_shaderCompilerManager{};

    /// @brief Polling file watcher monitoring `source/shaders` for live edits.
    gp::shaderc::PollingShaderFileWatcher m_shaderFileWatcher{};

    /// @brief Debounced, generation-tracked shader hot-reload coordinator.
    gp::shaderc::ShaderHotReloadManager m_shaderHotReload{};

    /// @brief Tracked hot-reload handle for `Cube.hlsl:mainVS`.
    gp::shaderc::ShaderHandleId m_vertexShaderHandle{ gp::shaderc::kInvalidShaderHandleId };

    /// @brief Tracked hot-reload handle for `Cube.hlsl:mainPS`.
    gp::shaderc::ShaderHandleId m_pixelShaderHandle{ gp::shaderc::kInvalidShaderHandleId };

    /// @brief Opaque color blend state.
    gp::rhi::pipeline::BlendStateRef m_blendState{};

    /// @brief Solid, unculled rasterizer state.
    gp::rhi::pipeline::RasterizerStateRef m_rasterizerStateSolid{};

    /// @brief Wireframe, unculled rasterizer state.
    gp::rhi::pipeline::RasterizerStateRef m_rasterizerStateWireframe{};

    /// @brief Depth-testing (`LessEqual`) depth-stencil state.
    gp::rhi::pipeline::DepthStencilStateRef m_depthStencilState{};

    /// @brief Cached solid PSO matching `m_cachedBackBufferFormat`.
    gp::rhi::pipeline::GraphicsPipelineStateRef m_pipelineStateSolid{};

    /// @brief Cached wireframe PSO matching `m_cachedBackBufferFormat`.
    gp::rhi::pipeline::GraphicsPipelineStateRef m_pipelineStateWireframe{};

    /// @brief Backbuffer pixel format compiled into the cached PSOs.
    gp::rhi::PixelFormat m_cachedBackBufferFormat{ gp::rhi::PixelFormat::Unknown };

    /// @brief Last applied swapchain width in pixels.
    gp::UInt32 m_viewportWidth{ 0u };

    /// @brief Last applied swapchain height in pixels.
    gp::UInt32 m_viewportHeight{ 0u };

    /// @brief Current depth buffer width in pixels.
    gp::UInt32 m_depthWidth{ 0u };

    /// @brief Current depth buffer height in pixels.
    gp::UInt32 m_depthHeight{ 0u };

    /// @brief Offscreen scene width asked for by `requestSceneTargetSize()` (`0` = draw into the swapchain).
    gp::UInt32 m_requestedSceneWidth{ 0u };

    /// @brief Offscreen scene height asked for by `requestSceneTargetSize()` (`0` = draw into the swapchain).
    gp::UInt32 m_requestedSceneHeight{ 0u };

    /// @brief Last applied swapchain fullscreen state.
    bool m_isViewportFullscreen{ false };

    /// @brief True once all RHI resources have been created and validated.
    bool m_isReady{ false };
};

}   // namespace gp::editor
