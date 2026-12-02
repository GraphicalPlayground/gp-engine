// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "hashing/Fnv1a.hpp"
#include "logging/LogMacros.hpp"
#include "modules/IModule.hpp"

/// @brief DLL export/import visibility macro for the hot-reloadable `renderer` runtime module.
#if GP_IS_MONOLITHIC
    #define GP_RENDERER_API
#else
    #if defined(GP_RENDERER_EXPORTS)
        #define GP_RENDERER_API GP_DLLEXPORT
    #else
        #define GP_RENDERER_API GP_DLLIMPORT
    #endif
#endif

namespace gp
{

/// @brief Built-in log category for high-level scene renderer pipelines and render feature modules.
GP_DECLARE_EXPORTED_LOG_CATEGORY_EXTERN(GP_RENDERER_API, LogRenderer);

}   // namespace gp

namespace gp::renderer
{

/// @brief Hot-reloadable runtime module lifecycle implementation for the high-level `renderer` subsystem.
/// @details Sits above persistent `gp::rdg` (`gp-rdg.dll`) so scene pipelines and feature passes can be reloaded at
///          runtime without disturbing resident GPU pools, shader registries, or cross-frame history textures.
class GP_RENDERER_API RendererModule final : public gp::modules::IModule
{
public:
    /// @brief RTTI-free 64-bit interface tag uniquely identifying `RendererModule`.
    static constexpr gp::UInt64 kInterfaceTag = gp::hashing::Fnv1a64::hash("gp::renderer::RendererModule");

public:
    /// @brief Default constructor.
    RendererModule() noexcept = default;

    /// @brief Virtual destructor.
    virtual ~RendererModule() noexcept override;

    RendererModule(const RendererModule&) = delete;
    RendererModule& operator=(const RendererModule&) = delete;
    RendererModule(RendererModule&&) = delete;
    RendererModule& operator=(RendererModule&&) = delete;

public:
    /// @copydoc gp::modules::IModule::onStartupModule()
    [[nodiscard]] virtual bool onStartupModule() noexcept override;

    /// @copydoc gp::modules::IModule::onShutdownModule()
    virtual void onShutdownModule() noexcept override;

    /// @copydoc gp::modules::IModule::supportsDynamicReloading()
    /// @note Returns `true` because `renderer` is designed to hot-reload cleanly above persistent `rdg`.
    [[nodiscard]] virtual bool supportsDynamicReloading() const noexcept override;

    /// @copydoc gp::modules::IModule::getInterfaceTag()
    [[nodiscard]] virtual gp::UInt64 getInterfaceTag() const noexcept override;

    /// @brief Queries whether this `RendererModule` instance is currently initialized.
    /// @return True after `onStartupModule()` succeeds and before `onShutdownModule()`, false otherwise.
    [[nodiscard]] bool isInitialized() const noexcept;

private:
    bool m_isInitialized{ false };
};

}   // namespace gp::renderer
