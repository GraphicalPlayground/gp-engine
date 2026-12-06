// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ClusterPartitioner.hpp"
#include "meshoptimizer.h"
#include <algorithm>
#include <limits>

namespace gp::cooker
{

namespace
{

/// @brief Packed undirected mesh edge and the cluster that references it.
struct ClusterEdgeRef
{
public:
    UInt64 edgeKey{ 0u };
    UInt32 clusterIndex{ 0u };
};

/// @brief Encodes an undirected vertex pair `(a, b)` into a canonical 64-bit key.
/// @param[in] a First vertex index.
/// @param[in] b Second vertex index.
/// @return Canonical key with the smaller index in the high 32 bits.
[[nodiscard]] constexpr UInt64 makeUndirectedEdgeKey(const UInt32 a, const UInt32 b) noexcept
{
    const UInt32 lo = (a < b) ? a : b;
    const UInt32 hi = (a < b) ? b : a;
    return (static_cast<UInt64>(lo) << 32u) | static_cast<UInt64>(hi);
}

/// @brief Runs `meshopt_partitionClusters` on a subset of cluster indices and appends group IDs starting at
/// `groupOffset`.
/// @param[in] bucketClusters Input cluster indices belonging to this bucket.
/// @param[in] meshlets Full meshlet array.
/// @param[in] meshletVertices Flat vertex remap buffer.
/// @param[in] vertexPositions Optional pointer to tightly packed `Float32x3` positions (`nullptr` to disable spatial
/// fallback).
/// @param[in] vertexCount Total vertex count (`> maxVertexIndex`).
/// @param[in] positionStride Byte stride of `vertexPositions` (0 when `vertexPositions == nullptr`).
/// @param[in] targetGroupSize Target clusters per group (`>= 1`).
/// @param[in] groupOffset Base group ID added to this bucket's local partition IDs.
/// @param[in,out] outClusterGroupIds Global per-cluster group ID array.
/// @return Number of groups created for this bucket.
[[nodiscard]] UInt32 partitionBucket(
    const gp::ConstVectorView<UInt32> bucketClusters,
    const gp::ConstVectorView<rendercore::Meshlet> meshlets,
    const gp::ConstVectorView<UInt32> meshletVertices,
    const Float32* const vertexPositions,
    const USize vertexCount,
    const USize positionStride,
    const UInt32 targetGroupSize,
    const UInt32 groupOffset,
    gp::Vector<UInt32>& outClusterGroupIds
) noexcept
{
    const USize clusterCount = bucketClusters.size();
    if (clusterCount == 0u)
    {
        return 0u;
    }

    USize totalIndexCount = 0u;
    for (USize i = 0u; i < clusterCount; ++i)
    {
        totalIndexCount += meshlets[bucketClusters[i]].vertexCount;
    }

    gp::Vector<UInt32> clusterIndices{};
    clusterIndices.reserve(totalIndexCount);
    gp::Vector<UInt32> clusterIndexCounts{};
    clusterIndexCounts.resize(clusterCount, 0u);

    for (USize i = 0u; i < clusterCount; ++i)
    {
        const rendercore::Meshlet& meshlet = meshlets[bucketClusters[i]];
        clusterIndexCounts[i] = meshlet.vertexCount;
        clusterIndices.append(meshletVertices.data() + meshlet.vertexOffset, meshlet.vertexCount);
    }

    gp::Vector<UInt32> localGroupIds{};
    localGroupIds.resize(clusterCount, 0u);

    const USize groupCount = meshopt_partitionClusters(
        localGroupIds.data(),
        clusterIndices.data(),
        clusterIndices.size(),
        clusterIndexCounts.data(),
        clusterCount,
        vertexPositions,
        vertexCount,
        positionStride,
        static_cast<USize>(targetGroupSize)
    );

    for (USize i = 0u; i < clusterCount; ++i)
    {
        outClusterGroupIds[bucketClusters[i]] = groupOffset + localGroupIds[i];
    }

    return static_cast<UInt32>(groupCount);
}

}   // namespace

bool partitionClusters(
    const gp::ConstVectorView<rendercore::Meshlet> meshlets,
    const gp::ConstVectorView<UInt32> meshletVertices,
    const gp::ConstVectorView<rendercore::VertexPosition> positions,
    const ClusterPartitionSettings& settings,
    ClusterPartitionResult& outResult
) noexcept
{
    outResult = ClusterPartitionResult{};

    if (settings.targetGroupSize == 0u)
    {
        return false;
    }

    const USize clusterCount = meshlets.size();
    if (clusterCount == 0u)
    {
        return true;
    }

    // Validate every meshlet's vertex range and compute the upper vertex bound for `meshopt_partitionClusters`.
    UInt32 maxVertexIndex = 0u;
    bool hasMultipleMaterials = false;
    const UInt32 firstMaterialSlot = meshlets[0u].materialSlot;

    for (USize i = 0u; i < clusterCount; ++i)
    {
        const rendercore::Meshlet& meshlet = meshlets[i];
        if (meshlet.vertexCount == 0u)
        {
            return false;
        }
        const USize vertexEnd = static_cast<USize>(meshlet.vertexOffset) + static_cast<USize>(meshlet.vertexCount);
        if (vertexEnd > meshletVertices.size())
        {
            return false;
        }
        if (meshlet.materialSlot != firstMaterialSlot)
        {
            hasMultipleMaterials = true;
        }
        for (USize v = meshlet.vertexOffset; v < vertexEnd; ++v)
        {
            if (meshletVertices[v] > maxVertexIndex)
            {
                maxVertexIndex = meshletVertices[v];
            }
        }
    }

    const bool supplyPositions = settings.useSpatialBounds && !positions.isEmpty();
    if (supplyPositions && static_cast<USize>(maxVertexIndex) >= positions.size())
    {
        return false;
    }

    const Float32* const posPtr = supplyPositions ? &positions[0u].x : nullptr;
    const USize vertexCount = supplyPositions ? positions.size() : static_cast<USize>(maxVertexIndex) + 1u;
    const USize posStride = supplyPositions ? sizeof(rendercore::VertexPosition) : 0u;

    outResult.clusterGroupIds.resize(clusterCount, 0u);
    UInt32 totalGroups = 0u;

    if (!settings.respectMaterialSlots || !hasMultipleMaterials)
    {
        gp::Vector<UInt32> allClusters{};
        allClusters.resize(clusterCount, 0u);
        for (USize i = 0u; i < clusterCount; ++i)
        {
            allClusters[i] = static_cast<UInt32>(i);
        }
        totalGroups = partitionBucket(
            allClusters,
            meshlets,
            meshletVertices,
            posPtr,
            vertexCount,
            posStride,
            settings.targetGroupSize,
            0u,
            outResult.clusterGroupIds
        );
    }
    else
    {
        // Bucket cluster indices by `materialSlot` in deterministic first-seen order.
        gp::Vector<UInt32> uniqueMaterials{};
        for (USize i = 0u; i < clusterCount; ++i)
        {
            const UInt32 slot = meshlets[i].materialSlot;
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

        gp::Vector<UInt32> bucket{};
        for (USize m = 0u; m < uniqueMaterials.size(); ++m)
        {
            const UInt32 slot = uniqueMaterials[m];
            bucket.clear();
            for (USize i = 0u; i < clusterCount; ++i)
            {
                if (meshlets[i].materialSlot == slot)
                {
                    bucket.pushBack(static_cast<UInt32>(i));
                }
            }
            const UInt32 created = partitionBucket(
                bucket,
                meshlets,
                meshletVertices,
                posPtr,
                vertexCount,
                posStride,
                settings.targetGroupSize,
                totalGroups,
                outResult.clusterGroupIds
            );
            totalGroups += created;
        }
    }

    // Compact input cluster indices by group ID using an O(N) counting sort.
    outResult.groups.resize(totalGroups, ClusterPartitionGroup{});
    for (USize i = 0u; i < clusterCount; ++i)
    {
        const UInt32 groupId = outResult.clusterGroupIds[i];
        if (groupId >= totalGroups)
        {
            outResult = ClusterPartitionResult{};
            return false;
        }
        ++outResult.groups[groupId].clusterCount;
        outResult.groups[groupId].materialSlot = meshlets[i].materialSlot;
    }

    UInt32 runningOffset = 0u;
    UInt32 minSize = std::numeric_limits<UInt32>::max();
    UInt32 maxSize = 0u;
    gp::Vector<UInt32> writeCursors{};
    writeCursors.resize(totalGroups, 0u);

    for (UInt32 g = 0u; g < totalGroups; ++g)
    {
        outResult.groups[g].firstCluster = runningOffset;
        writeCursors[g] = runningOffset;
        const UInt32 count = outResult.groups[g].clusterCount;
        runningOffset += count;
        if (count > 0u)
        {
            minSize = (count < minSize) ? count : minSize;
            maxSize = (count > maxSize) ? count : maxSize;
        }
    }

    outResult.groupedClusterIndices.resize(clusterCount, 0u);
    for (USize i = 0u; i < clusterCount; ++i)
    {
        const UInt32 groupId = outResult.clusterGroupIds[i];
        const UInt32 dst = writeCursors[groupId]++;
        outResult.groupedClusterIndices[dst] = static_cast<UInt32>(i);
    }

    outResult.minGroupSize = (totalGroups > 0u && minSize != std::numeric_limits<UInt32>::max()) ? minSize : 0u;
    outResult.maxGroupSize = maxSize;
    return true;
}

ClusterPartitionBoundaryStats computeClusterPartitionBoundaryStats(
    const gp::ConstVectorView<rendercore::Meshlet> meshlets,
    const gp::ConstVectorView<UInt32> meshletVertices,
    const gp::ConstVectorView<UInt8> meshletTriangles,
    const gp::ConstVectorView<UInt32> clusterGroupIds
) noexcept
{
    ClusterPartitionBoundaryStats stats{};
    const USize clusterCount = meshlets.size();
    if (clusterCount == 0u || clusterGroupIds.size() != clusterCount)
    {
        return stats;
    }

    USize totalTriangles = 0u;
    for (USize c = 0u; c < clusterCount; ++c)
    {
        totalTriangles += meshlets[c].triangleCount;
    }

    gp::Vector<ClusterEdgeRef> edgeRefs{};
    edgeRefs.reserve(totalTriangles * 3u);

    for (USize c = 0u; c < clusterCount; ++c)
    {
        const rendercore::Meshlet& meshlet = meshlets[c];
        const USize triByteEnd = static_cast<USize>(meshlet.triangleOffset) +
                                 static_cast<USize>(meshlet.triangleCount) * rendercore::kMeshletTriangleStride;
        const USize vertEnd = static_cast<USize>(meshlet.vertexOffset) + static_cast<USize>(meshlet.vertexCount);
        if (triByteEnd > meshletTriangles.size() || vertEnd > meshletVertices.size())
        {
            return ClusterPartitionBoundaryStats{};
        }

        for (UInt32 t = 0u; t < meshlet.triangleCount; ++t)
        {
            const USize base = static_cast<USize>(meshlet.triangleOffset) + static_cast<USize>(t) * 3u;
            const UInt8 lv0 = meshletTriangles[base + 0u];
            const UInt8 lv1 = meshletTriangles[base + 1u];
            const UInt8 lv2 = meshletTriangles[base + 2u];
            if (lv0 >= meshlet.vertexCount || lv1 >= meshlet.vertexCount || lv2 >= meshlet.vertexCount)
            {
                return ClusterPartitionBoundaryStats{};
            }

            const UInt32 v0 = meshletVertices[meshlet.vertexOffset + lv0];
            const UInt32 v1 = meshletVertices[meshlet.vertexOffset + lv1];
            const UInt32 v2 = meshletVertices[meshlet.vertexOffset + lv2];

            edgeRefs.pushBack(ClusterEdgeRef{ makeUndirectedEdgeKey(v0, v1), static_cast<UInt32>(c) });
            edgeRefs.pushBack(ClusterEdgeRef{ makeUndirectedEdgeKey(v1, v2), static_cast<UInt32>(c) });
            edgeRefs.pushBack(ClusterEdgeRef{ makeUndirectedEdgeKey(v2, v0), static_cast<UInt32>(c) });
        }
    }

    if (edgeRefs.isEmpty())
    {
        return stats;
    }

    std::sort(
        edgeRefs.data(),
        edgeRefs.data() + edgeRefs.size(),
        [](const ClusterEdgeRef& lhs, const ClusterEdgeRef& rhs) noexcept -> bool
    {
        if (lhs.edgeKey != rhs.edgeKey)
        {
            return lhs.edgeKey < rhs.edgeKey;
        }
        return lhs.clusterIndex < rhs.clusterIndex;
    }
    );

    // Walk unique edge keys; count edges incident to >= 2 distinct clusters and classify intra- vs cross-group.
    USize i = 0u;
    while (i < edgeRefs.size())
    {
        const UInt64 key = edgeRefs[i].edgeKey;
        const UInt32 firstCluster = edgeRefs[i].clusterIndex;
        const UInt32 firstGroup = clusterGroupIds[firstCluster];
        UInt32 lastCluster = firstCluster;
        UInt32 distinctClusters = 1u;
        bool crossesGroup = false;

        ++i;
        while (i < edgeRefs.size() && edgeRefs[i].edgeKey == key)
        {
            const UInt32 cluster = edgeRefs[i].clusterIndex;
            if (cluster != lastCluster)
            {
                ++distinctClusters;
                lastCluster = cluster;
                if (clusterGroupIds[cluster] != firstGroup)
                {
                    crossesGroup = true;
                }
            }
            ++i;
        }

        if (distinctClusters >= 2u)
        {
            ++stats.totalInterClusterEdges;
            if (crossesGroup)
            {
                ++stats.crossGroupBoundaryEdges;
            }
            else
            {
                ++stats.intraGroupSharedEdges;
            }
        }
    }

    if (stats.totalInterClusterEdges > 0u)
    {
        stats.boundaryCutRatio =
            static_cast<Float32>(stats.crossGroupBoundaryEdges) / static_cast<Float32>(stats.totalInterClusterEdges);
    }
    return stats;
}

}   // namespace gp::cooker
