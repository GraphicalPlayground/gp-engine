// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// HLSL mirror of the `rendercore` GPU layouts (ADR-0066): split vertex stream elements and their decoders, meshlets
// and mesh tables. Every struct here matches its C++ twin in `rendercore/public/geometry/` byte for byte; change both
// together. CPU-only layouts (`MeshLayoutHeader`, `TextureLayoutHeader`, `MipEntry`) have no mirror.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/RenderCoreLayouts.hlsli"`.
//
// Vertex streams are read as `ByteAddressBuffer`s (vertex pulling): byte offsets are explicit, so no packing rule of
// the shader compiler can disagree with the C++ stride of a stream.

#pragma once

// `VertexStream` values.
#define GP_VERTEX_STREAM_POSITION       0
#define GP_VERTEX_STREAM_TANGENT_FRAME  1
#define GP_VERTEX_STREAM_UV0            2
#define GP_VERTEX_STREAM_UV1            3
#define GP_VERTEX_STREAM_COLOR          4
#define GP_VERTEX_STREAM_SKIN           5
#define GP_VERTEX_STREAM_COUNT          6

// Element strides in bytes (`getVertexStreamStride`).
#define GP_VERTEX_POSITION_STRIDE       12u   // Float32x3.
#define GP_VERTEX_TANGENT_FRAME_STRIDE  8u    // Octahedral normal + tangent, SNorm16x2 each.
#define GP_VERTEX_UV_STRIDE             4u    // UNorm16x2, decoded with the section's `uvScaleBias`.
#define GP_VERTEX_COLOR_STRIDE          4u    // UNorm8x4.
#define GP_VERTEX_SKIN_STRIDE           16u   // UInt16x4 joints + UNorm16x4 weights.

// `IndexFormat` values.
#define GP_INDEX_FORMAT_UINT16          0
#define GP_INDEX_FORMAT_UINT32          1

/// Decoded `VertexTangentFrame`.
struct TangentFrame
{
    float3 normal;          // Unit normal.
    float3 tangent;         // Unit tangent.
    float bitangentSign;    // `bitangent = bitangentSign * cross(normal, tangent)`.
};

/// Sign-extends the low (`x`) and high (`y`) halves of a packed `SNorm16x2`.
int2 unpackInt16x2(uint packed)
{
    return int2(int(packed << 16u) >> 16, int(packed) >> 16);
}

/// `fromSNorm<Int16>` for two components: `max(v / 32767, -1)`.
float2 decodeSNorm16x2(uint packed)
{
    return max(float2(unpackInt16x2(packed)) / 32767.0f, -1.0f);
}

/// `fromUNorm<UInt16>` for two components: `v / 65535`.
float2 decodeUNorm16x2(uint packed)
{
    return float2(packed & 0xFFFFu, packed >> 16u) / 65535.0f;
}

/// `fromUNorm<UInt8>` for four components: `v / 255`.
float4 decodeUNorm8x4(uint packed)
{
    return float4(packed & 0xFFu, (packed >> 8u) & 0xFFu, (packed >> 16u) & 0xFFu, packed >> 24u) / 255.0f;
}

/// Inverse octahedral mapping, mirroring `math::decodeOctahedral` (Cigolle et al., JCGT 2014).
float3 decodeOctahedral(float2 encoded)
{
    float3 result = float3(encoded, 1.0f - abs(encoded.x) - abs(encoded.y));
    if (result.z < 0.0f)
    {
        // Unfold the lower hemisphere; `>= 0` folds -0 to +1 like `signNotZero`.
        const float2 signNotZero = float2(encoded.x >= 0.0f ? 1.0f : -1.0f, encoded.y >= 0.0f ? 1.0f : -1.0f);
        result.xy = (1.0f - abs(encoded.yx)) * signNotZero;
    }
    return normalize(result);
}

