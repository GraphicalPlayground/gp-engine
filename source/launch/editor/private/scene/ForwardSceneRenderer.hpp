// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/ResourceTypes.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"          // IWYU pragma: keep
#include "device/DeviceForward.hpp"
#include "FileSystemIncludeResolver.hpp"
#include "hotreload/PollingShaderFileWatcher.hpp"
#include "hotreload/ShaderHotReloadManager.hpp"
#include "memory/pointers/RefCountedPtr.hpp"    // IWYU pragma: keep
#include "modules/ModuleForward.hpp"
#include "pipeline/BlendState.hpp"              // IWYU pragma: keep
#include "pipeline/DepthStencilState.hpp"       // IWYU pragma: keep
#include "pipeline/GraphicsPipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/RasterizerState.hpp"         // IWYU pragma: keep
#include "pipeline/SamplerState.hpp"            // IWYU pragma: keep
#include "pipeline/VertexDeclaration.hpp"       // IWYU pragma: keep
#include "RDGForward.hpp"
#include "RDGHandle.hpp"
#include "resources/Buffer.hpp"    // IWYU pragma: keep
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "RHIPixelFormat.hpp"
#include "SandboxScene.hpp"
#include "ShaderCache.hpp"
#include "ShaderCompilerManager.hpp"
#include "ShaderDependencyGraph.hpp"
#include "shaders/PixelShader.hpp"    // IWYU pragma: keep
#include "shaders/VertexShader.hpp"   // IWYU pragma: keep
#include "threading/jobs/JobSystemForward.hpp"

namespace gp::editor
{

struct RenderScene;

/// @brief Editor forward scene pass: the glTF meshes (or the cube demo) drawn as one RDG raster pass on top of the
///        deferred renderer's output, plus the offscreen color target the Viewport panel samples.
/// @details Compiles `Cube.hlsl` and `Mesh.hlsl` (`mainVS` / `mainPS`) through `shaderc/dxc` + `shaderc/vulkan`, builds
///          each vertex declaration from SPIR-V reflection, and swaps shaders + PSOs when `source/shaders` changes on
///          disk. The swapchain, frame and barriers belong to `RDGHost`; this class only declares one pass per frame.
/// @note Main / render thread only, except the pass body, which RDG may record on a worker command list.
class ForwardSceneRenderer
{
public:
    /// @brief Creates the geometry, fixed-function states and compiled shaders.
    /// @param[in,out] moduleManager Loads the shader-format module matching the active RHI.
    /// @param[in] jobSystem Optional job system for parallel compilation (`nullptr` compiles inline).
    /// @return True if initialization succeeded or was intentionally skipped (no Vulkan RHI or NullRHI); false if
    ///         resource creation or shader compilation failed.
    [[nodiscard]] bool initialize(gp::modules::ModuleManager& moduleManager, gp::thread::JobSystem* jobSystem) noexcept;

    /// @brief Waits for GPU idle, releases every RHI handle and flushes deletion queues. Safe to call repeatedly.
    void shutdown() noexcept;

    /// @brief Polls the hot-reload manager and swaps updated shaders + PSOs; call between frames.
    void updateHotReload() noexcept;

    /// @brief Creates, resizes or drops the offscreen scene color target; call before the UI samples it.
    /// @details The previous target may still be referenced by GPU work in flight: dropping the last reference hands
    ///          it to the deferred deletion queue.
    /// @param[in] width Target width in pixels (`0` drops it, so the scene renders straight into the swapchain).
    /// @param[in] height Target height in pixels (`0` drops it, so the scene renders straight into the swapchain).
    void updateSceneTarget(const gp::UInt32 width, const gp::UInt32 height) noexcept;

