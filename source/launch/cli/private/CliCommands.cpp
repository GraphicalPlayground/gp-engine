// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "assets/RenderAssetBridge.hpp"
#include "CliApplication.hpp"
#include "console/ConsoleTypes.hpp"
#include "core/RDGEnums.hpp"
#include "debug/RDGGraphSnapshot.hpp"
#include "execution/RDGHost.hpp"
#include "logging/LogFormatter.hpp"
#include "maths/base/Constants.hpp"
#include "maths/simd/quat/QuatF.hpp"
#include "maths/simd/vector/Vector4F.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/components/CameraComponent.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/MeshComponents.hpp"
#include "scene/components/NameComponent.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/CookedScene.hpp"
#include "scene/GpuScene.hpp"
#include "storage/Archetype.hpp"
#include "templates/NumericLimits.hpp"
#include "world/World.hpp"
#include <charconv>
#include <cmath>

namespace gp::cli
{

namespace
{

/// @brief Formatting scratch for one output line.
using LineBuffer = gp::FixedString<1023>;

/// @brief Degrees to radians.
constexpr gp::Float32 kRadiansPerDegree = gp::math::Constants<gp::Float32>::pi / 180.0f;

/// @brief Frames `waitstreaming` waits by default before it gives up.
constexpr gp::UInt32 kDefaultStreamingTimeoutFrames = 600u;

/// @brief One `DeferredRendererSettings` field reachable through `set`.
/// @tparam InValue Field type.
template <typename InValue>
struct SettingField
{
    gp::StringView name{};                                   //<! Field name, as typed.
    InValue renderer::DeferredRendererSettings::* field{};   //<! The field.
    InValue minValue{};   //<! Smallest accepted value (the header's documented range).
    InValue maxValue{};   //<! Largest accepted value.
};

using DRS = renderer::DeferredRendererSettings;

constexpr SettingField<bool> kBoolSettings[] = {
    {              "enableShadows",              &DRS::enableShadows, false, true },
    {    "enableVirtualShadowMaps",    &DRS::enableVirtualShadowMaps, false, true },
    {           "enableAtmosphere",           &DRS::enableAtmosphere, false, true },
    {                  "enableTAA",                  &DRS::enableTAA, false, true },
    {                 "enableSSAO",                 &DRS::enableSSAO, false, true },
    {                "enableBloom",                &DRS::enableBloom, false, true },
    {             "enableFftBloom",             &DRS::enableFftBloom, false, true },
    {        "enableLocalExposure",        &DRS::enableLocalExposure, false, true },
    {         "enableAutoExposure",         &DRS::enableAutoExposure, false, true },
    {           "enableGPUCulling",           &DRS::enableGPUCulling, false, true },
    {         "enableHZBOcclusion",         &DRS::enableHZBOcclusion, false, true },
    { "enableClusterRasterization", &DRS::enableClusterRasterization, false, true },
    {      "useClusterMeshShaders",      &DRS::useClusterMeshShaders, false, true },
    {        "useVisibilityBuffer",        &DRS::useVisibilityBuffer, false, true },
    {             "enableSwRaster",             &DRS::enableSwRaster, false, true },
    {           "enableClusterLod",           &DRS::enableClusterLod, false, true },
    {              "useClusterDag",              &DRS::useClusterDag, false, true },
    {       "useClusterDagShadows",       &DRS::useClusterDagShadows, false, true },
    {              "freezeCulling",              &DRS::freezeCulling, false, true },
    {   "enableClusterFrustumCull",   &DRS::enableClusterFrustumCull, false, true },
    {      "enableClusterConeCull",      &DRS::enableClusterConeCull, false, true },
    {  "enableClusterSubpixelCull",  &DRS::enableClusterSubpixelCull, false, true },
    {          "enablePathTracing",          &DRS::enablePathTracing, false, true },
    {               "enableRestir",               &DRS::enableRestir, false, true },
    {             "enableDenoiser",             &DRS::enableDenoiser, false, true },
    {   "pathTracingReferenceMode",   &DRS::pathTracingReferenceMode, false, true },
    {     "pathTracingDebugBounce",     &DRS::pathTracingDebugBounce, false, true },
    {   "pathTracingDebugIndirect",   &DRS::pathTracingDebugIndirect, false, true },
    {          "enableShaderPrint",          &DRS::enableShaderPrint, false, true },
    { "enableGiHardwareRayTracing", &DRS::enableGiHardwareRayTracing, false, true },
    { "enableStochasticManyLights", &DRS::enableStochasticManyLights, false, true },
    {        "useNeutralToneCurve",        &DRS::useNeutralToneCurve, false, true },
};

constexpr gp::Float32 kFloatMax = gp::NumericLimits<gp::Float32>::max();

constexpr SettingField<gp::Float32> kFloatSettings[] = {
    {                   "exposure",                   &DRS::exposure,    0.0f, kFloatMax },
    {          "shadowMaxDistance",          &DRS::shadowMaxDistance,    0.0f, kFloatMax },
    {                 "ssaoRadius",                 &DRS::ssaoRadius,    0.0f, kFloatMax },
    {              "ssaoIntensity",              &DRS::ssaoIntensity,    0.0f, kFloatMax },
    {    "localExposureHighlights",    &DRS::localExposureHighlights,    0.0f,      1.0f },
    {       "localExposureShadows",       &DRS::localExposureShadows,    0.0f,      1.0f },
    {           "colorTemperature",           &DRS::colorTemperature, 1667.0f,  25000.0f },
    {                  "colorTint",                  &DRS::colorTint,   -1.0f,      1.0f },
    {            "colorSaturation",            &DRS::colorSaturation,    0.0f, kFloatMax },
    {              "colorContrast",              &DRS::colorContrast,   0.01f, kFloatMax },
    {                  "colorGain",                  &DRS::colorGain,    0.0f, kFloatMax },
    {                 "colorGamma",                 &DRS::colorGamma,   0.01f, kFloatMax },
    {      "displayPaperWhiteNits",      &DRS::displayPaperWhiteNits,    1.0f,  10000.0f },
    {            "displayPeakNits",            &DRS::displayPeakNits,    1.0f,  10000.0f },
    {             "bloomIntensity",             &DRS::bloomIntensity,    0.0f,      1.0f },
    {       "autoExposureMinEV100",       &DRS::autoExposureMinEV100,  -30.0f,     30.0f },
    {       "autoExposureMaxEV100",       &DRS::autoExposureMaxEV100,  -30.0f,     30.0f },
    {        "preExposureOverride",        &DRS::preExposureOverride,    0.0f, kFloatMax },
    {          "autoExposureSpeed",          &DRS::autoExposureSpeed,    0.0f, kFloatMax },
    { "clusterDagMaxPixelsPerEdge", &DRS::clusterDagMaxPixelsPerEdge,   0.25f,     16.0f },
    {        "lodErrorThresholdPx",        &DRS::lodErrorThresholdPx,    0.5f,     32.0f },
    {         "giDiffuseIntensity",         &DRS::giDiffuseIntensity,    0.0f,      4.0f },
    {      "giReflectionIntensity",      &DRS::giReflectionIntensity,    0.0f,      4.0f },
    {   "giReflectionMaxRoughness",   &DRS::giReflectionMaxRoughness,   0.05f,      1.0f },
    {  "stochasticManyLightsBlend",  &DRS::stochasticManyLightsBlend,    0.0f,      1.0f },
};

constexpr SettingField<gp::UInt32> kUIntSettings[] = {
    {         "shadowMapSize",         &DRS::shadowMapSize, 64u,                                8192u },
    { "pathTracingMaxBounces", &DRS::pathTracingMaxBounces,  1u,                                   6u },
    {        "pathTracingSpp",        &DRS::pathTracingSpp,  1u,                                   8u },
    {       "pathTracingTerm",       &DRS::pathTracingTerm,  0u, renderer::kPathTracingTermCount - 1u },
};

constexpr SettingField<gp::Int32> kIntSettings[] = {
    { "forcedClusterLod", &DRS::forcedClusterLod, -1, 3 },
};

/// @brief One `view` mode.
struct ViewMode
{
    gp::StringView name{};                  //<! Name, as typed.
    renderer::BufferVisualization mode{};   //<! Buffer it shows.
};

constexpr ViewMode kViewModes[] = {
    {               "off",               renderer::BufferVisualization::Off },
    {          "overview",          renderer::BufferVisualization::Overview },
    {               "lit",               renderer::BufferVisualization::Lit },
    {         "basecolor",         renderer::BufferVisualization::BaseColor },
    {       "worldnormal",       renderer::BufferVisualization::WorldNormal },
    {        "scenedepth",        renderer::BufferVisualization::SceneDepth },
    { "metallicroughness", renderer::BufferVisualization::MetallicRoughness },
    {        "lighttiles",        renderer::BufferVisualization::LightTiles },
    {              "ssao",              renderer::BufferVisualization::SSAO },
    {          "velocity",          renderer::BufferVisualization::Velocity },
    {             "bloom",             renderer::BufferVisualization::Bloom },
    {        "shadowmask",        renderer::BufferVisualization::ShadowMask },
    {         "clusterid",         renderer::BufferVisualization::ClusterID },
    {        "triangleid",        renderer::BufferVisualization::TriangleID },
    {    "rasterizerpath",    renderer::BufferVisualization::RasterizerPath },
    {          "lodlevel",          renderer::BufferVisualization::LodLevel },
    {          "overdraw",          renderer::BufferVisualization::Overdraw },
    {      "clustergroup",      renderer::BufferVisualization::ClusterGroup },
    {     "pageresidency",     renderer::BufferVisualization::PageResidency },
    {         "rasterbin",         renderer::BufferVisualization::RasterBin },
    {        "shadingbin",        renderer::BufferVisualization::ShadingBin },
    {    "vsmmarkedpages",    renderer::BufferVisualization::VsmMarkedPages },
    {        "atmosphere",        renderer::BufferVisualization::Atmosphere },
};

/// @brief Parses a whole token as a number.
/// @tparam InValue `Float32`, `UInt32` or `Int32`.
/// @param[in] text Token.
/// @param[out] outValue Receives the number.
/// @return False when the token is not exactly one number.
template <typename InValue>
[[nodiscard]] bool parseValue(const gp::StringView text, InValue& outValue) noexcept
{
    const char* const end = text.data() + text.size();
    const std::from_chars_result result = std::from_chars(text.data(), end, outValue);
    return !text.isEmpty() && result.ec == std::errc{} && result.ptr == end;
}

/// @brief Parses `1/0`, `true/false` or `on/off`.
/// @param[in] text Token.
/// @param[out] outValue Receives the flag.
/// @return False for anything else.
template <>
[[nodiscard]] bool parseValue<bool>(const gp::StringView text, bool& outValue) noexcept
{
    if (text == "1" || text.equalsIgnoreCase("true") || text.equalsIgnoreCase("on"))
    {
        outValue = true;
        return true;
    }
    if (text == "0" || text.equalsIgnoreCase("false") || text.equalsIgnoreCase("off"))
    {
        outValue = false;
        return true;
    }
    return false;
}

/// @brief Parses three numbers.
/// @param[in] args Three tokens.
/// @param[out] outValue Receives them.
/// @return False when one is not a number.
[[nodiscard]] bool parseVector(const gp::StringView* const args, gp::math::Vector3<gp::Float32>& outValue) noexcept
{
    return parseValue(args[0], outValue.x) && parseValue(args[1], outValue.y) && parseValue(args[2], outValue.z);
}

/// @brief Outcome of `trySetField`.
enum class SetOutcome : gp::UInt8
{
    NotFound = 0u,   //<! No field of this table has that name.
    Invalid,         //<! The field exists but the value does not parse or is out of range (already reported).
    Applied          //<! The field holds the new value.
};

/// @brief Sets the field of `fields` named `name`.
/// @param[in] fields Table to search.
/// @param[in,out] settings Renderer settings.
/// @param[in] name Field name (case-insensitive).
/// @param[in] text Value token.
/// @return What happened.
template <typename InValue, gp::USize InCount>
[[nodiscard]] SetOutcome trySetField(
    const SettingField<InValue> (&fields)[InCount], DRS& settings, const gp::StringView name, const gp::StringView text
) noexcept
{
    for (const SettingField<InValue>& entry: fields)
    {
        if (!entry.name.equalsIgnoreCase(name))
        {
            continue;
        }
        InValue value{};
        LineBuffer message{};
        if (!parseValue(text, value) || value < entry.minValue || value > entry.maxValue)
        {
            writeError(
                gp::log::formatTo(
                    message,
                    "'{}' takes a value in [{}, {}], got '{}'.",
                    entry.name,
                    entry.minValue,
                    entry.maxValue,
                    text
                )
            );
            return SetOutcome::Invalid;
        }
        settings.*entry.field = value;
        writeOutput(gp::log::formatTo(message, "{} = {}", entry.name, value));
        return SetOutcome::Applied;
    }
    return SetOutcome::NotFound;
}

/// @brief Checks whether `text` contains `filter`, ignoring case.
/// @param[in] text Text to search.
/// @param[in] filter Substring; empty always matches.
/// @return True on a match.
[[nodiscard]] bool containsIgnoreCase(const gp::StringView text, const gp::StringView filter) noexcept
{
    for (gp::USize offset = 0u; offset + filter.size() <= text.size(); ++offset)
    {
        if (text.substr(offset, filter.size()).equalsIgnoreCase(filter))
        {
            return true;
        }
    }
    return false;
}

/// @brief Prints `name = value` for every field of `fields` whose name contains `filter` (case-insensitive).
/// @param[in] fields Table to print.
/// @param[in] settings Renderer settings.
/// @param[in] filter Substring to match; empty prints all.
template <typename InValue, gp::USize InCount>
void printFields(
    const SettingField<InValue> (&fields)[InCount], const DRS& settings, const gp::StringView filter
) noexcept
{
    for (const SettingField<InValue>& entry: fields)
    {
        if (containsIgnoreCase(entry.name, filter))
        {
            LineBuffer line{};
            writeOutput(gp::log::formatTo(line, "{} = {}", entry.name, settings.*entry.field));
        }
    }
}

/// @brief Runs one engine console line, printing its output.
/// @param[in,out] application Application owning the console.
/// @param[in] line Console line.
void runConsole(gp::Application& application, const gp::StringView line) noexcept
{
    gp::console::ConsoleOutputDelegate output = gp::console::ConsoleOutputDelegate::createLambda(
        [](const gp::StringView text) noexcept -> void
    {
        writeOutput(text);
    }
    );
    static_cast<void>(application.executeConsoleCommand(line, &output));
}

/// @brief Formats one outliner row: `#index  type  name  pos=(x, y, z)  scale=(x, y, z)`.
/// @param[in] world World holding the entity.
/// @param[in] entity Entity to describe.
/// @param[out] outLine Receives the row.
/// @return View of `outLine`.
gp::StringView formatEntityRow(const ecs::World& world, const ecs::Entity entity, LineBuffer& outLine) noexcept
{
    const char* type = "Node";
    if (world.has<engine::CameraComponent>(entity))
    {
        type = "Camera";
    }
    else if (const engine::LightComponent* const light = world.get<engine::LightComponent>(entity))
    {
        type = (light->type == renderer::GpuLightType::Directional) ? "DirectionalLight"
               : (light->type == renderer::GpuLightType::Spot)      ? "SpotLight"
                                                                    : "PointLight";
    }
    else if (world.has<engine::StaticMeshComponent>(entity))
    {
        type = "StaticMesh";
    }

    gp::math::Vector3<gp::Float32> position{};
    if (const engine::WorldTransform* const transform = world.get<engine::WorldTransform>(entity))
    {
        position = transform->worldFromLocal.getTranslation();
    }
    gp::math::Vector3<gp::Float32> scale{ 1.0f, 1.0f, 1.0f };
    if (const engine::LocalTransform* const local = world.get<engine::LocalTransform>(entity))
    {
        scale = { simd::vectorGetX(local->transform.scale),
                  simd::vectorGetY(local->transform.scale),
                  simd::vectorGetZ(local->transform.scale) };
    }
    const engine::NameComponent* const name = world.get<engine::NameComponent>(entity);
    const gp::Name label = (name != nullptr) ? name->name : gp::Name{};
    return gp::log::formatTo(
        outLine,
        "#{}  {}  \"{}\"  pos=({:.3f}, {:.3f}, {:.3f})  scale=({:.3f}, {:.3f}, {:.3f})",
        entity.index,
        type,
        label,
        static_cast<gp::Float64>(position.x),
        static_cast<gp::Float64>(position.y),
        static_cast<gp::Float64>(position.z),
        static_cast<gp::Float64>(scale.x),
        static_cast<gp::Float64>(scale.y),
        static_cast<gp::Float64>(scale.z)
    );
}

}   // namespace

gp::ConstVectorView<CliApplication::CommandEntry> CliApplication::getCommands() noexcept
{
    static const CommandEntry kCommands[] = {
        {             "help",   "",                                                                "Lists the commands.",&CliApplication::cmdHelp,false                                                                                                                                                                                        },
        {             "quit",                                "",                                      "Stops here (the end of the script quits too).",         &CliApplication::cmdQuit, false },
        {             "load",
         "<vfs uri of a .gltf>",                           "Cooks (when changed) and loads a scene; one per process.",
         &CliApplication::cmdLoad,
         true                                                                                                                                                                                 },
        {             "wait",                        "<frames>",                                                          "Renders that many frames.",         &CliApplication::cmdWait, false },
        {    "waitstreaming",
         "[maxFrames=600]",                  "Renders until no asset is loading or uploading; fails on timeout.",
         &CliApplication::cmdWaitStreaming,
         false                                                                                                                                                                                },
        {       "screenshot",
         "<name>", "Writes the last frame to <out>/<name>.png (renders one first if anything changed).",
         &CliApplication::cmdScreenshot,
         false                                                                                                                                                                                },
        {          "capture",
         "<name> [texture=SceneColorHDR]",             "Renders one frame and writes a linear HDR texture to <out>/<name>.pfm.",
         &CliApplication::cmdCapture,
         false                                                                                                                                                                                },
        {         "converge",
         "[threshold=0.01] [maxFrames=4096]",                    "Accumulates the path tracing reference until it stops changing.",
         &CliApplication::cmdConverge,
         false                                                                                                                                                                                },
        {          "ambient",
         "<scale>",    "Scales the sky light on surfaces (1: physical, 0: none); the visible sky stays.",
         &CliApplication::cmdAmbient,
         true                                                                                                                                                                                 },
        {              "set",               "<setting> <value>",                                          "Sets a renderer setting (see 'settings').",          &CliApplication::cmdSet,  true },
        {         "settings",                        "[filter]",                                                      "Prints the renderer settings.",     &CliApplication::cmdSettings, false },
        {             "view",
         "[mode]",              "Shows a buffer instead of the lit image; no argument lists the modes.",
         &CliApplication::cmdView,
         true                                                                                                                                                                                 },
        {          "inspect",
         "<texture>[@version] | off",                                 "Shows any RDG texture fullscreen (see 'textures').",
         &CliApplication::cmdInspect,
         true                                                                                                                                                                                 },
        {         "textures",                        "[filter]",                                          "Lists the RDG textures of the last frame.",     &CliApplication::cmdTextures, false },
        {        "materials",
         "",                               "Lists the compiled material shaders and their state.",
         &CliApplication::cmdMaterials,
         false                                                                                                                                                                                },
        {        "wireframe",                           "<0|1>",                                              "Rasterizes the geometry as wireframe.",    &CliApplication::cmdWireframe,  true },
        {           "camera",                                "",                                     "Prints the camera as commands that restore it.",       &CliApplication::cmdCamera, false },
        {       "camera.pos",                     "<x> <y> <z>",                                                                  "Moves the camera.",    &CliApplication::cmdCameraPos,  true },
        {       "camera.rot",
         "<pitch> <yaw>",                                     "Turns the camera (degrees, editor convention).",
         &CliApplication::cmdCameraRot,
         true                                                                                                                                                                                 },
        {    "camera.lookat",                     "<x> <y> <z>",                                                   "Turns the camera toward a point.", &CliApplication::cmdCameraLookAt,  true },
        {       "camera.fov",                       "<degrees>",                                                   "Sets the vertical field of view.",    &CliApplication::cmdCameraFov,  true },
        {  "camera.exposure",
         "auto | <ev100> | <f-stop> <shutter s> <iso>",                             "Meters the scene, or fixes the exposure of the camera.",
         &CliApplication::cmdCameraExposure,
         true                                                                                                                                                                                 },
        {          "display",
         "<sdr | pq>",         "Encodes screenshots for a standard display, or for HDR (BT.2020, ST 2084).",
         &CliApplication::cmdDisplay,
         true                                                                                                                                                                                 },
        {     "camera.frame",                                "",                                                "Frames the whole scene, as on load.",  &CliApplication::cmdCameraFrame,  true },
        {         "outliner",
         "[filter]",                                 "Lists the entities whose name contains the filter.",
         &CliApplication::cmdOutliner,
         false                                                                                                                                                                                },
        {           "entity",                   "<#index|name>",                                                                 "Prints one entity.",       &CliApplication::cmdEntity, false },
        {       "entity.pos",
         "<#index|name> <x> <y> <z>",                                          "Moves an entity (relative to its parent).",
         &CliApplication::cmdEntityPos,
         true                                                                                                                                                                                 },
        {       "entity.rot",
         "<#index|name> <pitch> <yaw> <roll>",                               "Rotates an entity (degrees, relative to its parent).",
         &CliApplication::cmdEntityRot,
         true                                                                                                                                                                                 },
        {     "entity.scale",
         "<#index|name> <s> | <x> <y> <z>",                                                                  "Scales an entity.",
         &CliApplication::cmdEntityScale,
         true                                                                                                                                                                                 },
        { "entity.intensity",
         "<#index|name> <value>",                         "Sets a light's intensity (candela or lux; 0 turns it off).",
         &CliApplication::cmdEntityIntensity,
         true                                                                                                                                                                                 },
        {           "select",
         "<#index|name> | none",                                    "Outlines an entity (needs useVisibilityBuffer).",
         &CliApplication::cmdSelect,
         true                                                                                                                                                                                 },
        {            "stats",
         "[rdg|ecs|vfs|streaming|dag|vsm|culling|gpuscene|app]",                                         "Prints statistics; no argument prints all.",
         &CliApplication::cmdStats,
         false                                                                                                                                                                                },
    };
    return gp::ConstVectorView<CommandEntry>(kCommands, sizeof(kCommands) / sizeof(kCommands[0]));
}

CommandResult CliApplication::cmdHelp(const gp::StringView*, gp::UInt32) noexcept
{
    for (const CommandEntry& entry: getCommands())
    {
        LineBuffer line{};
        writeOutput(gp::log::formatTo(line, "  {} {}\n      {}", entry.name, entry.usage, entry.summary));
    }
    writeOutput("Any other line goes to the engine console (cvars, vfs.Status, r.RDG.Dump, app.Stats...).");
    writeOutput("Lines starting with '#' are comments.");
    return CommandResult::Done;
}

CommandResult CliApplication::cmdQuit(const gp::StringView*, gp::UInt32) noexcept
{
    return CommandResult::Quit;
}

CommandResult CliApplication::cmdLoad(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount != 2u)
    {
        return CommandResult::Usage;
    }
    if (m_hasLoadedScene)
    {
        writeError("A scene is already loaded; start another gp-cli for the next one.");
        return CommandResult::Failed;
    }
    m_hasLoadedScene = true;
    ecs::Entity demoEntity{};
    gp::thread::JobSystem* const jobSystem = getJobSystem().isInitialized() ? &getJobSystem() : nullptr;
    const bool isLoaded = editor::loadCookedScene(args[1], m_engine, demoEntity, jobSystem);
    LineBuffer message{};
    // The editor falls back to a cube demo when the glTF does not cook; a test run must not pass on the demo.
    if (!isLoaded || demoEntity.isValid())
    {
        writeError(gp::log::formatTo(message, "Scene '{}' could not be cooked or loaded (see the log file).", args[1]));
        return CommandResult::Failed;
    }
    m_shouldFrameScene = true;
    writeOutput(gp::log::formatTo(message, "loaded {}", args[1]));
    return CommandResult::Done;
}