/// Decodes a `VertexTangentFrame` (`packed.x`: octahedral normal, `packed.y`: octahedral tangent, sign in bit 0).
TangentFrame decodeTangentFrame(uint2 packed)
{
    TangentFrame frame;
    frame.normal = decodeOctahedral(decodeSNorm16x2(packed.x));
    frame.tangent = decodeOctahedral(decodeSNorm16x2(packed.y));
    frame.bitangentSign = (packed.y & 1u) != 0u ? -1.0f : 1.0f;
    return frame;
}

/// Decodes a `VertexUV` with its section's `UVScaleBias` (`xy`: scale, `zw`: bias): one `fma` per component.
float2 decodeUV(uint packed, float4 uvScaleBias)
{
    return decodeUNorm16x2(packed) * uvScaleBias.xy + uvScaleBias.zw;
}

/// Loads `Position` element `vertexIndex` of a stream.
float3 loadVertexPosition(ByteAddressBuffer stream, uint vertexIndex)
{
    return asfloat(stream.Load3(vertexIndex * GP_VERTEX_POSITION_STRIDE));
}

/// Loads and decodes `TangentFrame` element `vertexIndex` of a stream.
TangentFrame loadVertexTangentFrame(ByteAddressBuffer stream, uint vertexIndex)
{
    return decodeTangentFrame(stream.Load2(vertexIndex * GP_VERTEX_TANGENT_FRAME_STRIDE));
}

/// Loads and decodes `UV0` / `UV1` element `vertexIndex` of a stream.
float2 loadVertexUV(ByteAddressBuffer stream, uint vertexIndex, float4 uvScaleBias)
{
    return decodeUV(stream.Load(vertexIndex * GP_VERTEX_UV_STRIDE), uvScaleBias);
}

/// Loads and decodes `Color` element `vertexIndex` of a stream.
float4 loadVertexColor(ByteAddressBuffer stream, uint vertexIndex)
{
    return decodeUNorm8x4(stream.Load(vertexIndex * GP_VERTEX_COLOR_STRIDE));
}

#define GP_MAX_MESHLET_VERTICES         64u
#define GP_MAX_MESHLET_TRIANGLES        124u
#define GP_MESHLET_TRIANGLE_STRIDE      3u    // Three UInt8 local indices; each meshlet's run is 4-byte aligned.

// `MeshletFlags` bitmask constants.
#define GP_MESHLET_FLAG_NONE            0u
#define GP_MESHLET_FLAG_ALPHA_MASKED    1u
#define GP_MESHLET_FLAG_DOUBLE_SIDED    2u
#define GP_MESHLET_FLAG_LEAF_CLUSTER    4u
#define GP_MESHLET_FLAG_HAS_BOUNDARY    8u

/// `Meshlet` (16 B, one uint4 load).
struct Meshlet
{
    uint vertexOffset;      // First entry of the UInt32 vertex remap buffer.
    uint triangleOffset;    // First byte of the UInt8 local triangle buffer.
    uint countsAndFlags;    // Bits [0..7]: vertexCount, [8..15]: triangleCount, [16..31]: MeshletFlags.
    uint materialSlot;      // Per-section material slot index (mirrors `MeshSection::materialSlot`).
};

/// Unpacks `Meshlet::vertexCount` (<= GP_MAX_MESHLET_VERTICES).
uint getMeshletVertexCount(Meshlet m)
{
    return m.countsAndFlags & 0xFFu;
}

/// Unpacks `Meshlet::triangleCount` (<= GP_MAX_MESHLET_TRIANGLES).
uint getMeshletTriangleCount(Meshlet m)
{
    return (m.countsAndFlags >> 8u) & 0xFFu;
}

/// Unpacks `Meshlet::flags` (`GP_MESHLET_FLAG_*`).
uint getMeshletFlags(Meshlet m)
{
    return m.countsAndFlags >> 16u;
}

/// `MeshletBounds` (32 B). Back-facing when
/// `dot(center - cameraPosition, coneAxis) >= coneCutoff * length(center - cameraPosition) + radius`.
struct MeshletBounds
{
    float3 center;
    float radius;
    float3 coneAxis;
    float coneCutoff;       // 1: never cone-culled.
};

