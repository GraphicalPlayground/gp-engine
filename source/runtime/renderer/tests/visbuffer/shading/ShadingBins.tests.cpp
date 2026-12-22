// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "visbuffer/shading/ShadingBins.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"
#include "core/ResourceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "geometry/VisibleCluster.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "shaders/ShaderParameters.hpp"
#include "sync/Transition.hpp"            // IWYU pragma: keep
#include "validation/ValidationRHI.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include "visbuffer/shading/ShadingBinPipelineCache.hpp"
#include "visbuffer/VisibilityBuffer.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

[[nodiscard]] rhi::resource::BufferRef createZeroBuffer(
    const char* const name,
    const gp::UInt32 byteSize,
    const gp::UInt32 stride,
    const rhi::resource::BufferUsageFlags usage,
    const rhi::sync::ResourceAccess finalAccess
)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::BufferRef buf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(name, byteSize, stride, usage)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    if (buf.isValid())
    {
        void* const mapped = cmdList.lockBuffer(buf.get(), 0u, byteSize, rhi::resource::ResourceLockMode::WriteOnly);
        if (mapped != nullptr)
        {
            gp::memory::setMemory(mapped, 0, byteSize);
            cmdList.unlockBuffer(buf.get());
        }
        const rhi::sync::TransitionInfo tr(buf.get(), rhi::sync::ResourceAccess::CopyDest, finalAccess);
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }
    return buf;
}

}   // namespace

TEST(ShadingBinsTest, BinIndexingPixelPackingAndFeatureDomainAreBounded)
{
    EXPECT_EQ(ShadingBinFeatureDomain::kCompilePermutationCount, 1u);
    EXPECT_EQ(ShadingBinFeatureDomain::kSpecializationCount, 6u);
    EXPECT_EQ(ShadingBinFeatureDomain::kSpecializationVariantCount, 64u);

    const gp::UInt32 packed = packShadingBinPixel(3839u, 2159u);
    EXPECT_EQ(unpackShadingBinPixelX(packed), 3839u);
    EXPECT_EQ(unpackShadingBinPixelY(packed), 2159u);

    EXPECT_EQ(getShadingBinCount(132u), 133u);
    EXPECT_EQ(getMaterialShadingBin(0u, 133u), 1u);
    EXPECT_EQ(getMaterialShadingBin(131u, 133u), 132u);
    EXPECT_EQ(getMaterialShadingBin(999u, 133u), 132u);

    const rdg::RDGGroupCount empty = computeShadingBinDispatchGroups(0u);
    EXPECT_EQ(empty.x, 0u);
    EXPECT_EQ(empty.y, 1u);

    // 4K full screen (8,294,400 pixels) in a single bin wraps cleanly across Y.
    const rdg::RDGGroupCount fourK = computeShadingBinDispatchGroups(3840u * 2160u);
    EXPECT_LE(fourK.x, 65535u);
    EXPECT_GT(fourK.y, 1u);
    EXPECT_GE(static_cast<gp::UInt64>(fourK.x) * fourK.y * kShadingBinShadeGroupSize, 3840ull * 2160ull);

    const ShadingBinFeatureDomain emissive =
        makeMaterialShadingBinDomain(static_cast<gp::UInt32>(GpuMaterialFlags::HasEmissive), true);
    EXPECT_FALSE(emissive.get<ShadingBinSpecIsSky>());
    EXPECT_TRUE(emissive.get<ShadingBinSpecHasEmissive>());
    EXPECT_FALSE(emissive.get<ShadingBinSpecHasExtendedPbr>());
    EXPECT_TRUE(emissive.get<ShadingBinSpecHasPagedGeometry>());
    EXPECT_FALSE(emissive.get<ShadingBinSpecFallbackMaterial>());
    EXPECT_FALSE(emissive.get<ShadingBinSpecClosureTier>());
}

