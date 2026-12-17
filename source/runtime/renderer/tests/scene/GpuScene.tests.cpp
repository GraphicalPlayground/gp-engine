// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// `GpuScene`'s CPU mirror decides what the scatter upload writes. The GPU Scene buffers are never created here; only
// the `GpuResourceManager` the instances resolve through needs an RHI (null).

#include "scene/GpuScene.hpp"
#include "../support/RendererTestRHI.hpp"
#include "containers/arrays/Vector.hpp"
#include "RDGBase.hpp"   // IWYU pragma: keep
#include "resources/GpuResourceManager.hpp"
#include "scene/RenderScene.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief One-triangle mesh (required streams, one LOD, one section) and its desc.
struct TriangleMesh
{
    UInt8 positions[3u * 12u]{};
    UInt8 tangentFrames[3u * 8u]{};
    UInt8 uv0[3u * 4u]{};
    UInt32 indices32[3]{ 0u, 1u, 2u };
    UInt16 indices16[3]{ 0u, 1u, 2u };
    rendercore::MeshLod lod{};
    rendercore::MeshSection section{};
    MeshUploadDesc desc{};

    explicit TriangleMesh(const rendercore::IndexFormat indexFormat) noexcept
    {
        lod.vertexCount = 3u;
        lod.indexCount = 3u;
        lod.sectionCount = 1u;
        section.indexCount = 3u;

        desc.debugName = "Triangle";
        desc.layout.vertexCount = 3u;
        desc.layout.indexCount = 3u;
        desc.layout.lodCount = 1u;
        desc.layout.sectionCount = 1u;
        desc.layout.indexFormat = indexFormat;
        desc.layout.bounds.sphereRadius = 2.0f;
        desc.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
        desc.sections = gp::ConstVectorView<rendercore::MeshSection>(&section, 1u);
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
            gp::ConstVectorView<UInt8>(positions, sizeof(positions));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
            gp::ConstVectorView<UInt8>(tangentFrames, sizeof(tangentFrames));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
            gp::ConstVectorView<UInt8>(uv0, sizeof(uv0));
        desc.indices = (indexFormat == rendercore::IndexFormat::UInt32)
                           ? gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices32), sizeof(indices32))
                           : gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices16), sizeof(indices16));
    }

    TriangleMesh(const TriangleMesh&) = delete;   // `desc` points into this object.
    TriangleMesh& operator=(const TriangleMesh&) = delete;
};

/// @brief Small pool (same shape as the `GpuResourceManager` tests).
GeometryPoolDesc makeTestPoolDesc()
{
    GeometryPoolDesc desc{};
    const UInt32 capacities[kGeometryArenaCount]{ 64u, 64u, 64u, 0u, 0u, 0u, 256u, 256u, 8u, 0u, 128u, 128u };
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
    {
        desc.capacities[i] = capacities[i];
    }
    desc.maxAllocations = 16u;
    return desc;
}

/// @brief Instance of `mesh` translated to `x` with uniform `scale`.
RenderInstanceDesc makeInstance(
    const MeshHandle mesh,
    const Float32 x,
    const gp::ConstVectorView<MaterialHandle> materials,
    const Float32 scale = 1.0f
)
{
    RenderInstanceDesc desc{};
    desc.mesh = mesh;
    desc.materials = materials;
    desc.worldFromLocal = math::Matrix3x4F::translation(math::Vector3<Float32>(x, 0.0f, 0.0f)) *
                          math::Matrix3x4F::scale(math::Vector3<Float32>(scale, scale, scale));
    return desc;
}

/// @brief Consumes the dirty set and returns the records; their payload slices go to `outPayload`.
gp::Vector<GpuSceneUploadRecord> takeRecords(GpuScene& scene, gp::Vector<GpuSceneInstancePayloadElement>& outPayload)
{
    gp::Vector<GpuSceneUploadRecord> records(scene.getDirtyCount());
    outPayload.clear();
    outPayload.resize(scene.getDirtyPayloadSize());
    scene.writeUploadRecords(records.data(), outPayload.data());
    return records;
}

/// @brief Consumes the dirty set and returns the records (payload slices dropped).
gp::Vector<GpuSceneUploadRecord> takeRecords(GpuScene& scene)
{
    gp::Vector<GpuSceneInstancePayloadElement> payload{};
    return takeRecords(scene, payload);
}

/// @brief Moves `handle` to `x` (a world translation), as a frame's transform update.
void moveInstance(RenderScene& scene, const RenderInstanceHandle handle, const Float32 x)
{
    const math::Matrix3x4F moved = math::Matrix3x4F::translation(math::Vector3<Float32>(x, 0.0f, 0.0f));
    scene.updateInstanceTransforms(
        gp::ConstVectorView<RenderInstanceHandle>(&handle, 1u), gp::ConstVectorView<math::Matrix3x4F>(&moved, 1u)
    );
}

/// @brief Null RHI behind `ValidationRHI`; each test's manager is destroyed before the RHI shuts down.
class GpuSceneTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
    }

    ValidationRHIScope m_rhi{};
};

}   // namespace

TEST_F(GpuSceneTest, FirstSyncPacksMeshMaterialAndTransform)
{
    GpuResourceManager resources(makeTestPoolDesc());
    // Offsets the first stream allocations, so the packed offsets are not trivially 0.
    const TriangleMesh padding(rendercore::IndexFormat::UInt32);
    static_cast<void>(resources.createMesh(padding.desc));
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);
    MaterialDesc materialDesc{};
    materialDesc.baseColorFactor[1] = 0.25f;
    materialDesc.roughnessFactor = 0.5f;
    const MaterialHandle material = resources.createMaterial(materialDesc);

    RenderScene scene{};
    static_cast<void>(scene.addInstance(makeInstance(mesh, 1.0f, gp::ConstVectorView<MaterialHandle>(&material, 1u))));
    static_cast<void>(
        scene.addInstance(makeInstance(mesh, 2.0f, gp::ConstVectorView<MaterialHandle>(&material, 1u), 3.0f))
    );

    GpuScene gpuScene{};
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getInstanceCount(), 2u);
    const gp::Vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
    ASSERT_EQ(records.size(), 2u);
    EXPECT_EQ(records[1].instanceIndex, 1u);

    const GpuSceneInstance& instance = records[1].instance;
    const rendercore::MeshStreamTable& streams = resources.getMesh(mesh).geometry.streamTable;
    EXPECT_EQ(instance.instanceData.indexCount, 3u);
    EXPECT_EQ(instance.instanceData.firstIndex, streams.indexOffset);
    EXPECT_EQ(instance.instanceData.vertexOffsets[0], 3u);   // After `padding`'s three vertices.
    EXPECT_EQ(
        instance.instanceData.vertexOffsets[2],
        streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::UV0)]
    );
    EXPECT_FLOAT_EQ(instance.worldFromLocal.rows[0][3], 2.0f);
    EXPECT_FLOAT_EQ(instance.worldFromLocal.rows[0][0], 3.0f);
    EXPECT_EQ(instance.instanceData.payload.payloadFlags, 0u);   // New instance: no motion, no payload.
    EXPECT_FLOAT_EQ(gpuScene.getInstancePrevTransform(1u).rows[0][3], 2.0f);
    EXPECT_FLOAT_EQ(instance.bounds[0], 2.0f);
    EXPECT_FLOAT_EQ(instance.bounds[3], 6.0f);   // Mesh radius 2, scaled by 3.
    EXPECT_EQ(instance.instanceData.materialIndex, resources.getMaterialIndex(material));
    EXPECT_EQ(records[0].instance.instanceData.materialIndex, instance.instanceData.materialIndex);
    EXPECT_FLOAT_EQ(instance.instanceData.uv0ScaleBias[0], 1.0f);
    EXPECT_FLOAT_EQ(instance.instanceData.uv0ScaleBias[1], 1.0f);
    EXPECT_EQ(gpuScene.getDirtyCount(), 0u);

    ASSERT_TRUE(gpuScene.hasDirtyMaterials());
    ASSERT_GT(gpuScene.getMaterialCount(), instance.instanceData.materialIndex);
    gp::Vector<GpuMaterial> materials(gpuScene.getMaterialCount());
    gpuScene.writeMaterialTable(materials.data());
    EXPECT_FALSE(gpuScene.hasDirtyMaterials());
    const GpuMaterial& packed = materials[instance.instanceData.materialIndex];
    EXPECT_FLOAT_EQ(packed.baseColorFactor[1], 0.25f);
    EXPECT_FLOAT_EQ(packed.materialParams[1], 0.5f);
}