// Cluster DAG constants (`ClusterDag.hpp`, RC-1002).
#define GP_MAX_CLUSTERS_PER_GROUP           32u
#define GP_CLUSTER_HIERARCHY_BRANCH_FACTOR  4u
#define GP_CLUSTER_NODE_FLAG_NONE           0u
#define GP_CLUSTER_NODE_FLAG_LEAF           1u
#define GP_CLUSTER_POS_BITS_X               11u
#define GP_CLUSTER_POS_BITS_Y               11u
#define GP_CLUSTER_POS_BITS_Z               10u
#define GP_CLUSTER_POS_SHIFT_Y              11u
#define GP_CLUSTER_POS_SHIFT_Z              22u
#define GP_CLUSTER_POS_MAX_X                2047u
#define GP_CLUSTER_POS_MAX_Y                2047u
#define GP_CLUSTER_POS_MAX_Z                1023u

/// `ClusterGroup` (48 B, three `float4` loads): sibling clusters sharing one crack-free LOD cut boundary.
struct ClusterGroup
{
    float3 boundsCenter;        // Conservative bounding sphere center of this group.
    float boundsRadius;         // Conservative bounding sphere radius of this group.
    float3 parentBoundsCenter;  // Conservative bounding sphere center of the parent group.
    float parentBoundsRadius;   // Conservative bounding sphere radius of the parent group.
    float clusterError;         // Monotonic geometric error of this group (0 for leaf groups).
    float parentError;          // Monotonic parent geometric error (FLT_MAX for root).
    uint firstCluster;          // First cluster index in the DAG's flat `Meshlet` array.
    uint countAndLevel;         // Low 16 bits: `clusterCount`, high 16 bits: `lodLevel`.
};

/// Unpacks `ClusterGroup::clusterCount`.
uint getClusterGroupCount(ClusterGroup g)
{
    return g.countAndLevel & 0xFFFFu;
}

/// Unpacks `ClusterGroup::lodLevel`.
uint getClusterGroupLodLevel(ClusterGroup g)
{
    return g.countAndLevel >> 16u;
}

/// `ClusterHierarchyNode` (32 B, two `float4` loads): BVH node for GPU Cluster DAG traversal.
struct ClusterHierarchyNode
{
    float3 boundsCenter;        // Conservative subtree bounding sphere center.
    float boundsRadius;         // Conservative subtree bounding sphere radius.
    float maxParentError;       // Upper bound of `parentError` across this subtree.
    float minClusterError;      // Lower bound of `clusterError` across this subtree.
    uint childOffset;           // First child node index (internal) or first `ClusterGroup` index (leaf).
    uint countAndFlags;         // Low 16 bits: `childCount`, high 16 bits: `GP_CLUSTER_NODE_FLAG_*`.
};

/// Unpacks `ClusterHierarchyNode::childCount`.
uint getClusterNodeChildCount(ClusterHierarchyNode n)
{
    return n.countAndFlags & 0xFFFFu;
}

/// Unpacks `ClusterHierarchyNode::flags` (`GP_CLUSTER_NODE_FLAG_*`).
uint getClusterNodeFlags(ClusterHierarchyNode n)
{
    return n.countAndFlags >> 16u;
}

/// `ClusterPositionQuantization` (16 B, one `float4` load): uniform quantization frame for cluster-local vertices.
struct ClusterPositionQuantization
{
    float3 origin;              // Quantized local-space origin (AABB min).
    float stepSize;             // Uniform quantization step size in mesh-local units.
};

/// `QuantizedClusterPosition` (4 B): cluster-local vertex position packed as `11-11-10` bits.
struct QuantizedClusterPosition
{
    uint packed;                // Bits [0..10]: X, [11..21]: Y, [22..31]: Z.
};

/// Projects a mesh-space geometric error onto screen pixels (mirrors `computeProjectedClusterError` in `ClusterDag.hpp`).
float computeProjectedClusterError(float error, float distance, float projScale)
{
    if (error <= 0.0f)
    {
        return 0.0f;
    }
    if (distance <= 1e-6f)
    {
        return 3.402823466e+38f;
    }
    return (error * projScale) / distance;
}

