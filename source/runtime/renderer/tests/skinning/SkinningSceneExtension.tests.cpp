// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// `SkinningSceneExtension` on the CPU (null RHI: which instances pose, into which pool ranges, with which bones and
// bounds), through `GpuScene` (the draw reads the copy), and on Vulkan (`SkinVertices.hlsl` writes the copy).

#include "skinning/SkinningSceneExtension.hpp"
#include "../support/ComputeTestBuffers.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "execution/RDGHost.hpp"
#include "geometry/VertexPacking.hpp"
#include "RDGBase.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "sync/TransitionDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Triangle bound to two bones: vertex 0 to bone 0, vertex 1 to bone 1, vertex 2 half to each.
struct SkinnedTriangleMesh
{
    Float32 positions[9]{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
    UInt8 tangentFrames[3u * 8u]{};
    UInt8 uv0[3u * 4u]{};
    rendercore::VertexSkin skin[3]{};
    UInt32 indices[3]{ 0u, 1u, 2u };
    rendercore::MeshLod lod{};
    rendercore::MeshSection section{};
    MeshUploadDesc desc{};

    explicit SkinnedTriangleMesh(const bool hasSkin = true) noexcept
    {
        skin[0] =
            rendercore::packVertexSkin(math::Vector4<Float32>(0.0f, 0.0f, 0.0f, 0.0f), { 1.0f, 0.0f, 0.0f, 0.0f });
        skin[1] =
            rendercore::packVertexSkin(math::Vector4<Float32>(1.0f, 0.0f, 0.0f, 0.0f), { 1.0f, 0.0f, 0.0f, 0.0f });
        skin[2] =
            rendercore::packVertexSkin(math::Vector4<Float32>(0.0f, 1.0f, 0.0f, 0.0f), { 0.5f, 0.5f, 0.0f, 0.0f });
        lod.vertexCount = 3u;
        lod.indexCount = 3u;
        lod.sectionCount = 1u;
        section.indexCount = 3u;
        desc.debugName = "SkinnedTriangle";
        desc.layout.vertexCount = 3u;
        desc.layout.indexCount = 3u;
        desc.layout.lodCount = 1u;
        desc.layout.sectionCount = 1u;
        desc.layout.indexFormat = rendercore::IndexFormat::UInt32;
        desc.layout.bounds.center = math::Vector3<Float32>(0.5f, 0.5f, 0.0f);
        desc.layout.bounds.extent = math::Vector3<Float32>(0.5f, 0.5f, 0.0f);
        desc.layout.bounds.sphereRadius = 0.75f;
        desc.layout.streams = hasSkin ? (rendercore::VertexStreamMask::Required | rendercore::VertexStreamMask::Skin)
                                      : rendercore::VertexStreamMask::Required;
        desc.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
        desc.sections = gp::ConstVectorView<rendercore::MeshSection>(&section, 1u);
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
            gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(positions), sizeof(positions));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
            gp::ConstVectorView<UInt8>(tangentFrames, sizeof(tangentFrames));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
            gp::ConstVectorView<UInt8>(uv0, sizeof(uv0));
        if (hasSkin)
        {
            desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Skin)] =
                gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(skin), sizeof(skin));
        }
        desc.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));
    }

    SkinnedTriangleMesh(const SkinnedTriangleMesh&) = delete;   // `desc` points into this object.
    SkinnedTriangleMesh& operator=(const SkinnedTriangleMesh&) = delete;
};

/// @brief Pool with room for the mesh and a few skinned copies.
GeometryPoolDesc makeSkinPoolDesc()
{
    GeometryPoolDesc desc{};
    desc.capacities[static_cast<UInt32>(GeometryArena::Position)] = 64u;
    desc.capacities[static_cast<UInt32>(GeometryArena::TangentFrame)] = 64u;
    desc.capacities[static_cast<UInt32>(GeometryArena::UV0)] = 64u;
    desc.capacities[static_cast<UInt32>(GeometryArena::Skin)] = 64u;
    desc.capacities[static_cast<UInt32>(GeometryArena::Index32)] = 64u;
    desc.maxAllocations = 32u;
    return desc;
}

/// @brief Translation along x as a bone.
math::Matrix3x4F makeShift(const Float32 x)
{
    return math::Matrix3x4F::translation(math::Vector3<Float32>(x, 0.0f, 0.0f));
}