TEST_F(GpuSceneTest, OnlyChangedInstancesAreUploaded)
{
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);
    RenderScene scene{};
    RenderInstanceHandle handles[3]{};
    for (UInt32 i = 0u; i < 3u; ++i)
    {
        handles[i] = scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {}));
    }
    GpuScene gpuScene{};
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    scene.clearDirty();

    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getLastSyncEvaluatedCount(), 0u);
    EXPECT_EQ(gpuScene.getDirtyCount(), 0u);

    const math::Matrix3x4F moved = math::Matrix3x4F::translation(math::Vector3<Float32>(20.0f, 0.0f, 0.0f));
    scene.updateInstanceTransforms(
        gp::ConstVectorView<RenderInstanceHandle>(&handles[1], 1u), gp::ConstVectorView<math::Matrix3x4F>(&moved, 1u)
    );
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getLastSyncEvaluatedCount(), 1u);
    gp::Vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(records[0].instanceIndex, 1u);
    EXPECT_FLOAT_EQ(records[0].instance.worldFromLocal.rows[0][3], 20.0f);
    EXPECT_EQ(records[0].payloadSize, rendercore::kInstancePayloadPrevTransformSize);
    EXPECT_FLOAT_EQ(gpuScene.getInstancePrevTransform(1u).rows[0][3], 1.0f);
    scene.clearDirty();

    // A frame built but never executed keeps its updates for the next one.
    scene.updateInstanceTransforms(
        gp::ConstVectorView<RenderInstanceHandle>(&handles[0], 1u), gp::ConstVectorView<math::Matrix3x4F>(&moved, 1u)
    );
    gpuScene.sync(scene, resources);
    scene.clearDirty();
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getLastSyncEvaluatedCount(), 0u);
    records = takeRecords(gpuScene);
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(records[0].instanceIndex, 0u);

    // Removing an instance shrinks the mirror; the last instance moves into the freed slot.
    scene.removeInstance(handles[0]);
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getInstanceCount(), 2u);
    EXPECT_EQ(gpuScene.getLastSyncEvaluatedCount(), 1u);
    records = takeRecords(gpuScene);
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(records[0].instanceIndex, 0u);
    EXPECT_FLOAT_EQ(records[0].instance.worldFromLocal.rows[0][3], 2.0f);
}

TEST_F(GpuSceneTest, UnsupportedMeshesAndMaterialsFallBack)
{
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle16(rendercore::IndexFormat::UInt16);
    const MeshHandle mesh16 = resources.createMesh(triangle16.desc);
    RenderScene scene{};
    static_cast<void>(scene.addInstance(makeInstance(mesh16, 0.0f, {})));   // 16-bit indices, no material.
    static_cast<void>(scene.addInstance(makeInstance(MeshHandle::invalid(), 1.0f, {})));   // Stale mesh.

    GpuScene gpuScene{};
    gpuScene.sync(scene, resources);
    const gp::Vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
    ASSERT_EQ(records.size(), 2u);
    ASSERT_GE(gpuScene.getMaterialCount(), 1u);
    const MaterialDesc& defaultMaterial = resources.getMaterial(resources.getDefaultMaterial());
    EXPECT_FLOAT_EQ(gpuScene.getMaterial(0u).materialParams[1], defaultMaterial.roughnessFactor);
    for (const GpuSceneUploadRecord& record: records)
    {
        EXPECT_EQ(record.instance.instanceData.indexCount, 0u);   // Drawn as nothing.
        EXPECT_EQ(record.instance.instanceData.materialIndex, 0u);
    }
}

TEST_F(GpuSceneTest, MaterialTableSyncsOnlyWhenMaterialsOrTexturesChange)
{
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);
    MaterialDesc matDesc{};
    matDesc.transmissionFactor = 0.4f;
    matDesc.ior = 1.33f;
    const MaterialHandle material = resources.createMaterial(matDesc);

    RenderScene scene{};
    static_cast<void>(scene.addInstance(makeInstance(mesh, 0.0f, gp::ConstVectorView<MaterialHandle>(&material, 1u))));

    GpuScene gpuScene{};
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    ASSERT_TRUE(gpuScene.hasDirtyMaterials());
    gp::Vector<GpuMaterial> table(gpuScene.getMaterialCount());
    gpuScene.writeMaterialTable(table.data());
    EXPECT_FALSE(gpuScene.hasDirtyMaterials());

    // Steady-state frame: neither instances nor materials are dirty.
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getDirtyCount(), 0u);
    EXPECT_FALSE(gpuScene.hasDirtyMaterials());

    // Updating a material dirties only the material table, NOT the referencing instance.
    matDesc.clearcoatFactor = 0.75f;
    ASSERT_TRUE(resources.updateMaterial(material, matDesc));
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getDirtyCount(), 0u);
    EXPECT_TRUE(gpuScene.hasDirtyMaterials());

    table.resize(gpuScene.getMaterialCount());
    gpuScene.writeMaterialTable(table.data());
    const UInt32 matIdx = resources.getMaterialIndex(material);
    EXPECT_FLOAT_EQ(table[matIdx].transmissionClearcoat[0], 0.4f);
    EXPECT_FLOAT_EQ(table[matIdx].transmissionClearcoat[1], 1.33f);
    EXPECT_FLOAT_EQ(table[matIdx].transmissionClearcoat[2], 0.75f);
}

