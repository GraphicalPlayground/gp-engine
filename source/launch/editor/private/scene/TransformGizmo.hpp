// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"   // IWYU pragma: keep
#include "EcsTypes.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "scene/EditorOverlayRenderer.hpp"

namespace gp::ecs
{

class World;

}   // namespace gp::ecs

namespace gp::editor
{

struct ViewportCamera;

/// @brief Transform the gizmo edits.
enum class GizmoMode : gp::UInt8
{
    Translate = 0,   ///< World-axis arrows; dragging slides the entity along the axis.
    Rotate,          ///< World-axis rings; dragging spins the entity around the axis, about its pivot.
    Scale            ///< Local-axis box handles; dragging scales the entity along its own axis.
};

/// @brief Camera snapshot the gizmo picks and sizes against: the same lens the deferred renderer projects with.
struct GizmoView
{
    /// @brief Builds the view of the editor viewport camera for a viewport of the given size.
    /// @param[in] camera Viewport camera (its lens matches `CameraComponent`, see `EditorApplication`).
    /// @param[in] width Viewport width in pixels.
    /// @param[in] height Viewport height in pixels.
    /// @return The view; `isValid()` is false for an empty viewport.
    [[nodiscard]] static GizmoView
        fromCamera(const ViewportCamera& camera, gp::UInt32 width, gp::UInt32 height) noexcept;

    /// @brief Returns the direction of the world-space ray from `eye` through a viewport position.
    /// @param[in] u Horizontal position, `0` left to `1` right.
    /// @param[in] v Vertical position, `0` top to `1` bottom.
    /// @return Unit direction.
    [[nodiscard]] gp::math::Vector3<gp::Float32> getRayDirection(gp::Float32 u, gp::Float32 v) const noexcept;

    /// @brief Checks whether the view can project (non-empty viewport).
    /// @return True when `aspect` is positive.
    [[nodiscard]] bool isValid() const noexcept
    {
        return aspect > 0.0f;
    }

    gp::math::Vector3<gp::Float32> eye{};       ///< World-space eye position.
    gp::math::Vector3<gp::Float32> forward{};   ///< Unit view direction.
    gp::math::Vector3<gp::Float32> right{};     ///< Unit screen-right axis.
    gp::math::Vector3<gp::Float32> up{};        ///< Unit screen-up axis.
    gp::Float32 tanHalfFov{ 0.0f };             ///< `tan(verticalFov / 2)`.
    gp::Float32 aspect{ 0.0f };                 ///< Width over height.
};

/// @brief Interactive translate / rotate / scale gizmo for one ECS entity, as in UE5, Unity or Maya.
/// @details CPU-only: it picks its handles analytically against the mouse ray (ray-to-segment distance for arrows
///          and boxes, ray-to-plane hit for rings), turns a drag into a new world matrix computed from the matrix at
///          drag start (so no error accumulates), and writes it back as a `LocalTransform` relative to the parent.
///          It sizes itself to a constant fraction of the screen, and hands `EditorOverlayRenderer` its handle meshes.
/// @note Main thread only.
class TransformGizmo
{
public:
    /// @brief Maximum number of handle draws `buildDraws()` emits.
    static constexpr gp::UInt32 kMaxDraws = 8u;

    /// @brief Hover-picks the handles and applies an ongoing drag to the entity's `LocalTransform`.
    /// @param[in,out] world World holding the entity (its `LocalTransform` is written while dragging).
    /// @param[in] entity Edited entity; needs `LocalTransform` and `WorldTransform`, or nothing happens.
    /// @param[in] view Camera the viewport image was rendered with.
    /// @param[in] mouseU Mouse position across the viewport image, `0` left to `1` right.
    /// @param[in] mouseV Mouse position down the viewport image, `0` top to `1` bottom.
    /// @param[in] isMouseOverViewport True when the viewport owns the mouse (hovering or dragging from it).
    /// @param[in] wasPressed True on the frame the left mouse button went down.
    /// @param[in] isDown True while the left mouse button is held.
    void update(
        gp::ecs::World& world,
        gp::ecs::Entity entity,
        const GizmoView& view,
        gp::Float32 mouseU,
        gp::Float32 mouseV,
        bool isMouseOverViewport,
        bool wasPressed,
        bool isDown
    ) noexcept;

    /// @brief Emits the handle meshes of the current mode at the entity's pivot.
    /// @param[in] world World holding the entity.
    /// @param[in] entity Edited entity.
    /// @param[in] view Camera of the frame being rendered (sizes the gizmo).
    /// @param[out] outDraws Receives the draws.
    /// @return Number of draws written (`0` when the entity has no transform).
    [[nodiscard]] gp::UInt32 buildDraws(
        const gp::ecs::World& world, gp::ecs::Entity entity, const GizmoView& view, GizmoDraw (&outDraws)[kMaxDraws]
    ) const noexcept;

    /// @brief Switches the edited transform; ignored while dragging.
    /// @param[in] mode New mode.
    void setMode(const GizmoMode mode) noexcept
    {
        if (!isDragging())
        {
            m_mode = mode;
        }
    }

    /// @brief Returns the edited transform.
    /// @return Current mode.
    [[nodiscard]] GizmoMode getMode() const noexcept
    {
        return m_mode;
    }

    /// @brief Checks whether a handle is being dragged (the camera must then ignore the mouse).
    /// @return True between the press on a handle and the button release.
    [[nodiscard]] bool isDragging() const noexcept
    {
        return m_activeAxis >= 0;
    }

private:
    /// @brief Axis under the mouse (`-1` for none).
    gp::Int32 m_hoveredAxis{ -1 };

    /// @brief Axis being dragged (`-1` for none).
    gp::Int32 m_activeAxis{ -1 };

    /// @brief Edited transform.
    GizmoMode m_mode{ GizmoMode::Translate };

    /// @brief Entity being dragged (selection changes end the drag).
    gp::ecs::Entity m_dragEntity{};

    /// @brief World-from-local matrix of the entity at drag start.
    gp::math::Matrix3x4F m_startWorld{ gp::math::Matrix3x4F::identity() };

    /// @brief Parent-from-world matrix at drag start (identity for a root).
    gp::math::Matrix3x4F m_parentFromWorld{ gp::math::Matrix3x4F::identity() };

    /// @brief Unit world-space direction of the dragged axis.
    gp::math::Vector3<gp::Float32> m_dragAxis{};

    /// @brief Unit pivot-to-ring vector at drag start (rotation).
    gp::math::Vector3<gp::Float32> m_startDirection{};

    /// @brief Distance along the axis at drag start (translation, scale).
    gp::Float32 m_startParameter{ 0.0f };
};

}   // namespace gp::editor