/// Decodes a 32-bit `QuantizedClusterPosition` (`11-11-10`) back to mesh-local `float3`.
float3 decodeQuantizedClusterPosition(uint packed, ClusterPositionQuantization quant)
{
    const float3 q = float3(
        float(packed & GP_CLUSTER_POS_MAX_X),
        float((packed >> GP_CLUSTER_POS_SHIFT_Y) & GP_CLUSTER_POS_MAX_Y),
        float((packed >> GP_CLUSTER_POS_SHIFT_Z) & GP_CLUSTER_POS_MAX_Z)
    );
    return quant.origin + q * quant.stepSize;
}

/// `MeshBounds` (32 B): box and sphere sharing `center`.
struct MeshBounds
{
    float3 center;
    float sphereRadius;
    float3 extent;
    uint reserved;
};

/// `MeshLod` (32 B). Index and meshlet remap values are relative to `firstVertex`.
struct MeshLod
{
    uint firstVertex;
    uint vertexCount;
    uint firstIndex;
    uint indexCount;
    uint firstMeshlet;
    uint meshletCount;
    uint sectionRange;      // Low 16 bits: firstSection, high 16 bits: sectionCount.
    float geometricError;
};

/// `MeshSection` (64 B).
struct MeshSection
{
    float4 uv0ScaleBias;    // xy: scale, zw: bias.
    float4 uv1ScaleBias;
    uint firstIndex;
    uint indexCount;
    uint firstMeshlet;
    uint meshletCount;
    uint materialSlot;
    uint3 reserved;
};

/// `MeshStreamTable` (48 B): element offsets of a mesh inside the renderer's geometry pool.
struct MeshStreamTable
{
    uint vertexOffsets[GP_VERTEX_STREAM_COUNT];   // 0xFFFFFFFF: stream absent.
    uint indexOffset;
    uint meshletOffset;
    uint meshletVertexOffset;
    uint meshletTriangleOffset;
    uint indexFormat;       // Low byte: `IndexFormat`; the reserved bytes above it are always 0.
    uint reserved;
};

/// `PackedTransform3x4` (48 B): row-major 3x4 affine transform, the `VkTransformMatrixKHR` layout.
struct PackedTransform3x4
{
    float4 rows[3];
};

/// Transforms a point (implicit `w = 1`).
float3 transformPoint(PackedTransform3x4 transform, float3 position)
{
    const float4 p = float4(position, 1.0f);
    return float3(dot(transform.rows[0], p), dot(transform.rows[1], p), dot(transform.rows[2], p));
}

/// Transforms a direction (no translation).
float3 transformVector(PackedTransform3x4 transform, float3 direction)
{
    return float3(
        dot(transform.rows[0].xyz, direction), dot(transform.rows[1].xyz, direction), dot(transform.rows[2].xyz, direction)
    );
}

/// Transforms a vertex tangent frame to world space. The normal is unit length; the tangent is not normalized.
/// Normals follow the cofactor matrix, which stays perpendicular to the surface under an uneven scale. A mirroring
/// transform reverses the cross product, so the bitangent sign flips with it.
TangentFrame transformTangentFrame(PackedTransform3x4 transform, TangentFrame frame)
{
    const float3 cofactor0 = cross(transform.rows[1].xyz, transform.rows[2].xyz);
    const float3 cofactor1 = cross(transform.rows[2].xyz, transform.rows[0].xyz);
    const float3 cofactor2 = cross(transform.rows[0].xyz, transform.rows[1].xyz);
    const float handedness = (dot(transform.rows[0].xyz, cofactor0) < 0.0f) ? -1.0f : 1.0f;
    const float3 normal =
        float3(dot(cofactor0, frame.normal), dot(cofactor1, frame.normal), dot(cofactor2, frame.normal)) * handedness;
    const float lengthSquared = dot(normal, normal);

    TangentFrame worldFrame;
    // A zero scale on one axis has no normal: keep the local one rather than a NaN.
    worldFrame.normal = (lengthSquared > 0.0f) ? normal * rsqrt(lengthSquared) : frame.normal;
    worldFrame.tangent = transformVector(transform, frame.tangent);
    worldFrame.bitangentSign = frame.bitangentSign * handedness;
    return worldFrame;
}