TEST_F(GpuSceneTest, AutoGrowsBeyondInitialCapacityAndSyncsDirtyRangesOnly)
{
    {
        GpuResourceManager resources(makeTestPoolDesc());
        const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
        const MeshHandle mesh = resources.createMesh(triangle.desc);

        GpuScene gpuScene{};
        ASSERT_TRUE(gpuScene.initialize());
        EXPECT_EQ(gpuScene.getCapacity(), GpuScene::kInitialCapacity);
        EXPECT_TRUE(gpuScene.consumeIsNew());

        RenderScene scene{};
        constexpr UInt32 kInstanceCount = GpuScene::kInitialCapacity + 128u;
        gp::Vector<RenderInstanceHandle> handles{};
        handles.reserve(kInstanceCount);
        for (UInt32 i = 0u; i < kInstanceCount; ++i)
        {
            handles.pushBack(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
        }

        gpuScene.sync(scene, resources);
        EXPECT_EQ(gpuScene.getCapacity(), GpuScene::kInitialCapacity * 2u);
        EXPECT_EQ(gpuScene.getInstanceCount(), kInstanceCount);
        EXPECT_EQ(gpuScene.getDirtyCount(), kInstanceCount);
        EXPECT_TRUE(gpuScene.consumeIsNew());
        ASSERT_NE(gpuScene.getBuffer(GpuSceneBuffer::InstanceData), nullptr);
        EXPECT_EQ(
            gpuScene.getBuffer(GpuSceneBuffer::InstanceData)->getSize(),
            (GpuScene::kInitialCapacity * 2u) * sizeof(GpuSceneInstanceData)
        );

        static_cast<void>(takeRecords(gpuScene));
        scene.clearDirty();

        // Steady-state frame evaluates zero instances.
        gpuScene.sync(scene, resources);
        EXPECT_EQ(gpuScene.getLastSyncEvaluatedCount(), 0u);
        EXPECT_EQ(gpuScene.getDirtyCount(), 0u);

        // Moving 2 instances out of 4224 evaluates and uploads ONLY those 2 via `RenderScene::collectDirtyRanges`.
        const RenderInstanceHandle movedHandles[2]{ handles[5u], handles[kInstanceCount - 10u] };
        const math::Matrix3x4F movedMatrices[2]{
            math::Matrix3x4F::translation(math::Vector3<Float32>(100.0f, 0.0f, 0.0f)),
            math::Matrix3x4F::translation(math::Vector3<Float32>(200.0f, 0.0f, 0.0f))
        };
        scene.updateInstanceTransforms(
            gp::ConstVectorView<RenderInstanceHandle>(movedHandles, 2u),
            gp::ConstVectorView<math::Matrix3x4F>(movedMatrices, 2u)
        );

        gpuScene.sync(scene, resources);
        EXPECT_EQ(gpuScene.getLastSyncEvaluatedCount(), 2u);
        const gp::Vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
        ASSERT_EQ(records.size(), 2u);
        EXPECT_EQ(records[0].instanceIndex, 5u);
        EXPECT_FLOAT_EQ(records[0].instance.worldFromLocal.rows[0][3], 100.0f);
        EXPECT_EQ(records[1].instanceIndex, kInstanceCount - 10u);
        EXPECT_FLOAT_EQ(records[1].instance.worldFromLocal.rows[0][3], 200.0f);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GpuSceneTest, ExpandsMultiSectionMeshesAndUpdatesDirtyTransformsInPlace)
{
    GpuResourceManager resources(makeTestPoolDesc());

    UInt8 positions[9u * 12u]{};
    UInt8 tangentFrames[9u * 8u]{};
    UInt8 uv0[9u * 4u]{};
    UInt32 indices[9u]{ 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u };
    rendercore::MeshLod lod{};
    lod.vertexCount = 9u;
    lod.indexCount = 9u;
    lod.firstSection = 0u;
    lod.sectionCount = 3u;

    rendercore::MeshSection sections[3]{};
    for (UInt32 s = 0u; s < 3u; ++s)
    {
        sections[s].firstIndex = s * 3u;
        sections[s].indexCount = 3u;
        sections[s].materialSlot = s;
        sections[s].uv0ScaleBias.scaleU = static_cast<Float32>(s + 1u);
        sections[s].uv0ScaleBias.scaleV = static_cast<Float32>(s + 1u);
    }

    MeshUploadDesc meshDesc{};
    meshDesc.debugName = "MultiSection";
    meshDesc.layout.vertexCount = 9u;
    meshDesc.layout.indexCount = 9u;
    meshDesc.layout.lodCount = 1u;
    meshDesc.layout.sectionCount = 3u;
    meshDesc.layout.indexFormat = rendercore::IndexFormat::UInt32;
    meshDesc.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
    meshDesc.sections = gp::ConstVectorView<rendercore::MeshSection>(sections, 3u);
    meshDesc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
        gp::ConstVectorView<UInt8>(positions, sizeof(positions));
    meshDesc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
        gp::ConstVectorView<UInt8>(tangentFrames, sizeof(tangentFrames));
    meshDesc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
        gp::ConstVectorView<UInt8>(uv0, sizeof(uv0));
    meshDesc.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));

    const MeshHandle mesh = resources.createMesh(meshDesc);
    ASSERT_TRUE(mesh.isValid());

    MaterialHandle materials[3]{};
    for (UInt32 s = 0u; s < 3u; ++s)
    {
        MaterialDesc mat{};
        mat.roughnessFactor = 0.2f * static_cast<Float32>(s + 1u);
        materials[s] = resources.createMaterial(mat);
    }

    RenderScene scene{};
    const RenderInstanceHandle inst =
        scene.addInstance(makeInstance(mesh, 4.0f, gp::ConstVectorView<MaterialHandle>(materials, 3u)));

    GpuScene gpuScene{};
    gpuScene.sync(scene, resources);
    ASSERT_EQ(gpuScene.getInstanceCount(), 3u);
    gp::Vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
    ASSERT_EQ(records.size(), 3u);
    for (UInt32 s = 0u; s < 3u; ++s)
    {
        EXPECT_EQ(records[s].instanceIndex, s);
        EXPECT_EQ(records[s].instance.instanceData.firstIndex, s * 3u);
        EXPECT_EQ(records[s].instance.instanceData.indexCount, 3u);
        EXPECT_EQ(records[s].instance.instanceData.materialIndex, resources.getMaterialIndex(materials[s]));
        EXPECT_FLOAT_EQ(records[s].instance.instanceData.uv0ScaleBias[0], static_cast<Float32>(s + 1u));
        EXPECT_FLOAT_EQ(records[s].instance.worldFromLocal.rows[0][3], 4.0f);
    }

    scene.clearDirty();
    const math::Matrix3x4F moved = math::Matrix3x4F::translation(math::Vector3<Float32>(12.0f, 0.0f, 0.0f));
    scene.updateInstanceTransforms(
        gp::ConstVectorView<RenderInstanceHandle>(&inst, 1u), gp::ConstVectorView<math::Matrix3x4F>(&moved, 1u)
    );
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getLastSyncEvaluatedCount(), 1u);
    records = takeRecords(gpuScene);
    ASSERT_EQ(records.size(), 3u);
    for (UInt32 s = 0u; s < 3u; ++s)
    {
        EXPECT_FLOAT_EQ(records[s].instance.worldFromLocal.rows[0][3], 12.0f);
        EXPECT_FLOAT_EQ(gpuScene.getInstancePrevTransform(s).rows[0][3], 4.0f);
        EXPECT_EQ(records[s].payloadSize, rendercore::kInstancePayloadPrevTransformSize);
    }
}

