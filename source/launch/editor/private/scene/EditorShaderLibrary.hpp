// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"                // IWYU pragma: keep
#include "deferred/DeferredRenderer.hpp"
#include "FileSystemIncludeResolver.hpp"
#include "hotreload/IShaderReloadBridge.hpp"
#include "hotreload/PollingShaderFileWatcher.hpp"
#include "hotreload/ShaderHotReloadManager.hpp"
#include "materials/MaterialShaderManager.hpp"
#include "modules/ModuleForward.hpp"
#include "RDGForward.hpp"
#include "ShaderCache.hpp"
#include "ShaderCompilerManager.hpp"
#include "ShaderDependencyGraph.hpp"
#include "threading/jobs/JobSystemForward.hpp"

namespace gp::editor
{

/// @brief Editor-side shader front end: compiles the engine's HLSL with `shaderc`, registers the bytecode in the RDG
///        host's `RuntimeShaderRegistry`, and feeds file-watcher recompiles back to the host as an
///        `rdg::IShaderReloadBridge`.
/// @details The runtime (`rdg`, `renderer`) only ever sees `ShaderAssetHandle`s; it never links the compiler. This
///          class owns the whole development-time stack (include resolver, DDC, compiler manager, file watcher,
///          hot-reload manager) and maps each tracked compile to the registry entry it feeds. On a reload the host
///          swaps the shader behind the same handle and `RuntimePSOCache` rebuilds every pipeline that uses it.
/// @note Main / render thread only. Requires the Vulkan RHI (the only `shaderc` target wired in the editor).
class EditorShaderLibrary final : public gp::rdg::IShaderReloadBridge
{
public:
    /// @brief Default constructor.
    EditorShaderLibrary() noexcept = default;

    /// @brief Virtual destructor.
    virtual ~EditorShaderLibrary() noexcept override = default;

    EditorShaderLibrary(const EditorShaderLibrary&) = delete;
    EditorShaderLibrary& operator=(const EditorShaderLibrary&) = delete;
    EditorShaderLibrary(EditorShaderLibrary&&) = delete;
    EditorShaderLibrary& operator=(EditorShaderLibrary&&) = delete;

public:
    /// @brief Builds the compiler stack, compiles every editor shader and installs itself as the host's reload bridge.
    /// @param[in,out] host Initialized RDG host whose shader registry receives the shaders.
    /// @param[in,out] moduleManager Loads the shader-format module of the active RHI.
    /// @param[in] jobSystem Optional job system for parallel compilation (`nullptr` compiles inline).
    /// @return True if every shader compiled and registered; false otherwise (errors are logged, nothing stays
    ///         registered).
    [[nodiscard]] bool initialize(
        gp::rdg::RDGHost& host, gp::modules::ModuleManager& moduleManager, gp::thread::JobSystem* jobSystem
    ) noexcept;

    /// @brief Uninstalls the bridge and unregisters every shader. Safe to call repeatedly.
    void shutdown() noexcept;

    /// @brief Compiles the next pending compiled-material shader, if any, and reports the result to `materials`.
    ///        With none pending, rebuilds the material switch programs when they miss a shader (P8.6).
    /// @details Builds `VisBufferShadeBin.hlsl` with `GP_COMPILED_MATERIAL=1` and the material's generated HLSL served
    ///          as the virtual file `/Engine/Generated/Material_<hash>.hlsli` (`GP_COMPILED_MATERIAL_HEADER`). The
    ///          compile is tracked for hot reload like every engine shader, so editing the shading-bin source rebuilds
    ///          compiled materials too.
    /// @note Call once per frame on the render thread, between frames.
    ///       shortcut: one synchronous DXC compile per call (about a second for the shading-bin shader); move to the
    ///       compiler manager's async queue once scenes carry more than a few dozen material shapes.
    /// @param[in,out] materials Material shaders of the engine's `GpuResourceManager`.
    void compilePendingMaterialShader(gp::renderer::MaterialShaderManager& materials) noexcept;

    /// @brief Checks whether `initialize()` succeeded.
    /// @return True when every handle below is valid.
    [[nodiscard]] bool isReady() const noexcept
    {
        return m_host != nullptr;
    }

    /// @brief Returns the deferred renderer's shader set.
    /// @return Registry handles of `DepthPrePass`, `GBuffer`, `LightGridBuild`, `DeferredLighting` and `Tonemap`.
    [[nodiscard]] const gp::renderer::DeferredRendererShaders& getDeferredShaders() const noexcept
    {
        return m_deferredShaders;
    }

    /// @brief Returns the gizmo vertex shader (`EditorGizmo.hlsl`, `mainVS`).
    /// @return Registry handle.
    [[nodiscard]] gp::rdg::ShaderAssetHandle getGizmoVertexShader() const noexcept
    {
        return m_gizmoVertexShader;
    }

    /// @brief Returns the gizmo pixel shader (`EditorGizmo.hlsl`, `mainPS`).
    /// @return Registry handle.
    [[nodiscard]] gp::rdg::ShaderAssetHandle getGizmoPixelShader() const noexcept
    {
        return m_gizmoPixelShader;
    }