    /// @brief Declares the `ForwardScene` raster pass drawing the scene over @p colorTarget.
    /// @details Loads @p colorTarget and @p sceneDepth (written earlier in the graph) and depth-tests against them, so
    ///          the forward draws composite over the deferred output. Camera, clock and mode are snapshotted now.
    /// @param[in,out] builder Graph of the current frame.
    /// @param[in] colorTarget Color texture the scene is drawn into.
    /// @param[in] sceneDepth `D32_Float` depth texture matching @p colorTarget's size.
    /// @param[in] scene Camera, animation clock and rasterization mode.
    /// @param[in] renderScene Loaded glTF scene drawn instead of the cube demo when not empty; must outlive the frame.
    void addForwardPass(
        gp::rdg::RDGBuilder& builder,
        const gp::rdg::RDGTextureHandle colorTarget,
        const gp::rdg::RDGTextureHandle sceneDepth,
        const SandboxScene& scene,
        const RenderScene& renderScene
    ) noexcept;

    /// @brief Returns the offscreen scene color target, in the `SRVGraphics` state between frames.
    /// @return Texture to sample (e.g. `ImGui::Image()`), or `nullptr` when the scene renders into the swapchain.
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

private:
    /// @brief One hot-reloadable vertex + pixel shader pair with its reflected input layout and cached PSOs.
    struct ShaderProgram
    {
        /// @brief Human-readable source label (e.g. `"Cube.hlsl"`) used in logs and hot-reload keys.
        gp::StringView label{};

        /// @brief CPU vertex stride the reflected input layout must match (rejects mismatched hot-reloads).
        gp::UInt16 expectedVertexStride{ 0u };

        /// @brief Vertex input declaration reflected from `mainVS`.
        gp::rhi::pipeline::VertexDeclarationRef vertexDeclaration{};

        /// @brief Compiled `mainVS`.
        gp::rhi::shader::VertexShaderRef vertexShader{};

        /// @brief Compiled `mainPS`.
        gp::rhi::shader::PixelShaderRef pixelShader{};

        /// @brief Tracked hot-reload handle for `mainVS`.
        gp::shaderc::ShaderHandleId vertexShaderHandle{ gp::shaderc::kInvalidShaderHandleId };

        /// @brief Tracked hot-reload handle for `mainPS`.
        gp::shaderc::ShaderHandleId pixelShaderHandle{ gp::shaderc::kInvalidShaderHandleId };

        /// @brief Cached solid PSO matching `m_cachedTargetFormat`.
        gp::rhi::pipeline::GraphicsPipelineStateRef pipelineStateSolid{};

        /// @brief Cached wireframe PSO matching `m_cachedTargetFormat`.
        gp::rhi::pipeline::GraphicsPipelineStateRef pipelineStateWireframe{};

        /// @brief Checks whether both stages and the input layout exist.
        /// @return True when the program can build PSOs.
        [[nodiscard]] bool isValid() const noexcept
        {
            return vertexDeclaration.isValid() && vertexShader.isValid() && pixelShader.isValid();
        }
    };

    /// @brief Per-frame snapshot carried by the `ForwardScene` pass.
    struct ForwardPassData
    {
        /// @brief Color target of the pass.
        gp::rdg::RDGTextureHandle colorTarget{};

        /// @brief Scene state copied at declaration time.
        SandboxScene scene{};

        /// @brief Loaded glTF scene (immutable while a frame is in flight).
        const RenderScene* renderScene{ nullptr };
    };

    /// @brief Compiles `mainVS` / `mainPS` of one shader file, registers both for hot-reload and builds the reflected
    ///        vertex declaration.
    /// @param[in] activeRHI Active Vulkan DynamicRHI.
    /// @param[in] virtualPath Virtual path of the `.hlsl` file under `/Engine/Shaders`.
    /// @param[in] targetFormat Shader bytecode format of the active RHI.
    /// @param[in,out] program Program to fill; `label` and `expectedVertexStride` must be set.
    /// @return True on success.
    [[nodiscard]] bool compileProgram(
        gp::rhi::DynamicRHI& activeRHI,
        const gp::StringView virtualPath,
        const gp::shaderc::ShaderTargetFormat targetFormat,
        ShaderProgram& program
    ) noexcept;

    /// @brief Unregisters a program's hot-reload handles and releases its RHI objects.
    /// @param[in,out] program Program to release.
    void releaseProgram(ShaderProgram& program) noexcept;