namespace
{

/// @brief Builds a synthetic 3-LOD mesh with distinct meshlet/index counts and monotonic geometric errors.
struct MultiLodMeshFixture
{
    UInt8 positions[21u * 12u]{};
    UInt8 tangentFrames[21u * 8u]{};
    UInt8 uv0[21u * 4u]{};
    UInt32 indices[63u]{};
    rendercore::MeshLod lods[3]{};
    rendercore::MeshSection sections[3]{};
    rendercore::Meshlet meshlets[7]{};
    rendercore::MeshletBounds meshletBounds[7]{};
    UInt32 meshletVertices[21u]{};
    UInt8 meshletTriangles[64u]{};
    MeshUploadDesc desc{};

    MultiLodMeshFixture() noexcept
    {
        for (UInt32 i = 0u; i < 63u; ++i)
        {
            indices[i] = i % 3u;
        }
        // LOD 0: 12 tris (36 indices), 4 meshlets, error 0.0
        lods[0].firstVertex = 0u;
        lods[0].vertexCount = 12u;
        lods[0].firstIndex = 0u;
        lods[0].indexCount = 36u;
        lods[0].firstMeshlet = 0u;
        lods[0].meshletCount = 4u;
        lods[0].firstSection = 0u;
        lods[0].sectionCount = 1u;
        lods[0].geometricError = 0.0f;

        // LOD 1: 6 tris (18 indices), 2 meshlets, error 0.02
        lods[1].firstVertex = 12u;
        lods[1].vertexCount = 6u;
        lods[1].firstIndex = 36u;
        lods[1].indexCount = 18u;
        lods[1].firstMeshlet = 4u;
        lods[1].meshletCount = 2u;
        lods[1].firstSection = 1u;
        lods[1].sectionCount = 1u;
        lods[1].geometricError = 0.02f;

        // LOD 2: 3 tris (9 indices), 1 meshlet, error 0.10
        lods[2].firstVertex = 18u;
        lods[2].vertexCount = 3u;
        lods[2].firstIndex = 54u;
        lods[2].indexCount = 9u;
        lods[2].firstMeshlet = 6u;
        lods[2].meshletCount = 1u;
        lods[2].firstSection = 2u;
        lods[2].sectionCount = 1u;
        lods[2].geometricError = 0.10f;

        for (UInt32 l = 0u; l < 3u; ++l)
        {
            sections[l].firstIndex = lods[l].firstIndex;
            sections[l].indexCount = lods[l].indexCount;
            sections[l].firstMeshlet = lods[l].firstMeshlet;
            sections[l].meshletCount = lods[l].meshletCount;
            sections[l].materialSlot = 0u;
        }
        for (UInt32 m = 0u; m < 7u; ++m)
        {
            meshlets[m].vertexOffset = 0u;
            meshlets[m].triangleOffset = 0u;
            meshlets[m].vertexCount = 3u;
            meshlets[m].triangleCount = 1u;
        }

        desc.debugName = "MultiLodMesh";
        desc.layout.bounds.center = math::Vector3<Float32>(0.0f, 0.0f, 0.0f);
        desc.layout.bounds.sphereRadius = 1.0f;
        desc.layout.bounds.extent = math::Vector3<Float32>(1.0f, 1.0f, 1.0f);
        desc.layout.vertexCount = 21u;
        desc.layout.indexCount = 63u;
        desc.layout.lodCount = 3u;
        desc.layout.sectionCount = 3u;
        desc.layout.meshletCount = 7u;
        desc.layout.meshletVertexCount = 21u;
        desc.layout.meshletTriangleByteCount = 64u;
        desc.layout.indexFormat = rendercore::IndexFormat::UInt32;
        desc.lods = gp::ConstVectorView<rendercore::MeshLod>(lods, 3u);
        desc.sections = gp::ConstVectorView<rendercore::MeshSection>(sections, 3u);
        desc.meshlets = gp::ConstVectorView<rendercore::Meshlet>(meshlets, 7u);
        desc.meshletBounds = gp::ConstVectorView<rendercore::MeshletBounds>(meshletBounds, 7u);
        desc.meshletVertices = gp::ConstVectorView<UInt32>(meshletVertices, 21u);
        desc.meshletTriangles = gp::ConstVectorView<UInt8>(meshletTriangles, 64u);
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
            gp::ConstVectorView<UInt8>(positions, sizeof(positions));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
            gp::ConstVectorView<UInt8>(tangentFrames, sizeof(tangentFrames));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
            gp::ConstVectorView<UInt8>(uv0, sizeof(uv0));
        desc.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));
    }
};

}   // namespace

