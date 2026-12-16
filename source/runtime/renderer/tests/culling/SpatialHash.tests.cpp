// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"   // IWYU pragma: keep
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/BitArray.hpp"
#include "containers/arrays/Vector.hpp"
#include "culling/CullingTypes.hpp"
#include "culling/CullingViewParams.hpp"
#include "culling/spatialhash/SceneCullingExtension.hpp"   // IWYU pragma: keep
#include "culling/spatialhash/SpatialHashGrid.hpp"
#include "culling/spatialhash/SpatialHashTypes.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "execution/RDGHost.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "memory/Memory.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/BufferDesc.hpp"            // IWYU pragma: keep
#include "resources/RDGResourceResolver.hpp"   // IWYU pragma: keep
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "views/ViewDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

struct alignas(16) TestSpatialHashCullGlobals
{
    UInt32 spatialHashParams[4]{};
};

GP_BEGIN_SHADER_PARAMS(TestSpatialHashCullParams)
GP_CONSTANTS(TestSpatialHashCullGlobals, globals)
GP_SRV_BUFFER(gCullingVolumes)
GP_SRV_BUFFER(gCellBlocks)
GP_SRV_BUFFER(gCellHeaders)
GP_SRV_BUFFER(gCellItemChunks)
GP_SRV_BUFFER(gInstanceIdList)
GP_SRV_BUFFER(gUnhashedInstances)
GP_UAV_BUFFER(gOutCandidateInstances)
GP_UAV_BUFFER(gOutCandidateCount)
GP_UAV_BUFFER(gOutCandidateMask)
GP_END_SHADER_PARAMS()

struct alignas(16) TestDagSeedCullGlobals
{
    UInt32 seedParams[4]{};
};

GP_BEGIN_SHADER_PARAMS(TestDagSeedCullParams)
GP_CONSTANTS(TestDagSeedCullGlobals, globals)
GP_SRV_BUFFER(gDagInstances)
GP_SRV_BUFFER(gCandidateMask)
GP_UAV_BUFFER(gOutDagInstances)
GP_UAV_BUFFER(gDagInstanceArgs)
GP_END_SHADER_PARAMS()

[[nodiscard]] gp::rhi::view::ViewDesc makeTestBufferSRV(const UInt32 stride, const UInt32 count) noexcept
{
    return gp::rhi::view::ViewDesc::createBufferSRV()
        .setType(gp::rhi::view::BufferViewType::Structured)
        .setStride(stride)
        .setNumElements(count)
        .asViewDesc();
}

[[nodiscard]] gp::rhi::view::ViewDesc makeTestBufferUAV(const UInt32 stride, const UInt32 count) noexcept
{
    return gp::rhi::view::ViewDesc::createBufferUAV()
        .setType(gp::rhi::view::BufferViewType::Structured)
        .setStride(stride)
        .setNumElements(count)
        .asViewDesc();
}

[[nodiscard]] gp::rhi::resource::BufferRef createAndUploadTestBuffer(
    const char* const name, const void* const data, const UInt32 stride, const UInt32 count
) noexcept
{
    const UInt32 safeCount = gp::math::max(count, 1u);
    const UInt32 byteSize = safeCount * stride;
    gp::rhi::resource::BufferCreateDesc desc = gp::rhi::resource::BufferCreateDesc::create(
        name,
        byteSize,
        stride,
        gp::rhi::resource::BufferUsageFlags::Static | gp::rhi::resource::BufferUsageFlags::ShaderResource |
            gp::rhi::resource::BufferUsageFlags::StructuredBuffer |
            gp::rhi::resource::BufferUsageFlags::KeepCPUAccessible
    );
    desc.initialState = gp::rhi::sync::ResourceAccess::SRVCompute;
    gp::rhi::resource::BufferRef buf = gp::rhi::command::getImmediateCommandList().createBuffer(desc);
    if (buf.isValid() && data != nullptr && count > 0u)
    {
        void* const mapped = gp::rhi::command::getImmediateCommandList().lockBuffer(
            buf.get(), 0u, static_cast<UInt32>(count * stride), gp::rhi::resource::ResourceLockMode::WriteOnly
        );
        if (mapped != nullptr)
        {
            gp::memory::copyMemory(mapped, data, static_cast<USize>(count) * stride);
            gp::rhi::command::getImmediateCommandList().unlockBuffer(buf.get());
        }
    }
    return buf;
}

/// Creates a zero-filled UAV buffer the test reads back.
[[nodiscard]] gp::rhi::resource::BufferRef
    createZeroedReadbackBuffer(const char* const name, const UInt32 stride, const UInt32 count) noexcept
{
    gp::rhi::resource::BufferCreateDesc desc = gp::rhi::resource::BufferCreateDesc::create(
        name,
        count * stride,
        stride,
        gp::rhi::resource::BufferUsageFlags::Static | gp::rhi::resource::BufferUsageFlags::UnorderedAccess |
            gp::rhi::resource::BufferUsageFlags::ShaderResource |
            gp::rhi::resource::BufferUsageFlags::StructuredBuffer |
            gp::rhi::resource::BufferUsageFlags::KeepCPUAccessible
    );
    desc.initialState = gp::rhi::sync::ResourceAccess::UAVCompute;
    gp::rhi::resource::BufferRef buf = gp::rhi::command::getImmediateCommandList().createBuffer(desc);
    if (buf.isValid())
    {
        void* const mapped = gp::rhi::command::getImmediateCommandList().lockBuffer(
            buf.get(), 0u, count * stride, gp::rhi::resource::ResourceLockMode::WriteOnly
        );
        if (mapped != nullptr)
        {
            gp::memory::setMemory(mapped, 0, static_cast<USize>(count) * stride);
            gp::rhi::command::getImmediateCommandList().unlockBuffer(buf.get());
        }
    }
    return buf;
}