CommandResult CliApplication::cmdWait(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::UInt32 frameCount = 0u;
    if (argCount != 2u || !parseValue(args[1], frameCount))
    {
        return CommandResult::Usage;
    }
    return (m_yieldCount >= frameCount) ? CommandResult::Done : CommandResult::Yield;
}

CommandResult CliApplication::cmdWaitStreaming(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::UInt32 maxFrames = kDefaultStreamingTimeoutFrames;
    if (argCount > 2u || (argCount == 2u && !parseValue(args[1], maxFrames)))
    {
        return CommandResult::Usage;
    }
    const engine::RenderAssetStreamingStats& stats = m_engine.getAssets()->getStreamingStats();
    // Compiled materials count as streaming: until their shader compiles they render through the uber shader. So does
    // the switch that ray hits and surface cache cards evaluate them with.
    const renderer::MaterialShaderManager& materialShaders = m_engine.getResources()->getMaterialShaders();
    const bool isIdle = stats.loadingCount == 0u && stats.pendingUploadCount == 0u && stats.inFlightUploadCount == 0u &&
                        materialShaders.getNextPendingShader() == renderer::kInvalidMaterialShaderId &&
                        !materialShaders.isSwitchStale();
    LineBuffer message{};
    // At least one frame: a load only queues its requests.
    if (isIdle && m_yieldCount > 0u)
    {
        writeOutput(
            gp::log::formatTo(
                message,
                "streaming idle after {} frames ({} loaded, {} failed)",
                m_yieldCount,
                stats.loadedCount,
                stats.failedCount
            )
        );
        return CommandResult::Done;
    }
    if (m_yieldCount >= maxFrames)
    {
        writeError(
            gp::log::formatTo(
                message,
                "Streaming still busy after {} frames: {} loading, {} uploads pending, {} in flight.",
                maxFrames,
                stats.loadingCount,
                stats.pendingUploadCount,
                stats.inFlightUploadCount
            )
        );
        return CommandResult::Failed;
    }
    return CommandResult::Yield;
}