// Buffer Device Address (BDA) helpers (Vulkan 1.2+ / SPIR-V 1.4+ PhysicalStorageBuffer).
// `vk::RawBufferLoad<T>` / `vk::RawBufferStore<T>` dereference 64-bit GPU virtual addresses returned by
// `gp::rhi::resource::Buffer::getDeviceAddress()`.
#define GP_BDA_NULL uint64_t(0)

/// Reports whether a 64-bit Buffer Device Address is non-null.
bool bdaIsValid(uint64_t address)
{
    return address != GP_BDA_NULL;
}

/// Offsets a 64-bit Buffer Device Address by `byteOffset` bytes.
uint64_t bdaOffset(uint64_t baseAddress, uint64_t byteOffset)
{
    return baseAddress + byteOffset;
}

#if defined(__spirv__)
/// Loads a 32-bit unsigned integer from a 4-byte-aligned Buffer Device Address.
uint bdaLoadUint(uint64_t address)
{
    return vk::RawBufferLoad<uint>(address, 4u);
}

/// Loads a `uint2` from a 4-byte-aligned Buffer Device Address.
uint2 bdaLoadUint2(uint64_t address)
{
    return vk::RawBufferLoad<uint2>(address, 4u);
}

/// Loads a `uint4` from a 4-byte-aligned Buffer Device Address.
uint4 bdaLoadUint4(uint64_t address)
{
    return vk::RawBufferLoad<uint4>(address, 4u);
}

/// Loads a 64-bit unsigned integer from an 8-byte-aligned Buffer Device Address.
uint64_t bdaLoadUint64(uint64_t address)
{
    return vk::RawBufferLoad<uint64_t>(address, 8u);
}

/// Loads a `float3` from a 4-byte-aligned Buffer Device Address.
float3 bdaLoadFloat3(uint64_t address)
{
    return vk::RawBufferLoad<float3>(address, 4u);
}

/// Loads a `float4` from a 4-byte-aligned Buffer Device Address.
float4 bdaLoadFloat4(uint64_t address)
{
    return vk::RawBufferLoad<float4>(address, 4u);
}

/// Stores a 32-bit unsigned integer to a 4-byte-aligned Buffer Device Address.
void bdaStoreUint(uint64_t address, uint value)
{
    vk::RawBufferStore<uint>(address, value, 4u);
}

/// Stores a 64-bit unsigned integer to an 8-byte-aligned Buffer Device Address.
void bdaStoreUint64(uint64_t address, uint64_t value)
{
    vk::RawBufferStore<uint64_t>(address, value, 8u);
}

/// Loads `Position` element `vertexIndex` from a position stream via Buffer Device Address.
float3 loadVertexPositionBda(uint64_t positionStreamAddress, uint vertexIndex)
{
    return bdaLoadFloat3(bdaOffset(positionStreamAddress, uint64_t(vertexIndex) * uint64_t(GP_VERTEX_POSITION_STRIDE)));
}

/// Loads and decodes `TangentFrame` element `vertexIndex` via Buffer Device Address.
TangentFrame loadVertexTangentFrameBda(uint64_t tangentFrameStreamAddress, uint vertexIndex)
{
    return decodeTangentFrame(
        bdaLoadUint2(bdaOffset(tangentFrameStreamAddress, uint64_t(vertexIndex) * uint64_t(GP_VERTEX_TANGENT_FRAME_STRIDE)))
    );
}

/// Loads and decodes `UV0` / `UV1` element `vertexIndex` via Buffer Device Address.
float2 loadVertexUVBda(uint64_t uvStreamAddress, uint vertexIndex, float4 uvScaleBias)
{
    return decodeUV(bdaLoadUint(bdaOffset(uvStreamAddress, uint64_t(vertexIndex) * uint64_t(GP_VERTEX_UV_STRIDE))), uvScaleBias);
}

