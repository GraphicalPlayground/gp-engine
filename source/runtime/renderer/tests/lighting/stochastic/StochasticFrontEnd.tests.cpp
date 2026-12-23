// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "debug/RDGDebugDumper.hpp"        // IWYU pragma: keep
#include "device/DynamicRHI.hpp"           // IWYU pragma: keep
#include "execution/RDGHost.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "lighting/stochastic/StochasticLightingFrontEnd.hpp"
#include "lighting/stochastic/StochasticLightingTypes.hpp"
#include "memory/Memory.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "sync/TransitionDesc.hpp"
#include "transfer/RDGCopyPasses.hpp"
#include <cstring>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

TEST(StochasticFrontEndTest, TileGridDownsampledSizesAndBitmaskContracts)
{
    gp::UInt32 tilesX = 0u;
    gp::UInt32 tilesY = 0u;
    computeStochasticTileGridSize(1280u, 720u, tilesX, tilesY);
    EXPECT_EQ(tilesX, 160u);
    EXPECT_EQ(tilesY, 90u);

    computeStochasticTileGridSize(33u, 17u, tilesX, tilesY);
    EXPECT_EQ(tilesX, 5u);
    EXPECT_EQ(tilesY, 3u);

    gp::UInt32 halfW = 0u;
    gp::UInt32 halfH = 0u;
    computeStochasticDownsampledSize(1280u, 720u, halfW, halfH);
    EXPECT_EQ(halfW, 640u);
    EXPECT_EQ(halfH, 360u);

    computeStochasticDownsampledSize(33u, 17u, halfW, halfH);
    EXPECT_EQ(halfW, 17u);
    EXPECT_EQ(halfH, 9u);

    EXPECT_EQ(packStochasticTileCoord(13u, 27u), 13u | (27u << 16u));

    const StochasticTileFlags combined =
        StochasticTileFlags::HasGeometry | StochasticTileFlags::NeedsGi | StochasticTileFlags::NeedsReflections;
    EXPECT_NE(static_cast<gp::UInt32>(combined & StochasticTileFlags::NeedsReflections), 0u);
    EXPECT_EQ(static_cast<gp::UInt32>(combined & StochasticTileFlags::NeedsManyLights), 0u);

    StochasticLightingHistory history{};
    EXPECT_FALSE(history.hasValidHistory());
    EXPECT_EQ(history.getWriteSlot(), 0u);
    history.advanceFrame();
    EXPECT_TRUE(history.hasValidHistory());
    EXPECT_EQ(history.getWriteSlot(), 1u);
    history.advanceFrame();
    EXPECT_EQ(history.getWriteSlot(), 0u);
}

