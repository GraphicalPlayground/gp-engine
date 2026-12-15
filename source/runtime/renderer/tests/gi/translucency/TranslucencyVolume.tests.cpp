// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/translucency/TranslucencyVolume.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "CoreMinimal.hpp"
#include "execution/RDGHost.hpp"
#include "gi/radiancecache/RadianceCache.hpp"
#include "gi/translucency/TranslucencyVolumeTypes.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "RHIPixelFormat.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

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

TEST(TranslucencyVolumeGpuTest, InjectsRadianceCacheIntoFroxelSh2VolumeOnVulkan)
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

    const rdg::ShaderAssetHandle rcShader = compileAndRegisterCS(
        host.getShaderRegistry(), "gi/radiancecache/RadianceCacheTrace.hlsl", "traceWorldProbesCS"
    );
    const rdg::ShaderAssetHandle injectShader = compileAndRegisterCS(
        host.getShaderRegistry(), "gi/translucency/TranslucencyVolumeInject.hlsl", "injectSh2VolumeCS"
    );
    ASSERT_TRUE(rcShader.isValid() && injectShader.isValid());
    const rdg::PipelineHandle rcPipe = host.getPSOCache().registerComputePipeline(rcShader);
    const rdg::PipelineHandle injectPipe = host.getPSOCache().registerComputePipeline(injectShader);

    RadianceCacheDesc rcDesc{};
    rcDesc.gridResolution = 8u;
    rcDesc.levelCount = 2u;
    rcDesc.baseHalfExtent = 16.0f;
    RadianceCache cache(rcDesc);
    cache.update(math::Vector3F(0.0f, 2.0f, -4.0f), 0u);

    const math::Matrix4x4F proj = math::Matrix4x4F::perspectiveInfiniteReverseZLH(1.0f, 1.0f, 0.1f);
    const math::Matrix4x4F view = math::Matrix4x4F::lookAtLH(
        math::Vector3F(0.0f, 2.0f, -4.0f), math::Vector3F(0.0f, 2.0f, 4.0f), math::Vector3F(0.0f, 1.0f, 0.0f)
    );
    const math::Matrix4x4F vp = view * proj;
    math::Matrix4x4F invVp = math::Matrix4x4F::identity();
    static_cast<void>(vp.tryInverse(invVp));

    struct State
    {
        rdg::RDGHost* host{ nullptr };
        RadianceCache* cache{ nullptr };
        math::Matrix4x4F invVp{};
        rdg::ShaderAssetHandle rcShader{};
        rdg::ShaderAssetHandle injectShader{};
        rdg::PipelineHandle rcPipe{};
        rdg::PipelineHandle injectPipe{};
    };

    State state{ &host, &cache, invVp, rcShader, injectShader, rcPipe, injectPipe };

    const rdg::RDGFeatureId featureId = rdg::RDGHost::makeFeatureId("tests/translucency-volume-sh2");
    host.getPassRegistry().registerPass(
        featureId,
        [](rdg::RDGBuilder& builder, rdg::RDGTextureHandle, void* const userData) noexcept -> void
    {
        State& st = *static_cast<State*>(userData);
        RadianceCacheUpdateInputs rcInputs{};
        rcInputs.traceShader = { &st.host->getShaderRegistry(), &st.host->getPSOCache(), st.rcShader, st.rcPipe };
        const RadianceCacheFrameData rcData = addRadianceCacheUpdatePass(builder, *st.cache, rcInputs);
        ASSERT_TRUE(rcData.isValid());

        TranslucencyVolumeInputs volInputs{};
        volInputs.radianceCache = rcData;
        volInputs.invViewProj = st.invVp;
        volInputs.dimX = 16u;
        volInputs.dimY = 8u;
        volInputs.dimZ = 16u;
        volInputs.injectShader = {
            &st.host->getShaderRegistry(), &st.host->getPSOCache(), st.injectShader, st.injectPipe
        };
        const TranslucencyVolumeFrameData volData = addTranslucencyVolumePass(builder, volInputs);
        EXPECT_TRUE(volData.isValid());
        EXPECT_EQ(volData.dimX, 16u);
        EXPECT_EQ(volData.dimY, 8u);
        EXPECT_EQ(volData.dimZ, 16u);

        const TranslucencyVolumeFrameData* const bbVol = builder.getBlackboard().tryGet<TranslucencyVolumeFrameData>();
        ASSERT_NE(bbVol, nullptr);
        EXPECT_TRUE(bbVol->isValid());
        EXPECT_EQ(bbVol->shVolumeR, volData.shVolumeR);
        EXPECT_EQ(bbVol->shVolumeG, volData.shVolumeG);
        EXPECT_EQ(bbVol->shVolumeB, volData.shVolumeB);

        builder.addPass<int>(
            "TranslucencySink",
            rdg::RDGPassFlags::Compute | rdg::RDGPassFlags::NeverCull,
            [&volData](rdg::RDGPassBuilder& pb, int&) noexcept
        {
            pb.readTexture(volData.shVolumeR, rhi::sync::ResourceAccess::SRVCompute);
            pb.readTexture(volData.shVolumeG, rhi::sync::ResourceAccess::SRVCompute);
            pb.readTexture(volData.shVolumeB, rhi::sync::ResourceAccess::SRVCompute);
        },
            [](const rdg::RDGPassExecutionContext&, const int&) noexcept
        {
        }
        );
    },
        &state
    );

    static_cast<void>(host.beginFrame());
    ASSERT_TRUE(host.endFrame(nullptr, false));
    rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);

    cache.release();
    host.getPassRegistry().unregisterFeature(featureId);
    host.shutdown();
}

}   // namespace gp::renderer::tests