/// Loads and decodes `Color` element `vertexIndex` via Buffer Device Address.
float4 loadVertexColorBda(uint64_t colorStreamAddress, uint vertexIndex)
{
    return decodeUNorm8x4(bdaLoadUint(bdaOffset(colorStreamAddress, uint64_t(vertexIndex) * uint64_t(GP_VERTEX_COLOR_STRIDE))));
}

/// Loads a `Meshlet` (16 B) via Buffer Device Address.
Meshlet loadMeshletBda(uint64_t meshletStreamAddress, uint meshletIndex)
{
    const uint4 raw = bdaLoadUint4(bdaOffset(meshletStreamAddress, uint64_t(meshletIndex) * uint64_t(16)));
    Meshlet result;
    result.vertexOffset = raw.x;
    result.triangleOffset = raw.y;
    result.countsAndFlags = raw.z;
    result.materialSlot = raw.w;
    return result;
}

/// Loads a `PackedTransform3x4` (48 B) via Buffer Device Address.
PackedTransform3x4 loadPackedTransformBda(uint64_t transformBufferAddress, uint instanceIndex)
{
    const uint64_t base = bdaOffset(transformBufferAddress, uint64_t(instanceIndex) * uint64_t(48));
    PackedTransform3x4 result;
    result.rows[0] = bdaLoadFloat4(base);
    result.rows[1] = bdaLoadFloat4(bdaOffset(base, uint64_t(16)));
    result.rows[2] = bdaLoadFloat4(bdaOffset(base, uint64_t(32)));
    return result;
}
#endif

// Virtual Geometry Streaming Page layouts (RC-1201, mirroring `geometry/ClusterPage.hpp`).
#define GP_CLUSTER_PAGE_MIN_BYTES (64u * 1024u)
#define GP_CLUSTER_PAGE_MAX_BYTES (128u * 1024u)
#define GP_CLUSTER_PAGE_ROOT_INDEX 0u
#define GP_CLUSTER_PAGE_INVALID_INDEX 0xFFFFFFFFu
#define GP_CLUSTER_PAGE_FLAG_ROOT (1u << 0u)
#define GP_CLUSTER_PAGE_FLAG_STREAMING (1u << 1u)
#define GP_CLUSTER_PAGE_FLAG_HAS_ATTRIBUTES (1u << 2u)

#define GP_PAGE_RESIDENCY_INVALID_SLOT 0xFFFFFFFFu
#define GP_PAGE_RESIDENCY_FLAG_NONE 0u
#define GP_PAGE_RESIDENCY_FLAG_RESIDENT (1u << 0u)
#define GP_PAGE_RESIDENCY_FLAG_PINNED (1u << 1u)
#define GP_PAGE_RESIDENCY_FLAG_PENDING_UPLOAD (1u << 2u)

/// Mirrors `gp::rendercore::PageResidencyEntry (`geometry/ClusterPageResidency.hpp`)` (16 bytes, one `uint4` load per virtual page).
struct PageResidencyEntry
{
    uint physicalSlot;
    uint byteOffset;
    uint byteSize;
    uint flags;
};

/// Mirrors `gp::rendercore::ClusterPageHeader` (64 bytes, four `uint4` loads).
struct ClusterPageHeader
{
    uint pageIndex;
    uint clusterCount;
    uint vertexCount;
    uint triangleBytes;
    uint clusterTableOffset;
    uint boundsTableOffset;
    uint quantTableOffset;
    uint positionStreamOffset;
    uint triangleStreamOffset;
    uint payloadBytes;
    uint flags;
    uint uvScaleBiasTableOffset;
    uint tangentStreamOffset;
    uint uv0StreamOffset;
    uint reserved0;
    uint reserved1;
};

/// Mirrors `gp::rendercore::ClusterPageDirectoryEntry` (40 bytes).
struct ClusterPageDirectoryEntry
{
    uint storedOffset;
    uint storedSize;
    uint rawSize;
    uint firstCluster;
    uint clusterCount;
    uint groupOffset;
    uint groupCount;
    uint lodMinMax;   // Low 16 bits: minLodLevel; high 16 bits: maxLodLevel.
    uint flags;
    uint reserved;
};

