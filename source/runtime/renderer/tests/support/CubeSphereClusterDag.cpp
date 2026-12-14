// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "CubeSphereClusterDag.hpp"
#include "containers/maps/Map.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/geometry/primitives/Frustum.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "memory/Memory.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"

namespace gp::renderer::tests
{

namespace
{

using Vec3 = gp::math::Vector3<gp::Float32>;

/// @brief Bounding sphere used while building the procedural DAG.
struct LocalSphere
{
public:
    Vec3 center{ 0.0f };
    gp::Float32 radius{ 0.0f };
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

}   // namespace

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

gp::UInt32 deepenCubeSphereDagBvh(ProceduralCubeSphereDag& dag, const gp::UInt32 extraLevels)
{
    gp::UInt32 rootIndex = 0u;
    for (gp::UInt32 level = 0u; level < extraLevels; ++level)
    {
        rendercore::ClusterHierarchyNode wrapper = dag.nodes[rootIndex];
        wrapper.childOffset = rootIndex;
        wrapper.childCount = 1u;
        wrapper.flags = rendercore::ClusterHierarchyNodeFlags::None;
        rootIndex = static_cast<gp::UInt32>(dag.nodes.size());
        dag.nodes.pushBack(wrapper);
    }
    return rootIndex;
}

gp::Vector<rendercore::VisibleCluster>
    filterVisibleClusters(const gp::Vector<rendercore::VisibleCluster>& visibleClusters, const gp::UInt32 instanceIndex)
{
    gp::Vector<rendercore::VisibleCluster> filtered{};
    for (const rendercore::VisibleCluster& cluster: visibleClusters)
    {
        if (cluster.instanceIndex == instanceIndex)
        {
            filtered.pushBack(cluster);
        }
    }
    return filtered;
}

/// @brief Counts open/unmatched undirected edges (incidence != 2) across GPU-emitted `VisibleCluster`s.
gp::UInt32 countBoundaryCracks(
    const ProceduralCubeSphereDag& dag, const gp::Vector<rendercore::VisibleCluster>& visibleClusters
)
{
    gp::Vector<gp::UInt64> edges{};
    for (const rendercore::VisibleCluster& vc: visibleClusters)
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

}   // namespace gp::renderer::tests