TEST(StochasticFrontEndGpuTest, ThreeConsumersShareOneClassificationPassAndHistoryOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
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
    host.setGraphSnapshotEnabled(true);

    // Compile `StochasticTileClassify.hlsl` with reflection and register into RDG registries.
    shaderc::ShaderCompileResult compileRes{};
    ASSERT_TRUE(compileTestShaderResult(
        "lighting/stochastic/StochasticTileClassify.hlsl",
        "classifyAndDownsampleCS",
        rhi::shader::ShaderFrequency::Compute,
        shaderc::ShaderModel::SM_6_0,
        gp::StringView{},
        compileRes
    ));

    rdg::RDGShaderBindingTable bindingTable{};
    shaderc::ShaderReflectionBridge::buildBindingTable(compileRes.reflection, bindingTable);
    const rdg::ShaderAssetHandle classifyShaderHandle = host.getShaderRegistry().registerShader(
        rhi::shader::ShaderFrequency::Compute,
        gp::ConstVectorView<gp::UInt8>(compileRes.bytecode.data(), compileRes.bytecode.size()),
        compileRes.codeHash,
        bindingTable
    );
    ASSERT_TRUE(classifyShaderHandle.isValid());
    const rdg::PipelineHandle classifyPipelineHandle = host.getPSOCache().registerComputePipeline(classifyShaderHandle);
    ASSERT_TRUE(classifyPipelineHandle.isValid());

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    // Create 32x32 input SceneDepth (R32_Float) & NormalRoughness (R32G32B32A32_Float):
    //   - Top-left  [0..15,  0..15] (4 tiles): Sky (depth = 0.0)
    //   - Top-right [16..31, 0..15] (4 tiles): Rough diffuse (depth = 0.5, roughness = 0.90) -> GI + ManyLights
    //   - Bot-left  [0..15,  16..31] (4 tiles): Mirror (depth = 0.7, roughness = 0.15) -> GI + Reflections + ManyLights
    //   - Bot-right [16..31, 16..31] (4 tiles): Glossy (depth = 0.3, roughness = 0.30) -> GI + Reflections + ManyLights
    constexpr gp::UInt32 kWidth = 32u;
    constexpr gp::UInt32 kHeight = 32u;
    const rhi::resource::TextureRef depthTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "StochasticTest.SceneDepth",
            static_cast<gp::Int32>(kWidth),
            static_cast<gp::Int32>(kHeight),
            rhi::PixelFormat::R32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    const rhi::resource::TextureRef normTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "StochasticTest.NormalRoughness",
            static_cast<gp::Int32>(kWidth),
            static_cast<gp::Int32>(kHeight),
            rhi::PixelFormat::R32G32B32A32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(depthTex.isValid() && normTex.isValid());

    {
        rhi::resource::TextureLockArgs dLock{};
        dLock.texture = depthTex.get();
        dLock.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult dRes = cmdList.lockTexture(dLock);
        ASSERT_NE(dRes.data, nullptr);

        rhi::resource::TextureLockArgs nLock{};
        nLock.texture = normTex.get();
        nLock.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult nRes = cmdList.lockTexture(nLock);
        ASSERT_NE(nRes.data, nullptr);

        for (gp::UInt32 y = 0u; y < kHeight; ++y)
        {
            gp::Float32* const dRow = reinterpret_cast<gp::Float32*>(
                static_cast<gp::UInt8*>(dRes.data) + static_cast<gp::USize>(y) * dRes.stride
            );
            gp::Float32* const nRow = reinterpret_cast<gp::Float32*>(
                static_cast<gp::UInt8*>(nRes.data) + static_cast<gp::USize>(y) * nRes.stride
            );
            for (gp::UInt32 x = 0u; x < kWidth; ++x)
            {
                const bool right = (x >= 16u);
                const bool bottom = (y >= 16u);
                gp::Float32 depth = 0.0f;
                gp::Float32 roughness = 1.0f;
                if (right && !bottom)
                {
                    depth = 0.5f;
                    roughness = 0.90f;
                }
                else if (!right && bottom)
                {
                    depth = 0.7f;
                    roughness = 0.15f;
                }
                else if (right && bottom)
                {
                    depth = 0.3f;
                    roughness = 0.30f;
                }
                dRow[x] = depth;
                nRow[x * 4u + 0u] = 0.0f;
                // Laid out like the real G-buffer: roughness in `y` of the material, and always 1 in `w`.
                nRow[x * 4u + 1u] = roughness;
                nRow[x * 4u + 2u] = 0.0f;
                nRow[x * 4u + 3u] = 1.0f;
            }
        }
        cmdList.unlockTexture(dLock);
        cmdList.unlockTexture(nLock);

        const rhi::sync::TransitionInfo toSrv[2] = {
            rhi::sync::TransitionInfo(
                depthTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                normTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toSrv, 2u));
    }

    // Persistent readback buffer for the 4 tile counters.
    rhi::resource::BufferCreateDesc rbDesc = rhi::resource::BufferCreateDesc::createStructured(
        "StochasticTest.CountersReadback",
        static_cast<gp::UInt32>(StochasticTileCounterSlot::Count) * sizeof(gp::UInt32),
        sizeof(gp::UInt32)
    );
    rbDesc.usage |= rhi::resource::BufferUsageFlags::KeepCPUAccessible;
    rbDesc.initialState = rhi::sync::ResourceAccess::CopyDest;
    const rhi::resource::BufferRef countersReadback = cmdList.createBuffer(rbDesc);
    ASSERT_TRUE(countersReadback.isValid());

    StochasticLightingHistory history{};

    struct FrameState
    {
        rdg::RDGHost* host{ nullptr };
        StochasticLightingHistory* history{ nullptr };
        rhi::resource::Texture* depthTex{ nullptr };
        rhi::resource::Texture* normTex{ nullptr };
        rhi::resource::Buffer* countersReadback{ nullptr };
        rdg::ShaderAssetHandle classifyShader{};
        rdg::PipelineHandle classifyPipeline{};
        bool observedValidHistory{ false };
        gp::String graphDump{};
    };

    FrameState state{};
    state.host = &host;
    state.history = &history;
    state.depthTex = depthTex.get();
    state.normTex = normTex.get();
    state.countersReadback = countersReadback.get();
    state.classifyShader = classifyShaderHandle;
    state.classifyPipeline = classifyPipelineHandle;

    const auto featureId = rdg::RDGHost::makeFeatureId("tests/stochastic-frontend-3-consumers");
    host.getPassRegistry().registerPass(
        featureId,
        [](rdg::RDGBuilder& builder, rdg::RDGTextureHandle, void* const userData) noexcept -> void
    {
        FrameState& s = *static_cast<FrameState*>(userData);

        const rdg::RDGTextureHandle sceneDepth = builder.importExternalTexture(
            "SceneDepth", s.depthTex, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::SRVCompute
        );
        const rdg::RDGTextureHandle normalRough = builder.importExternalTexture(
            "NormalRoughness", s.normTex, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::SRVCompute
        );

        StochasticLightingFrontEndInputs inputs{};
        inputs.sceneDepth = sceneDepth;
        inputs.worldNormal = normalRough;   // Only copied to the half-size normals, which this test does not check.
        inputs.metallicRoughness = normalRough;
        inputs.fullWidth = kWidth;
        inputs.fullHeight = kHeight;
        inputs.reflectionRoughnessThreshold = 0.45f;
        inputs.classifyShader = rdg::RDGComputeShader{
            &s.host->getShaderRegistry(), &s.host->getPSOCache(), s.classifyShader, s.classifyPipeline
        };

        // Three independent consumers (GI, Reflections, Many-Lights) each request the shared front-end!
        const StochasticLightingFrameData giView = getOrAddStochasticLightingFrontEndPass(builder, *s.history, inputs);
        const StochasticLightingFrameData reflView =
            getOrAddStochasticLightingFrontEndPass(builder, *s.history, inputs);
        const StochasticLightingFrameData lightsView =
            getOrAddStochasticLightingFrontEndPass(builder, *s.history, inputs);

        // All three MUST receive the exact same RDG handles!
        EXPECT_EQ(giView.tileBitmask, reflView.tileBitmask);
        EXPECT_EQ(giView.tileBitmask, lightsView.tileBitmask);
        EXPECT_EQ(giView.downsampledDepth, reflView.downsampledDepth);
        EXPECT_EQ(giView.downsampledDepth, lightsView.downsampledDepth);
        s.observedValidHistory = giView.hasValidHistory;

        struct ConsumerPassData
        {
            rdg::RDGBufferHandle tiles{};
            rdg::RDGBufferHandle counters{};
            rdg::RDGTextureHandle depth{};
            rdg::RDGTextureHandle prevDepth{};
        };

        // Consumer 1: GI reads giTileList + downsampledDepth + history.
        builder.addPass<ConsumerPassData>(
            "GiConsumer",
            rdg::RDGPassFlags::Compute | rdg::RDGPassFlags::NeverCull,
            [&giView](rdg::RDGPassBuilder& pb, ConsumerPassData& d) noexcept
        {
            d.tiles = giView.giTileList;
            d.counters = giView.tileCounters;
            d.depth = giView.downsampledDepth;
            d.prevDepth = giView.prevDownsampledDepth;
            pb.readBuffer(d.tiles, rhi::sync::ResourceAccess::SRVCompute);
            pb.readBuffer(d.counters, rhi::sync::ResourceAccess::SRVCompute);
            pb.readTexture(d.depth, rhi::sync::ResourceAccess::SRVCompute);
            pb.readTexture(d.prevDepth, rhi::sync::ResourceAccess::SRVCompute);
        },
            [](const rdg::RDGPassExecutionContext&, const ConsumerPassData&) noexcept
        {
        }
        );

        // Consumer 2: Reflections reads reflectionTileList + downsampledNormal + history.
        builder.addPass<ConsumerPassData>(
            "ReflectionsConsumer",
            rdg::RDGPassFlags::Compute | rdg::RDGPassFlags::NeverCull,
            [&reflView](rdg::RDGPassBuilder& pb, ConsumerPassData& d) noexcept
        {
            d.tiles = reflView.reflectionTileList;
            d.counters = reflView.tileCounters;
            d.depth = reflView.downsampledNormal;
            d.prevDepth = reflView.prevDownsampledNormal;
            pb.readBuffer(d.tiles, rhi::sync::ResourceAccess::SRVCompute);
            pb.readBuffer(d.counters, rhi::sync::ResourceAccess::SRVCompute);
            pb.readTexture(d.depth, rhi::sync::ResourceAccess::SRVCompute);
            pb.readTexture(d.prevDepth, rhi::sync::ResourceAccess::SRVCompute);
        },
            [](const rdg::RDGPassExecutionContext&, const ConsumerPassData&) noexcept
        {
        }
        );

        // Consumer 3: Many-Lights reads manyLightsTileList + tileBitmask + downsampledDepth.
        builder.addPass<ConsumerPassData>(
            "ManyLightsConsumer",
            rdg::RDGPassFlags::Compute | rdg::RDGPassFlags::NeverCull,
            [&lightsView](rdg::RDGPassBuilder& pb, ConsumerPassData& d) noexcept
        {
            d.tiles = lightsView.manyLightsTileList;
            d.counters = lightsView.tileBitmask;
            d.depth = lightsView.downsampledDepth;
            d.prevDepth = lightsView.prevDownsampledDepth;
            pb.readBuffer(d.tiles, rhi::sync::ResourceAccess::SRVCompute);
            pb.readBuffer(d.counters, rhi::sync::ResourceAccess::SRVCompute);
            pb.readTexture(d.depth, rhi::sync::ResourceAccess::SRVCompute);
            pb.readTexture(d.prevDepth, rhi::sync::ResourceAccess::SRVCompute);
        },
            [](const rdg::RDGPassExecutionContext&, const ConsumerPassData&) noexcept
        {
        }
        );

        // Copy tileCounters to readback buffer for GPU verification.
        const rdg::RDGBufferHandle rbHandle = builder.importExternalBuffer(
            "CountersReadback",
            s.countersReadback,
            rhi::sync::ResourceAccess::CopyDest,
            rhi::sync::ResourceAccess::CopyDest
        );
        rdg::addCopyBufferPass(builder, giView.tileCounters, rbHandle);
    },
        &state
    );

    // Execute Frame 1 and inspect the compiled graph snapshot!
    static_cast<void>(host.beginFrame());
    ASSERT_TRUE(host.endFrame(nullptr, false));
    cmdList.blockUntilGPUIdle(true);

    // Inspect graph snapshot: EXACTLY ONE `StochasticTileClassify` pass, shared by all 3 consumers!
    const rdg::RDGGraphSnapshot& snapshot = host.getGraphSnapshot();
    gp::UInt32 classifyPassCount = 0u;
    gp::UInt32 giConsumerCount = 0u;
    gp::UInt32 reflConsumerCount = 0u;
    gp::UInt32 lightsConsumerCount = 0u;
    for (const rdg::RDGSnapshotPass& pass: snapshot.passes)
    {
        if (pass.compiledOrder == rdg::kInvalidPassOrder)
        {
            continue;
        }
        if (pass.name == gp::Name("StochasticTileClassify"))
        {
            ++classifyPassCount;
        }
        else if (pass.name == gp::Name("GiConsumer"))
        {
            ++giConsumerCount;
        }
        else if (pass.name == gp::Name("ReflectionsConsumer"))
        {
            ++reflConsumerCount;
        }
        else if (pass.name == gp::Name("ManyLightsConsumer"))
        {
            ++lightsConsumerCount;
        }
    }
    EXPECT_EQ(classifyPassCount, 1u);
    EXPECT_EQ(giConsumerCount, 1u);
    EXPECT_EQ(reflConsumerCount, 1u);
    EXPECT_EQ(lightsConsumerCount, 1u);
    EXPECT_FALSE(state.observedValidHistory);

    // Read back GPU tile counters: 12 geometry, 12 GI, 8 reflections, 12 many-lights!
    {
        const rhi::sync::TransitionInfo toCopySrc(
            countersReadback.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::CopySrc
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopySrc, 1u));
        cmdList.blockUntilGPUIdle(true);

        gp::UInt32 counts[4]{};
        const void* const ptr =
            cmdList.lockBuffer(countersReadback.get(), 0u, sizeof(counts), rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(counts, ptr, sizeof(counts));
        cmdList.unlockBuffer(countersReadback.get());

        EXPECT_EQ(counts[static_cast<gp::UInt32>(StochasticTileCounterSlot::Gi)], 12u);
        EXPECT_EQ(counts[static_cast<gp::UInt32>(StochasticTileCounterSlot::Reflections)], 8u);
        EXPECT_EQ(counts[static_cast<gp::UInt32>(StochasticTileCounterSlot::ManyLights)], 12u);
        EXPECT_EQ(counts[static_cast<gp::UInt32>(StochasticTileCounterSlot::Geometry)], 12u);

        const rhi::sync::TransitionInfo backToCopyDest(
            countersReadback.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::CopyDest
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&backToCopyDest, 1u));
    }

    // Execute Frame 2 and verify temporal history is valid and carries Frame 1's downsampled depth!
    static_cast<void>(host.beginFrame());
    ASSERT_TRUE(host.endFrame(nullptr, false));
    cmdList.blockUntilGPUIdle(true);
    EXPECT_TRUE(state.observedValidHistory);

    // Read back previous-frame downsampled depth (16x16) written during Frame 1:
    // After Frame 2's advanceFrame(), `history.getPreviousDepth()` is Frame 2's output,
    // and `history.getCurrentDepth()` is Frame 1's output — both have identical values from our static scene!
    {
        rhi::resource::Texture* const histDepth = history.getPreviousDepth();
        ASSERT_NE(histDepth, nullptr);
        const rhi::sync::TransitionInfo toCopySrc(
            histDepth, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::CopySrc
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopySrc, 1u));
        cmdList.blockUntilGPUIdle(true);

        rhi::resource::TextureLockArgs lockArgs{};
        lockArgs.texture = histDepth;
        lockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult locked = cmdList.lockTexture(lockArgs);
        ASSERT_NE(locked.data, nullptr);

        const auto sampleDepth = [&locked](const gp::UInt32 x, const gp::UInt32 y) noexcept -> gp::Float32
        {
            return reinterpret_cast<const gp::Float32*>(
                static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride
            )[x];
        };

        EXPECT_NEAR(sampleDepth(2u, 2u), 0.0f, 1e-4f);     // Top-left: Sky
        EXPECT_NEAR(sampleDepth(12u, 2u), 0.5f, 1e-4f);    // Top-right: Rough diffuse
        EXPECT_NEAR(sampleDepth(2u, 12u), 0.7f, 1e-4f);    // Bottom-left: Mirror
        EXPECT_NEAR(sampleDepth(12u, 12u), 0.3f, 1e-4f);   // Bottom-right: Glossy

        cmdList.unlockTexture(lockArgs);
        const rhi::sync::TransitionInfo backToSrv(
            histDepth, rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&backToSrv, 1u));
    }

    static_cast<void>(host.getPassRegistry().unregisterFeature(featureId));
    history.release();
    host.shutdown();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
