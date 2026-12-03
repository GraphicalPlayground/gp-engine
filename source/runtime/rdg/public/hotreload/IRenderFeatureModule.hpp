// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "hashing/Fnv1a.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "modules/IModule.hpp"
#include "RDGForward.hpp"

namespace gp::rdg
{

/// @brief Module contract of a hot-reloadable render feature (the scene renderer or a plugin feature).
/// @details A feature is stateless toward the GPU: it contributes graph-building callbacks to `RDGHost`'s
///          `RDGPassRegistry` and keeps only handles (`ShaderAssetHandle`, `PipelineHandle`, `RDGPooledTextureHandle`)
///          into the host's persistent tables. Anything else it wants to survive a reload goes into a POD settings blob
///          that the host stores across the reload and hands back to the new instance.
///
///          `RDGHost::addFeatureModule()` / `reloadFeatureModule()` drive the lifecycle; a module is recognized without
///          RTTI through `getInterfaceTag() == kInterfaceTag`.
class IRenderFeatureModule : public gp::modules::IModule
{
public:
    /// @brief RTTI-free interface tag shared by every render feature module.
    static constexpr gp::UInt64 kInterfaceTag = gp::hashing::Fnv1a64::hash("gp::rdg::IRenderFeatureModule");

    /// @brief Downcasts `module` when it implements this interface.
    /// @param[in] module Loaded module, or `nullptr`.
    /// @return Feature module, or `nullptr` when `module` is null or another kind of module.
    [[nodiscard]] static IRenderFeatureModule* cast(gp::modules::IModule* const module) noexcept
    {
        return (module != nullptr && module->getInterfaceTag() == kInterfaceTag)
                   ? static_cast<IRenderFeatureModule*>(module)
                   : nullptr;
    }

    /// @copydoc gp::modules::IModule::getInterfaceTag()
    /// @note Final: the tag is how the host recognizes a feature module.
    [[nodiscard]] virtual gp::UInt64 getInterfaceTag() const noexcept override final
    {
        return kInterfaceTag;
    }

    /// @brief Contributes the feature's graph-building callbacks under `feature`.
    /// @param[in,out] host Persistent host (pass registry, shader registry, PSO cache, pools).
    /// @param[in] feature Identity to register callbacks under.
    virtual void registerPasses(RDGHost& host, RDGFeatureId feature) noexcept = 0;

    /// @brief Releases host-side objects the feature created (shaders, pipelines) before it goes away.
    /// @details The host removes the feature's callbacks itself after this call.
    /// @param[in,out] host Persistent host.
    /// @param[in] feature Identity the callbacks were registered under.
    virtual void unregisterPasses(RDGHost& host, RDGFeatureId feature) noexcept
    {
        static_cast<void>(host);
        static_cast<void>(feature);
    }

    /// @brief Returns the layout version of `getSettings()`; a restore only happens when versions match.
    /// @return Settings layout version.
    [[nodiscard]] virtual gp::UInt32 getSettingsVersion() const noexcept
    {
        return 0u;
    }

    /// @brief Returns the feature's POD settings blob (copied by the host before unload).
    /// @return Bytes valid until the module changes them; empty when the feature has no settings.
    [[nodiscard]] virtual gp::ConstVectorView<gp::UInt8> getSettings() const noexcept
    {
        return {};
    }

    /// @brief Restores a settings blob saved from a previous instance with the same version.
    /// @param[in] settings Saved bytes; only valid during the call.
    virtual void restoreSettings(const gp::ConstVectorView<gp::UInt8> settings) noexcept
    {
        static_cast<void>(settings);
    }
};

}   // namespace gp::rdg