CommandResult CliApplication::cmdScreenshot(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount != 2u)
    {
        return CommandResult::Usage;
    }
    if (m_isCaptureStale)
    {
        return CommandResult::Yield;
    }
    gp::String path = m_outputDirectory;
    path.append("/");
    path.append(args[1]);
    if (!args[1].endsWith(".png"))
    {
        path.append(".png");
    }
    if (!writeScreenshot(path))
    {
        return CommandResult::Failed;
    }
    LineBuffer message{};
    writeOutput(gp::log::formatTo(message, "saved {} ({}x{})", path, m_width, m_height));
    return CommandResult::Done;
}

CommandResult CliApplication::cmdSet(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount != 3u)
    {
        return CommandResult::Usage;
    }
    DRS& settings = m_engine.getDeferredRenderer().getRendererSettings();
    SetOutcome outcome = trySetField(kBoolSettings, settings, args[1], args[2]);
    outcome = (outcome == SetOutcome::NotFound) ? trySetField(kFloatSettings, settings, args[1], args[2]) : outcome;
    outcome = (outcome == SetOutcome::NotFound) ? trySetField(kUIntSettings, settings, args[1], args[2]) : outcome;
    outcome = (outcome == SetOutcome::NotFound) ? trySetField(kIntSettings, settings, args[1], args[2]) : outcome;
    if (outcome == SetOutcome::NotFound)
    {
        LineBuffer message{};
        writeError(gp::log::formatTo(message, "No renderer setting '{}' (see 'settings').", args[1]));
    }
    return (outcome == SetOutcome::Applied) ? CommandResult::Done : CommandResult::Failed;
}

