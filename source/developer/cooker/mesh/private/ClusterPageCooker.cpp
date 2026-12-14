// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ClusterPageCooker.hpp"
#include "AssetEnums.hpp"
#include "containers/arrays/Vector.hpp"
#include "io/AssetCompression.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "templates/NumericLimits.hpp"
#include <utility>

namespace gp::cooker
{

namespace
{

/// @brief Computes exact serialized byte size of a `ClusterPage` given its cluster, vertex, and triangle counts.
[[nodiscard]] UInt32 computePagePayloadBytes(
    const UInt32 clusterCount, const UInt32 vertexCount, const UInt32 triangleBytes, const bool hasAttributes
) noexcept
{
    UInt32 offset = static_cast<UInt32>(sizeof(rendercore::ClusterPageHeader));
    offset = rendercore::alignClusterPageOffset(offset, rendercore::kClusterPageSectionAlignment);
    offset += clusterCount * static_cast<UInt32>(sizeof(rendercore::Meshlet));
    offset = rendercore::alignClusterPageOffset(offset, rendercore::kClusterPageSectionAlignment);
    offset += clusterCount * static_cast<UInt32>(sizeof(rendercore::MeshletBounds));
    offset = rendercore::alignClusterPageOffset(offset, rendercore::kClusterPageSectionAlignment);
    offset += clusterCount * static_cast<UInt32>(sizeof(rendercore::ClusterPositionQuantization));
    offset = rendercore::alignClusterPageOffset(offset, rendercore::kClusterPageSectionAlignment);
    offset += vertexCount * static_cast<UInt32>(sizeof(rendercore::QuantizedClusterPosition));
    offset = rendercore::alignClusterPageOffset(offset, rendercore::kClusterPageSectionAlignment);
    offset += triangleBytes;
    offset = rendercore::alignClusterPageOffset(offset, rendercore::kClusterPageSectionAlignment);
    if (hasAttributes)
    {
        offset += clusterCount * static_cast<UInt32>(sizeof(rendercore::UVScaleBias));
        offset = rendercore::alignClusterPageOffset(offset, rendercore::kClusterPageSectionAlignment);
        offset += vertexCount * static_cast<UInt32>(sizeof(rendercore::VertexTangentFrame));
        offset = rendercore::alignClusterPageOffset(offset, rendercore::kClusterPageSectionAlignment);
        offset += vertexCount * static_cast<UInt32>(sizeof(rendercore::VertexUV));
        offset = rendercore::alignClusterPageOffset(offset, rendercore::kClusterPageSectionAlignment);
    }
    return offset;
}

/// @brief Computes aligned triangle byte size for one `Meshlet`.
[[nodiscard]] UInt32 getClusterTriangleBytes(const rendercore::Meshlet& meshlet) noexcept
{
    const UInt32 rawBytes = static_cast<UInt32>(meshlet.triangleCount) * rendercore::kMeshletTriangleStride;
    return rendercore::alignClusterPageOffset(rawBytes, rendercore::kMeshletTriangleAlignment);
}

/// @brief Staging representation of one page while assigning clusters.
struct PendingPage
{
    gp::Vector<UInt32> clusterIndices{};
    gp::Vector<UInt32> groupIndices{};
    UInt32 vertexCount{ 0u };
    UInt32 triangleBytes{ 0u };
    UInt16 minLodLevel{ 0xFFFFu };
    UInt16 maxLodLevel{ 0u };
    rendercore::ClusterPageFlags flags{ rendercore::ClusterPageFlags::StreamingPage };
};

/// @brief Appends a trivially-copyable array to `outBytes`.
template <typename T>
void appendPodArray(gp::Vector<UInt8>& outBytes, const T* const data, const USize count) noexcept
{
    if (count == 0u)
    {
        return;
    }
    const USize byteSize = count * sizeof(T);
    const USize oldSize = outBytes.size();
    outBytes.resize(oldSize + byteSize);
    gp::memory::copyMemory(outBytes.data() + oldSize, data, byteSize);
}

/// @brief Pads `outBytes` with zeroes up to `targetSize`.
void padBytesTo(gp::Vector<UInt8>& outBytes, const USize targetSize) noexcept
{
    if (outBytes.size() < targetSize)
    {
        const USize oldSize = outBytes.size();
        outBytes.resize(targetSize);
        gp::memory::setMemory(outBytes.data() + oldSize, 0, targetSize - oldSize);
    }
}

/// @brief Reads `count` trivially-copyable elements from `bytes` at `cursor`, advancing `cursor`.
template <typename T>
[[nodiscard]] bool
    readPodArray(const gp::ConstVectorView<UInt8> bytes, USize& cursor, T* const outData, const USize count) noexcept
{
    const USize byteSize = count * sizeof(T);
    if (cursor > bytes.size() || byteSize > (bytes.size() - cursor))
    {
        return false;
    }
    if (byteSize > 0u)
    {
        gp::memory::copyMemory(outData, bytes.data() + cursor, byteSize);
        cursor += byteSize;
    }
    return true;
}

}   // namespace

bool buildClusterPages(
    const ClusterDagData& dag,
    const gp::ConstVectorView<rendercore::VertexPosition> positions,
    const ClusterPageCookSettings& settings,
    ClusterPagesData& outPages
) noexcept
{
    return buildClusterPages(dag, positions, ClusterPageAttributeStreams{}, settings, outPages);
}

bool buildClusterPages(
    const ClusterDagData& dag,
    const gp::ConstVectorView<rendercore::VertexPosition> positions,
    const ClusterPageAttributeStreams& attributes,
    const ClusterPageCookSettings& settings,
    ClusterPagesData& outPages
) noexcept
{
    outPages = ClusterPagesData{};

    if (settings.maxPageBytes < kClusterPageMinConfigurableBytes ||
        settings.maxPageBytes > rendercore::kClusterPageMaxBytes)
    {
        return false;
    }
    if (dag.clusters.isEmpty() || dag.groups.isEmpty() || positions.isEmpty() ||
        dag.clusters.size() != dag.clusterBounds.size() || dag.clusters.size() != dag.clusterSourceGroups.size() ||
        dag.header.rootGroupIndex >= dag.groups.size() || dag.header.clusterCount != dag.clusters.size() ||
        dag.header.groupCount != dag.groups.size())
    {
        return false;
    }

    const bool hasAttributes = !attributes.tangentFrames.isEmpty() || !attributes.uv0.isEmpty();
    if (hasAttributes)
    {
        if (attributes.tangentFrames.size() != positions.size() || attributes.uv0.size() != positions.size())
        {
            return false;
        }
        if (!attributes.clusterUvScaleBias.isEmpty() && attributes.clusterUvScaleBias.size() != 1u &&
            attributes.clusterUvScaleBias.size() != dag.clusters.size())
        {
            return false;
        }
    }

    const UInt32 clusterCount = static_cast<UInt32>(dag.clusters.size());
    const UInt32 groupCount = static_cast<UInt32>(dag.groups.size());

    // Validate every cluster's vertex/triangle ranges and map each cluster to its owning group.
    gp::Vector<UInt32> clusterToGroup(clusterCount, rendercore::kClusterPageInvalidIndex);
    for (UInt32 g = 0u; g < groupCount; ++g)
    {
        const rendercore::ClusterGroup& grp = dag.groups[g];
        if (grp.clusterCount == 0u || grp.firstCluster >= clusterCount ||
            (grp.firstCluster + grp.clusterCount) > clusterCount)
        {
            return false;
        }
        for (UInt32 i = 0u; i < grp.clusterCount; ++i)
        {
            const UInt32 c = grp.firstCluster + i;
            if (clusterToGroup[c] != rendercore::kClusterPageInvalidIndex)
            {
                return false;
            }
            clusterToGroup[c] = g;
        }
    }

    for (UInt32 c = 0u; c < clusterCount; ++c)
    {
        if (clusterToGroup[c] == rendercore::kClusterPageInvalidIndex)
        {
            return false;
        }
        const rendercore::Meshlet& m = dag.clusters[c];
        if (m.vertexCount == 0u || m.triangleCount == 0u)
        {
            return false;
        }
        const UInt32 triBytes = getClusterTriangleBytes(m);
        if ((static_cast<USize>(m.vertexOffset) + m.vertexCount) > dag.clusterVertices.size() ||
            (static_cast<USize>(m.triangleOffset) + triBytes) > dag.clusterTriangles.size())
        {
            return false;
        }
        for (UInt32 v = 0u; v < m.vertexCount; ++v)
        {
            if (dag.clusterVertices[m.vertexOffset + v] >= positions.size())
            {
                return false;
            }
        }
        // Reject if a single cluster cannot fit inside an empty page.
        if (computePagePayloadBytes(1u, m.vertexCount, triBytes, hasAttributes) > settings.maxPageBytes)
        {
            return false;
        }
    }

    // Order groups: root group FIRST (always lands in Page 0), then descending `lodLevel` so coarse levels stay near
    // the front of the page stream.
    gp::Vector<UInt32> orderedGroups(groupCount);
    for (UInt32 g = 0u; g < groupCount; ++g)
    {
        orderedGroups[g] = g;
    }
    const UInt32 rootGroupIndex = dag.header.rootGroupIndex;
    orderedGroups.sort(
        [&dag, rootGroupIndex](const UInt32 a, const UInt32 b) noexcept -> bool
    {
        if (a == rootGroupIndex)
        {
            return true;
        }
        if (b == rootGroupIndex)
        {
            return false;
        }
        if (dag.groups[a].lodLevel != dag.groups[b].lodLevel)
        {
            return dag.groups[a].lodLevel > dag.groups[b].lodLevel;
        }
        return a < b;
    }
    );

    // Pack ordered groups into fixed-size `<= settings.maxPageBytes` pages.
    // Page 0 is the always-resident root page (`RootPage`); pages 1..N-1 are `StreamingPage`s.
    gp::Vector<PendingPage> pendingPages;
    pendingPages.emplaceBack();
    pendingPages.back().flags = rendercore::ClusterPageFlags::RootPage;

    for (const UInt32 g: orderedGroups)
    {
        const rendercore::ClusterGroup& grp = dag.groups[g];
        UInt32 groupVerts = 0u;
        UInt32 groupTriBytes = 0u;
        for (UInt32 i = 0u; i < grp.clusterCount; ++i)
        {
            const rendercore::Meshlet& m = dag.clusters[grp.firstCluster + i];
            groupVerts += m.vertexCount;
            groupTriBytes += getClusterTriangleBytes(m);
        }

        const UInt32 wholeGroupOnEmpty =
            computePagePayloadBytes(grp.clusterCount, groupVerts, groupTriBytes, hasAttributes);
        if (wholeGroupOnEmpty <= settings.maxPageBytes)
        {
            PendingPage& cur = pendingPages.back();
            const UInt32 candidateBytes = computePagePayloadBytes(
                static_cast<UInt32>(cur.clusterIndices.size()) + grp.clusterCount,
                cur.vertexCount + groupVerts,
                cur.triangleBytes + groupTriBytes,
                hasAttributes
            );
            if (!cur.clusterIndices.isEmpty() && candidateBytes > settings.maxPageBytes)
            {
                pendingPages.emplaceBack();
                pendingPages.back().flags = rendercore::ClusterPageFlags::StreamingPage;
            }
            PendingPage& dst = pendingPages.back();
            dst.groupIndices.pushBack(g);
            dst.minLodLevel = gp::math::min(dst.minLodLevel, grp.lodLevel);
            dst.maxLodLevel = gp::math::max(dst.maxLodLevel, grp.lodLevel);
            for (UInt32 i = 0u; i < grp.clusterCount; ++i)
            {
                const UInt32 c = grp.firstCluster + i;
                dst.clusterIndices.pushBack(c);
                dst.vertexCount += dag.clusters[c].vertexCount;
                dst.triangleBytes += getClusterTriangleBytes(dag.clusters[c]);
            }
        }
        else
        {
            // Rare case: a single group exceeds `maxPageBytes` (e.g. tiny test budget); split per cluster while still
            // guaranteeing every page `<= settings.maxPageBytes`.
            for (UInt32 i = 0u; i < grp.clusterCount; ++i)
            {
                const UInt32 c = grp.firstCluster + i;
                const rendercore::Meshlet& m = dag.clusters[c];
                const UInt32 triBytes = getClusterTriangleBytes(m);
                PendingPage& cur = pendingPages.back();
                const UInt32 candidateBytes = computePagePayloadBytes(
                    static_cast<UInt32>(cur.clusterIndices.size()) + 1u,
                    cur.vertexCount + m.vertexCount,
                    cur.triangleBytes + triBytes,
                    hasAttributes
                );
                if (!cur.clusterIndices.isEmpty() && candidateBytes > settings.maxPageBytes)
                {
                    pendingPages.emplaceBack();
                    pendingPages.back().flags = rendercore::ClusterPageFlags::StreamingPage;
                }
                PendingPage& dst = pendingPages.back();
                if (dst.groupIndices.isEmpty() || dst.groupIndices.back() != g)
                {
                    dst.groupIndices.pushBack(g);
                }
                dst.minLodLevel = gp::math::min(dst.minLodLevel, grp.lodLevel);
                dst.maxLodLevel = gp::math::max(dst.maxLodLevel, grp.lodLevel);
                dst.clusterIndices.pushBack(c);
                dst.vertexCount += m.vertexCount;
                dst.triangleBytes += triBytes;
            }
        }
    }

    const UInt32 pageCount = static_cast<UInt32>(pendingPages.size());
    outPages.directory.resize(pageCount);
    outPages.pages.resize(pageCount);
    outPages.fixups.resize(clusterCount);

    // Populate cluster-to-page fixups first so parent-page links can be resolved in O(N).
    for (UInt32 p = 0u; p < pageCount; ++p)
    {
        const PendingPage& src = pendingPages[p];
        for (UInt32 localIdx = 0u; localIdx < static_cast<UInt32>(src.clusterIndices.size()); ++localIdx)
        {
            const UInt32 c = src.clusterIndices[localIdx];
            outPages.fixups[c].pageIndex = p;
            outPages.fixups[c].localClusterIndex = localIdx;
            outPages.fixups[c].groupIndex = clusterToGroup[c];
            outPages.fixups[c].parentPageIndex = rendercore::kClusterPageInvalidIndex;
        }
    }

    // Resolve each group's parent page via `dag.clusterSourceGroups` (parent cluster `pc` has `sourceGroup == g`).
    gp::Vector<UInt32> groupParentPage(groupCount, rendercore::kClusterPageInvalidIndex);
    for (UInt32 pc = 0u; pc < clusterCount; ++pc)
    {
        const UInt32 childGroup = dag.clusterSourceGroups[pc];
        if (childGroup < groupCount && groupParentPage[childGroup] == rendercore::kClusterPageInvalidIndex)
        {
            groupParentPage[childGroup] = outPages.fixups[pc].pageIndex;
        }
    }
    for (UInt32 c = 0u; c < clusterCount; ++c)
    {
        const UInt32 g = outPages.fixups[c].groupIndex;
        outPages.fixups[c].parentPageIndex = groupParentPage[g];
    }

    // Page dependencies. A group's simplified clusters are re-partitioned into several parent groups, so a group can
    // have parent clusters in more than one page (`parentPageIndex` above keeps only the first): collect them all.
    gp::Vector<gp::Vector<UInt32>> groupPartPages(groupCount);
    gp::Vector<gp::Vector<UInt32>> groupParentPages(groupCount);
    for (UInt32 c = 0u; c < clusterCount; ++c)
    {
        groupPartPages[outPages.fixups[c].groupIndex].pushBack(outPages.fixups[c].pageIndex);
        const UInt32 childGroup = dag.clusterSourceGroups[c];
        if (childGroup < groupCount)
        {
            groupParentPages[childGroup].pushBack(outPages.fixups[c].pageIndex);
        }
    }

    const auto collectPages = [](const gp::Vector<UInt32>& groups,
                                 const gp::Vector<gp::Vector<UInt32>>& pagesPerGroup,
                                 const UInt32 selfPage) -> gp::Vector<UInt32>
    {
        gp::Vector<UInt32> result;
        for (const UInt32 g: groups)
        {
            for (const UInt32 page: pagesPerGroup[g])
            {
                if (page != selfPage)
                {
                    result.pushBack(page);
                }
            }
        }
        static_cast<void>(result.sortAndDeduplicate());
        return result;
    };

    outPages.dependencyRanges.resize(pageCount);
    for (UInt32 p = 0u; p < pageCount; ++p)
    {
        const gp::Vector<UInt32> parents = collectPages(pendingPages[p].groupIndices, groupParentPages, p);
        const gp::Vector<UInt32> parts = collectPages(pendingPages[p].groupIndices, groupPartPages, p);
        if (parents.size() > gp::NumericLimits<UInt16>::max() || parts.size() > gp::NumericLimits<UInt16>::max())
        {
            outPages = ClusterPagesData{};
            return false;
        }

        rendercore::ClusterPageDependencyRange& range = outPages.dependencyRanges[p];
        range.firstDependency = static_cast<UInt32>(outPages.dependencyPages.size());
        range.parentCount = static_cast<UInt16>(parents.size());
        range.partCount = static_cast<UInt16>(parts.size());
        outPages.dependencyPages.append(parents.data(), parents.size());
        outPages.dependencyPages.append(parts.data(), parts.size());
    }

    // Serialize each self-contained `ClusterPage` binary payload and populate its directory entry.
    UInt32 runningPageOffset = 0u;
    for (UInt32 p = 0u; p < pageCount; ++p)
    {
        const PendingPage& src = pendingPages[p];
        const UInt32 localClusterCount = static_cast<UInt32>(src.clusterIndices.size());

        gp::Vector<rendercore::Meshlet> pageMeshlets(localClusterCount);
        gp::Vector<rendercore::MeshletBounds> pageBounds(localClusterCount);
        gp::Vector<rendercore::ClusterPositionQuantization> pageQuants(localClusterCount);
        gp::Vector<rendercore::UVScaleBias> pageUvScaleBias;
        if (hasAttributes)
        {
            pageUvScaleBias.resize(localClusterCount);
        }
        gp::Vector<rendercore::QuantizedClusterPosition> pagePositions;
        pagePositions.reserve(src.vertexCount);
        gp::Vector<rendercore::VertexTangentFrame> pageTangents;
        gp::Vector<rendercore::VertexUV> pageUv0;
        if (hasAttributes)
        {
            pageTangents.reserve(src.vertexCount);
            pageUv0.reserve(src.vertexCount);
        }
        gp::Vector<UInt8> pageTriangles;
        pageTriangles.reserve(src.triangleBytes);

        UInt32 minClusterIdx = gp::NumericLimits<UInt32>::max();
        for (UInt32 localIdx = 0u; localIdx < localClusterCount; ++localIdx)
        {
            const UInt32 c = src.clusterIndices[localIdx];
            minClusterIdx = gp::math::min(minClusterIdx, c);

            const rendercore::Meshlet& srcMeshlet = dag.clusters[c];
            const UInt32 triBytes = getClusterTriangleBytes(srcMeshlet);

            // Compute tight local AABB for this cluster's vertices and quantize to 32-bit `11-11-10`.
            math::Vector3<Float32> aabbMin{ gp::NumericLimits<Float32>::max() };
            math::Vector3<Float32> aabbMax{ -gp::NumericLimits<Float32>::max() };
            for (UInt32 v = 0u; v < srcMeshlet.vertexCount; ++v)
            {
                const rendercore::VertexPosition& vp = positions[dag.clusterVertices[srcMeshlet.vertexOffset + v]];
                aabbMin.x = gp::math::min(aabbMin.x, vp.x);
                aabbMin.y = gp::math::min(aabbMin.y, vp.y);
                aabbMin.z = gp::math::min(aabbMin.z, vp.z);
                aabbMax.x = gp::math::max(aabbMax.x, vp.x);
                aabbMax.y = gp::math::max(aabbMax.y, vp.y);
                aabbMax.z = gp::math::max(aabbMax.z, vp.z);
            }
            const rendercore::ClusterPositionQuantization quant =
                rendercore::computeClusterPositionQuantization(aabbMin, aabbMax);
            pageQuants[localIdx] = quant;

            if (hasAttributes)
            {
                if (attributes.clusterUvScaleBias.size() == dag.clusters.size())
                {
                    pageUvScaleBias[localIdx] = attributes.clusterUvScaleBias[c];
                }
                else if (attributes.clusterUvScaleBias.size() == 1u)
                {
                    pageUvScaleBias[localIdx] = attributes.clusterUvScaleBias[0u];
                }
                else
                {
                    pageUvScaleBias[localIdx] = rendercore::UVScaleBias{};
                }
            }

            // Rewrite `Meshlet` with page-local vertex and triangle offsets.
            rendercore::Meshlet localMeshlet = srcMeshlet;
            localMeshlet.vertexOffset = static_cast<UInt32>(pagePositions.size());
            localMeshlet.triangleOffset = static_cast<UInt32>(pageTriangles.size());
            pageMeshlets[localIdx] = localMeshlet;
            pageBounds[localIdx] = dag.clusterBounds[c];

            for (UInt32 v = 0u; v < srcMeshlet.vertexCount; ++v)
            {
                const UInt32 srcVertIdx = dag.clusterVertices[srcMeshlet.vertexOffset + v];
                const rendercore::VertexPosition& vp = positions[srcVertIdx];
                const math::Vector3<Float32> pos{ vp.x, vp.y, vp.z };
                pagePositions.pushBack(rendercore::packClusterPosition(pos, quant));
                if (hasAttributes)
                {
                    pageTangents.pushBack(attributes.tangentFrames[srcVertIdx]);
                    pageUv0.pushBack(attributes.uv0[srcVertIdx]);
                }
            }
            const UInt8* const srcTriPtr = dag.clusterTriangles.data() + srcMeshlet.triangleOffset;
            pageTriangles.insert(pageTriangles.end(), srcTriPtr, srcTriPtr + triBytes);
        }

        // Compute section offsets inside the page.
        rendercore::ClusterPageHeader hdr{};
        hdr.pageIndex = p;
        hdr.clusterCount = localClusterCount;
        hdr.vertexCount = static_cast<UInt32>(pagePositions.size());
        hdr.triangleBytes = static_cast<UInt32>(pageTriangles.size());

        UInt32 cursor = rendercore::alignClusterPageOffset(
            static_cast<UInt32>(sizeof(rendercore::ClusterPageHeader)), rendercore::kClusterPageSectionAlignment
        );
        hdr.clusterTableOffset = cursor;
        cursor = rendercore::alignClusterPageOffset(
            cursor + localClusterCount * static_cast<UInt32>(sizeof(rendercore::Meshlet)),
            rendercore::kClusterPageSectionAlignment
        );
        hdr.boundsTableOffset = cursor;
        cursor = rendercore::alignClusterPageOffset(
            cursor + localClusterCount * static_cast<UInt32>(sizeof(rendercore::MeshletBounds)),
            rendercore::kClusterPageSectionAlignment
        );
        hdr.quantTableOffset = cursor;
        cursor = rendercore::alignClusterPageOffset(
            cursor + localClusterCount * static_cast<UInt32>(sizeof(rendercore::ClusterPositionQuantization)),
            rendercore::kClusterPageSectionAlignment
        );
        hdr.positionStreamOffset = cursor;
        cursor = rendercore::alignClusterPageOffset(
            cursor + hdr.vertexCount * static_cast<UInt32>(sizeof(rendercore::QuantizedClusterPosition)),
            rendercore::kClusterPageSectionAlignment
        );
        hdr.triangleStreamOffset = cursor;
        cursor =
            rendercore::alignClusterPageOffset(cursor + hdr.triangleBytes, rendercore::kClusterPageSectionAlignment);

        rendercore::ClusterPageFlags pageFlags = src.flags;
        if (hasAttributes)
        {
            pageFlags |= rendercore::ClusterPageFlags::HasAttributes;
            hdr.uvScaleBiasTableOffset = cursor;
            cursor = rendercore::alignClusterPageOffset(
                cursor + localClusterCount * static_cast<UInt32>(sizeof(rendercore::UVScaleBias)),
                rendercore::kClusterPageSectionAlignment
            );
            hdr.tangentStreamOffset = cursor;
            cursor = rendercore::alignClusterPageOffset(
                cursor + hdr.vertexCount * static_cast<UInt32>(sizeof(rendercore::VertexTangentFrame)),
                rendercore::kClusterPageSectionAlignment
            );
            hdr.uv0StreamOffset = cursor;
            cursor = rendercore::alignClusterPageOffset(
                cursor + hdr.vertexCount * static_cast<UInt32>(sizeof(rendercore::VertexUV)),
                rendercore::kClusterPageSectionAlignment
            );
        }
        hdr.payloadBytes = cursor;
        hdr.flags = pageFlags;
        hdr.reserved0 = 0u;
        hdr.reserved1 = 0u;

        if (!rendercore::validateClusterPageHeader(hdr, settings.maxPageBytes))
        {
            outPages = ClusterPagesData{};
            return false;
        }

        ClusterPageBlob& blob = outPages.pages[p];
        blob.header = hdr;
        blob.bytes.reserve(hdr.payloadBytes);
        appendPodArray(blob.bytes, &hdr, 1u);
        padBytesTo(blob.bytes, hdr.clusterTableOffset);
        appendPodArray(blob.bytes, pageMeshlets.data(), pageMeshlets.size());
        padBytesTo(blob.bytes, hdr.boundsTableOffset);
        appendPodArray(blob.bytes, pageBounds.data(), pageBounds.size());
        padBytesTo(blob.bytes, hdr.quantTableOffset);
        appendPodArray(blob.bytes, pageQuants.data(), pageQuants.size());
        padBytesTo(blob.bytes, hdr.positionStreamOffset);
        appendPodArray(blob.bytes, pagePositions.data(), pagePositions.size());
        padBytesTo(blob.bytes, hdr.triangleStreamOffset);
        appendPodArray(blob.bytes, pageTriangles.data(), pageTriangles.size());
        if (hasAttributes)
        {
            padBytesTo(blob.bytes, hdr.uvScaleBiasTableOffset);
            appendPodArray(blob.bytes, pageUvScaleBias.data(), pageUvScaleBias.size());
            padBytesTo(blob.bytes, hdr.tangentStreamOffset);
            appendPodArray(blob.bytes, pageTangents.data(), pageTangents.size());
            padBytesTo(blob.bytes, hdr.uv0StreamOffset);
            appendPodArray(blob.bytes, pageUv0.data(), pageUv0.size());
        }
        padBytesTo(blob.bytes, hdr.payloadBytes);

        UInt32 minGroupIdx = gp::NumericLimits<UInt32>::max();
        for (const UInt32 g: src.groupIndices)
        {
            minGroupIdx = gp::math::min(minGroupIdx, g);
        }

        rendercore::ClusterPageFlags dirFlags = pageFlags;
        UInt32 storedSize = hdr.payloadBytes;
        blob.storedBytes.clear();
        if (settings.compressPages)
        {
            gp::Vector<UInt8> compressed{};
            if (asset::compressZstd(
                    gp::ConstVectorView<UInt8>(blob.bytes.data(), blob.bytes.size()),
                    compressed,
                    settings.compressionLevel
                ) &&
                compressed.size() < hdr.payloadBytes)
            {
                dirFlags |= rendercore::ClusterPageFlags::CompressedZstd;
                storedSize = static_cast<UInt32>(compressed.size());
                blob.storedBytes = std::move(compressed);
            }
        }

        rendercore::ClusterPageDirectoryEntry& dir = outPages.directory[p];
        dir.storedOffset = runningPageOffset;
        dir.storedSize = storedSize;
        dir.rawSize = hdr.payloadBytes;
        dir.firstCluster = minClusterIdx;
        dir.clusterCount = localClusterCount;
        dir.groupOffset = minGroupIdx;
        dir.groupCount = static_cast<UInt32>(src.groupIndices.size());
        dir.minLodLevel = src.minLodLevel;
        dir.maxLodLevel = src.maxLodLevel;
        dir.flags = dirFlags;
        dir.reserved = 0u;

        runningPageOffset += storedSize;
    }

    // Populate chunk header.
    UInt32 chunkCursor = static_cast<UInt32>(sizeof(rendercore::ClusterPagesChunkHeader));
    outPages.header.pageCount = pageCount;
    outPages.header.rootPageCount = 1u;
    outPages.header.clusterCount = clusterCount;
    outPages.header.groupCount = groupCount;
    outPages.header.maxPageBytes = settings.maxPageBytes;
    outPages.header.directoryByteOffset = chunkCursor;
    chunkCursor += pageCount * static_cast<UInt32>(sizeof(rendercore::ClusterPageDirectoryEntry));
    outPages.header.fixupByteOffset = chunkCursor;
    chunkCursor += clusterCount * static_cast<UInt32>(sizeof(rendercore::ClusterPageFixupEntry));
    outPages.header.dependencyRangeByteOffset = chunkCursor;
    chunkCursor += pageCount * static_cast<UInt32>(sizeof(rendercore::ClusterPageDependencyRange));
    outPages.header.dependencyPageByteOffset = chunkCursor;
    outPages.header.dependencyPageCount = static_cast<UInt32>(outPages.dependencyPages.size());
    chunkCursor += outPages.header.dependencyPageCount * static_cast<UInt32>(sizeof(UInt32));
    outPages.header.pagesByteOffset =
        rendercore::alignClusterPageOffset(chunkCursor, rendercore::kClusterPageSectionAlignment);
    outPages.header.directoryEntrySize = static_cast<UInt32>(sizeof(rendercore::ClusterPageDirectoryEntry));

    return validateClusterPages(outPages, dag);
}

bool validateClusterPages(const ClusterPagesData& pages, const ClusterDagData& dag) noexcept
{
    if (pages.header.pageCount == 0u || pages.header.rootPageCount == 0u ||
        pages.header.rootPageCount > pages.header.pageCount ||
        pages.header.maxPageBytes > rendercore::kClusterPageMaxBytes ||
        pages.header.directoryEntrySize != sizeof(rendercore::ClusterPageDirectoryEntry))
    {
        return false;
    }
    if (pages.directory.size() != pages.header.pageCount || pages.pages.size() != pages.header.pageCount ||
        pages.fixups.size() != pages.header.clusterCount || pages.header.clusterCount != dag.clusters.size() ||
        pages.header.groupCount != dag.groups.size())
    {
        return false;
    }

    // Verify Page 0 is the self-contained root page.
    if ((pages.directory[0u].flags & rendercore::ClusterPageFlags::RootPage) == rendercore::ClusterPageFlags::None ||
        (pages.pages[0u].header.flags & rendercore::ClusterPageFlags::RootPage) == rendercore::ClusterPageFlags::None)
    {
        return false;
    }

    // Verify every page payload header and size limit <= 128 KiB.
    UInt32 expectedOffset = 0u;
    UInt32 totalClustersInPages = 0u;
    for (UInt32 p = 0u; p < pages.header.pageCount; ++p)
    {
        const rendercore::ClusterPageDirectoryEntry& dir = pages.directory[p];
        const ClusterPageBlob& blob = pages.pages[p];
        const bool isCompressed =
            (dir.flags & rendercore::ClusterPageFlags::CompressedZstd) != rendercore::ClusterPageFlags::None;
        const bool isStoredValid = isCompressed ? (dir.storedSize > 0u && dir.storedSize <= dir.rawSize &&
                                                   blob.storedBytes.size() == dir.storedSize)
                                                : (dir.storedSize == dir.rawSize && blob.storedBytes.isEmpty());
        if (dir.storedOffset != expectedOffset || dir.rawSize != blob.header.payloadBytes || !isStoredValid ||
            blob.bytes.size() != blob.header.payloadBytes || blob.header.pageIndex != p ||
            dir.clusterCount != blob.header.clusterCount)
        {
            return false;
        }
        if (!rendercore::validateClusterPageHeader(blob.header, pages.header.maxPageBytes))
        {
            return false;
        }
        // Embedded header at byte 0 must match `blob.header`.
        rendercore::ClusterPageHeader embedded{};
        gp::memory::copyMemory(&embedded, blob.bytes.data(), sizeof(embedded));
        if (gp::memory::compareMemory(&embedded, &blob.header, sizeof(embedded)) != 0)
        {
            return false;
        }
        expectedOffset += dir.storedSize;
        totalClustersInPages += dir.clusterCount;
    }
    if (totalClustersInPages != pages.header.clusterCount)
    {
        return false;
    }

    // Verify 1-to-1 cluster <-> (pageIndex, localClusterIndex) mapping and root cluster residency in Page 0.
    gp::Vector<gp::Vector<bool>> seenSlots(pages.header.pageCount);
    for (UInt32 p = 0u; p < pages.header.pageCount; ++p)
    {
        seenSlots[p].assign(pages.pages[p].header.clusterCount, false);
    }

    const rendercore::ClusterGroup& rootGroup = dag.groups[dag.header.rootGroupIndex];
    for (UInt32 c = 0u; c < pages.header.clusterCount; ++c)
    {
        const rendercore::ClusterPageFixupEntry& fixup = pages.fixups[c];
        if (fixup.pageIndex >= pages.header.pageCount ||
            fixup.localClusterIndex >= pages.pages[fixup.pageIndex].header.clusterCount ||
            fixup.groupIndex >= pages.header.groupCount)
        {
            return false;
        }
        if (seenSlots[fixup.pageIndex][fixup.localClusterIndex])
        {
            return false;
        }
        seenSlots[fixup.pageIndex][fixup.localClusterIndex] = true;

        const bool isRootCluster =
            (c >= rootGroup.firstCluster) && (c < (rootGroup.firstCluster + rootGroup.clusterCount));
        if (isRootCluster)
        {
            if (fixup.pageIndex != rendercore::kClusterPageRootIndex ||
                fixup.parentPageIndex != rendercore::kClusterPageInvalidIndex)
            {
                return false;
            }
        }
        else if (
            fixup.parentPageIndex != rendercore::kClusterPageInvalidIndex &&
            fixup.parentPageIndex >= pages.header.pageCount
        )
        {
            return false;
        }
    }

    // GPU traversal reads a group's pages as the range [first cluster's page, last cluster's page]
    // (`PageRequests.hlsli`): each group's clusters must sit on ascending, gap-free pages.
    for (const rendercore::ClusterGroup& group: dag.groups)
    {
        for (UInt32 i = 1u; i < group.clusterCount; ++i)
        {
            const UInt32 previousPage = pages.fixups[group.firstCluster + i - 1u].pageIndex;
            const UInt32 page = pages.fixups[group.firstCluster + i].pageIndex;
            if (page != previousPage && page != previousPage + 1u)
            {
                return false;
            }
        }
    }

    return validateClusterPageDependencies(pages);
}

bool validateClusterPageDependencies(const ClusterPagesData& pages) noexcept
{
    if (pages.dependencyRanges.size() != pages.header.pageCount ||
        pages.dependencyPages.size() != pages.header.dependencyPageCount)
    {
        return false;
    }
    for (UInt32 p = 0u; p < pages.header.pageCount; ++p)
    {
        const rendercore::ClusterPageDependencyRange& range = pages.dependencyRanges[p];
        const UInt64 end = static_cast<UInt64>(range.firstDependency) + range.parentCount + range.partCount;
        if (end > pages.dependencyPages.size())
        {
            return false;
        }
        for (UInt32 i = 0u; i < range.parentCount; ++i)
        {
            // Parents are strictly coarser and packed first: a lower index keeps the install gate acyclic.
            if (pages.dependencyPages[range.firstDependency + i] >= p)
            {
                return false;
            }
        }
        for (UInt32 i = 0u; i < range.partCount; ++i)
        {
            const UInt32 part = pages.dependencyPages[range.firstDependency + range.parentCount + i];
            if (part == p || part >= pages.header.pageCount)
            {
                return false;
            }
        }
    }
    return true;
}

bool serializeClusterPages(const ClusterPagesData& pages, gp::Vector<UInt8>& outBytes) noexcept
{
    outBytes.clear();
    if (pages.header.pageCount == 0u ||
        pages.header.directoryEntrySize != sizeof(rendercore::ClusterPageDirectoryEntry) ||
        pages.directory.size() != pages.header.pageCount || pages.pages.size() != pages.header.pageCount ||
        pages.fixups.size() != pages.header.clusterCount || !validateClusterPageDependencies(pages))
    {
        return false;
    }

    UInt32 totalStoredPageBytes = 0u;
    for (UInt32 p = 0u; p < pages.header.pageCount; ++p)
    {
        const rendercore::ClusterPageDirectoryEntry& dir = pages.directory[p];
        const bool isCompressed =
            (dir.flags & rendercore::ClusterPageFlags::CompressedZstd) != rendercore::ClusterPageFlags::None;
        const gp::Vector<UInt8>& diskBytes = isCompressed ? pages.pages[p].storedBytes : pages.pages[p].bytes;
        if (pages.pages[p].bytes.size() != dir.rawSize || dir.rawSize > rendercore::kClusterPageMaxBytes ||
            diskBytes.size() != dir.storedSize || dir.storedSize == 0u || dir.storedSize > dir.rawSize)
        {
            return false;
        }
        totalStoredPageBytes += dir.storedSize;
    }

    outBytes.reserve(static_cast<USize>(pages.header.pagesByteOffset) + totalStoredPageBytes);
    appendPodArray(outBytes, &pages.header, 1u);
    padBytesTo(outBytes, pages.header.directoryByteOffset);
    appendPodArray(outBytes, pages.directory.data(), pages.directory.size());
    padBytesTo(outBytes, pages.header.fixupByteOffset);
    appendPodArray(outBytes, pages.fixups.data(), pages.fixups.size());
    padBytesTo(outBytes, pages.header.dependencyRangeByteOffset);
    appendPodArray(outBytes, pages.dependencyRanges.data(), pages.dependencyRanges.size());
    padBytesTo(outBytes, pages.header.dependencyPageByteOffset);
    appendPodArray(outBytes, pages.dependencyPages.data(), pages.dependencyPages.size());
    padBytesTo(outBytes, pages.header.pagesByteOffset);
    for (UInt32 p = 0u; p < pages.header.pageCount; ++p)
    {
        const bool isCompressed = (pages.directory[p].flags & rendercore::ClusterPageFlags::CompressedZstd) !=
                                  rendercore::ClusterPageFlags::None;
        const gp::Vector<UInt8>& diskBytes = isCompressed ? pages.pages[p].storedBytes : pages.pages[p].bytes;
        appendPodArray(outBytes, diskBytes.data(), diskBytes.size());
    }
    return true;
}

bool deserializeClusterPages(const gp::ConstVectorView<UInt8> bytes, ClusterPagesData& outPages) noexcept
{
    outPages = ClusterPagesData{};
    if (bytes.size() < sizeof(rendercore::ClusterPagesChunkHeader))
    {
        return false;
    }

    USize cursor = 0u;
    if (!readPodArray(bytes, cursor, &outPages.header, 1u))
    {
        return false;
    }
    if (outPages.header.pageCount == 0u || outPages.header.rootPageCount == 0u ||
        outPages.header.rootPageCount > outPages.header.pageCount || outPages.header.clusterCount == 0u ||
        outPages.header.maxPageBytes > rendercore::kClusterPageMaxBytes ||
        outPages.header.directoryByteOffset < sizeof(rendercore::ClusterPagesChunkHeader) ||
        outPages.header.directoryEntrySize != sizeof(rendercore::ClusterPageDirectoryEntry))
    {
        outPages = ClusterPagesData{};
        return false;
    }

    outPages.directory.resize(outPages.header.pageCount);
    cursor = outPages.header.directoryByteOffset;
    if (!readPodArray(bytes, cursor, outPages.directory.data(), outPages.directory.size()))
    {
        outPages = ClusterPagesData{};
        return false;
    }

    outPages.fixups.resize(outPages.header.clusterCount);
    cursor = outPages.header.fixupByteOffset;
    if (!readPodArray(bytes, cursor, outPages.fixups.data(), outPages.fixups.size()))
    {
        outPages = ClusterPagesData{};
        return false;
    }

    outPages.dependencyRanges.resize(outPages.header.pageCount);
    cursor = outPages.header.dependencyRangeByteOffset;
    if (!readPodArray(bytes, cursor, outPages.dependencyRanges.data(), outPages.dependencyRanges.size()))
    {
        outPages = ClusterPagesData{};
        return false;
    }

    if (outPages.header.dependencyPageCount > bytes.size() / sizeof(UInt32))
    {
        outPages = ClusterPagesData{};
        return false;
    }
    outPages.dependencyPages.resize(outPages.header.dependencyPageCount);
    cursor = outPages.header.dependencyPageByteOffset;
    if (!readPodArray(bytes, cursor, outPages.dependencyPages.data(), outPages.dependencyPages.size()) ||
        !validateClusterPageDependencies(outPages))
    {
        outPages = ClusterPagesData{};
        return false;
    }

    outPages.pages.resize(outPages.header.pageCount);
    for (UInt32 p = 0u; p < outPages.header.pageCount; ++p)
    {
        const rendercore::ClusterPageDirectoryEntry& dir = outPages.directory[p];
        const bool isCompressed =
            (dir.flags & rendercore::ClusterPageFlags::CompressedZstd) != rendercore::ClusterPageFlags::None;
        const bool isStoredValid =
            isCompressed ? (dir.storedSize > 0u && dir.storedSize <= dir.rawSize) : (dir.storedSize == dir.rawSize);
        if (dir.rawSize < sizeof(rendercore::ClusterPageHeader) || dir.rawSize > rendercore::kClusterPageMaxBytes ||
            !isStoredValid)
        {
            outPages = ClusterPagesData{};
            return false;
        }
        USize pageCursor = static_cast<USize>(outPages.header.pagesByteOffset) + dir.storedOffset;
        if (isCompressed)
        {
            outPages.pages[p].storedBytes.resize(dir.storedSize);
            if (!readPodArray(bytes, pageCursor, outPages.pages[p].storedBytes.data(), dir.storedSize) ||
                !asset::decompressZstd(
                    gp::ConstVectorView<UInt8>(
                        outPages.pages[p].storedBytes.data(), outPages.pages[p].storedBytes.size()
                    ),
                    dir.rawSize,
                    outPages.pages[p].bytes
                ))
            {
                outPages = ClusterPagesData{};
                return false;
            }
        }
        else
        {
            outPages.pages[p].bytes.resize(dir.rawSize);
            if (!readPodArray(bytes, pageCursor, outPages.pages[p].bytes.data(), dir.rawSize))
            {
                outPages = ClusterPagesData{};
                return false;
            }
        }
        gp::memory::copyMemory(
            &outPages.pages[p].header, outPages.pages[p].bytes.data(), sizeof(rendercore::ClusterPageHeader)
        );
        if (!rendercore::validateClusterPageHeader(outPages.pages[p].header, outPages.header.maxPageBytes) ||
            outPages.pages[p].header.payloadBytes != dir.rawSize || outPages.pages[p].header.pageIndex != p)
        {
            outPages = ClusterPagesData{};
            return false;
        }
    }

    return true;
}

bool writeClusterPagesChunk(const ClusterPagesData& pages, AssetBlobWriter& writer) noexcept
{
    gp::Vector<UInt8> payload;
    if (!serializeClusterPages(pages, payload))
    {
        return false;
    }
    writer.addChunk(asset::ChunkType::ClusterPages, gp::ConstVectorView<UInt8>(payload.data(), payload.size()));
    return true;
}

}   // namespace gp::cooker