/// Mirrors `gp::rendercore::ClusterPageFixupEntry` (16 bytes).
struct ClusterPageFixupEntry
{
    uint pageIndex;
    uint localClusterIndex;
    uint groupIndex;
    uint parentPageIndex;
};

/// Mirrors `gp::rendercore::ClusterPagesChunkHeader` (48 bytes).
struct ClusterPagesChunkHeader
{
    uint pageCount;
    uint rootPageCount;
    uint clusterCount;
    uint groupCount;
    uint maxPageBytes;
    uint directoryByteOffset;
    uint fixupByteOffset;
    uint pagesByteOffset;
    uint dependencyRangeByteOffset;
    uint dependencyPageByteOffset;
    uint dependencyPageCount;
    uint directoryEntrySize;
};

/// Loads a `ClusterPageHeader` (64 B) from a `ByteAddressBuffer` page pool at `pageByteOffset`.
ClusterPageHeader loadClusterPageHeader(ByteAddressBuffer pagePool, uint pageByteOffset)
{
    const uint4 w0 = pagePool.Load4(pageByteOffset);
    const uint4 w1 = pagePool.Load4(pageByteOffset + 16u);
    const uint4 w2 = pagePool.Load4(pageByteOffset + 32u);
    const uint4 w3 = pagePool.Load4(pageByteOffset + 48u);
    ClusterPageHeader result;
    result.pageIndex = w0.x;
    result.clusterCount = w0.y;
    result.vertexCount = w0.z;
    result.triangleBytes = w0.w;
    result.clusterTableOffset = w1.x;
    result.boundsTableOffset = w1.y;
    result.quantTableOffset = w1.z;
    result.positionStreamOffset = w1.w;
    result.triangleStreamOffset = w2.x;
    result.payloadBytes = w2.y;
    result.flags = w2.z;
    result.uvScaleBiasTableOffset = w2.w;
    result.tangentStreamOffset = w3.x;
    result.uv0StreamOffset = w3.y;
    result.reserved0 = w3.z;
    result.reserved1 = w3.w;
    return result;
}

/// Loads a page-local `Meshlet` (16 B) from `pagePool`.
Meshlet loadPageMeshlet(ByteAddressBuffer pagePool, uint pageByteOffset, ClusterPageHeader hdr, uint localClusterIdx)
{
    const uint4 raw = pagePool.Load4(pageByteOffset + hdr.clusterTableOffset + localClusterIdx * 16u);
    Meshlet m;
    m.vertexOffset = raw.x;
    m.triangleOffset = raw.y;
    m.countsAndFlags = raw.z;
    m.materialSlot = raw.w;
    return m;
}

/// Loads a page-local `ClusterPositionQuantization` (16 B) from `pagePool`.
ClusterPositionQuantization loadPageQuantization(
    ByteAddressBuffer pagePool, uint pageByteOffset, ClusterPageHeader hdr, uint localClusterIdx
)
{
    const float4 raw = asfloat(pagePool.Load4(pageByteOffset + hdr.quantTableOffset + localClusterIdx * 16u));
    ClusterPositionQuantization q;
    q.origin = raw.xyz;
    q.stepSize = raw.w;
    return q;
}

/// Loads a page-local `UVScaleBias` (16 B) from `pagePool` (returns identity `(1, 1, 0, 0)` if absent).
float4 loadPageUvScaleBias(ByteAddressBuffer pagePool, uint pageByteOffset, ClusterPageHeader hdr, uint localClusterIdx)
{
    if ((hdr.flags & GP_CLUSTER_PAGE_FLAG_HAS_ATTRIBUTES) == 0u || hdr.uvScaleBiasTableOffset == 0u)
    {
        return float4(1.0f, 1.0f, 0.0f, 0.0f);
    }
    return asfloat(pagePool.Load4(pageByteOffset + hdr.uvScaleBiasTableOffset + localClusterIdx * 16u));
}

