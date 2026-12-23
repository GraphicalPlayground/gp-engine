// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ClusterDagCooker.hpp"
#include "containers/maps/Map.hpp"
#include "CookParallel.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "meshoptimizer.h"
#include "templates/NumericLimits.hpp"
#include "TriangleDistance.hpp"
#include <cmath>

namespace gp::cooker
{

namespace
{

using Vec3 = math::Vector3<Float32>;

/// @brief Bounding sphere helper in local space.
struct LocalSphere
{
public:
    Vec3 center{ 0.0f };
    Float32 radius{ 0.0f };
};

/// @brief Active cluster carried between DAG levels while building bottom-up.
struct WorkingCluster
{
public:
    UInt32 clusterIndex{ 0u };   ///< Index into `ClusterDagData::clusters`.
    UInt32 sourceGroupIndex{ kClusterDagLeafSourceGroup };
    Float32 error{ 0.0f };       ///< Conservative monotonic error of this cluster (`0.0f` for leaves).
    LocalSphere errorSphere{};   ///< Enclosing sphere used when projecting `error`.
    UInt32 materialSlot{ 0u };
};

/// @brief Serialized trailer counts written between fixed-size per-cluster tables and variable-size vertex/triangle
/// pools.
struct ClusterDagPoolCounts
{
public:
    UInt32 clusterVertexCount{ 0u };
    UInt32 clusterTriangleByteCount{ 0u };
};

static_assert(sizeof(ClusterDagPoolCounts) == 8u);

/// @brief Merges two bounding spheres into a minimal conservative sphere enclosing both.
[[nodiscard]] LocalSphere mergeSpheres(const LocalSphere& a, const LocalSphere& b) noexcept
{
    const Vec3 delta = b.center - a.center;
    const Float32 distSq = delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
    const Float32 dist = gp::math::sqrt(distSq);

    if (a.radius >= dist + b.radius)
    {
        return a;
    }
    if (b.radius >= dist + a.radius)
    {
        return b;
    }

    const Float32 newRadius = 0.5f * (dist + a.radius + b.radius);
    const Float32 t = (dist > 1e-6f) ? ((newRadius - a.radius) / dist) : 0.0f;
    return LocalSphere{ a.center + delta * t, newRadius };
}

/// @brief Computes a conservative bounding sphere enclosing a list of spheres.
[[nodiscard]] LocalSphere computeEnclosingSphere(const gp::ConstVectorView<LocalSphere> spheres) noexcept
{
    if (spheres.isEmpty())
    {
        return LocalSphere{};
    }
    if (spheres.size() == 1u)
    {
        return spheres[0u];
    }

    // Use `meshopt_computeSphereBounds` for a tight initial enclosing sphere, then inflate conservatively for float
    // safety.
    gp::Vector<Float32> centersAndRadii{};
    centersAndRadii.resize(spheres.size() * 4u, 0.0f);
    for (USize i = 0u; i < spheres.size(); ++i)
    {
        centersAndRadii[i * 4u + 0u] = spheres[i].center.x;
        centersAndRadii[i * 4u + 1u] = spheres[i].center.y;
        centersAndRadii[i * 4u + 2u] = spheres[i].center.z;
        centersAndRadii[i * 4u + 3u] = spheres[i].radius;
    }

    const meshopt_Bounds merged = meshopt_computeSphereBounds(
        centersAndRadii.data(), spheres.size(), sizeof(Float32) * 4u, centersAndRadii.data() + 3u, sizeof(Float32) * 4u
    );
    LocalSphere result{
        Vec3{ merged.center[0], merged.center[1], merged.center[2] },
        merged.radius
    };

    // Guarantee exact containment of every input sphere (prevents floating-point rounding from shrinking a parent
    // sphere).
    for (USize i = 0u; i < spheres.size(); ++i)
    {
        const Vec3 d = spheres[i].center - result.center;
        const Float32 needed = gp::math::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) + spheres[i].radius;
        if (needed > result.radius)
        {
            result.radius = needed;
        }
    }
    return result;
}

/// @brief Finds the width of the connected piece each triangle belongs to.
/// @details The width is the surface divided by the longest extent: the side of a square panel, the thickness of a bar.
///          Losing the whole piece is not a larger error than that, however far away the next surface is.
/// @param[in] positions Mesh-local vertex positions.
/// @param[in] indices Triangle indices; corners at the same position are connected.
/// @param[out] outWidths Receives one width per triangle, in mesh units.
void computePieceWidths(
    const gp::ConstVectorView<rendercore::VertexPosition> positions,
    const gp::ConstVectorView<UInt32> indices,
    gp::Vector<Float32>& outWidths
) noexcept
{
    // Weld by position: sort the corners, then join each one to the first corner of its position.
    gp::Vector<UInt32> corners{};
    gp::Vector<UInt32> parents{};
    corners.reserve(indices.size());
    parents.reserve(indices.size());
    for (UInt32 i = 0u; i < indices.size(); ++i)
    {
        corners.pushBack(i);
        parents.pushBack(i - i % 3u);
    }
    corners.sort(
        [positions, indices](const UInt32 a, const UInt32 b) -> bool
    {
        const rendercore::VertexPosition& pa = positions[indices[a]];
        const rendercore::VertexPosition& pb = positions[indices[b]];
        return (pa.x != pb.x) ? (pa.x < pb.x) : ((pa.y != pb.y) ? (pa.y < pb.y) : (pa.z < pb.z));
    }
    );
    const auto findRoot = [&parents](UInt32 node) -> UInt32
    {
        while (parents[node] != node)
        {
            parents[node] = parents[parents[node]];
            node = parents[node];
        }
        return node;
    };
    for (USize i = 1u; i < corners.size(); ++i)
    {
        const rendercore::VertexPosition& pa = positions[indices[corners[i - 1u]]];
        const rendercore::VertexPosition& pb = positions[indices[corners[i]]];
        if (pa.x == pb.x && pa.y == pb.y && pa.z == pb.z)
        {
            parents[findRoot(corners[i])] = findRoot(corners[i - 1u]);
        }
    }

    struct Piece
    {
        Vec3 min{ gp::NumericLimits<Float32>::max() };
        Vec3 max{ -gp::NumericLimits<Float32>::max() };
        Float32 area{ 0.0f };
    };

    gp::Vector<Piece> pieces{};
    pieces.resize(indices.size(), Piece{});
    for (UInt32 t = 0u; t < indices.size(); t += 3u)
    {
        Piece& piece = pieces[findRoot(t)];
        Vec3 points[3]{};
        for (UInt32 k = 0u; k < 3u; ++k)
        {
            const rendercore::VertexPosition& p = positions[indices[t + k]];
            points[k] = Vec3{ p.x, p.y, p.z };
            piece.min = Vec3{ gp::math::min(piece.min.x, p.x),
                              gp::math::min(piece.min.y, p.y),
                              gp::math::min(piece.min.z, p.z) };
            piece.max = Vec3{ gp::math::max(piece.max.x, p.x),
                              gp::math::max(piece.max.y, p.y),
                              gp::math::max(piece.max.z, p.z) };
        }
        const Vec3 areaNormal = (points[1] - points[0]).cross(points[2] - points[0]);
        piece.area += 0.5f * gp::math::sqrt(areaNormal.dot(areaNormal));
    }

    outWidths.clear();
    outWidths.reserve(indices.size() / 3u);
    for (UInt32 t = 0u; t < indices.size(); t += 3u)
    {
        const Piece& piece = pieces[findRoot(t)];
        const Vec3 diagonal = piece.max - piece.min;
        const Float32 extent = gp::math::sqrt(diagonal.dot(diagonal));
        outWidths.pushBack((extent > 0.0f) ? piece.area / extent : 0.0f);
    }
}

/// @brief Largest distance from points spread over triangles `from` to the surface of triangles `to`.
/// @param[in] positions Mesh-local vertex positions.
/// @param[in] from Triangle indices to sample.
/// @param[in] to Triangle indices to measure against; may be empty when `limits` is not.
/// @param[in] limits Largest distance each triangle of `from` may report, or empty for no limit.
/// @return Largest distance found, in mesh units.
[[nodiscard]] Float32 measureSurfaceDistance(
    const gp::ConstVectorView<rendercore::VertexPosition> positions,
    const gp::ConstVectorView<UInt32> from,
    const gp::ConstVectorView<UInt32> to,
    const gp::ConstVectorView<Float32> limits
) noexcept
{
    constexpr UInt32 kSteps = 4u;   // 15 points per triangle.
    const auto getPoint = [positions](const UInt32 index) -> math::Vector3<Float64>
    {
        const rendercore::VertexPosition& p = positions[index];
        return math::Vector3<Float64>{ static_cast<Float64>(p.x),
                                       static_cast<Float64>(p.y),
                                       static_cast<Float64>(p.z) };
    };
    Float64 largestSq = 0.0;
    USize nearest = 0u;
    for (USize f = 0u; f < from.size(); f += 3u)
    {
        const Float64 limit =
            static_cast<Float64>(limits.isEmpty() ? gp::NumericLimits<Float32>::max() : limits[f / 3u]);
        const math::Vector3<Float64> a = getPoint(from[f]);
        const math::Vector3<Float64> ab = getPoint(from[f + 1u]) - a;
        const math::Vector3<Float64> ac = getPoint(from[f + 2u]) - a;
        for (UInt32 k = 0u; k < (kSteps + 1u) * (kSteps + 1u); ++k)
        {
            const UInt32 u = k % (kSteps + 1u);
            const UInt32 v = k / (kSteps + 1u);
            if (u + v > kSteps)
            {
                continue;
            }
            const math::Vector3<Float64> point =
                a + ab * (static_cast<Float64>(u) / kSteps) + ac * (static_cast<Float64>(v) / kSteps);
            // Start at the last nearest triangle, and stop once the point cannot raise the maximum.
            Float64 closestSq = limit * limit;
            const USize start = nearest;
            for (USize t = 0u; t < to.size() && closestSq > largestSq; t += 3u)
            {
                const USize tri = (start + t) % to.size();
                ClosestFeature feature = ClosestFeature::Face;
                const math::Vector3<Float64> delta =
                    point - closestPointOnTriangle(
                                point, getPoint(to[tri]), getPoint(to[tri + 1u]), getPoint(to[tri + 2u]), feature
                            );
                const Float64 distanceSq = delta.dot(delta);
                if (distanceSq < closestSq)
                {
                    closestSq = distanceSq;
                    nearest = tri;
                }
            }
            largestSq = gp::math::max(largestSq, closestSq);
        }
    }
    return static_cast<Float32>(gp::math::sqrt(largestSq));
}

/// @brief Builds meshlets from a triangle index list and appends them to `outDag` + `outWorking`.
void appendMeshletsFromTriangles(
    const gp::ConstVectorView<rendercore::VertexPosition> positions,
    const gp::ConstVectorView<UInt32> triIndices,
    const UInt32 materialSlot,
    const rendercore::MeshletFlags flags,
    const Float32 coneWeight,
    const UInt32 sourceGroupIndex,
    const Float32 inheritedError,
    const LocalSphere* const overrideErrorSphere,
    ClusterDagData& outDag,
    gp::Vector<WorkingCluster>& outWorking
) noexcept
{
    if (triIndices.size() < 3u)
    {
        return;
    }

    const USize maxMeshlets = meshopt_buildMeshletsBound(
        triIndices.size(), rendercore::kMaxMeshletVertices, rendercore::kMaxMeshletTriangles
    );
    gp::Vector<meshopt_Meshlet> meshlets{};
    gp::Vector<UInt32> meshletVertices{};
    gp::Vector<UInt8> meshletTriangles{};
    meshlets.resize(maxMeshlets);
    meshletVertices.resize(maxMeshlets * rendercore::kMaxMeshletVertices);
    meshletTriangles.resize(maxMeshlets * rendercore::kMaxMeshletTriangles * 3u);

    const USize meshletCount = meshopt_buildMeshlets(
        meshlets.data(),
        meshletVertices.data(),
        meshletTriangles.data(),
        triIndices.data(),
        triIndices.size(),
        &positions[0u].x,
        positions.size(),
        sizeof(rendercore::VertexPosition),
        rendercore::kMaxMeshletVertices,
        rendercore::kMaxMeshletTriangles,
        coneWeight
    );

    for (USize m = 0u; m < meshletCount; ++m)
    {
        const meshopt_Meshlet& src = meshlets[m];
        const meshopt_Bounds b = meshopt_computeMeshletBounds(
            meshletVertices.data() + src.vertex_offset,
            meshletTriangles.data() + src.triangle_offset,
            src.triangle_count,
            &positions[0u].x,
            positions.size(),
            sizeof(rendercore::VertexPosition)
        );

        rendercore::Meshlet dst{};
        dst.vertexOffset = static_cast<UInt32>(outDag.clusterVertices.size());
        dst.triangleOffset = static_cast<UInt32>(outDag.clusterTriangles.size());
        dst.vertexCount = static_cast<UInt8>(src.vertex_count);
        dst.triangleCount = static_cast<UInt8>(src.triangle_count);
        dst.flags = flags;
        dst.materialSlot = materialSlot;

        rendercore::MeshletBounds bounds{};
        bounds.center = Vec3{ b.center[0], b.center[1], b.center[2] };
        bounds.radius = b.radius;
        bounds.coneAxis = Vec3{ b.cone_axis[0], b.cone_axis[1], b.cone_axis[2] };
        bounds.coneCutoff = b.cone_cutoff;

        const UInt32 clusterIdx = static_cast<UInt32>(outDag.clusters.size());
        outDag.clusters.pushBack(dst);
        outDag.clusterBounds.pushBack(bounds);
        outDag.clusterSourceGroups.pushBack(sourceGroupIndex);

        outDag.clusterVertices.append(meshletVertices.data() + src.vertex_offset, src.vertex_count);
        const USize triBytes = static_cast<USize>(src.triangle_count) * 3u;
        outDag.clusterTriangles.append(meshletTriangles.data() + src.triangle_offset, triBytes);
        const USize aligned = (outDag.clusterTriangles.size() + rendercore::kMeshletTriangleAlignment - 1u) &
                              ~static_cast<USize>(rendercore::kMeshletTriangleAlignment - 1u);
        outDag.clusterTriangles.resize(aligned, 0u);

        WorkingCluster wc{};
        wc.clusterIndex = clusterIdx;
        wc.sourceGroupIndex = sourceGroupIndex;
        wc.error = inheritedError;
        wc.errorSphere =
            (overrideErrorSphere != nullptr) ? *overrideErrorSphere : LocalSphere{ bounds.center, bounds.radius };
        wc.materialSlot = materialSlot;
        outWorking.pushBack(wc);
    }
}

/// @brief Extracts global triangle indices for a single cluster in `dag`.
void extractClusterTriangles(
    const ClusterDagData& dag, const UInt32 clusterIdx, gp::Vector<UInt32>& outIndices
) noexcept
{
    const rendercore::Meshlet& m = dag.clusters[clusterIdx];
    const USize triCount = m.triangleCount;
    for (USize t = 0u; t < triCount; ++t)
    {
        const USize base = static_cast<USize>(m.triangleOffset) + t * 3u;
        outIndices.pushBack(dag.clusterVertices[m.vertexOffset + dag.clusterTriangles[base + 0u]]);
        outIndices.pushBack(dag.clusterVertices[m.vertexOffset + dag.clusterTriangles[base + 1u]]);
        outIndices.pushBack(dag.clusterVertices[m.vertexOffset + dag.clusterTriangles[base + 2u]]);
    }
}

/// @brief Inputs shared by every group of one DAG level.
struct GroupSimplifyInput
{
public:
    const ClusterDagData& dag;   ///< Clusters of this level and below; read-only while the groups run.
    const gp::ConstVectorView<rendercore::VertexPosition> meshPositions;
    const gp::ConstVectorView<math::Vector3F> meshNormals;   ///< One per position, or empty.
    const ClusterDagCookSettings& settings;
    UInt16 lodLevel{ 0u };
    bool isFinalMerge{ false };
};

/// @brief One simplified group and the parent clusters it was split into.
struct GroupSimplifyResult
{
public:
    rendercore::ClusterGroup group{};
    ClusterDagData parents{};   ///< Only the cluster arrays; offsets are relative to this result.
    gp::Vector<WorkingCluster> parentWorking{};
};

/// @brief Simplifies one group of clusters and splits the result into parent clusters.
/// @details Works on a compact copy of the group's own vertices. `meshopt_buildMeshlets` and `meshopt_simplifySloppy`
///          take time proportional to the vertex count they are given, so passing the whole mesh for each of its groups
///          makes the cook quadratic (minutes for a mesh with millions of vertices).
/// @param[in] input Level inputs.
/// @param[in] clusters Clusters of the group.
/// @param[in] materialSlot Material of the parent clusters.
/// @param[in] groupIndex Index the group will have in the DAG.
/// @param[out] outResult Receives the group and its parent clusters.
void simplifyGroup(
    const GroupSimplifyInput& input,
    const gp::ConstVectorView<WorkingCluster> clusters,
    const UInt32 materialSlot,
    const UInt32 groupIndex,
    GroupSimplifyResult& outResult
) noexcept
{
    const ClusterDagData& dag = input.dag;
    const ClusterDagCookSettings& settings = input.settings;
    const bool isFinalMerge = input.isFinalMerge;

    gp::Vector<UInt32> groupIndices{};
    gp::Vector<LocalSphere> childErrorSpheres{};
    gp::Vector<LocalSphere> childMeshletSpheres{};
    childErrorSpheres.reserve(clusters.size());
    childMeshletSpheres.reserve(clusters.size());
    Float32 maxChildError = 0.0f;
    for (const WorkingCluster& wc: clusters)
    {
        extractClusterTriangles(dag, wc.clusterIndex, groupIndices);
        childErrorSpheres.pushBack(wc.errorSphere);
        const rendercore::MeshletBounds& mb = dag.clusterBounds[wc.clusterIndex];
        childMeshletSpheres.pushBack(LocalSphere{ mb.center, mb.radius });
        maxChildError = gp::math::max(maxChildError, wc.error);
    }

    // Compact the vertices in first-use order; `groupIndices` becomes group-local.
    gp::Vector<UInt32> meshVertices{};
    gp::Vector<rendercore::VertexPosition> positions{};
    gp::Vector<math::Vector3F> normals{};
    gp::Map<UInt32, UInt32> localVertices{};
    for (UInt32& index: groupIndices)
    {
        const auto entry = localVertices.tryEmplace(index, static_cast<UInt32>(meshVertices.size()));
        if (entry.second)
        {
            meshVertices.pushBack(index);
            positions.pushBack(input.meshPositions[index]);
            if (!input.meshNormals.isEmpty())
            {
                normals.pushBack(input.meshNormals[index]);
            }
        }
        index = entry.first->second;
    }
    const Float32 simplifyScale =
        meshopt_simplifyScale(&positions[0u].x, positions.size(), sizeof(rendercore::VertexPosition));
    const Float32 normalWeights[3] = { settings.normalWeight, settings.normalWeight, settings.normalWeight };
    const Float32* const normalData = normals.isEmpty() ? nullptr : &normals[0u].x;
    const USize normalComponents = normals.isEmpty() ? 0u : 3u;

    const LocalSphere groupBounds = computeEnclosingSphere(childMeshletSpheres);
    const LocalSphere groupErrorSphere = computeEnclosingSphere(childErrorSpheres);

    // Simplify the group's interior by `simplifyRatio` (50%) with `meshopt_SimplifyLockBorder`.
    const USize srcTriCount = groupIndices.size() / 3u;
    const USize targetTriCount =
        isFinalMerge
            ? gp::math::min<USize>(
                  static_cast<USize>(rendercore::kMaxMeshletTriangles),
                  gp::math::max<USize>(
                      1u, static_cast<USize>(static_cast<Float32>(srcTriCount) * settings.simplifyRatio)
                  )
              )
            : gp::math::max<USize>(1u, static_cast<USize>(static_cast<Float32>(srcTriCount) * settings.simplifyRatio));
    const USize targetIndexCount = targetTriCount * 3u;

    gp::Vector<UInt32> simplifiedIndices{};
    simplifiedIndices.resize(groupIndices.size(), 0u);
    Float32 simpError = 0.0f;

    const UInt32 simplifyOptions = meshopt_SimplifyLockBorder | meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute;
    USize outIndexCount = meshopt_simplifyWithAttributes(
        simplifiedIndices.data(),
        groupIndices.data(),
        groupIndices.size(),
        &positions[0u].x,
        positions.size(),
        sizeof(rendercore::VertexPosition),
        normalData,
        sizeof(math::Vector3F),
        normalWeights,
        normalComponents,
        nullptr,
        targetIndexCount,
        rendercore::kClusterDagInfiniteError,
        simplifyOptions,
        &simpError
    );

    // Real-world glTF assets (flat-shaded architecture, UV seams, foliage, multi-material islands) have high
    // border-edge ratios where `meshopt_SimplifyLockBorder` cannot reduce triangle count. If a multi-cluster
    // group stalled (> 75% of input triangles left), relax border locking, then fall back to `simplifySloppy`
    // so the DAG is strictly guaranteed to converge in O(log N) levels with conservative monotonic error.
    const USize stallThreshold = (groupIndices.size() * 3u) / 4u;
    if (clusters.size() > 1u && outIndexCount > stallThreshold)
    {
        Float32 unlockedError = 0.0f;
        const USize unlockedCount = meshopt_simplifyWithAttributes(
            simplifiedIndices.data(),
            groupIndices.data(),
            groupIndices.size(),
            &positions[0u].x,
            positions.size(),
            sizeof(rendercore::VertexPosition),
            normalData,
            sizeof(math::Vector3F),
            normalWeights,
            normalComponents,
            nullptr,
            targetIndexCount,
            rendercore::kClusterDagInfiniteError,
            meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute,
            &unlockedError
        );
        if (unlockedCount >= 3u && unlockedCount < outIndexCount)
        {
            outIndexCount = unlockedCount;
            simpError = gp::math::max(simpError, unlockedError);
        }
    }
    if (clusters.size() > 1u && outIndexCount > stallThreshold)
    {
        Float32 sloppyRelError = 0.0f;
        const USize sloppyCount = meshopt_simplifySloppy(
            simplifiedIndices.data(),
            groupIndices.data(),
            groupIndices.size(),
            &positions[0u].x,
            positions.size(),
            sizeof(rendercore::VertexPosition),
            nullptr,
            targetIndexCount,
            1.0f,
            &sloppyRelError
        );
        if (sloppyCount >= 3u && sloppyCount < outIndexCount)
        {
            outIndexCount = sloppyCount;
            simpError = gp::math::max(simpError, sloppyRelError * simplifyScale);
        }
        else
        {
            // Guaranteed convergence fallback for pathological disconnected soups.
            const USize cappedCount = gp::math::max<USize>(3u, (targetIndexCount / 3u) * 3u);
            if (outIndexCount > cappedCount)
            {
                gp::memory::copyMemory(simplifiedIndices.data(), groupIndices.data(), cappedCount * sizeof(UInt32));
                outIndexCount = cappedCount;
                simpError = gp::math::max(simpError, groupBounds.radius);
            }
        }
    }

    // If this is the final root merge and simplification still exceeds 1 meshlet's triangle or vertex budget
    // (e.g. open mesh or disconnected islands), relax with `meshopt_simplifySloppy` to guarantee convergence
    // to 1 root cluster while keeping conservative error.
    const USize maxSingleRootTris = static_cast<USize>(rendercore::kMaxMeshletVertices) / 3u;
    if (isFinalMerge && outIndexCount > maxSingleRootTris * 3u)
    {
        // Count unique vertices referenced by `simplifiedIndices` to see if it already fits in 1 meshlet.
        gp::Vector<UInt32> uniqueVerts{};
        uniqueVerts.assign(simplifiedIndices.data(), outIndexCount);
        static_cast<void>(uniqueVerts.sortAndDeduplicate());
        const USize uniqueVertCount = uniqueVerts.size();
        if (outIndexCount > static_cast<USize>(rendercore::kMaxMeshletTriangles) * 3u ||
            uniqueVertCount > rendercore::kMaxMeshletVertices)
        {
            Float32 sloppyRelError = 0.0f;
            const USize sloppyCount = meshopt_simplifySloppy(
                simplifiedIndices.data(),
                groupIndices.data(),
                groupIndices.size(),
                &positions[0u].x,
                positions.size(),
                sizeof(rendercore::VertexPosition),
                nullptr,
                maxSingleRootTris * 3u,
                1.0f,
                &sloppyRelError
            );
            if (sloppyCount >= 3u && sloppyCount <= maxSingleRootTris * 3u)
            {
                outIndexCount = sloppyCount;
                simpError = gp::math::max(simpError, sloppyRelError * simplifyScale);
            }
            else
            {
                // Guaranteed fallback: retain first `maxSingleRootTris` triangles with conservative sphere
                // error.
                outIndexCount = gp::math::min<USize>(outIndexCount, maxSingleRootTris * 3u);
                simpError = gp::math::max(simpError, groupBounds.radius * 2.0f);
            }
        }
    }

    simplifiedIndices.resize(outIndexCount);

    // The simplifier reports the distance to the planes of the source triangles, which stays near zero when a
    // flat wall loses a piece or a window gets covered. Measure the real distance, both ways.
    gp::Vector<Float32> pieceWidths{};
    computePieceWidths(positions, groupIndices, pieceWidths);
    const Float32 surfaceError = gp::math::max(
        measureSurfaceDistance(positions, groupIndices, simplifiedIndices, pieceWidths),
        measureSurfaceDistance(positions, simplifiedIndices, groupIndices, {})
    );
    simpError = gp::math::max(simpError, surfaceError);

    // Conservative strictly monotonic parent error: `parentError > maxChildError`.
    Float32 parentError = rendercore::makeMonotonicParentError(simpError, maxChildError);
    if (parentError <= maxChildError)
    {
        parentError =
            (maxChildError > 0.0f) ? std::nextafter(maxChildError, rendercore::kClusterDagInfiniteError) : 1e-6f;
    }

    // Enclosing parent sphere must contain BOTH `groupErrorSphere` and `groupBounds` so screen-space projected
    // error is guaranteed monotonically non-decreasing up the DAG for every camera position!
    const LocalSphere parentSphere = mergeSpheres(groupBounds, groupErrorSphere);

    // Record the group descriptor (`firstCluster` will be compacted cleanly after this level).
    rendercore::ClusterGroup cg{};
    cg.boundsCenter = groupBounds.center;
    cg.boundsRadius = groupBounds.radius;
    cg.parentBoundsCenter = parentSphere.center;
    cg.parentBoundsRadius = parentSphere.radius;
    cg.clusterError = maxChildError;
    cg.parentError = parentError;
    cg.firstCluster = 0u;   // Assigned below when compacting this level's cluster slice.
    cg.clusterCount = static_cast<UInt16>(clusters.size());
    cg.lodLevel = input.lodLevel;
    outResult.group = cg;

    // Re-split simplified triangles into parent clusters for the next level, back on mesh vertices.
    appendMeshletsFromTriangles(
        positions,
        simplifiedIndices,
        materialSlot,
        rendercore::MeshletFlags::None,
        settings.meshletConeWeight,
        groupIndex,
        parentError,
        &parentSphere,
        outResult.parents,
        outResult.parentWorking
    );
    for (UInt32& vertex: outResult.parents.clusterVertices)
    {
        vertex = meshVertices[vertex];
    }
}

/// @brief Appends the parent clusters of one group to the DAG and to the next level.
/// @param[in] result Simplified group.
/// @param[in,out] ioDag DAG receiving the group and its parent clusters.
/// @param[in,out] ioNextLevel Next level's working clusters.
void appendGroup(
    const GroupSimplifyResult& result, ClusterDagData& ioDag, gp::Vector<WorkingCluster>& ioNextLevel
) noexcept
{
    const UInt32 firstCluster = static_cast<UInt32>(ioDag.clusters.size());
    const UInt32 firstVertex = static_cast<UInt32>(ioDag.clusterVertices.size());
    const UInt32 firstTriangleByte = static_cast<UInt32>(ioDag.clusterTriangles.size());
    const ClusterDagData& parents = result.parents;

    ioDag.groups.pushBack(result.group);
    for (rendercore::Meshlet cluster: parents.clusters)
    {
        cluster.vertexOffset += firstVertex;
        cluster.triangleOffset += firstTriangleByte;
        ioDag.clusters.pushBack(cluster);
    }
    ioDag.clusterBounds.append(parents.clusterBounds.data(), parents.clusterBounds.size());
    ioDag.clusterSourceGroups.append(parents.clusterSourceGroups.data(), parents.clusterSourceGroups.size());
    ioDag.clusterVertices.append(parents.clusterVertices.data(), parents.clusterVertices.size());
    ioDag.clusterTriangles.append(parents.clusterTriangles.data(), parents.clusterTriangles.size());
    for (WorkingCluster working: result.parentWorking)
    {
        working.clusterIndex += firstCluster;
        ioNextLevel.pushBack(working);
    }
}

/// @brief Builds a top-down 4-wide BVH (`ClusterHierarchyNode`s) over `outDag.groups` with root at `nodes[0]`.
void buildHierarchyBvh(ClusterDagData& outDag) noexcept
{
    outDag.nodes.clear();
    const USize groupCount = outDag.groups.size();
    if (groupCount == 0u)
    {
        return;
    }

    // Build levels bottom-up first, then reverse into top-down order so `nodes[0]` is always the root.
    gp::Vector<gp::Vector<rendercore::ClusterHierarchyNode>> levels{};

    // Level 0 (BVH leaves): pack contiguous groups in chunks of `kClusterHierarchyBranchingFactor`.
    gp::Vector<rendercore::ClusterHierarchyNode> leafLevel{};
    for (USize g = 0u; g < groupCount; g += rendercore::kClusterHierarchyBranchingFactor)
    {
        const USize count = gp::math::min<USize>(rendercore::kClusterHierarchyBranchingFactor, groupCount - g);
        gp::Vector<LocalSphere> childSpheres{};
        childSpheres.reserve(count);
        Float32 maxParentErr = 0.0f;
        Float32 minClusterErr = rendercore::kClusterDagInfiniteError;

        for (USize k = 0u; k < count; ++k)
        {
            const rendercore::ClusterGroup& grp = outDag.groups[g + k];
            const LocalSphere sA{ grp.boundsCenter, grp.boundsRadius };
            const LocalSphere sB{ grp.parentBoundsCenter, grp.parentBoundsRadius };
            childSpheres.pushBack(mergeSpheres(sA, sB));
            if (grp.parentError > maxParentErr)
            {
                maxParentErr = grp.parentError;
            }
            if (grp.clusterError < minClusterErr)
            {
                minClusterErr = grp.clusterError;
            }
        }

        const LocalSphere nodeSphere = computeEnclosingSphere(childSpheres);
        rendercore::ClusterHierarchyNode leaf{};
        leaf.boundsCenter = nodeSphere.center;
        leaf.boundsRadius = nodeSphere.radius;
        leaf.maxParentError = maxParentErr;
        leaf.minClusterError = minClusterErr;
        leaf.childOffset = static_cast<UInt32>(g);
        leaf.childCount = static_cast<UInt16>(count);
        leaf.flags = rendercore::ClusterHierarchyNodeFlags::Leaf;
        leafLevel.pushBack(leaf);
    }
    levels.pushBack(leafLevel);

    // Build internal levels bottom-up until a single root node remains.
    while (levels[levels.size() - 1u].size() > 1u)
    {
        const gp::Vector<rendercore::ClusterHierarchyNode>& prev = levels[levels.size() - 1u];
        gp::Vector<rendercore::ClusterHierarchyNode> next{};
        for (USize i = 0u; i < prev.size(); i += rendercore::kClusterHierarchyBranchingFactor)
        {
            const USize count = gp::math::min<USize>(rendercore::kClusterHierarchyBranchingFactor, prev.size() - i);
            gp::Vector<LocalSphere> childSpheres{};
            childSpheres.reserve(count);
            Float32 maxParentErr = 0.0f;
            Float32 minClusterErr = rendercore::kClusterDagInfiniteError;

            for (USize k = 0u; k < count; ++k)
            {
                const rendercore::ClusterHierarchyNode& child = prev[i + k];
                childSpheres.pushBack(LocalSphere{ child.boundsCenter, child.boundsRadius });
                if (child.maxParentError > maxParentErr)
                {
                    maxParentErr = child.maxParentError;
                }
                if (child.minClusterError < minClusterErr)
                {
                    minClusterErr = child.minClusterError;
                }
            }

            const LocalSphere nodeSphere = computeEnclosingSphere(childSpheres);
            rendercore::ClusterHierarchyNode node{};
            node.boundsCenter = nodeSphere.center;
            node.boundsRadius = nodeSphere.radius;
            node.maxParentError = maxParentErr;
            node.minClusterError = minClusterErr;
            node.childOffset = static_cast<UInt32>(i);   // Patched below once top-down offsets are known.
            node.childCount = static_cast<UInt16>(count);
            node.flags = rendercore::ClusterHierarchyNodeFlags::None;
            next.pushBack(node);
        }
        levels.pushBack(next);
    }

    // Flatten top-down (`levels[top]` at index 0, `levels[0]` at the end) and fix up internal `childOffset`s.
    gp::Vector<UInt32> levelBaseOffsets{};
    levelBaseOffsets.resize(levels.size(), 0u);
    UInt32 runningOffset = 0u;
    for (USize rev = levels.size(); rev > 0u; --rev)
    {
        const USize lvl = rev - 1u;
        levelBaseOffsets[lvl] = runningOffset;
        runningOffset += static_cast<UInt32>(levels[lvl].size());
    }

    outDag.nodes.reserve(runningOffset);
    for (USize rev = levels.size(); rev > 0u; --rev)
    {
        const USize lvl = rev - 1u;
        const gp::Vector<rendercore::ClusterHierarchyNode>& srcLevel = levels[lvl];
        for (USize i = 0u; i < srcLevel.size(); ++i)
        {
            rendercore::ClusterHierarchyNode node = srcLevel[i];
            if ((node.flags & rendercore::ClusterHierarchyNodeFlags::Leaf) ==
                rendercore::ClusterHierarchyNodeFlags::None)
            {
                node.childOffset += levelBaseOffsets[lvl - 1u];
            }
            outDag.nodes.pushBack(node);
        }
    }
}

/// @brief Appends raw bytes of a trivially copyable array into `outBytes`.
template <typename InType>
void appendPodArray(gp::Vector<UInt8>& outBytes, const gp::ConstVectorView<InType> items) noexcept
{
    static_assert(std::is_trivially_copyable_v<InType>);
    if (items.isEmpty())
    {
        return;
    }
    const UInt8* const src = reinterpret_cast<const UInt8*>(items.data());
    outBytes.append(src, items.size() * sizeof(InType));
}

/// @brief Reads a trivially copyable array of `count` items from `bytes` at `cursor`, advancing `cursor`.
template <typename InType>
[[nodiscard]] bool readPodArray(
    const gp::ConstVectorView<UInt8> bytes, USize& cursor, const USize count, gp::Vector<InType>& outItems
) noexcept
{
    static_assert(std::is_trivially_copyable_v<InType>);
    const USize byteSize = count * sizeof(InType);
    if (cursor > bytes.size() || byteSize > bytes.size() - cursor)
    {
        return false;
    }
    outItems.resize(count);
    if (byteSize > 0u)
    {
        gp::memory::copyMemory(outItems.data(), bytes.data() + cursor, byteSize);
    }
    cursor += byteSize;
    return true;
}

/// @brief Evaluates projected pixel error of a sphere/error pair from `cameraPosition`.
[[nodiscard]] Float32 evaluateProjectedError(
    const Vec3& sphereCenter,
    const Float32 sphereRadius,
    const Float32 error,
    const Vec3& cameraPosition,
    const Float32 projScale
) noexcept
{
    const Vec3 d = sphereCenter - cameraPosition;
    const Float32 distToCenter = gp::math::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    const Float32 distToSurface = (distToCenter > sphereRadius) ? (distToCenter - sphereRadius) : 0.0f;
    return rendercore::computeProjectedClusterError(error, distToSurface, projScale);
}

}   // namespace

