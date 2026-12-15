// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/radiancecache/RadianceCache.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "CoreMinimal.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "execution/RDGHost.hpp"
#include "gi/radiancecache/RadianceCacheTypes.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/Memory.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "sync/TransitionDesc.hpp"   // IWYU pragma: keep
#include "transfer/RDGCopyPasses.hpp"
#include "views/ViewDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

struct RadianceCacheQueryGlobals
{
    RadianceCacheParamsGpu cacheParams{};
    UInt32 queryCount[4]{};
};

GP_BEGIN_SHADER_PARAMS(RadianceCacheQueryShaderParams)
GP_CONSTANTS(RadianceCacheQueryGlobals, globals)
GP_TEXTURE(gProbeRadianceAtlas)
GP_SRV_BUFFER(gQueryPosAndDir)
GP_UAV_BUFFER(gQueryOutRadiance)
GP_END_SHADER_PARAMS()

[[nodiscard]] rdg::ShaderAssetHandle compileAndRegisterCS(
    rdg::RuntimeShaderRegistry& registry, const gp::StringView path, const gp::StringView entry
) noexcept
{
    shaderc::ShaderCompileResult res{};
    if (!compileTestShaderResult(
            path, entry, rhi::shader::ShaderFrequency::Compute, shaderc::ShaderModel::SM_6_0, gp::StringView{}, res
        ))
    {
        return {};
    }
    rdg::RDGShaderBindingTable table{};
    shaderc::ShaderReflectionBridge::buildBindingTable(res.reflection, table);
    return registry.registerShader(
        rhi::shader::ShaderFrequency::Compute,
        gp::ConstVectorView<gp::UInt8>(res.bytecode.data(), res.bytecode.size()),
        res.codeHash,
        table
    );
}

}   // namespace

TEST(RadianceCacheTest, ToroidalClipmapScrollPreservesStationaryWorldProbes)
{
    RadianceCacheDesc desc{};
    desc.gridResolution = 8u;
    desc.levelCount = 3u;
    desc.baseHalfExtent = 8.0f;
    desc.extentScale = 2.0f;

    RadianceCache cache(desc);
    cache.update(math::Vector3F(0.0f, 0.0f, 0.0f), 0u);
    EXPECT_TRUE(cache.getClipmap().isInitialized());

    const math::Vector3F fixedWorldPoint(2.5f, 1.5f, -1.5f);
    UInt32 logical0[3]{};
    UInt32 phys0[3]{};
    ASSERT_TRUE(cache.getClipmap().worldToLogicalVoxel(0u, fixedWorldPoint, logical0));
    ASSERT_TRUE(cache.getClipmap().logicalToPhysical(0u, logical0[0], logical0[1], logical0[2], phys0));

    // Move camera by 2 voxels along +X and -1 voxel along Z.
    cache.update(math::Vector3F(4.0f, 0.0f, -2.0f), 1u);
    UInt32 logical1[3]{};
    UInt32 phys1[3]{};
    ASSERT_TRUE(cache.getClipmap().worldToLogicalVoxel(0u, fixedWorldPoint, logical1));
    ASSERT_TRUE(cache.getClipmap().logicalToPhysical(0u, logical1[0], logical1[1], logical1[2], phys1));

    // Toroidal invariant: stationary world probe keeps the exact same physical texel coordinate!
    EXPECT_EQ(phys0[0], phys1[0]);
    EXPECT_EQ(phys0[1], phys1[1]);
    EXPECT_EQ(phys0[2], phys1[2]);
}

