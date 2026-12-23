// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Application.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep
#include "EcsTypes.hpp"
#include "Engine.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "resources/Texture.hpp"               // IWYU pragma: keep
#include "scene/EditorShaderLibrary.hpp"
#include "scene/SandboxScene.hpp"

namespace gp::cli
{

/// @brief What a command asks the frame loop to do next.
enum class CommandResult : gp::UInt8
{
    /// @brief Finished: run the next command in the same frame.
    Done = 0u,

    /// @brief Not finished: render one more frame, then run the same command again (`wait`, `screenshot`).
    Yield,

    /// @brief Failed: the error is printed, the remaining commands are dropped and the process exits with `1`.
    Failed,

    /// @brief Bad arguments: `runCommand()` prints the command's usage line, then it counts as `Failed`.
    Usage,

    /// @brief Stop: quit after this frame with the current exit code.
    Quit
};

/// @brief Writes one line of command output to stdout and flushes it.
/// @param[in] text Line, without its newline.
void writeOutput(gp::StringView text) noexcept;

/// @brief Writes one `error: <text>` line to stderr and flushes it.
/// @param[in] text Message, without its newline.
void writeError(gp::StringView text) noexcept;

/// @brief Headless test host: renders the production deferred renderer offscreen and drives it from text commands.
/// @details No window and no swapchain: the RDG host runs headless and the scene renders into an `R8G8B8A8_UNorm`
///          target published as `renderer::SceneViewOutput`, which `screenshot` reads back to a PNG. The frame loop is
///          the regular `Application` one; each frame, before the engine update, `pumpCommands()` runs commands until
///          one yields a frame (`wait`, a stale `screenshot`), fails, or the queue runs dry.
///
///          Commands come from `--script=<file>` (one per line), then `--exec="<cmd>; <cmd>"`; with neither, from
///          stdin, one line at a time, so an agent can also pipe them in. `help` lists them (`CliCommands.cpp`); a line
///          no command claims goes to the engine console, which covers cvars, `vfs.*`, `r.RDG.Dump` and `app.Stats`.
///
///          The scene advances by a fixed 1/60 s per frame whatever the wall clock does, so `wait 100` always lands
///          on the same temporal state (TAA history, eye adaptation, path-tracing accumulation).
/// @note `--out=<dir>` receives screenshots (default `gp-cli-out`, relative to the working directory);
///       `--width=` / `--height=` size the render (default 1280 x 720); `--verbose` lets every log line reach stdout.
class CliApplication final : public gp::Application
{
public:
    /// @brief Inherit parent constructors.
    using gp::Application::Application;

    /// @copydoc gp::Application::~Application()
    virtual ~CliApplication() noexcept override = default;

    /// @brief Returns the process exit code the commands produced.
    /// @return `0` when every command succeeded, `1` after a failure.
    [[nodiscard]] gp::Int32 getExitCode() const noexcept
    {
        return m_exitCode;
    }

protected:
    /// @copydoc gp::Application::onInitialize()
    /// @note Fatal without a Vulkan RHI or when the shaders, the offscreen target or the command source fail.
    [[nodiscard]] virtual bool onInitialize() noexcept override;

    /// @copydoc gp::Application::onUpdate()
    /// @note Runs this frame's commands.
    virtual void onUpdate(const gp::time::FrameTimeStats& timeStats) noexcept override;

    /// @copydoc gp::Application::onRender()
    /// @note Writes the camera, steps the engine by a fixed 1/60 s, then sets the view fields the commands own.
    virtual void onRender(const gp::time::FrameTimeStats& timeStats) noexcept override;

    /// @copydoc gp::Application::onShutdown()
    /// @note Drains the GPU before releasing the target, the engine and the shaders.
    virtual void onShutdown() noexcept override;

private:
    /// @brief Signature shared by every command handler.
    /// @param[in] args Command tokens; `args[0]` is the command name.
    /// @param[in] argCount Number of tokens.
    /// @return What the frame loop does next.
    using CommandHandler = CommandResult (CliApplication::*)(const gp::StringView* args, gp::UInt32 argCount) noexcept;

