// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "SandboxDemos.hpp"
#include "Application.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "console/ConsoleEnums.hpp"
#include "console/ConsoleTypes.hpp"
#include "containers/strings/CharTraits.hpp"
#include "EditorLog.hpp"
#include "window/IWindow.hpp"
#include <cstdio>

namespace gp::editor
{

namespace
{

/// @brief Toggles keyboard, mouse, and gamepad input polling diagnostics.
gp::console::AutoConsoleVariable<bool> g_cvarEditorLogInput(
    "editor.LogInput",
    false,
    "Logs keyboard, mouse, and gamepad input polling diagnostics from EditorApplication.",
    gp::console::ConsoleVarFlags::None
);

/// @brief Frame interval between periodic FPS telemetry logs (`<= 0` disables).
gp::console::AutoConsoleVariable<gp::Int32> g_cvarEditorFpsLogInterval(
    "editor.FpsLogInterval",
    120,
    "Frame interval between periodic EditorApplication FPS logs (<= 0 disables).",
    gp::console::ConsoleVarFlags::None
);

/// @brief Logs WASD and mouse polling state when `editor.LogInput` is on.
/// @param[in] input Input system.
void logInputDiagnostics(const gp::hal::input::IInputSystem& input) noexcept
{
    const bool moveForward = input.isScancodeDown(gp::hal::input::Scancode::W);
    const bool moveBack = input.isScancodeDown(gp::hal::input::Scancode::S);
    const bool moveLeft = input.isScancodeDown(gp::hal::input::Scancode::A);
    const bool moveRight = input.isScancodeDown(gp::hal::input::Scancode::D);
    if (moveForward || moveBack || moveLeft || moveRight)
    {
        GP_LOG_INFO(
            LogInput,
            "Movement Held -> Forward: {} | Back: {} | Left: {} | Right: {}",
            moveForward,
            moveBack,
            moveLeft,
            moveRight
        );
    }

    const gp::hal::input::IMouse& mouse = input.getMouse();
    const gp::hal::input::Stick2D mouseDelta = mouse.getDelta();
    if (mouseDelta.lengthSquared() > 0.0f)
    {
        const gp::hal::input::Stick2D mousePos = mouse.getPosition();
        GP_LOG_INFO(
            LogInput,
            "Mouse Position: ({:.1f}, {:.1f}) | Delta: ({:.1f}, {:.1f})",
            mousePos.x,
            mousePos.y,
            mouseDelta.x,
            mouseDelta.y
        );
    }
}

/// @brief Player-1 gamepad demo: rumble on `South`, drag the main window with the left stick.
/// @param[in,out] app Host application.
/// @param[in] logInput True to log stick and button diagnostics.
void updateGamepadDemo(gp::Application& app, const bool logInput) noexcept
{
    gp::hal::input::IGamepad* const pad =
        const_cast<gp::hal::input::IGamepad*>(app.getInput().getGamepad(gp::hal::input::GamepadSlot::Player1));
    if (pad == nullptr || !pad->isConnected())
    {
        return;
    }

    const gp::hal::input::Stick2D leftStick = pad->getLeftStick();
    if (logInput && leftStick.lengthSquared() > 0.01f)
    {
        GP_LOG_INFO(LogInput, "Gamepad P1 Left Stick: ({:.2f}, {:.2f})", leftStick.x, leftStick.y);
    }

    if (pad->wasButtonJustPressed(gp::hal::input::GamepadButton::South))
    {
        if (logInput)
        {
            GP_LOG_INFO(LogInput, "Gamepad P1 'South' button pressed! Triggering haptic rumble...");
        }
        pad->setRumble(gp::hal::input::HapticRumbleDesc{ 0.75f, 0.4f, 250u });
    }

    gp::hal::IWindow* const window = app.getMainWindow();
    if (window != nullptr && window->isActive())
    {
        const gp::hal::Point2D winPos = window->getPosition();
        window->setPosition(
            gp::hal::Point2D{ winPos.x + static_cast<gp::Int32>(leftStick.x * 5.0f),
                              winPos.y + static_cast<gp::Int32>(leftStick.y * 5.0f) }
        );
    }
}

/// @brief Shows a themed 3-button modal message box and logs the chosen button.
/// @param[in,out] app Host application.
void showMessageBoxDemo(gp::Application& app) noexcept
{
    const gp::hal::DialogButtonDesc buttons[] = {
        gp::hal::DialogButtonDesc(100, "Save & Continue", gp::hal::DialogButtonFlags::ReturnKeyDefault),
        gp::hal::DialogButtonDesc(200, "Discard Changes"),
        gp::hal::DialogButtonDesc(300, "Cancel", gp::hal::DialogButtonFlags::EscapeKeyDefault)
    };
    const gp::hal::DialogColorScheme darkTheme{};

    gp::hal::MessageBoxDesc box{};
    box.title = "Unsaved Scene Changes";
    box.message = "Your level has unsaved modifications. How would you like to proceed?";
    box.parentWindow = app.getMainWindow();
    box.buttons = buttons;
    box.buttonCount = 3u;
    box.colorScheme = &darkTheme;
    box.icon = gp::hal::DialogIcon::Warning;

    const gp::Int32 choice = app.getBackend()->getDialog().showMessageBox(box);
    GP_LOG_INFO(LogDialog, "User clicked button ID: {}", choice);
}

/// @brief Opens an asynchronous multi-select native file picker and logs the selection.
/// @param[in,out] app Host application.
void showFilePickerDemo(gp::Application& app) noexcept
{
    static constexpr gp::hal::DialogFileFilter kFilters[] = {
        gp::hal::DialogFileFilter("3D Models (glTF/FBX)", "gltf;glb;fbx"), gp::hal::DialogFileFilter("All Files", "*")
    };

    gp::hal::FileDialogDesc fileDesc{};
    fileDesc.title = "Import 3D Asset";
    fileDesc.parentWindow = app.getMainWindow();
    fileDesc.filters = kFilters;
    fileDesc.filterCount = 2u;
    fileDesc.allowMultiple = true;
    fileDesc.callback = [](void*, const gp::hal::FileDialogResult& res) noexcept
    {
        if (res.status == gp::hal::DialogFileStatus::Accepted)
        {
            for (gp::UInt32 i = 0u; i < res.pathCount; ++i)
            {
                GP_LOG_INFO(LogDialog, "Selected [{}]: {}", i, res.paths[i]);
            }
        }
    };

    app.getBackend()->getDialog().showOpenFileDialog(fileDesc);
}

}   // namespace

void updateSandboxDemos(
    gp::Application& app, const gp::time::FrameTimeStats& timeStats, const bool isKeyboardCaptured
) noexcept
{
    const gp::hal::input::IInputSystem& input = app.getInput();
    const bool logInput = g_cvarEditorLogInput.getValueOnGameThread();
    if (logInput)
    {
        logInputDiagnostics(input);
    }

    updateGamepadDemo(app, logInput);

    // Periodic FPS printout from the master EngineClock telemetry.
    static gp::Int32 s_frameThrottle = 0;
    const gp::Int32 fpsInterval = g_cvarEditorFpsLogInterval.getValueOnGameThread();
    if (fpsInterval > 0 && ++s_frameThrottle >= fpsInterval)
    {
        s_frameThrottle = 0;
        GP_LOG_INFO(
            LogEditor,
            "Smoothed FPS: {:.2f} | Frame Index: {} | Active Device: {}",
            timeStats.smoothedFps,
            timeStats.frameIndex,
            static_cast<gp::Int32>(input.getActiveDeviceType())
        );
    }

    if (isKeyboardCaptured)
    {
        return;
    }

    if (input.wasKeyJustPressed(gp::hal::input::Keycode::M))
    {
        showMessageBoxDemo(app);
    }

    const gp::hal::input::IKeyboard& kb = input.getKeyboard();
    if (kb.hasModifiers(gp::hal::input::KeyModifier::Ctrl))
    {
        if (kb.wasKeyJustPressed(gp::hal::input::Keycode::C))
        {
            (void)app.getBackend()->getClipboard().setText("Copied from Graphical Playground Engine!");
        }
        else if (kb.wasKeyJustPressed(gp::hal::input::Keycode::V))
        {
            GP_LOG_INFO(LogClipboard, "Pasted UTF-8 Text: {}", app.getBackend()->getClipboard().getText());
        }
    }

    if (input.wasKeyJustPressed(gp::hal::input::Keycode::O))
    {
        showFilePickerDemo(app);
    }
}

void runStdinShell(gp::Application& app) noexcept
{
    gp::Application::getLogger().flush();

    std::fputs(
        "\n========================================================\n"
        "  [TEMP] Console Stdin Shell Active\n"
        "  Examples: help | cvar.list | cvar.dump | prof.Status | log.Stats | app.Stats | jobs.Stats | rhi.Status | vfs.Status | vfs.Mounts | module.Status | module.List\n"
        "  Set CVar: t.TimeScale 0.5  |  app.TargetFps=60  |  log.GlobalLevel Warning\n"
        "  Commands: 'resume' (or Enter) returns to gp-editor | 'quit' / 'app.Quit' exits\n"
        "========================================================\n",
        stdout
    );
    std::fflush(stdout);

    char lineBuffer[512]{};
    while (true)
    {
        std::fputs("gp-console> ", stdout);
        std::fflush(stdout);

        if (std::fgets(lineBuffer, static_cast<int>(sizeof(lineBuffer)), stdin) == nullptr)
        {
            std::fputs("\n[TEMP] stdin EOF reached; resuming gp-editor.\n", stdout);
            std::fflush(stdout);
            break;
        }

        const gp::USize rawLen = gp::container::CharTraits<char>::length(lineBuffer);
        const gp::StringView trimmed = gp::console::trimConsoleWhitespace(gp::StringView(lineBuffer, rawLen));
        if (trimmed.isEmpty() || trimmed.equalsIgnoreCase("resume") || trimmed.equalsIgnoreCase("exit"))
        {
            std::fputs("[TEMP] Resuming gp-editor window loop...\n", stdout);
            std::fflush(stdout);
            break;
        }

        gp::USize emittedLines = 0u;
        gp::console::ConsoleOutputDelegate shellOut = gp::console::ConsoleOutputDelegate::createLambda(
            [&emittedLines](const gp::StringView text) noexcept -> void
        {
            if (!text.isEmpty())
            {
                (void)std::fwrite(text.data(), 1u, text.size(), stdout);
            }
            std::fputc('\n', stdout);
            ++emittedLines;
        }
        );

        if (trimmed.equalsIgnoreCase("quit"))
        {
            (void)app.executeConsoleCommand("app.Quit", &shellOut);
            std::fputs("[TEMP] Shutdown requested.\n", stdout);
            std::fflush(stdout);
            break;
        }

        const gp::console::ConsoleResult res = app.executeConsoleCommand(trimmed, &shellOut);
        if (emittedLines == 0u && res == gp::console::ConsoleResult::Success)
        {
            std::fputs("[ok]\n", stdout);
        }
        std::fflush(stdout);

        if (!app.isRunning())
        {
            break;
        }
    }

    // Flush any log messages triggered synchronously during shell execution before returning to frames.
    gp::Application::getLogger().flush();
}

}   // namespace gp::editor
