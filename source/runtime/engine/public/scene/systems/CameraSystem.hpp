// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "EngineForward.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "query/Query.hpp"

namespace gp::renderer
{
struct RenderView;
}   // namespace gp::renderer

namespace gp::ecs
{
class World;
}   // namespace gp::ecs

namespace gp::engine
{

/// @brief Fills the camera part of a `renderer::RenderView` from the camera entity.
/// @details Writes the view and projection matrices, the eye position, the clip planes and last frame's
///          clip-from-world (for motion vectors). Exposure, debug and frame fields are left to the caller.
/// @note shortcut: the first `CameraComponent` found is the active one; add an active-camera marker when a scene
///       holds several cameras.
class GP_ENGINE_API CameraSystem final
{
public:
    /// @brief Builds the system's cached query.
    /// @param[in,out] world World to read; must outlive the system.
    explicit CameraSystem(ecs::World& world) noexcept;

    /// @brief Writes the active camera into `outView`.
    /// @param[in] aspectRatio Viewport width over height.
    /// @param[in,out] outView View whose camera fields are overwritten; other fields are kept.
    /// @return False when the world holds no camera (`outView` untouched).
    bool update(const Float32 aspectRatio, renderer::RenderView& outView) noexcept;

private:
    ecs::Query m_cameras;                     //<! `CameraComponent` + `WorldTransform`.
    math::Matrix4x4F m_prevClipFromWorld{};   //<! Last update's clip-from-world.
    bool m_hasPrevClipFromWorld{ false };     //<! False before the first update with a camera.
};

}   // namespace gp::engine
