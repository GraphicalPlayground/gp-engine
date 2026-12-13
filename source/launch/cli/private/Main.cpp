// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "backend/SDL3ApplicationBackend.hpp"
#include "CliApplication.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "device/RHIModuleDiscovery.hpp"
#include "Launch.hpp"
#include "miscellaneous/CommandLine.hpp"

namespace gp
{

/// @brief Engine launch entry point invoked by `GP_IMPLEMENT_APPLICATION_ENTRY`.
/// @param[in] argc Command-line argument count.
/// @param[in] argv Command-line argument vector.
/// @return `0` when every command succeeded, `1` when one failed or the engine could not start.
int launch([[maybe_unused]] int argc, [[maybe_unused]] char** argv)
{
    gp::ApplicationDesc desc{};
    desc.backend.appName = "GP Engine CLI";
    desc.backend.appVersion = "1.0.0";
    desc.vfsAppName = "GP Engine Sandbox";   // Share `cache://cooked` with the editor and the standalone player.
    desc.createMainWindow = false;
    desc.targetForegroundFps = 0.0;          // Headless: no display to pace against, render as fast as the GPU allows.
    desc.targetBackgroundFps = 0.0;
    desc.enableFileLogSink = true;
    desc.rhi.hasEditorToken = true;
    desc.rhi.preferredModuleName = gp::rhi::kVulkanRHIModuleName;
    // Command output owns stdout; engine logs reach the terminal only from Warning up (all of them with -verbose).
    desc.logger.mode = gp::log::LogExecutionMode::Synchronous;
    desc.consoleSink.minLevel =
        gp::CommandLine::hasArgument("verbose") ? gp::log::LogLevel::Trace : gp::log::LogLevel::Warning;

    gp::cli::CliApplication app(desc, gp::makeUnique<gp::hal::sdl3::ApplicationBackend>());
    const gp::Int32 runCode = app.run();
    return (runCode != 0) ? 1 : app.getExitCode();
}

}   // namespace gp
