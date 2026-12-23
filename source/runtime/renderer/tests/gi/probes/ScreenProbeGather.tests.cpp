// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/probes/ScreenProbeGather.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "CoreMinimal.hpp"
#include "execution/RDGHost.hpp"
#include "gi/probes/ScreenProbeTypes.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/simd/packing/PackVector4F.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/TextureInitializer.hpp"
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
    rdg::RuntimeShaderRegistry& registry,
    const gp::StringView path,
    const gp::StringView entry,
    const gp::StringView defineName = gp::StringView{}
) noexcept
{
    shaderc::ShaderCompileResult res{};
    if (!compileTestShaderResult(
            path, entry, rhi::shader::ShaderFrequency::Compute, shaderc::ShaderModel::SM_6_0, defineName, res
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

/// @brief Reads the red channel of one pixel of an `R16G16B16A16_Float` texture.
/// @param[in] texture Texture to read; the GPU must be idle.
/// @param[in] x Pixel column.
/// @param[in] y Pixel row.
/// @return Red value, or `-1` when the texture could not be locked.
[[nodiscard]] Float32 readRed(rhi::resource::Texture* const texture, const UInt32 x, const UInt32 y) noexcept
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = texture;
    lockArgs.mipIndex = 0u;
    lockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
    const rhi::resource::TextureLockResult locked = cmdList.lockTexture(lockArgs);
    if (locked.data == nullptr)
    {
        return -1.0f;
    }
    const UInt16* const row =
        reinterpret_cast<const UInt16*>(static_cast<const UInt8*>(locked.data) + static_cast<USize>(y) * locked.stride);
    const Float32 red = simd::detail::halfToFloat(row[x * 4u]);
    cmdList.unlockTexture(lockArgs);
    return red;
}

}   // namespace

TEST(ScreenProbeGatherTest, GridAndAtlasSizingContracts)
{
    UInt32 px = 0u;
    UInt32 py = 0u;
    computeScreenProbeGridSize(1280u, 720u, px, py);
    EXPECT_EQ(px, 80u);
    EXPECT_EQ(py, 45u);

    UInt32 aw = 0u;
    UInt32 ah = 0u;
    computeScreenProbeAtlasSize(px, py, aw, ah);
    EXPECT_EQ(aw, 640u);
    EXPECT_EQ(ah, 360u);

    computeScreenProbeGridSize(129u, 65u, px, py);
    EXPECT_EQ(px, 9u);
    EXPECT_EQ(py, 5u);
}

TEST(ScreenProbeGatherGpuTest, PlaceTraceFilterInterpolateAndBentNormalAoRunCleanlyOnVulkan)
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

    rdg::RuntimeShaderRegistry& registry = host.getShaderRegistry();
    rdg::RuntimePSOCache& psoCache = host.getPSOCache();

    const rdg::ShaderAssetHandle placeShader =
        compileAndRegisterCS(registry, "gi/probes/ScreenProbePlace.hlsl", "placeProbesCS");
    const rdg::ShaderAssetHandle traceShader =
        compileAndRegisterCS(registry, "gi/probes/ScreenProbeTrace.hlsl", "traceProbesCS");
    const rdg::ShaderAssetHandle filterShader = compileAndRegisterCS(
        registry, "gi/probes/ScreenProbeFilter.hlsl", "spatialFilterCS", "GP_PROBE_ENTRY_SPATIAL_FILTER"
    );
    const rdg::ShaderAssetHandle interpShader =
        compileAndRegisterCS(registry, "gi/probes/ScreenProbeFilter.hlsl", "interpolateGiCS");
    const rdg::ShaderAssetHandle aoShader =
        compileAndRegisterCS(registry, "gi/probes/ScreenSpaceBentNormalAO.hlsl", "mainCS");

    ASSERT_TRUE(placeShader.isValid());
    ASSERT_TRUE(traceShader.isValid());
    ASSERT_TRUE(filterShader.isValid());
    ASSERT_TRUE(interpShader.isValid());
    ASSERT_TRUE(aoShader.isValid());

    const rdg::PipelineHandle placePipe = psoCache.registerComputePipeline(placeShader);
    const rdg::PipelineHandle tracePipe = psoCache.registerComputePipeline(traceShader);
    const rdg::PipelineHandle filterPipe = psoCache.registerComputePipeline(filterShader);
    const rdg::PipelineHandle interpPipe = psoCache.registerComputePipeline(interpShader);
    const rdg::PipelineHandle aoPipe = psoCache.registerComputePipeline(aoShader);

    ScreenProbeHistory history{};
    UInt32 frameCounter = 0u;
    bool sawValidHistory = false;

    const math::Matrix4x4F proj = math::Matrix4x4F::perspectiveInfiniteReverseZLH(1.0f, 1.0f, 0.1f);
    const math::Matrix4x4F view = math::Matrix4x4F::lookAtLH(
        math::Vector3F(0.0f, 2.0f, -4.0f), math::Vector3F(0.0f, 1.0f, 0.0f), math::Vector3F(0.0f, 1.0f, 0.0f)
    );
    const math::Matrix4x4F vp = proj * view;
    math::Matrix4x4F invVp = math::Matrix4x4F::identity();
    static_cast<void>(vp.tryInverse(invVp));

    struct FrameState
    {
        rdg::RuntimeShaderRegistry* registry{ nullptr };
        rdg::RuntimePSOCache* psoCache{ nullptr };
        ScreenProbeHistory* history{ nullptr };
        UInt32* frameCounter{ nullptr };
        bool* sawValidHistory{ nullptr };
        Float32 lightRadiance{ 1.0f };   ///< Radiance every ray returns this frame, on screen or in the sky.
        Float32 prevDepth{ 0.5f };       ///< Depth the whole screen had last frame.
        math::Matrix4x4F vp{};
        math::Matrix4x4F invVp{};
        rdg::ShaderAssetHandle placeShader{};
        rdg::ShaderAssetHandle traceShader{};
        rdg::ShaderAssetHandle filterShader{};
        rdg::ShaderAssetHandle interpShader{};
        rdg::ShaderAssetHandle aoShader{};
        rdg::PipelineHandle placePipe{};
        rdg::PipelineHandle tracePipe{};
        rdg::PipelineHandle filterPipe{};
        rdg::PipelineHandle interpPipe{};
        rdg::PipelineHandle aoPipe{};
    };

    FrameState state{};
    state.registry = &registry;
    state.psoCache = &psoCache;
    state.history = &history;
    state.frameCounter = &frameCounter;
    state.sawValidHistory = &sawValidHistory;
    state.vp = vp;
    state.invVp = invVp;
    state.placeShader = placeShader;
    state.traceShader = traceShader;
    state.filterShader = filterShader;
    state.interpShader = interpShader;
    state.aoShader = aoShader;
    state.placePipe = placePipe;
    state.tracePipe = tracePipe;
    state.filterPipe = filterPipe;
    state.interpPipe = interpPipe;
    state.aoPipe = aoPipe;

    const rdg::RDGFeatureId featureId = rdg::RDGHost::makeFeatureId("tests/screen-probe-gather");
    host.getPassRegistry().registerPass(
        featureId,
        [](rdg::RDGBuilder& builder,
           [[maybe_unused]] rdg::RDGTextureHandle backBuffer,
           void* const userData) noexcept -> void
    {
        FrameState& st = *static_cast<FrameState*>(userData);
        constexpr UInt32 kW = 64u;
        constexpr UInt32 kH = 64u;
        constexpr rhi::resource::TextureCreateFlags kFlags =
            rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV;

        const rdg::RDGTextureHandle depthTex = builder.createTexture(
            "TestDepth",
            rhi::resource::TextureCreateDesc::create2D(
                "TestDepth", static_cast<Int32>(kW), static_cast<Int32>(kH), rhi::PixelFormat::R32_Float
            )
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle normalTex = builder.createTexture(
            "TestNormal",
            rhi::resource::TextureCreateDesc::create2D(
                "TestNormal", static_cast<Int32>(kW), static_cast<Int32>(kH), rhi::PixelFormat::R16G16B16A16_Float
            )
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle materialTex = builder.createTexture(
            "TestMetallicRoughness",
            rhi::resource::TextureCreateDesc::create2D(
                "TestMetallicRoughness",
                static_cast<Int32>(kW),
                static_cast<Int32>(kH),
                rhi::PixelFormat::R8G8B8A8_UNorm
            )
                .setFlags(kFlags)
        );
        static_cast<void>(rdg::addClearUavPass(builder, materialTex, math::Vector4<Float32>(1.0f, 0.6f, 1.0f, 0.0f)));
        const rdg::RDGTextureHandle colorPrevTex = builder.createTexture(
            "TestColorPrev",
            rhi::resource::TextureCreateDesc::create2D(
                "TestColorPrev", static_cast<Int32>(kW), static_cast<Int32>(kH), rhi::PixelFormat::R16G16B16A16_Float
            )
                .setFlags(kFlags)
        );
        const rdg::RDGTextureHandle velTex = builder.createTexture(
            "TestVel",
            rhi::resource::TextureCreateDesc::create2D(
                "TestVel", static_cast<Int32>(kW), static_cast<Int32>(kH), rhi::PixelFormat::R16G16B16A16_Float
            )
                .setFlags(kFlags)
        );

        static_cast<void>(rdg::addClearUavPass(builder, depthTex, math::Vector4<Float32>(0.5f, 0.0f, 0.0f, 0.0f)));
        // A constant depth is a plane that faces the camera, so the encoded normal points back along the view
        // direction.
        static_cast<void>(
            rdg::addClearUavPass(builder, normalTex, math::Vector4<Float32>(0.5f, 0.6213f, 0.0149f, 1.0f))
        );
        static_cast<void>(rdg::addClearUavPass(
            builder, colorPrevTex, math::Vector4<Float32>(st.lightRadiance, st.lightRadiance, st.lightRadiance, 1.0f)
        ));
        const rdg::RDGTextureHandle prevDepthTex = builder.createTexture(
            "TestPrevDepth",
            rhi::resource::TextureCreateDesc::create2D(
                "TestPrevDepth", static_cast<Int32>(kW), static_cast<Int32>(kH), rhi::PixelFormat::R32_Float
            )
                .setFlags(kFlags)
        );
        static_cast<void>(
            rdg::addClearUavPass(builder, prevDepthTex, math::Vector4<Float32>(st.prevDepth, 0.0f, 0.0f, 0.0f))
        );
        static_cast<void>(rdg::addClearUavPass(builder, velTex, math::Vector4<Float32>(0.0f, 0.0f, 0.0f, 0.0f)));

        ScreenProbeGatherInputs gatherInputs{};
        gatherInputs.sceneDepth = depthTex;
        gatherInputs.worldNormal = normalTex;
        gatherInputs.metallicRoughness = materialTex;
        gatherInputs.sceneColorPrev = colorPrevTex;
        gatherInputs.velocity = velTex;
        gatherInputs.prevSceneDepth = prevDepthTex;
        gatherInputs.prevViewProj = st.vp;
        gatherInputs.hasPrevViewProj = true;
        for (Float32& channel: gatherInputs.skyRadiance)
        {
            channel = st.lightRadiance;
        }
        gatherInputs.viewProj = st.vp;
        gatherInputs.invViewProj = st.invVp;
        gatherInputs.width = kW;
        gatherInputs.height = kH;
        gatherInputs.frameIndex = *st.frameCounter;
        gatherInputs.placeShader = { st.registry, st.psoCache, st.placeShader, st.placePipe };
        gatherInputs.traceShader = { st.registry, st.psoCache, st.traceShader, st.tracePipe };
        gatherInputs.filterShader = { st.registry, st.psoCache, st.filterShader, st.filterPipe };
        gatherInputs.interpolateShader = { st.registry, st.psoCache, st.interpShader, st.interpPipe };

        const ScreenProbeFrameData probeData = addScreenProbeGatherPasses(builder, *st.history, gatherInputs);
        EXPECT_TRUE(probeData.isValid());
        EXPECT_EQ(probeData.probeGridX, 4u);
        EXPECT_EQ(probeData.probeGridY, 4u);
        if (probeData.hasValidHistory)
        {
            *st.sawValidHistory = true;
        }

        BentNormalAoInputs aoInputs{};
        aoInputs.sceneDepth = depthTex;
        aoInputs.viewProj = st.vp;
        aoInputs.invViewProj = st.invVp;
        aoInputs.width = kW;
        aoInputs.height = kH;
        aoInputs.shader = { st.registry, st.psoCache, st.aoShader, st.aoPipe };
        const rdg::RDGTextureHandle aoTex = addBentNormalAoPass(builder, aoInputs);
        EXPECT_TRUE(aoTex.isValid());
        builder.addPass<int>(
            "ScreenProbeSink",
            rdg::RDGPassFlags::Compute | rdg::RDGPassFlags::NeverCull,
            [&probeData, aoTex](rdg::RDGPassBuilder& pb, int&) noexcept
        {
            pb.readTexture(probeData.indirectDiffuse, rhi::sync::ResourceAccess::SRVCompute);
            pb.readTexture(probeData.roughSpecular, rhi::sync::ResourceAccess::SRVCompute);
            pb.readTexture(aoTex, rhi::sync::ResourceAccess::SRVCompute);
        },
            [](const rdg::RDGPassExecutionContext&, const int&) noexcept
        {
        }
        );
    },
        &state
    );

    // Light alternates between bright and dim. A surface that stays visible blends its history in; one that was covered
    // (last frame's depth is nearer) must show the new light alone, or it keeps an image of the cover.
    constexpr Float32 kBright = 4.0f;
    constexpr Float32 kDim = 1.0f;
    constexpr Float32 kSameDepth = 0.5f;
    constexpr Float32 kCoverDepth = 0.9f;
    const Float32 lights[4] = { kBright, kDim, kBright, kDim };
    const Float32 prevDepths[4] = { kSameDepth, kSameDepth, kCoverDepth, kCoverDepth };
    Float32 results[4]{};
    Float32 specularResults[4]{};
    for (UInt32 f = 0u; f < 4u; ++f)
    {
        frameCounter = f;
        state.lightRadiance = lights[f];
        state.prevDepth = prevDepths[f];
        static_cast<void>(host.beginFrame());
        ASSERT_TRUE(host.endFrame(nullptr, false));
        rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        results[f] = readRed(history.getCurrentDiffuseGi(), 32u, 32u);
        specularResults[f] = readRed(history.getCurrentRoughSpecular(), 32u, 32u);
        history.advanceFrame();
    }

    EXPECT_NEAR(results[0], kBright, 0.05f);
    EXPECT_GT(results[1], kDim * 1.3f) << "A surface visible in both frames must keep its history.";
    EXPECT_NEAR(results[2], kBright, 0.05f) << "An uncovered surface must drop its history.";
    EXPECT_NEAR(results[3], kDim, 0.05f) << "An uncovered surface must drop its history.";
    // The reflection lobe only chooses directions, so under constant light it returns that light.
    for (UInt32 f = 0u; f < 4u; ++f)
    {
        EXPECT_NEAR(specularResults[f], results[f], 0.05f) << "frame " << f;
    }
    EXPECT_TRUE(sawValidHistory);
    history.release();
    host.getPassRegistry().unregisterFeature(featureId);
    host.shutdown();
}

}   // namespace gp::renderer::tests