TEST(ShadingBinsTest, LayeredClosuresSelectTheMultiSlabTier)
{
    constexpr GpuMaterialFlags kClosures[] = { GpuMaterialFlags::HasClearcoat,    GpuMaterialFlags::HasSheen,
                                               GpuMaterialFlags::HasAnisotropy,   GpuMaterialFlags::HasThinFilm,
                                               GpuMaterialFlags::HasDualSpecular, GpuMaterialFlags::HasSubsurface };
    for (const GpuMaterialFlags closure: kClosures)
    {
        const gp::UInt32 flags = static_cast<gp::UInt32>(closure);
        EXPECT_TRUE(makeMaterialShadingBinDomain(flags, false).get<ShadingBinSpecClosureTier>()) << flags;
        EXPECT_EQ(classifyVisMaterialModel(flags), VisShadingModel::ExtendedPbr) << flags;
    }

    // Plain, emissive and transmissive materials keep the 1-slab fast bin.
    EXPECT_FALSE(makeMaterialShadingBinDomain(0u, false).get<ShadingBinSpecClosureTier>());
    EXPECT_FALSE(makeMaterialShadingBinDomain(static_cast<gp::UInt32>(GpuMaterialFlags::HasTransmission), false)
                     .get<ShadingBinSpecClosureTier>());
    EXPECT_TRUE(makeFallbackShadingBinDomain().get<ShadingBinSpecClosureTier>());
}

