// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "hotreload/IRenderFeatureModule.hpp"
#include "RDGForward.hpp"
#include "RDGHandle.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

/// @brief POD configuration of `DeferredRenderer`, carried across hot-reloads by `RDGHost`.
struct DeferredRendererSettings
{
    /// @brief Internal render width in pixels (the tonemap pass scales into the backbuffer).
    gp::UInt32 renderWidth{ 1280u };

    /// @brief Internal render height in pixels.
    gp::UInt32 renderHeight{ 720u };
};

/// @brief Classic deferred shading pipeline, contributed to `RDGHost` as a hot-reloadable render feature.
/// @details Adds one graph per frame:
///
///          | Pass               | Queue          | Reads                         | Writes                    |
///          | :----------------- | :------------- | :---------------------------- | :------------------------ |
///          | `DepthPrePass`     | Graphics       |                               | `SceneDepth` (DSV)        |
///          | `GBuffer`          | Graphics       | `SceneDepth` (DSV read)       | `GBufferA/B/C` (3 RTVs)   |
///          | `LightCull`        | Async compute  | `SceneDepth` (SRV)            | `LightGrid` (UAV)         |
///          | `DeferredLighting` | Graphics       | G-buffer, depth, light grid   | `SceneColorHDR` (UAV)     |
///          | `Tonemap`          | Graphics       | `SceneColorHDR` (SRV)         | backbuffer (RTV)          |
///
///          `LightCull` only depends on the depth pre-pass, so on a GPU with an async compute queue it overlaps the
///          G-buffer pass; RDG inserts the fork/join barriers. Every intermediate is transient and dies inside the
///          frame, so the aliasing solver can pack them. The tonemap writes the blackboard's `SceneViewOutput` target
///          when a host published one, else the backbuffer; headless (neither), it writes a transient `SceneColorLDR`
///          kept alive with `NeverCull`. `SceneTextures` (depth + final color) is published for passes composited
///          later.
/// @note The passes record clears in place of shading until the shader pipeline lands; the graph shape, the resource
///       states and the barriers are the production ones.
class GP_RENDERER_API DeferredRenderer final : public gp::rdg::IRenderFeatureModule
{
public:
    /// @brief Layout version of `DeferredRendererSettings`; bump it whenever the struct changes.
    static constexpr gp::UInt32 kSettingsVersion = 1u;

    /// @brief Number of passes added per frame.
    static constexpr gp::UInt32 kPassCount = 5u;

public:
    /// @brief Default constructor.
    DeferredRenderer() noexcept = default;

    /// @brief Virtual destructor.
    virtual ~DeferredRenderer() noexcept override = default;

    DeferredRenderer(const DeferredRenderer&) = delete;
    DeferredRenderer& operator=(const DeferredRenderer&) = delete;
    DeferredRenderer(DeferredRenderer&&) = delete;
    DeferredRenderer& operator=(DeferredRenderer&&) = delete;

public:
    /// @copydoc gp::modules::IModule::supportsDynamicReloading()
    /// @note Always true: the renderer keeps no GPU state of its own, only POD settings the host persists.
    [[nodiscard]] virtual bool supportsDynamicReloading() const noexcept override;

    /// @copydoc gp::rdg::IRenderFeatureModule::registerPasses()
    virtual void registerPasses(gp::rdg::RDGHost& host, gp::rdg::RDGFeatureId feature) noexcept override;

    /// @copydoc gp::rdg::IRenderFeatureModule::getSettingsVersion()
    [[nodiscard]] virtual gp::UInt32 getSettingsVersion() const noexcept override;

    /// @copydoc gp::rdg::IRenderFeatureModule::getSettings()
    [[nodiscard]] virtual gp::ConstVectorView<gp::UInt8> getSettings() const noexcept override;

    /// @copydoc gp::rdg::IRenderFeatureModule::restoreSettings()
    /// @note Ignores a blob whose size does not match `DeferredRendererSettings`.
    virtual void restoreSettings(gp::ConstVectorView<gp::UInt8> settings) noexcept override;

    /// @brief Returns the mutable settings; changes apply from the next frame.
    /// @return Settings reference.
    [[nodiscard]] DeferredRendererSettings& getRendererSettings() noexcept
    {
        return m_settings;
    }

    /// @brief Adds the five deferred passes of one frame to `builder`.
    /// @param[in,out] builder Builder with an active graph.
    /// @param[in] backBuffer Imported swapchain backbuffer, or invalid when headless (`SceneViewOutput` overrides it).
    /// @param[in] userData The `DeferredRenderer` instance.
    static void buildGraph(gp::rdg::RDGBuilder& builder, gp::rdg::RDGTextureHandle backBuffer, void* userData) noexcept;

private:
    DeferredRendererSettings m_settings{};
};

}   // namespace gp::renderer
