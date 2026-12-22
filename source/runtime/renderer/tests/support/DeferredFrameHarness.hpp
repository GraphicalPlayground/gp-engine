// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                // IWYU pragma: keep
#include "deferred/DeferredRenderer.hpp"
#include "execution/RDGHost.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "resources/GpuResourceManager.hpp"
#include "resources/Texture.hpp"               // IWYU pragma: keep
#include "scene/RenderScene.hpp"
#include "scene/RenderView.hpp"

namespace gp::modules
{
class ModuleManager;
}   // namespace gp::modules

namespace gp::renderer::tests
{

/// @brief Runs the production `DeferredRenderer` end to end: every manifest shader compiled from `source/shaders`,
///        a small fixed scene, and the final color read back to the CPU.
/// @details This is the editor path without a window: the shaders go through `DeferredRendererShaderManifest` and
///          `ShaderReflectionBridge` exactly as `EditorShaderLibrary` registers them, so each pass binds by the names
///          the compiled shader reflects. The scene renders into an offscreen `R8G8B8A8_UNorm` target published as
///          `SceneViewOutput`, which stays in `CopySrc` between frames so it can be locked after the GPU drains.
/// @note Requires an active Vulkan RHI (`ValidationRHIScope`); not copyable, one instance per test.
class DeferredFrameHarness final
{
public:
    /// @brief Width of the rendered image, in pixels.
    static constexpr gp::UInt32 kWidth = 160u;

    /// @brief Height of the rendered image, in pixels.
    static constexpr gp::UInt32 kHeight = 96u;

    /// @brief Releases the host, the renderer and the offscreen target.
    ~DeferredFrameHarness() noexcept;

    /// @brief Boots the RDG host, registers the renderer and compiles every manifest shader the device supports.
    /// @param[in,out] moduleManager Module manager of the active RHI; the renderer is registered on it.
    /// @return True when the renderer has a complete shader set; failures are also reported to GoogleTest.
    [[nodiscard]] bool initialize(gp::modules::ModuleManager& moduleManager) noexcept;

    /// @brief Unregisters the renderer and the frame-input callback, then shuts the host down. Idempotent.
    void shutdown() noexcept;

    /// @brief Adds the reference scene: a floor, three boxes of distinct materials, a shadowing sun and two point
    ///        lights, seen by a fixed camera.
    void buildReferenceScene() noexcept;

    /// @brief Adds one box rotated about +Z to the scene; its outline is not its own mirror image.
    /// @param[in] position World center.
    /// @param[in] halfExtent Half size before the rotation.
    /// @param[in] cosAngle Cosine of the rotation about +Z.
    /// @param[in] sinAngle Sine of the rotation about +Z.
    void addTiltedBox(
        const math::Vector3<gp::Float32>& position,
        const math::Vector3<gp::Float32>& halfExtent,
        const gp::Float32 cosAngle,
        const gp::Float32 sinAngle
    ) noexcept;

    /// @brief Renders frames, advancing the scene and the resource manager like `engine::Engine` does.
    /// @param[in] frameCount Frames to render; the temporal passes (TAA, exposure) settle over several.
    /// @return True when every frame compiled and executed.
    [[nodiscard]] bool renderFrames(gp::UInt32 frameCount) noexcept;

    /// @brief Drains the GPU and reads the last frame's final color.
    /// @param[out] outRgba Receives `kWidth * kHeight` tightly packed RGBA8 pixels.
    /// @return True when the target could be locked.
    [[nodiscard]] bool readbackColor(gp::Vector<gp::UInt8>& outRgba) noexcept;

    /// @brief Returns the renderer settings (shader handles included) to tweak before `renderFrames`.
    /// @return Live settings of the registered renderer.
    [[nodiscard]] DeferredRendererSettings& getSettings() noexcept;

    /// @brief Returns the camera published to the renderer each frame.
    /// @return Mutable view; `frameIndex` and the previous-frame matrix are managed by `renderFrames`.
    [[nodiscard]] RenderView& getView() noexcept;

    /// @brief Returns the registered production `DeferredRenderer`, or null before `initialize()`.
    /// @return Const pointer to the renderer.
    [[nodiscard]] const DeferredRenderer* getRenderer() const noexcept
    {
        return m_renderer;
    }

private:
    /// @brief Pass callback registered before the renderer: publishes the frame inputs and the offscreen target.
    /// @param[in,out] builder Frame graph builder.
    /// @param[in] backBuffer Unused (headless).
    /// @param[in] userData The harness.
    static void publishFrame(gp::rdg::RDGBuilder& builder, gp::rdg::RDGTextureHandle backBuffer, void* userData);

    /// @brief Compiles and registers every manifest entry the device supports.
    /// @param[out] outShaders Receives the registered handles.
    /// @return True when every supported entry compiled and the set is complete.
    [[nodiscard]] bool registerManifestShaders(DeferredRendererShaders& outShaders) noexcept;

    gp::rdg::RDGHost m_host{};
    gp::modules::ModuleManager* m_moduleManager{ nullptr };
    DeferredRenderer* m_renderer{ nullptr };
    GpuResourceManager m_resources{};
    RenderScene m_scene{};
    RenderView m_view{};
    gp::rhi::resource::TextureRef m_colorTarget{};
    bool m_isInitialized{ false };
};

}   // namespace gp::renderer::tests