/// Copies `byteCount` bytes of `buf` into `outData`; returns false when the buffer cannot be mapped.
[[nodiscard]] bool
    readTestBuffer(const gp::rhi::resource::BufferRef& buf, void* const outData, const UInt32 byteCount) noexcept
{
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    const void* const mapped =
        cmdList.lockBuffer(buf.get(), 0u, byteCount, gp::rhi::resource::ResourceLockMode::ReadOnly);
    if (mapped == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(outData, mapped, byteCount);
    cmdList.unlockBuffer(buf.get());
    return true;
}

}   // namespace

TEST(SpatialHashTest, LevelFromRadiusAndLooseBoundsEncloseBoundaryStraddlingObjects)
{
    EXPECT_EQ(SpatialHashGrid::calcLevelFromRadius(0.5f), 0);
    EXPECT_EQ(SpatialHashGrid::calcLevelFromRadius(1.0f), 1);
    EXPECT_EQ(SpatialHashGrid::calcLevelFromRadius(2.0f), 2);
    EXPECT_EQ(SpatialHashGrid::calcLevelFromRadius(2.1f), 3);
    EXPECT_FLOAT_EQ(static_cast<Float32>(SpatialHashGrid::getCellSize(2)), 4.0f);
    EXPECT_FLOAT_EQ(static_cast<Float32>(SpatialHashGrid::getCellSize(3)), 8.0f);

    // Morton cell index and 64-bit coarse mask mapping (`coarseBit == morton >> 3`).
    for (UInt32 z = 0u; z < 8u; ++z)
    {
        for (UInt32 y = 0u; y < 8u; ++y)
        {
            for (UInt32 x = 0u; x < 8u; ++x)
            {
                const UInt32 morton = SpatialHashGrid::calcLocalCellMorton(x, y, z);
                EXPECT_LT(morton, 512u);
                const UInt64 mask = SpatialHashGrid::calcCoarseCellMask(x, y, z);
                EXPECT_EQ(mask, 1ull << (morton >> 3u));
            }
        }
    }

    // Loose cell and block bounds must enclose spheres centered on exact cell/block boundaries.
    SpatialHashGridDesc desc{};
    desc.minCellSize = 4.0f;
    desc.maxCellSize = 256.0f;
    SpatialHashGrid grid(desc);

    const math::Vector3F boundaryCenters[4] = {
        math::Vector3F{    0.0f,   0.0f,   0.0f },
        math::Vector3F{  31.99f, 31.99f, 31.99f },
        math::Vector3F{  -0.01f, -32.0f,  64.0f },
        math::Vector3F{ -31.99f,   0.0f, -0.01f }
    };
    const Float32 boundaryRadius = 1.95f;
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        grid.upsertInstance(i, boundaryCenters[i], boundaryRadius, SpatialHashChunkKind::Static);
    }

    // Query with tiny spheres touching the outer edge of each boundary-straddling sphere.
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        const math::Sphere probe{
            math::Vector3F{ boundaryCenters[i].x + boundaryRadius - 0.05f, boundaryCenters[i].y, boundaryCenters[i].z },
            0.1f
        };
        SpatialHashQueryResult result{};
        grid.testSphere(probe, result);

        bool found = false;
        for (const UInt32 id: result.survivingInstanceIds)
        {
            if (id == i)
            {
                found = true;
                break;
            }
        }
        EXPECT_TRUE(found);
    }
}

TEST(SpatialHashTest, StaticAndDynamicChunksSeparateAndRecycleSpans)
{
    SpatialHashGridDesc desc{};
    desc.minCellSize = 8.0f;
    desc.maxCellSize = 256.0f;
    SpatialHashGrid grid(desc);

    const math::Vector3F pos{ 1.0f, 2.0f, 3.0f };
    for (UInt32 i = 0u; i < 100u; ++i)
    {
        grid.upsertInstance(i, pos, 1.0f, SpatialHashChunkKind::Static);
    }
    for (UInt32 i = 100u; i < 170u; ++i)
    {
        grid.upsertInstance(i, pos, 1.0f, SpatialHashChunkKind::Dynamic);
    }

    SpatialHashStats stats = grid.getStats();
    EXPECT_EQ(stats.totalInstances, 170u);
    EXPECT_EQ(stats.hashedInstances, 170u);
    EXPECT_EQ(stats.activeBlockCount, 1u);
    EXPECT_EQ(stats.activeCellCount, 1u);
    EXPECT_EQ(stats.staticChunkCount, 2u);    // ceil(100 / 64) = 2
    EXPECT_EQ(stats.dynamicChunkCount, 2u);   // ceil(70 / 64) = 2

    // Removing all dynamic instances frees dynamic chunks while leaving static chunks untouched.
    for (UInt32 i = 100u; i < 170u; ++i)
    {
        grid.removeInstance(i);
    }

    stats = grid.getStats();
    EXPECT_EQ(stats.totalInstances, 100u);
    EXPECT_EQ(stats.staticChunkCount, 2u);
    EXPECT_EQ(stats.dynamicChunkCount, 0u);
    EXPECT_EQ(stats.activeBlockCount, 1u);
}

