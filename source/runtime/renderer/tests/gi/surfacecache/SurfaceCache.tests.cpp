// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"
#include "CoreMinimal.hpp"
#include "device/DynamicRHI.hpp"
#include "geometry/MeshCardsLayout.hpp"
#include "gi/surfacecache/SurfaceCacheAtlas.hpp"
#include "gi/surfacecache/SurfaceCacheTypes.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/Texture.hpp"               // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "shaders/ComputeShader.hpp"           // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "sync/TransitionDesc.hpp"
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief `$Globals` matching `SurfaceCacheCapture.hlsl`.
struct SurfaceCacheCaptureGlobals
{
    gp::UInt32 tileRect[4]{};
    gp::Float32 surfaceAlbedo[4]{};
    gp::Float32 surfaceNormalAndDepth[4]{};
    gp::Float32 surfaceEmissive[4]{};
};

static_assert(sizeof(SurfaceCacheCaptureGlobals) == 64u, "Must match SurfaceCacheCapture.hlsl $Globals.");

/// @brief `$Globals` matching `SurfaceCacheDebug.hlsl`.
struct SurfaceCacheDebugGlobals
{
    gp::UInt32 debugParams[4]{};
};

static_assert(sizeof(SurfaceCacheDebugGlobals) == 16u, "Must match SurfaceCacheDebug.hlsl $Globals.");

/// @brief Builds a valid `ChunkType::SurfaceCards` payload with `cardCount` axis-aligned cards (`1..6`).
[[nodiscard]] gp::Vector<gp::UInt8> makeCubeCardsChunk(const gp::UInt32 cardCount = 6u) noexcept
{
    rendercore::MeshCardsHeader header{};
    header.localBoundsMin[0] = -1.0f;
    header.localBoundsMin[1] = -1.0f;
    header.localBoundsMin[2] = -1.0f;
    header.localBoundsMax[0] = 1.0f;
    header.localBoundsMax[1] = 1.0f;
    header.localBoundsMax[2] = 1.0f;
    header.cardCount = cardCount;
    header.cardAxisMask = (1u << cardCount) - 1u;

    gp::Vector<gp::UInt8> bytes{};
    bytes.resize(sizeof(header) + static_cast<gp::USize>(cardCount) * sizeof(rendercore::MeshCardDesc), 0u);
    gp::memory::copyMemory(bytes.data(), &header, sizeof(header));

    for (gp::UInt32 i = 0u; i < cardCount; ++i)
    {
        rendercore::MeshCardDesc card{};
        card.axisDirection = i;
        card.localExtent[0] = 1.0f;
        card.localExtent[1] = 1.0f;
        card.localExtent[2] = 0.25f;
        card.surfaceAreaWeight = 4.0f;
        gp::memory::copyMemory(
            bytes.data() + sizeof(header) + static_cast<gp::USize>(i) * sizeof(card), &card, sizeof(card)
        );
    }
    return bytes;
}

}   // namespace