/// @brief Packed bone with rows `r0`, `r1`, `r2` (each `{ m0, m1, m2, translation }`).
rendercore::PackedTransform3x4 makePacked(const Float32 (&r0)[4], const Float32 (&r1)[4], const Float32 (&r2)[4])
{
    rendercore::PackedTransform3x4 bone{};
    for (UInt32 c = 0u; c < 4u; ++c)
    {
        bone.rows[0][c] = r0[c];
        bone.rows[1][c] = r1[c];
        bone.rows[2][c] = r2[c];
    }
    return bone;
}

/// @brief Free `Position` elements of a pool.
UInt32 getFreePositions(const GpuResourceManager& resources)
{
    return resources.getGeometryPool().getStorageReport(GeometryArena::Position).totalFreeSpace;
}

/// @brief Null RHI, a manager over `makeSkinPoolDesc`, and one skinned instance of the two-bone triangle.
class SkinningSceneExtensionTest : public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
        m_resources = gp::makeUnique<GpuResourceManager>(makeSkinPoolDesc());
        m_mesh = m_resources->createMesh(m_triangle.desc);
        ASSERT_TRUE(m_mesh.isValid());
        m_skinning.setGeometryPool(&m_resources->getGeometryPool());
        m_handle = addSkinned(makeShift(1.0f), makeShift(2.0f));
    }

    virtual void TearDown() override
    {
        m_skinning.release();
        m_skinning.setGeometryPool(nullptr);
        m_resources.reset();
    }

    /// @brief Adds a `Skinned` instance of the triangle posed by `bone0` and `bone1`.
    RenderInstanceHandle addSkinned(const math::Matrix3x4F& bone0, const math::Matrix3x4F& bone1)
    {
        RenderInstanceDesc desc{};
        desc.mesh = m_mesh;
        desc.flags = RenderInstanceFlags::Skinned | RenderInstanceFlags::Dynamic;
        const RenderInstanceHandle handle = m_scene.addInstance(desc);
        pose(handle, bone0, bone1);
        return handle;
    }

    /// @brief Sets a two-bone palette.
    void pose(const RenderInstanceHandle handle, const math::Matrix3x4F& bone0, const math::Matrix3x4F& bone1)
    {
        const math::Matrix3x4F bones[2] = { bone0, bone1 };
        m_scene.setInstanceBones(handle, gp::ConstVectorView<math::Matrix3x4F>(bones, 2u));
    }

    /// @brief Runs `update` with `settings` from a camera at the origin with a 90 degree field of view.
    void update(const SkinningSettings& settings = SkinningSettings{})
    {
        SkinningView view{};
        view.tanHalfFov = 1.0f;
        m_skinning.update(m_scene, *m_resources, view, settings);
    }

    ValidationRHIScope m_rhi{};
    SkinnedTriangleMesh m_triangle{};
    gp::UniquePtr<GpuResourceManager> m_resources{};
    MeshHandle m_mesh{};
    RenderScene m_scene{};
    RenderInstanceHandle m_handle{};
    SkinningSceneExtension m_skinning{};
};

}   // namespace

TEST(SkinningProxyLodTest, PicksTheCookedFallbackLodOnlyWhenItIsDrawable)
{
    GpuMesh mesh{};
    rendercore::MeshLod lod{};
    lod.vertexCount = 3u;
    lod.indexCount = 3u;
    mesh.lods.pushBack(lod);
    mesh.lods.pushBack(lod);
    mesh.layout.rtFallbackLodIndex = 1u;
    EXPECT_EQ(selectRayTracingProxyLod(mesh), 1u);

    mesh.lods[1].indexCount = 0u;          // An empty fallback traces LOD 0.
    EXPECT_EQ(selectRayTracingProxyLod(mesh), 0u);
    mesh.layout.rtFallbackLodIndex = 7u;   // Out of range.
    EXPECT_EQ(selectRayTracingProxyLod(mesh), 0u);
}

TEST(SkinningBoundsTest, NoBoneKeepsTheBindPoseBox)
{
    math::Vector3<Float32> center{};
    math::Vector3<Float32> extent{};
    computeSkinnedBounds({}, { 1.0f, 2.0f, 3.0f }, { 4.0f, 5.0f, 6.0f }, center, extent);
    EXPECT_FLOAT_EQ(center.y, 2.0f);
    EXPECT_FLOAT_EQ(extent.z, 6.0f);
}

