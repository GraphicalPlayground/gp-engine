// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "backend/SDL3ApplicationBackend.hpp"
#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "device/RHIModuleDiscovery.hpp"
#include "EditorApplication.hpp"
#include "Launch.hpp"

namespace gp
{

/// @brief Engine launch entry point invoked by `GP_IMPLEMENT_APPLICATION_ENTRY`.
/// @param[in] argc Command-line argument count.
/// @param[in] argv Command-line argument vector.
/// @return Process exit code (`0` on clean exit).
int launch([[maybe_unused]] int argc, [[maybe_unused]] char** argv)
{
    gp::ApplicationDesc desc{};
    desc.backend.appName = "GP Engine Sandbox";
    desc.backend.appVersion = "1.0.0";
    desc.mainWindow.title = "Graphical Playground - Vulkan Orbit Cube";
    desc.mainWindow.size = gp::hal::Extent2D(1280u, 720u);
    desc.targetForegroundFps = 120.0;
    desc.targetBackgroundFps = 30.0;
    desc.enableFileLogSink = true;
    desc.rhi.hasEditorToken = true;
    desc.rhi.preferredModuleName = gp::rhi::kVulkanRHIModuleName;

    gp::editor::EditorApplication app(desc, gp::makeUnique<gp::hal::sdl3::ApplicationBackend>());
    return app.run();
}

}   // namespace gp