TEST(SpatialHashTest, HugeAndNonCullableInstancesRouteToUnhashedFallback)
{
    SpatialHashGridDesc desc{};
    desc.minCellSize = 4.0f;
    desc.maxCellSize = 64.0f;
    SpatialHashGrid grid(desc);

    grid.upsertInstance(0u, math::Vector3F{ 0.0f, 0.0f, 0.0f }, 1.0f, SpatialHashChunkKind::Static);
    grid.upsertInstance(1u, math::Vector3F{ 0.0f, 0.0f, 0.0f }, 500.0f, SpatialHashChunkKind::Static);   // Huge
    grid.upsertInstance(2u, math::Vector3F{ 0.0f, 0.0f, 0.0f }, 0.0f, SpatialHashChunkKind::Dynamic);    // Non-cull

    const SpatialHashStats stats = grid.getStats();
    EXPECT_EQ(stats.hashedInstances, 1u);
    EXPECT_EQ(stats.unhashedInstances, 2u);
    EXPECT_EQ(stats.activeBlockCount, 1u);

    // Query far away from hashed instance 0: only unhashed instances 1 and 2 survive.
    SpatialHashQueryResult result{};
    grid.testSphere(
        math::Sphere{
          math::Vector3F{ 5000.0f, 5000.0f, 5000.0f },
          1.0f
    },
        result
    );
    ASSERT_EQ(result.survivingInstanceIds.size(), 2u);
    EXPECT_TRUE(
        (result.survivingInstanceIds[0] == 1u && result.survivingInstanceIds[1] == 2u) ||
        (result.survivingInstanceIds[0] == 2u && result.survivingInstanceIds[1] == 1u)
    );
}

TEST(SpatialHashTest, IncrementalUpdateMovesAcrossBlocksAndPrunesEmptyBlocks)
{
    SpatialHashGridDesc desc{};
    desc.minCellSize = 4.0f;
    desc.maxCellSize = 256.0f;
    SpatialHashGrid grid(desc);

    grid.upsertInstance(7u, math::Vector3F{ 1.0f, 1.0f, 1.0f }, 1.0f, SpatialHashChunkKind::Dynamic);
    EXPECT_EQ(grid.getStats().activeBlockCount, 1u);
    grid.clearDirty();

    // Same cell update is a no-op (does not dirty).
    grid.upsertInstance(7u, math::Vector3F{ 1.5f, 1.5f, 1.5f }, 1.0f, SpatialHashChunkKind::Dynamic);
    EXPECT_FALSE(grid.isDirty());

    // Move far away: old block pruned, new block created.
    grid.upsertInstance(7u, math::Vector3F{ 400.0f, -200.0f, 100.0f }, 1.0f, SpatialHashChunkKind::Dynamic);
    EXPECT_TRUE(grid.isDirty());
    EXPECT_EQ(grid.getStats().activeBlockCount, 1u);
    EXPECT_EQ(grid.getStats().activeCellCount, 1u);

    SpatialHashQueryResult oldArea{};
    grid.testSphere(
        math::Sphere{
          math::Vector3F{ 1.0f, 1.0f, 1.0f },
          2.0f
    },
        oldArea
    );
    EXPECT_TRUE(oldArea.survivingInstanceIds.isEmpty());

    SpatialHashQueryResult newArea{};
    grid.testSphere(
        math::Sphere{
          math::Vector3F{ 400.0f, -200.0f, 100.0f },
          2.0f
    },
        newArea
    );
    ASSERT_EQ(newArea.survivingInstanceIds.size(), 1u);
    EXPECT_EQ(newArea.survivingInstanceIds[0], 7u);
}

TEST(SpatialHashTest, ViewProjectionVolumeMatchesInstanceCullFrustumPlanes)
{
    // Right-handed Reverse-Z camera at (0, 0, 5) looking at the origin: the matrix the renderer hands both tests.
    const math::Matrix4x4F view = math::Matrix4x4F::lookAtRH(
        math::Vector3F{ 0.0f, 0.0f, 5.0f }, math::Vector3F{ 0.0f, 0.0f, 0.0f }, math::Vector3F{ 0.0f, 1.0f, 0.0f }
    );
    const math::Matrix4x4F viewProj = math::Matrix4x4F::perspectiveReverseZRH(1.0f, 16.0f / 9.0f, 0.1f, 100.0f) * view;

    // The hash must reject exactly what InstanceCull rejects, or it drops visible instances before InstanceCull.
    Float32 instanceCullPlanes[6][4]{};
    packFrustumPlanes(viewProj, instanceCullPlanes);
    const rendercore::SpatialHashCullingVolumeGpu packed =
        SpatialHashCullingVolume::fromViewProjection(viewProj).toGpu();
    for (UInt32 p = 0u; p < 6u; ++p)
    {
        for (UInt32 c = 0u; c < 4u; ++c)
        {
            EXPECT_FLOAT_EQ(packed.frustumPlanes[p][c], instanceCullPlanes[p][c]) << "plane " << p << " coeff " << c;
        }
    }

    SpatialHashGrid grid{};
    grid.upsertInstance(0u, math::Vector3F{ 0.0f, 0.0f, 0.0f }, 0.5f, SpatialHashChunkKind::Static);    // In front.
    grid.upsertInstance(1u, math::Vector3F{ 0.0f, 0.0f, 40.0f }, 0.5f, SpatialHashChunkKind::Static);   // Behind.
    SpatialHashQueryResult result{};
    grid.testVolume(SpatialHashCullingVolume::fromViewProjection(viewProj), result);
    ASSERT_EQ(result.survivingInstanceIds.size(), 1u);
    EXPECT_EQ(result.survivingInstanceIds[0], 0u);
}

