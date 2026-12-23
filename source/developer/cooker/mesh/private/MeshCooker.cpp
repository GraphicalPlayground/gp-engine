// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "MeshCooker.hpp"
#include "ClusterDagCooker.hpp"
#include "ClusterPageCooker.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/Meshlet.hpp"
#include "geometry/VertexPacking.hpp"
#include "geometry/VertexStreams.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/geometry/primitives/Aabb.hpp"
#include "maths/packing/OctahedralPacking.hpp"
#include "memory/Memory.hpp"
#include "meshoptimizer.h"
#include "mikktspace.h"
#include <algorithm>
#include <cmath>

namespace gp::cooker
{

namespace
{

using Vec2 = math::Vector2<Float32>;
using Vec3 = math::Vector3<Float32>;
using Vec4 = math::Vector4<Float32>;

/// @brief Full-precision vertex used while cooking; its bytes are the weld key.
struct CookVertex
{
public:
    Vec3 position{};
    Vec3 normal{};
    Vec4 tangent{};
    Vec2 uv0{};
    Vec2 uv1{};
    Vec4 color{};
    rendercore::VertexSkin skin{};   //<! Already quantized: influences weld only when bit-identical.
    UInt32 section{ 0u };            //<! Material slot, then index of the section run.
};

/// @brief Quantized vertex as the GPU will see it; its raw bytes are the weld key.
struct WeldKey
{
public:
    Vec3 position{};
    rendercore::VertexTangentFrame frame{};
    rendercore::VertexUV uv0{};
    rendercore::VertexUV uv1{};
    rendercore::VertexColor color{};
    rendercore::VertexSkin skin{};
    UInt32 section{ 0u };
};

static_assert(sizeof(WeldKey) == 52u, "WeldKey must have no padding: its raw bytes are compared when welding.");

/// @brief Contiguous range of LOD 0 triangles sharing one material slot.
struct SectionRun
{
public:
    UInt32 materialSlot{ 0u };
    UInt32 firstIndex{ 0u };
    UInt32 indexCount{ 0u };
    Vec2 minUV0{ 0.0f };
    Vec2 maxUV0{ 0.0f };
    Vec2 minUV1{ 0.0f };
    Vec2 maxUV1{ 0.0f };
    bool isDoubleSided{ false };
};

/// @brief Everything the cooker accumulates across LODs before writing the chunks.
struct CookedStreams
{
public:
    gp::Vector<rendercore::MeshLod> lods{};
    gp::Vector<rendercore::MeshSection> sections{};
    gp::Vector<CookVertex> vertices{};   //<! Every LOD's vertices, back to back.
    gp::Vector<UInt32> indices{};        //<! LOD-relative indices.
    gp::Vector<rendercore::Meshlet> meshlets{};
    gp::Vector<rendercore::MeshletBounds> meshletBounds{};
    gp::Vector<UInt32> meshletVertices{};
    gp::Vector<UInt8> meshletTriangles{};
    UInt32 maxLodVertexCount{ 0u };
};

/// @brief Normalizes a vector, falling back to a given unit vector when it is degenerate.
/// @param[in] value Vector to normalize.
/// @param[in] fallback Unit vector returned for a zero-length input.
/// @return Unit vector.
[[nodiscard]] Vec3 normalizeOr(Vec3 value, const Vec3& fallback) noexcept
{
    return value.normalize() ? value : fallback;
}

/// @brief Builds a unit tangent orthogonal to a unit normal (branchless orthonormal basis).
/// @param[in] normal Unit normal.
/// @return Unit tangent.
[[nodiscard]] Vec3 makeAnyTangent(const Vec3& normal) noexcept
{
    const Float32 sign = std::copysign(1.0f, normal.z);
    const Float32 a = -1.0f / (sign + normal.z);
    const Float32 b = normal.x * normal.y * a;
    return Vec3(1.0f + sign * normal.x * normal.x * a, sign * b, -sign * normal.x);
}

/// @brief Checks array sizes and index ranges before any work.
/// @param[in] desc Source mesh.
/// @return True when the description can be cooked.
[[nodiscard]] bool isDescriptionValid(const MeshDescription& desc) noexcept
{
    const USize vertexCount = desc.positions.size();
    const USize triangleCount = desc.indices.size() / 3u;
    const bool areSizesValid = vertexCount > 0u && triangleCount > 0u && desc.indices.size() % 3u == 0u &&
                               (desc.normals.isEmpty() || desc.normals.size() == vertexCount) &&
                               (desc.tangents.isEmpty() || desc.tangents.size() == vertexCount) &&
                               (desc.uv0.isEmpty() || desc.uv0.size() == vertexCount) &&
                               (desc.uv1.isEmpty() || desc.uv1.size() == vertexCount) &&
                               (desc.colors.isEmpty() || desc.colors.size() == vertexCount) &&
                               (desc.skin.isEmpty() || desc.skin.size() == vertexCount) &&
                               (desc.triangleSections.isEmpty() || desc.triangleSections.size() == triangleCount);
    if (!areSizesValid)
    {
        return false;
    }

    for (const UInt32 index: desc.indices)
    {
        if (index >= vertexCount)
        {
            return false;
        }
    }
    return true;
}

/// @brief MikkTSpace user data: an unindexed corner array (3 corners per face).
struct MikkCorners
{
public:
    CookVertex* corners{ nullptr };
    int faceCount{ 0 };
};

[[nodiscard]] CookVertex&
    getMikkCorner(const SMikkTSpaceContext* const context, const int face, const int vertex) noexcept
{
    const MikkCorners* const data = static_cast<const MikkCorners*>(context->m_pUserData);
    return data->corners[static_cast<USize>(face) * 3u + static_cast<USize>(vertex)];
}

int mikkGetNumFaces(const SMikkTSpaceContext* const context) noexcept
{
    return static_cast<const MikkCorners*>(context->m_pUserData)->faceCount;
}

int mikkGetNumVerticesOfFace(const SMikkTSpaceContext* const /*context*/, const int /*face*/) noexcept
{
    return 3;
}

void mikkGetPosition(const SMikkTSpaceContext* const context, float out[], const int face, const int vertex) noexcept
{
    const CookVertex& corner = getMikkCorner(context, face, vertex);
    out[0] = corner.position.x;
    out[1] = corner.position.y;
    out[2] = corner.position.z;
}

void mikkGetNormal(const SMikkTSpaceContext* const context, float out[], const int face, const int vertex) noexcept
{
    const CookVertex& corner = getMikkCorner(context, face, vertex);
    out[0] = corner.normal.x;
    out[1] = corner.normal.y;
    out[2] = corner.normal.z;
}

void mikkGetTexCoord(const SMikkTSpaceContext* const context, float out[], const int face, const int vertex) noexcept
{
    const CookVertex& corner = getMikkCorner(context, face, vertex);
    out[0] = corner.uv0.x;
    out[1] = corner.uv0.y;
}

void mikkSetTSpaceBasic(
    const SMikkTSpaceContext* const context, const float tangent[], const float sign, const int face, const int vertex
) noexcept
{
    getMikkCorner(context, face, vertex).tangent = Vec4(tangent[0], tangent[1], tangent[2], sign);
}

/// @brief Generates MikkTSpace tangents on corners (normals and `uv0` must be set).
/// @param[in,out] corners Unindexed corners; receives `tangent`.
/// @return True on success.
[[nodiscard]] bool generateMikkTangents(gp::Vector<CookVertex>& corners) noexcept
{
    SMikkTSpaceInterface callbacks{};
    callbacks.m_getNumFaces = &mikkGetNumFaces;
    callbacks.m_getNumVerticesOfFace = &mikkGetNumVerticesOfFace;
    callbacks.m_getPosition = &mikkGetPosition;
    callbacks.m_getNormal = &mikkGetNormal;
    callbacks.m_getTexCoord = &mikkGetTexCoord;
    callbacks.m_setTSpaceBasic = &mikkSetTSpaceBasic;

    MikkCorners data{ corners.data(), static_cast<int>(corners.size() / 3u) };
    SMikkTSpaceContext context{};
    context.m_pInterface = &callbacks;
    context.m_pUserData = &data;
    return genTangSpaceDefault(&context) != 0;
}

/// @brief Step 1: expands the indexed mesh into corners and fills missing normals and tangents.
/// @param[in] desc Validated source mesh.
/// @param[out] outCorners One `CookVertex` per index.
/// @return False if tangent generation failed.
[[nodiscard]] bool expandCorners(const MeshDescription& desc, gp::Vector<CookVertex>& outCorners) noexcept
{
    const USize cornerCount = desc.indices.size();
    outCorners.resize(cornerCount);
    gp::memory::setMemory(static_cast<void*>(outCorners.data()), 0, cornerCount * sizeof(CookVertex));

    const Vec3 up(0.0f, 0.0f, 1.0f);
    // A mesh may mix parts with and without the attributes: a zero vector marks a missing one.
    const auto hasNormal = [&desc](const UInt32 source) -> bool
    {
        return !desc.normals.isEmpty() && desc.normals[source].lengthSquared() > 0.0f;
    };
    const auto hasTangent = [&desc, &hasNormal](const UInt32 source) -> bool
    {
        return hasNormal(source) && !desc.tangents.isEmpty() && desc.tangents[source].w != 0.0f;
    };
    bool isAnyTangentMissing = false;
    for (USize corner = 0u; corner < cornerCount; ++corner)
    {
        const UInt32 source = desc.indices[corner];
        CookVertex& vertex = outCorners[corner];
        vertex.position = desc.positions[source];
        if (hasNormal(source))
        {
            vertex.normal = normalizeOr(desc.normals[source], up);
        }
        else
        {
            const USize first = corner - corner % 3u;
            const Vec3& p0 = desc.positions[desc.indices[first]];
            const Vec3& p1 = desc.positions[desc.indices[first + 1u]];
            const Vec3& p2 = desc.positions[desc.indices[first + 2u]];
            vertex.normal = normalizeOr((p1 - p0).cross(p2 - p0), up);
        }
        vertex.tangent = hasTangent(source) ? desc.tangents[source] : Vec4(0.0f, 0.0f, 0.0f, 1.0f);
        isAnyTangentMissing = isAnyTangentMissing || !hasTangent(source);
        vertex.uv0 = desc.uv0.isEmpty() ? Vec2(0.0f) : desc.uv0[source];
        vertex.uv1 = desc.uv1.isEmpty() ? Vec2(0.0f) : desc.uv1[source];
        vertex.color = desc.colors.isEmpty() ? Vec4(0.0f) : desc.colors[source];
        vertex.skin = desc.skin.isEmpty() ? rendercore::VertexSkin{} : desc.skin[source];
        vertex.section = desc.triangleSections.isEmpty() ? 0u : desc.triangleSections[corner / 3u];
    }

    if (isAnyTangentMissing && !desc.uv0.isEmpty())
    {
        if (!generateMikkTangents(outCorners))
        {
            return false;
        }
        for (USize corner = 0u; corner < cornerCount; ++corner)
        {
            if (hasTangent(desc.indices[corner]))
            {
                outCorners[corner].tangent = desc.tangents[desc.indices[corner]];
            }
        }
    }

    // Orthonormalize: imported tangents are rarely exactly orthogonal, and without UVs any basis will do.
    for (CookVertex& vertex: outCorners)
    {
        const Vec3 tangent(vertex.tangent.x, vertex.tangent.y, vertex.tangent.z);
        const Vec3 orthogonal = tangent - vertex.normal * vertex.normal.dot(tangent);
        const Vec3 unitTangent = normalizeOr(orthogonal, makeAnyTangent(vertex.normal));
        vertex.tangent = Vec4(unitTangent.x, unitTangent.y, unitTangent.z, vertex.tangent.w < 0.0f ? -1.0f : 1.0f);
    }
    return true;
}

/// @brief Step 5 and 6 for one LOD: vertex cache order, vertex compaction, meshlets, then appends to `streams`.
/// @param[in] vertices Welded vertices (all of LOD 0).
/// @param[in] runs Section runs of LOD 0 (one output section each).
/// @param[in] lodIndices LOD indices into `vertices`, grouped by run.
/// @param[in] runIndexCounts Index count of each run inside `lodIndices`.
/// @param[in] geometricError Absolute error of the LOD.
/// @param[in] settings Cook settings.
/// @param[in,out] streams Accumulated output.
void emitLod(
    const gp::Vector<CookVertex>& vertices,
    const gp::Vector<SectionRun>& runs,
    gp::Vector<UInt32>& lodIndices,
    const gp::Vector<UInt32>& runIndexCounts,
    const Float32 geometricError,
    const MeshCookSettings& settings,
    CookedStreams& streams
) noexcept
{
    const USize weldedCount = vertices.size();

    gp::Vector<UInt32> scratch{};
    UInt32 runStart = 0u;
    for (const UInt32 runCount: runIndexCounts)
    {
        scratch.resize(runCount);
        meshopt_optimizeVertexCache(scratch.data(), lodIndices.data() + runStart, runCount, weldedCount);
        gp::memory::copyMemory(lodIndices.data() + runStart, scratch.data(), runCount * sizeof(UInt32));
        runStart += runCount;
    }

    // Keep only the vertices this LOD uses, in first-use order (vertex fetch locality); indices become LOD-relative.
    gp::Vector<UInt32> fetchRemap{};
    fetchRemap.resize(weldedCount);
    const USize lodVertexCount =
        meshopt_optimizeVertexFetchRemap(fetchRemap.data(), lodIndices.data(), lodIndices.size(), weldedCount);
    for (UInt32& index: lodIndices)
    {
        index = fetchRemap[index];
    }

    rendercore::MeshLod lod{};
    lod.firstVertex = static_cast<UInt32>(streams.vertices.size());
    lod.vertexCount = static_cast<UInt32>(lodVertexCount);
    lod.firstIndex = static_cast<UInt32>(streams.indices.size());
    lod.indexCount = static_cast<UInt32>(lodIndices.size());
    lod.firstMeshlet = static_cast<UInt32>(streams.meshlets.size());
    lod.firstSection = static_cast<UInt16>(streams.sections.size());
    lod.sectionCount = static_cast<UInt16>(runs.size());
    lod.geometricError = geometricError;

    streams.vertices.resize(lod.firstVertex + lodVertexCount);
    CookVertex* const lodVertices = streams.vertices.data() + lod.firstVertex;
    for (USize i = 0u; i < weldedCount; ++i)
    {
        if (fetchRemap[i] != ~0u)
        {
            lodVertices[fetchRemap[i]] = vertices[i];
        }
    }
    streams.indices.append(lodIndices.data(), lodIndices.size());
    streams.maxLodVertexCount = gp::math::max(streams.maxLodVertexCount, lod.vertexCount);

    const bool isLeafLod = streams.lods.isEmpty();
    const rendercore::MeshletFlags baseClusterFlags =
        isLeafLod ? rendercore::MeshletFlags::LeafCluster : rendercore::MeshletFlags::None;

    const Float32* const lodPositions = &lodVertices[0].position.x;
    gp::Vector<meshopt_Meshlet> meshlets{};
    gp::Vector<UInt32> meshletVertices{};
    gp::Vector<UInt8> meshletTriangles{};
    runStart = 0u;
    for (USize run = 0u; run < runs.size(); ++run)
    {
        const UInt32 runCount = runIndexCounts[run];
        const UInt32* const runIndices = lodIndices.data() + runStart;

        rendercore::MeshSection section{};
        section.uv0ScaleBias = rendercore::computeUVScaleBias(runs[run].minUV0, runs[run].maxUV0);
        section.uv1ScaleBias = rendercore::computeUVScaleBias(runs[run].minUV1, runs[run].maxUV1);
        section.firstIndex = lod.firstIndex + runStart;
        section.indexCount = runCount;
        section.firstMeshlet = static_cast<UInt32>(streams.meshlets.size());
        section.materialSlot = runs[run].materialSlot;

        const USize maxMeshlets =
            meshopt_buildMeshletsBound(runCount, rendercore::kMaxMeshletVertices, rendercore::kMaxMeshletTriangles);
        meshlets.resize(maxMeshlets);
        meshletVertices.resize(maxMeshlets * rendercore::kMaxMeshletVertices);
        meshletTriangles.resize(maxMeshlets * rendercore::kMaxMeshletTriangles * 3u);
        const USize meshletCount = meshopt_buildMeshlets(
            meshlets.data(),
            meshletVertices.data(),
            meshletTriangles.data(),
            runIndices,
            runCount,
            lodPositions,
            lodVertexCount,
            sizeof(CookVertex),
            rendercore::kMaxMeshletVertices,
            rendercore::kMaxMeshletTriangles,
            settings.meshletConeWeight
        );

        for (USize m = 0u; m < meshletCount; ++m)
        {
            const meshopt_Meshlet& source = meshlets[m];
            const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
                meshletVertices.data() + source.vertex_offset,
                meshletTriangles.data() + source.triangle_offset,
                source.triangle_count,
                lodPositions,
                lodVertexCount,
                sizeof(CookVertex)
            );

            rendercore::Meshlet meshlet{};
            meshlet.vertexOffset = static_cast<UInt32>(streams.meshletVertices.size());
            meshlet.triangleOffset = static_cast<UInt32>(streams.meshletTriangles.size());
            meshlet.vertexCount = static_cast<UInt8>(source.vertex_count);
            meshlet.triangleCount = static_cast<UInt8>(source.triangle_count);
            meshlet.flags =
                runs[run].isDoubleSided ? (baseClusterFlags | rendercore::MeshletFlags::DoubleSided) : baseClusterFlags;
            meshlet.materialSlot = section.materialSlot;
            streams.meshlets.pushBack(meshlet);

            rendercore::MeshletBounds culling{};
            culling.center = Vec3(bounds.center[0], bounds.center[1], bounds.center[2]);
            culling.radius = bounds.radius;
            culling.coneAxis = Vec3(bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2]);
            culling.coneCutoff = bounds.cone_cutoff;
            streams.meshletBounds.pushBack(culling);

            streams.meshletVertices.append(meshletVertices.data() + source.vertex_offset, source.vertex_count);
            const USize triangleBytes = static_cast<USize>(source.triangle_count) * 3u;
            streams.meshletTriangles.append(meshletTriangles.data() + source.triangle_offset, triangleBytes);
            const USize aligned = (streams.meshletTriangles.size() + rendercore::kMeshletTriangleAlignment - 1u) &
                                  ~static_cast<USize>(rendercore::kMeshletTriangleAlignment - 1u);
            streams.meshletTriangles.resize(aligned, 0u);
        }

