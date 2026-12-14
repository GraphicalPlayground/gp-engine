// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/lightgrid/LightGrid.hpp"
#include "maths/base/Arithmetic.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include <cmath>

namespace gp::renderer
{

namespace
{

/// @brief Returns whether the raster grid lists a light of this type (point and spot only).
/// @param[in] type Light shape.
/// @return True for point and spot lights.
[[nodiscard]] constexpr bool isLocalRasterLight(const GpuLightType type) noexcept
{
    return type == GpuLightType::Point || type == GpuLightType::Spot;
}

}   // namespace

RasterLightCounts countRasterLights(const gp::ConstVectorView<GpuLight> sceneLights) noexcept
{
    RasterLightCounts counts{};
    for (const GpuLight& light: sceneLights)
    {
        if (light.type == GpuLightType::Directional)
        {
            ++counts.directionalCount;
        }
        else if (isLocalRasterLight(light.type))
        {
            ++counts.localCount;
        }
    }
    return counts;
}

RasterLightCounts
    packRasterLights(const gp::ConstVectorView<GpuLight> sceneLights, gp::VectorView<GpuLight> outLights) noexcept
{
    const UInt32 capacity = static_cast<UInt32>(outLights.size());
    RasterLightCounts counts{};
    for (const GpuLight& light: sceneLights)
    {
        if (light.type == GpuLightType::Directional && counts.directionalCount < capacity)
        {
            outLights[counts.directionalCount] = light;
            ++counts.directionalCount;
        }
    }
    for (const GpuLight& light: sceneLights)
    {
        if (isLocalRasterLight(light.type) && counts.getTotal() < capacity)
        {
            outLights[counts.getTotal()] = light;
            ++counts.localCount;
        }
    }
    return counts;
}

UInt32 getLightGridCellCount(const UInt32 width, const UInt32 height) noexcept
{
    return gp::math::divideAndRoundUp(width, kLightGridTileSize) *
           gp::math::divideAndRoundUp(height, kLightGridTileSize) * kLightGridSliceCount;
}

UInt32 getLightGridIndexCapacity(const UInt32 cellCount) noexcept
{
    return cellCount * kLightGridAverageLightsPerCell;
}

LightGridParams makeLightGridParams(
    const UInt32 width,
    const UInt32 height,
    const Float32 nearPlane,
    const Float32 farPlane,
    const math::Matrix4x4F& viewProjection,
    const RasterLightCounts counts
) noexcept
{
    const Float32 safeNear = gp::math::max(nearPlane, 1e-4f);
    const Float32 safeFar = gp::math::max(farPlane, safeNear * 1.001f);
    const Float32 sliceScale = static_cast<Float32>(kLightGridSliceCount) / std::log2(safeFar / safeNear);

    LightGridParams params{};
    params.depthRow[0] = viewProjection.m30;
    params.depthRow[1] = viewProjection.m31;
    params.depthRow[2] = viewProjection.m32;
    params.depthRow[3] = viewProjection.m33;
    params.gridSize[0] = gp::math::divideAndRoundUp(width, kLightGridTileSize);
    params.gridSize[1] = gp::math::divideAndRoundUp(height, kLightGridTileSize);
    params.gridSize[2] = kLightGridSliceCount;
    params.gridSize[3] = kLightGridTileSize;
    params.zParams[0] = sliceScale;
    params.zParams[1] = -std::log2(safeNear) * sliceScale;
    params.zParams[2] = safeNear;
    params.zParams[3] = safeFar;
    const UInt32 cellCount = getLightGridCellCount(width, height);
    params.lights[0] = counts.directionalCount;
    params.lights[1] = counts.getTotal();
    params.lights[2] = getLightGridIndexCapacity(cellCount);
    params.lights[3] = cellCount;
    return params;
}

LightGridFrustum makeLightGridFrustum(
    const math::Matrix4x4F& inverseViewProjection,
    const Float32 (&cameraPosition)[3],
    const UInt32 width,
    const UInt32 height
) noexcept
{
    LightGridFrustum frustum{};
    rendercore::toGpuColumnMajor(inverseViewProjection, frustum.inverseViewProjection);
    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        frustum.cameraPosition[axis] = cameraPosition[axis];
    }
    frustum.targetSize[0] = static_cast<Float32>(width);
    frustum.targetSize[1] = static_cast<Float32>(height);
    return frustum;
}