TEST_F(GpuSceneTest, VirtualizedGeometryLodSelectionTransitionsByDistanceAndReportsStats)
{
    GpuResourceManager resources(makeTestPoolDesc());
    const MultiLodMeshFixture multiLod{};
    const MeshHandle mesh = resources.createMesh(multiLod.desc);
    ASSERT_TRUE(mesh.isValid());

    RenderScene scene{};
    static_cast<void>(scene.addInstance(makeInstance(mesh, 0.0f, {})));

    GpuScene gpuScene{};
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));

    constexpr Float32 kTanHalfFov = 0.5f;   // projScale = 1000 / (2 * 0.5) = 1000
    constexpr UInt32 kViewportHeight = 1000u;
    constexpr Float32 kThresholdPx = 2.0f;

    // Near camera (dist=2 -> effDist=1): LOD 1 projects to 20px (> 2px) -> LOD 0.
    const Float32 nearCam[3]{ 0.0f, 0.0f, 2.0f };
    gpuScene.updateLodSelection(scene, resources, nearCam, kTanHalfFov, kViewportHeight, kThresholdPx, true);
    EXPECT_EQ(gpuScene.getInstance(0u).instanceData.meshletRange[1], 4u);
    EXPECT_EQ((gpuScene.getInstance(0u).instanceData.flags >> 8u) & 0xFu, 0u);
    EXPECT_EQ(gpuScene.getLodStats().instancesPerLod[0], 1u);
    EXPECT_EQ(gpuScene.getLodStats().activeMeshletCount, 4u);
    EXPECT_EQ(gpuScene.getLodStats().lod0MeshletCount, 4u);

    // Mid camera (dist=15 -> effDist=14): LOD 1 projects to 1.43px (<= 2px), LOD 2 to 7.14px (> 2px) -> LOD 1.
    const Float32 midCam[3]{ 0.0f, 0.0f, 15.0f };
    gpuScene.updateLodSelection(scene, resources, midCam, kTanHalfFov, kViewportHeight, kThresholdPx, true);
    EXPECT_EQ(gpuScene.getDirtyCount(), 1u);
    EXPECT_EQ(gpuScene.getInstance(0u).instanceData.meshletRange[1], 2u);
    EXPECT_EQ(gpuScene.getInstance(0u).instanceData.indexCount, 18u);
    EXPECT_EQ((gpuScene.getInstance(0u).instanceData.flags >> 8u) & 0xFu, 1u);
    EXPECT_EQ(gpuScene.getLodStats().instancesPerLod[1], 1u);
    EXPECT_EQ(gpuScene.getLodStats().activeMeshletCount, 2u);
    EXPECT_EQ(gpuScene.getLodStats().activeTriangleCount, 6u);
    EXPECT_EQ(gpuScene.getLodStats().lod0TriangleCount, 12u);

    // Far camera (dist=80 -> effDist=79): LOD 2 projects to 1.27px (<= 2px) -> LOD 2.
    const Float32 farCam[3]{ 0.0f, 0.0f, 80.0f };
    gpuScene.updateLodSelection(scene, resources, farCam, kTanHalfFov, kViewportHeight, kThresholdPx, true);
    EXPECT_EQ(gpuScene.getInstance(0u).instanceData.meshletRange[1], 1u);
    EXPECT_EQ(gpuScene.getInstance(0u).instanceData.indexCount, 9u);
    EXPECT_EQ((gpuScene.getInstance(0u).instanceData.flags >> 8u) & 0xFu, 2u);
    EXPECT_EQ(gpuScene.getLodStats().instancesPerLod[2], 1u);
    EXPECT_EQ(gpuScene.getLodStats().activeMeshletCount, 1u);
}

TEST_F(GpuSceneTest, VirtualizedGeometryForcedLodAndDirtySyncPreserveActiveLod)
{
    GpuResourceManager resources(makeTestPoolDesc());
    const MultiLodMeshFixture multiLod{};
    const MeshHandle mesh = resources.createMesh(multiLod.desc);
    ASSERT_TRUE(mesh.isValid());

    RenderScene scene{};
    const RenderInstanceHandle inst = scene.addInstance(makeInstance(mesh, 0.0f, {}));

    GpuScene gpuScene{};
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    scene.clearDirty();

    const Float32 nearCam[3]{ 0.0f, 0.0f, 2.0f };

    // Force LOD 5 clamps to max available LOD (LOD 2) even when camera is right next to the mesh.
    gpuScene.updateLodSelection(scene, resources, nearCam, 0.5f, 1000u, 2.0f, true, 5);
    EXPECT_EQ(gpuScene.getInstance(0u).instanceData.meshletRange[1], 1u);
    EXPECT_EQ((gpuScene.getInstance(0u).instanceData.flags >> 8u) & 0xFu, 2u);
    static_cast<void>(takeRecords(gpuScene));

    // Regression: moving the instance and calling `sync()` must preserve active LOD 2 instead of resetting to LOD 0.
    const math::Matrix3x4F moved = math::Matrix3x4F::translation(math::Vector3<Float32>(3.0f, 0.0f, 0.0f));
    scene.updateInstanceTransforms(
        gp::ConstVectorView<RenderInstanceHandle>(&inst, 1u), gp::ConstVectorView<math::Matrix3x4F>(&moved, 1u)
    );
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getInstance(0u).instanceData.meshletRange[1], 1u);
    EXPECT_EQ((gpuScene.getInstance(0u).instanceData.flags >> 8u) & 0xFu, 2u);
}

TEST_F(GpuSceneTest, SyncBuildsClusterDagInstanceRecordsForDagMeshes)
{
    GeometryPoolDesc poolDesc = makeTestPoolDesc();
    poolDesc.capacities[static_cast<UInt32>(GeometryArena::ClusterNode)] = 16u;
    poolDesc.capacities[static_cast<UInt32>(GeometryArena::ClusterGroup)] = 16u;
    GpuResourceManager resources(poolDesc);

    TriangleMesh dagMesh(rendercore::IndexFormat::UInt32);
    rendercore::ClusterHierarchyNode dagNode{};
    dagNode.boundsRadius = 1.0f;
    dagNode.childOffset = 0u;
    dagNode.childCount = 1u;
    dagNode.flags = rendercore::ClusterHierarchyNodeFlags::Leaf;
    rendercore::ClusterGroup dagGroup{};
    dagGroup.boundsRadius = 1.0f;
    dagGroup.parentBoundsRadius = 1.0f;
    dagGroup.firstCluster = 0u;
    dagGroup.clusterCount = 1u;
    rendercore::Meshlet dagCluster{};
    dagCluster.vertexCount = 3u;
    dagCluster.triangleCount = 1u;
    rendercore::MeshletBounds dagBounds{};
    dagBounds.radius = 1.0f;
    const UInt32 dagSourceGroup = kClusterDagLeafSourceGroup;
    const UInt32 dagVertices[3]{ 0u, 1u, 2u };
    const UInt8 dagTriangles[4]{ 0u, 1u, 2u, 0u };

    dagMesh.desc.dagHeader.nodeCount = 1u;
    dagMesh.desc.dagHeader.groupCount = 1u;
    dagMesh.desc.dagHeader.clusterCount = 1u;
    dagMesh.desc.dagHeader.rootNodeIndex = 0u;
    dagMesh.desc.dagHeader.rootGroupIndex = 0u;
    dagMesh.desc.dagNodes = gp::ConstVectorView<rendercore::ClusterHierarchyNode>(&dagNode, 1u);
    dagMesh.desc.dagGroups = gp::ConstVectorView<rendercore::ClusterGroup>(&dagGroup, 1u);
    dagMesh.desc.dagClusters = gp::ConstVectorView<rendercore::Meshlet>(&dagCluster, 1u);
    dagMesh.desc.dagClusterBounds = gp::ConstVectorView<rendercore::MeshletBounds>(&dagBounds, 1u);
    dagMesh.desc.dagClusterSourceGroups = gp::ConstVectorView<UInt32>(&dagSourceGroup, 1u);
    dagMesh.desc.dagClusterVertices = gp::ConstVectorView<UInt32>(dagVertices, 3u);
    dagMesh.desc.dagClusterTriangles = gp::ConstVectorView<UInt8>(dagTriangles, 4u);

    const MeshHandle dagHandle = resources.createMesh(dagMesh.desc);
    ASSERT_TRUE(dagHandle.isValid());
    const TriangleMesh plainMesh(rendercore::IndexFormat::UInt32);
    const MeshHandle plainHandle = resources.createMesh(plainMesh.desc);
    ASSERT_TRUE(plainHandle.isValid());

    const MaterialHandle mat = resources.createMaterial(MaterialDesc{});

    // Scene with only DAG-capable instances reports `hasAllClusterDags() == true`.
    RenderScene dagOnlyScene{};
    static_cast<void>(
        dagOnlyScene.addInstance(makeInstance(dagHandle, 1.0f, gp::ConstVectorView<MaterialHandle>(&mat, 1u)))
    );

    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    EXPECT_TRUE(gpuScene.consumeIsDagInstanceBufferNew());
    EXPECT_NE(gpuScene.getDagInstanceBuffer(), nullptr);

    gpuScene.sync(dagOnlyScene, resources);
    EXPECT_TRUE(gpuScene.hasAllClusterDags());
    ASSERT_EQ(gpuScene.getDagInstanceCount(), 1u);
    EXPECT_TRUE(gpuScene.hasDirtyDagInstances());

    rendercore::ClusterDagInstanceRecord uploaded{};
    gpuScene.writeDagInstances(&uploaded);
    EXPECT_FALSE(gpuScene.hasDirtyDagInstances());
    EXPECT_EQ(uploaded.instanceIndex, 0u);
    EXPECT_EQ(uploaded.rootNodeIndex, resources.getMesh(dagHandle).dagRootNodeIndex);
    EXPECT_EQ(uploaded.materialIndex, resources.getMaterialIndex(mat));

    // Mixing in a non-DAG mesh flips `hasAllClusterDags()` to false while still tracking DAG instances.
    static_cast<void>(
        dagOnlyScene.addInstance(makeInstance(plainHandle, 3.0f, gp::ConstVectorView<MaterialHandle>(&mat, 1u)))
    );
    gpuScene.sync(dagOnlyScene, resources);
    EXPECT_FALSE(gpuScene.hasAllClusterDags());
    EXPECT_EQ(gpuScene.getDagInstanceCount(), 1u);

    gpuScene.release();
}

