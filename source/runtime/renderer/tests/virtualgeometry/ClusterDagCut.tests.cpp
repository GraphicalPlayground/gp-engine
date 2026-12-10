// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "containers/arrays/Vector.hpp"
#include "containers/maps/Map.hpp"
#include "core/ResourceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"   // IWYU pragma: keep
#include "geometry/ClusterDag.hpp"
#include "geometry/Meshlet.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/geometry/primitives/Frustum.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/PackedTransform.hpp"
#include "shaders/ComputeShader.hpp"       // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "sync/Transition.hpp"             // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

using Vec3 = gp::math::Vector3<gp::Float32>;

struct LocalSphere
{
public:
    Vec3 center{ 0.0f };
    gp::Float32 radius{ 0.0f };
};

/// @brief Complete procedural 4-level crack-free closed-manifold Cube-Sphere Cluster DAG (3,072 leaf tris -> 12 root
/// tris).
struct ProceduralCubeSphereDag
{
public:
    gp::Vector<Vec3> positions{};
    gp::Vector<rendercore::ClusterHierarchyNode> nodes{};
    gp::Vector<rendercore::ClusterGroup> groups{};
    gp::Vector<rendercore::Meshlet> clusters{};
    gp::Vector<rendercore::MeshletBounds> clusterBounds{};
    gp::Vector<gp::UInt32> clusterSourceGroups{};
    gp::Vector<gp::UInt32> clusterVertices{};
    gp::Vector<gp::UInt8> clusterTriangles{};
};

[[nodiscard]] LocalSphere mergeSpheres(const LocalSphere& a, const LocalSphere& b) noexcept
{
    const Vec3 d = b.center - a.center;
    const gp::Float32 dist = gp::math::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (a.radius >= dist + b.radius)
    {
        return a;
    }
    if (b.radius >= dist + a.radius)
    {
        return b;
    }
    const gp::Float32 newR = 0.5f * (dist + a.radius + b.radius);
    const gp::Float32 t = (dist > 1e-6f) ? ((newR - a.radius) / dist) : 0.0f;
    return LocalSphere{ a.center + d * t, newR };
}

[[nodiscard]] LocalSphere
    computeSphereFromPoints(const gp::Vector<Vec3>& allPositions, const gp::Vector<gp::UInt32>& vertexIndices) noexcept
{
    Vec3 c{ 0.0f };
    for (const gp::UInt32 idx: vertexIndices)
    {
        c = c + allPositions[idx];
    }
    if (!vertexIndices.isEmpty())
    {
        c = c * (1.0f / static_cast<gp::Float32>(vertexIndices.size()));
    }
    gp::Float32 r = 0.0f;
    for (const gp::UInt32 idx: vertexIndices)
    {
        const Vec3 d = allPositions[idx] - c;
        const gp::Float32 len = gp::math::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        if (len > r)
        {
            r = len;
        }
    }
    return LocalSphere{ c, r };
}

/// @brief Maps cube face `f in [0..5]` and integer grid `(u, v) in [0..N]^2` to a quantized 3D integer cube lattice
/// key.
[[nodiscard]] gp::UInt64 cubeLatticePoint(
    const gp::UInt32 face, const gp::Int32 u, const gp::Int32 v, const gp::Int32 n, Vec3& outSpherePos
) noexcept
{
    const gp::Int32 a = 2 * u - n;
    const gp::Int32 b = 2 * v - n;
    gp::Int32 x = 0;
    gp::Int32 y = 0;
    gp::Int32 z = 0;
    switch (face)
    {
    case 0u:
        x = n;
        y = b;
        z = -a;
        break;   // +X
    case 1u:
        x = -n;
        y = b;
        z = a;
        break;   // -X
    case 2u:
        x = a;
        y = n;
        z = -b;
        break;   // +Y
    case 3u:
        x = a;
        y = -n;
        z = b;
        break;   // -Y
    case 4u:
        x = a;
        y = b;
        z = n;
        break;   // +Z
    default:
        x = -a;
        y = b;
        z = -n;
        break;   // -Z
    }
    const Vec3 p{ static_cast<gp::Float32>(x), static_cast<gp::Float32>(y), static_cast<gp::Float32>(z) };
    outSpherePos = p.getSafeNormal();
    const gp::UInt64 kx = static_cast<gp::UInt64>(x + n);
    const gp::UInt64 ky = static_cast<gp::UInt64>(y + n);
    const gp::UInt64 kz = static_cast<gp::UInt64>(z + n);
    return (kx << 32u) | (ky << 16u) | kz;
}