TEST(RadianceCacheGpuTest, LongRangeBounceRemainsStableUnderCameraMotionOnVulkan)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rdg::RDGHost host{};
    rdg::RDGHostDesc hostDesc{};
    hostDesc.width = 32u;
    hostDesc.height = 32u;
    hostDesc.backBufferFormat = rhi::PixelFormat::R8G8B8A8_UNorm;
    hostDesc.createViewport = false;
    ASSERT_TRUE(host.initialize(hostDesc));

    const rdg::ShaderAssetHandle traceShader = compileAndRegisterCS(
        host.getShaderRegistry(), "gi/radiancecache/RadianceCacheTrace.hlsl", "traceWorldProbesCS"
    );
    const rdg::ShaderAssetHandle queryShader = compileAndRegisterCS(
        host.getShaderRegistry(), "gi/radiancecache/RadianceCacheQuery.hlsl", "queryRadianceCacheCS"
    );
    ASSERT_TRUE(traceShader.isValid() && queryShader.isValid());
    const rdg::PipelineHandle tracePipe = host.getPSOCache().registerComputePipeline(traceShader);
    const rdg::PipelineHandle queryPipe = host.getPSOCache().registerComputePipeline(queryShader);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    constexpr UInt32 kQueryCount = 4u;
    const Float32 queryInputData[kQueryCount * 8u] = {
        2.5f,  1.5f, -1.5f, 0.0f, 0.0f, 1.0f,  0.0f, 0.0f,   // Upward ray
        2.5f,  1.5f, -1.5f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f,   // Downward bounce ray
        -1.0f, 2.0f, 2.0f,  0.0f, 1.0f, 0.2f,  0.0f, 0.0f,   // Sideways ray
        0.5f,  0.5f, 0.5f,  0.0f, 0.0f, 0.7f,  0.7f, 0.0f    // Diagonal ray
    };

    rhi::resource::BufferCreateDesc inDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RadianceCacheTest.QueryIn", sizeof(queryInputData), static_cast<UInt32>(sizeof(Float32) * 4u)
    );
    inDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    inDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef queryInBuf = cmdList.createBuffer(inDesc);
    ASSERT_TRUE(queryInBuf.isValid());
    {
        void* const ptr = cmdList.lockBuffer(
            queryInBuf.get(), 0u, sizeof(queryInputData), rhi::resource::ResourceLockMode::WriteOnly
        );
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(ptr, queryInputData, sizeof(queryInputData));
        cmdList.unlockBuffer(queryInBuf.get());
    }

    rhi::resource::BufferCreateDesc rbDesc = rhi::resource::BufferCreateDesc::createStructured(
        "RadianceCacheTest.QueryOut",
        kQueryCount * static_cast<UInt32>(sizeof(Float32) * 4u),
        static_cast<UInt32>(sizeof(Float32) * 4u)
    );
    rbDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    rbDesc.initialState = rhi::sync::ResourceAccess::CopyDest;
    const rhi::resource::BufferRef queryRbBuf = cmdList.createBuffer(rbDesc);
    ASSERT_TRUE(queryRbBuf.isValid());

    RadianceCacheDesc cacheDesc{};
    cacheDesc.gridResolution = 8u;
    cacheDesc.levelCount = 3u;
    cacheDesc.baseHalfExtent = 8.0f;
    RadianceCache cache(cacheDesc);

    struct State
    {
        rdg::RDGHost* host{ nullptr };
        RadianceCache* cache{ nullptr };
        rhi::resource::Buffer* queryIn{ nullptr };
        rhi::resource::Buffer* queryRb{ nullptr };
        rdg::ShaderAssetHandle traceShader{};
        rdg::ShaderAssetHandle queryShader{};
        rdg::PipelineHandle tracePipe{};
        rdg::PipelineHandle queryPipe{};
    };

    State state{ &host, &cache, queryInBuf.get(), queryRbBuf.get(), traceShader, queryShader, tracePipe, queryPipe };

    const rdg::RDGFeatureId featureId = rdg::RDGHost::makeFeatureId("tests/radiance-cache-stability");
    host.getPassRegistry().registerPass(
        featureId,
        [](rdg::RDGBuilder& builder, rdg::RDGTextureHandle, void* const userData) noexcept -> void
    {
        State& st = *static_cast<State*>(userData);
        RadianceCacheUpdateInputs upd{};
        upd.traceShader = { &st.host->getShaderRegistry(), &st.host->getPSOCache(), st.traceShader, st.tracePipe };
        const RadianceCacheFrameData rcData = addRadianceCacheUpdatePass(builder, *st.cache, upd);
        ASSERT_TRUE(rcData.isValid());

        const rdg::RDGBufferHandle qIn = builder.importExternalBuffer(
            "RCQueryIn", st.queryIn, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::SRVCompute
        );
        rhi::resource::BufferDesc outDesc{};
        outDesc.size = kQueryCount * static_cast<UInt32>(sizeof(Float32) * 4u);
        outDesc.stride = static_cast<UInt32>(sizeof(Float32) * 4u);
        outDesc.usage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                        rhi::resource::BufferUsageFlags::ShaderResource |
                        rhi::resource::BufferUsageFlags::UnorderedAccess;
        const rdg::RDGBufferHandle qOut = builder.createBuffer("RCQueryOut", outDesc);

        RadianceCacheQueryShaderParams qParams{};
        qParams.globals.cacheParams = rcData.gpuParams;
        qParams.globals.queryCount[0] = kQueryCount;
        qParams.gProbeRadianceAtlas = rcData.probeRadianceAtlas;
        qParams.gQueryPosAndDir = builder.createSRV(
            qIn,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(static_cast<UInt32>(sizeof(Float32) * 4u))
                .setNumElements(kQueryCount * 2u)
                .asViewDesc()
        );
        qParams.gQueryOutRadiance = builder.createUAV(
            qOut,
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(static_cast<UInt32>(sizeof(Float32) * 4u))
                .setNumElements(kQueryCount)
                .asViewDesc()
        );
        static_cast<void>(rdg::addComputePass(
            builder,
            "RadianceCacheQuery",
            qParams,
            rdg::RDGComputeShader{
              &st.host->getShaderRegistry(), &st.host->getPSOCache(), st.queryShader, st.queryPipe },
            rdg::RDGGroupCount{ 1u, 1u, 1u },
            rdg::RDGPassFlags::Compute
        ));

        const rdg::RDGBufferHandle rbHandle = builder.importExternalBuffer(
            "RCQueryRb", st.queryRb, rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::CopyDest
        );
        rdg::addCopyBufferPass(builder, qOut, rbHandle);
    },
        &state
    );

    Float32 frame0Results[kQueryCount * 4u]{};
    Float32 frame1Results[kQueryCount * 4u]{};

    // Frame 0: camera at origin.
    cache.update(math::Vector3F(0.0f, 1.0f, 0.0f), 0u);
    static_cast<void>(host.beginFrame());
    ASSERT_TRUE(host.endFrame(nullptr, false));
    cmdList.blockUntilGPUIdle(true);
    {
        const void* const ptr =
            cmdList.lockBuffer(queryRbBuf.get(), 0u, sizeof(frame0Results), rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(frame0Results, ptr, sizeof(frame0Results));
        cmdList.unlockBuffer(queryRbBuf.get());
    }

    // Frame 1: camera moves to (4, 1, -2); stationary world queries must remain stable!
    cache.update(math::Vector3F(4.0f, 1.0f, -2.0f), 1u);
    static_cast<void>(host.beginFrame());
    ASSERT_TRUE(host.endFrame(nullptr, false));
    cmdList.blockUntilGPUIdle(true);
    {
        const void* const ptr =
            cmdList.lockBuffer(queryRbBuf.get(), 0u, sizeof(frame1Results), rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(frame1Results, ptr, sizeof(frame1Results));
        cmdList.unlockBuffer(queryRbBuf.get());
    }

    for (UInt32 i = 0u; i < kQueryCount * 4u; ++i)
    {
        EXPECT_NEAR(frame0Results[i], frame1Results[i], 1e-3f) << "Channel " << i << " drifted under camera motion";
    }
    // Verify upward ray is brighter than downward ground bounce.
    EXPECT_GT(frame0Results[2], frame0Results[6]);

    cache.release();
    host.getPassRegistry().unregisterFeature(featureId);
    host.shutdown();
}

}   // namespace gp::renderer::tests
