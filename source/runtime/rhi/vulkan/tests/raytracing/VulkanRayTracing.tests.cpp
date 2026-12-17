// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "CoreMinimal.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "device/VulkanDynamicRHI.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "resources/RayTracingAccelerationStructure.hpp"
#include "shaders/ComputeShader.hpp"   // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "sync/TransitionDesc.hpp"
#include "validation/ValidationResource.hpp"   // IWYU pragma: keep
#include "validation/ValidationRHI.hpp"
#include "views/UnorderedAccessView.hpp"       // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include "VulkanRayTracingTestShaders.hpp"
#include <cmath>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::rhi::vulkan::tests
{

namespace
{

struct RayQueryParamsGpu
{
    gp::Float32 rayOrigin[3];
    gp::UInt32 tlasIndex;
    gp::Float32 rayDir[3];
    gp::Float32 tMax;
};

static_assert(sizeof(RayQueryParamsGpu) == 32u);

struct RayHitResultGpu
{
    gp::UInt32 hit;
    gp::UInt32 instanceCustomIndex;
    gp::UInt32 primitiveIndex;
    gp::Float32 tHit;
    gp::Float32 barycentrics[2];
    gp::UInt32 pad0;
    gp::UInt32 pad1;
};

static_assert(sizeof(RayHitResultGpu) == 32u);

class ScopedVulkanValidationRHI final
{
public:
    ScopedVulkanValidationRHI() noexcept
    {
        validation::clearValidationFailures();
        auto* const vkRhi = new VulkanDynamicRHI();
        auto* const valRhi = new ValidationRHI(vkRhi);
        rhiInit(valRhi);
        rhiPostInit();
        m_initialized = hasValidDynamicRHI() && getRHIGlobals().isRHIInitialized;
    }

    ~ScopedVulkanValidationRHI() noexcept
    {
        if (m_initialized)
        {
            rhiExit();
        }
    }

    [[nodiscard]] bool isInitialized() const noexcept
    {
        return m_initialized;
    }

private:
    bool m_initialized{ false };
};

}   // namespace

TEST(VulkanRayTracingTest, BlasTlasBuildCompactionRefitAndRayQueryHitWithValidation)
{
    ScopedVulkanValidationRHI rhiScope{};
    if (!rhiScope.isInitialized())
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!getRHIGlobals().rayTracing.supported || !getRHIGlobals().rayTracing.supportsInlineRayTracing)
    {
        GTEST_SKIP() << "Vulkan hardware ray tracing / VK_KHR_ray_query not supported on this GPU.";
    }

    DynamicRHI* const rhi = getDynamicRHI();
    command::CommandListImmediate& cmdList = command::getCommandListExecutor().getImmediateCommandList();

    // 1. Upload single triangle at z = 2.0 covering the origin ray (0,0,0) -> (0,0,+1).
    const gp::Float32 vertices[9] = {
        -1.0f, -1.0f, 2.0f, 3.0f, -1.0f, 2.0f, -1.0f, 3.0f, 2.0f,
    };
    const gp::UInt32 indices[3] = { 0u, 1u, 2u };

    resource::BufferCreateDesc vbDesc = resource::BufferCreateDesc::create(
        "RtTestVB",
        static_cast<gp::UInt32>(sizeof(vertices)),
        12u,
        resource::BufferUsageFlags::VertexBuffer | resource::BufferUsageFlags::ShaderDeviceAddress |
            resource::BufferUsageFlags::KeepCPUAccessible
    );
    vbDesc.initialState = sync::ResourceAccess::CopyDest;
    resource::BufferRef vb = cmdList.createBuffer(vbDesc);
    ASSERT_TRUE(vb.isValid());
    {
        void* const dst = cmdList.lockBuffer(vb.get(), 0u, sizeof(vertices), resource::ResourceLockMode::WriteOnly);
        ASSERT_NE(dst, nullptr);
        gp::memory::copyMemory(dst, vertices, sizeof(vertices));
        cmdList.unlockBuffer(vb.get());
    }

    resource::BufferCreateDesc ibDesc = resource::BufferCreateDesc::create(
        "RtTestIB",
        static_cast<gp::UInt32>(sizeof(indices)),
        4u,
        resource::BufferUsageFlags::IndexBuffer | resource::BufferUsageFlags::ShaderDeviceAddress |
            resource::BufferUsageFlags::KeepCPUAccessible
    );
    ibDesc.initialState = sync::ResourceAccess::CopyDest;
    resource::BufferRef ib = cmdList.createBuffer(ibDesc);
    ASSERT_TRUE(ib.isValid());
    {
        void* const dst = cmdList.lockBuffer(ib.get(), 0u, sizeof(indices), resource::ResourceLockMode::WriteOnly);
        ASSERT_NE(dst, nullptr);
        gp::memory::copyMemory(dst, indices, sizeof(indices));
        cmdList.unlockBuffer(ib.get());
    }

    // 2. Create BLAS with AllowCompaction | AllowUpdate | FastTrace.
    resource::RayTracingGeometryInitializer blasInit{};
    blasInit.debugName = gp::Name("RtTestBLAS");
    blasInit.buildFlags = resource::RayTracingBuildFlags::FastTrace | resource::RayTracingBuildFlags::AllowUpdate |
                          resource::RayTracingBuildFlags::AllowCompaction;
    resource::RayTracingGeometrySegment seg{};
    seg.vertexBuffer = vb.get();
    seg.vertexStride = 12u;
    seg.vertexCount = 3u;
    seg.vertexFormat = PixelFormat::R32G32B32_Float;
    seg.indexBuffer = ib.get();
    seg.indexStride = 4u;
    seg.primitiveCount = 1u;
    seg.flags = resource::RayTracingGeometryFlags::Opaque;
    blasInit.segments.pushBack(seg);

    const resource::RayTracingAccelerationStructureSizeInfo blasSizes = rhi->calcRayTracingGeometrySize(blasInit);
    ASSERT_GT(blasSizes.resultSize, 0u);
    ASSERT_GT(blasSizes.buildScratchSize, 0u);

    resource::RayTracingGeometryRef blas = rhi->createRayTracingGeometry(blasInit);
    ASSERT_TRUE(blas.isValid());
    ASSERT_NE(blas->getDeviceAddress(), 0u);

    // 3. Create TLAS and verify bindless AccelerationStructure descriptor handle (Set 5, Binding 6).
    resource::RayTracingSceneInitializer tlasInit{};
    tlasInit.debugName = gp::Name("RtTestTLAS");
    tlasInit.buildFlags = resource::RayTracingBuildFlags::FastTrace | resource::RayTracingBuildFlags::AllowUpdate;
    tlasInit.maxInstances = 1u;
    const resource::RayTracingAccelerationStructureSizeInfo tlasSizes = rhi->calcRayTracingSceneSize(tlasInit);
    ASSERT_GT(tlasSizes.resultSize, 0u);

    resource::RayTracingSceneRef tlas = rhi->createRayTracingScene(tlasInit);
    ASSERT_TRUE(tlas.isValid());
    ASSERT_NE(tlas->getDeviceAddress(), 0u);
    ASSERT_TRUE(tlas->getBindlessHandle().isValid());

    // Upload 1 RayTracingInstanceDesc (customIndex = 42).
    resource::RayTracingInstanceDesc inst{};
    inst.setCustomIndexAndMask(42u, 0xFFu);
    inst.setSbtOffsetAndFlags(0u, resource::RayTracingInstanceFlags::TriangleCullDisable);
    inst.accelerationStructureReference = blas->getDeviceAddress();

    resource::BufferCreateDesc instBufDesc = resource::BufferCreateDesc::create(
        "RtTestInstances",
        static_cast<gp::UInt32>(sizeof(inst)),
        static_cast<gp::UInt32>(sizeof(inst)),
        resource::BufferUsageFlags::StructuredBuffer | resource::BufferUsageFlags::ShaderDeviceAddress |
            resource::BufferUsageFlags::KeepCPUAccessible
    );
    instBufDesc.initialState = sync::ResourceAccess::CopyDest;
    resource::BufferRef instBuf = cmdList.createBuffer(instBufDesc);
    ASSERT_TRUE(instBuf.isValid());
    {
        void* const dst = cmdList.lockBuffer(instBuf.get(), 0u, sizeof(inst), resource::ResourceLockMode::WriteOnly);
        ASSERT_NE(dst, nullptr);
        gp::memory::copyMemory(dst, &inst, sizeof(inst));
        cmdList.unlockBuffer(instBuf.get());
    }

    // Shared scratch buffer aligned generously for both BLAS and TLAS builds.
    const gp::UInt64 scratchBytes = gp::math::max(blasSizes.buildScratchSize, tlasSizes.buildScratchSize) + 4096u;
    resource::BufferCreateDesc scratchDesc = resource::BufferCreateDesc::create(
        "RtTestScratch",
        static_cast<gp::UInt32>(scratchBytes),
        0u,
        resource::BufferUsageFlags::RayTracingScratch | resource::BufferUsageFlags::ShaderDeviceAddress
    );
    scratchDesc.initialState = sync::ResourceAccess::UAVCompute;
    resource::BufferRef scratchBuf = cmdList.createBuffer(scratchDesc);
    ASSERT_TRUE(scratchBuf.isValid());

    // Output buffer for RayQuery hit result.
    resource::BufferCreateDesc outDesc = resource::BufferCreateDesc::createStructured(
        "RtTestHitOut",
        static_cast<gp::UInt32>(sizeof(RayHitResultGpu)),
        static_cast<gp::UInt32>(sizeof(RayHitResultGpu))
    );
    outDesc.usage |= resource::BufferUsageFlags::UnorderedAccess | resource::BufferUsageFlags::KeepCPUAccessible;
    outDesc.initialState = sync::ResourceAccess::UAVCompute;
    resource::BufferRef outBuf = cmdList.createBuffer(outDesc);
    ASSERT_TRUE(outBuf.isValid());
    view::UnorderedAccessViewRef outUav = cmdList.createUnorderedAccessView(
        outBuf.get(),
        view::ViewDesc::createBufferUAV()
            .setType(view::BufferViewType::Structured)
            .setStride(sizeof(RayHitResultGpu))
            .setNumElements(1u)
            .asViewDesc()
    );
    ASSERT_TRUE(outUav.isValid());

    // Create RayQuery compute shader + PSO.
    const shader::ShaderHash hash{};
    const shader::ComputeShaderRef probeCS = rhi->createComputeShader(
        gp::ConstVectorView<gp::UInt8>(kRayQueryProbeCSBlob, sizeof(kRayQueryProbeCSBlob)), hash
    );
    ASSERT_TRUE(probeCS.isValid());
    const pipeline::ComputePipelineStateRef probePSO = rhi->createComputePipelineState(probeCS.get());
    ASSERT_TRUE(probePSO.isValid());

    // 4. Transition inputs, build BLAS -> BVHWrite->BVHRead -> build TLAS -> BVHWrite->BVHRead -> dispatch RayQuery!
    cmdList.transition(sync::TransitionInfo(vb.get(), sync::ResourceAccess::CopyDest, sync::ResourceAccess::BVHRead));
    cmdList.transition(sync::TransitionInfo(ib.get(), sync::ResourceAccess::CopyDest, sync::ResourceAccess::BVHRead));
    cmdList.transition(
        sync::TransitionInfo(instBuf.get(), sync::ResourceAccess::CopyDest, sync::ResourceAccess::BVHRead)
    );

    const resource::RayTracingGeometryBuildParams blasBuild{ blas.get(),
                                                             resource::RayTracingBuildMode::Build,
                                                             nullptr };
    cmdList.buildAccelerationStructures(
        gp::ConstVectorView<resource::RayTracingGeometryBuildParams>(&blasBuild, 1u), scratchBuf.get(), 0u
    );
    cmdList.transition(sync::TransitionInfo(blas.get(), sync::ResourceAccess::BVHWrite, sync::ResourceAccess::BVHRead));

    const resource::RayTracingSceneBuildParams tlasBuild{
        tlas.get(), instBuf.get(), 0u, 1u, resource::RayTracingBuildMode::Build
    };
    cmdList.buildRayTracingScene(tlasBuild, scratchBuf.get(), 0u);
    cmdList.transition(sync::TransitionInfo(tlas.get(), sync::ResourceAccess::BVHWrite, sync::ResourceAccess::BVHRead));

    cmdList.setComputePipelineState(probePSO.get());
    RayQueryParamsGpu params{};
    params.rayOrigin[0] = 0.0f;
    params.rayOrigin[1] = 0.0f;
    params.rayOrigin[2] = 0.0f;
    params.tlasIndex = tlas->getBindlessHandle().getIndex();
    params.rayDir[0] = 0.0f;
    params.rayDir[1] = 0.0f;
    params.rayDir[2] = 1.0f;
    params.tMax = 100.0f;

    shader::BatchedShaderParameters& batched = cmdList.getScratchShaderParameters();
    batched.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
    batched.setUAVParameter(1u, outUav.get());
    cmdList.setBatchedShaderParameters(probeCS.get(), batched);
    cmdList.dispatchComputeShader(1u, 1u, 1u);

    cmdList.transition(
        sync::TransitionInfo(outBuf.get(), sync::ResourceAccess::UAVCompute, sync::ResourceAccess::CopySrc)
    );
    cmdList.immediateFlush(command::ImmediateFlushType::FlushRHIThreadFlushResources);

    // 5. Verify exact RayQuery hit!
    {
        void* const ptr =
            cmdList.lockBuffer(outBuf.get(), 0u, sizeof(RayHitResultGpu), resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(ptr, nullptr);
        RayHitResultGpu hit{};
        gp::memory::copyMemory(&hit, ptr, sizeof(hit));
        cmdList.unlockBuffer(outBuf.get());

        EXPECT_EQ(hit.hit, 1u);
        EXPECT_EQ(hit.instanceCustomIndex, 42u);
        EXPECT_EQ(hit.primitiveIndex, 0u);
        EXPECT_NEAR(hit.tHit, 2.0f, 1e-3f);
        EXPECT_NEAR(hit.barycentrics[0], 0.25f, 1e-3f);
        EXPECT_NEAR(hit.barycentrics[1], 0.25f, 1e-3f);
    }

    // 6. Verify compaction size query succeeded and refit (BVHRead -> BVHWrite -> Update -> BVHRead) works cleanly!
    const gp::UInt64 compactedSize = blas->queryCompactedSize();
    EXPECT_GT(compactedSize, 0u);
    EXPECT_LE(compactedSize, blas->getSizeInBytes());

    cmdList.transition(sync::TransitionInfo(blas.get(), sync::ResourceAccess::BVHRead, sync::ResourceAccess::BVHWrite));
    const resource::RayTracingGeometryBuildParams blasRefit{ blas.get(),
                                                             resource::RayTracingBuildMode::Update,
                                                             blas.get() };
    cmdList.buildAccelerationStructures(
        gp::ConstVectorView<resource::RayTracingGeometryBuildParams>(&blasRefit, 1u), scratchBuf.get(), 0u
    );
    cmdList.transition(sync::TransitionInfo(blas.get(), sync::ResourceAccess::BVHWrite, sync::ResourceAccess::BVHRead));
    cmdList.immediateFlush(command::ImmediateFlushType::FlushRHIThreadFlushResources);

    EXPECT_EQ(validation::getValidationFailureCount(), 0u)
        << "ValidationRHI reported error: " << validation::getLastValidationFailureMessage().cString();
}

TEST(VulkanRayTracingTest, ClusterOperationsBuildClasAndClusteredBlasHitByRayQuery)
{
    ScopedVulkanValidationRHI rhiScope{};
    if (!rhiScope.isInitialized())
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    const RayTracingCapabilities& caps = getRHIGlobals().rayTracing;
    if (!caps.supportsClusterOps)
    {
        GTEST_SKIP() << "VK_NV_cluster_acceleration_structure not supported on this GPU.";
    }
    EXPECT_GE(caps.maxClusterTriangleCount, 64u);
    EXPECT_GE(caps.maxClusterVertexCount, 64u);
    EXPECT_GT(caps.clusterDataAlignment, 0u);

    DynamicRHI* const rhi = getDynamicRHI();
    command::CommandListImmediate& cmdList = command::getCommandListExecutor().getImmediateCommandList();

    // 1. Query both operations: one CLAS (implicit placement) then one BLAS over it (explicit placement).
    resource::RayTracingClusterOperationInitializer clasInit{};
    clasInit.type = resource::RayTracingClusterOperationType::BuildTriangleClusters;
    clasInit.mode = resource::RayTracingClusterOperationMode::ImplicitDestinations;
    clasInit.maxResultCount = 1u;
    clasInit.maxGeometryIndex = 0u;
    clasInit.maxTrianglesPerCluster = 1u;
    clasInit.maxVerticesPerCluster = 3u;
    clasInit.maxTotalTriangleCount = 1u;
    clasInit.maxTotalVertexCount = 3u;
    const resource::RayTracingClusterOperationSize clasSize = rhi->calcRayTracingClusterOperationSize(clasInit);
    ASSERT_GT(clasSize.resultMaxSizeInBytes, 0u);
    ASSERT_GT(clasSize.scratchSizeInBytes, 0u);

    resource::RayTracingClusterOperationInitializer blasInit{};
    blasInit.type = resource::RayTracingClusterOperationType::BuildClustersBottomLevel;
    blasInit.mode = resource::RayTracingClusterOperationMode::ExplicitDestinations;
    blasInit.maxResultCount = 1u;
    blasInit.maxClustersPerBlas = 1u;
    blasInit.maxTotalClusterCount = 1u;
    const resource::RayTracingClusterOperationSize blasSize = rhi->calcRayTracingClusterOperationSize(blasInit);
    ASSERT_GT(blasSize.resultMaxSizeInBytes, 0u);
    ASSERT_GT(blasSize.scratchSizeInBytes, 0u);

    // 2. One work buffer holds every record: counts, descriptors, geometry and the address arrays.
    constexpr gp::UInt32 kClasCountOffset = 0u;
    constexpr gp::UInt32 kBlasCountOffset = 16u;
    constexpr gp::UInt32 kClasDescOffset = 64u;
    constexpr gp::UInt32 kBlasDescOffset = 128u;
    constexpr gp::UInt32 kVertexOffset = 256u;
    constexpr gp::UInt32 kIndexOffset = 320u;
    constexpr gp::UInt32 kClasAddressOffset = 384u;
    constexpr gp::UInt32 kBlasAddressOffset = 400u;
    constexpr gp::UInt32 kBlasSizeOffset = 416u;
    constexpr gp::UInt32 kWorkBytes = 512u;
    constexpr gp::UInt32 kClusterId = 77u;

    const auto createBuffer = [&cmdList](
                                  const char* const name,
                                  const gp::UInt64 bytes,
                                  const resource::BufferUsageFlags usage,
                                  const sync::ResourceAccess initialState
                              ) -> resource::BufferRef
    {
        resource::BufferCreateDesc desc =
            resource::BufferCreateDesc::create(name, static_cast<gp::UInt32>(bytes), 0u, usage);
        desc.initialState = initialState;
        return cmdList.createBuffer(desc);
    };
    const resource::BufferRef work = createBuffer(
        "ClusterOpWork",
        kWorkBytes,
        resource::BufferUsageFlags::StructuredBuffer | resource::BufferUsageFlags::ShaderDeviceAddress |
            resource::BufferUsageFlags::KeepCPUAccessible,
        sync::ResourceAccess::CopyDest
    );
    const resource::BufferRef clasData = createBuffer(
        "ClusterOpClasData",
        clasSize.resultMaxSizeInBytes,
        resource::BufferUsageFlags::AccelerationStructure | resource::BufferUsageFlags::ShaderDeviceAddress,
        sync::ResourceAccess::BVHWrite
    );
    const resource::BufferRef blasData = createBuffer(
        "ClusterOpBlasData",
        blasSize.resultMaxSizeInBytes,
        resource::BufferUsageFlags::AccelerationStructure | resource::BufferUsageFlags::ShaderDeviceAddress,
        sync::ResourceAccess::BVHWrite
    );
    const resource::BufferRef scratch = createBuffer(
        "ClusterOpScratch",
        // The backend rounds the scratch start up to the device alignment.
        gp::math::max(clasSize.scratchSizeInBytes, blasSize.scratchSizeInBytes) +
            rhi::getRHIGlobals().rayTracing.clusterDataAlignment + 16u,
        resource::BufferUsageFlags::RayTracingScratch | resource::BufferUsageFlags::ShaderDeviceAddress,
        sync::ResourceAccess::UAVCompute
    );
    ASSERT_TRUE(work.isValid() && clasData.isValid() && blasData.isValid() && scratch.isValid());
    const gp::UInt64 workAddress = work->getDeviceAddress();
    ASSERT_NE(workAddress, 0u);

    // One triangle at z = 2 under the origin ray, indexed with 8-bit indices.
    gp::UInt8 records[kWorkBytes] = {};
    const gp::UInt32 one = 1u;
    gp::memory::copyMemory(records + kClasCountOffset, &one, sizeof(one));
    gp::memory::copyMemory(records + kBlasCountOffset, &one, sizeof(one));
    const gp::Float32 vertices[9] = { -1.0f, -1.0f, 2.0f, 3.0f, -1.0f, 2.0f, -1.0f, 3.0f, 2.0f };
    gp::memory::copyMemory(records + kVertexOffset, vertices, sizeof(vertices));
    const gp::UInt8 indices[3] = { 0u, 1u, 2u };
    gp::memory::copyMemory(records + kIndexOffset, indices, sizeof(indices));

    resource::RayTracingClusterTriangleDesc clasDesc{};
    clasDesc.clusterId = kClusterId;
    clasDesc.packedCounts = 1u | (3u << 9u) | (1u << 24u);
    clasDesc.geometryIndexAndFlags = 4u << 29u;
    clasDesc.indexBufferStride = 1u;
    clasDesc.vertexBufferStride = 12u;
    clasDesc.indexBuffer = workAddress + kIndexOffset;
    clasDesc.vertexBuffer = workAddress + kVertexOffset;
    gp::memory::copyMemory(records + kClasDescOffset, &clasDesc, sizeof(clasDesc));

    resource::RayTracingClusterBlasDesc blasDesc{};
    blasDesc.clusterReferencesCount = 1u;
    blasDesc.clusterReferencesStride = 8u;
    blasDesc.clusterReferences = workAddress + kClasAddressOffset;
    gp::memory::copyMemory(records + kBlasDescOffset, &blasDesc, sizeof(blasDesc));

    const gp::UInt64 blasAddress = blasData->getDeviceAddress();
    gp::memory::copyMemory(records + kBlasAddressOffset, &blasAddress, sizeof(blasAddress));
    {
        void* const dst = cmdList.lockBuffer(work.get(), 0u, kWorkBytes, resource::ResourceLockMode::WriteOnly);
        ASSERT_NE(dst, nullptr);
        gp::memory::copyMemory(dst, records, kWorkBytes);
        cmdList.unlockBuffer(work.get());
    }
    cmdList.transition(sync::TransitionInfo(work.get(), sync::ResourceAccess::CopyDest, sync::ResourceAccess::BVHRead));

    // 3. Build the CLAS, then the BLAS that references the CLAS address the first operation wrote.
    resource::RayTracingClusterOperationParams clasOp{};
    clasOp.initializer = clasInit;
    clasOp.inputCount = work.get();
    clasOp.inputCountOffset = kClasCountOffset;
    clasOp.inputs = work.get();
    clasOp.inputsOffset = kClasDescOffset;
    clasOp.scratch = scratch.get();
    clasOp.scratchOffset = 16u;   // Deliberately off the device alignment: the backend rounds it up.
    clasOp.resultData = clasData.get();
    clasOp.resultAddresses = work.get();
    clasOp.resultAddressesOffset = kClasAddressOffset;
    cmdList.executeMultiIndirectClusterOperation(clasOp);

    resource::RayTracingClusterOperationParams blasOp{};
    blasOp.initializer = blasInit;
    blasOp.inputCount = work.get();
    blasOp.inputCountOffset = kBlasCountOffset;
    blasOp.inputs = work.get();
    blasOp.inputsOffset = kBlasDescOffset;
    blasOp.scratch = scratch.get();
    blasOp.scratchOffset = 16u;   // Deliberately off the device alignment: the backend rounds it up.
    blasOp.resultAddresses = work.get();
    blasOp.resultAddressesOffset = kBlasAddressOffset;
    blasOp.resultSizes = work.get();
    blasOp.resultSizesOffset = kBlasSizeOffset;
    cmdList.executeMultiIndirectClusterOperation(blasOp);

    // 4. TLAS over the clustered BLAS, then the inline ray query probe.
    resource::RayTracingSceneInitializer tlasInit{};
    tlasInit.debugName = gp::Name("ClusterOpTLAS");
    tlasInit.maxInstances = 1u;
    const resource::RayTracingSceneRef tlas = rhi->createRayTracingScene(tlasInit);
    ASSERT_TRUE(tlas.isValid());
    resource::RayTracingInstanceDesc inst{};
    inst.setCustomIndexAndMask(5u, 0xFFu);
    inst.setSbtOffsetAndFlags(0u, resource::RayTracingInstanceFlags::TriangleCullDisable);
    inst.accelerationStructureReference = blasAddress;
    const resource::BufferRef instBuf = createBuffer(
        "ClusterOpInstances",
        sizeof(inst),
        resource::BufferUsageFlags::StructuredBuffer | resource::BufferUsageFlags::ShaderDeviceAddress |
            resource::BufferUsageFlags::KeepCPUAccessible,
        sync::ResourceAccess::CopyDest
    );
    ASSERT_TRUE(instBuf.isValid());
    {
        void* const dst = cmdList.lockBuffer(instBuf.get(), 0u, sizeof(inst), resource::ResourceLockMode::WriteOnly);
        ASSERT_NE(dst, nullptr);
        gp::memory::copyMemory(dst, &inst, sizeof(inst));
        cmdList.unlockBuffer(instBuf.get());
    }
    cmdList.transition(
        sync::TransitionInfo(instBuf.get(), sync::ResourceAccess::CopyDest, sync::ResourceAccess::BVHRead)
    );
    const resource::BufferRef tlasScratch = createBuffer(
        "ClusterOpTlasScratch",
        rhi->calcRayTracingSceneSize(tlasInit).buildScratchSize + 4096u,
        resource::BufferUsageFlags::RayTracingScratch | resource::BufferUsageFlags::ShaderDeviceAddress,
        sync::ResourceAccess::UAVCompute
    );
    ASSERT_TRUE(tlasScratch.isValid());
    const resource::RayTracingSceneBuildParams tlasBuild{
        tlas.get(), instBuf.get(), 0u, 1u, resource::RayTracingBuildMode::Build
    };
    cmdList.buildRayTracingScene(tlasBuild, tlasScratch.get(), 0u);
    cmdList.transition(sync::TransitionInfo(tlas.get(), sync::ResourceAccess::BVHWrite, sync::ResourceAccess::BVHRead));

    resource::BufferCreateDesc outDesc = resource::BufferCreateDesc::createStructured(
        "ClusterOpHitOut",
        static_cast<gp::UInt32>(sizeof(RayHitResultGpu)),
        static_cast<gp::UInt32>(sizeof(RayHitResultGpu))
    );
    outDesc.usage |= resource::BufferUsageFlags::UnorderedAccess | resource::BufferUsageFlags::KeepCPUAccessible;
    outDesc.initialState = sync::ResourceAccess::UAVCompute;
    const resource::BufferRef outBuf = cmdList.createBuffer(outDesc);
    ASSERT_TRUE(outBuf.isValid());
    const view::UnorderedAccessViewRef outUav = cmdList.createUnorderedAccessView(
        outBuf.get(),
        view::ViewDesc::createBufferUAV()
            .setType(view::BufferViewType::Structured)
            .setStride(sizeof(RayHitResultGpu))
            .setNumElements(1u)
            .asViewDesc()
    );
    const shader::ComputeShaderRef probeCS = rhi->createComputeShader(
        gp::ConstVectorView<gp::UInt8>(kRayQueryProbeCSBlob, sizeof(kRayQueryProbeCSBlob)), shader::ShaderHash{}
    );
    ASSERT_TRUE(outUav.isValid() && probeCS.isValid());
    const pipeline::ComputePipelineStateRef probePSO = rhi->createComputePipelineState(probeCS.get());
    ASSERT_TRUE(probePSO.isValid());

    cmdList.setComputePipelineState(probePSO.get());
    RayQueryParamsGpu params{};
    params.tlasIndex = tlas->getBindlessHandle().getIndex();
    params.rayDir[2] = 1.0f;
    params.tMax = 100.0f;
    shader::BatchedShaderParameters& batched = cmdList.getScratchShaderParameters();
    batched.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
    batched.setUAVParameter(1u, outUav.get());
    cmdList.setBatchedShaderParameters(probeCS.get(), batched);
    cmdList.dispatchComputeShader(1u, 1u, 1u);
    cmdList.transition(
        sync::TransitionInfo(outBuf.get(), sync::ResourceAccess::UAVCompute, sync::ResourceAccess::CopySrc)
    );
    cmdList.transition(sync::TransitionInfo(work.get(), sync::ResourceAccess::BVHRead, sync::ResourceAccess::CopySrc));
    cmdList.immediateFlush(command::ImmediateFlushType::FlushRHIThreadFlushResources);

    // 5. The operations wrote a CLAS address and the BLAS size, and the ray hits the clustered triangle.
    {
        const void* const ptr = cmdList.lockBuffer(work.get(), 0u, kWorkBytes, resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(records, ptr, kWorkBytes);
        cmdList.unlockBuffer(work.get());
        gp::UInt64 clasAddress = 0u;
        gp::memory::copyMemory(&clasAddress, records + kClasAddressOffset, sizeof(clasAddress));
        gp::UInt32 blasBytes = 0u;
        gp::memory::copyMemory(&blasBytes, records + kBlasSizeOffset, sizeof(blasBytes));
        EXPECT_GE(clasAddress, clasData->getDeviceAddress());
        EXPECT_LT(clasAddress, clasData->getDeviceAddress() + clasSize.resultMaxSizeInBytes);
        EXPECT_GT(blasBytes, 0u);
        EXPECT_LE(blasBytes, blasSize.resultMaxSizeInBytes);
    }
    {
        const void* const ptr =
            cmdList.lockBuffer(outBuf.get(), 0u, sizeof(RayHitResultGpu), resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(ptr, nullptr);
        RayHitResultGpu hit{};
        gp::memory::copyMemory(&hit, ptr, sizeof(hit));
        cmdList.unlockBuffer(outBuf.get());
        EXPECT_EQ(hit.hit, 1u);
        EXPECT_EQ(hit.instanceCustomIndex, 5u);
        EXPECT_EQ(hit.primitiveIndex, 0u);
        EXPECT_NEAR(hit.tHit, 2.0f, 1e-3f);
    }
    EXPECT_EQ(validation::getValidationFailureCount(), 0u)
        << "ValidationRHI reported error: " << validation::getLastValidationFailureMessage().cString();
}

TEST(VulkanRayTracingTest, ValidationRHICatchesMissingBvhWriteBarrier)
{
    ScopedVulkanValidationRHI rhiScope{};
    if (!rhiScope.isInitialized() || !getRHIGlobals().rayTracing.supported)
    {
        GTEST_SKIP() << "Vulkan hardware ray tracing unavailable on this host.";
    }

    DynamicRHI* const rhi = getDynamicRHI();
    command::CommandListImmediate& cmdList = command::getCommandListExecutor().getImmediateCommandList();

    const gp::Float32 vertices[9] = { 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f };
    resource::BufferCreateDesc vbDesc = resource::BufferCreateDesc::create(
        "RtBarrierTestVB",
        static_cast<gp::UInt32>(sizeof(vertices)),
        12u,
        resource::BufferUsageFlags::VertexBuffer | resource::BufferUsageFlags::ShaderDeviceAddress |
            resource::BufferUsageFlags::KeepCPUAccessible
    );
    vbDesc.initialState = sync::ResourceAccess::BVHRead;
    resource::BufferRef vb = cmdList.createBuffer(vbDesc);
    ASSERT_TRUE(vb.isValid());

    resource::RayTracingGeometryInitializer blasInit{};
    blasInit.debugName = gp::Name("RtBarrierBLAS");
    blasInit.buildFlags = resource::RayTracingBuildFlags::FastBuild | resource::RayTracingBuildFlags::AllowUpdate;
    resource::RayTracingGeometrySegment seg{};
    seg.vertexBuffer = vb.get();
    seg.vertexStride = 12u;
    seg.vertexCount = 3u;
    seg.primitiveCount = 1u;
    seg.indexStride = 0u;
    blasInit.segments.pushBack(seg);

    resource::RayTracingGeometryRef blas = rhi->createRayTracingGeometry(blasInit);
    ASSERT_TRUE(blas.isValid());

    resource::BufferCreateDesc scratchDesc = resource::BufferCreateDesc::create(
        "RtBarrierScratch",
        static_cast<gp::UInt32>(blas->getSizeInfo().buildScratchSize + 4096u),
        0u,
        resource::BufferUsageFlags::RayTracingScratch | resource::BufferUsageFlags::ShaderDeviceAddress
    );
    scratchDesc.initialState = sync::ResourceAccess::UAVCompute;
    resource::BufferRef scratch = cmdList.createBuffer(scratchDesc);
    ASSERT_TRUE(scratch.isValid());

    // Transition BLAS to BVHRead, then intentionally build into it WITHOUT transitioning back to BVHWrite!
    cmdList.transition(sync::TransitionInfo(blas.get(), sync::ResourceAccess::BVHWrite, sync::ResourceAccess::BVHRead));
    const resource::RayTracingGeometryBuildParams badBuild{ blas.get(), resource::RayTracingBuildMode::Build, nullptr };
    cmdList.buildAccelerationStructures(
        gp::ConstVectorView<resource::RayTracingGeometryBuildParams>(&badBuild, 1u), scratch.get(), 0u
    );
    cmdList.immediateFlush(command::ImmediateFlushType::FlushRHIThreadFlushResources);

    EXPECT_GT(validation::getValidationFailureCount(), 0u);
    validation::clearValidationFailures();
}

}   // namespace gp::rhi::vulkan::tests