UInt32 computeLightGridSlice(const LightGridParams& params, const Float32 viewDepth) noexcept
{
    const Float32 slice =
        std::floor(std::log2(gp::math::max(viewDepth, params.zParams[2])) * params.zParams[0] + params.zParams[1]);
    return static_cast<UInt32>(gp::math::clamp(slice, 0.0f, static_cast<Float32>(params.gridSize[2] - 1u)));
}

Float32 computeLightGridSliceDepth(const LightGridParams& params, const UInt32 slice) noexcept
{
    return std::exp2((static_cast<Float32>(slice) - params.zParams[1]) / params.zParams[0]);
}

UInt32 computeLightGridCellIndex(
    const LightGridParams& params, const UInt32 tileX, const UInt32 tileY, const UInt32 slice
) noexcept
{
    return (slice * params.gridSize[1] + tileY) * params.gridSize[0] + tileX;
}

UInt32 computeLightGridCellIndexAtPixel(
    const LightGridParams& params, const UInt32 pixelX, const UInt32 pixelY, const Float32 (&worldPosition)[3]
) noexcept
{
    const Float32 viewDepth = params.depthRow[0] * worldPosition[0] + params.depthRow[1] * worldPosition[1] +
                              params.depthRow[2] * worldPosition[2] + params.depthRow[3];
    const UInt32 tileX = gp::math::min(pixelX / params.gridSize[3], params.gridSize[0] - 1u);
    const UInt32 tileY = gp::math::min(pixelY / params.gridSize[3], params.gridSize[1] - 1u);
    return computeLightGridCellIndex(params, tileX, tileY, computeLightGridSlice(params, viewDepth));
}

LightGridCellBounds computeLightGridCellBounds(
    const LightGridParams& params,
    const LightGridFrustum& frustum,
    const UInt32 tileX,
    const UInt32 tileY,
    const UInt32 slice
) noexcept
{
    const Float32 depths[2] = { computeLightGridSliceDepth(params, slice),
                                computeLightGridSliceDepth(params, slice + 1u) };
    const Float32* const m = frustum.inverseViewProjection;
    const Float32* const eye = frustum.cameraPosition;

    LightGridCellBounds bounds{};
    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        bounds.minimum[axis] = 3.0e38f;
        bounds.maximum[axis] = -3.0e38f;
    }
    for (UInt32 corner = 0u; corner < 4u; ++corner)
    {
        const Float32 pixelX = static_cast<Float32>((tileX + (corner & 1u)) * params.gridSize[3]);
        const Float32 pixelY = static_cast<Float32>((tileY + (corner >> 1u)) * params.gridSize[3]);
        // `uvToNDC`: Vulkan's flipped viewport puts pixel row 0 at NDC y = +1.
        const Float32 ndc[4] = {
            pixelX / frustum.targetSize[0] * 2.0f - 1.0f, 1.0f - pixelY / frustum.targetSize[1] * 2.0f, 1.0f, 1.0f
        };
        Float32 h[4]{};
        for (UInt32 row = 0u; row < 4u; ++row)
        {
            for (UInt32 column = 0u; column < 4u; ++column)
            {
                h[row] += m[column * 4u + row] * ndc[column];
            }
        }
        for (const Float32 depth: depths)
        {
            for (UInt32 axis = 0u; axis < 3u; ++axis)
            {
                const Float32 cornerPos = eye[axis] + (h[axis] / h[3] - eye[axis]) * (depth * h[3]);
                bounds.minimum[axis] = gp::math::min(bounds.minimum[axis], cornerPos);
                bounds.maximum[axis] = gp::math::max(bounds.maximum[axis], cornerPos);
            }
        }
    }
    return bounds;
}

bool doesLightTouchCellBounds(const GpuLight& light, const LightGridCellBounds& bounds) noexcept
{
    if (!isLocalRasterLight(light.type))
    {
        return false;
    }
    Float32 distanceSquared = 0.0f;
    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        const Float32 closest = gp::math::clamp(light.position[axis], bounds.minimum[axis], bounds.maximum[axis]);
        const Float32 delta = light.position[axis] - closest;
        distanceSquared += delta * delta;
    }
    return distanceSquared <= light.range * light.range;
}

}   // namespace gp::renderer