CommandResult CliApplication::cmdSettings(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount > 2u)
    {
        return CommandResult::Usage;
    }
    const gp::StringView filter = (argCount == 2u) ? args[1] : gp::StringView{};
    const DRS& settings = m_engine.getDeferredRenderer().getRendererSettings();
    printFields(kBoolSettings, settings, filter);
    printFields(kFloatSettings, settings, filter);
    printFields(kUIntSettings, settings, filter);
    printFields(kIntSettings, settings, filter);
    return CommandResult::Done;
}

CommandResult CliApplication::cmdView(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount > 2u)
    {
        return CommandResult::Usage;
    }
    for (const ViewMode& mode: kViewModes)
    {
        if (argCount == 1u)
        {
            writeOutput(mode.name);
        }
        else if (mode.name.equalsIgnoreCase(args[1]))
        {
            m_visualization = mode.mode;
            return CommandResult::Done;
        }
    }
    return (argCount == 1u) ? CommandResult::Done : CommandResult::Usage;
}

CommandResult CliApplication::cmdInspect(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount != 2u)
    {
        return CommandResult::Usage;
    }
    if (args[1].equalsIgnoreCase("off"))
    {
        m_inspectTexture = gp::Name{};
        m_inspectVersion = 0u;
        return CommandResult::Done;
    }
    const gp::USize at = args[1].find('@');
    gp::UInt32 version = 0u;
    if (at != gp::StringView::npos && !parseValue(args[1].substr(at + 1u), version))
    {
        return CommandResult::Usage;
    }
    m_inspectTexture = gp::Name(args[1].substr(0u, at));
    m_inspectVersion = version;
    return CommandResult::Done;
}