TEST(SpatialHashTest, MultiViewBatchingGroupsByViewGroupIdAndVsmSkipsEmptyPages)
{
    SpatialHashGridDesc desc{};
    desc.minCellSize = 4.0f;
    desc.maxCellSize = 256.0f;
    SpatialHashGrid grid(desc);

    // Cluster A near origin, Cluster B near (+300, 0, 0).
    for (UInt32 i = 0u; i < 32u; ++i)
    {
        grid.upsertInstance(
            i, math::Vector3F{ static_cast<Float32>(i) * 0.25f, 0.0f, 0.0f }, 1.0f, SpatialHashChunkKind::Static
        );
        grid.upsertInstance(
            32u + i,
            math::Vector3F{ 300.0f + static_cast<Float32>(i) * 0.25f, 0.0f, 0.0f },
            1.0f,
            SpatialHashChunkKind::Static
        );
    }

    gp::Vector<SpatialHashCullingVolume> volumes{};
    volumes.pushBack(SpatialHashCullingVolume::fromSphere(math::Vector3F{ 4.0f, 0.0f, 0.0f }, 10.0f, 0u, 0u));
    volumes.pushBack(SpatialHashCullingVolume::fromSphere(math::Vector3F{ 304.0f, 0.0f, 0.0f }, 10.0f, 0u, 1u));
    volumes.pushBack(SpatialHashCullingVolume::fromSphere(math::Vector3F{ -500.0f, 0.0f, 0.0f }, 10.0f, 1u, 2u));

    gp::Vector<SpatialHashQueryResult> batched{};
    grid.testVolumesBatched(gp::ConstVectorView<SpatialHashCullingVolume>(volumes.data(), volumes.size()), batched);
    ASSERT_EQ(batched.size(), 3u);
    EXPECT_EQ(batched[0].survivingInstanceIds.size(), 32u);
    EXPECT_EQ(batched[1].survivingInstanceIds.size(), 32u);
    EXPECT_EQ(batched[2].survivingInstanceIds.size(), 0u);

    // VSM empty-page early out: page 2 intersects zero blocks.
    EXPECT_TRUE(grid.hasAnyIntersection(volumes[0]));
    EXPECT_TRUE(grid.hasAnyIntersection(volumes[1]));
    EXPECT_FALSE(grid.hasAnyIntersection(volumes[2]));
}

TEST(SpatialHashTest, OneMillionInstancesCulledWithZeroFalseNegatives)
{
    constexpr UInt32 kInstanceCount = 1000000u;
    SpatialHashGridDesc desc{};
    desc.minCellSize = 8.0f;
    desc.maxCellSize = 512.0f;
    desc.initialStaticCapacity = kInstanceCount;
    desc.initialDynamicCapacity = 4096u;
    SpatialHashGrid grid(desc);

    // 100 x 100 x 100 lattice spaced 10m apart across [-500, +500]^3 with radii straddling cell boundaries.
    for (UInt32 idx = 0u; idx < kInstanceCount; ++idx)
    {
        const UInt32 ix = idx % 100u;
        const UInt32 iy = (idx / 100u) % 100u;
        const UInt32 iz = idx / 10000u;
        const math::Vector3F pos{ static_cast<Float32>(ix) * 10.0f - 500.0f,
                                  static_cast<Float32>(iy) * 10.0f - 500.0f,
                                  static_cast<Float32>(iz) * 10.0f - 500.0f };
        const Float32 radius = (idx % 7u == 0u) ? 3.9f : 1.5f;
        grid.upsertInstance(idx, pos, radius, SpatialHashChunkKind::Static);
    }

    const SpatialHashStats stats = grid.getStats();
    EXPECT_EQ(stats.totalInstances, kInstanceCount);
    EXPECT_EQ(stats.hashedInstances, kInstanceCount);
    EXPECT_GT(stats.activeBlockCount, 100u);

    // Query a localized frustum/sphere covering a corner sub-region of the 1M-instance world.
    const math::Sphere querySphere{
        math::Vector3F{ -450.0f, -450.0f, -450.0f },
        45.0f
    };
    SpatialHashQueryResult result{};
    grid.testSphere(querySphere, result);

    EXPECT_GT(result.blocksCulled, (result.blocksTested * 8u) / 10u);
    EXPECT_GT(result.survivingInstanceIds.size(), 0u);
    EXPECT_LT(result.survivingInstanceIds.size(), kInstanceCount / 10u);

    // Verify ZERO false negatives against ground-truth sphere-sphere intersection across all 1,000,000 instances.
    gp::BitArray<> survived{};
    survived.resize(kInstanceCount, false);
    for (const UInt32 id: result.survivingInstanceIds)
    {
        ASSERT_LT(id, kInstanceCount);
        survived.set(id, true);
    }

    UInt32 groundTruthVisible = 0u;
    UInt32 falseNegatives = 0u;
    for (UInt32 idx = 0u; idx < kInstanceCount; ++idx)
    {
        const UInt32 ix = idx % 100u;
        const UInt32 iy = (idx / 100u) % 100u;
        const UInt32 iz = idx / 10000u;
        const Float32 px = static_cast<Float32>(ix) * 10.0f - 500.0f;
        const Float32 py = static_cast<Float32>(iy) * 10.0f - 500.0f;
        const Float32 pz = static_cast<Float32>(iz) * 10.0f - 500.0f;
        const Float32 radius = (idx % 7u == 0u) ? 3.9f : 1.5f;
        const Float32 dx = px - querySphere.center.x;
        const Float32 dy = py - querySphere.center.y;
        const Float32 dz = pz - querySphere.center.z;
        const Float32 sumR = radius + querySphere.radius;
        if ((dx * dx + dy * dy + dz * dz) <= (sumR * sumR))
        {
            ++groundTruthVisible;
            if (!survived.test(idx))
            {
                ++falseNegatives;
            }
        }
    }
    EXPECT_GT(groundTruthVisible, 0u);
    EXPECT_EQ(falseNegatives, 0u);
}

