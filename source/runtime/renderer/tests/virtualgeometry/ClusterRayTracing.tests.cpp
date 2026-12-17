// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterRayTracing.hpp"
#include "../support/ComputeTestBuffers.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/RHIGlobals.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "execution/RDGHost.hpp"
#include "geometry/ClusterDag.hpp"
#include "memory/Memory.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/GeometryPool.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RayTracingSceneManager.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "sync/TransitionDesc.hpp"
#include "views/ViewDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief DAG cluster record of the CPU LOD table.
GpuMeshDagCluster
    makeCluster(const Float32 selfError, const Float32 parentError, const UInt16 section, const UInt8 tris)
{
    GpuMeshDagCluster cluster{};
    cluster.selfError = selfError;
    cluster.parentError = parentError;
    cluster.lod0Section = section;
    cluster.triangleCount = tris;
    return cluster;
}

/// @brief One-triangle LOD 0 with a two-level Cluster DAG: a leaf (`0 1 2`, error band `[0, 1)`) and its
///        simplification (`2 1 0`, band `[1, inf)`), so a readback tells the two cuts apart.
struct DagTriangleMesh
{
    Float32 positions[9]{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
    UInt8 tangentFrames[3u * 8u]{};
    UInt8 uv0[3u * 4u]{};
    UInt32 indices[3]{ 0u, 1u, 2u };
    rendercore::MeshLod lod{};
    rendercore::MeshSection section{};
    rendercore::ClusterHierarchyNode nodes[2]{};
    rendercore::ClusterGroup groups[2]{};
    rendercore::Meshlet clusters[2]{};
    rendercore::MeshletBounds bounds[2]{};
    UInt32 sourceGroups[2]{ kClusterDagLeafSourceGroup, 0u };
    UInt32 clusterVertices[6]{ 0u, 1u, 2u, 0u, 1u, 2u };
    UInt8 clusterTriangles[8]{ 0u, 1u, 2u, 0u, 2u, 1u, 0u, 0u };
    MeshUploadDesc desc{};

    DagTriangleMesh() noexcept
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
            gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(positions), sizeof(positions));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
            gp::ConstVectorView<UInt8>(tangentFrames, sizeof(tangentFrames));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
            gp::ConstVectorView<UInt8>(uv0, sizeof(uv0));
        desc.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));

        nodes[0].childOffset = 1u;
        nodes[0].childCount = 1u;
        nodes[1].childOffset = 0u;
        nodes[1].childCount = 2u;
        nodes[1].flags = rendercore::ClusterHierarchyNodeFlags::Leaf;
        groups[0].firstCluster = 0u;
        groups[0].clusterCount = 1u;
        groups[0].parentError = 1.0f;
        groups[1].firstCluster = 1u;
        groups[1].clusterCount = 1u;
        clusters[0].vertexCount = 3u;
        clusters[0].triangleCount = 1u;
        clusters[1].vertexOffset = 3u;
        clusters[1].triangleOffset = 4u;
        clusters[1].vertexCount = 3u;
        clusters[1].triangleCount = 1u;
        desc.dagHeader.nodeCount = 2u;
        desc.dagHeader.groupCount = 2u;
        desc.dagHeader.clusterCount = 2u;
        desc.dagHeader.rootGroupIndex = 1u;
        desc.dagNodes = gp::ConstVectorView<rendercore::ClusterHierarchyNode>(nodes, 2u);
        desc.dagGroups = gp::ConstVectorView<rendercore::ClusterGroup>(groups, 2u);
        desc.dagClusters = gp::ConstVectorView<rendercore::Meshlet>(clusters, 2u);
        desc.dagClusterBounds = gp::ConstVectorView<rendercore::MeshletBounds>(bounds, 2u);
        desc.dagClusterSourceGroups = gp::ConstVectorView<UInt32>(sourceGroups, 2u);
        desc.dagClusterVertices = gp::ConstVectorView<UInt32>(clusterVertices, 6u);
        desc.dagClusterTriangles = gp::ConstVectorView<UInt8>(clusterTriangles, 8u);
    }

    DagTriangleMesh(const DagTriangleMesh&) = delete;   // `desc` points into this object.
    DagTriangleMesh& operator=(const DagTriangleMesh&) = delete;
};

