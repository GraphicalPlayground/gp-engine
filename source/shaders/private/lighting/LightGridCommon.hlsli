// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// 3D froxel light grid shared by the grid build (`LightGridBuild.hlsl`) and every shading pass that reads it.
// Mirrors `renderer/public/lighting/lightgrid/LightGrid.hpp` one function at a time; change both together.
//
// Layout:
//   - The view is cut into `gridSize.x * gridSize.y` screen tiles of `gridSize.w` pixels (tile row 0 is the top row of
//     pixels) and `gridSize.z` depth slices spaced exponentially between the near and far planes.
//   - `gLightGridCells[cell] = { firstIndex, count }` points into `gLightGridIndices`, which holds light indices into
//     the raster light buffer. Entry `cellCount` is a header: `{ requested indices, stored indices }`.
//   - The raster light buffer stores the directional lights first: `[0, lights.x)` light every pixel and never enter
//     the grid; `[lights.x, lights.y)` are the point and spot lights the grid lists.

#ifndef GP_LIGHT_GRID_COMMON_HLSLI
#define GP_LIGHT_GRID_COMMON_HLSLI

#include "/Engine/RenderCore/lighting/LightEvaluation.hlsli"
#include "/Engine/Shaders/private/deferred/DeferredCommon.hlsli"

/// Per-view light grid layout (64 bytes, mirrors `gp::renderer::LightGridParams`).
struct LightGridParams
{
    float4 depthRow;    // Row 3 of the unjittered view-projection: `dot(depthRow, float4(world, 1))` is view depth.
    uint4  gridSize;    // x, y: tiles along X and Y, z: depth slices, w: tile edge in pixels.
    float4 zParams;     // x: slice scale, y: slice bias, z: near plane, w: far plane.
    uint4  lights;      // x: directional lights (first local light), y: total lights, z: index capacity, w: cells.
};

/// What the grid build needs to rebuild cell corners in world space (96 bytes, mirrors `LightGridFrustum`).
struct LightGridFrustum
{
    float4x4 invViewProj;   // Inverse of the unjittered view-projection.
    float4   cameraPosition; // xyz: eye position.
    float4   targetSize;     // xy: render target size in pixels.
};

/// World-space axis-aligned box around one froxel.
struct LightGridCellBounds
{
    float3 minimum;
    float3 maximum;
};

// Depth slice holding a point at `viewDepth`: `floor(log2(z) * scale + bias)`, clamped to the grid.
uint computeLightGridSlice(LightGridParams grid, float viewDepth)
{
    const float slice = floor(log2(max(viewDepth, grid.zParams.z)) * grid.zParams.x + grid.zParams.y);
    return uint(clamp(slice, 0.0f, float(grid.gridSize.z - 1u)));
}

// View depth where `slice` starts: `near * (far / near)^(slice / sliceCount)`; `sliceCount` gives the far plane.
float computeLightGridSliceDepth(LightGridParams grid, uint slice)
{
    return exp2((float(slice) - grid.zParams.y) / grid.zParams.x);
}

// Flat index of the cell at tile `cell.xy` and slice `cell.z`.
uint computeLightGridCellIndex(LightGridParams grid, uint3 cell)
{
    return (cell.z * grid.gridSize.y + cell.y) * grid.gridSize.x + cell.x;
}

// Flat index of the cell holding a shaded point: its pixel picks the tile, its world position the slice.
uint computeLightGridCellIndexAtPixel(LightGridParams grid, uint2 pixel, float3 worldPos)
{
    const float viewDepth = dot(grid.depthRow, float4(worldPos, 1.0f));
    const uint3 cell = uint3(pixel / grid.gridSize.w, computeLightGridSlice(grid, viewDepth));
    return computeLightGridCellIndex(grid, min(cell, grid.gridSize.xyz - 1u));
}

// World-space box around one froxel: the 4 tile corners at the slice's near and far depth.
// A pixel ray through NDC depth 1 (reverse-Z near) gives `h = invViewProj * (ndc, 1, 1)`; its point `h.xyz / h.w` sits
// at view depth `1 / h.w`, so the point at view depth `z` is `eye + (h.xyz / h.w - eye) * z * h.w`.
LightGridCellBounds computeLightGridCellBounds(LightGridParams grid, LightGridFrustum frustum, uint3 cell)
{
    const float depths[2] = { computeLightGridSliceDepth(grid, cell.z), computeLightGridSliceDepth(grid, cell.z + 1u) };
    LightGridCellBounds bounds;
    bounds.minimum = float3(3.0e38f, 3.0e38f, 3.0e38f);
    bounds.maximum = float3(-3.0e38f, -3.0e38f, -3.0e38f);
    [unroll]
    for (uint corner = 0u; corner < 4u; ++corner)
    {
        const float2 pixel = float2(cell.x + (corner & 1u), cell.y + (corner >> 1u)) * float(grid.gridSize.w);
        const float2 ndc = uvToNDC(pixel / frustum.targetSize.xy);
        const float4 h = mul(frustum.invViewProj, float4(ndc, 1.0f, 1.0f));
        const float3 nearPoint = h.xyz / h.w;
        [unroll]
        for (uint side = 0u; side < 2u; ++side)
        {
            const float3 eye = frustum.cameraPosition.xyz;
            const float3 cornerPos = eye + (nearPoint - eye) * (depths[side] * h.w);
            bounds.minimum = min(bounds.minimum, cornerPos);
            bounds.maximum = max(bounds.maximum, cornerPos);
        }
    }
    return bounds;
}

// True when a point or spot light's range sphere overlaps the box. Directional and area lights never enter the grid.
// shortcut: spot lights are tested as full spheres (no cone test), upgrade to a cone-vs-box test when spot-heavy
// scenes show long cell lists.
bool doesLightTouchCellBounds(GpuLight light, LightGridCellBounds bounds)
{
    if (light.type != kLightTypePoint && light.type != kLightTypeSpot)
    {
        return false;
    }
    const float3 closest = clamp(light.position, bounds.minimum, bounds.maximum);
    const float3 delta = light.position - closest;
    return dot(delta, delta) <= light.range * light.range;
}

#endif   // GP_LIGHT_GRID_COMMON_HLSLI