TEST(SurfaceCacheAtlasTest, BudgetedCaptureFeedbackPriorityAndLruEviction)
{
    ValidationRHIScope rhi{};
    ASSERT_TRUE(rhi.initialize(rhi::kNullRHIModuleName));

    // Small atlas: 256x256 with 64x64 pages -> 16 physical pages, strict budget of 4 tiles/frame.
    SurfaceCacheAtlasDesc desc{};
    desc.atlasWidth = 256u;
    desc.atlasHeight = 256u;
    desc.pageSize = 64u;
    desc.maxCapturedTilesPerFrame = 4u;
    desc.maxCapturedTexelsPerFrame = 4u * 64u * 64u;

    SurfaceCacheAtlas atlas(desc);
    ASSERT_TRUE(atlas.initialize());

    const gp::Vector<gp::UInt8> cubeChunk = makeCubeCardsChunk(6u);
    ASSERT_TRUE(rendercore::isValidMeshCardsChunk(gp::ConstVectorView<gp::UInt8>(cubeChunk.data(), cubeChunk.size())));

    // Add 5 instances (30 cards > 16 physical pages) at increasing distances from origin.
    for (gp::UInt32 i = 0u; i < 5u; ++i)
    {
        const math::Matrix3x4F world = math::Matrix3x4F::translation(static_cast<gp::Float32>(i) * 10.0f, 0.0f, 0.0f);
        const gp::UInt32 added =
            atlas.addInstanceCards(i + 1u, world, gp::ConstVectorView<gp::UInt8>(cubeChunk.data(), cubeChunk.size()));
        EXPECT_EQ(added, 6u);
    }

    // Boost card #25 (on the farthest instance) via GPU surface-cache feedback.
    const SurfaceCacheFeedbackEntry feedback[1] = {
        SurfaceCacheFeedbackEntry{ 25u, packSurfaceCacheFeedback(64u, 500u) }
    };
    atlas.processFeedback(gp::ConstVectorView<SurfaceCacheFeedbackEntry>(feedback, 1u), 1ULL);

    gp::Vector<SurfaceCacheCaptureJob> jobs{};
    atlas.selectCaptureJobs(math::Vector3F{ 0.0f, 0.0f, 0.0f }, 1ULL, jobs);

    // Budget must be strictly respected (`<= 4` tiles, `<= 4 * 64^2` texels), and feedback-boosted card #25 wins #1.
    ASSERT_EQ(jobs.size(), 4u);
    EXPECT_EQ(jobs[0].cardId, 25u);
    EXPECT_EQ(jobs[0].resolution, 64u);
    EXPECT_FLOAT_EQ(jobs[0].packedView.viewportSize[0], 64.0f);
    EXPECT_FLOAT_EQ(jobs[0].packedView.viewportSize[1], 64.0f);
    EXPECT_EQ(jobs[0].packedView.hzbIndex, rendercore::kPackedViewNoHzb);

    const SurfaceCacheStats stats1 = atlas.getStats();
    EXPECT_EQ(stats1.capturedCardsThisFrame, 4u);
    EXPECT_EQ(stats1.capturedTexelsThisFrame, 4u * 64u * 64u);
    EXPECT_EQ(stats1.budgetDeferredCardCount, 26u);
    EXPECT_EQ(stats1.feedbackRequestsProcessed, 1u);
    EXPECT_EQ(stats1.evictedPagesThisFrame, 0u);

    // Run 4 more frames (total 20 captures > 16 physical pages) -> LRU eviction must engage without exceeding budget.
    gp::UInt32 totalEvictions = 0u;
    for (gp::UInt64 frame = 2ULL; frame <= 5ULL; ++frame)
    {
        atlas.selectCaptureJobs(math::Vector3F{ 0.0f, 0.0f, 0.0f }, frame, jobs);
        EXPECT_LE(jobs.size(), desc.maxCapturedTilesPerFrame);
        EXPECT_LE(atlas.getStats().capturedTexelsThisFrame, desc.maxCapturedTexelsPerFrame);
        totalEvictions += atlas.getStats().evictedPagesThisFrame;
    }
    EXPECT_GE(totalEvictions, 4u);
    EXPECT_EQ(atlas.getStats().allocatedPageCount, 16u);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    EXPECT_TRUE(atlas.syncCardsToGpu(cmdList));
    EXPECT_NE(atlas.getCardsGpuBuffer(), nullptr);

    atlas.release();
    EXPECT_EQ(atlas.getStats().allocatedPageCount, 0u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(SurfaceCacheAtlasTest, MovedInstanceKeepsItsCardsAndRecaptures)
{
    SurfaceCacheAtlas atlas{};
    ASSERT_EQ(atlas.addInstanceBoxCards(1u, math::Vector3F{ 0.0f, 0.0f, 0.0f }, 1.0f), 6u);
    gp::Vector<SurfaceCacheCaptureJob> jobs{};
    atlas.selectCaptureJobs(math::Vector3F{ 0.0f, 0.0f, 0.0f }, 1ULL, jobs);
    ASSERT_EQ(jobs.size(), 6u);
    const gp::Float32 pageU = atlas.getCardsGpuData()[0u].atlasUvMinAndScale[0];

    EXPECT_EQ(atlas.addInstanceBoxCards(1u, math::Vector3F{ 5.0f, 0.0f, 0.0f }, 2.0f), 6u);
    ASSERT_EQ(atlas.getCardsGpuData().size(), 6u) << "Moving every frame must not grow the card table.";
    EXPECT_FLOAT_EQ(atlas.getCardsGpuData()[0u].worldCenterAndHalfDepth[0], 5.0f);
    EXPECT_FLOAT_EQ(atlas.getCardsGpuData()[0u].atlasUvMinAndScale[0], pageU);
    atlas.selectCaptureJobs(math::Vector3F{ 0.0f, 0.0f, 0.0f }, 2ULL, jobs);
    EXPECT_EQ(jobs.size(), 6u);

    atlas.selectCaptureJobs(math::Vector3F{ 0.0f, 0.0f, 0.0f }, 3ULL, jobs);
    EXPECT_TRUE(jobs.isEmpty());
    atlas.invalidateAllCards();
    atlas.selectCaptureJobs(math::Vector3F{ 0.0f, 0.0f, 0.0f }, 4ULL, jobs);
    EXPECT_EQ(jobs.size(), 6u);
}

TEST(SurfaceCacheAtlasTest, OwnersAreTheNearestAndCardSlotsAreReused)
{
    // Same size along +X; key 9 is too small to deserve cards, key 8 surrounds the camera.
    gp::Vector<GiInstanceRecord> instances{};
    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        GiInstanceRecord instance{};
        instance.handle.index = 10u + i;
        instance.worldBounds[0] = static_cast<gp::Float32>(i) * 10.0f;
        instance.worldBounds[3] = 1.0f;
        instances.pushBack(instance);
    }
    GiInstanceRecord tiny{};
    tiny.handle.index = 9u;
    tiny.worldBounds[3] = 0.01f;
    instances.pushBack(tiny);
    GiInstanceRecord street{};
    street.handle.index = 8u;
    street.worldBounds[3] = 100.0f;
    instances.pushBack(street);

    SurfaceCacheAtlas atlas{};
    gp::Vector<gp::UInt32> owners{};
    const auto update = [&atlas, &instances, &owners](const gp::Float32 cameraX) -> void
    {
        atlas.selectOwners(instances, math::Vector3F{ cameraX, 5.0f, 0.0f }, 2u, owners);
        for (const gp::UInt32 owner: owners)
        {
            const GiInstanceRecord& instance = instances[owner];
            if (!atlas.hasInstanceCards(instance.handle.index))
            {
                const math::Vector3F center{ instance.worldBounds[0], 0.0f, 0.0f };
                EXPECT_EQ(atlas.addInstanceBoxCards(instance.handle.index, center, 1.0f), 6u);
            }
        }
    };

    update(-1.0f);
    ASSERT_EQ(owners.size(), 2u);
    EXPECT_EQ(owners[0u], 0u);
    EXPECT_EQ(owners[1u], 1u);

    // Slightly past the midpoint of keys 10 and 12: the current owner keeps its cards.
    update(10.5f);
    EXPECT_TRUE(atlas.hasInstanceCards(10u));
    EXPECT_FALSE(atlas.hasInstanceCards(12u));

    update(31.0f);
    EXPECT_FALSE(atlas.hasInstanceCards(10u));
    EXPECT_TRUE(atlas.hasInstanceCards(12u));
    EXPECT_TRUE(atlas.hasInstanceCards(13u));
    EXPECT_EQ(atlas.getCardsGpuData().size(), 12u) << "New owners must reuse the slots of the old ones.";

    instances.clear();
    update(31.0f);
    EXPECT_FALSE(atlas.hasInstanceCards(13u)) << "An instance that left the scene must lose its cards.";
}

TEST(SurfaceCacheGpuTest, CardAtlasCaptureAndDebugViewOnVulkan)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    const gp::Vector<gp::UInt8> captureSpv = compileTestShader(
        "gi/surfacecache/SurfaceCacheCapture.hlsl", "captureCardCS", rhi::shader::ShaderFrequency::Compute
    );
    const gp::Vector<gp::UInt8> debugSpv =
        compileTestShader("gi/surfacecache/SurfaceCacheDebug.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute);
    ASSERT_FALSE(captureSpv.isEmpty());
    ASSERT_FALSE(debugSpv.isEmpty());

    rhi::DynamicRHI* const dynRhi = rhi::getDynamicRHI();
    ASSERT_NE(dynRhi, nullptr);

    rhi::shader::ComputeShaderRef captureShader = dynRhi->createComputeShader(captureSpv, {});
    rhi::shader::ComputeShaderRef debugShader = dynRhi->createComputeShader(debugSpv, {});
    ASSERT_TRUE(captureShader.isValid() && debugShader.isValid());

    rhi::pipeline::ComputePipelineStateRef capturePso = dynRhi->createComputePipelineState(captureShader.get());
    rhi::pipeline::ComputePipelineStateRef debugPso = dynRhi->createComputePipelineState(debugShader.get());
    ASSERT_TRUE(capturePso.isValid() && debugPso.isValid());

    rhi::pipeline::SamplerStateRef linearClampSampler = dynRhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    ASSERT_TRUE(linearClampSampler.isValid());

    SurfaceCacheAtlasDesc desc{};
    desc.atlasWidth = 128u;
    desc.atlasHeight = 128u;
    desc.pageSize = 64u;
    desc.maxCapturedTilesPerFrame = 2u;
    desc.maxCapturedTexelsPerFrame = 2u * 64u * 64u;

    SurfaceCacheAtlas atlas(desc);
    ASSERT_TRUE(atlas.initialize());

    const gp::Vector<gp::UInt8> singleCard = makeCubeCardsChunk(1u);
    ASSERT_EQ(
        atlas.addInstanceCards(
            1u, math::Matrix3x4F::identity(), gp::ConstVectorView<gp::UInt8>(singleCard.data(), singleCard.size())
        ),
        1u
    );
    ASSERT_EQ(
        atlas.addInstanceCards(
            2u,
            math::Matrix3x4F::translation(2.0f, 0.0f, 0.0f),
            gp::ConstVectorView<gp::UInt8>(singleCard.data(), singleCard.size())
        ),
        1u
    );

    gp::Vector<SurfaceCacheCaptureJob> jobs{};
    atlas.selectCaptureJobs(math::Vector3F{ 0.0f, 0.0f, 0.0f }, 1ULL, jobs);
    ASSERT_EQ(jobs.size(), 2u);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::view::UnorderedAccessViewRef albedoUav = dynRhi->createUnorderedAccessView(
        cmdList,
        atlas.getAlbedoAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef normalUav = dynRhi->createUnorderedAccessView(
        cmdList,
        atlas.getNormalAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef emissiveUav = dynRhi->createUnorderedAccessView(
        cmdList,
        atlas.getEmissiveAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef depthUav = dynRhi->createUnorderedAccessView(
        cmdList,
        atlas.getDepthAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );

    const rhi::sync::TransitionInfo toUav[4] = {
        rhi::sync::TransitionInfo(
            atlas.getAlbedoAtlas(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
        ),
        rhi::sync::TransitionInfo(
            atlas.getNormalAtlas(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
        ),
        rhi::sync::TransitionInfo(
            atlas.getEmissiveAtlas(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
        ),
        rhi::sync::TransitionInfo(
            atlas.getDepthAtlas(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toUav, 4u));

    // Capture job 0 (red wall) and job 1 (white floor) into their allocated physical atlas tiles.
    cmdList.setComputePipelineState(capturePso.get());
    for (gp::UInt32 j = 0u; j < 2u; ++j)
    {
        const SurfaceCacheCaptureJob& job = jobs[j];
        SurfaceCacheCaptureGlobals globals{};
        globals.tileRect[0] = job.pageOriginX;
        globals.tileRect[1] = job.pageOriginY;
        globals.tileRect[2] = job.resolution;
        globals.tileRect[3] = job.resolution;

        if (j == 0u)
        {
            globals.surfaceAlbedo[0] = 0.9f;
            globals.surfaceAlbedo[1] = 0.1f;
            globals.surfaceAlbedo[2] = 0.1f;
            globals.surfaceAlbedo[3] = 1.0f;
            globals.surfaceNormalAndDepth[0] = 1.0f;
            globals.surfaceNormalAndDepth[1] = 0.0f;
            globals.surfaceNormalAndDepth[2] = 0.0f;
            globals.surfaceNormalAndDepth[3] = 0.25f;
            globals.surfaceEmissive[0] = 0.4f;
            globals.surfaceEmissive[1] = 0.0f;
            globals.surfaceEmissive[2] = 0.0f;
        }
        else
        {
            globals.surfaceAlbedo[0] = 0.85f;
            globals.surfaceAlbedo[1] = 0.85f;
            globals.surfaceAlbedo[2] = 0.85f;
            globals.surfaceAlbedo[3] = 1.0f;
            globals.surfaceNormalAndDepth[0] = 0.0f;
            globals.surfaceNormalAndDepth[1] = 1.0f;
            globals.surfaceNormalAndDepth[2] = 0.0f;
            globals.surfaceNormalAndDepth[3] = 0.5f;
            globals.surfaceEmissive[0] = 0.0f;
            globals.surfaceEmissive[1] = 0.0f;
            globals.surfaceEmissive[2] = 0.0f;
        }

        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        sp.setUAVParameter(1u, albedoUav.get());
        sp.setUAVParameter(2u, normalUav.get());
        sp.setUAVParameter(3u, emissiveUav.get());
        sp.setUAVParameter(4u, depthUav.get());
        cmdList.setBatchedShaderParameters(captureShader.get(), sp);
        cmdList.dispatchComputeShader(job.resolution / 8u, job.resolution / 8u, 1u);
    }

    const rhi::sync::TransitionInfo toSrv[4] = {
        rhi::sync::TransitionInfo(
            atlas.getAlbedoAtlas(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        ),
        rhi::sync::TransitionInfo(
            atlas.getNormalAtlas(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        ),
        rhi::sync::TransitionInfo(
            atlas.getEmissiveAtlas(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        ),
        rhi::sync::TransitionInfo(
            atlas.getDepthAtlas(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toSrv, 4u));

    // Render 64x64 2x2 debug atlas view (`Albedo | Normal` / `Emissive | Depth`).
    constexpr gp::UInt32 kDebugEdge = 64u;
    rhi::resource::TextureRef debugTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "SurfaceCacheDebugOut",
            static_cast<gp::Int32>(kDebugEdge),
            static_cast<gp::Int32>(kDebugEdge),
            rhi::PixelFormat::R32G32B32A32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::UAV | rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    ASSERT_TRUE(debugTex.isValid());
    const rhi::view::UnorderedAccessViewRef debugUav = dynRhi->createUnorderedAccessView(
        cmdList,
        debugTex.get(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );

    SurfaceCacheDebugGlobals debugGlobals{};
    debugGlobals.debugParams[0] = kDebugEdge;
    debugGlobals.debugParams[1] = kDebugEdge;
    debugGlobals.debugParams[2] = desc.atlasWidth;
    debugGlobals.debugParams[3] = desc.pageSize;

    cmdList.setComputePipelineState(debugPso.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(debugGlobals)), &debugGlobals);
        sp.setShaderTexture(1u, atlas.getAlbedoAtlas());
        sp.setShaderTexture(2u, atlas.getNormalAtlas());
        sp.setShaderTexture(3u, atlas.getEmissiveAtlas());
        sp.setShaderTexture(4u, atlas.getDepthAtlas());
        sp.setShaderSampler(5u, linearClampSampler.get());
        sp.setUAVParameter(6u, debugUav.get());
        cmdList.setBatchedShaderParameters(debugShader.get(), sp);
    }
    cmdList.dispatchComputeShader(kDebugEdge / 8u, kDebugEdge / 8u, 1u);

    const rhi::sync::TransitionInfo toCopySrc(
        debugTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopySrc, 1u));
    cmdList.blockUntilGPUIdle(true);

    rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = debugTex.get();
    lockArgs.mipIndex = 0u;
    lockArgs.arrayIndex = 0u;
    lockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
    const rhi::resource::TextureLockResult locked = cmdList.lockTexture(lockArgs);
    ASSERT_NE(locked.data, nullptr);

    // Sample the center of job 0's tile inside each of the 4 quadrants of the 64x64 debug view.
    const gp::UInt32 tileCenterX = (jobs[0].pageOriginX + 32u) * 32u / 128u;
    const gp::UInt32 tileCenterY = (jobs[0].pageOriginY + 32u) * 32u / 128u;

    const auto readPixel = [&locked](const gp::UInt32 x, const gp::UInt32 y) -> const gp::Float32*
    {
        return reinterpret_cast<const gp::Float32*>(
                   static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride
               ) +
               x * 4u;
    };

    // Top-left: Albedo (red wall: 0.9, 0.1, 0.1).
    const gp::Float32* const pAlbedo = readPixel(tileCenterX, tileCenterY);
    EXPECT_NEAR(pAlbedo[0], 0.9f, 0.02f);
    EXPECT_NEAR(pAlbedo[1], 0.1f, 0.02f);
    EXPECT_NEAR(pAlbedo[2], 0.1f, 0.02f);

    // Top-right: Encoded normal (+1, 0, 0 -> 1.0, 0.5, 0.5).
    const gp::Float32* const pNormal = readPixel(32u + tileCenterX, tileCenterY);
    EXPECT_NEAR(pNormal[0], 1.0f, 0.02f);
    EXPECT_NEAR(pNormal[1], 0.5f, 0.02f);
    EXPECT_NEAR(pNormal[2], 0.5f, 0.02f);

    // Bottom-left: Emissive (0.4, 0.0, 0.0).
    const gp::Float32* const pEmissive = readPixel(tileCenterX, 32u + tileCenterY);
    EXPECT_NEAR(pEmissive[0], 0.4f, 0.02f);
    EXPECT_NEAR(pEmissive[1], 0.0f, 0.02f);

    // Bottom-right: Depth (0.25).
    const gp::Float32* const pDepth = readPixel(32u + tileCenterX, 32u + tileCenterY);
    EXPECT_NEAR(pDepth[0], 0.25f, 0.02f);

    cmdList.unlockTexture(lockArgs);
    atlas.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(SurfaceCacheAtlasTest, BoxCardsRegistrationAllocatesSixCardsAndTracksInstance)
{
    ValidationRHIScope rhi{};
    ASSERT_TRUE(rhi.initialize(rhi::kNullRHIModuleName));

    SurfaceCacheAtlasDesc desc{};
    desc.atlasWidth = 256u;
    desc.atlasHeight = 256u;
    desc.pageSize = 64u;
    desc.maxCapturedTilesPerFrame = 6u;
    desc.maxCapturedTexelsPerFrame = 6u * 64u * 64u;

    SurfaceCacheAtlas atlas(desc);
    ASSERT_TRUE(atlas.initialize());

    EXPECT_FALSE(atlas.hasInstanceCards(42u));
    const gp::UInt32 added = atlas.addInstanceBoxCards(42u, math::Vector3F{ 1.0f, 2.0f, 3.0f }, 1.5f);
    EXPECT_EQ(added, 6u);
    EXPECT_TRUE(atlas.hasInstanceCards(42u));

    gp::Vector<SurfaceCacheCaptureJob> jobs{};
    atlas.selectCaptureJobs(math::Vector3F{ 1.0f, 2.0f, 3.0f }, 1ULL, jobs);
    EXPECT_EQ(jobs.size(), 6u);

    atlas.release();
    EXPECT_FALSE(atlas.hasInstanceCards(42u));
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