/// @brief Two-triangle quad whose LOD 0 section is cut into two leaf clusters (`0 1 2` and `0 2 3`) under one root
///        group, so the finest cut holds both and a hit on the second triangle comes from the second cluster.
struct DagQuadMesh
{
    Float32 positions[12]{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f };
    UInt8 tangentFrames[4u * 8u]{};
    UInt8 uv0[4u * 4u]{};
    UInt32 indices[6]{ 0u, 1u, 2u, 0u, 2u, 3u };
    rendercore::MeshLod lod{};
    rendercore::MeshSection section{};
    rendercore::ClusterHierarchyNode nodes[2]{};
    rendercore::ClusterGroup group{};
    rendercore::Meshlet clusters[2]{};
    rendercore::MeshletBounds bounds[2]{};
    UInt32 sourceGroups[2]{ kClusterDagLeafSourceGroup, kClusterDagLeafSourceGroup };
    UInt32 clusterVertices[6]{ 0u, 1u, 2u, 0u, 2u, 3u };
    UInt8 clusterTriangles[8]{ 0u, 1u, 2u, 0u, 0u, 1u, 2u, 0u };
    MeshUploadDesc desc{};

    DagQuadMesh() noexcept
    {
        lod.vertexCount = 4u;
        lod.indexCount = 6u;
        lod.sectionCount = 1u;
        section.indexCount = 6u;
        desc.layout.vertexCount = 4u;
        desc.layout.indexCount = 6u;
        desc.layout.lodCount = 1u;
        desc.layout.sectionCount = 1u;
        desc.layout.indexFormat = rendercore::IndexFormat::UInt32;
        desc.layout.bounds.sphereRadius = 1.0f;
        desc.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
        desc.sections = gp::ConstVectorView<rendercore::MeshSection>(&section, 1u);
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
            gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(positions), sizeof(positions));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
            gp::ConstVectorView<UInt8>(tangentFrames, sizeof(tangentFrames));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
            gp::ConstVectorView<UInt8>(uv0, sizeof(uv0));
        desc.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));

        nodes[0].childOffset = 1u;
        nodes[0].childCount = 1u;
        nodes[1].childOffset = 0u;
        nodes[1].childCount = 1u;
        nodes[1].flags = rendercore::ClusterHierarchyNodeFlags::Leaf;
        group.firstCluster = 0u;
        group.clusterCount = 2u;
        clusters[0].vertexCount = 3u;
        clusters[0].triangleCount = 1u;
        clusters[1].vertexOffset = 3u;
        clusters[1].triangleOffset = 4u;
        clusters[1].vertexCount = 3u;
        clusters[1].triangleCount = 1u;
        desc.dagHeader.nodeCount = 2u;
        desc.dagHeader.groupCount = 1u;
        desc.dagHeader.clusterCount = 2u;
        desc.dagHeader.rootGroupIndex = 0u;
        desc.dagNodes = gp::ConstVectorView<rendercore::ClusterHierarchyNode>(nodes, 2u);
        desc.dagGroups = gp::ConstVectorView<rendercore::ClusterGroup>(&group, 1u);
        desc.dagClusters = gp::ConstVectorView<rendercore::Meshlet>(clusters, 2u);
        desc.dagClusterBounds = gp::ConstVectorView<rendercore::MeshletBounds>(bounds, 2u);
        desc.dagClusterSourceGroups = gp::ConstVectorView<UInt32>(sourceGroups, 2u);
        desc.dagClusterVertices = gp::ConstVectorView<UInt32>(clusterVertices, 6u);
        desc.dagClusterTriangles = gp::ConstVectorView<UInt8>(clusterTriangles, 8u);
    }

    DagQuadMesh(const DagQuadMesh&) = delete;   // `desc` points into this object.
    DagQuadMesh& operator=(const DagQuadMesh&) = delete;
};

/// @brief Mirrors `RayHitFetchProbe.hlsl`'s `$Globals` (128 bytes).
struct RayHitProbeParamsGpu
{
    UInt64 poolAddresses[12]{};
    Float32 rayOrigin[3]{};
    UInt32 tlasIndex{ 0xFFFFFFFFu };
    Float32 rayDir[3]{};
    UInt32 samplerIndex{ 0xFFFFFFFFu };
};

static_assert(sizeof(RayHitProbeParamsGpu) == 128u);