CommandResult CliApplication::cmdTextures(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount > 2u)
    {
        return CommandResult::Usage;
    }
    const gp::StringView filter = (argCount == 2u) ? args[1] : gp::StringView{};
    const rdg::RDGGraphSnapshot& snapshot = getRDGHost().getGraphSnapshot();
    gp::Vector<gp::Name> names{};
    for (const rdg::RDGSnapshotAccess& access: snapshot.accesses)
    {
        bool isKnown = access.resourceKind != rdg::RDGResourceKind::Texture;
        for (gp::USize i = 0u; i < names.size() && !isKnown; ++i)
        {
            isKnown = names[i] == access.resourceName;
        }
        if (!isKnown)
        {
            names.pushBack(access.resourceName);
            LineBuffer line{};
            const gp::StringView text = gp::log::formatTo(line, "{}", access.resourceName);
            if (containsIgnoreCase(text, filter))
            {
                writeOutput(text);
            }
        }
    }
    return CommandResult::Done;
}

CommandResult CliApplication::cmdMaterials(const gp::StringView*, const gp::UInt32 argCount) noexcept
{
    if (argCount != 1u)
    {
        return CommandResult::Usage;
    }
    const renderer::MaterialShaderManager& shaders = m_engine.getResources()->getMaterialShaders();
    const auto getStateName = [](const renderer::MaterialShaderState state) -> gp::StringView
    {
        return (state == renderer::MaterialShaderState::Ready)    ? "ready"
               : (state == renderer::MaterialShaderState::Failed) ? "failed"
                                                                  : "pending";
    };
    for (renderer::MaterialShaderId id = 1u; id <= shaders.getShaderCount(); ++id)
    {
        const renderer::MaterialShaderDesc* const desc = shaders.getDesc(id);
        LineBuffer line{};
        writeOutput(
            gp::log::formatTo(
                line,
                "#{} {:016x} {} vectors={} textures={}",
                id,
                desc->key.shaderHash,
                getStateName(shaders.getState(id)),
                desc->key.parameterVectorCount,
                desc->key.textureParameterCount
            )
        );
    }
    LineBuffer line{};
    writeOutput(
        gp::log::formatTo(
            line,
            "switch {} cases={} pathtrace={} cards={}",
            getStateName(shaders.getSwitchState()),
            shaders.getReadyCount(),
            shaders.getSwitchStages().pathTraceCS.isValid() ? "yes" : "no",
            shaders.getSwitchStages().cardCapturePS.isValid() ? "yes" : "no"
        )
    );
    return CommandResult::Done;
}

CommandResult CliApplication::cmdWireframe(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    return (argCount == 2u && parseValue(args[1], m_isWireframe)) ? CommandResult::Done : CommandResult::Usage;
}