    /// @brief One entry of the command table.
    struct CommandEntry
    {
        gp::StringView name{};          //<! Name typed by the user (case-insensitive).
        gp::StringView usage{};         //<! Arguments, as printed by `help`.
        gp::StringView summary{};       //<! One-line description, as printed by `help`.
        CommandHandler handler{};       //<! Member function that runs it.
        bool isSceneMutation{ true };   //<! True when it changes what the next frame renders (stales screenshots).
    };

    /// @brief Pass-registry callback run before the engine's features: imports the offscreen target as
    ///        `renderer::SceneViewOutput`.
    /// @param[in,out] builder Graph of the current frame.
    /// @param[in] backBuffer Invalid (headless).
    /// @param[in] userData The `CliApplication`.
    static void publishSceneView(rdg::RDGBuilder& builder, rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Pass-registry callback run after the engine's features: copies the armed HDR texture into `m_hdrTarget`.
    /// @param[in,out] builder Graph of the current frame.
    /// @param[in] backBuffer Invalid (headless).
    /// @param[in] userData The `CliApplication`.
    static void copyHdrCapture(rdg::RDGBuilder& builder, rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

    /// @brief Makes the next frame copy a texture into `m_hdrTarget`, creating the target on first use.
    /// @param[in] texture RDG name of an `R16G16B16A16_Float` texture of the render size.
    /// @return False when the RHI refuses the target.
    [[nodiscard]] bool armHdrCapture(gp::Name texture) noexcept;

    /// @brief Drains the GPU and reads what the armed copy left in `m_hdrTarget`, then disarms it.
    /// @param[out] outRgb Receives `m_width * m_height` RGB triplets, top row first.
    /// @return False, with the reason printed, when the last frame copied nothing or the target cannot be locked.
    [[nodiscard]] bool readHdrCapture(gp::Vector<gp::Float32>& outRgb) noexcept;

    /// @brief Returns the command table (`CliCommands.cpp`).
    /// @return Every command, in `help` order.
    [[nodiscard]] static gp::ConstVectorView<CommandEntry> getCommands() noexcept;

    /// @brief Fills `m_commands` from `-script=` and `-exec=`; leaves stdin mode on when neither is given.
    /// @return False when the script file cannot be read.
    [[nodiscard]] bool loadCommandSource() noexcept;

    /// @brief Runs queued commands until one yields a frame, fails or quits, or none is left.
    void pumpCommands() noexcept;

    /// @brief Splits a line into tokens and runs the matching command, or hands the line to the engine console.
    /// @param[in] line One command line (comments and blank lines are skipped by the caller).
    /// @return What the frame loop does next.
    [[nodiscard]] CommandResult runCommand(gp::StringView line) noexcept;

    /// @brief Creates the offscreen color target at `m_width` x `m_height`.
    /// @return False when the RHI refuses the texture.
    [[nodiscard]] bool createSceneTarget() noexcept;

    /// @brief Drains the GPU and writes the last rendered frame to `path` as PNG.
    /// @param[in] path Destination file.
    /// @return False when the target cannot be locked or the file cannot be written.
    [[nodiscard]] bool writeScreenshot(const gp::String& path) noexcept;

    /// @brief Finds an entity by `#<index>` or by exact name (case-insensitive) among the transformed entities.
    /// @param[in] reference `#12` or a name.
    /// @param[out] outEntity Receives the entity.
    /// @return False, with the reason printed, when no entity or more than one matches.
    [[nodiscard]] bool findEntity(gp::StringView reference, ecs::Entity& outEntity) noexcept;

    /// @name Command handlers (`CliCommands.cpp`); see `getCommands()` for what each does.
    /// @{
    [[nodiscard]] CommandResult cmdHelp(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdQuit(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdLoad(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdWait(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdWaitStreaming(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdScreenshot(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdCapture(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdConverge(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdAmbient(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdSet(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdSettings(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdView(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdInspect(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdTextures(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdMaterials(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdWireframe(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdCamera(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdCameraPos(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdCameraRot(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdCameraLookAt(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdCameraFov(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdCameraExposure(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdDisplay(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdCameraFrame(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdOutliner(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdEntity(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdEntityPos(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdEntityRot(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdEntityScale(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdEntityIntensity(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdSelect(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    [[nodiscard]] CommandResult cmdStats(const gp::StringView* args, gp::UInt32 argCount) noexcept;
    /// @}

private:
    /// @brief Shader compiler bridge (shared with the editor until shaders are cooked).
    editor::EditorShaderLibrary m_shaders{};

    /// @brief Scene, render mirror, GPU resources and deferred renderer.
    engine::Engine m_engine{};

    /// @brief Offscreen color target the renderer resolves into; kept in `CopySrc` between frames for readback.
    gp::rhi::resource::TextureRef m_sceneTarget{};

    /// @brief HDR readback target of `capture` and `converge`, created on first use; kept in `CopySrc`.
    gp::rhi::resource::TextureRef m_hdrTarget{};

    /// @brief Texture the next frame copies into `m_hdrTarget` (none: no copy).
    gp::Name m_hdrSource{};

    /// @brief True when the last frame copied `m_hdrSource`.
    bool m_hasHdrCapture{ false };

    /// @brief Image `converge` compares the next check with, and that check's frame.
    gp::Vector<gp::Float32> m_convergeImage{};
    gp::UInt32 m_convergeCheckFrame{ 0u };
    gp::UInt32 m_convergeSampleCount{ 0u };

    /// @brief `RenderView::ambientIntensity` of every frame.
    gp::Float32 m_ambientIntensity{ 1.0f };

    /// @brief `RenderView::exposureMode` and `manualEV100` of every frame.
    renderer::ExposureMode m_exposureMode{ renderer::ExposureMode::Auto };
    gp::Float32 m_manualEV100{ 0.0f };

    /// @brief Encoding of the screenshots.
    renderer::DisplayEncoding m_displayEncoding{ renderer::DisplayEncoding::Srgb };

    /// @brief Render width in pixels.
    gp::UInt32 m_width{ 1280u };

    /// @brief Render height in pixels.
    gp::UInt32 m_height{ 720u };

    /// @brief Folder screenshots are written to.
    gp::String m_outputDirectory{};

    /// @brief Camera state written into `m_cameraEntity` each frame (same yaw / pitch convention as the editor).
    editor::ViewportCamera m_camera{};

    /// @brief Entity carrying the camera.
    ecs::Entity m_cameraEntity{};

    /// @brief Buffer, texture and selection the next frame shows.
    gp::renderer::BufferVisualization m_visualization{ gp::renderer::BufferVisualization::Off };
    gp::Name m_inspectTexture{};
    gp::UInt32 m_inspectVersion{ 0u };
    ecs::Entity m_selectedEntity{};
    bool m_isWireframe{ false };

    /// @brief Queued command lines (script and `-exec`); consumed from `m_nextCommand`.
    gp::Vector<gp::String> m_commands{};
    gp::USize m_nextCommand{ 0u };

    /// @brief True when commands come from stdin, read one line whenever the queue is empty.
    bool m_isReadingStdin{ false };

    /// @brief Line of the command currently yielding frames (re-run each frame until it completes).
    gp::String m_yieldingCommand{};

    /// @brief Frames the current command has yielded so far (`wait`, `waitstreaming` count with it).
    gp::UInt32 m_yieldCount{ 0u };

    /// @brief True when a command changed the scene or the view since the last rendered frame.
    bool m_isCaptureStale{ true };

    /// @brief True once `load` ran: one scene per process.
    bool m_hasLoadedScene{ false };

    /// @brief True until the camera framed the loaded scene, unless a camera command placed it first.
    bool m_shouldFrameScene{ false };

    /// @brief True once the commands ran out, failed or quit: no command runs after it.
    bool m_isFinished{ false };

    /// @brief Process exit code.
    gp::Int32 m_exitCode{ 0 };
};

}   // namespace gp::cli