TEST(SkinningBoundsTest, BoxHoldsTheMeshUnderEveryBone)
{
    // Bone 0 shifts by +1 x, bone 1 by -3 x: the box spans both shifted copies.
    const rendercore::PackedTransform3x4 bones[2] = { rendercore::toPackedTransform(makeShift(1.0f)),
                                                      rendercore::toPackedTransform(makeShift(-3.0f)) };
    math::Vector3<Float32> center{};
    math::Vector3<Float32> extent{};
    computeSkinnedBounds(
        gp::ConstVectorView<rendercore::PackedTransform3x4>(bones, 2u),
        { 0.0f, 0.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f },
        center,
        extent
    );
    EXPECT_FLOAT_EQ(center.x, -1.0f);   // x spans [-4, 2].
    EXPECT_FLOAT_EQ(extent.x, 3.0f);
    EXPECT_FLOAT_EQ(center.y, 0.0f);
    EXPECT_FLOAT_EQ(extent.y, 1.0f);
}

TEST(SkinningBoundsTest, RotatedBoneSwapsTheExtents)
{
    // A quarter turn around z: x' = -y, y' = x.
    const rendercore::PackedTransform3x4 bone =
        makePacked({ 0.0f, -1.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f, 0.0f });
    math::Vector3<Float32> center{};
    math::Vector3<Float32> extent{};
    computeSkinnedBounds(
        gp::ConstVectorView<rendercore::PackedTransform3x4>(&bone, 1u),
        { 2.0f, 0.0f, 0.0f },
        { 1.0f, 3.0f, 0.5f },
        center,
        extent
    );
    EXPECT_FLOAT_EQ(center.x, 0.0f);
    EXPECT_FLOAT_EQ(center.y, 2.0f);
    EXPECT_FLOAT_EQ(extent.x, 3.0f);
    EXPECT_FLOAT_EQ(extent.y, 1.0f);
    EXPECT_FLOAT_EQ(extent.z, 0.5f);
}

TEST(SkinningSettingsTest, CvarDefaultsSkinEveryMeshWithoutRayTracing)
{
    const SkinningSettings settings = readSkinningSettings();
    EXPECT_TRUE(settings.isEnabled);
    EXPECT_FLOAT_EQ(settings.minScreenSize, 0.0f);
    EXPECT_FALSE(settings.wantsRayTracing);
}

TEST_F(SkinningSceneExtensionTest, PosesASkinnedInstanceIntoItsOwnCopy)
{
    const UInt32 freeBefore = getFreePositions(*m_resources);
    update();

    ASSERT_EQ(m_skinning.getJobs().size(), 1u);
    const rendercore::SkinningJobGpu& job = m_skinning.getJobs()[0];
    const rendercore::MeshStreamTable& streams = m_resources->getMesh(m_mesh).geometry.streamTable;
    EXPECT_EQ(job.sourcePosition, streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)]);
    EXPECT_EQ(job.sourceSkin, streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Skin)]);
    EXPECT_NE(job.targetPosition, job.sourcePosition);
    EXPECT_EQ(job.vertexCount, 3u);
    EXPECT_EQ(job.firstBone, 0u);
    EXPECT_EQ(job.flags, rendercore::kSkinningJobFlagFirstFrame);   // Nothing to keep as the previous pose yet.
    EXPECT_EQ(freeBefore - getFreePositions(*m_resources), 6u);     // Current and previous pose.

    ASSERT_EQ(m_skinning.getBones().size(), 2u);
    EXPECT_FLOAT_EQ(m_skinning.getBones()[1].rows[0][3], 2.0f);

    const SkinnedInstance* const posed = m_skinning.findInstance(0u);
    ASSERT_NE(posed, nullptr);
    EXPECT_TRUE(m_skinning.hasPosedInstances());
    EXPECT_EQ(posed->positionBase, job.targetPosition);
    EXPECT_EQ(posed->tangentFrameBase, job.targetTangentFrame);
    EXPECT_EQ(posed->previousPoseOffset, 3u);
    EXPECT_EQ(posed->blasAddress, 0u);
    EXPECT_FLOAT_EQ(posed->localCenter.x, 2.0f);   // Bind box [0, 1] under shifts 1 and 2: [1, 3].
    EXPECT_FLOAT_EQ(posed->localExtent.x, 1.0f);

    const SkinningStats& stats = m_skinning.getStats();
    EXPECT_EQ(stats.posedInstances, 1u);
    EXPECT_EQ(stats.refPoseInstances, 0u);
    EXPECT_EQ(stats.skinnedVertices, 3u);
    EXPECT_EQ(stats.bones, 2u);
    EXPECT_EQ(stats.skinnedBytes, 3u * (2u * 12u + 8u));
}