TEST(SpatialHashGpuTest, SpatialHashCullShaderMatchesCpuReferenceOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    gp::shaderc::ShaderCompileResult compileResult{};
    ASSERT_TRUE(compileTestShaderResult(
        "culling/SpatialHashCull.hlsl",
        "mainCS",
        gp::rhi::shader::ShaderFrequency::Compute,
        gp::shaderc::ShaderModel::SM_6_0,
        gp::StringView{},
        compileResult
    ));
    gp::shaderc::ShaderCompileResult seedCullCompileResult{};
    ASSERT_TRUE(compileTestShaderResult(
        "virtualgeometry/ClusterDagSeedCull.hlsl",
        "mainCS",
        gp::rhi::shader::ShaderFrequency::Compute,
        gp::shaderc::ShaderModel::SM_6_0,
        gp::StringView{},
        seedCullCompileResult
    ));

    SpatialHashGridDesc desc{};
    desc.minCellSize = 4.0f;
    desc.maxCellSize = 128.0f;
    SpatialHashGrid grid(desc);

    // Populate 300 instances across visible, culled, and unhashed regions.
    for (UInt32 i = 0u; i < 120u; ++i)
    {
        grid.upsertInstance(
            i,
            math::Vector3F{ static_cast<Float32>(i % 10u) * 2.0f, 0.0f, static_cast<Float32>(i / 10u) * 2.0f },
            1.2f,
            (i % 2u == 0u) ? SpatialHashChunkKind::Static : SpatialHashChunkKind::Dynamic
        );
    }
    for (UInt32 i = 120u; i < 290u; ++i)
    {
        grid.upsertInstance(
            i,
            math::Vector3F{ 600.0f + static_cast<Float32>(i % 10u) * 2.0f, 0.0f, 0.0f },
            1.2f,
            SpatialHashChunkKind::Static
        );
    }
    for (UInt32 i = 290u; i < 300u; ++i)
    {
        grid.upsertInstance(i, math::Vector3F{ 0.0f, 0.0f, 0.0f }, 400.0f, SpatialHashChunkKind::Static);
    }

    const SpatialHashCullingVolume volume =
        SpatialHashCullingVolume::fromSphere(math::Vector3F{ 8.0f, 0.0f, 8.0f }, 20.0f, 0u, 0u);
    SpatialHashQueryResult cpuRef{};
    grid.testVolume(volume, cpuRef);
    ASSERT_FALSE(cpuRef.survivingInstanceIds.isEmpty());

    SpatialHashGpuSnapshot snap{};
    grid.buildGpuSnapshot(snap);
    const rendercore::SpatialHashCullingVolumeGpu gpuVol = volume.toGpu();

    gp::rhi::resource::BufferRef volumesBuf = createAndUploadTestBuffer(
        "Test.SpatialHashVolumes", &gpuVol, static_cast<UInt32>(sizeof(rendercore::SpatialHashCullingVolumeGpu)), 1u
    );
    gp::rhi::resource::BufferRef blocksBuf = createAndUploadTestBuffer(
        "Test.SpatialHashBlocks",
        snap.blocks.data(),
        static_cast<UInt32>(sizeof(rendercore::SpatialHashCellBlockGpu)),
        static_cast<UInt32>(snap.blocks.size())
    );
    gp::rhi::resource::BufferRef headersBuf = createAndUploadTestBuffer(
        "Test.SpatialHashHeaders",
        snap.cellHeaders.data(),
        static_cast<UInt32>(sizeof(rendercore::SpatialHashCellHeaderGpu)),
        static_cast<UInt32>(snap.cellHeaders.size())
    );
    gp::rhi::resource::BufferRef chunksBuf = createAndUploadTestBuffer(
        "Test.SpatialHashChunks",
        snap.itemChunks.data(),
        static_cast<UInt32>(sizeof(rendercore::SpatialHashItemChunkGpu)),
        static_cast<UInt32>(snap.itemChunks.size())
    );
    gp::rhi::resource::BufferRef idsBuf = createAndUploadTestBuffer(
        "Test.SpatialHashIds", snap.instanceIds.data(), sizeof(UInt32), static_cast<UInt32>(snap.instanceIds.size())
    );
    gp::rhi::resource::BufferRef unhashedBuf = createAndUploadTestBuffer(
        "Test.SpatialHashUnhashed",
        snap.unhashedInstances.data(),
        sizeof(UInt32),
        static_cast<UInt32>(snap.unhashedInstances.size())
    );

    constexpr UInt32 kMaxCandidates = 512u;
    const gp::rhi::resource::BufferUsageFlags rwReadbackFlags =
        gp::rhi::resource::BufferUsageFlags::Static | gp::rhi::resource::BufferUsageFlags::UnorderedAccess |
        gp::rhi::resource::BufferUsageFlags::ShaderResource | gp::rhi::resource::BufferUsageFlags::StructuredBuffer |
        gp::rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    gp::rhi::resource::BufferCreateDesc outCandDesc = gp::rhi::resource::BufferCreateDesc::create(
        "Test.SpatialHashOutCandidates", kMaxCandidates * sizeof(UInt32), sizeof(UInt32), rwReadbackFlags
    );
    outCandDesc.initialState = gp::rhi::sync::ResourceAccess::UAVCompute;
    gp::rhi::resource::BufferRef outCandidatesBuf =
        gp::rhi::command::getImmediateCommandList().createBuffer(outCandDesc);
    gp::rhi::resource::BufferCreateDesc outCountDesc = gp::rhi::resource::BufferCreateDesc::create(
        "Test.SpatialHashOutCount", sizeof(UInt32), sizeof(UInt32), rwReadbackFlags
    );
    outCountDesc.initialState = gp::rhi::sync::ResourceAccess::UAVCompute;
    gp::rhi::resource::BufferRef outCountBuf = gp::rhi::command::getImmediateCommandList().createBuffer(outCountDesc);
    ASSERT_TRUE(outCandidatesBuf.isValid());
    ASSERT_TRUE(outCountBuf.isValid());

    // DAG seed culling inputs: instance A spans visible slots 0-1, B spans culled slots 120-123, and C spans culled
    // slot 289 plus unhashed slot 290. A and C keep their roots; B is dropped.
    constexpr UInt32 kDrawSlotCount = 300u;
    constexpr UInt32 kMaskWordCount = (kDrawSlotCount + 31u) / 32u;
    constexpr UInt32 kDagViewCount = 2u;
    constexpr UInt32 kRecordStride = static_cast<UInt32>(sizeof(rendercore::ClusterDagInstanceRecord));
    const rendercore::ClusterDagInstanceRecord dagRecords[3] = {
        rendercore::ClusterDagInstanceRecord{   0u, 10u, 0u, 2u },
        rendercore::ClusterDagInstanceRecord{ 120u, 11u, 0u, 4u },
        rendercore::ClusterDagInstanceRecord{ 289u, 12u, 0u, 2u },
    };
    gp::rhi::resource::BufferRef dagRecordsBuf =
        createAndUploadTestBuffer("Test.DagRecords", dagRecords, kRecordStride, 3u);
    gp::rhi::resource::BufferRef maskBuf =
        createZeroedReadbackBuffer("Test.CandidateMask", sizeof(UInt32), kMaskWordCount);
    gp::rhi::resource::BufferRef outDagRecordsBuf = createZeroedReadbackBuffer("Test.OutDagRecords", kRecordStride, 3u);
    gp::rhi::resource::BufferRef dagArgsBuf = createZeroedReadbackBuffer("Test.DagArgs", sizeof(UInt32), 4u);
    ASSERT_TRUE(dagRecordsBuf.isValid());
    ASSERT_TRUE(maskBuf.isValid());
    ASSERT_TRUE(outDagRecordsBuf.isValid());
    ASSERT_TRUE(dagArgsBuf.isValid());

    {
        UInt32 zero = 0u;
        void* const mapped = gp::rhi::command::getImmediateCommandList().lockBuffer(
            outCountBuf.get(), 0u, sizeof(UInt32), gp::rhi::resource::ResourceLockMode::WriteOnly
        );
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(mapped, &zero, sizeof(UInt32));
        gp::rhi::command::getImmediateCommandList().unlockBuffer(outCountBuf.get());
    }

    gp::rdg::RDGHost host{};
    gp::rdg::RDGHostDesc hostDesc{};
    hostDesc.width = 32u;
    hostDesc.height = 32u;
    hostDesc.backBufferFormat = gp::rhi::PixelFormat::R8G8B8A8_UNorm;
    hostDesc.createViewport = false;
    ASSERT_TRUE(host.initialize(hostDesc));
    gp::rdg::RDGShaderBindingTable bindingTable{};
    gp::shaderc::ShaderReflectionBridge::buildBindingTable(compileResult.reflection, bindingTable);
    const gp::rdg::ShaderAssetHandle shaderHandle = host.getShaderRegistry().registerShader(
        gp::rhi::shader::ShaderFrequency::Compute,
        gp::ConstVectorView<gp::UInt8>(compileResult.bytecode.data(), compileResult.bytecode.size()),
        compileResult.codeHash,
        bindingTable
    );
    ASSERT_TRUE(shaderHandle.isValid());
    const gp::rdg::PipelineHandle pipeHandle = host.getPSOCache().registerComputePipeline(shaderHandle);
    ASSERT_TRUE(pipeHandle.isValid());
    gp::rdg::RDGShaderBindingTable seedCullBindingTable{};
    gp::shaderc::ShaderReflectionBridge::buildBindingTable(seedCullCompileResult.reflection, seedCullBindingTable);
    const gp::rdg::ShaderAssetHandle seedCullShaderHandle = host.getShaderRegistry().registerShader(
        gp::rhi::shader::ShaderFrequency::Compute,
        gp::ConstVectorView<gp::UInt8>(seedCullCompileResult.bytecode.data(), seedCullCompileResult.bytecode.size()),
        seedCullCompileResult.codeHash,
        seedCullBindingTable
    );
    ASSERT_TRUE(seedCullShaderHandle.isValid());
    const gp::rdg::PipelineHandle seedCullPipeHandle = host.getPSOCache().registerComputePipeline(seedCullShaderHandle);
    ASSERT_TRUE(seedCullPipeHandle.isValid());

    gp::rdg::RDGBuilder& builder = host.beginFrame();
    const gp::rdg::RDGBufferHandle hVolumes = builder.importExternalBuffer(
        "Volumes",
        volumesBuf.get(),
        gp::rhi::sync::ResourceAccess::SRVCompute,
        gp::rhi::sync::ResourceAccess::SRVCompute
    );
    const gp::rdg::RDGBufferHandle hBlocks = builder.importExternalBuffer(
        "Blocks", blocksBuf.get(), gp::rhi::sync::ResourceAccess::SRVCompute, gp::rhi::sync::ResourceAccess::SRVCompute
    );
    const gp::rdg::RDGBufferHandle hHeaders = builder.importExternalBuffer(
        "Headers",
        headersBuf.get(),
        gp::rhi::sync::ResourceAccess::SRVCompute,
        gp::rhi::sync::ResourceAccess::SRVCompute
    );
    const gp::rdg::RDGBufferHandle hChunks = builder.importExternalBuffer(
        "Chunks", chunksBuf.get(), gp::rhi::sync::ResourceAccess::SRVCompute, gp::rhi::sync::ResourceAccess::SRVCompute
    );
    const gp::rdg::RDGBufferHandle hIds = builder.importExternalBuffer(
        "Ids", idsBuf.get(), gp::rhi::sync::ResourceAccess::SRVCompute, gp::rhi::sync::ResourceAccess::SRVCompute
    );
    const gp::rdg::RDGBufferHandle hUnhashed = builder.importExternalBuffer(
        "Unhashed",
        unhashedBuf.get(),
        gp::rhi::sync::ResourceAccess::SRVCompute,
        gp::rhi::sync::ResourceAccess::SRVCompute
    );
    const gp::rdg::RDGBufferHandle hOutCandidates = builder.importExternalBuffer(
        "OutCandidates",
        outCandidatesBuf.get(),
        gp::rhi::sync::ResourceAccess::Discard,
        gp::rhi::sync::ResourceAccess::UAVCompute
    );
    const gp::rdg::RDGBufferHandle hOutCount = builder.importExternalBuffer(
        "OutCount",
        outCountBuf.get(),
        gp::rhi::sync::ResourceAccess::UAVCompute,
        gp::rhi::sync::ResourceAccess::UAVCompute
    );

    TestSpatialHashCullParams params{};
    params.globals.spatialHashParams[0] = static_cast<UInt32>(snap.blocks.size());
    params.globals.spatialHashParams[1] = 1u;
    params.globals.spatialHashParams[2] = static_cast<UInt32>(snap.unhashedInstances.size());
    params.globals.spatialHashParams[3] = kMaxCandidates;
    params.gCullingVolumes =
        builder.createSRV(hVolumes, makeTestBufferSRV(sizeof(rendercore::SpatialHashCullingVolumeGpu), 1u));
    params.gCellBlocks = builder.createSRV(
        hBlocks,
        makeTestBufferSRV(
            sizeof(rendercore::SpatialHashCellBlockGpu), gp::math::max(static_cast<UInt32>(snap.blocks.size()), 1u)
        )
    );
    params.gCellHeaders = builder.createSRV(
        hHeaders,
        makeTestBufferSRV(
            sizeof(rendercore::SpatialHashCellHeaderGpu),
            gp::math::max(static_cast<UInt32>(snap.cellHeaders.size()), 1u)
        )
    );
    params.gCellItemChunks = builder.createSRV(
        hChunks,
        makeTestBufferSRV(
            sizeof(rendercore::SpatialHashItemChunkGpu), gp::math::max(static_cast<UInt32>(snap.itemChunks.size()), 1u)
        )
    );
    params.gInstanceIdList = builder.createSRV(
        hIds, makeTestBufferSRV(sizeof(UInt32), gp::math::max(static_cast<UInt32>(snap.instanceIds.size()), 1u))
    );
    params.gUnhashedInstances = builder.createSRV(
        hUnhashed,
        makeTestBufferSRV(sizeof(UInt32), gp::math::max(static_cast<UInt32>(snap.unhashedInstances.size()), 1u))
    );
    params.gOutCandidateInstances =
        builder.createUAV(hOutCandidates, makeTestBufferUAV(sizeof(UInt32), kMaxCandidates));
    params.gOutCandidateCount = builder.createUAV(hOutCount, makeTestBufferUAV(sizeof(UInt32), 1u));
    const gp::rdg::RDGBufferHandle hMask = builder.importExternalBuffer(
        "Mask", maskBuf.get(), gp::rhi::sync::ResourceAccess::UAVCompute, gp::rhi::sync::ResourceAccess::UAVCompute
    );
    params.gOutCandidateMask = builder.createUAV(hMask, makeTestBufferUAV(sizeof(UInt32), kMaskWordCount));

    const UInt32 workItems = static_cast<UInt32>(snap.blocks.size() + snap.unhashedInstances.size());
    const gp::rdg::RDGComputeShader shader{ &host.getShaderRegistry(), &host.getPSOCache(), shaderHandle, pipeHandle };
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "SpatialHashCullGpuTest",
        params,
        shader,
        gp::rdg::RDGGroupCount{ (workItems + 63u) / 64u, 1u, 1u },
        gp::rdg::RDGPassFlags::NeverCull
    ));

    TestDagSeedCullParams seedCullParams{};
    seedCullParams.globals.seedParams[0] = 3u;
    seedCullParams.globals.seedParams[1] = kDagViewCount;
    seedCullParams.globals.seedParams[2] = kMaskWordCount;
    const gp::rdg::RDGBufferHandle hDagRecords = builder.importExternalBuffer(
        "DagRecords",
        dagRecordsBuf.get(),
        gp::rhi::sync::ResourceAccess::SRVCompute,
        gp::rhi::sync::ResourceAccess::SRVCompute
    );
    const gp::rdg::RDGBufferHandle hOutDagRecords = builder.importExternalBuffer(
        "OutDagRecords",
        outDagRecordsBuf.get(),
        gp::rhi::sync::ResourceAccess::UAVCompute,
        gp::rhi::sync::ResourceAccess::UAVCompute
    );
    const gp::rdg::RDGBufferHandle hDagArgs = builder.importExternalBuffer(
        "DagArgs",
        dagArgsBuf.get(),
        gp::rhi::sync::ResourceAccess::UAVCompute,
        gp::rhi::sync::ResourceAccess::UAVCompute
    );
    seedCullParams.gDagInstances = builder.createSRV(hDagRecords, makeTestBufferSRV(kRecordStride, 3u));
    seedCullParams.gCandidateMask = builder.createSRV(hMask, makeTestBufferSRV(sizeof(UInt32), kMaskWordCount));
    seedCullParams.gOutDagInstances = builder.createUAV(hOutDagRecords, makeTestBufferUAV(kRecordStride, 3u));
    seedCullParams.gDagInstanceArgs = builder.createUAV(hDagArgs, makeTestBufferUAV(sizeof(UInt32), 4u));
    static_cast<void>(gp::rdg::addComputePass(
        builder,
        "ClusterDagSeedCullGpuTest",
        seedCullParams,
        gp::rdg::RDGComputeShader{
          &host.getShaderRegistry(), &host.getPSOCache(), seedCullShaderHandle, seedCullPipeHandle },
        gp::rdg::RDGGroupCount{ 1u, 1u, 1u },
        gp::rdg::RDGPassFlags::NeverCull
    ));

    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    ASSERT_TRUE(host.endFrame(nullptr, false));
    cmdList.blockUntilGPUIdle(true);

    UInt32 gpuCount = 0u;
    {
        const void* const mapped =
            cmdList.lockBuffer(outCountBuf.get(), 0u, sizeof(UInt32), gp::rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(&gpuCount, mapped, sizeof(UInt32));
        cmdList.unlockBuffer(outCountBuf.get());
    }
    EXPECT_EQ(gpuCount, static_cast<UInt32>(cpuRef.survivingInstanceIds.size()));

    gp::Vector<UInt32> gpuIds{};
    gpuIds.resize(gpuCount, 0u);
    if (gpuCount > 0u)
    {
        const void* const mapped = cmdList.lockBuffer(
            outCandidatesBuf.get(), 0u, gpuCount * sizeof(UInt32), gp::rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(gpuIds.data(), mapped, static_cast<USize>(gpuCount) * sizeof(UInt32));
        cmdList.unlockBuffer(outCandidatesBuf.get());
    }

    gpuIds.sort();
    cpuRef.survivingInstanceIds.sort();
    ASSERT_EQ(gpuIds.size(), cpuRef.survivingInstanceIds.size());
    for (USize i = 0u; i < gpuIds.size(); ++i)
    {
        EXPECT_EQ(gpuIds[i], cpuRef.survivingInstanceIds[i]);
    }

    // The mask holds exactly the surviving draw slots.
    UInt32 mask[kMaskWordCount]{};
    ASSERT_TRUE(readTestBuffer(maskBuf, mask, kMaskWordCount * sizeof(UInt32)));
    for (UInt32 slot = 0u; slot < kDrawSlotCount; ++slot)
    {
        const bool isMarked = (mask[slot >> 5u] & (1u << (slot & 31u))) != 0u;
        EXPECT_EQ(isMarked, cpuRef.survivingInstanceIds.contains(slot)) << "slot " << slot;
    }

    // A and C survive (in either order) and reserve one root per view.
    UInt32 dagArgs[4]{};
    ASSERT_TRUE(readTestBuffer(dagArgsBuf, dagArgs, sizeof(dagArgs)));
    EXPECT_EQ(dagArgs[3], 2u * kDagViewCount);
    EXPECT_EQ(dagArgs[0], 2u * kDagViewCount);
    rendercore::ClusterDagInstanceRecord outRecords[3]{};
    ASSERT_TRUE(readTestBuffer(outDagRecordsBuf, outRecords, sizeof(outRecords)));
    const UInt32 rootA = outRecords[0].rootNodeIndex;
    const UInt32 rootC = outRecords[1].rootNodeIndex;
    EXPECT_TRUE((rootA == 10u && rootC == 12u) || (rootA == 12u && rootC == 10u));

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