/// Loads and decodes a page-local quantized vertex position from `pagePool`.
float3 loadPageVertexPosition(
    ByteAddressBuffer pagePool,
    uint pageByteOffset,
    ClusterPageHeader hdr,
    ClusterPositionQuantization quant,
    uint pageVertexIndex
)
{
    const uint packed = pagePool.Load(pageByteOffset + hdr.positionStreamOffset + pageVertexIndex * 4u);
    return decodeQuantizedClusterPosition(packed, quant);
}

/// Loads and decodes a page-local `VertexTangentFrame` from `pagePool`.
TangentFrame loadPageVertexTangentFrame(
    ByteAddressBuffer pagePool, uint pageByteOffset, ClusterPageHeader hdr, uint pageVertexIndex
)
{
    if ((hdr.flags & GP_CLUSTER_PAGE_FLAG_HAS_ATTRIBUTES) == 0u || hdr.tangentStreamOffset == 0u)
    {
        TangentFrame fallback;
        fallback.normal = float3(0.0f, 1.0f, 0.0f);
        fallback.tangent = float3(1.0f, 0.0f, 0.0f);
        fallback.bitangentSign = 1.0f;
        return fallback;
    }
    const uint2 packed = pagePool.Load2(pageByteOffset + hdr.tangentStreamOffset + pageVertexIndex * 8u);
    return decodeTangentFrame(packed);
}

/// Loads and decodes a page-local `VertexUV` from `pagePool`.
float2 loadPageVertexUV0(
    ByteAddressBuffer pagePool, uint pageByteOffset, ClusterPageHeader hdr, uint pageVertexIndex, float4 uvScaleBias
)
{
    if ((hdr.flags & GP_CLUSTER_PAGE_FLAG_HAS_ATTRIBUTES) == 0u || hdr.uv0StreamOffset == 0u)
    {
        return float2(0.0f, 0.0f);
    }
    const uint packed = pagePool.Load(pageByteOffset + hdr.uv0StreamOffset + pageVertexIndex * 4u);
    return decodeUV(packed, uvScaleBias);
}

/// Loads a single byte from a page's local triangle stream in `pagePool`.
uint loadPageTriangleByte(ByteAddressBuffer pagePool, uint pageByteOffset, ClusterPageHeader hdr, uint localTriByteOffset)
{
    const uint byteAddr = pageByteOffset + hdr.triangleStreamOffset + localTriByteOffset;
    const uint word = pagePool.Load(byteAddr & ~3u);
    return (word >> ((byteAddr & 3u) * 8u)) & 0xFFu;
}

#if defined(__spirv__)
/// Loads a `ClusterPageHeader` (64 B) from the start of a resident page via Buffer Device Address.
ClusterPageHeader loadClusterPageHeaderBda(uint64_t pageBaseAddress)
{
    const uint4 w0 = bdaLoadUint4(pageBaseAddress);
    const uint4 w1 = bdaLoadUint4(bdaOffset(pageBaseAddress, uint64_t(16)));
    const uint4 w2 = bdaLoadUint4(bdaOffset(pageBaseAddress, uint64_t(32)));
    const uint4 w3 = bdaLoadUint4(bdaOffset(pageBaseAddress, uint64_t(48)));
    ClusterPageHeader result;
    result.pageIndex = w0.x;
    result.clusterCount = w0.y;
    result.vertexCount = w0.z;
    result.triangleBytes = w0.w;
    result.clusterTableOffset = w1.x;
    result.boundsTableOffset = w1.y;
    result.quantTableOffset = w1.z;
    result.positionStreamOffset = w1.w;
    result.triangleStreamOffset = w2.x;
    result.payloadBytes = w2.y;
    result.flags = w2.z;
    result.uvScaleBiasTableOffset = w2.w;
    result.tangentStreamOffset = w3.x;
    result.uv0StreamOffset = w3.y;
    result.reserved0 = w3.z;
    result.reserved1 = w3.w;
    return result;
}
#endif