TEST_F(GpuSceneTest, GrowFrom1kTo1MCopiesOldSlotsOnTheGpuAndUploadsOnlyNewOnes)
{
    {
        GpuResourceManager resources(makeTestPoolDesc());
        const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
        const MeshHandle mesh = resources.createMesh(triangle.desc);

        GpuScene gpuScene{};
        ASSERT_TRUE(gpuScene.initialize());
        RenderScene scene{};
        constexpr UInt32 kOldCount = 1000u;
        constexpr UInt32 kNewCount = 1000000u;
        for (UInt32 i = 0u; i < kOldCount; ++i)
        {
            static_cast<void>(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
        }
        gpuScene.sync(scene, resources);
        ASSERT_EQ(gpuScene.getDirtyCount(), kOldCount);
        EXPECT_EQ(gpuScene.getPendingGrowCopySlotCount(), 0u);   // Fits `kInitialCapacity`: nothing to move.
        static_cast<void>(takeRecords(gpuScene));
        scene.clearDirty();

        for (UInt32 i = kOldCount; i < kNewCount; ++i)
        {
            static_cast<void>(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
        }
        gpuScene.sync(scene, resources);

        EXPECT_GE(gpuScene.getCapacity(), kNewCount);
        EXPECT_EQ(gpuScene.getInstanceCount(), kNewCount);
        // The old slots move by GPU copy; the scatter upload carries only the new ones.
        EXPECT_EQ(gpuScene.getPendingGrowCopySlotCount(), kOldCount);
        const UInt64 uploadedBytes = static_cast<UInt64>(gpuScene.getDirtyCount()) * sizeof(GpuSceneUploadRecord);
        EXPECT_EQ(uploadedBytes, static_cast<UInt64>(kNewCount - kOldCount) * sizeof(GpuSceneUploadRecord));
        for (UInt32 i = 0u; i < static_cast<UInt32>(GpuSceneBuffer::Count); ++i)
        {
            const GpuSceneBuffer buffer = static_cast<GpuSceneBuffer>(i);
            ASSERT_NE(gpuScene.getGrowCopySource(buffer), nullptr);
            EXPECT_EQ(
                gpuScene.getGrowCopySource(buffer)->getSize(),
                static_cast<UInt64>(GpuScene::kInitialCapacity) * GpuScene::getStride(buffer)
            );
        }
        gpuScene.release();
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GpuSceneTest, GrowCopyRecordsStartAfterTheCopiedSlots)
{
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);

    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    RenderScene scene{};
    constexpr UInt32 kOldCount = 1000u;
    constexpr UInt32 kNewCount = GpuScene::kInitialCapacity + 904u;
    for (UInt32 i = 0u; i < kOldCount; ++i)
    {
        static_cast<void>(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
    }
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    scene.clearDirty();

    for (UInt32 i = kOldCount; i < kNewCount; ++i)
    {
        static_cast<void>(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
    }
    gpuScene.sync(scene, resources);

    const gp::Vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
    ASSERT_EQ(records.size(), kNewCount - kOldCount);
    for (const GpuSceneUploadRecord& record: records)
    {
        EXPECT_GE(record.instanceIndex, kOldCount);
    }
    gpuScene.release();
}

TEST_F(GpuSceneTest, PendingGrowCopyKeepsItsFirstSourcesAcrossAnotherGrowth)
{
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);

    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    RenderScene scene{};
    for (UInt32 i = 0u; i < 1000u; ++i)
    {
        static_cast<void>(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
    }
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    scene.clearDirty();

    // Two growths before any frame executed: the copy still reads the buffers the first 1000 slots live in.
    for (UInt32 i = 1000u; i < GpuScene::kInitialCapacity * 3u; ++i)
    {
        static_cast<void>(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
        if (i == GpuScene::kInitialCapacity + 10u)
        {
            gpuScene.sync(scene, resources);
        }
    }
    gpuScene.sync(scene, resources);

    EXPECT_EQ(gpuScene.getCapacity(), GpuScene::kInitialCapacity * 4u);
    EXPECT_EQ(gpuScene.getPendingGrowCopySlotCount(), 1000u);
    ASSERT_NE(gpuScene.getGrowCopySource(GpuSceneBuffer::InstanceData), nullptr);
    EXPECT_EQ(
        gpuScene.getGrowCopySource(GpuSceneBuffer::InstanceData)->getSize(),
        static_cast<UInt64>(GpuScene::kInitialCapacity) * sizeof(GpuSceneInstanceData)
    );
    gpuScene.release();
}

TEST_F(GpuSceneTest, CompleteGrowCopyFreesTheSourcesAtTheNextSync)
{
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);

    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    RenderScene scene{};
    static_cast<void>(scene.addInstance(makeInstance(mesh, 0.0f, {})));
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    scene.clearDirty();
    for (UInt32 i = 1u; i <= GpuScene::kInitialCapacity; ++i)
    {
        static_cast<void>(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
    }
    gpuScene.sync(scene, resources);
    ASSERT_EQ(gpuScene.getPendingGrowCopySlotCount(), 1u);

    gpuScene.completeGrowCopy();
    EXPECT_EQ(gpuScene.getPendingGrowCopySlotCount(), 0u);
    // The executed copy may still be in flight this frame: the sources live until the next sync.
    EXPECT_NE(gpuScene.getGrowCopySource(GpuSceneBuffer::Bounds), nullptr);

    gpuScene.sync(scene, resources);
    for (UInt32 i = 0u; i < static_cast<UInt32>(GpuSceneBuffer::Count); ++i)
    {
        EXPECT_EQ(gpuScene.getGrowCopySource(static_cast<GpuSceneBuffer>(i)), nullptr);
    }
    gpuScene.release();
}

TEST_F(GpuSceneTest, ReleaseDropsAPendingGrowCopy)
{
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);

    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    RenderScene scene{};
    static_cast<void>(scene.addInstance(makeInstance(mesh, 0.0f, {})));
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    for (UInt32 i = 1u; i <= GpuScene::kInitialCapacity; ++i)
    {
        static_cast<void>(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
    }
    gpuScene.sync(scene, resources);
    ASSERT_EQ(gpuScene.getPendingGrowCopySlotCount(), 1u);

    gpuScene.release();
    EXPECT_EQ(gpuScene.getPendingGrowCopySlotCount(), 0u);
    EXPECT_EQ(gpuScene.getGrowCopySource(GpuSceneBuffer::WorldFromLocal), nullptr);
}

TEST_F(GpuSceneTest, StaticInstancesCarryNoPayloadAndOnlyMovingOnesPayForPrevTransform)
{
    constexpr UInt32 kInstanceCount = 100u;
    constexpr UInt32 kMovingCount = 10u;
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);
    RenderScene scene{};
    gp::Vector<RenderInstanceHandle> handles{};
    for (UInt32 i = 0u; i < kInstanceCount; ++i)
    {
        handles.pushBack(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
    }

    GpuScene gpuScene{};
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getAllocatedPayloadSize(), 0u);   // A fully static scene holds no previous transform.
    EXPECT_EQ(gpuScene.getDirtyPayloadSize(), 0u);
    for (const GpuSceneUploadRecord& record: takeRecords(gpuScene))
    {
        EXPECT_EQ(record.payloadSize, 0u);
        EXPECT_EQ(record.instance.instanceData.payload.payloadOffset, rendercore::kInvalidInstancePayloadOffset);
    }
    scene.clearDirty();

    scene.beginFrame();
    for (UInt32 i = 0u; i < kMovingCount; ++i)
    {
        moveInstance(scene, handles[i], 1000.0f + static_cast<Float32>(i));
    }
    gpuScene.sync(scene, resources);
    constexpr UInt32 kMovingPayload = kMovingCount * rendercore::kInstancePayloadPrevTransformSize;
    EXPECT_EQ(gpuScene.getAllocatedPayloadSize(), kMovingPayload);
    EXPECT_EQ(gpuScene.getDirtyPayloadSize(), kMovingPayload);
    // 10 moving draws × 48 B instead of a fixed 100 × 48 B previous-transform table.
    EXPECT_LT(
        gpuScene.getAllocatedPayloadSize() * sizeof(GpuSceneInstancePayloadElement),
        kInstanceCount * sizeof(rendercore::PackedTransform3x4)
    );

    gp::Vector<GpuSceneInstancePayloadElement> payload{};
    const gp::Vector<GpuSceneUploadRecord> records = takeRecords(gpuScene, payload);
    ASSERT_EQ(records.size(), kMovingCount);
    for (const GpuSceneUploadRecord& record: records)
    {
        const rendercore::InstancePayloadHeader& header = record.instance.instanceData.payload;
        EXPECT_EQ(header.payloadFlags, static_cast<UInt32>(rendercore::InstancePayloadFlags::HasPrevTransform));
        EXPECT_EQ(header.lastUpdateFrame, gpuScene.getFrameIndex());
        ASSERT_EQ(record.payloadSize, rendercore::kInstancePayloadPrevTransformSize);
        // The uploaded slice is last frame's transform: row 0, column 3 is the old x translation.
        EXPECT_FLOAT_EQ(payload[record.payloadUploadOffset].values[3], static_cast<Float32>(record.instanceIndex));
    }
    scene.clearDirty();

    // At rest again: every slice is freed and the draws re-upload without one.
    scene.beginFrame();
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getAllocatedPayloadSize(), 0u);
    EXPECT_EQ(gpuScene.getDirtyCount(), kMovingCount);
    EXPECT_EQ(gpuScene.getDirtyPayloadSize(), 0u);
}

TEST_F(GpuSceneTest, MovingAndStationaryVelocityParityHasNoStalePrevTransform)
{
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);
    RenderScene scene{};
    const RenderInstanceHandle moving = scene.addInstance(makeInstance(mesh, 0.0f, {}));
    static_cast<void>(scene.addInstance(makeInstance(mesh, 50.0f, {})));

    GpuScene gpuScene{};
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    scene.clearDirty();

    for (UInt32 frame = 1u; frame <= 3u; ++frame)
    {
        scene.beginFrame();
        moveInstance(scene, moving, static_cast<Float32>(frame));
        gpuScene.sync(scene, resources);
        static_cast<void>(takeRecords(gpuScene));
        scene.clearDirty();

        // The moving draw sees last frame's position; the stationary one no object motion at all.
        EXPECT_FLOAT_EQ(gpuScene.getInstancePrevTransform(0u).rows[0][3], static_cast<Float32>(frame - 1u));
        EXPECT_FLOAT_EQ(gpuScene.getInstance(0u).worldFromLocal.rows[0][3], static_cast<Float32>(frame));
        EXPECT_FLOAT_EQ(gpuScene.getInstancePrevTransform(1u).rows[0][3], 50.0f);
        EXPECT_EQ(gpuScene.getInstance(1u).instanceData.payload.payloadFlags, 0u);
    }

    // A frame that evaluates nothing must not replay the old block: it was written on an older frame.
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getDirtyCount(), 0u);
    EXPECT_NE(gpuScene.getInstance(0u).instanceData.payload.lastUpdateFrame, gpuScene.getFrameIndex());
    EXPECT_FLOAT_EQ(gpuScene.getInstancePrevTransform(0u).rows[0][3], 3.0f);

    // The frame after the last move: the draw re-uploads at rest, with prev == current.
    scene.beginFrame();
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getDirtyCount(), 1u);
    EXPECT_EQ(gpuScene.getInstance(0u).instanceData.payload.payloadFlags, 0u);
    EXPECT_FLOAT_EQ(gpuScene.getInstancePrevTransform(0u).rows[0][3], 3.0f);
}