CommandResult CliApplication::cmdCamera(const gp::StringView*, gp::UInt32) noexcept
{
    LineBuffer line{};
    writeOutput(
        gp::log::formatTo(
            line,
            "camera.pos {:.4f} {:.4f} {:.4f}",
            static_cast<gp::Float64>(m_camera.position.x),
            static_cast<gp::Float64>(m_camera.position.y),
            static_cast<gp::Float64>(m_camera.position.z)
        )
    );
    writeOutput(
        gp::log::formatTo(
            line,
            "camera.rot {:.4f} {:.4f}",
            static_cast<gp::Float64>(m_camera.pitch / kRadiansPerDegree),
            static_cast<gp::Float64>(m_camera.yaw / kRadiansPerDegree)
        )
    );
    writeOutput(gp::log::formatTo(line, "camera.fov {:.2f}", static_cast<gp::Float64>(m_camera.fovDegrees)));
    return CommandResult::Done;
}

CommandResult CliApplication::cmdCameraPos(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::math::Vector3<gp::Float32> position{};
    if (argCount != 4u || !parseVector(args + 1, position))
    {
        return CommandResult::Usage;
    }
    m_camera.position = position;
    m_shouldFrameScene = false;
    return CommandResult::Done;
}

CommandResult CliApplication::cmdCameraRot(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::Float32 pitch = 0.0f;
    gp::Float32 yaw = 0.0f;
    if (argCount != 3u || !parseValue(args[1], pitch) || !parseValue(args[2], yaw))
    {
        return CommandResult::Usage;
    }
    // Same limit as the editor: just under 85 degrees keeps the look-at basis away from the up axis.
    const gp::Float32 maxPitch = editor::ViewportCamera::kMaxPitch;
    m_camera.pitch = gp::math::clamp(pitch * kRadiansPerDegree, -maxPitch, maxPitch);
    m_camera.yaw = yaw * kRadiansPerDegree;
    m_shouldFrameScene = false;
    return CommandResult::Done;
}

CommandResult CliApplication::cmdCameraLookAt(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::math::Vector3<gp::Float32> target{};
    if (argCount != 4u || !parseVector(args + 1, target))
    {
        return CommandResult::Usage;
    }
    const gp::math::Vector3<gp::Float32> direction = (target - m_camera.position).getSafeNormal();
    if (direction.length() == 0.0f)
    {
        writeError("The look-at point is the camera position.");
        return CommandResult::Failed;
    }
    // Inverse of `ViewportCamera::getForward()`: (cos p sin y, sin p, cos p cos y).
    const gp::Float32 maxPitch = editor::ViewportCamera::kMaxPitch;
    m_camera.pitch = gp::math::clamp(std::asin(direction.y), -maxPitch, maxPitch);
    m_camera.yaw = std::atan2(direction.x, direction.z);
    m_shouldFrameScene = false;
    return CommandResult::Done;
}

CommandResult CliApplication::cmdCameraFov(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::Float32 degrees = 0.0f;
    if (argCount != 2u || !parseValue(args[1], degrees) || degrees < 1.0f || degrees > 179.0f)
    {
        return CommandResult::Usage;
    }
    m_camera.fovDegrees = degrees;
    return CommandResult::Done;
}

CommandResult CliApplication::cmdCameraExposure(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount == 2u && args[1] == gp::StringView("auto"))
    {
        m_exposureMode = renderer::ExposureMode::Auto;
        return CommandResult::Done;
    }
    gp::Float32 values[3]{};
    if (argCount != 2u && argCount != 4u)
    {
        return CommandResult::Usage;
    }
    for (gp::UInt32 i = 1u; i < argCount; ++i)
    {
        if (!parseValue(args[i], values[i - 1u]) || (argCount == 4u && values[i - 1u] <= 0.0f))
        {
            return CommandResult::Usage;
        }
    }
    m_manualEV100 = (argCount == 4u) ? renderer::computeEV100(values[0], values[1], values[2]) : values[0];
    m_exposureMode = renderer::ExposureMode::Manual;
    return CommandResult::Done;
}

CommandResult CliApplication::cmdDisplay(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount != 2u || (args[1] != gp::StringView("sdr") && args[1] != gp::StringView("pq")))
    {
        return CommandResult::Usage;
    }
    m_displayEncoding =
        (args[1] == gp::StringView("pq")) ? renderer::DisplayEncoding::Pq : renderer::DisplayEncoding::Srgb;
    return CommandResult::Done;
}

CommandResult CliApplication::cmdCameraFrame(const gp::StringView*, gp::UInt32) noexcept
{
    m_shouldFrameScene = true;
    return CommandResult::Done;
}

CommandResult CliApplication::cmdOutliner(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount > 2u)
    {
        return CommandResult::Usage;
    }
    const gp::StringView filter = (argCount == 2u) ? args[1] : gp::StringView{};
    ecs::World& world = m_engine.getScene().getWorld();
    gp::UInt32 shownCount = 0u;
    world.query<gp::ecs::With<const engine::LocalTransform>>().forEachChunk(
        [&world, &shownCount, filter](gp::ecs::ChunkView& chunk) -> void
    {
        const gp::ConstVectorView<gp::ecs::Entity> entities = chunk.getEntities();
        for (gp::UInt32 i = 0u; i < chunk.getCount(); ++i)
        {
            const engine::NameComponent* const name = world.get<engine::NameComponent>(entities[i]);
            LineBuffer nameText{};
            const gp::StringView label =
                (name != nullptr) ? gp::log::formatTo(nameText, "{}", name->name) : gp::StringView{};
            if (containsIgnoreCase(label, filter))
            {
                LineBuffer row{};
                writeOutput(formatEntityRow(world, entities[i], row));
                ++shownCount;
            }
        }
    }
    );
    LineBuffer line{};
    writeOutput(gp::log::formatTo(line, "{} entities", shownCount));
    return CommandResult::Done;
}

CommandResult CliApplication::cmdEntity(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    ecs::Entity entity{};
    if (argCount != 2u)
    {
        return CommandResult::Usage;
    }
    if (!findEntity(args[1], entity))
    {
        return CommandResult::Failed;
    }
    LineBuffer row{};
    writeOutput(formatEntityRow(m_engine.getScene().getWorld(), entity, row));
    return CommandResult::Done;
}

CommandResult CliApplication::cmdEntityPos(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::math::Vector3<gp::Float32> position{};
    if (argCount != 5u || !parseVector(args + 2, position))
    {
        return CommandResult::Usage;
    }
    ecs::Entity entity{};
    if (!findEntity(args[1], entity))
    {
        return CommandResult::Failed;
    }
    engine::LocalTransform* const local = m_engine.getScene().getWorld().getMutable<engine::LocalTransform>(entity);
    local->transform.translation = simd::vectorSet(position.x, position.y, position.z, 0.0f);
    return CommandResult::Done;
}

