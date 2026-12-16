// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Incremental `GpuScene` -> spatial-hash sync of `SceneCullingExtension`. The GPU buffers are never created here
// (`preRender` is not called); only the `GpuResourceManager` the instances resolve through needs an RHI (null).

#include "culling/spatialhash/SceneCullingExtension.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RenderScene.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief One-triangle mesh with the required streams and a bounding sphere of radius 1.
struct TriangleMesh
{
    UInt8 positions[3u * 12u]{};
    UInt8 tangentFrames[3u * 8u]{};
    UInt8 uv0[3u * 4u]{};
    UInt32 indices[3]{ 0u, 1u, 2u };
    rendercore::MeshLod lod{};
    rendercore::MeshSection section{};
    MeshUploadDesc desc{};

    TriangleMesh() noexcept
    {
        lod.vertexCount = 3u;
        lod.indexCount = 3u;
        lod.sectionCount = 1u;
        section.indexCount = 3u;
        desc.layout.vertexCount = 3u;
        desc.layout.indexCount = 3u;
        desc.layout.lodCount = 1u;
        desc.layout.sectionCount = 1u;
        desc.layout.indexFormat = rendercore::IndexFormat::UInt32;
        desc.layout.bounds.sphereRadius = 1.0f;
        desc.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
        desc.sections = gp::ConstVectorView<rendercore::MeshSection>(&section, 1u);
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
            gp::ConstVectorView<UInt8>(positions, sizeof(positions));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
            gp::ConstVectorView<UInt8>(tangentFrames, sizeof(tangentFrames));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
            gp::ConstVectorView<UInt8>(uv0, sizeof(uv0));
        desc.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));
    }

    TriangleMesh(const TriangleMesh&) = delete;   // `desc` points into this object.
    TriangleMesh& operator=(const TriangleMesh&) = delete;
};

/// @brief Null RHI with a resource manager, a render scene and its GPU Scene mirror.
class SceneCullingExtensionTest : public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
        m_resources = gp::makeUnique<GpuResourceManager>();
        m_mesh = m_resources->createMesh(m_triangle.desc);
        ASSERT_TRUE(m_mesh.isValid());
    }

    virtual void TearDown() override
    {
        m_gpuScene.release();
        m_resources.reset();
    }

    /// @brief Adds one triangle instance translated to `x`.
    /// @param[in] x World X translation.
    /// @return Handle of the new instance.
    RenderInstanceHandle addInstance(const Float32 x) noexcept
    {
        RenderInstanceDesc instance{};
        instance.mesh = m_mesh;
        instance.worldFromLocal = math::Matrix3x4F::translation(math::Vector3<Float32>(x, 0.0f, 0.0f));
        return m_scene.addInstance(instance);
    }

    /// @brief Syncs the GPU Scene, then feeds its dirty bounds records to `extension`.
    /// @param[in,out] extension Extension under test.
    void syncFrame(SceneCullingExtension& extension) noexcept
    {
        m_gpuScene.sync(m_scene, *m_resources);
        extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
        m_scene.clearDirty();
    }

    ValidationRHIScope m_rhi{};
    TriangleMesh m_triangle{};
    gp::UniquePtr<GpuResourceManager> m_resources{};
    MeshHandle m_mesh{};
    RenderScene m_scene{};
    GpuScene m_gpuScene{};
};

}   // namespace

TEST_F(SceneCullingExtensionTest, LiveSlotCollapsingToZeroRadiusMovesToUnhashedFallback)
{
    static_cast<void>(addInstance(0.0f));
    const RenderInstanceHandle collapsing = addInstance(100.0f);
    SceneCullingExtension extension{};
    extension.setEnabled(true);
    syncFrame(extension);
    EXPECT_EQ(extension.getStats().totalInstances, 2u);
    EXPECT_EQ(extension.getStats().hashedInstances, 2u);
    EXPECT_EQ(extension.getStats().lastFullRebuilds, 1u);

    // Zero scale gives a zero-radius sphere on a slot that still draws: InstanceCull never frustum-culls it, so the
    // spatial hash must keep emitting it through the unhashed list instead of forgetting it.
    const math::Matrix3x4F collapsed = math::Matrix3x4F::scale(math::Vector3<Float32>(0.0f, 0.0f, 0.0f));
    m_scene.updateInstanceTransforms(
        gp::ConstVectorView<RenderInstanceHandle>(&collapsing, 1u),
        gp::ConstVectorView<math::Matrix3x4F>(&collapsed, 1u)
    );
    syncFrame(extension);
    ASSERT_EQ(m_gpuScene.getInstance(1u).bounds[3], 0.0f);
    EXPECT_EQ(extension.getStats().lastFullRebuilds, 1u);   // Incremental path.
    EXPECT_EQ(extension.getStats().totalInstances, 2u);
    EXPECT_EQ(extension.getStats().hashedInstances, 1u);
    EXPECT_EQ(extension.getStats().unhashedInstances, 1u);
}

TEST_F(SceneCullingExtensionTest, MovedInstanceIsReHashedIncrementally)
{
    const RenderInstanceHandle moving = addInstance(0.0f);
    SceneCullingExtension extension{};
    extension.setEnabled(true);
    syncFrame(extension);
    const math::Sphere farSphere{
        math::Vector3F{ 5000.0f, 0.0f, 0.0f },
        2.0f
    };
    SpatialHashQueryResult result{};
    extension.getGrid().testSphere(farSphere, result);
    EXPECT_TRUE(result.survivingInstanceIds.isEmpty());

    const math::Matrix3x4F moved = math::Matrix3x4F::translation(math::Vector3<Float32>(5000.0f, 0.0f, 0.0f));
    m_scene.updateInstanceTransforms(
        gp::ConstVectorView<RenderInstanceHandle>(&moving, 1u), gp::ConstVectorView<math::Matrix3x4F>(&moved, 1u)
    );
    syncFrame(extension);
    EXPECT_EQ(extension.getStats().lastFullRebuilds, 1u);
    EXPECT_EQ(extension.getStats().lastIncrementalUpdates, 1u);
    result = SpatialHashQueryResult{};
    extension.getGrid().testSphere(farSphere, result);
    ASSERT_EQ(result.survivingInstanceIds.size(), 1u);
    EXPECT_EQ(result.survivingInstanceIds[0], 0u);
}

}   // namespace gp::renderer::tests