/// @brief Builds a watertight 4-level border-locked Cube-Sphere Cluster DAG (96 -> 24 -> 6 -> 1 clusters).
[[nodiscard]] ProceduralCubeSphereDag buildCubeSphereDag()
{
    constexpr gp::Int32 kN = 16;   // 16x16 quads per face -> 6 * 512 = 3,072 leaf triangles
    ProceduralCubeSphereDag dag{};
    gp::Map<gp::UInt64, gp::UInt32> vertexMap{};

    const auto getVertex = [&dag, &vertexMap](const gp::UInt32 face, const gp::Int32 u, const gp::Int32 v) -> gp::UInt32
    {
        Vec3 pos{};
        const gp::UInt64 key = cubeLatticePoint(face, u, v, kN, pos);
        const auto it = vertexMap.find(key);
        if (it != vertexMap.end())
        {
            return it->second;
        }
        const gp::UInt32 idx = static_cast<gp::UInt32>(dag.positions.size());
        dag.positions.pushBack(pos);
        vertexMap.emplace(key, idx);
        return idx;
    };

    const auto appendCluster =
        [&dag](
            const gp::Vector<gp::UInt32>& triIndices, const rendercore::MeshletFlags flags, const gp::UInt32 srcGroup
        ) -> gp::UInt32
    {
        gp::Vector<gp::UInt32> localVerts{};
        gp::Vector<gp::UInt8> localTris{};
        localTris.reserve(triIndices.size());
        for (const gp::UInt32 gv: triIndices)
        {
            gp::UInt8 lv = 0u;
            bool found = false;
            for (gp::USize i = 0u; i < localVerts.size(); ++i)
            {
                if (localVerts[i] == gv)
                {
                    lv = static_cast<gp::UInt8>(i);
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                lv = static_cast<gp::UInt8>(localVerts.size());
                localVerts.pushBack(gv);
            }
            localTris.pushBack(lv);
        }

        const LocalSphere s = computeSphereFromPoints(dag.positions, localVerts);
        rendercore::Meshlet m{};
        m.vertexOffset = static_cast<gp::UInt32>(dag.clusterVertices.size());
        m.triangleOffset = static_cast<gp::UInt32>(dag.clusterTriangles.size());
        m.vertexCount = static_cast<gp::UInt8>(localVerts.size());
        m.triangleCount = static_cast<gp::UInt8>(triIndices.size() / 3u);
        m.flags = flags;
        m.materialSlot = 0u;

        rendercore::MeshletBounds b{};
        b.center = s.center;
        b.radius = s.radius;
        b.coneAxis = Vec3{ 0.0f, 0.0f, 1.0f };
        b.coneCutoff = 1.0f;

        const gp::UInt32 cIdx = static_cast<gp::UInt32>(dag.clusters.size());
        dag.clusters.pushBack(m);
        dag.clusterBounds.pushBack(b);
        dag.clusterSourceGroups.pushBack(srcGroup);
        dag.clusterVertices.insert(dag.clusterVertices.end(), localVerts.begin(), localVerts.end());
        dag.clusterTriangles.insert(dag.clusterTriangles.end(), localTris.begin(), localTris.end());
        while ((dag.clusterTriangles.size() % rendercore::kMeshletTriangleAlignment) != 0u)
        {
            dag.clusterTriangles.pushBack(0u);
        }
        return cIdx;
    };

    // Level 0 (96 clusters = 6 faces * 2x2 groups * 2x2 patches of 4x4 quads = 3,072 tris).
    // 24 Level-0 groups (`G_0 .. G_23`): each owns 4 contiguous Level-0 clusters (`8x8` quad block).
    constexpr gp::Float32 kErrL1 = 0.02f;
    constexpr gp::Float32 kErrL2 = 0.08f;
    constexpr gp::Float32 kErrL3 = 0.30f;

    gp::UInt32 l0GroupIndices[6][2][2]{};
    for (gp::UInt32 face = 0u; face < 6u; ++face)
    {
        for (gp::Int32 gy = 0; gy < 2; ++gy)
        {
            for (gp::Int32 gx = 0; gx < 2; ++gx)
            {
                const gp::UInt32 firstC = static_cast<gp::UInt32>(dag.clusters.size());
                LocalSphere grpSphere{};
                bool hasSphere = false;
                for (gp::Int32 py = 0; py < 2; ++py)
                {
                    for (gp::Int32 px = 0; px < 2; ++px)
                    {
                        const gp::Int32 u0 = (gx * 2 + px) * 4;
                        const gp::Int32 v0 = (gy * 2 + py) * 4;
                        gp::Vector<gp::UInt32> tris{};
                        tris.reserve(4u * 4u * 6u);
                        for (gp::Int32 dv = 0; dv < 4; ++dv)
                        {
                            for (gp::Int32 du = 0; du < 4; ++du)
                            {
                                const gp::UInt32 i00 = getVertex(face, u0 + du, v0 + dv);
                                const gp::UInt32 i10 = getVertex(face, u0 + du + 1, v0 + dv);
                                const gp::UInt32 i11 = getVertex(face, u0 + du + 1, v0 + dv + 1);
                                const gp::UInt32 i01 = getVertex(face, u0 + du, v0 + dv + 1);
                                tris.pushBack(i00);
                                tris.pushBack(i10);
                                tris.pushBack(i11);
                                tris.pushBack(i00);
                                tris.pushBack(i11);
                                tris.pushBack(i01);
                            }
                        }
                        const gp::UInt32 cIdx =
                            appendCluster(tris, rendercore::MeshletFlags::LeafCluster, kClusterDagLeafSourceGroup);
                        const LocalSphere cs{ dag.clusterBounds[cIdx].center, dag.clusterBounds[cIdx].radius };
                        grpSphere = hasSphere ? mergeSpheres(grpSphere, cs) : cs;
                        hasSphere = true;
                    }
                }
                const gp::UInt32 gIdx = static_cast<gp::UInt32>(dag.groups.size());
                l0GroupIndices[face][gy][gx] = gIdx;
                rendercore::ClusterGroup cg{};
                cg.boundsCenter = grpSphere.center;
                cg.boundsRadius = grpSphere.radius;
                cg.parentBoundsCenter = grpSphere.center;
                cg.parentBoundsRadius = grpSphere.radius;
                cg.clusterError = 0.0f;
                cg.parentError = kErrL1;
                cg.firstCluster = firstC;
                cg.clusterCount = 4u;
                cg.lodLevel = 0u;
                dag.groups.pushBack(cg);
            }
        }
    }

    // Level 1 (24 clusters = 6 faces * 4 blocks): each replaces an 8x8 quad block with a border-locked 32-triangle fan
    // around its center vertex (`32` triangles vs `128`, 100% identical 32-edge outer perimeter -> ZERO cracks!).
    // 6 Level-1 groups (`G_24 .. G_29`): each owns 4 contiguous Level-1 clusters (one full cube face).
    gp::UInt32 l1GroupIndices[6]{};
    for (gp::UInt32 face = 0u; face < 6u; ++face)
    {
        const gp::UInt32 firstC = static_cast<gp::UInt32>(dag.clusters.size());
        LocalSphere faceSphere{};
        bool hasSphere = false;
        for (gp::Int32 gy = 0; gy < 2; ++gy)
        {
            for (gp::Int32 gx = 0; gx < 2; ++gx)
            {
                const gp::Int32 u0 = gx * 8;
                const gp::Int32 v0 = gy * 8;
                const gp::UInt32 centerV = getVertex(face, u0 + 4, v0 + 4);
                gp::Vector<gp::UInt32> ring{};
                ring.reserve(32u);
                for (gp::Int32 i = 0; i < 8; ++i)
                {
                    ring.pushBack(getVertex(face, u0 + i, v0));
                }
                for (gp::Int32 i = 0; i < 8; ++i)
                {
                    ring.pushBack(getVertex(face, u0 + 8, v0 + i));
                }
                for (gp::Int32 i = 8; i > 0; --i)
                {
                    ring.pushBack(getVertex(face, u0 + i, v0 + 8));
                }
                for (gp::Int32 i = 8; i > 0; --i)
                {
                    ring.pushBack(getVertex(face, u0, v0 + i));
                }

                gp::Vector<gp::UInt32> tris{};
                tris.reserve(32u * 3u);
                for (gp::USize i = 0u; i < ring.size(); ++i)
                {
                    tris.pushBack(centerV);
                    tris.pushBack(ring[i]);
                    tris.pushBack(ring[(i + 1u) % ring.size()]);
                }
                const gp::UInt32 srcG = l0GroupIndices[face][gy][gx];
                const gp::UInt32 cIdx = appendCluster(tris, rendercore::MeshletFlags::None, srcG);
                const LocalSphere sA{ dag.clusterBounds[cIdx].center, dag.clusterBounds[cIdx].radius };
                const LocalSphere sB{ dag.groups[srcG].parentBoundsCenter, dag.groups[srcG].parentBoundsRadius };
                const LocalSphere cs = mergeSpheres(sA, sB);
                faceSphere = hasSphere ? mergeSpheres(faceSphere, cs) : cs;
                hasSphere = true;
            }
        }
        const gp::UInt32 gIdx = static_cast<gp::UInt32>(dag.groups.size());
        l1GroupIndices[face] = gIdx;
        rendercore::ClusterGroup cg{};
        cg.boundsCenter = faceSphere.center;
        cg.boundsRadius = faceSphere.radius;
        cg.parentBoundsCenter = faceSphere.center;
        cg.parentBoundsRadius = faceSphere.radius;
        cg.clusterError = kErrL1;
        cg.parentError = kErrL2;
        cg.firstCluster = firstC;
        cg.clusterCount = 4u;
        cg.lodLevel = 1u;
        dag.groups.pushBack(cg);
    }

    // Level 2 (6 clusters = 1 per cube face): each replaces a 16x16 face with a border-locked 64-triangle fan
    // (65 vertices? Wait: 64 border + 1 center = 65 > 64! Use step-2? No, keep 16-edge perimeter: 4 quads along border
    // or simply build 1 cluster of 64 border vertices using a strip/fan with NO extra center vertex -> 62 triangles,
    // 64 vertices <= kMaxMeshletVertices (64)! Every single border edge stays 100% locked!).
    const gp::UInt32 l2FirstC = static_cast<gp::UInt32>(dag.clusters.size());
    LocalSphere wholeSphere{};
    bool hasWhole = false;
    for (gp::UInt32 face = 0u; face < 6u; ++face)
    {
        gp::Vector<gp::UInt32> ring{};
        ring.reserve(64u);
        for (gp::Int32 i = 0; i < 16; ++i)
        {
            ring.pushBack(getVertex(face, i, 0));
        }
        for (gp::Int32 i = 0; i < 16; ++i)
        {
            ring.pushBack(getVertex(face, 16, i));
        }
        for (gp::Int32 i = 16; i > 0; --i)
        {
            ring.pushBack(getVertex(face, i, 16));
        }
        for (gp::Int32 i = 16; i > 0; --i)
        {
            ring.pushBack(getVertex(face, 0, i));
        }

        // Fan from `ring[0]` across the 64-vertex perimeter: 62 triangles, exactly 64 vertices (`<= 64`), 100% locked!
        gp::Vector<gp::UInt32> tris{};
        tris.reserve(62u * 3u);
        for (gp::USize i = 1u; i + 1u < ring.size(); ++i)
        {
            tris.pushBack(ring[0u]);
            tris.pushBack(ring[i]);
            tris.pushBack(ring[i + 1u]);
        }
        const gp::UInt32 srcG = l1GroupIndices[face];
        const gp::UInt32 cIdx = appendCluster(tris, rendercore::MeshletFlags::None, srcG);
        const LocalSphere sA{ dag.clusterBounds[cIdx].center, dag.clusterBounds[cIdx].radius };
        const LocalSphere sB{ dag.groups[srcG].parentBoundsCenter, dag.groups[srcG].parentBoundsRadius };
        const LocalSphere cs = mergeSpheres(sA, sB);
        wholeSphere = hasWhole ? mergeSpheres(wholeSphere, cs) : cs;
        hasWhole = true;
    }
    const gp::UInt32 l2GroupIdx = static_cast<gp::UInt32>(dag.groups.size());
    rendercore::ClusterGroup l2Group{};
    l2Group.boundsCenter = wholeSphere.center;
    l2Group.boundsRadius = wholeSphere.radius;
    l2Group.parentBoundsCenter = wholeSphere.center;
    l2Group.parentBoundsRadius = wholeSphere.radius;
    l2Group.clusterError = kErrL2;
    l2Group.parentError = kErrL3;
    l2Group.firstCluster = l2FirstC;
    l2Group.clusterCount = 6u;
    l2Group.lodLevel = 2u;
    dag.groups.pushBack(l2Group);

    // Level 3 (1 root cluster = 12-triangle closed cube inscribed in unit sphere, `parentError = FLT_MAX`).
    gp::Vector<gp::UInt32> rootTris{};
    rootTris.reserve(36u);
    for (gp::UInt32 face = 0u; face < 6u; ++face)
    {
        const gp::UInt32 c00 = getVertex(face, 0, 0);
        const gp::UInt32 c10 = getVertex(face, 16, 0);
        const gp::UInt32 c11 = getVertex(face, 16, 16);
        const gp::UInt32 c01 = getVertex(face, 0, 16);
        rootTris.pushBack(c00);
        rootTris.pushBack(c10);
        rootTris.pushBack(c11);
        rootTris.pushBack(c00);
        rootTris.pushBack(c11);
        rootTris.pushBack(c01);
    }
    const gp::UInt32 rootC = appendCluster(rootTris, rendercore::MeshletFlags::None, l2GroupIdx);
    rendercore::ClusterGroup rootGroup{};
    rootGroup.boundsCenter = wholeSphere.center;
    rootGroup.boundsRadius = wholeSphere.radius;
    rootGroup.parentBoundsCenter = wholeSphere.center;
    rootGroup.parentBoundsRadius = wholeSphere.radius;
    rootGroup.clusterError = kErrL3;
    rootGroup.parentError = rendercore::kClusterDagInfiniteError;
    rootGroup.firstCluster = rootC;
    rootGroup.clusterCount = 1u;
    rootGroup.lodLevel = 3u;
    dag.groups.pushBack(rootGroup);

    // Build top-down 4-wide BVH over all 32 `ClusterGroup`s (`nodes[0]` = root).
    gp::Vector<gp::Vector<rendercore::ClusterHierarchyNode>> levels{};
    gp::Vector<rendercore::ClusterHierarchyNode> leafLevel{};
    for (gp::USize g = 0u; g < dag.groups.size(); g += rendercore::kClusterHierarchyBranchingFactor)
    {
        const gp::USize cnt =
            gp::math::min<gp::USize>(rendercore::kClusterHierarchyBranchingFactor, dag.groups.size() - g);
        LocalSphere ns{};
        bool hasS = false;
        gp::Float32 maxPE = 0.0f;
        gp::Float32 minCE = rendercore::kClusterDagInfiniteError;
        for (gp::USize k = 0u; k < cnt; ++k)
        {
            const rendercore::ClusterGroup& grp = dag.groups[g + k];
            const LocalSphere gs = mergeSpheres(
                LocalSphere{ grp.boundsCenter, grp.boundsRadius },
                LocalSphere{ grp.parentBoundsCenter, grp.parentBoundsRadius }
            );
            ns = hasS ? mergeSpheres(ns, gs) : gs;
            hasS = true;
            maxPE = gp::math::max(maxPE, grp.parentError);
            minCE = gp::math::min(minCE, grp.clusterError);
        }
        rendercore::ClusterHierarchyNode n{};
        n.boundsCenter = ns.center;
        n.boundsRadius = ns.radius;
        n.maxParentError = maxPE;
        n.minClusterError = minCE;
        n.childOffset = static_cast<gp::UInt32>(g);
        n.childCount = static_cast<gp::UInt16>(cnt);
        n.flags = rendercore::ClusterHierarchyNodeFlags::Leaf;
        leafLevel.pushBack(n);
    }
    levels.pushBack(leafLevel);

    while (levels.back().size() > 1u)
    {
        const gp::Vector<rendercore::ClusterHierarchyNode>& prev = levels.back();
        gp::Vector<rendercore::ClusterHierarchyNode> next{};
        for (gp::USize i = 0u; i < prev.size(); i += rendercore::kClusterHierarchyBranchingFactor)
        {
            const gp::USize cnt =
                gp::math::min<gp::USize>(rendercore::kClusterHierarchyBranchingFactor, prev.size() - i);
            LocalSphere ns{};
            bool hasS = false;
            gp::Float32 maxPE = 0.0f;
            gp::Float32 minCE = rendercore::kClusterDagInfiniteError;
            for (gp::USize k = 0u; k < cnt; ++k)
            {
                const LocalSphere cs{ prev[i + k].boundsCenter, prev[i + k].boundsRadius };
                ns = hasS ? mergeSpheres(ns, cs) : cs;
                hasS = true;
                maxPE = gp::math::max(maxPE, prev[i + k].maxParentError);
                minCE = gp::math::min(minCE, prev[i + k].minClusterError);
            }
            rendercore::ClusterHierarchyNode n{};
            n.boundsCenter = ns.center;
            n.boundsRadius = ns.radius;
            n.maxParentError = maxPE;
            n.minClusterError = minCE;
            n.childOffset = static_cast<gp::UInt32>(i);
            n.childCount = static_cast<gp::UInt16>(cnt);
            n.flags = rendercore::ClusterHierarchyNodeFlags::None;
            next.pushBack(n);
        }
        levels.pushBack(next);
    }

    gp::Vector<gp::UInt32> baseOffsets(levels.size(), 0u);
    gp::UInt32 cursor = 0u;
    for (gp::USize rev = levels.size(); rev > 0u; --rev)
    {
        baseOffsets[rev - 1u] = cursor;
        cursor += static_cast<gp::UInt32>(levels[rev - 1u].size());
    }
    for (gp::USize rev = levels.size(); rev > 0u; --rev)
    {
        const gp::USize lvl = rev - 1u;
        for (rendercore::ClusterHierarchyNode n: levels[lvl])
        {
            if ((n.flags & rendercore::ClusterHierarchyNodeFlags::Leaf) == rendercore::ClusterHierarchyNodeFlags::None)
            {
                n.childOffset += baseOffsets[lvl - 1u];
            }
            dag.nodes.pushBack(n);
        }
    }

    return dag;
}

/// @brief Counts open/unmatched undirected edges (incidence != 2) across GPU-emitted `VisibleCluster`s.
[[nodiscard]] gp::UInt32
    countBoundaryCracks(const ProceduralCubeSphereDag& dag, const gp::Vector<VisibleCluster>& visibleClusters)
{
    gp::Vector<gp::UInt64> edges{};
    for (const VisibleCluster& vc: visibleClusters)
    {
        const rendercore::Meshlet& m = dag.clusters[vc.meshletIndex];
        for (gp::UInt32 t = 0u; t < m.triangleCount; ++t)
        {
            const gp::USize base = static_cast<gp::USize>(m.triangleOffset) + static_cast<gp::USize>(t) * 3u;
            const gp::UInt32 v0 = dag.clusterVertices[m.vertexOffset + dag.clusterTriangles[base + 0u]];
            const gp::UInt32 v1 = dag.clusterVertices[m.vertexOffset + dag.clusterTriangles[base + 1u]];
            const gp::UInt32 v2 = dag.clusterVertices[m.vertexOffset + dag.clusterTriangles[base + 2u]];
            const auto addEdge = [&edges](const gp::UInt32 a, const gp::UInt32 b) -> void
            {
                const gp::UInt32 lo = (a < b) ? a : b;
                const gp::UInt32 hi = (a < b) ? b : a;
                edges.pushBack((static_cast<gp::UInt64>(lo) << 32u) | static_cast<gp::UInt64>(hi));
            };
            addEdge(v0, v1);
            addEdge(v1, v2);
            addEdge(v2, v0);
        }
    }
    if (edges.isEmpty())
    {
        return 1u;
    }
    edges.sort();
    gp::UInt32 cracks = 0u;
    gp::USize i = 0u;
    while (i < edges.size())
    {
        const gp::UInt64 key = edges[i];
        gp::UInt32 count = 0u;
        while (i < edges.size() && edges[i] == key)
        {
            ++count;
            ++i;
        }
        if (count != 2u)
        {
            ++cracks;
        }
    }
    return cracks;
}

/// @brief Builds a Reverse-Z right-handed look-at view-projection matrix + 6 normalized inward frustum planes.
void buildReverseZCamera(
    const Vec3& eye, const Vec3& target, gp::Float32 (&outVP)[16], gp::Float32 (&outPlanes)[6][4]
) noexcept
{
    const Vec3 forward = (target - eye).getSafeNormal();
    const Vec3 upRef = (gp::math::abs(forward.y) > 0.99f) ? Vec3{ 0.0f, 0.0f, 1.0f } : Vec3{ 0.0f, 1.0f, 0.0f };
    const Vec3 right = forward.cross(upRef).getSafeNormal();
    const Vec3 up = right.cross(forward).getSafeNormal();

    // Row-vector view matrix (matches gp::math::Matrix4x4F / HLSL `mul(uViewProj, float4(pos, 1))` column-major
    // upload).
    const gp::math::Matrix4x4<gp::Float32> view(
        right.x,
        up.x,
        -forward.x,
        0.0f,
        right.y,
        up.y,
        -forward.y,
        0.0f,
        right.z,
        up.z,
        -forward.z,
        0.0f,
        -right.dot(eye),
        -up.dot(eye),
        forward.dot(eye),
        1.0f
    );

    constexpr gp::Float32 kNear = 0.1f;
    constexpr gp::Float32 kFar = 1000.0f;
    // 60-deg vertical FOV (`cot(30 deg) = 1.7320508`), 1:1 aspect.
    constexpr gp::Float32 kFocal = 1.7320508f;
    const gp::math::Matrix4x4<gp::Float32> proj(
        kFocal,
        0.0f,
        0.0f,
        0.0f,
        0.0f,
        kFocal,
        0.0f,
        0.0f,
        0.0f,
        0.0f,
        kNear / (kFar - kNear),
        -1.0f,
        0.0f,
        0.0f,
        (kNear * kFar) / (kFar - kNear),
        0.0f
    );

    const gp::math::Matrix4x4<gp::Float32> vp = view * proj;
    // `Matrix4x4F` is row-vector (`v * M`); DXC `-Zpc` column-major `mul(M, v)` reads transpose, which is identical
    // memory layout to row-major `vp.m00..m33`!
    gp::memory::copyMemory(outVP, &vp.m00, sizeof(outVP));

    gp::simd::Matrix4x4F vpSimd{};
    gp::memory::copyMemory(&vpSimd, outVP, sizeof(outVP));
    const gp::math::Frustum frustum = gp::math::Frustum::fromViewProjection(vpSimd);
    for (gp::UInt32 i = 0u; i < 6u; ++i)
    {
        outPlanes[i][0] = frustum.planes[i].normal.x;
        outPlanes[i][1] = frustum.planes[i].normal.y;
        outPlanes[i][2] = frustum.planes[i].normal.z;
        outPlanes[i][3] = frustum.planes[i].distance;
    }
}

[[nodiscard]] rhi::resource::BufferRef createDagBuffer(
    const char* const name,
    const gp::UInt32 byteSize,
    const gp::UInt32 stride,
    const void* const data,
    const rhi::resource::BufferUsageFlags usage,
    const rhi::sync::ResourceAccess finalAccess
)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::BufferRef buf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(name, byteSize, stride, usage)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    if (buf.isValid())
    {
        void* const mapped = cmdList.lockBuffer(buf.get(), 0u, byteSize, rhi::resource::ResourceLockMode::WriteOnly);
        if (mapped != nullptr)
        {
            if (data != nullptr)
            {
                gp::memory::copyMemory(mapped, data, byteSize);
            }
            else
            {
                gp::memory::setMemory(mapped, 0, byteSize);
            }
            cmdList.unlockBuffer(buf.get());
        }
        const rhi::sync::TransitionInfo tr(buf.get(), rhi::sync::ResourceAccess::CopyDest, finalAccess);
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }
    return buf;
}