TEST_F(SkinningSceneExtensionTest, KeepsTheCopyAndClearsTheFirstFrameFlagNextFrame)
{
    update();
    const UInt32 target = m_skinning.getJobs()[0].targetPosition;
    pose(m_handle, makeShift(5.0f), makeShift(5.0f));
    update();
    ASSERT_EQ(m_skinning.getJobs().size(), 1u);
    EXPECT_EQ(m_skinning.getJobs()[0].targetPosition, target);
    EXPECT_EQ(m_skinning.getJobs()[0].flags, 0u);
    EXPECT_FLOAT_EQ(m_skinning.getBones()[0].rows[0][3], 5.0f);
}

TEST_F(SkinningSceneExtensionTest, RigidAndUnposedInstancesAreNotSkinned)
{
    RenderInstanceDesc rigid{};
    rigid.mesh = m_mesh;
    static_cast<void>(m_scene.addInstance(rigid));   // No `Skinned` flag.
    RenderInstanceDesc unposed{};
    unposed.mesh = m_mesh;
    unposed.flags = RenderInstanceFlags::Skinned;
    static_cast<void>(m_scene.addInstance(unposed));   // Flag but no palette.
    update();
    EXPECT_EQ(m_skinning.getJobs().size(), 1u);
    EXPECT_EQ(m_skinning.findInstance(1u), nullptr);
    EXPECT_EQ(m_skinning.findInstance(2u), nullptr);
    EXPECT_EQ(m_skinning.getStats().refPoseInstances, 1u);
}

TEST_F(SkinningSceneExtensionTest, MeshWithoutSkinStreamKeepsItsBindPose)
{
    const SkinnedTriangleMesh rigidMesh(false);
    const MeshHandle mesh = m_resources->createMesh(rigidMesh.desc);
    ASSERT_TRUE(mesh.isValid());
    RenderInstanceDesc desc{};
    desc.mesh = mesh;
    desc.flags = RenderInstanceFlags::Skinned;
    const RenderInstanceHandle handle = m_scene.addInstance(desc);
    pose(handle, makeShift(1.0f), makeShift(1.0f));
    update();
    EXPECT_EQ(m_skinning.getJobs().size(), 1u);
    EXPECT_EQ(m_skinning.findInstance(1u), nullptr);
    EXPECT_EQ(m_skinning.getStats().refPoseInstances, 1u);
}

TEST_F(SkinningSceneExtensionTest, DisabledSkinningDrawsEveryBindPose)
{
    SkinningSettings settings{};
    settings.isEnabled = false;
    update(settings);
    EXPECT_TRUE(m_skinning.getJobs().isEmpty());
    EXPECT_FALSE(m_skinning.hasPosedInstances());
    EXPECT_EQ(m_skinning.getStats().refPoseInstances, 1u);
}

TEST_F(SkinningSceneExtensionTest, SmallOnScreenFallsBackToTheBindPose)
{
    // Skinned box: center (2, 0.5, 0), radius ~1.1. Seen from 100 units with a 90 degree field of view.
    const math::Matrix3x4F far = math::Matrix3x4F::translation(math::Vector3<Float32>(0.0f, 0.0f, 100.0f));
    m_scene.updateInstanceTransforms(
        gp::ConstVectorView<RenderInstanceHandle>(&m_handle, 1u), gp::ConstVectorView<math::Matrix3x4F>(&far, 1u)
    );
    SkinningSettings settings{};
    settings.minScreenSize = 0.05f;   // Needs a radius over 5 units at that distance.
    update(settings);
    EXPECT_FALSE(m_skinning.hasPosedInstances());
    EXPECT_EQ(m_skinning.getStats().refPoseInstances, 1u);
    EXPECT_TRUE(m_skinning.getBones().isEmpty());

    settings.minScreenSize = 0.001f;
    update(settings);
    EXPECT_TRUE(m_skinning.hasPosedInstances());
}

