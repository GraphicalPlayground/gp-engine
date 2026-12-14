// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/GoldenBytes.hpp"
#include "geometry/ClusterDag.hpp"
#include "geometry/ClusterPage.hpp"
#include "geometry/ClusterPageDependencies.hpp"
#include "geometry/ClusterPageFeedback.hpp"
#include "geometry/ClusterPageResidency.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/Meshlet.hpp"
#include "geometry/VertexStreams.hpp"
#include "geometry/VisibleCluster.hpp"
#include <gtest/gtest.h>

namespace gp::rendercore::tests
{

TEST(LayoutsVertexStreamTest, StridesMatchElementFormats)
{
    EXPECT_EQ(getVertexStreamStride(VertexStream::Position), 12u);
    EXPECT_EQ(getVertexStreamStride(VertexStream::TangentFrame), 8u);
    EXPECT_EQ(getVertexStreamStride(VertexStream::UV0), 4u);
    EXPECT_EQ(getVertexStreamStride(VertexStream::UV1), 4u);
    EXPECT_EQ(getVertexStreamStride(VertexStream::Color), 4u);
    EXPECT_EQ(getVertexStreamStride(VertexStream::Skin), 16u);
    EXPECT_EQ(getVertexStreamStride(VertexStream::Count), 0u);

    // The required shading footprint is 24 B (vs 48 B interleaved); position-only passes read 12 B.
    const UInt32 shadingBytes = getVertexStreamStride(VertexStream::Position) +
                                getVertexStreamStride(VertexStream::TangentFrame) +
                                getVertexStreamStride(VertexStream::UV0);
    EXPECT_EQ(shadingBytes, 24u);
}

TEST(LayoutsVertexStreamTest, MaskBitsFollowStreamIndices)
{
    for (UInt32 i = 0u; i < kVertexStreamCount; ++i)
    {
        EXPECT_EQ(static_cast<UInt32>(toVertexStreamMask(static_cast<VertexStream>(i))), 1u << i);
    }
    EXPECT_EQ(
        VertexStreamMask::Required, VertexStreamMask::Position | VertexStreamMask::TangentFrame | VertexStreamMask::UV0
    );
}

TEST(LayoutsVertexStreamTest, IndexFormatSwitchesAboveUInt16Range)
{
    EXPECT_EQ(selectIndexFormat(0u), IndexFormat::UInt16);
    EXPECT_EQ(selectIndexFormat(65535u), IndexFormat::UInt16);
    EXPECT_EQ(selectIndexFormat(65536u), IndexFormat::UInt32);
    EXPECT_EQ(getIndexStride(IndexFormat::UInt16), 2u);
    EXPECT_EQ(getIndexStride(IndexFormat::UInt32), 4u);
}

TEST(LayoutsVertexStreamTest, ElementGoldenBytes)
{
    GoldenBytes().f32(1.0f).f32(-2.0f).f32(0.5f).expectMatches(VertexPosition{ 1.0f, -2.0f, 0.5f });

    VertexTangentFrame frame{};
    frame.normal = math::Oct16{ 0x0102, -2 };
    frame.tangent = math::Oct16{ 0x0304, 0x0506 };
    GoldenBytes().u16(0x0102u).u16(0xFFFEu).u16(0x0304u).u16(0x0506u).expectMatches(frame);

    GoldenBytes().u16(0x1234u).u16(0xFFFFu).expectMatches(VertexUV{ 0x1234u, 0xFFFFu });
    GoldenBytes().u8(1u).u8(2u).u8(3u).u8(4u).expectMatches(VertexColor{ 1u, 2u, 3u, 4u });

    const VertexSkin skin{
        {      1u,      2u,      3u,      4u },
        { 0x1111u, 0x2222u, 0x3333u, 0x4444u }
    };
    GoldenBytes().u16(1u).u16(2u).u16(3u).u16(4u).u16(0x1111u).u16(0x2222u).u16(0x3333u).u16(0x4444u).expectMatches(
        skin
    );
}

TEST(LayoutsMeshletTest, MeshletGoldenBytes)
{
    const MeshletFlags flags = MeshletFlags::AlphaMasked | MeshletFlags::LeafCluster;
    const Meshlet meshlet{
        0x01020304u, 0x10u,      static_cast<UInt8>(kMaxMeshletVertices), static_cast<UInt8>(kMaxMeshletTriangles),
        flags,       0x0000002Au
    };
    GoldenBytes()
        .u32(0x01020304u)
        .u32(0x10u)
        .u8(64u)
        .u8(124u)
        .u16(static_cast<UInt16>(flags))
        .u32(42u)
        .expectMatches(meshlet);
    EXPECT_NE(flags & MeshletFlags::AlphaMasked, MeshletFlags::None);
    EXPECT_NE(flags & MeshletFlags::LeafCluster, MeshletFlags::None);
    EXPECT_EQ(flags & MeshletFlags::DoubleSided, MeshletFlags::None);
}

TEST(LayoutsMeshletTest, MeshletBoundsGoldenBytes)
{
    const MeshletBounds bounds{
        { 1.0f, 2.0f,  3.0f },
        4.0f, { 0.0f, 0.0f, -1.0f },
        0.25f
    };
    GoldenBytes().f32(1.0f).f32(2.0f).f32(3.0f).f32(4.0f).f32(0.0f).f32(0.0f).f32(-1.0f).f32(0.25f).expectMatches(
        bounds
    );
}

TEST(LayoutsMeshletTest, DefaultBoundsNeverConeCull)
{
    EXPECT_FLOAT_EQ(MeshletBounds{}.coneCutoff, 1.0f);
}

TEST(LayoutsMeshTest, MeshBoundsGoldenBytesAndConversions)
{
    math::Aabb box{};
    box.merge(math::Vector3<Float32>{ -1.0f, 0.0f, 2.0f });
    box.merge(math::Vector3<Float32>{ 3.0f, 4.0f, 6.0f });

    const MeshBounds bounds = MeshBounds::fromAabb(box, 3.5f);
    GoldenBytes().f32(1.0f).f32(2.0f).f32(4.0f).f32(3.5f).f32(2.0f).f32(2.0f).f32(2.0f).u32(0u).expectMatches(bounds);

    const math::Aabb roundTrip = bounds.toAabb();
    EXPECT_FLOAT_EQ(roundTrip.min.x, -1.0f);
    EXPECT_FLOAT_EQ(roundTrip.max.z, 6.0f);
    EXPECT_FLOAT_EQ(bounds.toSphere().radius, 3.5f);
    EXPECT_FLOAT_EQ(bounds.toSphere().center.y, 2.0f);
}

TEST(LayoutsMeshTest, MeshLodGoldenBytes)
{
    MeshLod lod{};
    lod.firstVertex = 1u;
    lod.vertexCount = 2u;
    lod.firstIndex = 3u;
    lod.indexCount = 4u;
    lod.firstMeshlet = 5u;
    lod.meshletCount = 6u;
    lod.firstSection = 0x0708u;
    lod.sectionCount = 0x090Au;
    lod.geometricError = 0.125f;

    GoldenBytes().u32(1u).u32(2u).u32(3u).u32(4u).u32(5u).u32(6u).u16(0x0708u).u16(0x090Au).f32(0.125f).expectMatches(
        lod
    );
}

TEST(LayoutsMeshTest, MeshSectionGoldenBytes)
{
    MeshSection section{};
    section.uv0ScaleBias = UVScaleBias{ 2.0f, 4.0f, -1.0f, 0.5f };
    section.firstIndex = 10u;
    section.indexCount = 20u;
    section.firstMeshlet = 30u;
    section.meshletCount = 40u;
    section.materialSlot = 7u;

    GoldenBytes()
        .f32(2.0f)
        .f32(4.0f)
        .f32(-1.0f)
        .f32(0.5f)
        .f32(1.0f)
        .f32(1.0f)
        .f32(0.0f)
        .f32(0.0f)   // UV1 defaults to the identity transform.
        .u32(10u)
        .u32(20u)
        .u32(30u)
        .u32(40u)
        .u32(7u)
        .zeros(12u)
        .expectMatches(section);
}

TEST(LayoutsMeshTest, MeshStreamTableGoldenBytes)
{
    MeshStreamTable table{};
    for (UInt32 i = 0u; i < kVertexStreamCount; ++i)
    {
        table.vertexOffsets[i] = 0x100u + i;
    }
    table.vertexOffsets[static_cast<UInt32>(VertexStream::Skin)] = kInvalidStreamOffset;
    table.indexOffset = 0x200u;
    table.meshletOffset = 0x300u;
    table.meshletVertexOffset = 0x400u;
    table.meshletTriangleOffset = 0x500u;
    table.indexFormat = IndexFormat::UInt32;

    GoldenBytes()
        .u32(0x100u)
        .u32(0x101u)
        .u32(0x102u)
        .u32(0x103u)
        .u32(0x104u)
        .u32(0xFFFFFFFFu)
        .u32(0x200u)
        .u32(0x300u)
        .u32(0x400u)
        .u32(0x500u)
        .u8(1u)
        .zeros(7u)
        .expectMatches(table);
}

TEST(LayoutsMeshTest, MeshLayoutHeaderGoldenBytes)
{
    MeshLayoutHeader header{};
    header.bounds.center = math::Vector3<Float32>{ 1.0f, 2.0f, 3.0f };
    header.bounds.sphereRadius = 4.0f;
    header.bounds.extent = math::Vector3<Float32>{ 5.0f, 6.0f, 7.0f };
    header.vertexCount = 100u;
    header.indexCount = 300u;
    header.meshletCount = 3u;
    header.meshletVertexCount = 150u;
    header.meshletTriangleByteCount = 304u;
    header.sectionCount = 2u;
    header.lodCount = 4u;
    header.indexFormat = IndexFormat::UInt16;
    header.streams = VertexStreamMask::Required | VertexStreamMask::Color;

    GoldenBytes()
        .f32(1.0f)
        .f32(2.0f)
        .f32(3.0f)
        .f32(4.0f)
        .f32(5.0f)
        .f32(6.0f)
        .f32(7.0f)
        .u32(0u)
        .u32(100u)
        .u32(300u)
        .u32(3u)
        .u32(150u)
        .u32(304u)
        .u16(2u)
        .u8(4u)
        .u8(0u)
        .u8(0x17u)
        .zeros(7u)
        .expectMatches(header);
}

TEST(LayoutsClusterDagTest, ClusterGroupGoldenBytes)
{
    ClusterGroup group{};
    group.boundsCenter = math::Vector3<Float32>{ 1.0f, 2.0f, 3.0f };
    group.boundsRadius = 4.0f;
    group.parentBoundsCenter = math::Vector3<Float32>{ 1.5f, 2.5f, 3.5f };
    group.parentBoundsRadius = 6.0f;
    group.clusterError = 0.05f;
    group.parentError = 0.25f;
    group.firstCluster = 12u;
    group.clusterCount = 6u;
    group.lodLevel = 2u;

    GoldenBytes()
        .f32(1.0f)
        .f32(2.0f)
        .f32(3.0f)
        .f32(4.0f)
        .f32(1.5f)
        .f32(2.5f)
        .f32(3.5f)
        .f32(6.0f)
        .f32(0.05f)
        .f32(0.25f)
        .u32(12u)
        .u16(6u)
        .u16(2u)
        .expectMatches(group);
    EXPECT_TRUE(isClusterErrorMonotonic(group));
}

TEST(LayoutsClusterDagTest, ClusterHierarchyNodeGoldenBytes)
{
    ClusterHierarchyNode node{};
    node.boundsCenter = math::Vector3<Float32>{ -1.0f, 0.5f, 2.0f };
    node.boundsRadius = 10.0f;
    node.maxParentError = 1.5f;
    node.minClusterError = 0.125f;
    node.childOffset = 32u;
    node.childCount = 4u;
    node.flags = ClusterHierarchyNodeFlags::Leaf;

    GoldenBytes()
        .f32(-1.0f)
        .f32(0.5f)
        .f32(2.0f)
        .f32(10.0f)
        .f32(1.5f)
        .f32(0.125f)
        .u32(32u)
        .u16(4u)
        .u16(static_cast<UInt16>(ClusterHierarchyNodeFlags::Leaf))
        .expectMatches(node);
    EXPECT_NE(node.flags & ClusterHierarchyNodeFlags::Leaf, ClusterHierarchyNodeFlags::None);
}

TEST(LayoutsClusterDagTest, ClusterDagHeaderGoldenBytes)
{
    ClusterDagHeader header{};
    header.nodeCount = 17u;
    header.groupCount = 64u;
    header.clusterCount = 256u;
    header.maxLodLevel = 4u;
    header.rootNodeIndex = 0u;
    header.rootGroupIndex = 63u;

    GoldenBytes().u32(17u).u32(64u).u32(256u).u32(4u).u32(0u).u32(63u).u32(0u).u32(0u).expectMatches(header);
}

TEST(LayoutsClusterDagTest, ClusterPositionQuantizationRoundTripAndSharedGridParity)
{
    const math::Vector3<Float32> aabbMin{ -2.0f, 0.5f, -1.0f };
    const math::Vector3<Float32> aabbMax{ 2.0f, 3.5f, 1.0f };
    const ClusterPositionQuantization quant = computeClusterPositionQuantization(aabbMin, aabbMax);
    EXPECT_GT(quant.stepSize, 0.0f);

    GoldenBytes().f32(quant.origin.x).f32(quant.origin.y).f32(quant.origin.z).f32(quant.stepSize).expectMatches(quant);

    const math::Vector3<Float32> sample{ 0.37f, 2.13f, -0.42f };
    const QuantizedClusterPosition packed = packClusterPosition(sample, quant);
    GoldenBytes().u32(packed.packed).expectMatches(packed);

    const math::Vector3<Float32> decoded = unpackClusterPosition(packed, quant);
    const Float32 maxErr = 0.5f * quant.stepSize + 1e-5f;
    EXPECT_NEAR(decoded.x, sample.x, maxErr);
    EXPECT_NEAR(decoded.y, sample.y, maxErr);
    EXPECT_NEAR(decoded.z, sample.z, maxErr);

    // Adjacent clusters sharing a power-of-two stepSize with snapped origins reconstruct bit-identical border vertices.
    const Float32 sharedStep = 1.0f / 256.0f;
    const ClusterPositionQuantization clusterA{
        math::Vector3<Float32>{ 0.0f, 0.0f, 0.0f },
        sharedStep
    };
    const ClusterPositionQuantization clusterB{
        math::Vector3<Float32>{ 100.0f * sharedStep, 50.0f * sharedStep, 25.0f * sharedStep },
        sharedStep
    };
    const math::Vector3<Float32> borderVertex{ 123.0f * sharedStep, 77.0f * sharedStep, 40.0f * sharedStep };
    const math::Vector3<Float32> decA = unpackClusterPosition(packClusterPosition(borderVertex, clusterA), clusterA);
    const math::Vector3<Float32> decB = unpackClusterPosition(packClusterPosition(borderVertex, clusterB), clusterB);
    EXPECT_FLOAT_EQ(decA.x, decB.x);
    EXPECT_FLOAT_EQ(decA.y, decB.y);
    EXPECT_FLOAT_EQ(decA.z, decB.z);

    // Degenerate zero-extent cluster decodes cleanly to origin.
    const ClusterPositionQuantization pointQuant = computeClusterPositionQuantization(aabbMin, aabbMin);
    EXPECT_FLOAT_EQ(pointQuant.stepSize, 0.0f);
    const math::Vector3<Float32> pointDec = unpackClusterPosition(packClusterPosition(aabbMin, pointQuant), pointQuant);
    EXPECT_FLOAT_EQ(pointDec.x, aabbMin.x);
    EXPECT_FLOAT_EQ(pointDec.y, aabbMin.y);
    EXPECT_FLOAT_EQ(pointDec.z, aabbMin.z);
}

TEST(LayoutsClusterDagTest, MonotonicErrorAndScreenSpaceProjection)
{
    EXPECT_FLOAT_EQ(makeMonotonicParentError(0.02f, 0.05f), 0.05f);
    EXPECT_FLOAT_EQ(makeMonotonicParentError(0.08f, 0.05f), 0.08f);
    EXPECT_FLOAT_EQ(makeMonotonicParentError(-1.0f, -2.0f), 0.0f);

    ClusterGroup invalidGroup{};
    invalidGroup.clusterError = 0.5f;
    invalidGroup.parentError = 0.25f;
    EXPECT_FALSE(isClusterErrorMonotonic(invalidGroup));

    // Screen-space projection: leaf error = 0, root error = FLT_MAX, camera inside sphere -> FLT_MAX.
    EXPECT_FLOAT_EQ(computeProjectedClusterError(0.0f, 10.0f, 500.0f), 0.0f);
    EXPECT_FLOAT_EQ(computeProjectedClusterError(kClusterDagInfiniteError, 10.0f, 500.0f), kClusterDagInfiniteError);
    EXPECT_FLOAT_EQ(computeProjectedClusterError(0.1f, 0.0f, 500.0f), kClusterDagInfiniteError);
    EXPECT_FLOAT_EQ(computeProjectedClusterError(0.02f, 10.0f, 500.0f), 1.0f);
}

TEST(LayoutsClusterPageTest, ClusterPageStructsGoldenBytesAndValidation)
{
    ClusterPageHeader pageHdr{};
    pageHdr.pageIndex = 0u;
    pageHdr.clusterCount = 4u;
    pageHdr.vertexCount = 128u;
    pageHdr.triangleBytes = 512u;
    pageHdr.clusterTableOffset = 64u;
    pageHdr.boundsTableOffset = 128u;
    pageHdr.quantTableOffset = 256u;
    pageHdr.positionStreamOffset = 320u;
    pageHdr.triangleStreamOffset = 832u;
    pageHdr.payloadBytes = 1344u;
    pageHdr.flags = ClusterPageFlags::RootPage;
    pageHdr.uvScaleBiasTableOffset = 0u;
    pageHdr.tangentStreamOffset = 0u;
    pageHdr.uv0StreamOffset = 0u;
    pageHdr.reserved0 = 0u;
    pageHdr.reserved1 = 0u;

    EXPECT_TRUE(validateClusterPageHeader(pageHdr, kClusterPageMaxBytes));
    EXPECT_FALSE(validateClusterPageHeader(pageHdr, 1024u));

    GoldenBytes()
        .u32(0u)
        .u32(4u)
        .u32(128u)
        .u32(512u)
        .u32(64u)
        .u32(128u)
        .u32(256u)
        .u32(320u)
        .u32(832u)
        .u32(1344u)
        .u32(1u)
        .u32(0u)
        .u32(0u)
        .u32(0u)
        .u32(0u)
        .u32(0u)
        .expectMatches(pageHdr);

    ClusterPageDirectoryEntry dir{};
    dir.storedOffset = 1328u;
    dir.storedSize = 1800u;
    dir.rawSize = 4096u;
    dir.firstCluster = 4u;
    dir.clusterCount = 8u;
    dir.groupOffset = 1u;
    dir.groupCount = 2u;
    dir.minLodLevel = 0u;
    dir.maxLodLevel = 1u;
    dir.flags = ClusterPageFlags::StreamingPage | ClusterPageFlags::CompressedZstd;
    dir.reserved = 0u;

    GoldenBytes()
        .u32(1328u)
        .u32(1800u)
        .u32(4096u)
        .u32(4u)
        .u32(8u)
        .u32(1u)
        .u32(2u)
        .u16(0u)
        .u16(1u)
        .u32(10u)
        .u32(0u)
        .expectMatches(dir);

    ClusterPageFixupEntry fixup{};
    fixup.pageIndex = 2u;
    fixup.localClusterIndex = 5u;
    fixup.groupIndex = 7u;
    fixup.parentPageIndex = 0u;

    GoldenBytes().u32(2u).u32(5u).u32(7u).u32(0u).expectMatches(fixup);

    ClusterPagesChunkHeader chunkHdr{};
    chunkHdr.pageCount = 4u;
    chunkHdr.rootPageCount = 1u;
    chunkHdr.clusterCount = 32u;
    chunkHdr.groupCount = 8u;
    chunkHdr.maxPageBytes = kClusterPageMaxBytes;
    chunkHdr.directoryByteOffset = 48u;
    chunkHdr.fixupByteOffset = 176u;
    chunkHdr.pagesByteOffset = 736u;
    chunkHdr.dependencyRangeByteOffset = 688u;
    chunkHdr.dependencyPageByteOffset = 720u;
    chunkHdr.dependencyPageCount = 3u;

    GoldenBytes()
        .u32(4u)
        .u32(1u)
        .u32(32u)
        .u32(8u)
        .u32(kClusterPageMaxBytes)
        .u32(48u)
        .u32(176u)
        .u32(736u)
        .u32(688u)
        .u32(720u)
        .u32(3u)
        .u32(40u)
        .expectMatches(chunkHdr);

    ClusterPageDependencyRange depRange{};
    depRange.firstDependency = 9u;
    depRange.parentCount = 2u;
    depRange.partCount = 1u;

    GoldenBytes().u32(9u).u16(2u).u16(1u).expectMatches(depRange);
}

TEST(LayoutsVisibleClusterTest, GoldenBytes)
{
    const VisibleCluster cluster{ 7u, 0x01020304u, 42u, kVisibleClusterFlagSwRaster | 0x0003u };

    GoldenBytes().u32(7u).u32(0x01020304u).u32(42u).u32(0x00010003u).expectMatches(cluster);
}

TEST(LayoutsVisibleClusterTest, RuntimeFlagsSitAboveMeshletFlags)
{
    // Low 16 bits carry the cooked `MeshletFlags`; every runtime field must stay clear of them and of each other.
    constexpr UInt32 kMeshletFlagsMask = 0xFFFFu;
    const UInt32 lodBits = kVisibleClusterLodMask << kVisibleClusterLodShift;

    EXPECT_EQ(kVisibleClusterFlagSwRaster & kMeshletFlagsMask, 0u);
    EXPECT_EQ(kVisibleClusterFlagPaged & kMeshletFlagsMask, 0u);
    EXPECT_EQ(lodBits & kMeshletFlagsMask, 0u);
    EXPECT_EQ(kVisibleClusterFlagSwRaster & kVisibleClusterFlagPaged, 0u);
    EXPECT_EQ(lodBits & (kVisibleClusterFlagSwRaster | kVisibleClusterFlagPaged), 0u);
    EXPECT_EQ(lodBits, 0x00F00000u);

    const UInt32 viewBits = kVisibleClusterViewMask << kVisibleClusterViewShift;
    EXPECT_EQ(viewBits & (kMeshletFlagsMask | lodBits | kVisibleClusterFlagSwRaster | kVisibleClusterFlagPaged), 0u);
    EXPECT_EQ(viewBits, 0xFF000000u);
}

TEST(LayoutsVisibleClusterTest, ViewIndexReadsOnlyTheViewBits)
{
    const UInt32 lodBits = 0xFu << kVisibleClusterLodShift;
    const UInt32 flags = (5u << kVisibleClusterViewShift) | lodBits | kVisibleClusterFlagSwRaster | 0xFFFFu;

    EXPECT_EQ(getVisibleClusterViewIndex(flags), 5u);
    EXPECT_EQ(getVisibleClusterViewIndex(kVisibleClusterViewMask << kVisibleClusterViewShift), 255u);
    EXPECT_EQ(getVisibleClusterViewIndex(lodBits | 0xFFFFu), 0u);
    static_assert(getVisibleClusterViewIndex(3u << kVisibleClusterViewShift) == 3u);
}

TEST(LayoutsPageResidencyTest, DefaultEntryIsNotResident)
{
    const PageResidencyEntry entry{};

    EXPECT_EQ(entry.physicalSlot, kInvalidPhysicalPageSlot);
    EXPECT_EQ(entry.flags, PageResidencyFlags::None);
}

TEST(LayoutsPageResidencyTest, GoldenBytes)
{
    PageResidencyEntry entry{};
    entry.physicalSlot = 3u;
    entry.byteOffset = 3u * 65536u;
    entry.byteSize = 1000u;
    entry.flags = PageResidencyFlags::Resident | PageResidencyFlags::Pinned;

    GoldenBytes().u32(3u).u32(3u * 65536u).u32(1000u).u32(0x3u).expectMatches(entry);
}

TEST(LayoutsPageFeedbackTest, DefaultEntryRequestsNoPage)
{
    const PageFeedbackEntry entry{};

    EXPECT_EQ(entry.virtualPageId, kInvalidVirtualPageId);
    EXPECT_EQ(entry.priority, 0u);
}

TEST(LayoutsPageFeedbackTest, GoldenBytes)
{
    GoldenBytes().u32(11u).u32(256u).expectMatches(PageFeedbackEntry{ 11u, 256u });

    PageFeedbackHeader header{};
    header.requestCount = 5u;
    header.capacity = 64u;
    header.droppedCount = 1u;
    header.dedupMaskWordCount = 2u;

    GoldenBytes().u32(5u).u32(64u).u32(1u).u32(2u).expectMatches(header);
}

}   // namespace gp::rendercore::tests
