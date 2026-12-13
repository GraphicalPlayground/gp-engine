// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Exact software triangle rasterization, shared by `MicropolyRaster.hlsl` and its tests.
//
// Pipeline of one triangle:
//   1. `snapToSubpixel`       screen position (pixels) -> 16.8 fixed point (1/256 px), like hardware rasterizers.
//   2. `setupRasterTriangle`  pixel bounding box, culling, then the three edge functions **rebased to the center of the
//                             triangle's min pixel** and evaluated in int32, plus the depth plane.
//   3. `rasterizeTriangle`    walks the box (Rect) or only each row's covered span (Scanline), chosen once per wave.
//
// Why integers: in absolute 16.8 coordinates a 4K target needs 2^20 per axis, so an edge-function product needs ~2^40
// and a float (24-bit mantissa) rounds it: ties at shared edges stop being exact and pixels double-hit or crack.
// Rebasing to the min pixel bounds every operand by the triangle's own extent. With extent < 64 px (2^14 subpixels)
// every edge value stays below 2^30, so int32 math is exact at any resolution and each pixel center on a shared edge
// is owned by exactly one triangle (top-left rule).
//
// Contract with the includer: define, before including this file,
//   `void writeRasterTrianglePixel(uint2 pixel, float depth, uint payload)`
// It receives every covered pixel, its plane-equation depth, and the `payload` passed to `rasterizeTriangle`.

#pragma once

static const int kRasterSubpixelBits = 8;                                  // 16.8 fixed point.
static const int kRasterSubpixelsPerPixel = 1 << kRasterSubpixelBits;     // 256.
static const int kRasterTriangleMaxExtentPx = 64;                          // Larger triangles exceed exact int32 range.
static const int kRasterTriangleScanlineMinWidthPx = 4;                    // Wider boxes walk spans, not whole rows.
static const float kRasterSubpixelLimit = 268435456.0f;                    // 2^28: keeps vertex differences in int32.

/// One triangle ready to rasterize. Offsets `(i, j)` are relative to `minPixel`.
struct RasterTriangle
{
    int2 minPixel;        // First covered pixel candidate (inclusive, absolute).
    int2 maxPixel;        // Last covered pixel candidate (inclusive, absolute).
    int3 edgeAtMin;       // Edge functions at `minPixel`'s center, fill-rule biased: inside when all >= 0.
    int3 edgeStepX;       // Added to the edge functions per +1 column.
    int3 edgeStepY;       // Added to the edge functions per +1 row.
    float3 depthPlane;    // depth(i, j) = x + y * i + z * j.
    bool isValid;         // False when culled or when no pixel center can be covered.
};

/// Rounds a screen position (pixels, Y down) to the 1/256 px grid. Far-off positions are clamped to +-2^20 px.
int2 snapToSubpixel(float2 screenPos)
{
    const float2 scaled = screenPos * float(kRasterSubpixelsPerPixel);
    return int2(round(clamp(scaled, -kRasterSubpixelLimit, kRasterSubpixelLimit)));
}

/// Top-left rule for a triangle normalized to a positive signed area in Y-down space: left edges go up (`d.y < 0`)
/// and top edges go right (`d.y == 0 && d.x > 0`). A pixel center exactly on such an edge is inside.
bool isTopLeftEdge(int2 edge)
{
    return edge.y < 0 || (edge.y == 0 && edge.x > 0);
}

/// Edge function of `a -> b` at `p` (all rebased subpixels): positive on the inside of a positive-area triangle.
int evaluateEdgeFunction(int2 a, int2 b, int2 p)
{
    const int2 d = b - a;
    return d.x * (p.y - a.y) - d.y * (p.x - a.x);
}

