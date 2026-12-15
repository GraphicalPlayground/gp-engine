// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file VsmClipmap.cpp
/// @brief Page-snapped directional clipmaps (`orthographicOffCenterReverseZLH`) and local spot/point VSM projections.

#include "shadows/vsm/VsmClipmap.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Constants.hpp"
#include "maths/base/FloatingPoint.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "shadows/vsm/VsmPagePool.hpp"
#include <cmath>

namespace gp::renderer
{

namespace
{

/// @brief Canonical left-handed cubemap face forward directions (`+X, -X, +Y, -Y, +Z, -Z`).
constexpr math::Vector3F kPointFaceDirs[kVsmPointLightFaceCount] = {
    {  1.0f,  0.0f,  0.0f },
    { -1.0f,  0.0f,  0.0f },
    {  0.0f,  1.0f,  0.0f },
    {  0.0f, -1.0f,  0.0f },
    {  0.0f,  0.0f,  1.0f },
    {  0.0f,  0.0f, -1.0f },
};

/// @brief Canonical left-handed cubemap face up vectors paired with `kPointFaceDirs`.
constexpr math::Vector3F kPointFaceUps[kVsmPointLightFaceCount] = {
    { 0.0f, 1.0f,  0.0f },
    { 0.0f, 1.0f,  0.0f },
    { 0.0f, 0.0f, -1.0f },
    { 0.0f, 0.0f,  1.0f },
    { 0.0f, 1.0f,  0.0f },
    { 0.0f, 1.0f,  0.0f },
};

/// @brief Chooses a stable world-up vector not parallel to `unitDir`.
/// @param[in] unitDir Normalized direction vector.
/// @return Unit up vector orthogonalizable against `unitDir`.
[[nodiscard]] math::Vector3F chooseLightUp(const math::Vector3F& unitDir) noexcept
{
    return (gp::math::abs(unitDir.y) > 0.98f) ? math::Vector3F{ 0.0f, 0.0f, 1.0f } : math::Vector3F{ 0.0f, 1.0f, 0.0f };
}

}   // namespace

VsmClipmapUpdateResult updateDirectionalClipmapLevel(
    const math::Vector3F& sunDirection,
    const math::Vector3F& cameraPosition,
    const UInt32 level,
    const Float32 baseHalfExtent,
    const UInt32 vsmId,
    VsmClipmapLevelState& ioState
) noexcept
{
    const Float32 sunLength = sunDirection.length();
    const math::Vector3F lightDir = (sunLength > 1e-6f) ? sunDirection / sunLength : math::Vector3F{ 0.0f, 1.0f, 0.0f };
    const math::Vector3F worldUp = chooseLightUp(lightDir);

    // Fixed light view centered at the world origin: camera motion never rotates or translates this basis.
    const math::Matrix4x4F lightView = math::Matrix4x4F::lookAtLH(math::Vector3F{ 0.0f }, lightDir, worldUp);

    const UInt32 clampedLevel = (level < kVsmMaxClipmapLevels) ? level : (kVsmMaxClipmapLevels - 1u);
    const Float32 halfExtent =
        ((baseHalfExtent > 0.5f) ? baseHalfExtent : 4.0f) * static_cast<Float32>(1u << clampedLevel);
    const Float32 pageWorldSize = (2.0f * halfExtent) / static_cast<Float32>(kVsmPageTableDim);

    // Transform camera into light space and snap XY to exact page multiples; quantize Z to coarse `halfExtent` slabs
    // so horizontal/moderate camera motion never shifts Reverse-Z depth encoding of cached interior pages.
    const math::Vector3F camLight = lightView.transformDirection(cameraPosition);
    const Int32 pageOriginX = static_cast<Int32>(gp::math::floor(camLight.x / pageWorldSize));
    const Int32 pageOriginY = static_cast<Int32>(gp::math::floor(camLight.y / pageWorldSize));
    const Int32 zSlabOrigin = static_cast<Int32>(gp::math::floor(camLight.z / halfExtent));

    const Float32 snappedCenterX = static_cast<Float32>(pageOriginX) * pageWorldSize;
    const Float32 snappedCenterY = static_cast<Float32>(pageOriginY) * pageWorldSize;
    const Float32 snappedCenterZ = static_cast<Float32>(zSlabOrigin) * halfExtent;
    const Float32 depthRange = halfExtent * 4.0f;

    const math::Matrix4x4F lightProjection = math::Matrix4x4F::orthographicOffCenterReverseZLH(
        snappedCenterX - halfExtent,
        snappedCenterX + halfExtent,
        snappedCenterY - halfExtent,
        snappedCenterY + halfExtent,
        snappedCenterZ + depthRange,
        snappedCenterZ - depthRange
    );

    const math::Vector3F snappedWorldCenter =
        lightView.transposed().transformDirection(math::Vector3F{ snappedCenterX, snappedCenterY, snappedCenterZ });

    VsmClipmapUpdateResult result{};
    rendercore::toGpuColumnMajor(lightProjection * lightView, result.projection.viewProj);
    result.projection.worldCenterExtent[0] = snappedWorldCenter.x;
    result.projection.worldCenterExtent[1] = snappedWorldCenter.y;
    result.projection.worldCenterExtent[2] = snappedWorldCenter.z;
    result.projection.worldCenterExtent[3] = halfExtent;
    result.projection.pageTableOffset = vsmId * kVsmPagesPerMap;
    result.projection.clipmapLevel = clampedLevel;
    result.projection.lightType = VsmLightType::DirectionalClipmap;
    result.projection.lightId = 0u;

    const Float32 sunDot =
        ioState.sunDirection.x * lightDir.x + ioState.sunDirection.y * lightDir.y + ioState.sunDirection.z * lightDir.z;
    const bool sameBasis = ioState.isInitialized && (sunDot > 0.999999f) &&
                           (gp::math::abs(ioState.halfExtent - halfExtent) < 1e-4f) &&
                           (ioState.zSlabOrigin == zSlabOrigin);

    if (sameBasis)
    {
        result.deltaPageX = pageOriginX - ioState.pageOriginX;
        result.deltaPageY = pageOriginY - ioState.pageOriginY;
        const Int32 dim = static_cast<Int32>(kVsmPageTableDim);
        result.requiresFullInvalidation =
            (gp::math::abs(result.deltaPageX) >= dim) || (gp::math::abs(result.deltaPageY) >= dim);
    }
    else
    {
        result.deltaPageX = 0;
        result.deltaPageY = 0;
        result.requiresFullInvalidation = true;
    }

    ioState.sunDirection = lightDir;
    ioState.halfExtent = halfExtent;
    ioState.pageOriginX = pageOriginX;
    ioState.pageOriginY = pageOriginY;
    ioState.zSlabOrigin = zSlabOrigin;
    ioState.isInitialized = true;
    return result;
}

VsmProjectionData buildSpotLightVsmProjection(
    const GpuLight& light, const UInt32 lightId, const UInt32 vsmId, const Float32 nearPlane
) noexcept
{
    const math::Vector3F pos{ light.position[0], light.position[1], light.position[2] };
    const math::Vector3F rawDir{ light.direction[0], light.direction[1], light.direction[2] };
    const Float32 dirLen = rawDir.length();
    const math::Vector3F dir = (dirLen > 1e-6f) ? (rawDir / dirLen) : math::Vector3F{ 0.0f, -1.0f, 0.0f };
    const math::Vector3F up = chooseLightUp(dir);

    const Float32 farZ = gp::math::max(light.range, 0.25f);
    const Float32 clampedNear = gp::math::clamp(nearPlane, 0.01f, farZ * 0.1f);
    const Float32 clampedCos = gp::math::clamp(light.spotCosOuter, -0.99f, 0.999f);
    const Float32 fovY = gp::math::clamp(2.0f * std::acos(clampedCos), 0.05f, 3.05f);

    const math::Matrix4x4F lightView = math::Matrix4x4F::lookAtLH(pos, pos + dir, up);
    const math::Matrix4x4F lightProj = math::Matrix4x4F::perspectiveReverseZLH(fovY, 1.0f, clampedNear, farZ);

    VsmProjectionData proj{};
    rendercore::toGpuColumnMajor(lightProj * lightView, proj.viewProj);
    proj.worldCenterExtent[0] = pos.x;
    proj.worldCenterExtent[1] = pos.y;
    proj.worldCenterExtent[2] = pos.z;
    proj.worldCenterExtent[3] = farZ;
    proj.pageTableOffset = vsmId * kVsmPagesPerMap;
    proj.clipmapLevel = 0u;
    proj.lightType = VsmLightType::Spot;
    proj.lightId = lightId;
    return proj;
}

VsmProjectionData buildPointLightFaceVsmProjection(
    const GpuLight& light, const UInt32 faceIndex, const UInt32 lightId, const UInt32 vsmId, const Float32 nearPlane
) noexcept
{
    const UInt32 clampedFace = (faceIndex < kVsmPointLightFaceCount) ? faceIndex : 0u;
    const math::Vector3F pos{ light.position[0], light.position[1], light.position[2] };
    const Float32 farZ = gp::math::max(light.range, 0.25f);
    const Float32 clampedNear = gp::math::clamp(nearPlane, 0.01f, farZ * 0.1f);
    constexpr Float32 kHalfPi = gp::math::Constants<Float32>::pi * 0.5f;

    const math::Matrix4x4F lightView =
        math::Matrix4x4F::lookAtLH(pos, pos + kPointFaceDirs[clampedFace], kPointFaceUps[clampedFace]);
    const math::Matrix4x4F lightProj = math::Matrix4x4F::perspectiveReverseZLH(kHalfPi, 1.0f, clampedNear, farZ);

    VsmProjectionData proj{};
    rendercore::toGpuColumnMajor(lightProj * lightView, proj.viewProj);
    proj.worldCenterExtent[0] = pos.x;
    proj.worldCenterExtent[1] = pos.y;
    proj.worldCenterExtent[2] = pos.z;
    proj.worldCenterExtent[3] = farZ;
    proj.pageTableOffset = vsmId * kVsmPagesPerMap;
    proj.clipmapLevel = clampedFace;
    proj.lightType = VsmLightType::PointFace;
    proj.lightId = lightId;
    return proj;
}

VsmSceneLightAssignment updateVsmSceneLights(
    VsmPhysicalPagePool& pool,
    const math::Vector3F& sunDirection,
    const math::Vector3F& cameraPosition,
    const Float32 baseHalfExtent,
    const UInt32 clipmapCount,
    VsmClipmapLevelState* const clipmapStates,
    const gp::ConstVectorView<GpuLight> analyticLights
) noexcept
{
    VsmSceneLightAssignment assignment{};
    const UInt32 maxMaps = pool.getStats().maxVirtualMaps;
    if (maxMaps == 0u)
    {
        return assignment;
    }

    const UInt32 clampedClipmaps = gp::math::min(gp::math::min(clipmapCount, kVsmMaxClipmapLevels), maxMaps);
    UInt32 nextVsmId = 0u;

    for (UInt32 level = 0u; level < clampedClipmaps; ++level)
    {
        if (clipmapStates != nullptr)
        {
            const VsmClipmapUpdateResult update = updateDirectionalClipmapLevel(
                sunDirection, cameraPosition, level, baseHalfExtent, nextVsmId, clipmapStates[level]
            );
            if (update.requiresFullInvalidation)
            {
                static_cast<void>(pool.setVirtualMapProjection(nextVsmId, update.projection));
            }
            else if (update.deltaPageX != 0 || update.deltaPageY != 0)
            {
                static_cast<void>(
                    pool.scrollVirtualMapPages(nextVsmId, update.projection, update.deltaPageX, update.deltaPageY)
                );
            }
            else
            {
                static_cast<void>(pool.setVirtualMapProjection(nextVsmId, update.projection));
            }
        }
        else
        {
            const VsmProjectionData proj =
                buildDirectionalClipmapProjection(sunDirection, cameraPosition, level, baseHalfExtent, nextVsmId);
            static_cast<void>(pool.setVirtualMapProjection(nextVsmId, proj));
        }
        ++nextVsmId;
        ++assignment.clipmapCount;
    }

    // Assign local lights: 1 VSM per spot light, 6 VSMs per point light (up to pool capacity).
    for (USize i = 0u; i < analyticLights.size() && nextVsmId < maxMaps; ++i)
    {
        const GpuLight& light = analyticLights[i];
        const UInt32 lightId = static_cast<UInt32>(i);
        if (light.type == GpuLightType::Spot)
        {
            const VsmProjectionData spotProj = buildSpotLightVsmProjection(light, lightId, nextVsmId);
            static_cast<void>(pool.setVirtualMapProjection(nextVsmId, spotProj));
            ++nextVsmId;
            ++assignment.spotVsmCount;
        }
        else if (light.type == GpuLightType::Point)
        {
            if (nextVsmId + kVsmPointLightFaceCount > maxMaps)
            {
                continue;
            }
            for (UInt32 face = 0u; face < kVsmPointLightFaceCount; ++face)
            {
                const VsmProjectionData faceProj = buildPointLightFaceVsmProjection(light, face, lightId, nextVsmId);
                static_cast<void>(pool.setVirtualMapProjection(nextVsmId, faceProj));
                ++nextVsmId;
                ++assignment.pointFaceVsmCount;
            }
        }
    }

    assignment.totalVsmCount = nextVsmId;
    return assignment;
}

}   // namespace gp::renderer
