// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "CliApplication.hpp"
#include "builder/RDGBlackboard.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/ConsoleEnums.hpp"
#include "console/ConsoleTypes.hpp"
#include "core/ResourceDeletionQueue.hpp"
#include "deferred/SceneTextures.hpp"
#include "device/DeviceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "execution/RDGHost.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "logging/LogFormatter.hpp"
#include "maths/base/Constants.hpp"
#include "maths/geometry/primitives/Aabb.hpp"
#include "memory/Memory.hpp"
#include "miscellaneous/CommandLine.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/components/CameraComponent.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/NameComponent.hpp"
#include "scene/components/TransformComponents.hpp"
#include "world/World.hpp"
#include <cstdio>

GP_THIRD_PARTY_INCLUDES_START
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
GP_THIRD_PARTY_INCLUDES_END

namespace gp::cli
{

namespace
{

/// @brief Pass-registry feature name of the offscreen target callback.
constexpr gp::StringView kSceneViewFeature = "CliSceneView";

/// @brief Pass-registry feature name of the HDR capture callback.
constexpr gp::StringView kHdrCaptureFeature = "CliHdrCapture";

/// @brief Simulated frame time: fixed, so a frame count always means the same temporal state.
constexpr gp::Float32 kFixedDeltaSeconds = 1.0f / 60.0f;

/// @brief Most tokens one command line may hold.
constexpr gp::UInt32 kMaxTokens = 16u;

/// @brief Checks whether scene rendering is possible: an initialized, non-null Vulkan RHI (the only shader target).
/// @return True when shaders can be compiled and drawn.
[[nodiscard]] bool canRenderScene() noexcept
{
    const gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    return gp::rhi::hasValidDynamicRHI() && gp::rhi::getRHIGlobals().isRHIInitialized &&
           !gp::rhi::getRHIGlobals().usingNullRHI && rhi != nullptr &&
           rhi->getInterfaceType() == gp::rhi::InterfaceType::Vulkan;
}

/// @brief Appends every `separator`-separated, non-blank piece of `text` to `outLines`.
/// @param[in] text Text to split.
/// @param[in] separator Piece separator.
/// @param[in,out] outLines Receives the trimmed pieces.
void appendSplit(const gp::StringView text, const char separator, gp::Vector<gp::String>& outLines) noexcept
{
    gp::USize begin = 0u;
    while (begin <= text.size())
    {
        gp::USize end = text.find(separator, begin);
        end = (end == gp::StringView::npos) ? text.size() : end;
        const gp::StringView piece = text.substr(begin, end - begin).trim();
        if (!piece.isEmpty())
        {
            outLines.emplaceBack(piece);
        }
        begin = end + 1u;
    }
}

/// @brief Splits a command line on whitespace; a `"double-quoted"` token may hold spaces.
/// @param[in] line Command line.
/// @param[out] outTokens Receives up to `kMaxTokens` views into `line`.
/// @return Token count, or `kMaxTokens + 1` when the line holds more tokens than that.
[[nodiscard]] gp::UInt32 tokenize(const gp::StringView line, gp::StringView* const outTokens) noexcept
{
    gp::UInt32 count = 0u;
    gp::USize cursor = 0u;
    while (cursor < line.size())
    {
        if (line[cursor] == ' ' || line[cursor] == '\t')
        {
            ++cursor;
            continue;
        }
        if (count == kMaxTokens)
        {
            return kMaxTokens + 1u;
        }
        const bool isQuoted = line[cursor] == '"';
        const gp::USize begin = isQuoted ? cursor + 1u : cursor;
        gp::USize end = begin;
        while (end < line.size() && (isQuoted ? line[end] != '"' : (line[end] != ' ' && line[end] != '\t')))
        {
            ++end;
        }
        outTokens[count++] = line.substr(begin, end - begin);
        cursor = isQuoted ? end + 1u : end;
    }
    return count;
}

}   // namespace

void writeOutput(const gp::StringView text) noexcept
{
    // Terminal I/O boundary: command output is the product of this tool, not a log line.
    (void)std::fwrite(text.data(), 1u, text.size(), stdout);
    (void)std::fputc('\n', stdout);
    (void)std::fflush(stdout);
}

void writeError(const gp::StringView text) noexcept
{
    (void)std::fputs("error: ", stderr);
    (void)std::fwrite(text.data(), 1u, text.size(), stderr);
    (void)std::fputc('\n', stderr);
    (void)std::fflush(stderr);
}

bool CliApplication::onInitialize() noexcept
{
    rdg::RDGHost& host = getRDGHost();
    if (!host.isInitialized() || !canRenderScene())
    {
        writeError("gp-cli needs an active Vulkan RHI.");
        return false;
    }

    gp::StringView unexpectedArgs[1]{};
    if (CommandLine::getPositionalArguments(unexpectedArgs, 1u) > 0u)
    {
        gp::FixedString<511> message{};
        writeError(
            gp::log::formatTo(
                message,
                "Unexpected positional argument '{}'. Use '--flag=value' or '-flag value' " "(PowerShell splits single-dash '-flag=a.b' at '.').",
                unexpectedArgs[0]
            )
        );
        return false;
    }

    const gp::Optional<gp::UInt32> width = CommandLine::tryGetUInt32("width");
    const gp::Optional<gp::UInt32> height = CommandLine::tryGetUInt32("height");
    m_width = (width.hasValue() && width.value() > 0u) ? width.value() : m_width;
    m_height = (height.hasValue() && height.value() > 0u) ? height.value() : m_height;
    const gp::StringView outValue = CommandLine::getValue("out", "gp-cli-out");
    if (CommandLine::hasArgument("out") && outValue.isEmpty())
    {
        writeError("Missing value for '--out' (in PowerShell, use '--out=<dir>' or '-out <dir>').");
        return false;
    }
    m_outputDirectory = gp::String(outValue);
    if (!gp::platform::FileSystem::createDirectoryTree(m_outputDirectory.view()).hasValue())
    {
        gp::FixedString<511> message{};
        writeError(gp::log::formatTo(message, "Cannot create output directory '{}'.", m_outputDirectory));
        return false;
    }
    if (!loadCommandSource() || !createSceneTarget())
    {
        return false;
    }

    gp::thread::JobSystem* const jobSystem = getJobSystem().isInitialized() ? &getJobSystem() : nullptr;
    if (!m_shaders.initialize(host, getModuleManager(), jobSystem))
    {
        writeError("Shader compilation failed (see the log file).");
        return false;
    }
    // Registered before the engine: the renderer finds the target on the blackboard when its callback runs.
    host.getPassRegistry().registerPass(rdg::RDGHost::makeFeatureId(kSceneViewFeature), &publishSceneView, this);
    host.setGraphSnapshotEnabled(true);
    m_engine.initialize(host, &m_shaders.getDeferredShaders(), jobSystem);
    // Registered behind the engine: the captured texture is in the graph when its callback runs.
    host.getPassRegistry().registerPass(rdg::RDGHost::makeFeatureId(kHdrCaptureFeature), &copyHdrCapture, this);
    if (m_engine.getResources() == nullptr)
    {
        writeError("The engine could not create its GPU resources.");
        return false;
    }

    renderer::DeferredRendererSettings& settings = m_engine.getDeferredRenderer().getRendererSettings();
    settings.renderWidth = m_width;
    settings.renderHeight = m_height;
    // Same default as the editor: the Visibility Buffer drives the selection outline and the cluster debug views.
    settings.useVisibilityBuffer = gp::rhi::getRHIGlobals().supportsBufferDeviceAddress;

    ecs::World& world = m_engine.getScene().getWorld();
    m_cameraEntity = world.create();
    world.add(m_cameraEntity, engine::NameComponent{ gp::Name("Viewport Camera") });
    world.add(m_cameraEntity, engine::LocalTransform{});
    world.add(m_cameraEntity, engine::WorldTransform{});
    world.add(m_cameraEntity, engine::CameraComponent{});

    // The sun's -Z axis is where its light travels: away from the sun.
    const ecs::Entity sun = world.create();
    world.add(sun, engine::NameComponent{ gp::Name("Directional Sun") });
    world.add(
        sun,
        engine::makeLookAtTransform(
            gp::math::Vector3<gp::Float32>::zero(),
            gp::math::Vector3<gp::Float32>{ -0.40f, -0.80f, -0.45f },
            gp::math::Vector3<gp::Float32>{ 0.0f, 1.0f, 0.0f }
        )
    );
    world.add(sun, engine::WorldTransform{});
    engine::LightComponent sunLight{};
    sunLight.type = renderer::GpuLightType::Directional;
    sunLight.intensity = 2.0f;
    world.add(sun, sunLight);

    // The second directional light is the moon: full, so opposite the sun, and below the horizon by day.
    const ecs::Entity moon = world.create();
    world.add(moon, engine::NameComponent{ gp::Name("Directional Moon") });
    world.add(
        moon,
        engine::makeLookAtTransform(
            gp::math::Vector3<gp::Float32>::zero(),
            gp::math::Vector3<gp::Float32>{ 0.40f, 0.80f, 0.45f },
            gp::math::Vector3<gp::Float32>{ 0.0f, 1.0f, 0.0f }
        )
    );
    world.add(moon, engine::WorldTransform{});
    engine::LightComponent moonLight{};
    moonLight.type = renderer::GpuLightType::Directional;
    // Brighter than the real one, 400000 times dimmer than the sun, so that nights show without auto exposure.
    moonLight.intensity = 0.02f;
    world.add(moon, moonLight);

    gp::FixedString<255> line{};
    writeOutput(
        gp::log::formatTo(
            line,
            "gp-cli ready: {}x{}, screenshots in '{}'. Type 'help' for commands.",
            m_width,
            m_height,
            m_outputDirectory
        )
    );
    return true;
}

void CliApplication::onUpdate([[maybe_unused]] const gp::time::FrameTimeStats& timeStats) noexcept
{
    pumpCommands();
}

void CliApplication::onRender([[maybe_unused]] const gp::time::FrameTimeStats& timeStats) noexcept
{
    if (m_engine.getResources() == nullptr)
    {
        return;
    }
    m_shaders.compilePendingMaterialShader(m_engine.getResources()->getMaterialShaders());

    ecs::World& world = m_engine.getScene().getWorld();
    if (engine::LocalTransform* const eye = world.getMutable<engine::LocalTransform>(m_cameraEntity))
    {
        *eye = engine::makeLookAtTransform(
            m_camera.position,
            m_camera.position + m_camera.getForward(),
            gp::math::Vector3<gp::Float32>{ 0.0f, 1.0f, 0.0f }
        );
    }
    if (engine::CameraComponent* const lens = world.getMutable<engine::CameraComponent>(m_cameraEntity))
    {
        lens->verticalFovRadians = m_camera.fovDegrees * (gp::math::Constants<gp::Float32>::pi / 180.0f);
        lens->farPlane = m_camera.farPlane;
    }

    m_engine.update(kFixedDeltaSeconds);

    renderer::RenderView& view = m_engine.getView();
    view.isWireframe = m_isWireframe;
    view.ambientIntensity = m_ambientIntensity;
    view.visualization = m_visualization;
    view.debugInspectTexture = m_inspectTexture;
    view.debugInspectVersion = m_inspectVersion;
    const engine::RenderInstanceLink* const selected = world.get<engine::RenderInstanceLink>(m_selectedEntity);
    view.selectedInstance = (selected != nullptr) ? selected->handle : renderer::RenderInstanceHandle{};

    // This frame renders every change made so far, unless framing moves the camera after the update below.
    m_isCaptureStale = false;
    if (m_shouldFrameScene)
    {
        // World bounds exist once streamed meshes retired and transforms ran; the camera moves from the next frame.
        const math::Aabb bounds = m_engine.getScene().computeMeshBounds(*m_engine.getResources());
        if (!bounds.isEmpty())
        {
            m_shouldFrameScene = false;
            m_camera.frame(bounds.getCenter(), bounds.getExtent().length());
        }
        m_isCaptureStale = true;
    }
}

void CliApplication::onShutdown() noexcept
{
    rdg::RDGHost& host = getRDGHost();
    if (host.isInitialized())
    {
        static_cast<void>(host.getPassRegistry().unregisterFeature(rdg::RDGHost::makeFeatureId(kSceneViewFeature)));
        static_cast<void>(host.getPassRegistry().unregisterFeature(rdg::RDGHost::makeFeatureId(kHdrCaptureFeature)));
    }
    const bool isRHIAlive = gp::rhi::hasValidDynamicRHI() && gp::rhi::getRHIGlobals().isRHIInitialized;
    if (isRHIAlive)
    {
        gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
    }
    m_sceneTarget = gp::rhi::resource::TextureRef{};
    m_hdrTarget = gp::rhi::resource::TextureRef{};
    m_engine.shutdown(host);
    m_shaders.shutdown();
    if (isRHIAlive)
    {
        gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        gp::rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
    }
}

void CliApplication::publishSceneView(
    rdg::RDGBuilder& builder, [[maybe_unused]] const rdg::RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    CliApplication& application = *static_cast<CliApplication*>(userData);
    // Leaves the graph in `CopySrc`, the state `writeScreenshot` locks it in.
    builder.getBlackboard().create<renderer::SceneViewOutput>().colorTarget = builder.importExternalTexture(
        "CliSceneColor",
        application.m_sceneTarget.get(),
        gp::rhi::sync::ResourceAccess::CopySrc,
        gp::rhi::sync::ResourceAccess::CopySrc
    );
}

bool CliApplication::loadCommandSource() noexcept
{
    const bool hasScriptArg = CommandLine::hasArgument("script");
    const gp::StringView scriptPath = CommandLine::getValue("script");
    if (hasScriptArg && scriptPath.isEmpty())
    {
        writeError("Missing value for '--script' (in PowerShell, use '--script=<file>' or '-script <file>').");
        return false;
    }
    if (!scriptPath.isEmpty())
    {
        gp::String script{};
        if (!gp::platform::FileSystem::readAllText(scriptPath, script).hasValue())
        {
            gp::FixedString<511> message{};
            writeError(gp::log::formatTo(message, "Cannot read script '{}'.", scriptPath));
            return false;
        }
        appendSplit(script.view(), '\n', m_commands);
    }

    const bool hasExecArg = CommandLine::hasArgument("exec");
    const gp::StringView execCommands = CommandLine::getValue("exec");
    if (hasExecArg && execCommands.isEmpty())
    {
        writeError("Missing value for '--exec' (use '--exec=\"<cmd>; <cmd>\"').");
        return false;
    }
    appendSplit(execCommands, ';', m_commands);
    m_isReadingStdin = !hasScriptArg && !hasExecArg;
    return true;
}

void CliApplication::pumpCommands() noexcept
{
    while (!m_isFinished)
    {
        gp::String line{};
        if (!m_yieldingCommand.isEmpty())
        {
            line = m_yieldingCommand;
        }
        else if (m_nextCommand < m_commands.size())
        {
            line = m_commands[m_nextCommand++];
        }
        else if (m_isReadingStdin)
        {
            // Terminal I/O boundary: blocks until the next line; nothing renders between commands anyway.
            char buffer[1024]{};
            if (std::fgets(buffer, static_cast<int>(sizeof(buffer)), stdin) == nullptr)
            {
                m_isFinished = true;
                break;
            }
            line = gp::String(gp::StringView(buffer).trim());
        }
        else
        {
            m_isFinished = true;
            break;
        }

        const gp::StringView command = line.view().trim();
        if (command.isEmpty() || command[0] == '#')
        {
            continue;
        }
        const bool isRetry = !m_yieldingCommand.isEmpty();
        if (!isRetry)
        {
            gp::FixedString<1023> echo{};
            writeOutput(gp::log::formatTo(echo, "> {}", command));
        }

        const CommandResult result = runCommand(command);
        if (result == CommandResult::Yield)
        {
            if (!isRetry)
            {
                m_yieldingCommand = gp::String(command);
            }
            ++m_yieldCount;
            return;
        }
        m_yieldingCommand.clear();
        m_yieldCount = 0u;
        if (result == CommandResult::Failed)
        {
            m_exitCode = 1;
            m_isFinished = true;
        }
        else if (result == CommandResult::Quit)
        {
            m_isFinished = true;
        }
    }
    requestQuit();
}

CommandResult CliApplication::runCommand(const gp::StringView line) noexcept
{
    gp::StringView tokens[kMaxTokens]{};
    const gp::UInt32 tokenCount = tokenize(line, tokens);
    if (tokenCount > kMaxTokens)
    {
        writeError("Too many arguments.");
        return CommandResult::Failed;
    }

    for (const CommandEntry& entry: getCommands())
    {
        if (entry.name.equalsIgnoreCase(tokens[0]))
        {
            const CommandResult result = (this->*entry.handler)(tokens, tokenCount);
            if (result == CommandResult::Usage)
            {
                gp::FixedString<511> message{};
                writeError(gp::log::formatTo(message, "usage: {} {}", entry.name, entry.usage));
                return CommandResult::Failed;
            }
            m_isCaptureStale = m_isCaptureStale || (entry.isSceneMutation && result != CommandResult::Failed);
            return result;
        }
    }

    // Anything else is an engine console line: cvars (`r.Renderer.UseVisBuffer 1`), `vfs.Status`, `r.RDG.Dump`.
    gp::console::ConsoleOutputDelegate output = gp::console::ConsoleOutputDelegate::createLambda(
        [](const gp::StringView text) noexcept -> void
    {
        writeOutput(text);
    }
    );
    const gp::console::ConsoleResult result = executeConsoleCommand(line, &output);
    if (result != gp::console::ConsoleResult::Success)
    {
        gp::FixedString<511> message{};
        writeError(
            gp::log::formatTo(
                message,
                "'{}' is neither a gp-cli command nor a console command ({}). Type 'help'.",
                tokens[0],
                gp::console::consoleResultToString(result)
            )
        );
        return CommandResult::Failed;
    }
    m_isCaptureStale = true;
    return CommandResult::Done;
}

bool CliApplication::createSceneTarget() noexcept
{
    const gp::rhi::resource::TextureCreateDesc desc = gp::rhi::resource::TextureCreateDesc::create2D(
                                                          "CliSceneColor",
                                                          static_cast<gp::Int32>(m_width),
                                                          static_cast<gp::Int32>(m_height),
                                                          gp::rhi::PixelFormat::R8G8B8A8_UNorm
    )
                                                          .setFlags(
                                                              gp::rhi::resource::TextureCreateFlags::RenderTargetable |
                                                              gp::rhi::resource::TextureCreateFlags::ShaderResource
                                                          )
                                                          .setClearValue(gp::rhi::resource::ClearValueBinding::kBlack)
                                                          .setInitialState(gp::rhi::sync::ResourceAccess::CopySrc);
    m_sceneTarget = gp::rhi::command::getImmediateCommandList().createTexture(desc);
    if (!m_sceneTarget.isValid())
    {
        writeError("Cannot create the offscreen scene target.");
        return false;
    }
    return true;
}

bool CliApplication::writeScreenshot(const gp::String& path) noexcept
{
    gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    cmdList.blockUntilGPUIdle(true);

    constexpr gp::UInt32 kBytesPerPixel = 4u;
    const gp::USize rowBytes = static_cast<gp::USize>(m_width) * kBytesPerPixel;
    gp::Vector<gp::UInt8> rgba(rowBytes * m_height, 0u);
    gp::rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = m_sceneTarget.get();
    lockArgs.mipIndex = 0u;
    lockArgs.lockMode = gp::rhi::resource::ResourceLockMode::ReadOnly;
    const gp::rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
    if (locked.data == nullptr)
    {
        writeError("Cannot lock the scene target for readback.");
        return false;
    }
    for (gp::UInt32 y = 0u; y < m_height; ++y)
    {
        gp::memory::copyMemory(
            rgba.data() + static_cast<gp::USize>(y) * rowBytes,
            static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride,
            rowBytes
        );
    }
    rhi->unlockTexture(cmdList, lockArgs);

    // Passes write color only: an untouched alpha would make the PNG transparent.
    for (gp::USize alpha = 3u; alpha < rgba.size(); alpha += kBytesPerPixel)
    {
        rgba[alpha] = 255u;
    }
    if (stbi_write_png(
            path.cString(),
            static_cast<int>(m_width),
            static_cast<int>(m_height),
            static_cast<int>(kBytesPerPixel),
            rgba.data(),
            static_cast<int>(rowBytes)
        ) == 0)
    {
        gp::FixedString<511> message{};
        writeError(gp::log::formatTo(message, "Cannot write '{}'.", path));
        return false;
    }
    return true;
}

bool CliApplication::findEntity(const gp::StringView reference, ecs::Entity& outEntity) noexcept
{
    const bool isIndex = !reference.isEmpty() && reference[0] == '#';
    gp::UInt32 index = 0u;
    if (isIndex)
    {
        for (gp::USize i = 1u; i < reference.size(); ++i)
        {
            if (reference[i] < '0' || reference[i] > '9')
            {
                writeError("An entity index is '#' followed by digits.");
                return false;
            }
            index = index * 10u + static_cast<gp::UInt32>(reference[i] - '0');
        }
    }

    ecs::World& world = m_engine.getScene().getWorld();
    gp::UInt32 matchCount = 0u;
    world.query<gp::ecs::With<const engine::LocalTransform>>().forEachChunk(
        [&world, &outEntity, &matchCount, isIndex, index, reference](gp::ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<gp::ecs::Entity> entities = chunk.getEntities();
        for (gp::UInt32 i = 0u; i < chunk.getCount(); ++i)
        {
            bool isMatch = isIndex && entities[i].index == index;
            if (!isIndex)
            {
                const engine::NameComponent* const name = world.get<engine::NameComponent>(entities[i]);
                gp::FixedString<255> text{};
                isMatch = name != nullptr && gp::log::formatTo(text, "{}", name->name).equalsIgnoreCase(reference);
            }
            if (isMatch)
            {
                outEntity = entities[i];
                ++matchCount;
            }
        }
    }
    );

    gp::FixedString<511> message{};
    if (matchCount == 0u)
    {
        writeError(gp::log::formatTo(message, "No entity '{}' (see 'outliner').", reference));
        return false;
    }
    if (matchCount > 1u)
    {
        writeError(gp::log::formatTo(message, "{} entities are named '{}'; use '#<index>'.", matchCount, reference));
        return false;
    }
    return true;
}

}   // namespace gp::cli
