// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/reflections/GiReflections.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "CoreMinimal.hpp"
#include "execution/RDGHost.hpp"
#include "gi/reflections/GiReflectionsTypes.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "transfer/RDGClearPasses.hpp"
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

TEST(GiReflectionsTest, HistoryLifecycleAndFrameAdvance)
{
    GiReflectionsHistory history{};
    EXPECT_FALSE(history.hasValidHistory());
    EXPECT_EQ(history.getCurrentTexture(), nullptr);
    history.advanceFrame();
    EXPECT_FALSE(history.hasValidHistory());
}

TEST(GiReflectionsGpuTest, MirrorAndGlossyTraceWithSpatiotemporalDenoiseRunsOnVulkan)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rdg::RDGHost host{};
    rdg::RDGHostDesc hostDesc{};
    hostDesc.width = 64u;
    hostDesc.height = 64u;
    hostDesc.backBufferFormat = rhi::PixelFormat::R8G8B8A8_UNorm;
    hostDesc.createViewport = false;
    ASSERT_TRUE(host.initialize(hostDesc));

    const rdg::ShaderAssetHandle traceShader =
        compileAndRegisterCS(host.getShaderRegistry(), "gi/reflections/GiReflectionTrace.hlsl", "traceReflectionsCS");
    const rdg::ShaderAssetHandle denoiseShader = compileAndRegisterCS(
        host.getShaderRegistry(), "gi/reflections/GiReflectionDenoise.hlsl", "denoiseReflectionsCS"
    );
    ASSERT_TRUE(traceShader.isValid() && denoiseShader.isValid());
    const rdg::PipelineHandle tracePipe = host.getPSOCache().registerComputePipeline(traceShader);
    const rdg::PipelineHandle denoisePipe = host.getPSOCache().registerComputePipeline(denoiseShader);

    GiReflectionsHistory history{};
    UInt32 frameCounter = 0u;
    bool sawHistory = false;

    const math::Matrix4x4F proj = math::Matrix4x4F::perspectiveInfiniteReverseZLH(1.0f, 1.0f, 0.1f);
    const math::Matrix4x4F view = math::Matrix4x4F::lookAtLH(
        math::Vector3F(0.0f, 2.0f, -4.0f), math::Vector3F(0.0f, 1.0f, 0.0f), math::Vector3F(0.0f, 1.0f, 0.0f)
    );
    const math::Matrix4x4F vp = view * proj;
    math::Matrix4x4F invVp = math::Matrix4x4F::identity();
    static_cast<void>(vp.tryInverse(invVp));

    struct ReflState
    {
        rdg::RDGHost* host{ nullptr };
        GiReflectionsHistory* history{ nullptr };
        UInt32* frameCounter{ nullptr };
        bool* sawHistory{ nullptr };
        math::Matrix4x4F vp{};
        math::Matrix4x4F invVp{};
        rdg::ShaderAssetHandle traceShader{};
        rdg::ShaderAssetHandle denoiseShader{};
        rdg::PipelineHandle tracePipe{};
        rdg::PipelineHandle denoisePipe{};
    };

    ReflState state{ &host, &history,    &frameCounter, &sawHistory, vp,
                     invVp, traceShader, denoiseShader, tracePipe,   denoisePipe };

    const rdg::RDGFeatureId featureId = rdg::RDGHost::makeFeatureId("tests/gi-reflections");
    host.getPassRegistry().registerPass(
        featureId,
        [](rdg::RDGBuilder& builder, rdg::RDGTextureHandle, void* const userData) noexcept -> void
    {
        ReflState& st = *static_cast<ReflState*>(userData);
        constexpr rhi::resource::TextureCreateFlags kFlags =
            rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;
        const rdg::RDGTextureHandle depthTex = builder.createTexture(
            "ReflDepth",
            rhi::resource::TextureCreateDesc::create2D("ReflDepth", 64, 64, rhi::PixelFormat::R32_Float)
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle normalTex = builder.createTexture(
            "ReflNormal",
            rhi::resource::TextureCreateDesc::create2D("ReflNormal", 64, 64, rhi::PixelFormat::R16G16B16A16_Float)
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle mrTex = builder.createTexture(
            "ReflMR",
            rhi::resource::TextureCreateDesc::create2D("ReflMR", 64, 64, rhi::PixelFormat::R16G16B16A16_Float)
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle colorPrev = builder.createTexture(
            "ReflColorPrev",
            rhi::resource::TextureCreateDesc::create2D("ReflColorPrev", 64, 64, rhi::PixelFormat::R16G16B16A16_Float)
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle velTex = builder.createTexture(
            "ReflVel",
            rhi::resource::TextureCreateDesc::create2D("ReflVel", 64, 64, rhi::PixelFormat::R16G16B16A16_Float)
                .setFlags(kFlags)
        );

        const rdg::RDGTextureHandle aovTex = builder.createTexture(
            "ReflAov",
            rhi::resource::TextureCreateDesc::create2D("ReflAov", 64, 64, rhi::PixelFormat::R32G32_UInt)
                .setFlags(kFlags)
        );
        rhi::resource::BufferDesc tableDesc{};
        tableDesc.size = static_cast<UInt32>(sizeof(GpuMaterial));
        tableDesc.stride = static_cast<UInt32>(sizeof(GpuMaterial));
        tableDesc.usage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                          rhi::resource::BufferUsageFlags::ShaderResource |
                          rhi::resource::BufferUsageFlags::UnorderedAccess;
        const rdg::RDGBufferHandle materialTable = builder.createBuffer("ReflMaterials", tableDesc);

        // No material anywhere: every pixel keeps its plain base slab.
        static_cast<void>(rdg::addClearUavPass(builder, aovTex, rhi::resource::UIntVector4{}));
        static_cast<void>(rdg::addClearUavPass(builder, depthTex, math::Vector4<Float32>(0.5f, 0.0f, 0.0f, 0.0f)));
        static_cast<void>(rdg::addClearUavPass(builder, normalTex, math::Vector4<Float32>(0.5f, 1.0f, 0.5f, 1.0f)));
        static_cast<void>(rdg::addClearUavPass(builder, mrTex, math::Vector4<Float32>(1.0f, 0.02f, 1.0f, 1.0f)));
        static_cast<void>(rdg::addClearUavPass(builder, colorPrev, math::Vector4<Float32>(0.9f, 0.4f, 0.2f, 1.0f)));
        static_cast<void>(rdg::addClearUavPass(builder, velTex, math::Vector4<Float32>(0.0f, 0.0f, 0.0f, 0.0f)));

        GiReflectionsInputs inputs{};
        inputs.sceneDepth = depthTex;
        inputs.worldNormal = normalTex;
        inputs.metallicRoughness = mrTex;
        inputs.materialAov = aovTex;
        inputs.materialTable = materialTable;
        inputs.sceneColorPrev = colorPrev;
        inputs.velocity = velTex;
        inputs.prevSceneDepth = depthTex;
        inputs.hasPrevViewProj = true;
        inputs.viewProj = st.vp;
        inputs.prevViewProj = st.vp;
        inputs.invViewProj = st.invVp;
        inputs.cameraPosition = math::Vector3F(0.0f, 2.0f, -4.0f);
        inputs.width = 64u;
        inputs.height = 64u;
        inputs.frameIndex = *st.frameCounter;
        inputs.traceShader = { &st.host->getShaderRegistry(), &st.host->getPSOCache(), st.traceShader, st.tracePipe };
        inputs.denoiseShader = {
            &st.host->getShaderRegistry(), &st.host->getPSOCache(), st.denoiseShader, st.denoisePipe
        };

        const GiReflectionsFrameData reflData = addGiReflectionsPasses(builder, *st.history, inputs);
        EXPECT_TRUE(reflData.isValid());
        if (reflData.hasValidHistory)
        {
            *st.sawHistory = true;
        }
        builder.addPass<int>(
            "ReflSink",
            rdg::RDGPassFlags::Compute | rdg::RDGPassFlags::NeverCull,
            [&reflData](rdg::RDGPassBuilder& pb, int&) noexcept
        {
            pb.readTexture(reflData.denoisedReflections, rhi::sync::ResourceAccess::SRVCompute);
        },
            [](const rdg::RDGPassExecutionContext&, const int&) noexcept
        {
        }
        );
    },
        &state
    );

    for (UInt32 f = 0u; f < 2u; ++f)
    {
        frameCounter = f;
        static_cast<void>(host.beginFrame());
        ASSERT_TRUE(host.endFrame(nullptr, false));
        rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        history.advanceFrame();
    }

    EXPECT_TRUE(sawHistory);
    history.release();
    host.getPassRegistry().unregisterFeature(featureId);
    host.shutdown();
}

}   // namespace gp::renderer::tests