TEST_F(SkinningSceneExtensionTest, GoneInstanceFreesItsCopyAfterTheFramesInFlight)
{
    const UInt32 freeBefore = getFreePositions(*m_resources);
    update();
    m_scene.removeInstance(m_handle);
    UInt32 frames = 0u;
    while (getFreePositions(*m_resources) != freeBefore && frames < 16u)
    {
        update();
        ++frames;
    }
    EXPECT_EQ(getFreePositions(*m_resources), freeBefore);
    // Kept while the GPU may still read it: unseen for `kMaxFramesInFlight` frames, then retired as long again.
    EXPECT_GT(frames, rdg::kMaxFramesInFlight);
    EXPECT_EQ(m_skinning.getStats().skinnedBytes, 0u);
}

TEST_F(SkinningSceneExtensionTest, ReturningInstanceRestartsItsPreviousPose)
{
    update();
    SkinningSettings disabled{};
    disabled.isEnabled = false;
    update(disabled);
    update();
    ASSERT_EQ(m_skinning.getJobs().size(), 1u);
    EXPECT_EQ(m_skinning.getJobs()[0].flags, rendercore::kSkinningJobFlagFirstFrame);
}

TEST_F(SkinningSceneExtensionTest, ReleaseFreesEveryCopy)
{
    const UInt32 freeBefore = getFreePositions(*m_resources);
    update();
    m_skinning.release();
    EXPECT_EQ(getFreePositions(*m_resources), freeBefore);
    EXPECT_FALSE(m_skinning.hasPosedInstances());
    EXPECT_EQ(m_skinning.getStats().posedInstances, 0u);
}

TEST_F(SkinningSceneExtensionTest, NoPoolPosesNothing)
{
    m_skinning.setGeometryPool(nullptr);
    update();
    EXPECT_FALSE(m_skinning.hasPosedInstances());
    EXPECT_EQ(m_skinning.getStats().refPoseInstances, 1u);
}

TEST_F(SkinningSceneExtensionTest, GpuSceneDrawsThePosedCopyWithItsBoundsAndPreviousPose)
{
    update();
    const SkinnedInstance* const posed = m_skinning.findInstance(0u);
    ASSERT_NE(posed, nullptr);

    GpuScene gpuScene{};
    gpuScene.sync(m_scene, *m_resources, &m_skinning);
    ASSERT_EQ(gpuScene.getInstanceCount(), 1u);
    const GpuSceneInstance& draw = gpuScene.getInstance(0u);
    EXPECT_EQ(draw.instanceData.vertexOffsets[0], posed->positionBase);
    EXPECT_EQ(draw.instanceData.vertexOffsets[1], posed->tangentFrameBase);
    EXPECT_FLOAT_EQ(draw.bounds[0], 2.0f);   // Skinned box center, not the bind pose's (0.5).

    const rendercore::InstancePayloadHeader& header = draw.instanceData.payload;
    const UInt32 skinnedFlags = static_cast<UInt32>(rendercore::InstancePayloadFlags::HasLocalBounds) |
                                static_cast<UInt32>(rendercore::InstancePayloadFlags::HasSkinningOffset);
    EXPECT_EQ(header.payloadFlags, skinnedFlags);
    gp::Vector<GpuSceneUploadRecord> records(gpuScene.getDirtyCount());
    gp::Vector<GpuSceneInstancePayloadElement> payload(gpuScene.getDirtyPayloadSize());
    gpuScene.writeUploadRecords(records.data(), payload.data());
    ASSERT_EQ(records.size(), 1u);
    ASSERT_EQ(records[0].payloadSize, rendercore::computeInstancePayloadSize(skinnedFlags));
    // Slice order: local bounds (center, extent), then the skinning offset.
    const GpuSceneInstancePayloadElement* const slice = &payload[records[0].payloadUploadOffset];
    EXPECT_FLOAT_EQ(slice[0].values[0], 2.0f);
    EXPECT_FLOAT_EQ(slice[1].values[0], 1.0f);
    UInt32 skinningOffset = 0u;
    gp::memory::copyMemory(&skinningOffset, &slice[2].values[0], sizeof(skinningOffset));
    EXPECT_EQ(skinningOffset, 3u);

    // Without skinning the same draw reads the mesh streams.
    m_scene.setInstanceBones(m_handle, {});
    gpuScene.sync(m_scene, *m_resources, nullptr);
    const rendercore::MeshStreamTable& streams = m_resources->getMesh(m_mesh).geometry.streamTable;
    EXPECT_EQ(gpuScene.getInstance(0u).instanceData.vertexOffsets[0], streams.vertexOffsets[0]);
    EXPECT_EQ(gpuScene.getInstance(0u).instanceData.payload.payloadFlags, 0u);
    gpuScene.release();
}

