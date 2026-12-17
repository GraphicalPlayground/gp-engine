// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Lifetime and enable rules of the ray tracing scene extension. The null RHI has no ray tracing, so a TLAS is never
// built here: the TLAS contents are covered by `RayTracingScene.tests.cpp` on Vulkan.

#include "pathtracing/RayTracingSceneExtension.hpp"
#include "../support/RendererTestRHI.hpp"
#include "resources/GpuResourceManager.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RayTracingSceneManager.hpp"
#include "scene/RenderScene.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief One-triangle mesh with the required streams.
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

/// @brief Null RHI with a resource manager, an empty render scene and its GPU Scene mirror.
class RayTracingSceneExtensionTest : public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
        m_resources = gp::makeUnique<GpuResourceManager>();
    }

    virtual void TearDown() override
    {
        m_gpuScene.release();
        m_resources.reset();
    }

    /// @brief Adds one instance of a triangle mesh and syncs the GPU Scene, so it holds one instance.
    void addInstance() noexcept
    {
        const MeshHandle mesh = m_resources->createMesh(m_triangle.desc);
        ASSERT_TRUE(mesh.isValid());
        RenderInstanceDesc instance{};
        instance.mesh = mesh;
        static_cast<void>(m_scene.addInstance(instance));
        m_gpuScene.sync(m_scene, *m_resources);
        ASSERT_EQ(m_gpuScene.getInstanceCount(), 1u);
    }

    ValidationRHIScope m_rhi{};
    TriangleMesh m_triangle{};
    gp::UniquePtr<GpuResourceManager> m_resources{};
    RenderScene m_scene{};
    GpuScene m_gpuScene{};
};

}   // namespace

TEST_F(RayTracingSceneExtensionTest, StartsDisabledWithoutATlas)
{
    const RayTracingSceneExtension extension{};
    EXPECT_FALSE(extension.isEnabled());
    EXPECT_FALSE(extension.isTlasReady());
    EXPECT_EQ(extension.getTlasBindlessIndex(), RayTracingSceneExtension::kInvalidBindlessIndex);
    EXPECT_EQ(extension.getHitInstanceBuffer(), nullptr);
    EXPECT_EQ(extension.getSceneManager(), nullptr);
}

TEST_F(RayTracingSceneExtensionTest, SetEnabledTogglesTheFlag)
{
    RayTracingSceneExtension extension{};
    extension.setEnabled(true);
    EXPECT_TRUE(extension.isEnabled());
    extension.setEnabled(false);
    EXPECT_FALSE(extension.isEnabled());
}

TEST_F(RayTracingSceneExtensionTest, DisabledSceneUpdateBuildsNothing)
{
    addInstance();
    RayTracingSceneExtension extension{};

    extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
    EXPECT_EQ(extension.getSceneManager(), nullptr);
    EXPECT_FALSE(extension.isTlasReady());
}

TEST_F(RayTracingSceneExtensionTest, EnabledSceneUpdateOnAnEmptySceneBuildsNothing)
{
    RayTracingSceneExtension extension{};
    extension.setEnabled(true);

    extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
    EXPECT_EQ(extension.getSceneManager(), nullptr);
    EXPECT_FALSE(extension.isTlasReady());
}

TEST_F(RayTracingSceneExtensionTest, EnabledSceneUpdateCreatesTheManagerOnce)
{
    addInstance();
    RayTracingSceneExtension extension{};
    extension.setEnabled(true);

    extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
    const RayTracingSceneManager* const manager = extension.getSceneManager();
    ASSERT_NE(manager, nullptr);
    // No ray tracing on the null RHI: the sync fails, so the TLAS is not ready.
    EXPECT_FALSE(extension.isTlasReady());
    EXPECT_EQ(extension.getTlasBindlessIndex(), RayTracingSceneExtension::kInvalidBindlessIndex);
    EXPECT_EQ(extension.getHitInstanceBuffer(), manager->getHitInstanceBuffer());

    extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
    EXPECT_EQ(extension.getSceneManager(), manager);
}

TEST_F(RayTracingSceneExtensionTest, ReleaseDestroysTheManager)
{
    addInstance();
    RayTracingSceneExtension extension{};
    extension.setEnabled(true);
    extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
    ASSERT_NE(extension.getSceneManager(), nullptr);

    extension.release();
    EXPECT_EQ(extension.getSceneManager(), nullptr);
    EXPECT_FALSE(extension.isTlasReady());
    EXPECT_TRUE(extension.isEnabled());   // Enable is per-frame view state, not GPU state.
}

TEST_F(RayTracingSceneExtensionTest, ClusterRayTracingFollowsThePoolAndBuildsNothingWithoutRayTracing)
{
    RayTracingSceneExtension extension{};
    EXPECT_EQ(extension.getClusterRayTracing().getGeometryPool(), nullptr);
    extension.setGeometryPool(&m_resources->getGeometryPool());
    EXPECT_EQ(extension.getClusterRayTracing().getGeometryPool(), &m_resources->getGeometryPool());

    addInstance();
    ClusterRayTracingView view{};
    view.projScale = 1000.0f;
    extension.setClusterRayTracingFrame(view, gp::rdg::RDGComputeShader{});
    extension.setEnabled(true);
    extension.onSceneUpdate(m_scene, *m_resources, m_gpuScene);
    EXPECT_EQ(extension.getClusterRayTracing().getStats().readyMeshCount, 0u);   // Null RHI: no ray tracing.

    extension.release();
    EXPECT_EQ(extension.getClusterRayTracing().getGeometryPool(), &m_resources->getGeometryPool());
    extension.setGeometryPool(nullptr);
    EXPECT_EQ(extension.getClusterRayTracing().getGeometryPool(), nullptr);
}

}   // namespace gp::renderer::tests