bool buildClusterDag(
    const gp::ConstVectorView<rendercore::VertexPosition> positions,
    const gp::ConstVectorView<UInt32> indices,
    const gp::ConstVectorView<UInt32> triangleMaterialSlots,
    const ClusterDagCookSettings& settings,
    ClusterDagData& outDag,
    const gp::ConstVectorView<math::Vector3F> normals,
    gp::thread::JobSystem* const jobSystem
) noexcept
{
    outDag = ClusterDagData{};

    if (positions.isEmpty() || indices.size() < 3u || (indices.size() % 3u) != 0u)
    {
        return false;
    }
    const USize triCount = indices.size() / 3u;
    if (!triangleMaterialSlots.isEmpty() && triangleMaterialSlots.size() != triCount)
    {
        return false;
    }
    if (settings.targetGroupSize < 2u || settings.simplifyRatio <= 0.0f || settings.simplifyRatio >= 1.0f)
    {
        return false;
    }
    if (!normals.isEmpty() && normals.size() != positions.size())
    {
        return false;
    }
    for (USize i = 0u; i < indices.size(); ++i)
    {
        if (indices[i] >= positions.size())
        {
            return false;
        }
    }

    // 1. Build LOD 0 leaf meshlets grouped by material slot.
    gp::Vector<WorkingCluster> currentLevel{};
    if (triangleMaterialSlots.isEmpty())
    {
        appendMeshletsFromTriangles(
            positions,
            indices,
            0u,
            rendercore::MeshletFlags::LeafCluster,
            settings.meshletConeWeight,
            kClusterDagLeafSourceGroup,
            0.0f,
            nullptr,
            outDag,
            currentLevel
        );
    }
    else
    {
        gp::Vector<UInt32> uniqueMaterials{};
        for (USize t = 0u; t < triCount; ++t)
        {
            const UInt32 slot = triangleMaterialSlots[t];
            bool found = false;
            for (USize m = 0u; m < uniqueMaterials.size(); ++m)
            {
                if (uniqueMaterials[m] == slot)
                {
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                uniqueMaterials.pushBack(slot);
            }
        }
        gp::Vector<UInt32> matIndices{};
        for (USize m = 0u; m < uniqueMaterials.size(); ++m)
        {
            const UInt32 slot = uniqueMaterials[m];
            matIndices.clear();
            for (USize t = 0u; t < triCount; ++t)
            {
                if (triangleMaterialSlots[t] == slot)
                {
                    matIndices.pushBack(indices[t * 3u + 0u]);
                    matIndices.pushBack(indices[t * 3u + 1u]);
                    matIndices.pushBack(indices[t * 3u + 2u]);
                }
            }
            appendMeshletsFromTriangles(
                positions,
                matIndices,
                slot,
                rendercore::MeshletFlags::LeafCluster,
                settings.meshletConeWeight,
                kClusterDagLeafSourceGroup,
                0.0f,
                nullptr,
                outDag,
                currentLevel
            );
        }
    }

    if (currentLevel.isEmpty())
    {
        return false;
    }

    // Reorder `outDag.clusters` per group so each `ClusterGroup` owns a contiguous `[firstCluster, firstCluster +
    // count)` range! We build into a fresh ordered cluster storage as each level's groups are finalized.
    UInt16 lodLevel = 0u;
    UInt32 activeTargetGroupSize = settings.targetGroupSize;
    constexpr UInt16 kMaxDagLevels = 32u;

    while (currentLevel.size() > 1u && lodLevel < kMaxDagLevels)
    {
        // Build a compact view of the current level's meshlets for `partitionClusters`.
        gp::Vector<rendercore::Meshlet> levelMeshlets{};
        levelMeshlets.reserve(currentLevel.size());
        for (USize i = 0u; i < currentLevel.size(); ++i)
        {
            levelMeshlets.pushBack(outDag.clusters[currentLevel[i].clusterIndex]);
        }

        ClusterPartitionSettings partSettings{};
        partSettings.targetGroupSize = activeTargetGroupSize;
        partSettings.useSpatialBounds = true;
        partSettings.respectMaterialSlots = (currentLevel.size() > activeTargetGroupSize);

        ClusterPartitionResult partResult{};
        if (currentLevel.size() <= activeTargetGroupSize)
        {
            // Final root convergence: merge all remaining clusters into a single group even across disconnected
            // components or distinct material slots.
            ClusterPartitionGroup singleGroup{};
            singleGroup.firstCluster = 0u;
            singleGroup.clusterCount = static_cast<UInt32>(currentLevel.size());
            singleGroup.materialSlot = levelMeshlets[0u].materialSlot;
            partResult.groups.pushBack(singleGroup);
            partResult.groupedClusterIndices.resize(currentLevel.size(), 0u);
            partResult.clusterGroupIds.resize(currentLevel.size(), 0u);
            for (USize i = 0u; i < currentLevel.size(); ++i)
            {
                partResult.groupedClusterIndices[i] = static_cast<UInt32>(i);
            }
            partResult.minGroupSize = singleGroup.clusterCount;
            partResult.maxGroupSize = singleGroup.clusterCount;
        }
        else
        {
            if (!partitionClusters(levelMeshlets, outDag.clusterVertices, positions, partSettings, partResult))
            {
                return false;
            }
            // If disconnected components prevented `meshopt_partitionClusters` from merging any clusters, fall back to
            // grouping in contiguous chunks of `activeTargetGroupSize` so the DAG strictly converges.
            if (partResult.groups.size() >= currentLevel.size())
            {
                partResult = ClusterPartitionResult{};
                partResult.groupedClusterIndices.resize(currentLevel.size(), 0u);
                partResult.clusterGroupIds.resize(currentLevel.size(), 0u);
                for (USize start = 0u; start < currentLevel.size(); start += activeTargetGroupSize)
                {
                    const USize end = gp::math::min<USize>(start + activeTargetGroupSize, currentLevel.size());
                    const UInt32 gid = static_cast<UInt32>(partResult.groups.size());
                    ClusterPartitionGroup chunk{};
                    chunk.firstCluster = static_cast<UInt32>(start);
                    chunk.clusterCount = static_cast<UInt32>(end - start);
                    chunk.materialSlot = levelMeshlets[start].materialSlot;
                    partResult.groups.pushBack(chunk);
                    for (USize i = start; i < end; ++i)
                    {
                        partResult.groupedClusterIndices[i] = static_cast<UInt32>(i);
                        partResult.clusterGroupIds[i] = gid;
                    }
                }
            }
        }

        // If partitioning produced a single group covering all remaining clusters, allow full root convergence.
        const bool isFinalMerge = (partResult.groups.size() == 1u);

        // Groups only read this level, so they simplify in parallel; appending in group order keeps the DAG identical
        // whatever the thread count.
        const GroupSimplifyInput groupInput{ outDag, positions, normals, settings, lodLevel, isFinalMerge };
        const UInt32 firstGroup = static_cast<UInt32>(outDag.groups.size());
        gp::Vector<GroupSimplifyResult> groupResults{};
        groupResults.resize(partResult.groups.size());
        cookInParallel(
            jobSystem,
            static_cast<UInt32>(partResult.groups.size()),
            gp::thread::kMaxParallelForBatches,
            [&groupInput, &partResult, &currentLevel, &groupResults, firstGroup](const UInt32 g) -> void
        {
            const ClusterPartitionGroup& pg = partResult.groups[g];
            gp::Vector<WorkingCluster> clusters{};
            clusters.reserve(pg.clusterCount);
            for (UInt32 k = 0u; k < pg.clusterCount; ++k)
            {
                clusters.pushBack(currentLevel[partResult.groupedClusterIndices[pg.firstCluster + k]]);
            }
            simplifyGroup(groupInput, clusters, pg.materialSlot, firstGroup + g, groupResults[g]);
        }
        );

        gp::Vector<WorkingCluster> nextLevel{};
        for (const GroupSimplifyResult& result: groupResults)
        {
            appendGroup(result, outDag, nextLevel);
        }

        // Reorder this level's clusters in-place so every `ClusterGroup` created on this level owns a contiguous
        // `[firstCluster, firstCluster + clusterCount)` range in `outDag.clusters`!
        const UInt32 levelFirstCluster = currentLevel[0u].clusterIndex;
        gp::Vector<rendercore::Meshlet> reorderedClusters{};
        gp::Vector<rendercore::MeshletBounds> reorderedBounds{};
        gp::Vector<UInt32> reorderedSources{};
        reorderedClusters.reserve(currentLevel.size());
        reorderedBounds.reserve(currentLevel.size());
        reorderedSources.reserve(currentLevel.size());

        const USize levelFirstGroup = outDag.groups.size() - partResult.groups.size();
        UInt32 writeCursor = levelFirstCluster;
        for (USize g = 0u; g < partResult.groups.size(); ++g)
        {
            const ClusterPartitionGroup& pg = partResult.groups[g];
            outDag.groups[levelFirstGroup + g].firstCluster = writeCursor;
            for (UInt32 k = 0u; k < pg.clusterCount; ++k)
            {
                const UInt32 oldIdx = currentLevel[partResult.groupedClusterIndices[pg.firstCluster + k]].clusterIndex;
                reorderedClusters.pushBack(outDag.clusters[oldIdx]);
                reorderedBounds.pushBack(outDag.clusterBounds[oldIdx]);
                reorderedSources.pushBack(outDag.clusterSourceGroups[oldIdx]);
                ++writeCursor;
            }
        }
        for (USize i = 0u; i < currentLevel.size(); ++i)
        {
            outDag.clusters[levelFirstCluster + i] = reorderedClusters[i];
            outDag.clusterBounds[levelFirstCluster + i] = reorderedBounds[i];
            outDag.clusterSourceGroups[levelFirstCluster + i] = reorderedSources[i];
        }

        if (nextLevel.isEmpty())
        {
            return false;
        }

        // Guarantee convergence even on pathological high-border meshes by growing group size if cluster count stalled.
        if (nextLevel.size() >= currentLevel.size())
        {
            activeTargetGroupSize = gp::math::min<UInt32>(activeTargetGroupSize * 2u, rendercore::kMaxClustersPerGroup);
        }
        else
        {
            activeTargetGroupSize = settings.targetGroupSize;
        }

        currentLevel = nextLevel;
        ++lodLevel;
    }

    // Emit the final root group (1 root cluster, `parentError = FLT_MAX` so root never disappears).
    if (currentLevel.size() != 1u)
    {
        return false;
    }

    const WorkingCluster& rootWc = currentLevel[0u];
    const rendercore::MeshletBounds& rootMb = outDag.clusterBounds[rootWc.clusterIndex];
    const LocalSphere rootSphere = mergeSpheres(LocalSphere{ rootMb.center, rootMb.radius }, rootWc.errorSphere);

    const UInt32 rootGroupIndex = static_cast<UInt32>(outDag.groups.size());
    rendercore::ClusterGroup rootGroup{};
    rootGroup.boundsCenter = rootSphere.center;
    rootGroup.boundsRadius = rootSphere.radius;
    rootGroup.parentBoundsCenter = rootSphere.center;
    rootGroup.parentBoundsRadius = rootSphere.radius;
    rootGroup.clusterError = rootWc.error;
    rootGroup.parentError = rendercore::kClusterDagInfiniteError;
    rootGroup.firstCluster = rootWc.clusterIndex;
    rootGroup.clusterCount = 1u;
    rootGroup.lodLevel = lodLevel;
    outDag.groups.pushBack(rootGroup);

    // Build 4-wide BVH over all groups (`nodes[0]` = root).
    buildHierarchyBvh(outDag);

    outDag.header.nodeCount = static_cast<UInt32>(outDag.nodes.size());
    outDag.header.groupCount = static_cast<UInt32>(outDag.groups.size());
    outDag.header.clusterCount = static_cast<UInt32>(outDag.clusters.size());
    outDag.header.maxLodLevel = static_cast<UInt32>(lodLevel);
    outDag.header.rootNodeIndex = 0u;
    outDag.header.rootGroupIndex = rootGroupIndex;
    outDag.header.flags = 0u;
    outDag.header.reserved = 0u;
    return true;
}

bool serializeClusterDag(const ClusterDagData& dag, gp::Vector<UInt8>& outBytes) noexcept
{
    outBytes.clear();

    if (dag.nodes.size() != dag.header.nodeCount || dag.groups.size() != dag.header.groupCount ||
        dag.clusters.size() != dag.header.clusterCount || dag.clusterBounds.size() != dag.header.clusterCount ||
        dag.clusterSourceGroups.size() != dag.header.clusterCount)
    {
        return false;
    }

    const ClusterDagPoolCounts poolCounts{ static_cast<UInt32>(dag.clusterVertices.size()),
                                           static_cast<UInt32>(dag.clusterTriangles.size()) };

    const USize totalBytes =
        sizeof(rendercore::ClusterDagHeader) + dag.nodes.size() * sizeof(rendercore::ClusterHierarchyNode) +
        dag.groups.size() * sizeof(rendercore::ClusterGroup) + dag.clusters.size() * sizeof(rendercore::Meshlet) +
        dag.clusterBounds.size() * sizeof(rendercore::MeshletBounds) + dag.clusterSourceGroups.size() * sizeof(UInt32) +
        sizeof(ClusterDagPoolCounts) + dag.clusterVertices.size() * sizeof(UInt32) +
        dag.clusterTriangles.size() * sizeof(UInt8);
    outBytes.reserve(totalBytes);

    appendPodArray(outBytes, gp::ConstVectorView<rendercore::ClusterDagHeader>(&dag.header, 1u));
    appendPodArray(outBytes, gp::ConstVectorView<rendercore::ClusterHierarchyNode>(dag.nodes));
    appendPodArray(outBytes, gp::ConstVectorView<rendercore::ClusterGroup>(dag.groups));
    appendPodArray(outBytes, gp::ConstVectorView<rendercore::Meshlet>(dag.clusters));
    appendPodArray(outBytes, gp::ConstVectorView<rendercore::MeshletBounds>(dag.clusterBounds));
    appendPodArray(outBytes, gp::ConstVectorView<UInt32>(dag.clusterSourceGroups));
    appendPodArray(outBytes, gp::ConstVectorView<ClusterDagPoolCounts>(&poolCounts, 1u));
    appendPodArray(outBytes, gp::ConstVectorView<UInt32>(dag.clusterVertices));
    appendPodArray(outBytes, gp::ConstVectorView<UInt8>(dag.clusterTriangles));
    return true;
}

bool deserializeClusterDag(const gp::ConstVectorView<UInt8> bytes, ClusterDagData& outDag) noexcept
{
    outDag = ClusterDagData{};
    if (bytes.size() < sizeof(rendercore::ClusterDagHeader))
    {
        return false;
    }

    USize cursor = 0u;
    gp::memory::copyMemory(&outDag.header, bytes.data(), sizeof(outDag.header));
    cursor += sizeof(outDag.header);

    if (!readPodArray(bytes, cursor, outDag.header.nodeCount, outDag.nodes) ||
        !readPodArray(bytes, cursor, outDag.header.groupCount, outDag.groups) ||
        !readPodArray(bytes, cursor, outDag.header.clusterCount, outDag.clusters) ||
        !readPodArray(bytes, cursor, outDag.header.clusterCount, outDag.clusterBounds) ||
        !readPodArray(bytes, cursor, outDag.header.clusterCount, outDag.clusterSourceGroups))
    {
        outDag = ClusterDagData{};
        return false;
    }

    if (cursor > bytes.size() || sizeof(ClusterDagPoolCounts) > bytes.size() - cursor)
    {
        outDag = ClusterDagData{};
        return false;
    }
    ClusterDagPoolCounts poolCounts{};
    gp::memory::copyMemory(&poolCounts, bytes.data() + cursor, sizeof(poolCounts));
    cursor += sizeof(poolCounts);

    if (!readPodArray(bytes, cursor, poolCounts.clusterVertexCount, outDag.clusterVertices) ||
        !readPodArray(bytes, cursor, poolCounts.clusterTriangleByteCount, outDag.clusterTriangles) ||
        cursor != bytes.size())
    {
        outDag = ClusterDagData{};
        return false;
    }

    return true;
}

bool writeClusterDagChunk(const ClusterDagData& dag, AssetBlobWriter& writer) noexcept
{
    gp::Vector<UInt8> bytes{};
    if (!serializeClusterDag(dag, bytes))
    {
        return false;
    }
    writer.addChunk(asset::ChunkType::ClusterDag, bytes);
    return true;
}

void selectClusterDagCut(
    const ClusterDagData& dag,
    const Vec3& cameraPosition,
    const Float32 projScale,
    const Float32 pixelErrorThreshold,
    gp::Vector<UInt32>& outClusterIndices
) noexcept
{
    outClusterIndices.clear();
    if (dag.nodes.isEmpty() || dag.groups.isEmpty() || dag.clusters.isEmpty())
    {
        return;
    }

    gp::Vector<UInt32> nodeStack{};
    nodeStack.pushBack(dag.header.rootNodeIndex);

    while (!nodeStack.isEmpty())
    {
        const UInt32 nodeIdx = nodeStack[nodeStack.size() - 1u];
        nodeStack.popBack();
        const rendercore::ClusterHierarchyNode& node = dag.nodes[nodeIdx];

        // Conservative subtree early-out: if even the largest `parentError` in this subtree projects <= threshold,
        // every group in this subtree has already been superseded by a coarser ancestor.
        const Float32 maxProjParentErr = evaluateProjectedError(
            node.boundsCenter, node.boundsRadius, node.maxParentError, cameraPosition, projScale
        );
        if (maxProjParentErr <= pixelErrorThreshold)
        {
            continue;
        }

        if ((node.flags & rendercore::ClusterHierarchyNodeFlags::Leaf) == rendercore::ClusterHierarchyNodeFlags::None)
        {
            for (UInt32 k = 0u; k < node.childCount; ++k)
            {
                nodeStack.pushBack(node.childOffset + k);
            }
            continue;
        }

        // Leaf node: test each `ClusterGroup` and its member clusters using the exact dual cut predicate.
        for (UInt32 k = 0u; k < node.childCount; ++k)
        {
            const rendercore::ClusterGroup& group = dag.groups[node.childOffset + k];
            const Float32 projParentErr = evaluateProjectedError(
                group.parentBoundsCenter, group.parentBoundsRadius, group.parentError, cameraPosition, projScale
            );
            if (projParentErr <= pixelErrorThreshold)
            {
                continue;
            }

            for (UInt32 c = 0u; c < group.clusterCount; ++c)
            {
                const UInt32 clusterIdx = group.firstCluster + c;
                const UInt32 srcGroupIdx = dag.clusterSourceGroups[clusterIdx];
                Float32 projSelfErr = 0.0f;
                if (srcGroupIdx != kClusterDagLeafSourceGroup)
                {
                    const rendercore::ClusterGroup& srcGroup = dag.groups[srcGroupIdx];
                    projSelfErr = evaluateProjectedError(
                        srcGroup.parentBoundsCenter,
                        srcGroup.parentBoundsRadius,
                        srcGroup.parentError,
                        cameraPosition,
                        projScale
                    );
                }
                if (projSelfErr <= pixelErrorThreshold)
                {
                    outClusterIndices.pushBack(clusterIdx);
                }
            }
        }
    }
}

}   // namespace gp::cooker