    /// @brief (Re)creates a program's solid and wireframe PSOs against @p cmdList's open render pass.
    /// @param[in,out] cmdList Command list with the `ForwardScene` render pass open.
    /// @param[in] activeRHI Active DynamicRHI.
    /// @param[in,out] program Program whose PSOs are rebuilt.
    void createPipelineStates(
        gp::rhi::command::CommandList& cmdList, gp::rhi::DynamicRHI& activeRHI, ShaderProgram& program
    ) noexcept;

    /// @brief Sets up the include resolver, DDC, compiler manager, file watcher and hot-reload manager, then compiles
    ///        the cube and glTF mesh programs.
    /// @param[in] activeRHI Active Vulkan DynamicRHI.
    /// @param[in,out] moduleManager Loads the shader-format module.
    /// @param[in] jobSystem Optional compilation job system.
    /// @return True on success.
    [[nodiscard]] bool initializeShaders(
        gp::rhi::DynamicRHI& activeRHI, gp::modules::ModuleManager& moduleManager, gp::thread::JobSystem* jobSystem
    ) noexcept;

    /// @brief Records the scene draws into the open render pass: every glTF instance when the render scene is not
    ///        empty, otherwise the floor, spinning cube and light gizmo.
    /// @param[in,out] cmdList Command list with the `ForwardScene` render pass open.
    /// @param[in] data Pass snapshot.
    /// @param[in] renderTarget Color target of the open pass (sets the PSO format and the aspect ratio).
    void drawScene(
        gp::rhi::command::CommandList& cmdList,
        const ForwardPassData& data,
        const gp::rhi::resource::Texture& renderTarget
    ) noexcept;

    /// @brief Records one indexed draw per `RenderScene` instance with the mesh program bound.
    /// @param[in,out] cmdList Command list with the `ForwardScene` render pass open.
    /// @param[in] renderScene Loaded glTF scene (not empty).
    /// @param[in] viewProj Camera view-projection matrix.
    /// @param[in] eye World-space camera position.
    /// @param[in] isWireframe Selects the wireframe PSO.
    void drawRenderScene(
        gp::rhi::command::CommandList& cmdList,
        const RenderScene& renderScene,
        const OrbitMat4& viewProj,
        const gp::Float32 (&eye)[3],
        const bool isWireframe
    ) noexcept;

    /// @brief Vertex buffer holding the 24 cube vertices.
    gp::rhi::resource::BufferRef m_vertexBuffer{};

    /// @brief Index buffer holding the 36 cube triangle-list indices.
    gp::rhi::resource::BufferRef m_indexBuffer{};

    /// @brief Offscreen scene color target (`R8G8B8A8_UNorm`) shown by the editor Viewport panel.
    gp::rhi::resource::TextureRef m_sceneColorTexture{};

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

    /// @brief Opaque color blend state.
    gp::rhi::pipeline::BlendStateRef m_blendState{};

    /// @brief Solid, unculled rasterizer state.
    gp::rhi::pipeline::RasterizerStateRef m_rasterizerStateSolid{};

    /// @brief Wireframe, unculled rasterizer state.
    gp::rhi::pipeline::RasterizerStateRef m_rasterizerStateWireframe{};

    /// @brief Depth-testing (`LessEqual`) depth-stencil state.
    gp::rhi::pipeline::DepthStencilStateRef m_depthStencilState{};

    /// @brief `Cube.hlsl` program (`CubeVertex` layout).
    ShaderProgram m_cubeProgram{};

    /// @brief `Mesh.hlsl` program (`MeshVertex` layout) drawing the loaded glTF scene.
    ShaderProgram m_meshProgram{};

    /// @brief Bilinear wrap sampler for glTF base color textures.
    gp::rhi::pipeline::SamplerStateRef m_samplerState{};

    /// @brief Color target pixel format compiled into the cached PSOs.
    gp::rhi::PixelFormat m_cachedTargetFormat{ gp::rhi::PixelFormat::Unknown };

    /// @brief True once all RHI resources have been created and validated.
    bool m_isReady{ false };
};

}   // namespace gp::editor