TEST(ShadingBinsTest, BackgroundPsoCacheServesFallbackThenSwitchesToSpecializedOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    const gp::Vector<gp::UInt8> shadeSpirv = compileTestShader(
        "visbuffer/shading/VisBufferShadeBin.hlsl",
        "mainCS",
        rhi::shader::ShaderFrequency::Compute,
        shaderc::ShaderModel::SM_6_6
    );
    ASSERT_FALSE(shadeSpirv.isEmpty());

    const rhi::shader::ComputeShaderRef shadeCS = rhi->createComputeShader(shadeSpirv, rhi::shader::ShaderHash{});
    ASSERT_TRUE(shadeCS.isValid());

    ShadingBinPipelineCache cache{};
    ASSERT_TRUE(cache.initialize(shadeCS.get()));

    // Sky and fallback pipelines are synchronously pre-warmed.
    const ShadingBinPipelineStats initialStats = cache.getStats();
    EXPECT_EQ(initialStats.readyPipelineCount, 2u);
    EXPECT_EQ(initialStats.backgroundCompileCount, 0u);

    bool usedFallback = true;
    rhi::pipeline::ComputePipelineState* const skyPipe = cache.resolvePipeline(makeSkyShadingBinDomain(), usedFallback);
    ASSERT_NE(skyPipe, nullptr);
    EXPECT_FALSE(usedFallback);

    // First use of a new material specialization returns fallback immediately and compiles in the background.
    const ShadingBinFeatureDomain standardDomain = makeMaterialShadingBinDomain(0u, false);
    rhi::pipeline::ComputePipelineState* const firstResolve = cache.resolvePipeline(standardDomain, usedFallback);
    ASSERT_NE(firstResolve, nullptr);
    EXPECT_TRUE(usedFallback);

    cache.waitUntilIdle();
    const ShadingBinPipelineStats afterStats = cache.getStats();
    EXPECT_EQ(afterStats.readyPipelineCount, 3u);
    EXPECT_EQ(afterStats.pendingCompileCount, 0u);
    EXPECT_EQ(afterStats.backgroundCompileCount, 1u);
    EXPECT_EQ(afterStats.fallbackDispatchCount, 1u);

    // Subsequent resolve switches seamlessly to the specialized pipeline with zero fallback.
    rhi::pipeline::ComputePipelineState* const secondResolve = cache.resolvePipeline(standardDomain, usedFallback);
    ASSERT_NE(secondResolve, nullptr);
    EXPECT_FALSE(usedFallback);
    EXPECT_NE(secondResolve, firstResolve);

    cache.shutdown();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(ShadingBinsTest, GpuShadingBinCoverageHitsEveryPixelExactlyOnceOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const gp::StringView kShaderPath = "visbuffer/shading/ShadingBinBuild.hlsl";
    const rhi::shader::ComputeShaderRef countCS = rhi->createComputeShader(
        compileTestShader(kShaderPath, "countCS", rhi::shader::ShaderFrequency::Compute, shaderc::ShaderModel::SM_6_6),
        rhi::shader::ShaderHash{}
    );
    const rhi::shader::ComputeShaderRef reserveCS = rhi->createComputeShader(
        compileTestShader(
            kShaderPath,
            "reserveCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6,
            "GP_SHADING_BIN_ENTRY_RESERVE"
        ),
        rhi::shader::ShaderHash{}
    );
    const rhi::shader::ComputeShaderRef scatterCS = rhi->createComputeShader(
        compileTestShader(
            kShaderPath,
            "scatterCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6,
            "GP_SHADING_BIN_ENTRY_SCATTER"
        ),
        rhi::shader::ShaderHash{}
    );
    ASSERT_TRUE(countCS.isValid() && reserveCS.isValid() && scatterCS.isValid());

    const rhi::pipeline::ComputePipelineStateRef countPipe = rhi->createComputePipelineState(countCS.get());
    const rhi::pipeline::ComputePipelineStateRef reservePipe = rhi->createComputePipelineState(reserveCS.get());
    const rhi::pipeline::ComputePipelineStateRef scatterPipe = rhi->createComputePipelineState(scatterCS.get());
    ASSERT_TRUE(countPipe.isValid() && reservePipe.isValid() && scatterPipe.isValid());

    // Non-multiple-of-8 screen with 132 materials (matching Bistro): mixes coherent 8x8 blocks, divergent
    // checkerboards, sky pixels, and intentionally empty bins.
    constexpr gp::UInt32 kWidth = 97u;
    constexpr gp::UInt32 kHeight = 61u;
    constexpr gp::UInt32 kTotalPixels = kWidth * kHeight;
    constexpr gp::UInt32 kMaterialCount = 132u;
    constexpr gp::UInt32 kBinCount = getShadingBinCount(kMaterialCount);

    gp::Vector<rendercore::VisibleCluster> clusters{};
    clusters.resize(kMaterialCount);
    for (gp::UInt32 m = 0u; m < kMaterialCount; ++m)
    {
        clusters[m].instanceIndex = m;
        clusters[m].meshletIndex = m;
        clusters[m].materialIndex = m;
        clusters[m].flags = 0u;
    }

    gp::Vector<gp::UInt32> expectedBinPerPixel{};
    expectedBinPerPixel.resize(kTotalPixels);
    gp::Vector<gp::UInt32> expectedBinCounts{};
    expectedBinCounts.resize(kBinCount);
    for (gp::UInt32 b = 0u; b < kBinCount; ++b)
    {
        expectedBinCounts[b] = 0u;
    }

    rhi::resource::TextureRef visTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D("TestVisBuf", kWidth, kHeight, kVisBufferFormat)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(visTex.isValid());
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = visTex.get();
        la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        for (gp::UInt32 y = 0u; y < kHeight; ++y)
        {
            gp::UInt32* const row =
                reinterpret_cast<gp::UInt32*>(static_cast<gp::UInt8*>(lr.data) + static_cast<gp::USize>(y) * lr.stride);
            for (gp::UInt32 x = 0u; x < kWidth; ++x)
            {
                gp::UInt32 visId = kVisBufferEmptyId;
                gp::UInt32 bin = kShadingBinSky;
                if (y < 16u && x < 24u)
                {
                    // Coherent sky block (`WaveActiveAllEqual` fast path).
                    visId = kVisBufferEmptyId;
                    bin = kShadingBinSky;
                }
                else if (y < 32u)
                {
                    // Coherent 8x8 material blocks; leave materials 100..131 unused to test empty bins.
                    const gp::UInt32 mat = ((x / 8u) + (y / 8u) * 13u) % 64u;
                    visId = packVisBufferId(mat, (x + y) % 100u);
                    bin = getMaterialShadingBin(mat, kBinCount);
                }
                else
                {
                    // Divergent per-pixel pattern across materials 0..99 + sky.
                    const gp::UInt32 pattern = (x * 7u + y * 13u) % 101u;
                    if (pattern == 0u)
                    {
                        visId = kVisBufferEmptyId;
                        bin = kShadingBinSky;
                    }
                    else
                    {
                        const gp::UInt32 mat = pattern - 1u;
                        visId = packVisBufferId(mat, pattern % 64u);
                        bin = getMaterialShadingBin(mat, kBinCount);
                    }
                }
                row[x] = visId;
                expectedBinPerPixel[y * kWidth + x] = bin;
                ++expectedBinCounts[bin];
            }
        }
        rhi->unlockTexture(cmdList, la);
        const rhi::sync::TransitionInfo tr(
            visTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }

    const rhi::resource::BufferUsageFlags kSrvUsage = rhi::resource::BufferUsageFlags::Static |
                                                      rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                      rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kRwUsage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                     rhi::resource::BufferUsageFlags::UnorderedAccess |
                                                     rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kIndirectRwUsage = kRwUsage | rhi::resource::BufferUsageFlags::DrawIndirect;

    const rhi::resource::BufferRef clusterBuf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "TestClusters",
            kMaterialCount * static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)),
            sizeof(rendercore::VisibleCluster),
            kSrvUsage
        )
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(clusterBuf.isValid());
    {
        void* const mapped =
            cmdList.lockBuffer(clusterBuf.get(), 0u, clusterBuf->getSize(), rhi::resource::ResourceLockMode::WriteOnly);
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(mapped, clusters.data(), clusterBuf->getSize());
        cmdList.unlockBuffer(clusterBuf.get());
        const rhi::sync::TransitionInfo tr(
            clusterBuf.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }

    const rhi::resource::BufferRef countsBuf =
        createZeroBuffer("BinCounts", kBinCount * 4u, 4u, kRwUsage, rhi::sync::ResourceAccess::UAVCompute);
    const rhi::resource::BufferRef metaBuf = createZeroBuffer(
        "BinMeta",
        kBinCount * static_cast<gp::UInt32>(sizeof(ShadingBinMeta)),
        sizeof(ShadingBinMeta),
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef cursorsBuf =
        createZeroBuffer("BinCursors", kBinCount * 4u, 4u, kRwUsage, rhi::sync::ResourceAccess::UAVCompute);
    const rhi::resource::BufferRef indirectBuf =
        createZeroBuffer("BinIndirect", kBinCount * 12u, 4u, kIndirectRwUsage, rhi::sync::ResourceAccess::UAVCompute);
    const rhi::resource::BufferRef pixelsBuf =
        createZeroBuffer("BinPixels", kTotalPixels * 4u, 4u, kRwUsage, rhi::sync::ResourceAccess::UAVCompute);

    const auto makeSrv = [&cmdList, rhi](rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 n)
    {
        return rhi->createShaderResourceView(
            cmdList,
            buf,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(n)
                .asViewDesc()
        );
    };
    const auto makeUav = [&cmdList, rhi](rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 n)
    {
        return rhi->createUnorderedAccessView(
            cmdList,
            buf,
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(n)
                .asViewDesc()
        );
    };

    const rhi::view::ShaderResourceViewRef clusterSrv =
        makeSrv(clusterBuf.get(), sizeof(rendercore::VisibleCluster), kMaterialCount);
    const rhi::view::ShaderResourceViewRef countsSrv = makeSrv(countsBuf.get(), 4u, kBinCount);
    const rhi::view::UnorderedAccessViewRef countsUav = makeUav(countsBuf.get(), 4u, kBinCount);
    const rhi::view::ShaderResourceViewRef metaSrv = makeSrv(metaBuf.get(), sizeof(ShadingBinMeta), kBinCount);
    const rhi::view::UnorderedAccessViewRef metaUav = makeUav(metaBuf.get(), sizeof(ShadingBinMeta), kBinCount);
    const rhi::view::UnorderedAccessViewRef cursorsUav = makeUav(cursorsBuf.get(), 4u, kBinCount);
    const rhi::view::UnorderedAccessViewRef indirectUav = makeUav(indirectBuf.get(), 4u, kBinCount * 3u);
    const rhi::view::UnorderedAccessViewRef pixelsUav = makeUav(pixelsBuf.get(), 4u, kTotalPixels);

    ShadingBinBuildParams params{};
    params.params[0] = kWidth;
    params.params[1] = kHeight;
    params.params[2] = kBinCount;

    const gp::UInt32 groupsX = gp::math::divideAndRoundUp(kWidth, kShadingBinBuildTileSize);
    const gp::UInt32 groupsY = gp::math::divideAndRoundUp(kHeight, kShadingBinBuildTileSize);

    // 1. countCS
    cmdList.setComputePipelineState(countPipe.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        sp.setShaderTexture(1u, visTex.get());
        sp.setShaderResourceViewParameter(2u, clusterSrv.get());
        sp.setUAVParameter(3u, countsUav.get());
        cmdList.setBatchedShaderParameters(countCS.get(), sp);
    }
    cmdList.dispatchComputeShader(groupsX, groupsY, 1u);

    {
        const rhi::sync::TransitionInfo tr(
            countsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }

    // 2. reserveCS
    cmdList.setComputePipelineState(reservePipe.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        sp.setShaderResourceViewParameter(1u, countsSrv.get());
        sp.setUAVParameter(2u, metaUav.get());
        sp.setUAVParameter(3u, cursorsUav.get());
        sp.setUAVParameter(4u, indirectUav.get());
        cmdList.setBatchedShaderParameters(reserveCS.get(), sp);
    }
    cmdList.dispatchComputeShader(1u, 1u, 1u);

    {
        const rhi::sync::TransitionInfo tr[2]{
            rhi::sync::TransitionInfo(
                metaBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                cursorsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(tr, 2u));
    }

    // 3. scatterCS
    cmdList.setComputePipelineState(scatterPipe.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        sp.setShaderTexture(1u, visTex.get());
        sp.setShaderResourceViewParameter(2u, clusterSrv.get());
        sp.setShaderResourceViewParameter(3u, metaSrv.get());
        sp.setUAVParameter(4u, cursorsUav.get());
        sp.setUAVParameter(5u, pixelsUav.get());
        cmdList.setBatchedShaderParameters(scatterCS.get(), sp);
    }
    cmdList.dispatchComputeShader(groupsX, groupsY, 1u);

    {
        const rhi::sync::TransitionInfo tr[3]{
            rhi::sync::TransitionInfo(
                metaBuf.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::CopySrc
            ),
            rhi::sync::TransitionInfo(
                indirectBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            ),
            rhi::sync::TransitionInfo(
                pixelsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(tr, 3u));
    }
    cmdList.blockUntilGPUIdle(true);

    gp::Vector<ShadingBinMeta> metaRead{};
    metaRead.resize(kBinCount);
    {
        const void* const mapped =
            cmdList.lockBuffer(metaBuf.get(), 0u, metaBuf->getSize(), rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(metaRead.data(), mapped, metaBuf->getSize());
        cmdList.unlockBuffer(metaBuf.get());
    }

    gp::Vector<gp::UInt32> indirectRead{};
    indirectRead.resize(kBinCount * 3u);
    {
        const void* const mapped = cmdList.lockBuffer(
            indirectBuf.get(), 0u, indirectBuf->getSize(), rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(indirectRead.data(), mapped, indirectBuf->getSize());
        cmdList.unlockBuffer(indirectBuf.get());
    }

    gp::Vector<gp::UInt32> pixelsRead{};
    pixelsRead.resize(kTotalPixels);
    {
        const void* const mapped =
            cmdList.lockBuffer(pixelsBuf.get(), 0u, pixelsBuf->getSize(), rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(pixelsRead.data(), mapped, pixelsBuf->getSize());
        cmdList.unlockBuffer(pixelsBuf.get());
    }

    // Verify exact prefix sum, indirect args, and 1:1 full-screen coverage (every pixel hit exactly once in its bin).
    gp::Vector<gp::UInt32> pixelHits{};
    pixelHits.resize(kTotalPixels);
    for (gp::UInt32 i = 0u; i < kTotalPixels; ++i)
    {
        pixelHits[i] = 0u;
    }

    gp::UInt32 runningOffset = 0u;
    for (gp::UInt32 b = 0u; b < kBinCount; ++b)
    {
        EXPECT_EQ(metaRead[b].pixelOffset, runningOffset) << "bin " << b;
        EXPECT_EQ(metaRead[b].pixelCount, expectedBinCounts[b]) << "bin " << b;

        const rdg::RDGGroupCount expectedGroups = computeShadingBinDispatchGroups(expectedBinCounts[b]);
        EXPECT_EQ(indirectRead[b * 3u + 0u], expectedGroups.x) << "bin " << b;
        EXPECT_EQ(indirectRead[b * 3u + 1u], expectedGroups.y) << "bin " << b;
        EXPECT_EQ(indirectRead[b * 3u + 2u], 1u) << "bin " << b;

        for (gp::UInt32 k = 0u; k < metaRead[b].pixelCount; ++k)
        {
            const gp::UInt32 packed = pixelsRead[metaRead[b].pixelOffset + k];
            const gp::UInt32 px = unpackShadingBinPixelX(packed);
            const gp::UInt32 py = unpackShadingBinPixelY(packed);
            ASSERT_LT(px, kWidth);
            ASSERT_LT(py, kHeight);
            const gp::UInt32 linear = py * kWidth + px;
            EXPECT_EQ(expectedBinPerPixel[linear], b) << "pixel (" << px << "," << py << ")";
            ++pixelHits[linear];
        }
        runningOffset += metaRead[b].pixelCount;
    }

    EXPECT_EQ(runningOffset, kTotalPixels);
    for (gp::UInt32 i = 0u; i < kTotalPixels; ++i)
    {
        EXPECT_EQ(pixelHits[i], 1u) << "pixel index " << i;
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
