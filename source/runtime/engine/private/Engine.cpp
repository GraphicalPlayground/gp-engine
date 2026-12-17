// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "Engine.hpp"
#include "builder/RDGBuilder.hpp"
#include "deferred/RenderFrameInputs.hpp"
#include "execution/RDGHost.hpp"

namespace gp::engine
{

namespace
{

/// @brief Pass-registry feature publishing the frame inputs.
constexpr gp::StringView kSceneInputsFeature = "EngineSceneInputs";

/// @brief Pass-registry feature of the deferred renderer.
constexpr gp::StringView kDeferredFeature = "DeferredRenderer";

}   // namespace

Engine::Engine() noexcept
    : m_scene(m_renderScene)
{}

void Engine::initialize(
    rdg::RDGHost& host, const renderer::DeferredRendererShaders* const shaders, gp::thread::JobSystem* const jobSystem
) noexcept
{
    // The systems spread their chunk passes over the workers even when nothing is rendered.
    m_scene.setJobSystem(jobSystem);
    if (!host.isInitialized() || shaders == nullptr)
    {
        return;
    }
    m_resources = gp::makeUnique<renderer::GpuResourceManager>();
    m_assets = gp::makeUnique<RenderAssetBridge>(m_resources.get(), jobSystem);
    m_deferredRenderer.setGeometryPool(&m_resources->getGeometryPool());
    m_deferredRenderer.getRendererSettings().shaders = *shaders;
    // Callbacks run in registration order: the inputs must be on the blackboard before the deferred renderer.
    host.getPassRegistry().registerPass(rdg::RDGHost::makeFeatureId(kSceneInputsFeature), &publishFrameInputs, this);
    m_deferredRenderer.registerPasses(host, rdg::RDGHost::makeFeatureId(kDeferredFeature));
    m_isRegistered = true;
}

void Engine::shutdown(rdg::RDGHost& host) noexcept
{
    if (m_isRegistered && host.isInitialized())
    {
        const rdg::RDGFeatureId deferredFeature = rdg::RDGHost::makeFeatureId(kDeferredFeature);
        m_deferredRenderer.unregisterPasses(host, deferredFeature);
        static_cast<void>(host.getPassRegistry().unregisterFeature(deferredFeature));
        static_cast<void>(host.getPassRegistry().unregisterFeature(rdg::RDGHost::makeFeatureId(kSceneInputsFeature)));
    }
    m_isRegistered = false;
    m_deferredRenderer.setGeometryPool(nullptr);   // Frees the ray tracing cuts while the pool is alive.
    m_assets.reset();                              // Releases its resources while the manager is alive.
    m_resources.reset();
}

void Engine::update(const Float32 deltaSeconds) noexcept
{
    if (m_resources != nullptr)
    {
        m_resources->advanceFrame();
    }
    if (m_assets != nullptr)
    {
        m_assets->update();
    }
    m_renderScene.clearDirty();
    m_renderScene.beginFrame();

    const renderer::DeferredRendererSettings& settings = m_deferredRenderer.getRendererSettings();
    const Float32 aspectRatio = static_cast<Float32>(settings.renderWidth) /
                                static_cast<Float32>((settings.renderHeight > 0u) ? settings.renderHeight : 1u);
    m_scene.update(aspectRatio, m_view);
    m_view.deltaTime = deltaSeconds;
    m_view.timeSeconds += deltaSeconds;
    m_view.frameIndex = m_frameIndex++;
}

void Engine::publishFrameInputs(
    rdg::RDGBuilder& builder, [[maybe_unused]] const rdg::RDGTextureHandle backBuffer, void* const userData
) noexcept
{
    const Engine& engine = *static_cast<const Engine*>(userData);
    renderer::RenderFrameInputs& inputs = builder.getBlackboard().create<renderer::RenderFrameInputs>();
    inputs.scene = &engine.m_renderScene;
    inputs.resources = engine.m_resources.get();
    inputs.view = engine.m_view;
}

}   // namespace gp::engine