/// @brief Mirrors `RayHitFetchProbe.hlsl`'s output record (64 bytes).
struct RayHitProbeOutputGpu
{
    UInt32 hit{ 0u };
    UInt32 instanceId{ 0xFFFFFFFFu };
    UInt32 primitiveId{ 0xFFFFFFFFu };
    Float32 tHit{ 0.0f };
    Float32 rest[12]{};
};

static_assert(sizeof(RayHitProbeOutputGpu) == 64u);

/// @brief Pool with the arenas the mesh and its cuts need.
GeometryPoolDesc makeDagPoolDesc()
{
    GeometryPoolDesc desc{};
    desc.capacities[static_cast<UInt32>(GeometryArena::Position)] = 64u;
    desc.capacities[static_cast<UInt32>(GeometryArena::TangentFrame)] = 64u;
    desc.capacities[static_cast<UInt32>(GeometryArena::UV0)] = 64u;
    desc.capacities[static_cast<UInt32>(GeometryArena::Index32)] = 256u;
    desc.capacities[static_cast<UInt32>(GeometryArena::Meshlet)] = 8u;
    desc.capacities[static_cast<UInt32>(GeometryArena::MeshletVertex)] = 128u;
    desc.capacities[static_cast<UInt32>(GeometryArena::MeshletTriangle)] = 128u;
    desc.capacities[static_cast<UInt32>(GeometryArena::ClusterNode)] = 8u;
    desc.capacities[static_cast<UInt32>(GeometryArena::ClusterGroup)] = 8u;
    desc.maxAllocations = 16u;
    return desc;
}

/// @brief View 1000 px tall per unit tangent, with a one-pixel threshold, `distance` units in front of the origin.
ClusterRayTracingView makeView(const Float32 distance)
{
    ClusterRayTracingView view{};
    view.cameraPosition[2] = distance;
    view.projScale = 1000.0f;
    view.pixelThreshold = 1.0f;
    return view;
}

/// @brief Reads `count` words at `firstWord` of a buffer resting in `restAccess`.
[[nodiscard]] bool readWords(
    rhi::resource::Buffer* const buffer,
    const rhi::sync::ResourceAccess restAccess,
    const UInt32 firstWord,
    const UInt32 count,
    UInt32* const outWords
)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    cmdList.transition(rhi::sync::TransitionInfo(buffer, restAccess, rhi::sync::ResourceAccess::CopySrc));
    gp::Vector<UInt32> words{};
    words.resize(firstWord + count);
    const bool isRead = readComputeTestBuffer(buffer, words.data(), (firstWord + count) * 4u);
    cmdList.transition(rhi::sync::TransitionInfo(buffer, rhi::sync::ResourceAccess::CopySrc, restAccess));
    for (UInt32 i = 0u; isRead && i < count; ++i)
    {
        outWords[i] = words[firstWord + i];
    }
    return isRead;
}

