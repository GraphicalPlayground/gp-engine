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