namespace
{

/// @brief Vulkan host running `SkinVertices.hlsl` against a manager's pool.
class SkinningGpuTest : public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        if (!m_rhi.initialize(kVulkanRHIModuleName))
        {
            GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
        }
        gp::shaderc::ShaderCompileResult compiled{};
        ASSERT_TRUE(compileTestShaderResult(
            "skinning/SkinVertices.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            gp::shaderc::ShaderModel::SM_6_0,
            gp::StringView{},
            compiled
        ));
        rdg::RDGHostDesc hostDesc{};
        hostDesc.width = 32u;
        hostDesc.height = 32u;
        hostDesc.backBufferFormat = rhi::PixelFormat::R8G8B8A8_UNorm;
        hostDesc.createViewport = false;
        ASSERT_TRUE(m_host.initialize(hostDesc));
        rdg::RDGShaderBindingTable bindingTable{};
        gp::shaderc::ShaderReflectionBridge::buildBindingTable(compiled.reflection, bindingTable);
        m_shader.shaders = &m_host.getShaderRegistry();
        m_shader.pipelines = &m_host.getPSOCache();
        m_shader.shader = m_host.getShaderRegistry().registerShader(
            rhi::shader::ShaderFrequency::Compute,
            gp::ConstVectorView<UInt8>(compiled.bytecode.data(), compiled.bytecode.size()),
            compiled.codeHash,
            bindingTable
        );
        m_shader.pipeline = m_host.getPSOCache().registerComputePipeline(m_shader.shader);
        ASSERT_TRUE(m_shader.pipeline.isValid());

        m_resources = gp::makeUnique<GpuResourceManager>(makeSkinPoolDesc());
        m_mesh = m_resources->createMesh(m_triangle.desc);
        ASSERT_TRUE(m_mesh.isValid());
        RenderInstanceDesc desc{};
        desc.mesh = m_mesh;
        desc.flags = RenderInstanceFlags::Skinned;
        m_handle = m_scene.addInstance(desc);
        m_skinning.setGeometryPool(&m_resources->getGeometryPool());
    }

    virtual void TearDown() override
    {
        rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        m_skinning.release();
        m_skinning.setGeometryPool(nullptr);
        m_resources.reset();
        m_host.shutdown();
    }

    /// @brief Poses the instance with two x shifts and runs one frame of the skinning passes.
    void runFrame(const Float32 shift0, const Float32 shift1, const bool wantsRayTracing = false)
    {
        const math::Matrix3x4F bones[2] = { makeShift(shift0), makeShift(shift1) };
        m_scene.setInstanceBones(m_handle, gp::ConstVectorView<math::Matrix3x4F>(bones, 2u));
        SkinningSettings settings{};
        settings.wantsRayTracing = wantsRayTracing;
        m_skinning.update(m_scene, *m_resources, SkinningView{}, settings);

        const GeometryPool& pool = m_resources->getGeometryPool();
        rdg::RDGBuilder& builder = m_host.beginFrame();
        const rhi::sync::ResourceAccess rest = rhi::sync::ResourceAccess::SRVGraphicsNonPixel;
        const rdg::RDGBufferHandle positions =
            builder.importExternalBuffer("Positions", pool.getBuffer(GeometryArena::Position), rest, rest);
        const rdg::RDGBufferHandle tangentFrames =
            builder.importExternalBuffer("TangentFrames", pool.getBuffer(GeometryArena::TangentFrame), rest, rest);
        EXPECT_TRUE(m_skinning.addPasses(builder, m_shader, positions, tangentFrames));
        EXPECT_TRUE(m_host.endFrame(nullptr, false));
        rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
    }

    /// @brief Reads `count` floats of the `Position` arena from element `firstVertex`.
    void readPositions(const UInt32 firstVertex, const UInt32 count, Float32* const outValues)
    {
        rhi::resource::Buffer* const buffer = m_resources->getGeometryPool().getBuffer(GeometryArena::Position);
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        const rhi::sync::ResourceAccess rest = rhi::sync::ResourceAccess::SRVGraphicsNonPixel;
        cmdList.transition(rhi::sync::TransitionInfo(buffer, rest, rhi::sync::ResourceAccess::CopySrc));
        gp::Vector<Float32> values{};
        values.resize(firstVertex * 3u + count);
        ASSERT_TRUE(readComputeTestBuffer(buffer, values.data(), static_cast<UInt32>(values.size() * 4u)));
        cmdList.transition(rhi::sync::TransitionInfo(buffer, rhi::sync::ResourceAccess::CopySrc, rest));
        for (UInt32 i = 0u; i < count; ++i)
        {
            outValues[i] = values[firstVertex * 3u + i];
        }
    }

    ValidationRHIScope m_rhi{};
    rdg::RDGHost m_host{};
    rdg::RDGComputeShader m_shader{};
    SkinnedTriangleMesh m_triangle{};
    gp::UniquePtr<GpuResourceManager> m_resources{};
    MeshHandle m_mesh{};
    RenderScene m_scene{};
    RenderInstanceHandle m_handle{};
    SkinningSceneExtension m_skinning{};
};

}   // namespace