/// Builds the raster state of one triangle.
/// `scissor`: `xy` first pixel, `zw` one past the last pixel. `v*`: snapped 16.8 positions (`snapToSubpixel`).
/// `depths`: per-vertex depth. `cullBackFace`: drop triangles with a positive signed area (clockwise on screen in
/// Y-down, i.e. back faces for counter-clockwise front faces).
RasterTriangle setupRasterTriangle(int4 scissor, int2 v0, int2 v1, int2 v2, float3 depths, bool cullBackFace)
{
    RasterTriangle tri;
    tri.isValid = false;
    tri.minPixel = int2(0, 0);
    tri.maxPixel = int2(-1, -1);
    tri.edgeAtMin = int3(0, 0, 0);
    tri.edgeStepX = int3(0, 0, 0);
    tri.edgeStepY = int3(0, 0, 0);
    tri.depthPlane = float3(0.0f, 0.0f, 0.0f);

    const int2 minSub = min(v0, min(v1, v2));
    const int2 maxSub = max(v0, max(v1, v2));
    if (any(maxSub - minSub >= kRasterTriangleMaxExtentPx * kRasterSubpixelsPerPixel))
    {
        return tri;
    }

    // Pixel `p` has its center at `p * 256 + 128`: keep centers in `[minSub, maxSub]` (arithmetic shift = floor).
    const int halfPixel = kRasterSubpixelsPerPixel / 2;
    tri.minPixel = max((minSub - halfPixel + (kRasterSubpixelsPerPixel - 1)) >> kRasterSubpixelBits, scissor.xy);
    tri.maxPixel = min((maxSub - halfPixel) >> kRasterSubpixelBits, scissor.zw - 1);
    if (any(tri.minPixel > tri.maxPixel))
    {
        return tri;
    }

    // Rebase to the min pixel's center: every operand below is bounded by the triangle's own extent.
    const int2 base = tri.minPixel * kRasterSubpixelsPerPixel + halfPixel;
    int2 p0 = v0 - base;
    int2 p1 = v1 - base;
    int2 p2 = v2 - base;
    float z0 = depths.x;
    float z1 = depths.y;
    float z2 = depths.z;

    const int area2 = evaluateEdgeFunction(p0, p1, p2);
    if (area2 == 0 || (cullBackFace && area2 > 0))
    {
        return tri;
    }
    // Normalize to a positive area so "inside" is uniformly `edge >= 0`.
    if (area2 < 0)
    {
        const int2 swapP = p1;
        p1 = p2;
        p2 = swapP;
        const float swapZ = z1;
        z1 = z2;
        z2 = swapZ;
    }

    // Edges (p1 -> p2), (p2 -> p0), (p0 -> p1), each evaluated at the origin (the min pixel's center).
    const int2 d0 = p2 - p1;
    const int2 d1 = p0 - p2;
    const int2 d2 = p1 - p0;
    tri.edgeAtMin = int3(
        evaluateEdgeFunction(p1, p2, int2(0, 0)) - (isTopLeftEdge(d0) ? 0 : 1),
        evaluateEdgeFunction(p2, p0, int2(0, 0)) - (isTopLeftEdge(d1) ? 0 : 1),
        evaluateEdgeFunction(p0, p1, int2(0, 0)) - (isTopLeftEdge(d2) ? 0 : 1)
    );
    tri.edgeStepX = -int3(d0.y, d1.y, d2.y) * kRasterSubpixelsPerPixel;
    tri.edgeStepY = int3(d0.x, d1.x, d2.x) * kRasterSubpixelsPerPixel;

    // Depth plane solved in rebased pixels (exact: 16.8 / 256), evaluated per pixel so no error accumulates.
    const float2 q0 = float2(p0) / float(kRasterSubpixelsPerPixel);
    const float2 q1 = float2(p1) / float(kRasterSubpixelsPerPixel);
    const float2 q2 = float2(p2) / float(kRasterSubpixelsPerPixel);
    const float2 e1 = q1 - q0;
    const float2 e2 = q2 - q0;
    const float invArea = 1.0f / (e1.x * e2.y - e1.y * e2.x);
    const float dzDx = ((z1 - z0) * e2.y - (z2 - z0) * e1.y) * invArea;
    const float dzDy = ((z2 - z0) * e1.x - (z1 - z0) * e2.x) * invArea;
    tri.depthPlane = float3(z0 - dzDx * q0.x - dzDy * q0.y, dzDx, dzDy);

    tri.isValid = true;
    return tri;
}

