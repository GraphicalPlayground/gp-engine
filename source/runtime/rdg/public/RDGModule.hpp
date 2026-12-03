// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "hashing/Fnv1a.hpp"
#include "modules/IModule.hpp"
#include "RDGBase.hpp"

namespace gp::rdg
{

/// @brief Persistent host module lifecycle implementation for the Render Dependency Graph (`rdg`) subsystem.
/// @details Resides in the persistent host domain (`gp-rdg.dll`) below reloadable `renderer` and render feature
///          modules so GPU resource pools, shader/PSO registries, and cross-frame extracted resources survive live
///          renderer hot-reloads without leaking or dangling.
class GP_RDG_API RDGModule final : public gp::modules::IModule
{
public:
    /// @brief RTTI-free 64-bit interface tag uniquely identifying `RDGModule` through `IModule::getInterfaceTag()`.
    static constexpr gp::UInt64 kInterfaceTag = gp::hashing::Fnv1a64::hash("gp::rdg::RDGModule");

public:
    /// @brief Returns the currently started `RDGModule` singleton instance, or `nullptr` if not initialized.
    /// @return Pointer to the active `RDGModule` instance, or `nullptr`.
    [[nodiscard]] static RDGModule* get() noexcept;

public:
    /// @brief Default constructor.
    RDGModule() noexcept = default;

    /// @brief Virtual destructor shutting down the module if still initialized.
    virtual ~RDGModule() noexcept override;

    RDGModule(const RDGModule&) = delete;
    RDGModule& operator=(const RDGModule&) = delete;
    RDGModule(RDGModule&&) = delete;
    RDGModule& operator=(RDGModule&&) = delete;

public:
    /// @copydoc gp::modules::IModule::onStartupModule()
    [[nodiscard]] virtual bool onStartupModule() noexcept override;

    /// @copydoc gp::modules::IModule::onShutdownModule()
    virtual void onShutdownModule() noexcept override;

    /// @copydoc gp::modules::IModule::supportsDynamicReloading()
    /// @note Returns `false` because `rdg` owns persistent GPU pools and registries that must remain resident across
    ///       `renderer` and render-feature hot-reloads.
    [[nodiscard]] virtual bool supportsDynamicReloading() const noexcept override;

    /// @copydoc gp::modules::IModule::getInterfaceTag()
    [[nodiscard]] virtual gp::UInt64 getInterfaceTag() const noexcept override;

    /// @brief Queries whether this `RDGModule` instance is currently initialized and active.
    /// @return True after `onStartupModule()` succeeds and before `onShutdownModule()`, false otherwise.
    [[nodiscard]] bool isInitialized() const noexcept;

private:
    bool m_isInitialized{ false };
};

}   // namespace gp::rdg
