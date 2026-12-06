// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// `GpuScene`'s CPU mirror decides what the scatter upload writes. The GPU Scene buffers are never created here; only
// the `GpuResourceManager` the instances resolve through needs an RHI (null).

#include "scene/GpuScene.hpp"
#include "../RendererTestRHI.hpp"
#include "RDGBase.hpp"   // IWYU pragma: keep
#include "resources/GpuResourceManager.hpp"
#include "scene/RenderScene.hpp"
#include <gtest/gtest.h>
#include <vector>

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

/// @brief Consumes the dirty set and returns the records.
std::vector<GpuSceneUploadRecord> takeRecords(GpuScene& scene)
{
    std::vector<GpuSceneUploadRecord> records(scene.getDirtyCount());
    scene.writeUploadRecords(records.data());
    return records;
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
    const std::vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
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
    EXPECT_FLOAT_EQ(instance.prevWorldFromLocal.rows[0][3], 2.0f);   // New instance: no motion.
    EXPECT_FLOAT_EQ(instance.bounds[0], 2.0f);
    EXPECT_FLOAT_EQ(instance.bounds[3], 6.0f);                       // Mesh radius 2, scaled by 3.
    EXPECT_EQ(instance.instanceData.materialIndex, resources.getMaterialIndex(material));
    EXPECT_EQ(records[0].instance.instanceData.materialIndex, instance.instanceData.materialIndex);
    EXPECT_FLOAT_EQ(instance.instanceData.uv0ScaleBias[0], 1.0f);
    EXPECT_FLOAT_EQ(instance.instanceData.uv0ScaleBias[1], 1.0f);
    EXPECT_EQ(gpuScene.getDirtyCount(), 0u);

    ASSERT_TRUE(gpuScene.hasDirtyMaterials());
    ASSERT_GT(gpuScene.getMaterialCount(), instance.instanceData.materialIndex);
    std::vector<GpuMaterial> materials(gpuScene.getMaterialCount());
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
    std::vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(records[0].instanceIndex, 1u);
    EXPECT_FLOAT_EQ(records[0].instance.worldFromLocal.rows[0][3], 20.0f);
    EXPECT_FLOAT_EQ(records[0].instance.prevWorldFromLocal.rows[0][3], 1.0f);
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
    const std::vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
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
    std::vector<GpuMaterial> table(gpuScene.getMaterialCount());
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
        std::vector<RenderInstanceHandle> handles{};
        handles.reserve(kInstanceCount);
        for (UInt32 i = 0u; i < kInstanceCount; ++i)
        {
            handles.push_back(scene.addInstance(makeInstance(mesh, static_cast<Float32>(i), {})));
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
        const std::vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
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
    std::vector<GpuSceneUploadRecord> records = takeRecords(gpuScene);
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
        EXPECT_FLOAT_EQ(records[s].instance.prevWorldFromLocal.rows[0][3], 4.0f);
    }
}

}   // namespace gp::renderer::tests
