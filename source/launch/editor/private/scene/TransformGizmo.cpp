// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "scene/TransformGizmo.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Constants.hpp"
#include "scene/components/TransformComponents.hpp"
#include "scene/SandboxScene.hpp"
#include "templates/NumericLimits.hpp"
#include "world/World.hpp"
#include <cmath>

namespace gp::editor
{

namespace
{

using Vec3 = gp::math::Vector3<gp::Float32>;

/// @brief Arm length as a fraction of the half view height at the pivot depth: a constant on-screen size.
constexpr gp::Float32 kScreenFraction = 0.3f;

/// @brief Pick tolerance around a handle, as a fraction of the arm length.
constexpr gp::Float32 kPickRadius = 0.08f;

/// @brief Pickable span of an arrow / box handle along its axis, as fractions of the arm length.
constexpr gp::Float32 kPickStart = 0.2f;
constexpr gp::Float32 kPickEnd = 1.1f;

/// @brief Smallest scale factor a drag can reach (keeps the matrix invertible).
constexpr gp::Float32 kMinScaleFactor = 0.01f;

/// @brief Axis colors (X red, Y green, Z blue) and the hovered / dragged highlight.
constexpr gp::Float32 kAxisColors[3][4] = {
    { 0.90f, 0.20f, 0.20f, 1.0f },
    { 0.35f, 0.80f, 0.15f, 1.0f },
    { 0.20f, 0.40f, 0.95f, 1.0f }
};
constexpr gp::Float32 kHighlightColor[4] = { 1.0f, 0.85f, 0.10f, 1.0f };
constexpr gp::Float32 kCenterColor[4] = { 0.85f, 0.85f, 0.85f, 1.0f };

/// @brief Pivot, axes and on-screen size of the gizmo for one entity and view.
struct GizmoFrame
{
    Vec3 center{};
    Vec3 axes[3]{};
    gp::Float32 length{ 0.0f };
};

/// @brief Mouse ray in world space.
struct Ray
{
    Vec3 origin{};
    Vec3 direction{};
};

/// @brief Builds the gizmo frame: world axes, or the entity's own axes in scale mode.
/// @param[in] worldFromLocal Entity world matrix.
/// @param[in] mode Gizmo mode.
/// @param[in] view Camera.
/// @return The frame.
[[nodiscard]] GizmoFrame
    makeFrame(const gp::math::Matrix3x4F& worldFromLocal, const GizmoMode mode, const GizmoView& view) noexcept
{
    GizmoFrame frame{};
    frame.center = worldFromLocal.getTranslation();
    for (gp::Int32 axis = 0; axis < 3; ++axis)
    {
        Vec3 unit = Vec3::zero();
        unit[axis] = 1.0f;
        frame.axes[axis] =
            (mode == GizmoMode::Scale) ? worldFromLocal.getColumn(static_cast<gp::USize>(axis)).getSafeNormal() : unit;
        if (frame.axes[axis].isNearlyZero())
        {
            frame.axes[axis] = unit;
        }
    }
    const gp::Float32 depth = gp::math::max(Vec3::dot(frame.center - view.eye, view.forward), 0.05f);
    frame.length = depth * view.tanHalfFov * kScreenFraction;
    return frame;
}

/// @brief Builds the world-space ray through a viewport position.
/// @param[in] view Camera.
/// @param[in] u Horizontal position, `0` left to `1` right.
/// @param[in] v Vertical position, `0` top to `1` bottom.
/// @return The ray.
[[nodiscard]] Ray makeRay(const GizmoView& view, const gp::Float32 u, const gp::Float32 v) noexcept
{
    return Ray{ view.eye, view.getRayDirection(u, v) };
}

/// @brief Finds the point of an infinite axis line closest to the ray (in front of the eye).
/// @param[in] ray Mouse ray.
/// @param[in] origin Point on the axis.
/// @param[in] axis Unit axis direction.
/// @param[out] outParameter Signed distance along the axis from `origin` to the closest point.
/// @param[out] outDistance Distance between the ray and the axis at the closest points.
/// @return False when the ray is parallel to the axis or the closest point lies behind the eye.
[[nodiscard]] bool closestOnAxis(
    const Ray& ray, const Vec3& origin, const Vec3& axis, gp::Float32& outParameter, gp::Float32& outDistance
) noexcept
{
    // Closest points of two lines: minimize |(o + d t) - (c + a s)| with |d| = |a| = 1.
    const Vec3 offset = ray.origin - origin;
    const gp::Float32 b = Vec3::dot(ray.direction, axis);
    const gp::Float32 d = Vec3::dot(ray.direction, offset);
    const gp::Float32 e = Vec3::dot(axis, offset);
    const gp::Float32 denominator = 1.0f - b * b;
    if (denominator < 1.0e-6f)
    {
        return false;
    }
    const gp::Float32 t = (b * e - d) / denominator;
    if (t < 0.0f)
    {
        return false;
    }
    outParameter = (e - b * d) / denominator;
    outDistance = ((ray.origin + ray.direction * t) - (origin + axis * outParameter)).length();
    return true;
}

/// @brief Intersects the ray with the plane through `center` perpendicular to `axis`.
/// @param[in] ray Mouse ray.
/// @param[in] center Point on the plane.
/// @param[in] axis Unit plane normal.
/// @param[out] outPoint Hit point.
/// @param[out] outDistance Ray distance to the hit.
/// @return False when the ray is parallel to the plane or the hit lies behind the eye.
[[nodiscard]] bool
    hitPlane(const Ray& ray, const Vec3& center, const Vec3& axis, Vec3& outPoint, gp::Float32& outDistance) noexcept
{
    const gp::Float32 denominator = Vec3::dot(ray.direction, axis);
    if (gp::math::abs(denominator) < 1.0e-4f)
    {
        return false;
    }
    outDistance = Vec3::dot(center - ray.origin, axis) / denominator;
    outPoint = ray.origin + ray.direction * outDistance;
    return outDistance > 0.0f;
}

/// @brief Returns the handle under the ray.
/// @param[in] frame Gizmo frame.
/// @param[in] mode Gizmo mode (rings for rotation, arms otherwise).
/// @param[in] ray Mouse ray.
/// @return Axis index, or `-1`.
[[nodiscard]] gp::Int32 pickAxis(const GizmoFrame& frame, const GizmoMode mode, const Ray& ray) noexcept
{
    gp::Int32 picked = -1;
    gp::Float32 bestScore = gp::NumericLimits<gp::Float32>::max();
    for (gp::Int32 axis = 0; axis < 3; ++axis)
    {
        if (mode == GizmoMode::Rotate)
        {
            // Nearest ring along the ray wins, so the front half of a ring beats the back half of another.
            Vec3 point{};
            gp::Float32 rayDistance = 0.0f;
            if (hitPlane(ray, frame.center, frame.axes[axis], point, rayDistance) &&
                gp::math::abs((point - frame.center).length() - frame.length) < kPickRadius * frame.length &&
                rayDistance < bestScore)
            {
                bestScore = rayDistance;
                picked = axis;
            }
            continue;
        }
        gp::Float32 parameter = 0.0f;
        gp::Float32 distance = 0.0f;
        if (closestOnAxis(ray, frame.center, frame.axes[axis], parameter, distance) &&
            parameter > kPickStart * frame.length && parameter < kPickEnd * frame.length &&
            distance < kPickRadius * frame.length && distance < bestScore)
        {
            bestScore = distance;
            picked = axis;
        }
    }
    return picked;
}

/// @brief Writes a column-major world-from-model matrix from three scaled basis columns and a position.
/// @param[out] outDraw Draw receiving the matrix.
/// @param[in] x Model X column.
/// @param[in] y Model Y column.
/// @param[in] z Model Z column.
/// @param[in] position Model origin.
void setModel(GizmoDraw& outDraw, const Vec3& x, const Vec3& y, const Vec3& z, const Vec3& position) noexcept
{
    const Vec3* const columns[4] = { &x, &y, &z, &position };
    for (gp::Int32 column = 0; column < 4; ++column)
    {
        for (gp::Int32 row = 0; row < 3; ++row)
        {
            outDraw.worldFromModel[column * 4 + row] = (*columns[column])[row];
        }
        outDraw.worldFromModel[column * 4 + 3] = (column == 3) ? 1.0f : 0.0f;
    }
}

/// @brief Sets a draw's color.
/// @param[out] outDraw Draw receiving the color.
/// @param[in] color RGBA color.
void setColor(GizmoDraw& outDraw, const gp::Float32 (&color)[4]) noexcept
{
    for (gp::UInt32 channel = 0u; channel < 4u; ++channel)
    {
        outDraw.color[channel] = color[channel];
    }
}

}   // namespace

GizmoView GizmoView::fromCamera(const ViewportCamera& camera, const gp::UInt32 width, const gp::UInt32 height) noexcept
{
    GizmoView view{};
    if (width == 0u || height == 0u)
    {
        return view;
    }
    view.eye = camera.position;
    view.forward = camera.getForward();
    view.right = camera.getRight();
    view.up = Vec3::cross(view.right, view.forward);
    // Same lens `EditorApplication::buildSceneView()` gives the camera entity, so picks match the image.
    const gp::Float32 fovRadians =
        gp::math::clamp(camera.fovDegrees, 20.0f, 120.0f) * (gp::math::Constants<gp::Float32>::pi / 180.0f);
    view.tanHalfFov = std::tan(fovRadians * 0.5f);
    view.aspect = static_cast<gp::Float32>(width) / static_cast<gp::Float32>(height);
    return view;
}

Vec3 GizmoView::getRayDirection(const gp::Float32 u, const gp::Float32 v) const noexcept
{
    const gp::Float32 ndcX = u * 2.0f - 1.0f;
    const gp::Float32 ndcY = 1.0f - v * 2.0f;
    const Vec3 direction = forward + right * (ndcX * tanHalfFov * aspect) + up * (ndcY * tanHalfFov);
    return direction.getSafeNormal();
}

void TransformGizmo::update(
    gp::ecs::World& world,
    const gp::ecs::Entity entity,
    const GizmoView& view,
    const gp::Float32 mouseU,
    const gp::Float32 mouseV,
    const bool isMouseOverViewport,
    const bool wasPressed,
    const bool isDown
) noexcept
{
    if (isDragging() && (!isDown || !(entity == m_dragEntity)))
    {
        m_activeAxis = -1;
    }

    const gp::engine::WorldTransform* const worldTransform =
        entity.isValid() && world.isAlive(entity) ? world.get<gp::engine::WorldTransform>(entity) : nullptr;
    if (worldTransform == nullptr || world.get<gp::engine::LocalTransform>(entity) == nullptr || !view.isValid())
    {
        m_hoveredAxis = -1;
        m_activeAxis = -1;
        return;
    }

    const Ray ray = makeRay(view, mouseU, mouseV);
    if (!isDragging())
    {
        const GizmoFrame frame = makeFrame(worldTransform->worldFromLocal, m_mode, view);
        m_hoveredAxis = isMouseOverViewport ? pickAxis(frame, m_mode, ray) : -1;
        if (!wasPressed || m_hoveredAxis < 0)
        {
            return;
        }

        // Grab: remember where the drag started; every later frame is solved from this snapshot.
        const Vec3& axis = frame.axes[m_hoveredAxis];
        if (m_mode == GizmoMode::Rotate)
        {
            Vec3 point{};
            gp::Float32 rayDistance = 0.0f;
            if (!hitPlane(ray, frame.center, axis, point, rayDistance))
            {
                return;
            }
            m_startDirection = (point - frame.center).getSafeNormal();
        }
        else
        {
            gp::Float32 distance = 0.0f;
            if (!closestOnAxis(ray, frame.center, axis, m_startParameter, distance))
            {
                return;
            }
        }
        m_activeAxis = m_hoveredAxis;
        m_dragEntity = entity;
        m_dragAxis = axis;
        m_startWorld = worldTransform->worldFromLocal;
        m_parentFromWorld = gp::math::Matrix3x4F::identity();
        if (const gp::engine::Parent* const parent = world.get<gp::engine::Parent>(entity);
            parent != nullptr && parent->entity.isValid() && world.isAlive(parent->entity))
        {
            if (const gp::engine::WorldTransform* const parentWorld =
                    world.get<gp::engine::WorldTransform>(parent->entity))
            {
                m_parentFromWorld = parentWorld->worldFromLocal.inversed();
            }
        }
        return;
    }

    const Vec3 pivot = m_startWorld.getTranslation();
    gp::math::Matrix3x4F worldFromLocal = m_startWorld;
    if (m_mode == GizmoMode::Rotate)
    {
        Vec3 point{};
        gp::Float32 rayDistance = 0.0f;
        if (!hitPlane(ray, pivot, m_dragAxis, point, rayDistance))
        {
            return;
        }
        const Vec3 direction = (point - pivot).getSafeNormal();
        if (direction.isNearlyZero())
        {
            return;
        }
        // Signed angle from the grab direction to the current one, right-handed about the axis.
        const gp::Float32 angle = std::atan2(
            Vec3::dot(m_dragAxis, Vec3::cross(m_startDirection, direction)), Vec3::dot(m_startDirection, direction)
        );
        worldFromLocal = gp::math::Matrix3x4F::rotationAxis(m_dragAxis, angle) * m_startWorld;
        worldFromLocal.setTranslation(pivot);
    }
    else
    {
        gp::Float32 parameter = 0.0f;
        gp::Float32 distance = 0.0f;
        if (!closestOnAxis(ray, pivot, m_dragAxis, parameter, distance))
        {
            return;
        }
        if (m_mode == GizmoMode::Translate)
        {
            worldFromLocal.setTranslation(pivot + m_dragAxis * (parameter - m_startParameter));
        }
        else
        {
            Vec3 factors = Vec3::one();
            factors[m_activeAxis] = gp::math::max(parameter / m_startParameter, kMinScaleFactor);
            worldFromLocal = m_startWorld * gp::math::Matrix3x4F::scale(factors);
        }
    }

    if (gp::engine::LocalTransform* const local = world.getMutable<gp::engine::LocalTransform>(entity))
    {
        *local = gp::engine::makeLocalTransform(m_parentFromWorld * worldFromLocal);
    }
}

gp::UInt32 TransformGizmo::buildDraws(
    const gp::ecs::World& world, const gp::ecs::Entity entity, const GizmoView& view, GizmoDraw (&outDraws)[kMaxDraws]
) const noexcept
{
    const gp::engine::WorldTransform* const worldTransform =
        entity.isValid() && world.isAlive(entity) ? world.get<gp::engine::WorldTransform>(entity) : nullptr;
    if (worldTransform == nullptr || world.get<gp::engine::LocalTransform>(entity) == nullptr || !view.isValid())
    {
        return 0u;
    }

    const GizmoFrame frame = makeFrame(worldTransform->worldFromLocal, m_mode, view);
    const gp::Float32 length = frame.length;
    const gp::Int32 highlighted = isDragging() ? m_activeAxis : m_hoveredAxis;
    gp::UInt32 count = 0u;
    for (gp::Int32 axis = 0; axis < 3; ++axis)
    {
        // Two unit vectors perpendicular to the axis, for the handles' cross-section.
        const Vec3& a = frame.axes[axis];
        const Vec3 helper = (gp::math::abs(a.y) < 0.99f) ? Vec3(0.0f, 1.0f, 0.0f) : Vec3(1.0f, 0.0f, 0.0f);
        const Vec3 u = Vec3::cross(helper, a).getSafeNormal();
        const Vec3 v = Vec3::cross(a, u);
        const gp::Float32(&color)[4] = (axis == highlighted) ? kHighlightColor : kAxisColors[axis];

        if (m_mode == GizmoMode::Rotate)
        {
            GizmoDraw& ring = outDraws[count++];
            setModel(ring, u * length, v * length, a * length, frame.center);
            setColor(ring, color);
            ring.mesh = GizmoMesh::Torus;
            continue;
        }

        const gp::Float32 shaftLength = (m_mode == GizmoMode::Translate) ? 0.8f : 0.86f;
        GizmoDraw& shaft = outDraws[count++];
        setModel(
            shaft,
            u * (0.03f * length),
            v * (0.03f * length),
            a * (shaftLength * length),
            frame.center + a * (0.5f * shaftLength * length)
        );
        setColor(shaft, color);
        shaft.mesh = GizmoMesh::Cube;

        GizmoDraw& tip = outDraws[count++];
        if (m_mode == GizmoMode::Translate)
        {
            setModel(
                tip,
                u * (0.07f * length),
                v * (0.07f * length),
                a * (0.25f * length),
                frame.center + a * (0.8f * length)
            );
            tip.mesh = GizmoMesh::Cone;
        }
        else
        {
            setModel(
                tip,
                u * (0.12f * length),
                v * (0.12f * length),
                a * (0.12f * length),
                frame.center + a * (0.92f * length)
            );
            tip.mesh = GizmoMesh::Cube;
        }
        setColor(tip, color);
    }

    GizmoDraw& center = outDraws[count++];
    setModel(
        center,
        Vec3(0.1f * length, 0.0f, 0.0f),
        Vec3(0.0f, 0.1f * length, 0.0f),
        Vec3(0.0f, 0.0f, 0.1f * length),
        frame.center
    );
    setColor(center, kCenterColor);
    center.mesh = GizmoMesh::Cube;
    return count;
}

}   // namespace gp::editor
