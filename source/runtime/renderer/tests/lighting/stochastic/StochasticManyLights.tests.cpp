// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "lighting/stochastic/StochasticManyLights.hpp"
#include "../../support/EnergyLutTestBuilder.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "device/DynamicRHI.hpp"
#include "execution/RDGHost.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "lighting/stochastic/StochasticManyLightsTypes.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include "memory/Memory.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "scene/GpuLight.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "sync/TransitionDesc.hpp"   // IWYU pragma: keep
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

TEST(StochasticManyLightsTest, SampleCapacityIsFixedPerPixelIndependentOfLightCount)
{
    const UInt32 cap = computeStochasticLightSampleCapacity(1280u, 720u);
    EXPECT_EQ(cap, 1280u * 720u * kStochasticLightsSamplesPerPixel);
}

TEST(StochasticManyLightsGpuTest, OneThousandShadowedLightsEvaluateAtFixedPerPixelCostOnVulkan)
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

    const rdg::ShaderAssetHandle sampleShader = compileAndRegisterCS(
        host.getShaderRegistry(), "lighting/stochastic/StochasticManyLightsSample.hlsl", "sampleLightsCS"
    );
    const rdg::ShaderAssetHandle traceShader = compileAndRegisterCS(
        host.getShaderRegistry(), "lighting/stochastic/StochasticManyLightsTrace.hlsl", "traceVisibilityCS"
    );
    const rdg::ShaderAssetHandle denoiseShader = compileAndRegisterCS(
        host.getShaderRegistry(), "lighting/stochastic/StochasticManyLightsDenoise.hlsl", "shadeAndDenoiseCS"
    );
    ASSERT_TRUE(sampleShader.isValid() && traceShader.isValid() && denoiseShader.isValid());

    const rdg::PipelineHandle samplePipe = host.getPSOCache().registerComputePipeline(sampleShader);
    const rdg::PipelineHandle tracePipe = host.getPSOCache().registerComputePipeline(traceShader);
    const rdg::PipelineHandle denoisePipe = host.getPSOCache().registerComputePipeline(denoiseShader);

    // The denoise pass shades with the layered closures: energy LUT + sampler + one material. The material AOV stays
    // cleared (no surface), so every pixel takes the plain slab.
    EnergyLutTestBuilder lutBuilder{};
    ASSERT_TRUE(lutBuilder.build());
    const rhi::pipeline::SamplerStateRef linearClampSampler = rhi::getDynamicRHI()->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    ASSERT_TRUE(linearClampSampler.isValid());

    // Upload 1,024 point lights into a structured GPU buffer.
    constexpr UInt32 kLightCount = 1024u;
    gp::Vector<GpuLight> lights{};
    lights.resize(kLightCount);
    for (UInt32 i = 0u; i < kLightCount; ++i)
    {
        GpuLight& l = lights[i];
        l.type = GpuLightType::Point;
        l.position[0] = -10.0f + static_cast<Float32>(i % 32u) * 0.65f;
        l.position[1] = 2.0f + static_cast<Float32>((i / 32u) % 4u) * 0.5f;
        l.position[2] = -10.0f + static_cast<Float32>(i / 32u) * 0.65f;
        l.range = 8.0f;
        l.color[0] = 4.0f;
        l.color[1] = 3.4f;
        l.color[2] = 2.6f;
    }

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::BufferCreateDesc lightBufDesc = rhi::resource::BufferCreateDesc::createStructured(
        "StochasticManyLightsTest.Lights1024",
        kLightCount * static_cast<UInt32>(sizeof(GpuLight)),
        static_cast<UInt32>(sizeof(GpuLight))
    );
    lightBufDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    lightBufDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef lightsBuf = cmdList.createBuffer(lightBufDesc);
    ASSERT_TRUE(lightsBuf.isValid());
    rhi::resource::BufferCreateDesc materialBufDesc = rhi::resource::BufferCreateDesc::createStructured(
        "StochasticManyLightsTest.Materials",
        static_cast<UInt32>(sizeof(GpuMaterial)),
        static_cast<UInt32>(sizeof(GpuMaterial))
    );
    materialBufDesc.initialState = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::resource::BufferRef materialBuf = cmdList.createBuffer(materialBufDesc);
    ASSERT_TRUE(materialBuf.isValid());
    {
        void* const ptr = cmdList.lockBuffer(
            lightsBuf.get(),
            0u,
            kLightCount * static_cast<UInt32>(sizeof(GpuLight)),
            rhi::resource::ResourceLockMode::WriteOnly
        );
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(ptr, lights.data(), kLightCount * sizeof(GpuLight));
        cmdList.unlockBuffer(lightsBuf.get());
    }

    StochasticManyLightsHistory history{};
    UInt32 frameCounter = 0u;
    bool sawHistory = false;

    const math::Matrix4x4F proj = math::Matrix4x4F::perspectiveInfiniteReverseZLH(1.0f, 1.0f, 0.1f);
    const math::Matrix4x4F view = math::Matrix4x4F::lookAtLH(
        math::Vector3F(0.0f, 3.0f, -6.0f), math::Vector3F(0.0f, 1.0f, 0.0f), math::Vector3F(0.0f, 1.0f, 0.0f)
    );
    const math::Matrix4x4F vp = view * proj;
    math::Matrix4x4F invVp = math::Matrix4x4F::identity();
    static_cast<void>(vp.tryInverse(invVp));

    struct State
    {
        rdg::RDGHost* host{ nullptr };
        StochasticManyLightsHistory* history{ nullptr };
        rhi::resource::Buffer* lightsBuf{ nullptr };
        rhi::resource::Buffer* materialBuf{ nullptr };
        EnergyConservationLut* lut{ nullptr };
        rhi::pipeline::SamplerState* linearClampSampler{ nullptr };
        UInt32* frameCounter{ nullptr };
        bool* sawHistory{ nullptr };
        math::Matrix4x4F vp{};
        math::Matrix4x4F invVp{};
        rdg::ShaderAssetHandle sampleShader{};
        rdg::ShaderAssetHandle traceShader{};
        rdg::ShaderAssetHandle denoiseShader{};
        rdg::PipelineHandle samplePipe{};
        rdg::PipelineHandle tracePipe{};
        rdg::PipelineHandle denoisePipe{};
    };

    State state{ &host,
                 &history,
                 lightsBuf.get(),
                 materialBuf.get(),
                 &lutBuilder.getLut(),
                 linearClampSampler.get(),
                 &frameCounter,
                 &sawHistory,
                 vp,
                 invVp,
                 sampleShader,
                 traceShader,
                 denoiseShader,
                 samplePipe,
                 tracePipe,
                 denoisePipe };

    const rdg::RDGFeatureId featureId = rdg::RDGHost::makeFeatureId("tests/stochastic-many-lights-1024");
    host.getPassRegistry().registerPass(
        featureId,
        [](rdg::RDGBuilder& builder, rdg::RDGTextureHandle, void* const userData) noexcept -> void
    {
        State& st = *static_cast<State*>(userData);
        constexpr rhi::resource::TextureCreateFlags kFlags =
            rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;
        const rdg::RDGTextureHandle depthTex = builder.createTexture(
            "MLDepth",
            rhi::resource::TextureCreateDesc::create2D("MLDepth", 64, 64, rhi::PixelFormat::R32_Float).setFlags(kFlags)
        );
        const rdg::RDGTextureHandle albedoTex = builder.createTexture(
            "MLAlbedo",
            rhi::resource::TextureCreateDesc::create2D("MLAlbedo", 64, 64, rhi::PixelFormat::R16G16B16A16_Float)
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle normalTex = builder.createTexture(
            "MLNormal",
            rhi::resource::TextureCreateDesc::create2D("MLNormal", 64, 64, rhi::PixelFormat::R16G16B16A16_Float)
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle matTex = builder.createTexture(
            "MLMat",
            rhi::resource::TextureCreateDesc::create2D("MLMat", 64, 64, rhi::PixelFormat::R16G16B16A16_Float)
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle velTex = builder.createTexture(
            "MLVel",
            rhi::resource::TextureCreateDesc::create2D("MLVel", 64, 64, rhi::PixelFormat::R16G16B16A16_Float)
                .setFlags(kFlags)
        );

        static_cast<void>(rdg::addClearUavPass(builder, depthTex, math::Vector4<Float32>(0.5f, 0.0f, 0.0f, 0.0f)));
        static_cast<void>(rdg::addClearUavPass(builder, albedoTex, math::Vector4<Float32>(0.8f, 0.8f, 0.8f, 1.0f)));
        static_cast<void>(rdg::addClearUavPass(builder, normalTex, math::Vector4<Float32>(0.5f, 1.0f, 0.5f, 1.0f)));
        static_cast<void>(rdg::addClearUavPass(builder, matTex, math::Vector4<Float32>(0.0f, 0.5f, 1.0f, 1.0f)));
        static_cast<void>(rdg::addClearUavPass(builder, velTex, math::Vector4<Float32>(0.0f, 0.0f, 0.0f, 0.0f)));
        const rdg::RDGTextureHandle materialAovTex = builder.createTexture(
            "MLMaterialAov",
            rhi::resource::TextureCreateDesc::create2D("MLMaterialAov", 64, 64, rhi::PixelFormat::R32G32_UInt)
                .setFlags(kFlags)
        );
        static_cast<void>(
            rdg::addClearUavPass(builder, materialAovTex, math::Vector4<Float32>(0.0f, 0.0f, 0.0f, 0.0f))
        );

        const rdg::RDGBufferHandle lightsHandle = builder.importExternalBuffer(
            "Lights1024", st.lightsBuf, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::SRVCompute
        );

        StochasticManyLightsInputs inputs{};
        inputs.sceneDepth = depthTex;
        inputs.gbufferAlbedo = albedoTex;
        inputs.gbufferNormal = normalTex;
        inputs.gbufferMatParams = matTex;
        inputs.velocity = velTex;
        inputs.prevSceneDepth = depthTex;
        inputs.hasPrevViewProj = true;
        inputs.materialAov = materialAovTex;
        inputs.materialTable = builder.importExternalBuffer(
            "Materials", st.materialBuf, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::SRVCompute
        );
        inputs.materialCapacity = 1u;
        inputs.energyLut = builder.importExternalTexture(
            "EnergyLut",
            st.lut->getTexture(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
        inputs.linearClampSampler = st.linearClampSampler;
        inputs.lightsBuffer = lightsHandle;
        inputs.lightCount = 1024u;
        inputs.viewProj = st.vp;
        inputs.prevViewProj = st.vp;
        inputs.invViewProj = st.invVp;
        inputs.cameraPosition = math::Vector3F(0.0f, 3.0f, -6.0f);
        inputs.width = 64u;
        inputs.height = 64u;
        inputs.frameIndex = *st.frameCounter;
        inputs.sampleShader = {
            &st.host->getShaderRegistry(), &st.host->getPSOCache(), st.sampleShader, st.samplePipe
        };
        inputs.traceShader = { &st.host->getShaderRegistry(), &st.host->getPSOCache(), st.traceShader, st.tracePipe };
        inputs.denoiseShader = {
            &st.host->getShaderRegistry(), &st.host->getPSOCache(), st.denoiseShader, st.denoisePipe
        };

        const StochasticManyLightsFrameData mlData = addStochasticManyLightsPasses(builder, *st.history, inputs);
        EXPECT_TRUE(mlData.isValid());
        EXPECT_EQ(mlData.lightCount, 1024u);
        EXPECT_EQ(mlData.fixedSampleCapacity, 64u * 64u * kStochasticLightsSamplesPerPixel);
        if (mlData.hasValidHistory)
        {
            *st.sawHistory = true;
        }

        builder.addPass<int>(
            "ManyLightsSink",
            rdg::RDGPassFlags::Compute | rdg::RDGPassFlags::NeverCull,
            [&mlData](rdg::RDGPassBuilder& pb, int&) noexcept
        {
            pb.readTexture(mlData.directLighting, rhi::sync::ResourceAccess::SRVCompute);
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
        cmdList.blockUntilGPUIdle(true);
        history.advanceFrame();
    }

    EXPECT_TRUE(sawHistory);
    history.release();
    host.getPassRegistry().unregisterFeature(featureId);
    host.shutdown();
}

}   // namespace gp::renderer::tests
