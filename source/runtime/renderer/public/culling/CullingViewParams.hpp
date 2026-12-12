// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

/// @brief Which pass of two-pass occlusion culling a cull dispatch belongs to.
/// @details The value is the `cullPass` word every culling shader reads (`0` / `1`).
enum class CullPass : UInt8
{
    Pass1 = 0u,   ///< Tests against the previous frame's Hi-Z; records what it occludes for Pass 2.
    Pass2 = 1u    ///< Re-tests only the Pass-1-occluded work against this frame's Pass-1 Hi-Z.
};

/// @brief The camera, viewport and Hi-Z one cull dispatch tests against.
/// @details Shared input of the instance, cluster and cluster-DAG constant builders, so each culling site states its
///          view once instead of passing a dozen loose arguments. Matrices are column-vector, Reverse-Z, unjittered.
struct CullingViewParams
{
public:
    math::Matrix4x4F viewProj{};      ///< View-projection culled against (the frozen camera's while culling is frozen).
    math::Matrix4x4F hzbViewProj{};   ///< View-projection the bound Hi-Z was built with.
    Float32 cameraPosition[3]{};      ///< World-space position of the culling camera.
    Float32 tanHalfFov{ 0.57735f };   ///< Tangent of half the vertical field of view (LOD projection).
    UInt32 viewportWidth{ 1u };       ///< Render width in pixels.
    UInt32 viewportHeight{ 1u };      ///< Render height in pixels.
    UInt32 hzbWidth{ 1u };            ///< Hi-Z mip-0 width in texels.
    UInt32 hzbHeight{ 1u };           ///< Hi-Z mip-0 height in texels.
    UInt32 hzbMipCount{ 1u };         ///< Hi-Z mip count.

    /// @brief Returns the coarsest Hi-Z mip a shader may sample.
    /// @return `hzbMipCount - 1`, or 0 for an empty pyramid.
    [[nodiscard]] constexpr UInt32 getHzbMaxMip() const noexcept
    {
        return (hzbMipCount > 0u) ? (hzbMipCount - 1u) : 0u;
    }
};

/// @brief Writes the six inward-facing frustum planes of a Reverse-Z view-projection into a GPU `float4[6]` array.
/// @details Plane order is `FrustumPlane` (Left, Right, Bottom, Top, Near, Far), each `(normal, distance)`, normalized.
///          The extraction itself is `Frustum::fromViewProjection`, which takes the row-vector SIMD form: the
///          transpose.
/// @note Pure CPU math: no allocation, no GPU state.
/// @param[in] viewProjection Column-vector view-projection.
/// @param[out] outPlanes Receives the planes.
GP_RENDERER_API void packFrustumPlanes(const math::Matrix4x4F& viewProjection, Float32 (&outPlanes)[6][4]) noexcept;

}   // namespace gp::renderer
