// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "sdf/MeshSdfCooker.hpp"
#include "AssetEnums.hpp"
#include "containers/maps/Map.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include <cmath>

namespace gp::cooker
{

namespace
{

using Vec3 = math::Vector3<Float32>;

/// @brief Voronoi feature region on a triangle where the closest point landed.
enum class ClosestFeature : UInt8
{
    VertexA = 0u,
    VertexB = 1u,
    VertexC = 2u,
    EdgeAB = 3u,
    EdgeBC = 4u,
    EdgeCA = 5u,
    Face = 6u
};

/// @brief Precomputed triangle data with bounding box and face normal for fast SDF queries.
struct SdfTriangle
{
    Vec3 a{};
    Vec3 b{};
    Vec3 c{};
    Vec3 faceNormal{};
    Vec3 boundsMin{};
    Vec3 boundsMax{};
    UInt32 i0{ 0u };
    UInt32 i1{ 0u };
    UInt32 i2{ 0u };
};

/// @brief Quantized spatial key for welding duplicate vertex positions (e.g. hard-edge cube corners) when accumulating
///        angle-weighted pseudonormals.
struct QuantizedPosKey
{
    Int32 x{ 0 };
    Int32 y{ 0 };
    Int32 z{ 0 };

    [[nodiscard]] bool operator==(const QuantizedPosKey& other) const noexcept
    {
        return x == other.x && y == other.y && z == other.z;
    }
};

struct QuantizedPosKeyHash
{
    [[nodiscard]] USize operator()(const QuantizedPosKey& k) const noexcept
    {
        const UInt64 h = (static_cast<UInt64>(static_cast<UInt32>(k.x)) * 73856093ULL) ^
                         (static_cast<UInt64>(static_cast<UInt32>(k.y)) * 19349663ULL) ^
                         (static_cast<UInt64>(static_cast<UInt32>(k.z)) * 83492791ULL);
        return static_cast<USize>(h);
    }
};

/// @brief Undirected edge key between two welded vertex IDs.
[[nodiscard]] constexpr UInt64 makeEdgeKey(const UInt32 u, const UInt32 v) noexcept
{
    const UInt32 lo = (u < v) ? u : v;
    const UInt32 hi = (u < v) ? v : u;
    return (static_cast<UInt64>(lo) << 32u) | static_cast<UInt64>(hi);
}

/// @brief Computes the squared distance from `p` to the AABB `[bMin, bMax]`.
[[nodiscard]] Float32 pointToAabbDistanceSq(const Vec3& p, const Vec3& bMin, const Vec3& bMax) noexcept
{
    const Float32 dx = (p.x < bMin.x) ? (bMin.x - p.x) : ((p.x > bMax.x) ? (p.x - bMax.x) : 0.0f);
    const Float32 dy = (p.y < bMin.y) ? (bMin.y - p.y) : ((p.y > bMax.y) ? (p.y - bMax.y) : 0.0f);
    const Float32 dz = (p.z < bMin.z) ? (bMin.z - p.z) : ((p.z > bMax.z) ? (p.z - bMax.z) : 0.0f);
    return dx * dx + dy * dy + dz * dz;
}

/// @brief Ericson closest point on triangle `(a, b, c)` to query point `p`, also reporting the Voronoi feature.
[[nodiscard]] Vec3 closestPointOnTriangle(
    const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c, ClosestFeature& outFeature
) noexcept
{
    const Vec3 ab = b - a;
    const Vec3 ac = c - a;
    const Vec3 ap = p - a;

    const Float32 d1 = ab.dot(ap);
    const Float32 d2 = ac.dot(ap);
    if (d1 <= 0.0f && d2 <= 0.0f)
    {
        outFeature = ClosestFeature::VertexA;
        return a;
    }

    const Vec3 bp = p - b;
    const Float32 d3 = ab.dot(bp);
    const Float32 d4 = ac.dot(bp);
    if (d3 >= 0.0f && d4 <= d3)
    {
        outFeature = ClosestFeature::VertexB;
        return b;
    }

    const Float32 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    {
        const Float32 v = d1 / (d1 - d3);
        outFeature = ClosestFeature::EdgeAB;
        return a + ab * v;
    }

    const Vec3 cp = p - c;
    const Float32 d5 = ab.dot(cp);
    const Float32 d6 = ac.dot(cp);
    if (d6 >= 0.0f && d5 <= d6)
    {
        outFeature = ClosestFeature::VertexC;
        return c;
    }

    const Float32 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    {
        const Float32 w = d2 / (d2 - d6);
        outFeature = ClosestFeature::EdgeCA;
        return a + ac * w;
    }

    const Float32 va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
    {
        const Float32 w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        outFeature = ClosestFeature::EdgeBC;
        return b + (c - b) * w;
    }

    const Float32 denom = 1.0f / (va + vb + vc);
    const Float32 v = vb * denom;
    const Float32 w = vc * denom;
    outFeature = ClosestFeature::Face;
    return a + ab * v + ac * w;
}

/// @brief Computes the interior angle at vertex `v0` of triangle `(v0, v1, v2)`.
[[nodiscard]] Float32 computeCornerAngle(const Vec3& v0, const Vec3& v1, const Vec3& v2) noexcept
{
    const Vec3 e1 = (v1 - v0).getSafeNormal();
    const Vec3 e2 = (v2 - v0).getSafeNormal();
    const Float32 cosAngle = gp::math::clamp(e1.dot(e2), -1.0f, 1.0f);
    return std::acos(cosAngle);
}

/// @brief Packs a dense floating-point 3D grid `(gridDim[0] x gridDim[1] x gridDim[2])` into sparse `8^3` bricks
///        and appends the mip descriptor, indirection entries, and dense brick voxels to `outSdf`.
void packMipBricks(
    const gp::ConstVectorView<Float32> grid,
    const UInt32 brickCount[3],
    const Float32 voxelSize,
    const Float32 narrowBandHalfWidth,
    MeshSdfData& outSdf
) noexcept
{
    using rendercore::kMeshSdfBrickDim;
    using rendercore::kMeshSdfBrickVoxelCount;
    using rendercore::kMeshSdfInvalidBrick;
    using rendercore::kMeshSdfSolidInsideBrick;

    const UInt32 dimX = brickCount[0] * kMeshSdfBrickDim;
    const UInt32 dimY = brickCount[1] * kMeshSdfBrickDim;

    rendercore::MeshSdfMipHeader mip{};
    mip.brickCount[0] = brickCount[0];
    mip.brickCount[1] = brickCount[1];
    mip.brickCount[2] = brickCount[2];
    mip.firstIndirectionOffset = static_cast<UInt32>(outSdf.indirection.size());
    mip.firstBrickIndex = static_cast<UInt32>(outSdf.bricks.size() / kMeshSdfBrickVoxelCount);
    mip.voxelSize = voxelSize;

    UInt8 tempBrick[kMeshSdfBrickVoxelCount]{};
    UInt32 residentCount = 0u;

    for (UInt32 bz = 0u; bz < brickCount[2]; ++bz)
    {
        for (UInt32 by = 0u; by < brickCount[1]; ++by)
        {
            for (UInt32 bx = 0u; bx < brickCount[0]; ++bx)
            {
                bool allOutside = true;
                bool allInside = true;

                for (UInt32 lz = 0u; lz < kMeshSdfBrickDim; ++lz)
                {
                    const UInt32 gz = bz * kMeshSdfBrickDim + lz;
                    for (UInt32 ly = 0u; ly < kMeshSdfBrickDim; ++ly)
                    {
                        const UInt32 gy = by * kMeshSdfBrickDim + ly;
                        for (UInt32 lx = 0u; lx < kMeshSdfBrickDim; ++lx)
                        {
                            const UInt32 gx = bx * kMeshSdfBrickDim + lx;
                            const USize gridIdx = (static_cast<USize>(gz) * dimY + gy) * dimX + gx;
                            const Float32 dist = grid[gridIdx];
                            const UInt8 q = rendercore::encodeMeshSdfDistance(dist, narrowBandHalfWidth);
                            const UInt32 brickVoxelIdx = (lz * kMeshSdfBrickDim + ly) * kMeshSdfBrickDim + lx;
                            tempBrick[brickVoxelIdx] = q;

                            if (q < 255u)
                            {
                                allOutside = false;
                            }
                            if (q > 0u)
                            {
                                allInside = false;
                            }
                        }
                    }
                }

                if (allOutside)
                {
                    outSdf.indirection.pushBack(kMeshSdfInvalidBrick);
                }
                else if (allInside)
                {
                    outSdf.indirection.pushBack(kMeshSdfSolidInsideBrick);
                }
                else
                {
                    const UInt32 brickIndex = static_cast<UInt32>(outSdf.bricks.size() / kMeshSdfBrickVoxelCount);
                    outSdf.indirection.pushBack(brickIndex);
                    outSdf.bricks.append(tempBrick, kMeshSdfBrickVoxelCount);
                    ++residentCount;
                }
            }
        }
    }

    mip.residentBrickCount = residentCount;
    outSdf.mips.pushBack(mip);
}

}   // namespace

bool buildMeshSdf(
    const gp::ConstVectorView<math::Vector3<Float32>> positions,
    const gp::ConstVectorView<UInt32> indices,
    const MeshSdfCookSettings& settings,
    MeshSdfData& outSdf
) noexcept
{
    if (positions.isEmpty() || indices.isEmpty() || (indices.size() % 3u) != 0u)
    {
        return false;
    }

    outSdf = MeshSdfData{};

    // 1. Compute mesh AABB and weld coincident positions so hard-edged meshes still yield exact pseudonormals.
    Vec3 meshMin = positions[0];
    Vec3 meshMax = positions[0];
    for (const Vec3& p: positions)
    {
        meshMin.x = gp::math::min(meshMin.x, p.x);
        meshMin.y = gp::math::min(meshMin.y, p.y);
        meshMin.z = gp::math::min(meshMin.z, p.z);
        meshMax.x = gp::math::max(meshMax.x, p.x);
        meshMax.y = gp::math::max(meshMax.y, p.y);
        meshMax.z = gp::math::max(meshMax.z, p.z);
    }

    const Vec3 extent = meshMax - meshMin;
    const Float32 maxAxis = gp::math::max(extent.x, extent.y, extent.z);
    if (maxAxis <= 1e-6f)
    {
        return false;
    }

    const Float32 weldScale = 100000.0f / maxAxis;
    gp::Map<QuantizedPosKey, UInt32, QuantizedPosKeyHash> weldMap{};
    gp::Vector<UInt32> weldedVertexId{};
    weldedVertexId.resize(positions.size(), 0u);
    UInt32 uniqueVertexCount = 0u;

    for (USize i = 0u; i < positions.size(); ++i)
    {
        const Vec3& p = positions[i];
        const QuantizedPosKey key{
            static_cast<Int32>(std::lround((p.x - meshMin.x) * weldScale)),
            static_cast<Int32>(std::lround((p.y - meshMin.y) * weldScale)),
            static_cast<Int32>(std::lround((p.z - meshMin.z) * weldScale)),
        };
        const UInt32* const existing = weldMap.findPtr(key);
        if (existing != nullptr)
        {
            weldedVertexId[i] = *existing;
        }
        else
        {
            weldMap.insertOrAssign(key, uniqueVertexCount);
            weldedVertexId[i] = uniqueVertexCount;
            ++uniqueVertexCount;
        }
    }

    // 2. Build triangle list + angle-weighted vertex pseudonormals + edge pseudonormals.
    const USize triCount = indices.size() / 3u;
    gp::Vector<SdfTriangle> triangles{};
    triangles.reserve(triCount);

    gp::Vector<Vec3> vertexNormals{};
    vertexNormals.resize(uniqueVertexCount, Vec3{ 0.0f, 0.0f, 0.0f });
    gp::Map<UInt64, Vec3> edgeNormals{};

    for (USize t = 0u; t < triCount; ++t)
    {
        const UInt32 r0 = indices[t * 3u + 0u];
        const UInt32 r1 = indices[t * 3u + 1u];
        const UInt32 r2 = indices[t * 3u + 2u];
        if (r0 >= positions.size() || r1 >= positions.size() || r2 >= positions.size())
        {
            return false;
        }

        const Vec3 a = positions[r0];
        const Vec3 b = positions[r1];
        const Vec3 c = positions[r2];
        const Vec3 crossN = (b - a).cross(c - a);
        const Float32 area2 = crossN.length();
        if (area2 <= 1e-10f)
        {
            continue;
        }
        const Vec3 faceN = crossN / area2;

        SdfTriangle tri{};
        tri.a = a;
        tri.b = b;
        tri.c = c;
        tri.faceNormal = faceN;
        tri.boundsMin =
            Vec3{ gp::math::min(a.x, b.x, c.x), gp::math::min(a.y, b.y, c.y), gp::math::min(a.z, b.z, c.z) };
        tri.boundsMax =
            Vec3{ gp::math::max(a.x, b.x, c.x), gp::math::max(a.y, b.y, c.y), gp::math::max(a.z, b.z, c.z) };
        tri.i0 = weldedVertexId[r0];
        tri.i1 = weldedVertexId[r1];
        tri.i2 = weldedVertexId[r2];
        triangles.pushBack(tri);

        vertexNormals[tri.i0] = vertexNormals[tri.i0] + faceN * computeCornerAngle(a, b, c);
        vertexNormals[tri.i1] = vertexNormals[tri.i1] + faceN * computeCornerAngle(b, c, a);
        vertexNormals[tri.i2] = vertexNormals[tri.i2] + faceN * computeCornerAngle(c, a, b);

        const UInt64 edges[3] = {
            makeEdgeKey(tri.i0, tri.i1),
            makeEdgeKey(tri.i1, tri.i2),
            makeEdgeKey(tri.i2, tri.i0),
        };
        for (const UInt64 edgeKey: edges)
        {
            Vec3* const edgeSum = edgeNormals.findPtr(edgeKey);
            if (edgeSum != nullptr)
            {
                *edgeSum = *edgeSum + faceN;
            }
            else
            {
                edgeNormals.insertOrAssign(edgeKey, faceN);
            }
        }
    }

    if (triangles.isEmpty())
    {
        return false;
    }

    // 3. Determine padded grid dimensions (multiples of kMeshSdfBrickDim = 8).
    using rendercore::kMeshSdfBrickDim;
    const UInt32 clampedMaxRes = gp::math::clamp(settings.maxResolution, kMeshSdfBrickDim, 64u);
    const UInt32 maxBricks = (clampedMaxRes + kMeshSdfBrickDim - 1u) / kMeshSdfBrickDim;
    const UInt32 maxVoxels = maxBricks * kMeshSdfBrickDim;

    // Reserve ~2 voxels of margin on each side so the 0-isosurface sits comfortably inside the volume.
    const Float32 usableVoxels = static_cast<Float32>((maxVoxels > 4u) ? (maxVoxels - 4u) : maxVoxels);
    const Float32 voxelSize = maxAxis / usableVoxels;
    const Float32 narrowBandVoxels = (settings.narrowBandVoxels >= 2.0f) ? settings.narrowBandVoxels : 2.0f;
    const Float32 narrowBandHalfWidth = narrowBandVoxels * voxelSize;

    UInt32 mip0Bricks[3]{};
    Float32 boundsMin[3]{};
    Float32 boundsMax[3]{};
    const Float32 meshCenter[3] = {
        0.5f * (meshMin.x + meshMax.x),
        0.5f * (meshMin.y + meshMax.y),
        0.5f * (meshMin.z + meshMax.z),
    };
    const Float32 meshSize[3] = { extent.x, extent.y, extent.z };

    for (UInt32 axis = 0u; axis < 3u; ++axis)
    {
        const Float32 paddedSize = meshSize[axis] + 4.0f * voxelSize;
        const UInt32 neededVoxels = static_cast<UInt32>(std::ceil(paddedSize / voxelSize));
        const UInt32 bricks = gp::math::clamp((neededVoxels + kMeshSdfBrickDim - 1u) / kMeshSdfBrickDim, 1u, maxBricks);
        mip0Bricks[axis] = bricks;
        const Float32 gridWorldSize = static_cast<Float32>(bricks * kMeshSdfBrickDim) * voxelSize;
        boundsMin[axis] = meshCenter[axis] - 0.5f * gridWorldSize;
        boundsMax[axis] = meshCenter[axis] + 0.5f * gridWorldSize;
    }

    // 4. Evaluate exact signed distance on mip-0 voxel centers.
    const UInt32 dimX = mip0Bricks[0] * kMeshSdfBrickDim;
    const UInt32 dimY = mip0Bricks[1] * kMeshSdfBrickDim;
    const UInt32 dimZ = mip0Bricks[2] * kMeshSdfBrickDim;
    gp::Vector<Float32> currentGrid{};
    currentGrid.resize(static_cast<USize>(dimX) * dimY * dimZ, narrowBandHalfWidth);

    for (UInt32 z = 0u; z < dimZ; ++z)
    {
        const Float32 wz = boundsMin[2] + (static_cast<Float32>(z) + 0.5f) * voxelSize;
        for (UInt32 y = 0u; y < dimY; ++y)
        {
            const Float32 wy = boundsMin[1] + (static_cast<Float32>(y) + 0.5f) * voxelSize;
            for (UInt32 x = 0u; x < dimX; ++x)
            {
                const Float32 wx = boundsMin[0] + (static_cast<Float32>(x) + 0.5f) * voxelSize;
                const Vec3 query{ wx, wy, wz };

                Float32 bestDistSq = gp::NumericLimits<Float32>::max();
                Vec3 bestClosest{};
                const SdfTriangle* bestTri = nullptr;
                ClosestFeature bestFeature = ClosestFeature::Face;

                for (const SdfTriangle& tri: triangles)
                {
                    if (pointToAabbDistanceSq(query, tri.boundsMin, tri.boundsMax) >= bestDistSq)
                    {
                        continue;
                    }
                    ClosestFeature feature = ClosestFeature::Face;
                    const Vec3 closest = closestPointOnTriangle(query, tri.a, tri.b, tri.c, feature);
                    const Vec3 diff = query - closest;
                    const Float32 distSq = diff.dot(diff);
                    if (distSq < bestDistSq)
                    {
                        bestDistSq = distSq;
                        bestClosest = closest;
                        bestTri = &tri;
                        bestFeature = feature;
                    }
                }

                Float32 signedDist = narrowBandHalfWidth;
                if (bestTri != nullptr)
                {
                    Vec3 pseudoNormal = bestTri->faceNormal;
                    switch (bestFeature)
                    {
                    case ClosestFeature::VertexA:
                        pseudoNormal = vertexNormals[bestTri->i0];
                        break;
                    case ClosestFeature::VertexB:
                        pseudoNormal = vertexNormals[bestTri->i1];
                        break;
                    case ClosestFeature::VertexC:
                        pseudoNormal = vertexNormals[bestTri->i2];
                        break;
                    case ClosestFeature::EdgeAB:
                    {
                        const Vec3* const en = edgeNormals.findPtr(makeEdgeKey(bestTri->i0, bestTri->i1));
                        if (en != nullptr)
                        {
                            pseudoNormal = *en;
                        }
                        break;
                    }
                    case ClosestFeature::EdgeBC:
                    {
                        const Vec3* const en = edgeNormals.findPtr(makeEdgeKey(bestTri->i1, bestTri->i2));
                        if (en != nullptr)
                        {
                            pseudoNormal = *en;
                        }
                        break;
                    }
                    case ClosestFeature::EdgeCA:
                    {
                        const Vec3* const en = edgeNormals.findPtr(makeEdgeKey(bestTri->i2, bestTri->i0));
                        if (en != nullptr)
                        {
                            pseudoNormal = *en;
                        }
                        break;
                    }
                    case ClosestFeature::Face:
                    default:
                        break;
                    }

                    const Vec3 diff = query - bestClosest;
                    const Float32 dist = gp::math::sqrt(bestDistSq);
                    const Float32 sign = (diff.dot(pseudoNormal) >= 0.0f) ? 1.0f : -1.0f;
                    signedDist = sign * dist;
                }

                const USize flatIdx = (static_cast<USize>(z) * dimY + y) * dimX + x;
                currentGrid[flatIdx] = signedDist;
            }
        }
    }

    // 5. Pack mip 0 and generate coarser mips by 2x2x2 box averaging.
    const UInt32 maxMips = gp::math::clamp(settings.maxMipCount, 1u, rendercore::kMeshSdfMaxMipCount);
    UInt32 curBricks[3] = { mip0Bricks[0], mip0Bricks[1], mip0Bricks[2] };
    Float32 curVoxelSize = voxelSize;

    for (UInt32 mipIdx = 0u; mipIdx < maxMips; ++mipIdx)
    {
        packMipBricks(
            gp::ConstVectorView<Float32>(currentGrid.data(), currentGrid.size()),
            curBricks,
            curVoxelSize,
            narrowBandHalfWidth,
            outSdf
        );

        if (mipIdx + 1u >= maxMips || (curBricks[0] == 1u && curBricks[1] == 1u && curBricks[2] == 1u))
        {
            break;
        }

        const UInt32 nextBricks[3] = {
            gp::math::max(1u, (curBricks[0] + 1u) / 2u),
            gp::math::max(1u, (curBricks[1] + 1u) / 2u),
            gp::math::max(1u, (curBricks[2] + 1u) / 2u),
        };
        const UInt32 curDimX = curBricks[0] * kMeshSdfBrickDim;
        const UInt32 curDimY = curBricks[1] * kMeshSdfBrickDim;
        const UInt32 curDimZ = curBricks[2] * kMeshSdfBrickDim;
        const UInt32 nextDimX = nextBricks[0] * kMeshSdfBrickDim;
        const UInt32 nextDimY = nextBricks[1] * kMeshSdfBrickDim;
        const UInt32 nextDimZ = nextBricks[2] * kMeshSdfBrickDim;

        gp::Vector<Float32> nextGrid{};
        nextGrid.resize(static_cast<USize>(nextDimX) * nextDimY * nextDimZ, narrowBandHalfWidth);

        for (UInt32 nz = 0u; nz < nextDimZ; ++nz)
        {
            for (UInt32 ny = 0u; ny < nextDimY; ++ny)
            {
                for (UInt32 nx = 0u; nx < nextDimX; ++nx)
                {
                    Float32 sum = 0.0f;
                    UInt32 count = 0u;
                    for (UInt32 oz = 0u; oz < 2u; ++oz)
                    {
                        const UInt32 sz = gp::math::min(nz * 2u + oz, curDimZ - 1u);
                        for (UInt32 oy = 0u; oy < 2u; ++oy)
                        {
                            const UInt32 sy = gp::math::min(ny * 2u + oy, curDimY - 1u);
                            for (UInt32 ox = 0u; ox < 2u; ++ox)
                            {
                                const UInt32 sx = gp::math::min(nx * 2u + ox, curDimX - 1u);
                                sum += currentGrid[(static_cast<USize>(sz) * curDimY + sy) * curDimX + sx];
                                ++count;
                            }
                        }
                    }
                    nextGrid[(static_cast<USize>(nz) * nextDimY + ny) * nextDimX + nx] =
                        sum / static_cast<Float32>(count);
                }
            }
        }

        currentGrid = std::move(nextGrid);
        curBricks[0] = nextBricks[0];
        curBricks[1] = nextBricks[1];
        curBricks[2] = nextBricks[2];
        curVoxelSize *= 2.0f;
    }

    // 6. Populate root header.
    outSdf.header.localBoundsMin[0] = boundsMin[0];
    outSdf.header.localBoundsMin[1] = boundsMin[1];
    outSdf.header.localBoundsMin[2] = boundsMin[2];
    outSdf.header.narrowBandHalfWidth = narrowBandHalfWidth;
    outSdf.header.localBoundsMax[0] = boundsMax[0];
    outSdf.header.localBoundsMax[1] = boundsMax[1];
    outSdf.header.localBoundsMax[2] = boundsMax[2];
    outSdf.header.mipCount = static_cast<UInt32>(outSdf.mips.size());
    outSdf.header.totalIndirectionCount = static_cast<UInt32>(outSdf.indirection.size());
    outSdf.header.totalBrickCount = static_cast<UInt32>(outSdf.bricks.size() / rendercore::kMeshSdfBrickVoxelCount);
    outSdf.header.version = rendercore::kMeshSdfFormatVersion;
    return true;
}

bool serializeMeshSdfChunk(const MeshSdfData& sdf, gp::Vector<UInt8>& outBytes) noexcept
{
    if (sdf.mips.isEmpty() || sdf.header.mipCount != sdf.mips.size() ||
        sdf.header.totalIndirectionCount != sdf.indirection.size() ||
        static_cast<USize>(sdf.header.totalBrickCount) * rendercore::kMeshSdfBrickVoxelCount != sdf.bricks.size())
    {
        return false;
    }

    const USize headerBytes = sizeof(rendercore::MeshSdfHeader);
    const USize mipBytes = sdf.mips.size() * sizeof(rendercore::MeshSdfMipHeader);
    const USize indirectionBytes = sdf.indirection.size() * sizeof(UInt32);
    const USize brickBytes = sdf.bricks.size();

    outBytes.clear();
    outBytes.resize(headerBytes + mipBytes + indirectionBytes + brickBytes, 0u);

    UInt8* dst = outBytes.data();
    gp::memory::copyMemory(dst, &sdf.header, headerBytes);
    dst += headerBytes;
    gp::memory::copyMemory(dst, sdf.mips.data(), mipBytes);
    dst += mipBytes;
    if (indirectionBytes > 0u)
    {
        gp::memory::copyMemory(dst, sdf.indirection.data(), indirectionBytes);
        dst += indirectionBytes;
    }
    if (brickBytes > 0u)
    {
        gp::memory::copyMemory(dst, sdf.bricks.data(), brickBytes);
    }

    return rendercore::isValidMeshSdfChunk(gp::ConstVectorView<UInt8>(outBytes.data(), outBytes.size()));
}

bool writeMeshSdfChunk(const MeshSdfData& sdf, AssetBlobWriter& writer) noexcept
{
    gp::Vector<UInt8> bytes{};
    if (!serializeMeshSdfChunk(sdf, bytes))
    {
        return false;
    }
    writer.addChunk(asset::ChunkType::DistanceField, gp::ConstVectorView<UInt8>(bytes.data(), bytes.size()));
    return true;
}

}   // namespace gp::cooker