        section.meshletCount = static_cast<UInt32>(meshletCount);
        streams.sections.pushBack(section);
        runStart += runCount;
    }

    lod.meshletCount = static_cast<UInt32>(streams.meshlets.size()) - lod.firstMeshlet;
    streams.lods.pushBack(lod);
}

/// @brief Step 7-8: quantizes the accumulated vertices, writes every discrete chunk, and emits the `ClusterDag` chunk.
/// @param[in] streams Accumulated output.
/// @param[in] runs Section runs (for the UV scale/bias of each vertex).
/// @param[in] desc Source mesh (which optional streams exist).
/// @param[in] settings Cook settings (cone weight for DAG meshlets).
/// @param[in,out] writer Blob writer.
/// @param[in,out] jobSystem Optional job system for the Cluster DAG.
/// @return True if all chunks including `ClusterDag` were written successfully.
[[nodiscard]] bool writeChunks(
    const CookedStreams& streams,
    const gp::Vector<SectionRun>& runs,
    const MeshDescription& desc,
    const MeshCookSettings& settings,
    AssetBlobWriter& writer,
    gp::thread::JobSystem* const jobSystem
) noexcept
{
    using namespace rendercore;

    const bool hasUV1 = !desc.uv1.isEmpty();
    const bool hasColor = !desc.colors.isEmpty();
    const bool hasSkin = !desc.skin.isEmpty();
    const USize vertexCount = streams.vertices.size();

    gp::Vector<UVScaleBias> uv0ScaleBias{};
    gp::Vector<UVScaleBias> uv1ScaleBias{};
    for (const SectionRun& run: runs)
    {
        uv0ScaleBias.pushBack(computeUVScaleBias(run.minUV0, run.maxUV0));
        uv1ScaleBias.pushBack(computeUVScaleBias(run.minUV1, run.maxUV1));
    }

    gp::Vector<VertexPosition> positions{};
    gp::Vector<VertexTangentFrame> tangentFrames{};
    gp::Vector<VertexUV> uv0{};
    gp::Vector<VertexUV> uv1{};
    gp::Vector<VertexColor> colors{};
    gp::Vector<VertexSkin> skins{};
    positions.reserve(vertexCount);
    tangentFrames.reserve(vertexCount);
    uv0.reserve(vertexCount);
    for (const CookVertex& vertex: streams.vertices)
    {
        positions.pushBack(vertex.position);
        tangentFrames.pushBack(packTangentFrame(
            vertex.normal, Vec3(vertex.tangent.x, vertex.tangent.y, vertex.tangent.z), vertex.tangent.w
        ));
        uv0.pushBack(packUV(vertex.uv0, uv0ScaleBias[vertex.section]));
        if (hasUV1)
        {
            uv1.pushBack(packUV(vertex.uv1, uv1ScaleBias[vertex.section]));
        }
        if (hasColor)
        {
            colors.pushBack(packColor(vertex.color));
        }
        if (hasSkin)
        {
            skins.pushBack(vertex.skin);
        }
    }

    // Bounds of LOD 0: box, then the farthest vertex from its center.
    const MeshLod& lod0 = streams.lods[0];
    math::Aabb box{};
    for (UInt32 i = 0u; i < lod0.vertexCount; ++i)
    {
        box.merge(positions[lod0.firstVertex + i]);
    }
    Float32 radiusSquared = 0.0f;
    const Vec3 center = box.getCenter();
    for (UInt32 i = 0u; i < lod0.vertexCount; ++i)
    {
        const Vec3 offset = positions[lod0.firstVertex + i] - center;
        radiusSquared = gp::math::max(radiusSquared, offset.dot(offset));
    }

    MeshLayoutHeader header{};
    header.bounds = MeshBounds::fromAabb(box, gp::math::sqrt(radiusSquared));
    header.vertexCount = static_cast<UInt32>(vertexCount);
    header.indexCount = static_cast<UInt32>(streams.indices.size());
    header.meshletCount = static_cast<UInt32>(streams.meshlets.size());
    header.meshletVertexCount = static_cast<UInt32>(streams.meshletVertices.size());
    header.meshletTriangleByteCount = static_cast<UInt32>(streams.meshletTriangles.size());
    header.sectionCount = static_cast<UInt16>(streams.sections.size());
    header.lodCount = static_cast<UInt8>(streams.lods.size());
    header.indexFormat = selectIndexFormat(streams.maxLodVertexCount);
    header.streams = VertexStreamMask::Required;
    header.streams |= hasUV1 ? VertexStreamMask::UV1 : VertexStreamMask::None;
    header.streams |= hasColor ? VertexStreamMask::Color : VertexStreamMask::None;
    header.streams |= hasSkin ? VertexStreamMask::Skin : VertexStreamMask::None;

    // Select the cooked ray-tracing fallback LOD closest to `settings.rtFallbackPercentTriangles` of LOD 0 triangles.
    const Float32 rtPercent = gp::math::clamp(settings.rtFallbackPercentTriangles, 0.01f, 1.0f);
    UInt8 selectedRtFallbackLod = 0u;
    if ((rtPercent < 0.999f) && (streams.lods.size() > 1u) && (lod0.indexCount >= 3u))
    {
        const Float32 targetTris = gp::math::max(1.0f, static_cast<Float32>(lod0.indexCount / 3u) * rtPercent);
        Float32 bestDelta = std::fabs(static_cast<Float32>(lod0.indexCount / 3u) - targetTris);
        for (USize lodIdx = 1u; lodIdx < streams.lods.size(); ++lodIdx)
        {
            const UInt32 lodTris = streams.lods[lodIdx].indexCount / 3u;
            const Float32 delta = std::fabs(static_cast<Float32>(lodTris) - targetTris);
            if (delta < bestDelta)
            {
                bestDelta = delta;
                selectedRtFallbackLod = static_cast<UInt8>(lodIdx);
            }
        }
    }
    header.rtFallbackLodIndex = selectedRtFallbackLod;

    gp::Vector<UInt8> layout{};
    layout.append(reinterpret_cast<const UInt8*>(&header), sizeof(header));
    layout.append(reinterpret_cast<const UInt8*>(streams.lods.data()), streams.lods.size() * sizeof(MeshLod));
    layout.append(
        reinterpret_cast<const UInt8*>(streams.sections.data()), streams.sections.size() * sizeof(MeshSection)
    );
    writer.addChunk(asset::ChunkType::MeshLayout, layout);

    const auto streamChunk = [](const VertexStream stream) -> asset::ChunkType
    {
        return asset::makeVertexStreamChunk(static_cast<UInt32>(stream));
    };
    writer.addChunkOf(streamChunk(VertexStream::Position), gp::ConstVectorView<VertexPosition>(positions));
    writer.addChunkOf(streamChunk(VertexStream::TangentFrame), gp::ConstVectorView<VertexTangentFrame>(tangentFrames));
    writer.addChunkOf(streamChunk(VertexStream::UV0), gp::ConstVectorView<VertexUV>(uv0));
    if (hasUV1)
    {
        writer.addChunkOf(streamChunk(VertexStream::UV1), gp::ConstVectorView<VertexUV>(uv1));
    }
    if (hasColor)
    {
        writer.addChunkOf(streamChunk(VertexStream::Color), gp::ConstVectorView<VertexColor>(colors));
    }
    if (hasSkin)
    {
        writer.addChunkOf(streamChunk(VertexStream::Skin), gp::ConstVectorView<VertexSkin>(skins));
    }

    if (header.indexFormat == IndexFormat::UInt16)
    {
        gp::Vector<UInt16> indices16{};
        indices16.reserve(streams.indices.size());
        for (const UInt32 index: streams.indices)
        {
            indices16.pushBack(static_cast<UInt16>(index));
        }
        writer.addChunkOf(asset::ChunkType::IndexBuffer, gp::ConstVectorView<UInt16>(indices16));
    }
    else
    {
        writer.addChunkOf(asset::ChunkType::IndexBuffer, gp::ConstVectorView<UInt32>(streams.indices));
    }

    writer.addChunkOf(asset::ChunkType::Meshlets, gp::ConstVectorView<Meshlet>(streams.meshlets));
    writer.addChunkOf(asset::ChunkType::MeshletBounds, gp::ConstVectorView<MeshletBounds>(streams.meshletBounds));
    writer.addChunkOf(asset::ChunkType::MeshletVertices, gp::ConstVectorView<UInt32>(streams.meshletVertices));
    writer.addChunk(asset::ChunkType::MeshletTriangles, streams.meshletTriangles);

    // Build and emit the continuous Cluster DAG from LOD 0's fetch-reordered vertices and indices so every DAG cluster
    // indexes directly into LOD 0's uploaded GPU vertex streams.
    const gp::ConstVectorView<VertexPosition> lod0Positions(positions.data() + lod0.firstVertex, lod0.vertexCount);
    const gp::ConstVectorView<UInt32> lod0Indices(streams.indices.data() + lod0.firstIndex, lod0.indexCount);
    gp::Vector<UInt32> lod0TriangleMaterials{};
    lod0TriangleMaterials.resize(lod0.indexCount / 3u, 0u);
    for (UInt32 s = 0u; s < lod0.sectionCount; ++s)
    {
        const MeshSection& section = streams.sections[lod0.firstSection + s];
        const UInt32 firstTri = (section.firstIndex - lod0.firstIndex) / 3u;
        const UInt32 triCount = section.indexCount / 3u;
        for (UInt32 t = 0u; t < triCount; ++t)
        {
            lod0TriangleMaterials[firstTri + t] = section.materialSlot;
        }
    }

    gp::Vector<math::Vector3F> lod0Normals{};
    lod0Normals.reserve(lod0.vertexCount);
    for (UInt32 v = 0u; v < lod0.vertexCount; ++v)
    {
        lod0Normals.pushBack(math::decodeOct16(tangentFrames[lod0.firstVertex + v].normal));
    }

    ClusterDagCookSettings dagSettings{};
    dagSettings.meshletConeWeight = settings.meshletConeWeight;
    ClusterDagData dag{};
    if (!buildClusterDag(
            lod0Positions,
            lod0Indices,
            gp::ConstVectorView<UInt32>(lod0TriangleMaterials),
            dagSettings,
            dag,
            lod0Normals,
            jobSystem
        ))
    {
        return false;
    }
    for (Meshlet& cluster: dag.clusters)
    {
        for (const SectionRun& run: runs)
        {
            if (run.isDoubleSided && run.materialSlot == cluster.materialSlot)
            {
                cluster.flags = cluster.flags | MeshletFlags::DoubleSided;
            }
        }
    }
    if (!writeClusterDagChunk(dag, writer))
    {
        return false;
    }

    // Pack the Cluster DAG and LOD 0 vertex attributes into self-contained <= 128 KiB streaming pages (NG-302).
    const gp::ConstVectorView<VertexTangentFrame> lod0Tangents(
        tangentFrames.data() + lod0.firstVertex, lod0.vertexCount
    );
    const gp::ConstVectorView<VertexUV> lod0Uv0(uv0.data() + lod0.firstVertex, lod0.vertexCount);

    gp::Vector<UVScaleBias> clusterUvScaleBias{};
    clusterUvScaleBias.resize(dag.clusters.size(), UVScaleBias{});
    for (USize c = 0u; c < dag.clusters.size(); ++c)
    {
        const UInt32 matSlot = dag.clusters[c].materialSlot;
        for (UInt32 s = 0u; s < lod0.sectionCount; ++s)
        {
            const MeshSection& section = streams.sections[lod0.firstSection + s];
            if (section.materialSlot == matSlot)
            {
                clusterUvScaleBias[c] = section.uv0ScaleBias;
                break;
            }
        }
    }

    ClusterPageAttributeStreams pageAttrs{};
    pageAttrs.tangentFrames = lod0Tangents;
    pageAttrs.uv0 = lod0Uv0;
    pageAttrs.clusterUvScaleBias = gp::ConstVectorView<UVScaleBias>(clusterUvScaleBias);

    ClusterPagesData clusterPages{};
    if (!buildClusterPages(dag, lod0Positions, pageAttrs, ClusterPageCookSettings{}, clusterPages))
    {
        return false;
    }
    return writeClusterPagesChunk(clusterPages, writer);
}

}   // namespace