CommandResult CliApplication::cmdEntityRot(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::math::Vector3<gp::Float32> angles{};
    if (argCount != 5u || !parseVector(args + 2, angles))
    {
        return CommandResult::Usage;
    }
    ecs::Entity entity{};
    if (!findEntity(args[1], entity))
    {
        return CommandResult::Failed;
    }
    engine::LocalTransform* const local = m_engine.getScene().getWorld().getMutable<engine::LocalTransform>(entity);
    local->transform.rotation =
        simd::quatFromEuler(angles.x * kRadiansPerDegree, angles.y * kRadiansPerDegree, angles.z * kRadiansPerDegree);
    return CommandResult::Done;
}

CommandResult CliApplication::cmdEntityScale(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::math::Vector3<gp::Float32> scale{};
    const bool isUniform = argCount == 3u && parseValue(args[2], scale.x);
    if (!isUniform && (argCount != 5u || !parseVector(args + 2, scale)))
    {
        return CommandResult::Usage;
    }
    scale = isUniform ? gp::math::Vector3<gp::Float32>{ scale.x, scale.x, scale.x } : scale;
    ecs::Entity entity{};
    if (!findEntity(args[1], entity))
    {
        return CommandResult::Failed;
    }
    engine::LocalTransform* const local = m_engine.getScene().getWorld().getMutable<engine::LocalTransform>(entity);
    local->transform.scale = simd::vectorSet(scale.x, scale.y, scale.z, 0.0f);
    return CommandResult::Done;
}

CommandResult CliApplication::cmdEntityIntensity(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    gp::Float32 intensity = 0.0f;
    if (argCount != 3u || !parseValue(args[2], intensity) || !(intensity >= 0.0f))
    {
        return CommandResult::Usage;
    }
    ecs::Entity entity{};
    if (!findEntity(args[1], entity))
    {
        return CommandResult::Failed;
    }
    engine::LightComponent* const light = m_engine.getScene().getWorld().getMutable<engine::LightComponent>(entity);
    if (light == nullptr)
    {
        writeError("That entity is not a light.");
        return CommandResult::Failed;
    }
    light->intensity = intensity;
    return CommandResult::Done;
}

CommandResult CliApplication::cmdSelect(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount != 2u)
    {
        return CommandResult::Usage;
    }
    if (args[1].equalsIgnoreCase("none"))
    {
        m_selectedEntity = ecs::Entity{};
        return CommandResult::Done;
    }
    return findEntity(args[1], m_selectedEntity) ? CommandResult::Done : CommandResult::Failed;
}