    /// @copydoc gp::rdg::IShaderReloadBridge::tick()
    /// @note Releases the previous tick's events, then polls the file watcher and recompiles changed sources.
    virtual void tick(gp::UInt64 timestampNs) noexcept override;

    /// @copydoc gp::rdg::IShaderReloadBridge::pollReloadEvents()
    virtual void pollReloadEvents(gp::Vector<gp::rdg::ShaderReloadEvent>& outEvents) noexcept override;

    /// @copydoc gp::rdg::IShaderReloadBridge::pollErrorEvents()
    virtual void pollErrorEvents(gp::Vector<gp::rdg::ShaderReloadError>& outErrors) noexcept override;

private:
    /// @brief Link between one tracked compile and the registry entry it feeds.
    struct TrackedShader
    {
        /// @brief Hot-reload manager handle.
        gp::shaderc::ShaderHandleId compileHandle{ gp::shaderc::kInvalidShaderHandleId };

        /// @brief Registry handle.
        gp::rdg::ShaderAssetHandle asset{};
    };

    /// @brief Compiles the programs that link every `Ready` material shader behind one switch, and reports them.
    /// @param[in,out] materials Material shaders whose switch is stale.
    void compileMaterialSwitch(gp::renderer::MaterialShaderManager& materials) noexcept;

    /// @brief Compiles one entry point, registers it in the host registry and tracks it for hot reload.
    /// @param[in] fileName File name under the shader directory (e.g. `"deferred/GBuffer.hlsl"`).
    /// @param[in] entryPoint Entry point name.
    /// @param[in] frequency Pipeline stage.
    /// @param[in] shaderModel Optional shader model override (`SM_6_6` for mesh/BDA shaders; default `SM_6_0`).
    /// @param[in] defineName Optional preprocessor macro name defined as `"1"` for multi-entry compute files.
    /// @param[in] materialHeader Optional virtual path of a compiled-material header: defines `GP_COMPILED_MATERIAL`
    ///            and `GP_COMPILED_MATERIAL_HEADER`.
    /// @return Registry handle, or an invalid handle on failure (logged).
    [[nodiscard]] gp::rdg::ShaderAssetHandle compileAndRegister(
        gp::StringView fileName,
        gp::StringView entryPoint,
        gp::rhi::shader::ShaderFrequency frequency,
        gp::shaderc::ShaderModel shaderModel = gp::shaderc::ShaderModel::SM_6_0,
        gp::StringView defineName = gp::StringView{},
        gp::StringView materialHeader = gp::StringView{}
    ) noexcept;

    /// @brief Returns the registry handle fed by a tracked compile.
    /// @param[in] compileHandle Hot-reload manager handle.
    /// @return Registry handle, or an invalid handle if untracked.
    [[nodiscard]] gp::rdg::ShaderAssetHandle findAsset(gp::shaderc::ShaderHandleId compileHandle) const noexcept;

    /// @brief Host the shaders are registered in (`nullptr` until initialized).
    gp::rdg::RDGHost* m_host{ nullptr };

    /// @brief Bytecode format of the active RHI.
    gp::shaderc::ShaderTargetFormat m_targetFormat{ gp::shaderc::ShaderTargetFormat::Invalid };

    /// @brief Virtual directory holding the `.hlsl` files, with a trailing slash.
    gp::String m_virtualDirectory{};

    /// @brief Virtual-to-physical `#include` resolver mounted onto the shader root.
    gp::shaderc::FileSystemIncludeResolver m_includeResolver{};

    /// @brief Two-tier L1 RAM + L2 disk cache of compiled shaders.
    gp::shaderc::ShaderCache m_shaderCache{};

    /// @brief `#include` dependency graph for transitive invalidation.
    gp::shaderc::ShaderDependencyGraph m_dependencyGraph{};

    /// @brief Compilation orchestrator.
    gp::shaderc::ShaderCompilerManager m_compilerManager{};

    /// @brief Polling watcher of the shader root.
    gp::shaderc::PollingShaderFileWatcher m_fileWatcher{};

    /// @brief Debounced, generation-tracked recompiler.
    gp::shaderc::ShaderHotReloadManager m_hotReload{};

    /// @brief Every compiled entry point.
    gp::Vector<TrackedShader> m_trackedShaders{};

    /// @brief Recompiles of the current tick; owns the bytecode `pollReloadEvents()` hands out.
    gp::Vector<gp::shaderc::ShaderHotReloadEvent> m_reloadEvents{};

    /// @brief Failed recompiles of the current tick.
    gp::Vector<gp::shaderc::ShaderHotReloadErrorEvent> m_errorEvents{};

    /// @brief Formatted diagnostics of `m_errorEvents`; owns the text `pollErrorEvents()` hands out.
    gp::Vector<gp::String> m_errorMessages{};

    /// @brief Deferred renderer shader set.
    gp::renderer::DeferredRendererShaders m_deferredShaders{};

    /// @brief `EditorGizmo.hlsl` vertex shader.
    gp::rdg::ShaderAssetHandle m_gizmoVertexShader{};

    /// @brief `EditorGizmo.hlsl` pixel shader.
    gp::rdg::ShaderAssetHandle m_gizmoPixelShader{};
};

}   // namespace gp::editor
