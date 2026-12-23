// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "StandaloneApplication.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"   // IWYU pragma: keep
#include "core/ResourceDeletionQueue.hpp"
#include "device/DeviceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "EditorLog.hpp"
#include "execution/RDGHost.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/geometry/primitives/Aabb.hpp"
#include "miscellaneous/CommandLine.hpp"
#include "scene/components/CameraComponent.hpp"
#include "scene/components/LightComponents.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/SceneInstantiator.hpp"
#include "window/IWindow.hpp"
#include "world/World.hpp"

namespace gp::standalone
{

namespace
{

/// @brief Scene loaded when no `-scene=<vfs uri>` argument is given.
constexpr gp::StringView kDefaultSceneUri = "game://models/2.0/DamagedHelmet/glTF/DamagedHelmet.gltf";

/// @brief Checks whether scene rendering is possible: an initialized, non-null Vulkan RHI (the only shader target).
/// @return True when shaders can be compiled and drawn.
[[nodiscard]] bool canRenderScene() noexcept
{
    const gp::rhi::DynamicRHI* const rhi = gp::rhi::getDynamicRHI();
    return gp::rhi::hasValidDynamicRHI() && gp::rhi::getRHIGlobals().isRHIInitialized &&
           !gp::rhi::getRHIGlobals().usingNullRHI && rhi != nullptr &&
           rhi->getInterfaceType() == gp::rhi::InterfaceType::Vulkan;
}

}   // namespace

bool StandaloneApplication::onInitialize() noexcept
{
    rdg::RDGHost& host = getRDGHost();
    if (!host.isInitialized() || !canRenderScene())
    {
        GP_LOG_ERROR(editor::LogEditor, "Standalone needs an active Vulkan RHI.");
        return false;
    }
    gp::thread::JobSystem* const jobSystem = getJobSystem().isInitialized() ? &getJobSystem() : nullptr;
    if (!m_shaders.initialize(host, getModuleManager(), jobSystem))
    {
        return false;
    }
    gp::thread::JobSystem* const engineJobSystem = getJobSystem().isInitialized() ? &getJobSystem() : nullptr;
    m_engine.initialize(host, &m_shaders.getDeferredShaders(), engineJobSystem);
    if (m_engine.getResources() == nullptr)
    {
        return false;
    }

    ecs::World& world = m_engine.getScene().getWorld();
    m_cameraEntity = world.create();
    world.add(m_cameraEntity, engine::LocalTransform{});
    world.add(m_cameraEntity, engine::WorldTransform{});
    world.add(m_cameraEntity, engine::CameraComponent{});

    // The sun's -Z axis is where its light travels: away from the sun.
    const ecs::Entity sun = world.create();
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

    // Cooked data only: the editor cooks the scene and writes the manifest the first time it opens it.
    const gp::StringView sceneUri = CommandLine::getValue("scene", kDefaultSceneUri);
    engine::RenderAssetBridge& assets = *m_engine.getAssets();
    if (!assets.loadManifest(engine::kCookedManifestUri) ||
        !engine::instantiateScene(asset::makeAssetId(sceneUri), assets, world))
    {
        GP_LOG_ERROR(
            editor::LogEditor,
            "Cooked scene '{}' not found; run the editor with -scene={} once to cook it. Rendering an empty world.",
            sceneUri,
            sceneUri
        );
    }
    m_shouldFrameScene = true;
    return true;
}

void StandaloneApplication::onUpdate([[maybe_unused]] const gp::time::FrameTimeStats& timeStats) noexcept
{
    if (getInput().wasScancodeJustPressed(gp::hal::input::Scancode::Escape))
    {
        requestQuit();
    }
}

void StandaloneApplication::onRender(const gp::time::FrameTimeStats& timeStats) noexcept
{
    if (m_engine.getResources() == nullptr)
    {
        return;
    }
    m_shaders.compilePendingMaterialShader(m_engine.getResources()->getMaterialShaders());
    if (const gp::hal::IWindow* const window = getMainWindow())
    {
        const gp::hal::Extent2D size = window->getFramebufferSize();
        if (size.width > 0u && size.height > 0u)
        {
            renderer::DeferredRendererSettings& settings = m_engine.getDeferredRenderer().getRendererSettings();
            settings.renderWidth = size.width;
            settings.renderHeight = size.height;
        }
    }
    const gp::Float32 delta = (timeStats.unscaledDeltaTime > 0.0001f && timeStats.unscaledDeltaTime < 0.1f)
                                  ? timeStats.unscaledDeltaTime
                                  : (1.0f / 60.0f);
    m_engine.update(delta);

    // World bounds exist once streamed meshes have retired and transforms ran; camera moves from the next frame on.
    if (!m_shouldFrameScene)
    {
        return;
    }
    const math::Aabb bounds = m_engine.getScene().computeMeshBounds(*m_engine.getResources());
    if (bounds.isEmpty())
    {
        return;
    }
    m_shouldFrameScene = false;
    const gp::math::Vector3<gp::Float32> center = bounds.getCenter();
    const gp::Float32 radius = gp::math::max(bounds.getExtent().length(), 0.01f);
    // A 3/4 view from twice the bounding radius: the whole scene fits the default 60-degree lens.
    const gp::math::Vector3<gp::Float32> eye =
        center + gp::math::Vector3<gp::Float32>{ 0.60f, 0.40f, 0.69f }.getSafeNormal() * (radius * 2.0f);
    ecs::World& world = m_engine.getScene().getWorld();
    if (engine::LocalTransform* const transform = world.getMutable<engine::LocalTransform>(m_cameraEntity))
    {
        *transform = engine::makeLookAtTransform(eye, center, gp::math::Vector3<gp::Float32>{ 0.0f, 1.0f, 0.0f });
    }
    if (engine::CameraComponent* const lens = world.getMutable<engine::CameraComponent>(m_cameraEntity))
    {
        lens->nearPlane = gp::math::max(radius * 0.01f, 0.01f);
        lens->farPlane = gp::math::max(radius * 8.0f, 100.0f);
    }
}

void StandaloneApplication::onShutdown() noexcept
{
    const bool isRHIAlive = gp::rhi::hasValidDynamicRHI() && gp::rhi::getRHIGlobals().isRHIInitialized;
    if (isRHIAlive)
    {
        gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
    }
    m_engine.shutdown(getRDGHost());
    m_shaders.shutdown();
    if (isRHIAlive)
    {
        gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        gp::rhi::resource::ResourceDeletionQueue::flushPendingDeletes(true);
    }
}

}   // namespace gp::standalone