TEST_F(GpuSceneTest, PayloadGrowthKeepsEverySliceUniqueAndInRange)
{
    // More moving draws than the initial payload capacity holds (4096 / 3 = 1365 slices).
    constexpr UInt32 kMovingCount = 2000u;
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);
    RenderScene scene{};
    gp::Vector<RenderInstanceHandle> handles{};
    for (UInt32 i = 0u; i < kMovingCount; ++i)
    {
        handles.pushBack(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
    }

    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    EXPECT_FALSE(gpuScene.getPayloadStore().isSparse());   // The null RHI has no reserved resources: grow by copy.
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    scene.clearDirty();

    scene.beginFrame();
    for (UInt32 i = 0u; i < kMovingCount; ++i)
    {
        moveInstance(scene, handles[i], -1.0f - static_cast<Float32>(i));
    }
    gpuScene.sync(scene, resources);
    EXPECT_GT(gpuScene.getPayloadCapacity(), GpuScene::kInitialPayloadCapacity);
    ASSERT_NE(gpuScene.getPayloadAllocator(), nullptr);
    EXPECT_EQ(
        gpuScene.getPayloadAllocator()->getCapacity(),
        gpuScene.getPayloadCapacity() * static_cast<UInt32>(sizeof(GpuSceneInstancePayloadElement))
    );
    EXPECT_EQ(gpuScene.getAllocatedPayloadSize(), kMovingCount * rendercore::kInstancePayloadPrevTransformSize);

    gp::Vector<GpuSceneInstancePayloadElement> payload{};
    const gp::Vector<GpuSceneUploadRecord> records = takeRecords(gpuScene, payload);
    ASSERT_EQ(records.size(), kMovingCount);
    gp::Vector<UInt32> offsets{};
    for (const GpuSceneUploadRecord& record: records)
    {
        const rendercore::InstancePayloadHeader& header = record.instance.instanceData.payload;
        ASSERT_EQ(record.payloadSize, rendercore::kInstancePayloadPrevTransformSize);
        EXPECT_LE(header.payloadOffset + record.payloadSize, gpuScene.getPayloadCapacity());
        EXPECT_FLOAT_EQ(payload[record.payloadUploadOffset].values[3], static_cast<Float32>(record.instanceIndex));
        EXPECT_FLOAT_EQ(
            gpuScene.getInstancePrevTransform(record.instanceIndex).rows[0][3],
            static_cast<Float32>(record.instanceIndex)
        );
        offsets.pushBack(header.payloadOffset);
    }
    offsets.sortAndDeduplicate();
    EXPECT_EQ(offsets.size(), kMovingCount);   // No two draws share a slice after the growth.
    gpuScene.release();
}