/// Depth of the pixel at offset `(i, j)` from `minPixel`, from the plane equation.
float evaluateRasterTriangleDepth(RasterTriangle tri, int2 offset)
{
    return tri.depthPlane.x + tri.depthPlane.y * float(offset.x) + tri.depthPlane.z * float(offset.y);
}

/// Columns `[x, y]` (offsets from `minPixel.x`) of a row that can hold covered pixels; `x > y` when none.
/// `rowEdges`: the edge functions at column 0 of the row. The crossings are found in float and widened by one
/// column on each side, so a rounding error never drops a pixel: the exact integer test still decides each pixel.
int2 getRasterTriangleRowSpan(RasterTriangle tri, int3 rowEdges)
{
    const int lastColumn = tri.maxPixel.x - tri.minPixel.x;
    float first = 0.0f;
    float last = float(lastColumn);
    [unroll]
    for (uint k = 0u; k < 3u; ++k)
    {
        const int step = tri.edgeStepX[k];
        if (step == 0)
        {
            if (rowEdges[k] < 0)
            {
                return int2(1, 0);   // A horizontal edge with the whole row outside it.
            }
            continue;
        }
        // Edge value at column i is `rowEdges[k] + i * step`; it crosses zero at `-rowEdges[k] / step`.
        const float crossing = -float(rowEdges[k]) / float(step);
        if (step > 0)
        {
            first = max(first, ceil(crossing));   // Opening edge: inside from the crossing on.
        }
        else
        {
            last = min(last, floor(crossing));    // Closing edge: inside up to the crossing.
        }
    }
    // An empty row comes out as `x > y`; `x` is capped so the caller's `x * edgeStepX` stays in range.
    return int2(clamp(int(first) - 1, 0, lastColumn + 1), min(int(last) + 1, lastColumn));
}

/// True when this wave should walk spans instead of whole boxes: any lane's box wider than 4 px.
/// Wave-uniform so every lane runs the same loop shape.
bool shouldRasterizeTriangleScanline(RasterTriangle tri)
{
    return WaveActiveAnyTrue(tri.maxPixel.x - tri.minPixel.x + 1 > kRasterTriangleScanlineMinWidthPx);
}

/// Writes every pixel of a valid triangle through `writeRasterTrianglePixel`.
/// `useScanline`: walk only each row's span (`getRasterTriangleRowSpan`) instead of the whole box row.
void rasterizeTriangleRows(RasterTriangle tri, bool useScanline, uint payload)
{
    const int lastColumn = tri.maxPixel.x - tri.minPixel.x;
    const int lastRow = tri.maxPixel.y - tri.minPixel.y;
    int3 rowEdges = tri.edgeAtMin;
    for (int j = 0; j <= lastRow; ++j)
    {
        const int2 span = useScanline ? getRasterTriangleRowSpan(tri, rowEdges) : int2(0, lastColumn);
        int3 edges = rowEdges + span.x * tri.edgeStepX;
        for (int i = span.x; i <= span.y; ++i)
        {
            if (all(edges >= 0))
            {
                const int2 offset = int2(i, j);
                writeRasterTrianglePixel(
                    uint2(tri.minPixel + offset), evaluateRasterTriangleDepth(tri, offset), payload
                );
            }
            edges += tri.edgeStepX;
        }
        rowEdges += tri.edgeStepY;
    }
}

/// Writes every pixel of a valid triangle, choosing Rect or Scanline once per wave.
void rasterizeTriangle(RasterTriangle tri, uint payload)
{
    rasterizeTriangleRows(tri, shouldRasterizeTriangleScanline(tri), payload);
}