/// @brief Vulkan host running the stream-out shader against a manager's pool.
/// @details Parameter: true builds the cuts with hardware cluster operations (skipped without them), false from the
///          streamed triangles.
class ClusterRayTracingGpuTest : public ::testing::TestWithParam<bool>
{
protected:
    virtual void SetUp() override
    {
        if (!m_rhi.initialize(kVulkanRHIModuleName))
        {
            GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
        }
        if (!rhi::getRHIGlobals().rayTracing.supported)
        {
            GTEST_SKIP() << "Hardware ray tracing unavailable on this host.";
        }
        if (GetParam() && !rhi::getRHIGlobals().rayTracing.supportsClusterOps)
        {
            GTEST_SKIP() << "Hardware cluster operations unavailable on this host.";
        }
        gp::shaderc::ShaderCompileResult compiled{};
        ASSERT_TRUE(compileTestShaderResult(
            "virtualgeometry/ClusterStreamOut.hlsl",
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

        m_resources = gp::makeUnique<GpuResourceManager>(makeDagPoolDesc());
        m_mesh = m_resources->createMesh(m_triangle.desc);
        ASSERT_TRUE(m_mesh.isValid());
        RenderInstanceDesc instance{};
        instance.mesh = m_mesh;
        static_cast<void>(m_scene.addInstance(instance));
        m_cuts.setGeometryPool(&m_resources->getGeometryPool());
    }

    virtual void TearDown() override
    {
        rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        m_cuts.setGeometryPool(nullptr);
        m_gpuScene.release();
        m_resources.reset();
        m_host.shutdown();
    }

    /// @brief Picks the cut for a camera `distance` away and runs one frame of its passes.
    /// @return Rebuilds the frame ran.
    UInt32 runFrame(const Float32 distance)
    {
        return runFrame(m_scene, distance);
    }

    /// @brief Same as `runFrame(distance)` for another scene over the fixture's resources.
    /// @return Rebuilds the frame ran.
    UInt32 runFrame(const RenderScene& scene, const Float32 distance)
    {
        m_cuts.beginFrame();
        ClusterRayTracingSettings settings{};
        settings.useClusterOps = GetParam();
        const UInt32 queued = m_cuts.updateCuts(scene, *m_resources, makeView(distance), settings);
        const GeometryPool& pool = m_resources->getGeometryPool();
        rdg::RDGBuilder& builder = m_host.beginFrame();
        const rhi::sync::ResourceAccess rest = rhi::sync::ResourceAccess::SRVGraphicsNonPixel;
        ClusterRayTracingPassInputs inputs{};
        inputs.meshlets = builder.importExternalBuffer("Meshlets", pool.getBuffer(GeometryArena::Meshlet), rest, rest);
        inputs.meshletVertices =
            builder.importExternalBuffer("MeshletVertices", pool.getBuffer(GeometryArena::MeshletVertex), rest, rest);
        inputs.meshletTriangles = builder.importExternalBuffer(
            "MeshletTriangles", pool.getBuffer(GeometryArena::MeshletTriangle), rest, rest
        );
        inputs.positions =
            builder.importExternalBuffer("Positions", pool.getBuffer(GeometryArena::Position), rest, rest);
        inputs.meshletCapacity = static_cast<UInt32>(
            pool.getBuffer(GeometryArena::Meshlet)->getSize() / GeometryPool::getArenaStride(GeometryArena::Meshlet)
        );
        const bool hasPasses = m_cuts.addPasses(builder, m_shader, inputs);
        EXPECT_EQ(hasPasses, queued != 0u);
        EXPECT_TRUE(m_host.endFrame(nullptr, false));
        rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        m_cuts.beginFrame();
        return queued;
    }

    /// @brief Reads the three cut indices and the aux record of the mesh's ready cut.
    void expectCut(const UInt32 i0, const UInt32 i1, const UInt32 i2, const UInt32 localCluster)
    {
        const GpuMesh& mesh = m_resources->getMesh(m_mesh);
        const ClusterRayTracingMeshBlas* const cut = m_cuts.findMeshBlas(m_mesh, mesh.dagClusterOffset);
        ASSERT_NE(cut, nullptr);
        EXPECT_EQ(cut->triangleCount, 1u);
        EXPECT_NE(cut->deviceAddress, 0u);
        UInt32 words[3]{};
        ASSERT_TRUE(readWords(
            m_resources->getGeometryPool().getBuffer(GeometryArena::Index32),
            rhi::sync::ResourceAccess::VertexOrIndexBuffer,
            cut->indexRange.offset,
            3u,
            words
        ));
        EXPECT_EQ(words[0], i0);
        EXPECT_EQ(words[1], i1);
        EXPECT_EQ(words[2], i2);
        UInt32 aux = 0u;
        ASSERT_TRUE(readWords(
            m_cuts.getAuxBuffer(),
            rhi::sync::ResourceAccess::SRVCompute,
            rendercore::getClusterRayTracingAuxSlot(cut->indexRange.offset),
            1u,
            &aux
        ));
        EXPECT_EQ(aux, rendercore::packClusterRayTracingAux(mesh.dagClusterOffset + localCluster, 0u));
    }

    ValidationRHIScope m_rhi{};
    rdg::RDGHost m_host{};
    rdg::RDGComputeShader m_shader{};
    DagTriangleMesh m_triangle{};
    gp::UniquePtr<GpuResourceManager> m_resources{};
    MeshHandle m_mesh{};
    RenderScene m_scene{};
    GpuScene m_gpuScene{};
    ClusterRayTracing m_cuts{};
};

}   // namespace

TEST(ClusterRayTracingErrorTest, InvertsTheProjectedErrorAndClampsTheDistance)
{
    const ClusterRayTracingView view = makeView(0.0f);
    EXPECT_FLOAT_EQ(computeClusterRayTracingError(view, 0.0f, 10.0f, 1.0f), 0.01f);
    EXPECT_FLOAT_EQ(computeClusterRayTracingError(view, 1.0f, 10.0f, 1.0f), 0.02f);    // Bias 1: twice coarser.
    EXPECT_FLOAT_EQ(computeClusterRayTracingError(view, 0.0f, 10.0f, 2.0f), 0.005f);   // Scaled-up mesh: finer.
    EXPECT_FLOAT_EQ(computeClusterRayTracingError(view, 0.0f, -3.0f, 1.0f), 0.05f / 1000.0f);   // Inside the sphere.
}

TEST(ClusterRayTracingErrorTest, NoProjectionOrScaleMeansTheFinestCut)
{
    ClusterRayTracingView view = makeView(0.0f);
    EXPECT_FLOAT_EQ(computeClusterRayTracingError(view, 0.0f, 10.0f, 0.0f), 0.0f);
    view.projScale = 0.0f;
    EXPECT_FLOAT_EQ(computeClusterRayTracingError(view, 0.0f, 10.0f, 1.0f), 0.0f);
}

TEST(ClusterRayTracingRebuildTest, RebuildsOnlyOutsideTheToleranceBand)
{
    EXPECT_TRUE(needsClusterRayTracingRebuild(-1.0f, 1.0f, 0.5f));   // No cut yet.
    EXPECT_FALSE(needsClusterRayTracingRebuild(1.0f, 1.0f, 0.5f));
    EXPECT_FALSE(needsClusterRayTracingRebuild(1.0f, 1.4f, 0.5f));
    EXPECT_FALSE(needsClusterRayTracingRebuild(1.0f, 0.6f, 0.5f));
    EXPECT_TRUE(needsClusterRayTracingRebuild(1.0f, 1.6f, 0.5f));
    EXPECT_TRUE(needsClusterRayTracingRebuild(1.0f, 0.4f, 0.5f));
    EXPECT_TRUE(needsClusterRayTracingRebuild(0.0f, 0.001f, 0.5f));   // A finest cut rebuilds once the camera moves.
}

TEST(ClusterRayTracingCutTest, PicksEachClusterWhoseErrorBandHoldsTheError)
{
    // Leaves [0, 1) and their parents [1, 4) in two sections, then a root [4, inf).
    const GpuMeshDagCluster clusters[6] = {
        makeCluster(0.0f, 1.0f, 0u, 10u), makeCluster(0.0f, 1.0f, 1u, 20u), makeCluster(0.0f, 1.0f, 0u, 30u),
        makeCluster(1.0f, 4.0f, 0u, 5u),  makeCluster(1.0f, 4.0f, 1u, 7u),  makeCluster(4.0f, 1e30f, 1u, 3u),
    };
    const gp::ConstVectorView<GpuMeshDagCluster> view(clusters, 6u);
    ClusterRayTracingCut cut{};

    selectClusterRayTracingCut(view, 0.5f, 2u, cut);
    ASSERT_EQ(cut.clusters.size(), 3u);
    EXPECT_EQ(cut.clusters[0], 0u);   // Section 0 first, in cluster order.
    EXPECT_EQ(cut.clusters[1], 2u);
    EXPECT_EQ(cut.clusters[2], 1u);
    EXPECT_EQ(cut.sectionFirstTriangle[0], 0u);
    EXPECT_EQ(cut.sectionTriangleCount[0], 40u);
    EXPECT_EQ(cut.sectionFirstTriangle[1], 40u);
    EXPECT_EQ(cut.sectionTriangleCount[1], 20u);
    EXPECT_EQ(cut.triangleCount, 60u);

    selectClusterRayTracingCut(view, 1.0f, 2u, cut);   // The band is half-open: error 1 is the parents'.
    ASSERT_EQ(cut.clusters.size(), 2u);
    EXPECT_EQ(cut.clusters[0], 3u);
    EXPECT_EQ(cut.clusters[1], 4u);
    EXPECT_EQ(cut.triangleCount, 12u);

    selectClusterRayTracingCut(view, 100.0f, 2u, cut);
    ASSERT_EQ(cut.clusters.size(), 1u);
    EXPECT_EQ(cut.clusters[0], 5u);
    EXPECT_EQ(cut.sectionTriangleCount[0], 0u);   // An empty section keeps its slot.
    EXPECT_EQ(cut.sectionFirstTriangle[1], 0u);
}

TEST(ClusterRayTracingCutTest, DropsEmptyClustersAndUnknownSections)
{
    const GpuMeshDagCluster clusters[3] = {
        makeCluster(0.0f, 1.0f, 0u, 0u),
        makeCluster(0.0f, 1.0f, 3u, 9u),
        makeCluster(0.0f, 1.0f, 0u, 2u),
    };
    ClusterRayTracingCut cut{};
    selectClusterRayTracingCut(gp::ConstVectorView<GpuMeshDagCluster>(clusters, 3u), 0.0f, 1u, cut);
    ASSERT_EQ(cut.clusters.size(), 1u);
    EXPECT_EQ(cut.clusters[0], 2u);
    EXPECT_EQ(cut.triangleCount, 2u);
}

TEST(ClusterRayTracingTest, WithoutAPoolOrRayTracingNothingIsQueued)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));
    {
        DagTriangleMesh triangle{};
        GpuResourceManager resources(makeDagPoolDesc());
        RenderInstanceDesc instance{};
        instance.mesh = resources.createMesh(triangle.desc);
        ASSERT_TRUE(instance.mesh.isValid());
        RenderScene scene{};
        static_cast<void>(scene.addInstance(instance));

        ClusterRayTracing cuts{};
        EXPECT_EQ(cuts.updateCuts(scene, resources, makeView(10.0f), ClusterRayTracingSettings{}), 0u);
        cuts.setGeometryPool(&resources.getGeometryPool());
        EXPECT_EQ(cuts.getGeometryPool(), &resources.getGeometryPool());
        EXPECT_EQ(cuts.updateCuts(scene, resources, makeView(10.0f), ClusterRayTracingSettings{}), 0u);   // Null RHI.
        cuts.beginFrame();
        EXPECT_EQ(cuts.findMeshBlas(instance.mesh, resources.getMesh(instance.mesh).dagClusterOffset), nullptr);
        EXPECT_EQ(cuts.getStats().readyMeshCount, 0u);
        EXPECT_EQ(cuts.getAuxBuffer(), nullptr);
        cuts.setGeometryPool(nullptr);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_P(ClusterRayTracingGpuTest, StreamsOutTheCutAndRebuildsItWhenTheCameraMoves)
{
    // 10 units away the wanted error (~0.009) is in the leaf's band.
    ASSERT_EQ(runFrame(10.0f), 1u);
    expectCut(0u, 1u, 2u, 0u);
    const ClusterRayTracingStats near = m_cuts.getStats();
    EXPECT_EQ(near.readyMeshCount, 1u);
    EXPECT_EQ(near.builtMeshesLastFrame, 1u);
    EXPECT_EQ(near.builtPrimitivesLastFrame, 1u);
    EXPECT_EQ(near.residentPrimitives, 1u);
    EXPECT_GT(near.blasBytes, 0u);
    EXPECT_EQ(near.clusterOpsMeshCount, GetParam() ? 1u : 0u);

    // Inside the tolerance band nothing is rebuilt.
    EXPECT_EQ(runFrame(11.0f), 0u);

    // 3000 units away the error (~3) selects the parent: the cut is rebuilt with its reversed winding.
    ASSERT_EQ(runFrame(3000.0f), 1u);
    expectCut(2u, 1u, 0u, 1u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_P(ClusterRayTracingGpuTest, TheTlasTracesTheReadyCutThroughItsIndexRange)
{
    ASSERT_EQ(runFrame(10.0f), 1u);
    m_gpuScene.sync(m_scene, *m_resources);
    const GpuMesh& mesh = m_resources->getMesh(m_mesh);
    const ClusterRayTracingMeshBlas* const cut = m_cuts.findMeshBlas(m_mesh, mesh.dagClusterOffset);
    ASSERT_NE(cut, nullptr);

    RayTracingSceneManager rtScene{};
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    ASSERT_TRUE(rtScene.syncFromScene(m_scene, m_gpuScene, *m_resources, cmdList, &m_cuts));
    ASSERT_EQ(rtScene.getCpuInstances().size(), 1u);
    EXPECT_EQ(rtScene.getCpuInstances()[0].accelerationStructureReference, cut->deviceAddress);
    ASSERT_GE(rtScene.getHitInstances().size(), 1u);
    EXPECT_EQ(rtScene.getHitInstances()[0].firstIndex, cut->indexRange.offset);
    EXPECT_EQ(rtScene.getHitInstances()[0].indexCount, 3u);

    // Without the cuts the same instance traces its fallback-LOD BLAS again (a full TLAS build, not a refit).
    ASSERT_TRUE(rtScene.syncFromScene(m_scene, m_gpuScene, *m_resources, cmdList));
    EXPECT_NE(rtScene.getCpuInstances()[0].accelerationStructureReference, cut->deviceAddress);
    cmdList.blockUntilGPUIdle(true);
    rtScene.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_P(ClusterRayTracingGpuTest, RayQueriesDecodeTheCutTriangleOfEveryCluster)
{
    DagQuadMesh quad{};
    const MeshHandle quadMesh = m_resources->createMesh(quad.desc);
    ASSERT_TRUE(quadMesh.isValid());
    RenderScene scene{};
    RenderInstanceDesc instance{};
    instance.mesh = quadMesh;
    ASSERT_TRUE(scene.addInstance(instance).isValid());
    ASSERT_EQ(runFrame(scene, 10.0f), 1u);
    const ClusterRayTracingMeshBlas* const cut =
        m_cuts.findMeshBlas(quadMesh, m_resources->getMesh(quadMesh).dagClusterOffset);
    ASSERT_NE(cut, nullptr);
    ASSERT_EQ(cut->triangleCount, 2u);
    EXPECT_EQ(m_cuts.getStats().clusterOpsMeshCount, GetParam() ? 1u : 0u);

    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());
    gpuScene.sync(scene, *m_resources);
    RayTracingSceneManager rtScene{};
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    ASSERT_TRUE(rtScene.syncFromScene(scene, gpuScene, *m_resources, cmdList, &m_cuts));
    ASSERT_EQ(rtScene.getCpuInstances()[0].accelerationStructureReference, cut->deviceAddress);

    // The probe reads the hit instance, its transform and its material, like the ray tracing passes.
    const auto createTable = [&cmdList](
                                 const char* const name, const void* const data, const UInt32 stride, const UInt32 count
                             ) -> rhi::resource::BufferRef
    {
        rhi::resource::BufferCreateDesc desc =
            rhi::resource::BufferCreateDesc::createStructured(name, stride * count, stride);
        desc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
        desc.initialState = rhi::sync::ResourceAccess::SRVCompute;
        rhi::resource::BufferRef buffer = cmdList.createBuffer(desc);
        void* const dst =
            cmdList.lockBuffer(buffer.get(), 0u, stride * count, rhi::resource::ResourceLockMode::WriteOnly);
        gp::memory::copyMemory(dst, data, stride * count);
        cmdList.unlockBuffer(buffer.get());
        return buffer;
    };
    const auto createSrv = [&cmdList](
                               rhi::resource::Buffer* const buffer, const UInt32 stride, const UInt32 count
                           ) -> rhi::view::ShaderResourceViewRef
    {
        return cmdList.createShaderResourceView(
            buffer,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };
    const rendercore::PackedTransform3x4 transform = gpuScene.getInstance(0u).worldFromLocal;
    gp::Vector<GpuMaterial> materials(gp::math::max(gpuScene.getMaterialCount(), 1u));
    gpuScene.writeMaterialTable(materials.data());
    const rhi::resource::BufferRef instances =
        createTable("ProbeInstances", rtScene.getHitInstances().data(), sizeof(GpuSceneInstanceData), 1u);
    const rhi::resource::BufferRef transforms =
        createTable("ProbeTransforms", &transform, sizeof(rendercore::PackedTransform3x4), 1u);
    const UInt32 materialCount = static_cast<UInt32>(materials.size());
    const rhi::resource::BufferRef materialTable =
        createTable("ProbeMaterials", materials.data(), sizeof(GpuMaterial), materialCount);
    const rhi::view::ShaderResourceViewRef instanceSrv = createSrv(instances.get(), sizeof(GpuSceneInstanceData), 1u);
    const rhi::view::ShaderResourceViewRef transformSrv =
        createSrv(transforms.get(), sizeof(rendercore::PackedTransform3x4), 1u);
    const rhi::view::ShaderResourceViewRef materialSrv =
        createSrv(materialTable.get(), sizeof(GpuMaterial), materialCount);
    rhi::resource::BufferCreateDesc outDesc = rhi::resource::BufferCreateDesc::createStructured(
        "ProbeOut", sizeof(RayHitProbeOutputGpu), sizeof(RayHitProbeOutputGpu)
    );
    outDesc.usage |=
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    outDesc.initialState = rhi::sync::ResourceAccess::UAVCompute;
    const rhi::resource::BufferRef out = cmdList.createBuffer(outDesc);
    const rhi::view::UnorderedAccessViewRef outUav = cmdList.createUnorderedAccessView(
        out.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(RayHitProbeOutputGpu))
            .setNumElements(1u)
            .asViewDesc()
    );

    // Compiled like the hosts compile the shipped ray query shaders: with the device macro of this RHI.
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    const rhi::shader::ComputeShaderRef probe = rhi->createComputeShader(
        compileTestShader(
            "/Engine/RendererTests/pathtracing/RayHitFetchProbe.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            gp::shaderc::ShaderModel::SM_6_6
        ),
        rhi::shader::ShaderHash{}
    );
    ASSERT_TRUE(probe.isValid());
    const rhi::pipeline::ComputePipelineStateRef probePso = rhi->createComputePipelineState(probe.get());
    ASSERT_TRUE(probePso.isValid());

    RayHitProbeParamsGpu params{};
    for (UInt32 arena = 0u; arena < 12u; ++arena)
    {
        params.poolAddresses[arena] =
            m_resources->getGeometryPool().getBufferDeviceAddress(static_cast<GeometryArena>(arena));
    }
    params.tlasIndex = rtScene.getTlasBindlessIndex();
    params.rayDir[2] = 1.0f;

    // Below the diagonal is the first cluster's triangle, above it the second's: on a cluster BLAS both report
    // `PrimitiveIndex() == 0`, so only the CLAS id tells them apart.
    const Float32 probeX[2] = { 0.75f, 0.25f };
    const Float32 probeY[2] = { 0.25f, 0.75f };
    for (UInt32 triangle = 0u; triangle < 2u; ++triangle)
    {
        params.rayOrigin[0] = probeX[triangle];
        params.rayOrigin[1] = probeY[triangle];
        params.rayOrigin[2] = -1.0f;
        cmdList.setComputePipelineState(probePso.get());
        rhi::shader::BatchedShaderParameters& batched = cmdList.getScratchShaderParameters();
        batched.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(params)), &params);
        batched.setShaderResourceViewParameter(1u, instanceSrv.get());
        batched.setShaderResourceViewParameter(2u, transformSrv.get());
        batched.setShaderResourceViewParameter(3u, materialSrv.get());
        batched.setUAVParameter(4u, outUav.get());
        cmdList.setBatchedShaderParameters(probe.get(), batched);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
        cmdList.transition(
            rhi::sync::TransitionInfo(
                out.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            )
        );
        cmdList.immediateFlush(rhi::command::ImmediateFlushType::FlushRHIThreadFlushResources);
        RayHitProbeOutputGpu hit{};
        const void* const mapped =
            cmdList.lockBuffer(out.get(), 0u, sizeof(hit), rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(&hit, mapped, sizeof(hit));
        cmdList.unlockBuffer(out.get());
        cmdList.transition(
            rhi::sync::TransitionInfo(
                out.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            )
        );
        EXPECT_EQ(hit.hit, 1u) << "triangle " << triangle;
        EXPECT_EQ(hit.instanceId, 0u) << "triangle " << triangle;
        EXPECT_EQ(hit.primitiveId, triangle) << "triangle " << triangle;
        EXPECT_NEAR(hit.tHit, 1.0f, 1e-3f) << "triangle " << triangle;
    }

    cmdList.blockUntilGPUIdle(true);
    rtScene.release();
    gpuScene.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

// `/0`: triangle BLAS, `/1`: hardware cluster operations.
INSTANTIATE_TEST_SUITE_P(BuildPaths, ClusterRayTracingGpuTest, ::testing::Values(false, true));

}   // namespace gp::renderer::tests