TEST_F(SkinningGpuTest, BlendsTheBonesIntoTheCopyAndKeepsTheLastPose)
{
    runFrame(10.0f, 20.0f);
    const SkinnedInstance* posed = m_skinning.findInstance(0u);
    ASSERT_NE(posed, nullptr);
    Float32 current[9]{};
    Float32 previous[9]{};
    readPositions(posed->positionBase, 9u, current);
    readPositions(posed->positionBase + posed->previousPoseOffset, 9u, previous);
    EXPECT_FLOAT_EQ(current[0], 10.0f);         // Vertex 0: bone 0.
    EXPECT_FLOAT_EQ(current[3], 21.0f);         // Vertex 1 (x = 1): bone 1.
    EXPECT_NEAR(current[6], 15.0f, 1e-3f);      // Vertex 2: half of each.
    EXPECT_FLOAT_EQ(current[7], 1.0f);
    EXPECT_FLOAT_EQ(previous[3], current[3]);   // First frame: the previous pose is this one.

    runFrame(30.0f, 40.0f);
    posed = m_skinning.findInstance(0u);
    ASSERT_NE(posed, nullptr);
    readPositions(posed->positionBase, 9u, current);
    readPositions(posed->positionBase + posed->previousPoseOffset, 9u, previous);
    EXPECT_FLOAT_EQ(current[0], 30.0f);
    EXPECT_FLOAT_EQ(previous[0], 10.0f);
    EXPECT_FLOAT_EQ(previous[3], 21.0f);
    EXPECT_NEAR(previous[6], 15.0f, 1e-3f);

    // The mesh's own streams stay in the bind pose.
    const UInt32 source =
        m_resources->getMesh(m_mesh)
            .geometry.streamTable.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)];
    readPositions(source, 9u, current);
    EXPECT_FLOAT_EQ(current[3], 1.0f);
}

TEST_F(SkinningGpuTest, BuildsThenRefitsTheSkinnedBlas)
{
    if (!rhi::getRHIGlobals().rayTracing.supported)
    {
        GTEST_SKIP() << "Hardware ray tracing unavailable on this host.";
    }
    runFrame(0.0f, 0.0f, true);
    EXPECT_EQ(m_skinning.findInstance(0u)->blasAddress, 0u);   // Built by this frame: not traceable before it ran.
    EXPECT_EQ(m_skinning.getStats().blasBuilds, 1u);
    runFrame(1.0f, 2.0f, true);
    EXPECT_NE(m_skinning.findInstance(0u)->blasAddress, 0u);
    EXPECT_EQ(m_skinning.getStats().blasRefits, 1u);
    EXPECT_EQ(m_skinning.getStats().blasBuilds, 0u);
}

}   // namespace gp::renderer::tests
