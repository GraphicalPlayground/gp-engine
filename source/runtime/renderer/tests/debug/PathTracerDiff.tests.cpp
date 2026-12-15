// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/PathTracerDiff.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "CoreMinimal.hpp"
#include "execution/RDGHost.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "maths/vector/Vector4.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "RHIPixelFormat.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "transfer/RDGClearPasses.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

TEST(PathTracerDiffTest, DecodesFixedPointErrorMetricsAccurately)
{
    PathTracerDiffMetricsGpu raw{};
    raw.comparedPixelCount = 100u;
    raw.sumAbsErrorFixed = 100u * 102u;
    raw.sumSqErrorFixed = 100u * 10u;
    raw.maxErrorFixed = 32768u;

    const PathTracerDiffSummary summary = decodePathTracerDiffMetrics(raw);
    EXPECT_EQ(summary.pixelCount, 100u);
    EXPECT_NEAR(summary.meanAbsError, 102.0f / 1024.0f, 1e-4f);
    EXPECT_NEAR(summary.rmse, std::sqrt(10.0f / 1024.0f), 1e-4f);
    EXPECT_NEAR(summary.maxAbsError, 32768.0f / 65535.0f, 1e-4f);
}

TEST(PathTracerDiffGpuTest, ExecutesImageDiffPassOnVulkan)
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

    shaderc::ShaderCompileResult res{};
    ASSERT_TRUE(compileTestShaderResult(
        "debug/PathTracerDiff.hlsl",
        "mainCS",
        rhi::shader::ShaderFrequency::Compute,
        shaderc::ShaderModel::SM_6_0,
        gp::StringView{},
        res
    ));
    rdg::RDGShaderBindingTable table{};
    shaderc::ShaderReflectionBridge::buildBindingTable(res.reflection, table);
    const rdg::ShaderAssetHandle diffShader = host.getShaderRegistry().registerShader(
        rhi::shader::ShaderFrequency::Compute,
        gp::ConstVectorView<gp::UInt8>(res.bytecode.data(), res.bytecode.size()),
        res.codeHash,
        table
    );
    ASSERT_TRUE(diffShader.isValid());
    const rdg::PipelineHandle diffPipe = host.getPSOCache().registerComputePipeline(diffShader);

    struct DiffState
    {
        rdg::RuntimeShaderRegistry* registry{ nullptr };
        rdg::RuntimePSOCache* psoCache{ nullptr };
        rdg::ShaderAssetHandle shader{};
        rdg::PipelineHandle pipe{};
    };

    DiffState state{ &host.getShaderRegistry(), &host.getPSOCache(), diffShader, diffPipe };
    const rdg::RDGFeatureId featureId = rdg::RDGHost::makeFeatureId("tests/path-tracer-diff");
    host.getPassRegistry().registerPass(
        featureId,
        [](rdg::RDGBuilder& builder,
           [[maybe_unused]] rdg::RDGTextureHandle backBuffer,
           void* const userData) noexcept -> void
    {
        const DiffState& st = *static_cast<const DiffState*>(userData);
        constexpr rhi::resource::TextureCreateFlags kFlags =
            rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;
        const rdg::RDGTextureHandle cand = builder.createTexture(
            "Candidate",
            rhi::resource::TextureCreateDesc::create2D("Candidate", 32, 32, rhi::PixelFormat::R16G16B16A16_Float)
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle refTex = builder.createTexture(
            "Reference",
            rhi::resource::TextureCreateDesc::create2D("Reference", 32, 32, rhi::PixelFormat::R16G16B16A16_Float)
                .setFlags(kFlags)
        );
        static_cast<void>(rdg::addClearUavPass(builder, cand, math::Vector4<Float32>(0.5f, 0.3f, 0.2f, 1.0f)));
        static_cast<void>(rdg::addClearUavPass(builder, refTex, math::Vector4<Float32>(0.52f, 0.31f, 0.19f, 1.0f)));

        PathTracerDiffInputs inputs{};
        inputs.candidateImage = cand;
        inputs.referenceImage = refTex;
        inputs.width = 32u;
        inputs.height = 32u;
        inputs.shader = { st.registry, st.psoCache, st.shader, st.pipe };

        const PathTracerDiffOutputs outputs = addPathTracerDiffPass(builder, inputs);
        EXPECT_TRUE(outputs.diffImage.isValid());
        EXPECT_TRUE(outputs.metricsBuffer.isValid());
        builder.addPass<int>(
            "DiffSink",
            rdg::RDGPassFlags::Compute | rdg::RDGPassFlags::NeverCull,
            [&outputs](rdg::RDGPassBuilder& pb, int&) noexcept
        {
            pb.readTexture(outputs.diffImage, rhi::sync::ResourceAccess::SRVCompute);
            pb.readBuffer(outputs.metricsBuffer, rhi::sync::ResourceAccess::SRVCompute);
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
    host.getPassRegistry().unregisterFeature(featureId);
    host.shutdown();
}

}   // namespace gp::renderer::tests