[[nodiscard]] rhi::resource::TextureRef createSolidHzbTexture(const char* const name, const gp::Float32 depthValue)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::TextureRef tex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(name, 8, 8, rhi::PixelFormat::R32_Float)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    if (tex.isValid())
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = tex.get();
        la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        if (lr.data != nullptr)
        {
            for (gp::UInt32 y = 0u; y < 8u; ++y)
            {
                gp::Float32* const row = reinterpret_cast<gp::Float32*>(
                    static_cast<gp::UInt8*>(lr.data) + static_cast<gp::USize>(y) * lr.stride
                );
                for (gp::UInt32 x = 0u; x < 8u; ++x)
                {
                    row[x] = depthValue;
                }
            }
            rhi->unlockTexture(cmdList, la);
        }
        const rhi::sync::TransitionInfo tr(
            tex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }
    return tex;
}

}   // namespace

/// @brief Live Vulkan GPU test of `RND-1004`: runs multi-pass indirect BFS (`seedCS` + `clearQueueCS`/`traverseNodeCS`)
///        over a 4-level closed-manifold Cube-Sphere Cluster DAG (3,072 leaf tris -> 12 root tris), verifying:
///        1. Zero boundary cracks across uniform distances and mixed-LOD close-up cuts.
///        2. Bounded triangle count as the camera zooms in (frustum + `<= 1px` LOD cut).
///        3. Two-Pass Reverse-Z Hi-Z node occlusion in Pass 1 and 100% disocclusion recovery in Pass 2.
TEST(ClusterDagCutTest, GpuBfsSelectsCrackFreeLodCutBoundsTrianglesAndRecoversHzbDisocclusionOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash hash{};
    const gp::StringView kDagShader = "virtualgeometry/ClusterDagTraverse.hlsl";
    const rhi::shader::ComputeShaderRef clearCS = rhi->createComputeShader(
        compileTestShader(
            kDagShader,
            "clearQueueCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_0,
            "GP_DAG_ENTRY_CLEAR"
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef seedCS = rhi->createComputeShader(
        compileTestShader(
            kDagShader,
            "seedCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_0,
            "GP_DAG_ENTRY_SEED"
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef traverseCS = rhi->createComputeShader(
        compileTestShader(kDagShader, "traverseNodeCS", rhi::shader::ShaderFrequency::Compute), hash
    );
    ASSERT_TRUE(clearCS.isValid() && seedCS.isValid() && traverseCS.isValid());

    const rhi::pipeline::ComputePipelineStateRef clearPipe = rhi->createComputePipelineState(clearCS.get());
    const rhi::pipeline::ComputePipelineStateRef seedPipe = rhi->createComputePipelineState(seedCS.get());
    const rhi::pipeline::ComputePipelineStateRef traversePipe = rhi->createComputePipelineState(traverseCS.get());
    const rhi::pipeline::SamplerStateRef pointSampler = rhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Point,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    ASSERT_TRUE(clearPipe.isValid() && seedPipe.isValid() && traversePipe.isValid() && pointSampler.isValid());

    const ProceduralCubeSphereDag dag = buildCubeSphereDag();
    ASSERT_EQ(dag.clusters.size(), 96u + 24u + 6u + 1u);

    const ClusterDagInstanceRecord dagInstance{ 0u, 0u, 0u, 0u };
    rendercore::PackedTransform3x4 identityTransform{};
    identityTransform.rows[0][0] = 1.0f;
    identityTransform.rows[1][1] = 1.0f;
    identityTransform.rows[2][2] = 1.0f;

    const rhi::resource::BufferUsageFlags kSrvUsage = rhi::resource::BufferUsageFlags::Static |
                                                      rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                      rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kRwUsage =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::DrawIndirect;

    const rhi::resource::BufferRef instBuf = createDagBuffer(
        "DagInst",
        sizeof(dagInstance),
        sizeof(ClusterDagInstanceRecord),
        &dagInstance,
        kSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef xformBuf = createDagBuffer(
        "DagXform",
        sizeof(identityTransform),
        sizeof(rendercore::PackedTransform3x4),
        &identityTransform,
        kSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef nodeBuf = createDagBuffer(
        "DagNodes",
        static_cast<gp::UInt32>(dag.nodes.size() * sizeof(rendercore::ClusterHierarchyNode)),
        sizeof(rendercore::ClusterHierarchyNode),
        dag.nodes.data(),
        kSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef groupBuf = createDagBuffer(
        "DagGroups",
        static_cast<gp::UInt32>(dag.groups.size() * sizeof(rendercore::ClusterGroup)),
        sizeof(rendercore::ClusterGroup),
        dag.groups.data(),
        kSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef meshletBuf = createDagBuffer(
        "DagMeshlets",
        static_cast<gp::UInt32>(dag.clusters.size() * sizeof(rendercore::Meshlet)),
        sizeof(rendercore::Meshlet),
        dag.clusters.data(),
        kSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef boundsBuf = createDagBuffer(
        "DagBounds",
        static_cast<gp::UInt32>(dag.clusterBounds.size() * sizeof(rendercore::MeshletBounds)),
        sizeof(rendercore::MeshletBounds),
        dag.clusterBounds.data(),
        kSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef srcGrpBuf = createDagBuffer(
        "DagSrcGrps",
        static_cast<gp::UInt32>(dag.clusterSourceGroups.size() * sizeof(gp::UInt32)),
        sizeof(gp::UInt32),
        dag.clusterSourceGroups.data(),
        kSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );

    constexpr gp::UInt32 kMaxQueue = 256u;
    constexpr gp::UInt32 kMaxVisible = 256u;
    const rhi::resource::BufferRef queueA = createDagBuffer(
        "DagQueueA",
        kMaxQueue * sizeof(ClusterDagQueueItem),
        sizeof(ClusterDagQueueItem),
        nullptr,
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef queueB = createDagBuffer(
        "DagQueueB",
        kMaxQueue * sizeof(ClusterDagQueueItem),
        sizeof(ClusterDagQueueItem),
        nullptr,
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef argsA = createDagBuffer(
        "DagArgsA", kClusterDagQueueArgsUintCount * 4u, 4u, nullptr, kRwUsage, rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef argsB = createDagBuffer(
        "DagArgsB", kClusterDagQueueArgsUintCount * 4u, 4u, nullptr, kRwUsage, rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef occNodes = createDagBuffer(
        "DagOccNodes",
        kMaxQueue * sizeof(ClusterDagQueueItem),
        sizeof(ClusterDagQueueItem),
        nullptr,
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef occArgs = createDagBuffer(
        "DagOccArgs", kClusterDagQueueArgsUintCount * 4u, 4u, nullptr, kRwUsage, rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef visClustersBuf = createDagBuffer(
        "DagVisClusters",
        kMaxVisible * sizeof(VisibleCluster),
        sizeof(VisibleCluster),
        nullptr,
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef visDrawArgsBuf = createDagBuffer(
        "DagVisDrawArgs",
        kMaxVisible * sizeof(rhi::command::DrawIndirectParameters),
        sizeof(rhi::command::DrawIndirectParameters),
        nullptr,
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef visCountsBuf = createDagBuffer(
        "DagVisCounts", kClusterCullCountSlotCount * 4u, 4u, nullptr, kRwUsage, rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef statsBuf = createDagBuffer(
        "DagStats", kClusterDagStatsCounterCount * 4u, 4u, nullptr, kRwUsage, rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef swIdxBuf = createDagBuffer(
        "DagSwClusterIndices", kMaxVisible * 4u, 4u, nullptr, kRwUsage, rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef swArgsBuf = createDagBuffer(
        "DagSwIndirectArgs",
        kSwClusterIndirectArgsUintCount * 4u,
        4u,
        nullptr,
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );

    const auto makeSrv = [rhi, &cmdList](
                             rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count
                         ) -> rhi::view::ShaderResourceViewRef
    {
        return rhi->createShaderResourceView(
            cmdList,
            buf,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };
    const auto makeUav = [rhi, &cmdList](
                             rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count
                         ) -> rhi::view::UnorderedAccessViewRef
    {
        return rhi->createUnorderedAccessView(
            cmdList,
            buf,
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };

    const rhi::view::ShaderResourceViewRef instSrv = makeSrv(instBuf.get(), sizeof(ClusterDagInstanceRecord), 1u);
    const rhi::view::ShaderResourceViewRef xformSrv =
        makeSrv(xformBuf.get(), sizeof(rendercore::PackedTransform3x4), 1u);
    const rhi::view::ShaderResourceViewRef nodeSrv =
        makeSrv(nodeBuf.get(), sizeof(rendercore::ClusterHierarchyNode), static_cast<gp::UInt32>(dag.nodes.size()));
    const rhi::view::ShaderResourceViewRef groupSrv =
        makeSrv(groupBuf.get(), sizeof(rendercore::ClusterGroup), static_cast<gp::UInt32>(dag.groups.size()));
    const rhi::view::ShaderResourceViewRef meshletSrv =
        makeSrv(meshletBuf.get(), sizeof(rendercore::Meshlet), static_cast<gp::UInt32>(dag.clusters.size()));
    const rhi::view::ShaderResourceViewRef boundsSrv =
        makeSrv(boundsBuf.get(), sizeof(rendercore::MeshletBounds), static_cast<gp::UInt32>(dag.clusterBounds.size()));
    const rhi::view::ShaderResourceViewRef srcGrpSrv =
        makeSrv(srcGrpBuf.get(), sizeof(gp::UInt32), static_cast<gp::UInt32>(dag.clusterSourceGroups.size()));

    const rhi::view::ShaderResourceViewRef queueASrv = makeSrv(queueA.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    const rhi::view::ShaderResourceViewRef queueBSrv = makeSrv(queueB.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    const rhi::view::ShaderResourceViewRef argsASrv = makeSrv(argsA.get(), 4u, kClusterDagQueueArgsUintCount);
    const rhi::view::ShaderResourceViewRef argsBSrv = makeSrv(argsB.get(), 4u, kClusterDagQueueArgsUintCount);
    const rhi::view::ShaderResourceViewRef occNodesSrv =
        makeSrv(occNodes.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    const rhi::view::ShaderResourceViewRef occArgsSrv = makeSrv(occArgs.get(), 4u, kClusterDagQueueArgsUintCount);

    const rhi::view::UnorderedAccessViewRef queueAUav = makeUav(queueA.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    const rhi::view::UnorderedAccessViewRef queueBUav = makeUav(queueB.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    const rhi::view::UnorderedAccessViewRef argsAUav = makeUav(argsA.get(), 4u, kClusterDagQueueArgsUintCount);
    const rhi::view::UnorderedAccessViewRef argsBUav = makeUav(argsB.get(), 4u, kClusterDagQueueArgsUintCount);
    const rhi::view::UnorderedAccessViewRef occNodesUav =
        makeUav(occNodes.get(), sizeof(ClusterDagQueueItem), kMaxQueue);
    const rhi::view::UnorderedAccessViewRef occArgsUav = makeUav(occArgs.get(), 4u, kClusterDagQueueArgsUintCount);
    const rhi::view::UnorderedAccessViewRef visClustersUav =
        makeUav(visClustersBuf.get(), sizeof(VisibleCluster), kMaxVisible);
    const rhi::view::UnorderedAccessViewRef visDrawArgsUav =
        makeUav(visDrawArgsBuf.get(), sizeof(rhi::command::DrawIndirectParameters), kMaxVisible);
    const rhi::view::UnorderedAccessViewRef visCountsUav = makeUav(visCountsBuf.get(), 4u, kClusterCullCountSlotCount);
    const rhi::view::UnorderedAccessViewRef statsUav = makeUav(statsBuf.get(), 4u, kClusterDagStatsCounterCount);
    const rhi::view::UnorderedAccessViewRef swIdxUav = makeUav(swIdxBuf.get(), 4u, kMaxVisible);
    const rhi::view::UnorderedAccessViewRef swArgsUav = makeUav(swArgsBuf.get(), 4u, kSwClusterIndirectArgsUintCount);

    const rhi::resource::TextureRef hzbClearTex = createSolidHzbTexture("DagHzbClear", 0.0f);
    const rhi::resource::TextureRef hzbOccludedTex = createSolidHzbTexture("DagHzbOccluded", 0.95f);
    ASSERT_TRUE(hzbClearTex.isValid() && hzbOccludedTex.isValid());

    // Track exact RHI buffer states across multiple runs so ValidationRHI sees zero state mismatches.
    rhi::sync::ResourceAccess stateQueueA = rhi::sync::ResourceAccess::UAVCompute;
    rhi::sync::ResourceAccess stateQueueB = rhi::sync::ResourceAccess::UAVCompute;
    rhi::sync::ResourceAccess stateArgsA = rhi::sync::ResourceAccess::UAVCompute;
    rhi::sync::ResourceAccess stateArgsB = rhi::sync::ResourceAccess::UAVCompute;
    rhi::sync::ResourceAccess stateOccNodes = rhi::sync::ResourceAccess::UAVCompute;
    rhi::sync::ResourceAccess stateOccArgs = rhi::sync::ResourceAccess::UAVCompute;
    rhi::sync::ResourceAccess stateVisClusters = rhi::sync::ResourceAccess::UAVCompute;
    rhi::sync::ResourceAccess stateVisCounts = rhi::sync::ResourceAccess::UAVCompute;
    rhi::sync::ResourceAccess stateStats = rhi::sync::ResourceAccess::UAVCompute;
    rhi::sync::ResourceAccess stateSwIdx = rhi::sync::ResourceAccess::UAVCompute;
    rhi::sync::ResourceAccess stateSwArgs = rhi::sync::ResourceAccess::UAVCompute;

    const auto transitionIfNeeded = [&cmdList](
                                        rhi::resource::Buffer* const buf,
                                        rhi::sync::ResourceAccess& curState,
                                        const rhi::sync::ResourceAccess dstState
                                    ) -> void
    {
        const rhi::sync::TransitionInfo tr(buf, curState, dstState);
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
        curState = dstState;
    };

    // Helper: runs a complete multi-pass indirect BFS (`seedCS` + 4 ping-pong levels) and reads back results.
    const auto runGpuBfs = [&cmdList,
                            &clearPipe,
                            &seedPipe,
                            &traversePipe,
                            &clearCS,
                            &seedCS,
                            &traverseCS,
                            &pointSampler,
                            &instSrv,
                            &xformSrv,
                            &nodeSrv,
                            &groupSrv,
                            &meshletSrv,
                            &boundsSrv,
                            &srcGrpSrv,
                            &queueA,
                            &queueB,
                            &argsA,
                            &argsB,
                            &occNodes,
                            &occArgs,
                            &visClustersBuf,
                            &visCountsBuf,
                            &statsBuf,
                            &swIdxBuf,
                            &swArgsBuf,
                            &queueASrv,
                            &queueBSrv,
                            &argsASrv,
                            &argsBSrv,
                            &occNodesSrv,
                            &occArgsSrv,
                            &queueAUav,
                            &queueBUav,
                            &argsAUav,
                            &argsBUav,
                            &occNodesUav,
                            &occArgsUav,
                            &visClustersUav,
                            &visDrawArgsUav,
                            &visCountsUav,
                            &statsUav,
                            &swIdxUav,
                            &swArgsUav,
                            &stateQueueA,
                            &stateQueueB,
                            &stateArgsA,
                            &stateArgsB,
                            &stateOccNodes,
                            &stateOccArgs,
                            &stateVisClusters,
                            &stateVisCounts,
                            &stateStats,
                            &stateSwIdx,
                            &stateSwArgs,
                            &transitionIfNeeded](
                               const Vec3& eye,
                               const gp::UInt32 cullFlagMask,
                               const gp::Float32 pixelThreshold,
                               rhi::resource::Texture* const hzbTex,
                               const bool isPass2FromOccluded,
                               gp::Vector<VisibleCluster>& outVisible,
                               ClusterDagTraverseStats& outStats,
                               gp::UInt32& outOccludedNodes,
                               gp::UInt32& outHwCount,
                               gp::UInt32& outSwCount
                           ) -> void
    {
        ClusterDagTraverseParams params{};
        buildReverseZCamera(eye, Vec3{ 0.0f, 0.0f, 0.0f }, params.viewProj, params.frustumPlanes);
        gp::memory::copyMemory(params.hzbViewProj, params.viewProj, sizeof(params.hzbViewProj));
        params.cameraPosition[0] = eye.x;
        params.cameraPosition[1] = eye.y;
        params.cameraPosition[2] = eye.z;
        params.viewportSize[0] = 1080.0f;
        params.viewportSize[1] = 1080.0f;
        params.viewportSize[2] = 8.0f;
        params.viewportSize[3] = 8.0f;
        params.lodParams[0] = 540.0f * 1.7320508f;   // 0.5 * 1080 * P[1][1]
        params.lodParams[1] = pixelThreshold;
        params.queueLimits[0] = kMaxQueue;
        params.queueLimits[1] = 1u;
        params.cullFlags[0] = cullFlagMask;
        params.cullFlags[1] = 0u;   // single-mip HZB in test
        params.cullFlags[2] = kMaxVisible;
        params.cullFlags[3] = isPass2FromOccluded ? 1u : 0u;

        if (!isPass2FromOccluded)
        {
            transitionIfNeeded(queueA.get(), stateQueueA, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(argsA.get(), stateArgsA, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(argsB.get(), stateArgsB, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(visCountsBuf.get(), stateVisCounts, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(occArgs.get(), stateOccArgs, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(statsBuf.get(), stateStats, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(swArgsBuf.get(), stateSwArgs, rhi::sync::ResourceAccess::UAVCompute);

            cmdList.setComputePipelineState(seedPipe.get());
            rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
            sp.setShaderResourceViewParameter(1u, instSrv.get());
            sp.setUAVParameter(2u, queueAUav.get());
            sp.setUAVParameter(3u, argsAUav.get());
            sp.setUAVParameter(4u, argsBUav.get());
            sp.setUAVParameter(5u, visCountsUav.get());
            sp.setUAVParameter(6u, occArgsUav.get());
            sp.setUAVParameter(7u, statsUav.get());
            sp.setUAVParameter(8u, swArgsUav.get());
            cmdList.setBatchedShaderParameters(seedCS.get(), sp);
            cmdList.dispatchComputeShader(1u, 1u, 1u);
        }
        else
        {
            transitionIfNeeded(visCountsBuf.get(), stateVisCounts, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(statsBuf.get(), stateStats, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(swArgsBuf.get(), stateSwArgs, rhi::sync::ResourceAccess::UAVCompute);
        }

        // Ping-pong 4 BFS levels (our 32-group 4-wide BVH has depth 3: root -> 2 internal -> 8 leaves).
        for (gp::UInt32 step = 0u; step < 4u; ++step)
        {
            const bool fromOcc = isPass2FromOccluded && (step == 0u);
            const bool aToB = (step % 2u) == 0u;

            rhi::resource::Buffer* const inQBuf = fromOcc ? occNodes.get() : (aToB ? queueA.get() : queueB.get());
            rhi::resource::Buffer* const inABuf = fromOcc ? occArgs.get() : (aToB ? argsA.get() : argsB.get());
            rhi::resource::Buffer* const outQBuf = aToB ? queueB.get() : queueA.get();
            rhi::resource::Buffer* const outABuf = aToB ? argsB.get() : argsA.get();

            rhi::sync::ResourceAccess& inQState = fromOcc ? stateOccNodes : (aToB ? stateQueueA : stateQueueB);
            rhi::sync::ResourceAccess& inAState = fromOcc ? stateOccArgs : (aToB ? stateArgsA : stateArgsB);
            rhi::sync::ResourceAccess& outQState = aToB ? stateQueueB : stateQueueA;
            rhi::sync::ResourceAccess& outAState = aToB ? stateArgsB : stateArgsA;

            rhi::view::ShaderResourceView* const inQSrv =
                fromOcc ? occNodesSrv.get() : (aToB ? queueASrv.get() : queueBSrv.get());
            rhi::view::ShaderResourceView* const inASrv =
                fromOcc ? occArgsSrv.get() : (aToB ? argsASrv.get() : argsBSrv.get());
            rhi::view::UnorderedAccessView* const outQUav = aToB ? queueBUav.get() : queueAUav.get();
            rhi::view::UnorderedAccessView* const outAUav = aToB ? argsBUav.get() : argsAUav.get();

            transitionIfNeeded(outABuf, outAState, rhi::sync::ResourceAccess::UAVCompute);

            cmdList.setComputePipelineState(clearPipe.get());
            rhi::shader::BatchedShaderParameters& clp = cmdList.getScratchShaderParameters();
            clp.setUAVParameter(0u, outAUav);
            cmdList.setBatchedShaderParameters(clearCS.get(), clp);
            cmdList.dispatchComputeShader(1u, 1u, 1u);

            transitionIfNeeded(inQBuf, inQState, rhi::sync::ResourceAccess::SRVCompute);
            transitionIfNeeded(
                inABuf, inAState, rhi::sync::ResourceAccess::IndirectArgs | rhi::sync::ResourceAccess::SRVCompute
            );
            transitionIfNeeded(outQBuf, outQState, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(outABuf, outAState, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(visClustersBuf.get(), stateVisClusters, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(swIdxBuf.get(), stateSwIdx, rhi::sync::ResourceAccess::UAVCompute);
            transitionIfNeeded(swArgsBuf.get(), stateSwArgs, rhi::sync::ResourceAccess::UAVCompute);
            if (fromOcc)
            {
                transitionIfNeeded(queueA.get(), stateQueueA, rhi::sync::ResourceAccess::UAVCompute);
                transitionIfNeeded(argsA.get(), stateArgsA, rhi::sync::ResourceAccess::UAVCompute);
            }
            else
            {
                transitionIfNeeded(occNodes.get(), stateOccNodes, rhi::sync::ResourceAccess::UAVCompute);
                transitionIfNeeded(occArgs.get(), stateOccArgs, rhi::sync::ResourceAccess::UAVCompute);
            }

            cmdList.setComputePipelineState(traversePipe.get());
            rhi::shader::BatchedShaderParameters& tp = cmdList.getScratchShaderParameters();
            tp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
            tp.setShaderTexture(1u, hzbTex);
            tp.setShaderSampler(2u, pointSampler.get());
            tp.setShaderResourceViewParameter(3u, inQSrv);
            tp.setShaderResourceViewParameter(4u, inASrv);
            tp.setShaderResourceViewParameter(5u, xformSrv.get());
            tp.setShaderResourceViewParameter(6u, nodeSrv.get());
            tp.setShaderResourceViewParameter(7u, groupSrv.get());
            tp.setShaderResourceViewParameter(8u, meshletSrv.get());
            tp.setShaderResourceViewParameter(9u, boundsSrv.get());
            tp.setShaderResourceViewParameter(10u, srcGrpSrv.get());
            tp.setUAVParameter(11u, outQUav);
            tp.setUAVParameter(12u, outAUav);
            tp.setUAVParameter(13u, fromOcc ? queueAUav.get() : occNodesUav.get());
            tp.setUAVParameter(14u, fromOcc ? argsAUav.get() : occArgsUav.get());
            tp.setUAVParameter(15u, visClustersUav.get());
            tp.setUAVParameter(16u, visDrawArgsUav.get());
            tp.setUAVParameter(17u, visCountsUav.get());
            tp.setUAVParameter(18u, statsUav.get());
            tp.setUAVParameter(19u, swIdxUav.get());
            tp.setUAVParameter(20u, swArgsUav.get());
            cmdList.setBatchedShaderParameters(traverseCS.get(), tp);
            cmdList.dispatchIndirectComputeShader(inABuf, 0u);
        }

        transitionIfNeeded(visCountsBuf.get(), stateVisCounts, rhi::sync::ResourceAccess::CopySrc);
        transitionIfNeeded(visClustersBuf.get(), stateVisClusters, rhi::sync::ResourceAccess::CopySrc);
        transitionIfNeeded(statsBuf.get(), stateStats, rhi::sync::ResourceAccess::CopySrc);
        transitionIfNeeded(occArgs.get(), stateOccArgs, rhi::sync::ResourceAccess::CopySrc);
        transitionIfNeeded(swArgsBuf.get(), stateSwArgs, rhi::sync::ResourceAccess::CopySrc);
        cmdList.blockUntilGPUIdle(true);

        gp::UInt32 counts[kClusterCullCountSlotCount]{};
        {
            void* const p =
                cmdList.lockBuffer(visCountsBuf.get(), 0u, sizeof(counts), rhi::resource::ResourceLockMode::ReadOnly);
            gp::memory::copyMemory(counts, p, sizeof(counts));
            cmdList.unlockBuffer(visCountsBuf.get());
        }
        outHwCount = counts[kClusterCullCountSlotVisible];
        {
            void* const p =
                cmdList.lockBuffer(statsBuf.get(), 0u, sizeof(outStats), rhi::resource::ResourceLockMode::ReadOnly);
            gp::memory::copyMemory(&outStats, p, sizeof(outStats));
            cmdList.unlockBuffer(statsBuf.get());
        }
        gp::UInt32 occArgsRead[kClusterDagQueueArgsUintCount]{};
        {
            void* const p =
                cmdList.lockBuffer(occArgs.get(), 0u, sizeof(occArgsRead), rhi::resource::ResourceLockMode::ReadOnly);
            gp::memory::copyMemory(occArgsRead, p, sizeof(occArgsRead));
            cmdList.unlockBuffer(occArgs.get());
        }
        outOccludedNodes = occArgsRead[3u];

        gp::UInt32 swArgsRead[kSwClusterIndirectArgsUintCount]{};
        {
            void* const p =
                cmdList.lockBuffer(swArgsBuf.get(), 0u, sizeof(swArgsRead), rhi::resource::ResourceLockMode::ReadOnly);
            gp::memory::copyMemory(swArgsRead, p, sizeof(swArgsRead));
            cmdList.unlockBuffer(swArgsBuf.get());
        }
        outSwCount = swArgsRead[0u];
        EXPECT_EQ(swArgsRead[1u], 1u);
        EXPECT_EQ(swArgsRead[2u], 1u);

        outVisible.resize(outStats.clustersSelected);
        if (!outVisible.isEmpty())
        {
            void* const p = cmdList.lockBuffer(
                visClustersBuf.get(),
                0u,
                static_cast<gp::UInt32>(outVisible.size() * sizeof(VisibleCluster)),
                rhi::resource::ResourceLockMode::ReadOnly
            );
            gp::memory::copyMemory(outVisible.data(), p, outVisible.size() * sizeof(VisibleCluster));
            cmdList.unlockBuffer(visClustersBuf.get());
        }
    };

    gp::Vector<VisibleCluster> vis{};
    ClusterDagTraverseStats stats{};
    gp::UInt32 occCount = 0u;
    gp::UInt32 hwCount = 0u;
    gp::UInt32 swCount = 0u;

    // 1. Far camera (z = 400): selects single root cluster (12 triangles, tiny projected size -> SW classified!) with 0
    // cracks.
    runGpuBfs(Vec3{ 0.0f, 0.0f, 400.0f }, 0u, 1.0f, hzbClearTex.get(), false, vis, stats, occCount, hwCount, swCount);
    EXPECT_EQ(vis.size(), 1u);
    EXPECT_EQ(stats.visibleTriangles, 12u);
    EXPECT_EQ(countBoundaryCracks(dag, vis), 0u);
    EXPECT_EQ(swCount, 1u);
    EXPECT_NE(vis[0u].flags & kVisibleClusterFlagSwRaster, 0u);

    // 1b. Same far camera with `SplitSwRaster` enabled: SW cluster routes exclusively to SW indirect args (`hwCount ==
    // 0`, `swCount == 1`).
    runGpuBfs(
        Vec3{ 0.0f, 0.0f, 400.0f },
        static_cast<gp::UInt32>(ClusterCullFlags::SplitSwRaster),
        1.0f,
        hzbClearTex.get(),
        false,
        vis,
        stats,
        occCount,
        hwCount,
        swCount
    );
    EXPECT_EQ(hwCount, 0u);
    EXPECT_EQ(swCount, 1u);
    EXPECT_EQ(stats.clustersSelected, 1u);

    // 2. Mixed-LOD close-up off-axis camera (no frustum cull so full closed sphere is emitted):
    //    verifies GPU selects a genuine mixed-LOD cut (leaves on near pole + coarser clusters on far pole) with
    //    ZERO boundary cracks!
    runGpuBfs(Vec3{ 0.0f, 1.35f, 0.25f }, 0u, 14.0f, hzbClearTex.get(), false, vis, stats, occCount, hwCount, swCount);
    ASSERT_GT(vis.size(), 6u);
    EXPECT_LT(vis.size(), 96u);
    EXPECT_EQ(countBoundaryCracks(dag, vis), 0u);
    EXPECT_GT(hwCount, 0u);
    bool hasLeaf = false;
    bool hasCoarse = false;
    for (const VisibleCluster& vc: vis)
    {
        if (dag.clusterSourceGroups[vc.meshletIndex] == kClusterDagLeafSourceGroup)
        {
            hasLeaf = true;
        }
        else
        {
            hasCoarse = true;
        }
    }
    EXPECT_TRUE(hasLeaf && hasCoarse);

    // 3. Zoom sweep with Frustum culling + 1px LOD cut + SplitSwRaster: triangle count stays strictly bounded below
    //    full leaf count (3,072) and HW + SW counts partition all selected clusters cleanly.
    const gp::Float32 zoomDistances[4]{ 400.0f, 60.0f, 25.0f, 1.15f };
    for (const gp::Float32 dist: zoomDistances)
    {
        runGpuBfs(
            Vec3{ 0.0f, 0.0f, dist },
            static_cast<gp::UInt32>(ClusterCullFlags::Frustum | ClusterCullFlags::SplitSwRaster),
            1.0f,
            hzbClearTex.get(),
            false,
            vis,
            stats,
            occCount,
            hwCount,
            swCount
        );
        EXPECT_GT(stats.visibleTriangles, 0u) << "dist=" << dist;
        EXPECT_LT(stats.visibleTriangles, 3072u) << "dist=" << dist;
        EXPECT_EQ(hwCount + swCount, stats.clustersSelected) << "dist=" << dist;
    }

    // 4. Two-Pass Reverse-Z Hi-Z occlusion + disocclusion recovery:
    //    Pass 1 sees full occluder (`0.95`) -> culls root BVH node into `gPass1OccludedNodes`, 0 visible clusters.
    const gp::UInt32 hzbMask = static_cast<gp::UInt32>(ClusterCullFlags::HZB);
    runGpuBfs(
        Vec3{ 0.0f, 0.0f, 20.0f }, hzbMask, 1.0f, hzbOccludedTex.get(), false, vis, stats, occCount, hwCount, swCount
    );
    EXPECT_EQ(vis.size(), 0u);
    EXPECT_GT(stats.nodesHzbCulled, 0u);
    EXPECT_GT(occCount, 0u);

    //    Pass 2 re-traverses `gPass1OccludedNodes` against clear `HZBPass1` (`0.0`) -> 100% crack-free recovery!
    runGpuBfs(
        Vec3{ 0.0f, 0.0f, 20.0f }, hzbMask, 1.0f, hzbClearTex.get(), true, vis, stats, occCount, hwCount, swCount
    );
    EXPECT_GT(vis.size(), 0u);
    EXPECT_EQ(countBoundaryCracks(dag, vis), 0u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief Verifies CPU HW vs. SW cluster classification thresholds match `RND-1101` (`<= 4 px` triangles -> SW,
///        large triangles / alpha-masked / oversized bounds -> HW).
TEST(ClusterDagCutTest, ClassifyClusterSwRasterRoutesSmallAndLargeTriangles)
{
    // Sub-pixel / 1-4 px micropolygon clusters -> SW.
    EXPECT_TRUE(classifyClusterSwRaster(8.0f, 8.0f, 64u, false));      // avg edge ~1.4 px
    EXPECT_TRUE(classifyClusterSwRaster(20.0f, 20.0f, 100u, false));   // avg edge ~2.8 px
    EXPECT_TRUE(classifyClusterSwRaster(0.5f, 0.5f, 32u, false));      // sub-pixel

    // Large-triangle clusters -> HW.
    EXPECT_FALSE(classifyClusterSwRaster(120.0f, 120.0f, 64u, false));   // > 64 px bounds & large tris
    EXPECT_FALSE(classifyClusterSwRaster(40.0f, 40.0f, 16u, false));     // avg edge ~14 px > 4 px

    // Alpha-masked clusters always route to HW regardless of small screen size.
    EXPECT_FALSE(classifyClusterSwRaster(8.0f, 8.0f, 64u, true));
}

}   // namespace gp::renderer::tests