TEST_F(GpuSceneTest, CompactPayloadPacksSlicesAndUploadsHeadersOnly)
{
    constexpr UInt32 kInstanceCount = 20u;
    constexpr UInt32 kSliceSize = rendercore::kInstancePayloadPrevTransformSize;
    GpuResourceManager resources(makeTestPoolDesc());
    const TriangleMesh triangle(rendercore::IndexFormat::UInt32);
    const MeshHandle mesh = resources.createMesh(triangle.desc);
    RenderScene scene{};
    gp::Vector<RenderInstanceHandle> handles{};
    for (UInt32 i = 0u; i < kInstanceCount; ++i)
    {
        handles.pushBack(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
    }
    GpuScene gpuScene{};
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    scene.clearDirty();
    EXPECT_EQ(gpuScene.compactPayload(1024u * 1024u), 0u);   // Nothing allocated: nothing to move.

    // Frame 2: everything moves, so slices pack back to back. Frame 3: the even draws rest and leave holes.
    scene.beginFrame();
    for (UInt32 i = 0u; i < kInstanceCount; ++i)
    {
        moveInstance(scene, handles[i], 1000.0f + static_cast<Float32>(i));
    }
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    scene.clearDirty();
    scene.beginFrame();
    for (UInt32 i = 1u; i < kInstanceCount; i += 2u)
    {
        moveInstance(scene, handles[i], 2000.0f + static_cast<Float32>(i));
    }
    gpuScene.sync(scene, resources);
    static_cast<void>(takeRecords(gpuScene));
    const GpuTlsfAllocator* const allocator = gpuScene.getPayloadAllocator();
    ASSERT_NE(allocator, nullptr);
    EXPECT_GT(allocator->getFragmentation(), 0.0f);

    constexpr UInt32 kSliceBytes = kSliceSize * static_cast<UInt32>(sizeof(GpuSceneInstancePayloadElement));
    EXPECT_EQ(gpuScene.compactPayload(1024u * 1024u), (kInstanceCount / 2u) * kSliceBytes);
    EXPECT_FLOAT_EQ(allocator->getFragmentation(), 0.0f);
    const GpuScenePayloadStats& stats = gpuScene.getPayloadStats();
    EXPECT_FALSE(stats.isSparse);
    EXPECT_EQ(stats.lastDefragMovedBytes, (kInstanceCount / 2u) * kSliceBytes);
    EXPECT_EQ(stats.allocatedBytes, (kInstanceCount / 2u) * kSliceBytes);
    EXPECT_EQ(stats.usedExtentBytes, stats.allocatedBytes);
    EXPECT_FLOAT_EQ(stats.fragmentation, 0.0f);
    EXPECT_EQ(allocator->getUsedExtent(), (kInstanceCount / 2u) * kSliceBytes);
    const GpuTlsfCopyPlan& plan = gpuScene.getPayloadCopyPlan();
    EXPECT_EQ(plan.mode, rendercore::kGpuTlsfCopyModeSequential);   // Slices slide onto their neighbors' old ranges.
    EXPECT_EQ(plan.groupCount, 1u);
    EXPECT_EQ(plan.ops.size(), kInstanceCount / 2u);

    // The moved draws upload their new header only; their slice travels by GPU copy.
    EXPECT_EQ(gpuScene.getDirtyCount(), kInstanceCount / 2u);
    EXPECT_EQ(gpuScene.getDirtyPayloadSize(), 0u);
    gp::Vector<GpuSceneInstancePayloadElement> payload{};
    const gp::Vector<GpuSceneUploadRecord> records = takeRecords(gpuScene, payload);
    ASSERT_EQ(records.size(), kInstanceCount / 2u);
    for (UInt32 r = 0u; r < static_cast<UInt32>(records.size()); ++r)
    {
        const GpuSceneUploadRecord& record = records[r];
        EXPECT_EQ(record.instanceIndex % 2u, 1u);
        EXPECT_EQ(record.payloadSize, 0u);
        EXPECT_EQ(record.instance.instanceData.payload.payloadOffset, r * kSliceSize);
        // The CPU mirror moved with the slices: the previous transform is still last frame's.
        EXPECT_FLOAT_EQ(
            gpuScene.getInstancePrevTransform(record.instanceIndex).rows[0][3],
            1000.0f + static_cast<Float32>(record.instanceIndex)
        );
    }
    EXPECT_EQ(gpuScene.compactPayload(1024u * 1024u), 0u);   // Packed already.
    EXPECT_EQ(gpuScene.getPayloadCopyPlan().groupCount, 0u);
    EXPECT_EQ(gpuScene.getPayloadStats().lastDefragMovedBytes, 0u);
    gpuScene.release();
    EXPECT_EQ(gpuScene.getPayloadStats().allocatedBytes, 0u);
}

}   // namespace gp::renderer::tests