CommandResult CliApplication::cmdStats(const gp::StringView* const args, const gp::UInt32 argCount) noexcept
{
    if (argCount > 2u)
    {
        return CommandResult::Usage;
    }
    const gp::StringView only = (argCount == 2u) ? args[1] : gp::StringView{};
    const auto wants = [only](const gp::StringView group) -> bool
    {
        return only.isEmpty() || only.equalsIgnoreCase(group);
    };
    if (!only.isEmpty() && !wants("rdg") && !wants("ecs") && !wants("vfs") && !wants("streaming") && !wants("dag") &&
        !wants("vsm") && !wants("culling") && !wants("gpuscene") && !wants("app"))
    {
        return CommandResult::Usage;
    }
    LineBuffer line{};

    if (wants("rdg"))
    {
        // Pass GPU times come from the latest frame the GPU finished, a few frames behind the pass list.
        const rdg::RDGGraphSnapshot& snapshot = getRDGHost().getGraphSnapshot();
        writeOutput(
            gp::log::formatTo(
                line,
                "[rdg] frame={} passes={}/{} live waves={} gpu={:.3f} ms",
                snapshot.frameIndex,
                snapshot.livePassCount,
                snapshot.passes.size(),
                snapshot.waveCount,
                static_cast<gp::Float64>(snapshot.gpuFrameSpanMilliseconds)
            )
        );
        for (gp::UInt32 i = 0u; i < snapshot.livePassCount; ++i)
        {
            const rdg::RDGSnapshotPass& pass = snapshot.passes[i];
            writeOutput(
                gp::log::formatTo(
                    line,
                    "  {:3} {} gpu={:.3f} ms barriers={}{}",
                    pass.compiledOrder,
                    pass.name,
                    static_cast<gp::Float64>(pass.gpuMilliseconds),
                    pass.barrierCount,
                    pass.isAsyncCompute ? " async" : ""
                )
            );
        }
    }
    if (wants("ecs"))
    {
        const ecs::World& world = m_engine.getScene().getWorld();
        gp::USize chunkCount = 0u;
        for (const gp::UniquePtr<ecs::Archetype>& archetype: world.getArchetypes())
        {
            chunkCount += archetype->getChunks().size();
        }
        writeOutput(
            gp::log::formatTo(
                line,
                "[ecs] entities={} archetypes={} chunks={}",
                world.getEntityCount(),
                world.getArchetypes().size(),
                chunkCount
            )
        );
        for (gp::USize i = 0u; i < world.getArchetypes().size(); ++i)
        {
            const ecs::Archetype& archetype = *world.getArchetypes()[i];
            if (archetype.getEntityCount() > 0u)
            {
                writeOutput(
                    gp::log::formatTo(
                        line,
                        "  archetype {:3} entities={} components={} chunks={}",
                        i,
                        archetype.getEntityCount(),
                        archetype.getColumnCount(),
                        archetype.getChunks().size()
                    )
                );
            }
        }
    }
    if (wants("vfs"))
    {
        writeOutput("[vfs]");
        runConsole(*this, "vfs.Status");
        runConsole(*this, "vfs.Mounts");
    }
    if (wants("streaming"))
    {
        const engine::RenderAssetStreamingStats& stats = m_engine.getAssets()->getStreamingStats();
        writeOutput(
            gp::log::formatTo(
                line,
                "[streaming] loaded={} loading={} unloaded={} failed={} uploadsPending={} uploadsInFlight={} " "residentBytes={} peakFrameUploadBytes={}",
                stats.loadedCount,
                stats.loadingCount,
                stats.unloadedCount,
                stats.failedCount,
                stats.pendingUploadCount,
                stats.inFlightUploadCount,
                stats.residentBytes,
                stats.peakFrameUploadBytes
            )
        );
        const UInt64 avgIoBytes = (stats.pageFetchedCount > 0u) ? (stats.pageIoBytesRead / stats.pageFetchedCount) : 0u;
        const UInt64 avgDecodedBytes =
            (stats.pageFetchedCount > 0u) ? (stats.pageDecodedBytes / stats.pageFetchedCount) : 0u;
        writeOutput(
            gp::log::formatTo(
                line,
                "[streaming.pages] reads={} pagesFetched={} coalescedPages={} ioBytes={} decodedBytes={} " "avgIoBytesPerPage={} avgDecodedBytesPerPage={}",
                stats.pageIoReadCount,
                stats.pageFetchedCount,
                stats.pageCoalescedCount,
                stats.pageIoBytesRead,
                stats.pageDecodedBytes,
                avgIoBytes,
                avgDecodedBytes
            )
        );
    }
    if (wants("dag"))
    {
        const renderer::ClusterDagLiveStats& dag = m_engine.getDeferredRenderer().getClusterDagStats();
        writeOutput(
            gp::log::formatTo(
                line,
                "[dag] active={} nodesVisited={} nodesHzbCulled={} groupsEval={} clustersSelected={} " "clustersCulled={} hwClusters={} swClusters={} visibleTriangles={}",
                dag.isActive ? 1u : 0u,
                dag.traverse.nodesVisited,
                dag.traverse.nodesHzbCulled,
                dag.traverse.groupsEvaluated,
                dag.traverse.clustersSelected,
                dag.traverse.clustersCulled,
                dag.hwClusters,
                dag.swClusters,
                dag.traverse.visibleTriangles
            )
        );
    }
    if (wants("vsm"))
    {
        const renderer::VsmPoolStats& vsm = m_engine.getDeferredRenderer().getVsmPoolStats();
        writeOutput(
            gp::log::formatTo(
                line,
                "[vsm] enabled={} maps={}/{} pages={}/{} free={} atlas={}x{}x{} marked={} hits={} dirty={} " "evictions={} vramBytes={}",
                vsm.isEnabled ? 1u : 0u,
                vsm.virtualMapCount,
                vsm.maxVirtualMaps,
                vsm.allocatedPhysicalPages,
                vsm.maxPhysicalPages,
                vsm.freePhysicalPages,
                vsm.atlasWidth,
                vsm.atlasHeight,
                vsm.arraySliceCount,
                vsm.markedPagesThisFrame,
                vsm.cachedHitsThisFrame,
                vsm.dirtyPagesThisFrame,
                vsm.evictionsThisFrame,
                vsm.vramBytes
            )
        );
    }
    if (wants("culling"))
    {
        const renderer::SpatialHashStats& sh = m_engine.getDeferredRenderer().getSpatialHashStats();
        writeOutput(
            gp::log::formatTo(
                line,
                "[culling.spatialhash] enabled={} instances={} hashed={} unhashed={} blocks={} cells={} " "staticChunks={} dynamicChunks={} lastUpdates={} fullRebuilds={} vsmPagesSkipped={}",
                sh.isEnabled ? 1u : 0u,
                sh.totalInstances,
                sh.hashedInstances,
                sh.unhashedInstances,
                sh.activeBlockCount,
                sh.activeCellCount,
                sh.staticChunkCount,
                sh.dynamicChunkCount,
                sh.lastIncrementalUpdates,
                sh.lastFullRebuilds,
                sh.lastQueryVsmPagesSkipped
            )
        );
    }
    if (wants("gpuscene"))
    {
        const renderer::GpuScenePayloadStats& payload = m_engine.getDeferredRenderer().getPayloadStats();
        writeOutput(
            gp::log::formatTo(
                line,
                "[gpuscene.payload] sparse={} reservedBytes={} committedBytes={} allocatedBytes={} usedExtentBytes={} " "fragmentationPct={} lastDefragBytes={}",
                payload.isSparse ? 1u : 0u,
                payload.reservedBytes,
                payload.committedBytes,
                payload.allocatedBytes,
                payload.usedExtentBytes,
                static_cast<UInt32>(payload.fragmentation * 100.0f + 0.5f),
                payload.lastDefragMovedBytes
            )
        );
        const renderer::ClusterRayTracingStats rtCuts = m_engine.getDeferredRenderer().getClusterRayTracingStats();
        writeOutput(
            gp::log::formatTo(
                line,
                "[rt.vg] readyMeshes={} builtMeshes={} builtPrimitives={} deferredMeshes={} residentPrimitives={} " "blasBytes={} clusterOpsMeshes={}",
                rtCuts.readyMeshCount,
                rtCuts.builtMeshesLastFrame,
                rtCuts.builtPrimitivesLastFrame,
                rtCuts.deferredMeshesLastFrame,
                rtCuts.residentPrimitives,
                rtCuts.blasBytes,
                rtCuts.clusterOpsMeshCount
            )
        );
        const renderer::SkinningStats& skinning = m_engine.getDeferredRenderer().getSkinningStats();
        writeOutput(
            gp::log::formatTo(
                line,
                "[skinning] posed={} refPose={} vertices={} bones={} blasBuilds={} blasRefits={} bytes={}",
                skinning.posedInstances,
                skinning.refPoseInstances,
                skinning.skinnedVertices,
                skinning.bones,
                skinning.blasBuilds,
                skinning.blasRefits,
                skinning.skinnedBytes
            )
        );
        const renderer::GpuResourceManager* const resources = m_engine.getResources();
        if (resources != nullptr)
        {
            UInt64 arenaReservedBytes = 0u;
            UInt64 arenaCommittedBytes = 0u;
            for (UInt32 i = 0u; i < renderer::kGeometryArenaCount; ++i)
            {
                const renderer::GeometryArena arena = static_cast<renderer::GeometryArena>(i);
                const rhi::resource::Buffer* const buffer = resources->getGeometryPool().getBuffer(arena);
                arenaReservedBytes += (buffer != nullptr) ? buffer->getSize() : 0u;
                arenaCommittedBytes += resources->getGeometryPool().getCommittedBytes(arena);
            }
            const renderer::PagePoolStats pages = resources->getPagePool().getStats();
            writeOutput(
                gp::log::formatTo(
                    line,
                    "[geometry.pool] arenaReservedBytes={} arenaCommittedBytes={} pageReservedBytes={} " "pageCommittedBytes={} pageUsedBytes={}",
                    arenaReservedBytes,
                    arenaCommittedBytes,
                    pages.totalVramBytes,
                    pages.committedVramBytes,
                    pages.usedVramBytes
                )
            );
        }
    }
    if (wants("app"))
    {
        writeOutput("[app]");
        runConsole(*this, "app.Stats");
        runConsole(*this, "jobs.Stats");
    }
    return CommandResult::Done;
}

}   // namespace gp::cli
