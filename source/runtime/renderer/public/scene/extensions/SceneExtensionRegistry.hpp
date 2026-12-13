// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "RDGForward.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

class GpuResourceManager;
class GpuScene;
class ISceneExtension;
class RenderScene;
struct RenderView;

/// @brief Ordered, non-owning list of the scene extensions a renderer drives each frame.
/// @details The renderer owns one registry and forwards each frame hook to every registered extension, in registration
///          order, so an extension registered later can read what an earlier one published. The registry never owns
///          or deletes an extension: whoever registers one keeps it alive until it unregisters it (or the registry
///          dies).
/// @note Render thread only. Registration allocates; register at setup, not inside a frame.
class GP_RENDERER_API SceneExtensionRegistry final
{
public:
    /// @brief Appends `extension` to the frame list.
    /// @param[in] extension Extension to drive; must outlive its registration.
    /// @return True when added; false when it is already registered.
    [[nodiscard]] bool registerExtension(ISceneExtension& extension) noexcept;

    /// @brief Removes `extension` from the frame list, keeping the order of the others.
    /// @note Does not call `release()`: the owner decides what happens to the extension's resources.
    /// @param[in] extension Extension to stop driving.
    /// @return True when removed; false when it was not registered.
    [[nodiscard]] bool unregisterExtension(const ISceneExtension& extension) noexcept;

    /// @brief Checks whether `extension` is registered.
    /// @param[in] extension Extension to look up.
    /// @return True when it is in the frame list.
    [[nodiscard]] bool contains(const ISceneExtension& extension) const noexcept;

    /// @brief Returns the number of registered extensions.
    /// @return Extension count.
    [[nodiscard]] UInt32 getCount() const noexcept;

    /// @brief Calls `ISceneExtension::onSceneUpdate` on every extension, in registration order.
    /// @param[in] scene Host scene of the frame.
    /// @param[in] resources Meshes, materials and streaming managers the scene references.
    /// @param[in] gpuScene GPU Scene, already synchronized with `scene`.
    void
        onSceneUpdate(const RenderScene& scene, const GpuResourceManager& resources, const GpuScene& gpuScene) noexcept;

    /// @brief Calls `ISceneExtension::preRender` on every extension, in registration order.
    /// @param[in,out] builder Builder with an active graph.
    /// @param[in] views Views the frame renders.
    void preRender(gp::rdg::RDGBuilder& builder, gp::ConstVectorView<RenderView> views) noexcept;

    /// @brief Calls `ISceneExtension::postRender` on every extension, in registration order.
    /// @param[in,out] builder Builder with an active graph.
    void postRender(gp::rdg::RDGBuilder& builder) noexcept;

    /// @brief Calls `ISceneExtension::release` on every extension, in registration order.
    void release() noexcept;

private:
    /// @brief Registered extensions, in frame order.
    gp::Vector<ISceneExtension*> m_extensions{};
};

}   // namespace gp::renderer