bool cookMesh(
    const MeshDescription& description,
    const MeshCookSettings& settings,
    AssetBlobWriter& writer,
    gp::thread::JobSystem* const jobSystem
) noexcept
{
    if (!isDescriptionValid(description))
    {
        return false;
    }

    // 1. Corners with complete attributes.
    gp::Vector<CookVertex> corners{};
    if (!expandCorners(description, corners))
    {
        return false;
    }

    // 2. Rank material slots; each rank becomes one section run with its UV ranges (shared by every LOD, so a
    //    vertex decodes identically at all detail levels).
    const USize cornerCount = corners.size();
    gp::Vector<UInt32> slots{};
    for (const CookVertex& corner: corners)
    {
        slots.pushBack(corner.section);
    }
    static_cast<void>(slots.sortAndDeduplicate());

    const UInt32 lodLimit = gp::math::clamp(settings.maxLodCount, 1u, 255u);
    if (slots.size() * lodLimit > 0xFFFFu)
    {
        return false;   // Section table index is 16-bit.
    }

    gp::Vector<SectionRun> runs{};
    for (const UInt32 slot: slots)
    {
        SectionRun run{};
        run.materialSlot = slot;
        run.isDoubleSided = description.doubleSidedSlots.contains(slot);
        run.minUV0 = Vec2(3.402823466e+38f);
        run.maxUV0 = Vec2(-3.402823466e+38f);
        run.minUV1 = run.minUV0;
        run.maxUV1 = run.maxUV0;
        runs.pushBack(run);
    }
    for (CookVertex& corner: corners)
    {
        corner.section =
            static_cast<UInt32>(std::lower_bound(slots.begin(), slots.end(), corner.section) - slots.begin());
        SectionRun& run = runs[corner.section];
        run.minUV0 = Vec2(gp::math::min(run.minUV0.x, corner.uv0.x), gp::math::min(run.minUV0.y, corner.uv0.y));
        run.maxUV0 = Vec2(gp::math::max(run.maxUV0.x, corner.uv0.x), gp::math::max(run.maxUV0.y, corner.uv0.y));
        run.minUV1 = Vec2(gp::math::min(run.minUV1.x, corner.uv1.x), gp::math::min(run.minUV1.y, corner.uv1.y));
        run.maxUV1 = Vec2(gp::math::max(run.maxUV1.x, corner.uv1.x), gp::math::max(run.maxUV1.y, corner.uv1.y));
    }

    // 3. Weld on the quantized vertex: corners whose floats differ by an ULP (flat normals of two triangles of one
    //    quad, MikkTSpace output) are indistinguishable on the GPU, so they must merge. The section is in the key.
    gp::Vector<WeldKey> keys{};
    keys.resize(cornerCount);
    gp::memory::setMemory(static_cast<void*>(keys.data()), 0, cornerCount * sizeof(WeldKey));
    for (USize i = 0u; i < cornerCount; ++i)
    {
        const CookVertex& corner = corners[i];
        const SectionRun& run = runs[corner.section];
        keys[i].position = corner.position;
        keys[i].frame = rendercore::packTangentFrame(
            corner.normal, Vec3(corner.tangent.x, corner.tangent.y, corner.tangent.z), corner.tangent.w
        );
        keys[i].uv0 = rendercore::packUV(corner.uv0, rendercore::computeUVScaleBias(run.minUV0, run.maxUV0));
        keys[i].uv1 = rendercore::packUV(corner.uv1, rendercore::computeUVScaleBias(run.minUV1, run.maxUV1));
        keys[i].color = rendercore::packColor(corner.color);
        keys[i].skin = corner.skin;
        keys[i].section = corner.section;
    }

    gp::Vector<UInt32> indices{};
    indices.resize(cornerCount);
    const USize weldedCount =
        meshopt_generateVertexRemap(indices.data(), nullptr, cornerCount, keys.data(), cornerCount, sizeof(WeldKey));
    gp::Vector<CookVertex> vertices{};
    vertices.resize(weldedCount);
    meshopt_remapVertexBuffer(vertices.data(), corners.data(), cornerCount, sizeof(CookVertex), indices.data());

    // 4. Sort triangles by section (stable, so the source order survives inside a section).
    const USize triangleCount = cornerCount / 3u;
    gp::Vector<UInt32> triangleOrder{};
    triangleOrder.resize(triangleCount);
    for (USize i = 0u; i < triangleCount; ++i)
    {
        triangleOrder[i] = static_cast<UInt32>(i);
    }
    triangleOrder.stableSort(
        [&vertices, &indices](const UInt32 a, const UInt32 b) -> bool
    {
        return vertices[indices[a * 3u]].section < vertices[indices[b * 3u]].section;
    }
    );

    gp::Vector<UInt32> lod0Indices{};
    lod0Indices.reserve(cornerCount);
    for (const UInt32 triangle: triangleOrder)
    {
        SectionRun& run = runs[vertices[indices[triangle * 3u]].section];
        if (run.indexCount == 0u)
        {
            run.firstIndex = static_cast<UInt32>(lod0Indices.size());
        }
        lod0Indices.append(indices.data() + triangle * 3u, 3u);
        run.indexCount += 3u;
    }

    // 5-7. LOD chain, each simplified from LOD 0 so errors do not accumulate.
    const Float32* const positions = &vertices[0].position.x;
    const Float32 errorScale = meshopt_simplifyScale(positions, weldedCount, sizeof(CookVertex));
    const UInt32 simplifyOptions = runs.size() > 1u ? static_cast<UInt32>(meshopt_SimplifyLockBorder) : 0u;

    CookedStreams streams{};
    gp::Vector<UInt32> lodIndices{};
    gp::Vector<UInt32> runIndexCounts{};
    gp::Vector<UInt32> simplified{};
    USize previousIndexCount = lod0Indices.size();
    Float32 previousError = 0.0f;
    for (UInt32 lodIndex = 0u; lodIndex < lodLimit; ++lodIndex)
    {
        lodIndices.clear();
        runIndexCounts.clear();
        Float32 lodError = 0.0f;
        bool isChainDone = false;
        if (lodIndex == 0u)
        {
            lodIndices.append(lod0Indices.data(), lod0Indices.size());
            for (const SectionRun& run: runs)
            {
                runIndexCounts.pushBack(run.indexCount);
            }
        }
        else
        {
            const Float32 ratio = std::pow(settings.lodIndexRatio, static_cast<Float32>(lodIndex));
            for (const SectionRun& run: runs)
            {
                const USize target = gp::math::max<USize>(
                    3u, static_cast<USize>(static_cast<Float32>(run.indexCount) * ratio) / 3u * 3u
                );
                Float32 runError = 0.0f;
                simplified.resize(run.indexCount);
                const USize count = meshopt_simplify(
                    simplified.data(),
                    lod0Indices.data() + run.firstIndex,
                    run.indexCount,
                    positions,
                    weldedCount,
                    sizeof(CookVertex),
                    target,
                    settings.lodMaxRelativeError,
                    simplifyOptions,
                    &runError
                );
                if (count == 0u)
                {
                    isChainDone = true;   // A section would vanish; keep the previous LOD as the last one.
                    break;
                }
                lodIndices.append(simplified.data(), count);
                runIndexCounts.pushBack(static_cast<UInt32>(count));
                lodError = gp::math::max(lodError, runError * errorScale);
            }
            isChainDone = isChainDone || static_cast<Float32>(lodIndices.size()) >
                                             settings.lodMinReduction * static_cast<Float32>(previousIndexCount);
            lodError = gp::math::max(lodError, previousError);   // Screen-size selection needs a monotonic error.
        }

        if (isChainDone)
        {
            break;
        }
        previousIndexCount = lodIndices.size();
        previousError = lodError;
        emitLod(vertices, runs, lodIndices, runIndexCounts, lodError, settings, streams);
    }

    // 8. Quantize, emit discrete chunks, and build/write the Cluster DAG chunk.
    return writeChunks(streams, runs, description, settings, writer, jobSystem);
}

}   // namespace gp::cooker
