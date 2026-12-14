// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/clipmaps/Clipmap3D.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "device/DynamicRHI.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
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

/// @brief `$Globals` matching `Clipmap3DProbe.hlsl`.
struct ClipmapProbeGlobals
{
    Clipmap3DLevelGpuData level{};
    gp::UInt32 slabMin[4]{};
    gp::UInt32 slabMax[4]{};
};

static_assert(sizeof(ClipmapProbeGlobals) == 96u, "ClipmapProbeGlobals must match Clipmap3DProbe.hlsl $Globals.");

/// @brief Verifies that `update.slabs` partition the exact newly exposed region with zero overlap and zero interior
///        writes.
/// @param[in] resolution Voxels per axis.
/// @param[in] update Level update record to validate.
void verifyDisjointScrollSlabs(const gp::UInt32 resolution, const Clipmap3DLevelUpdate& update) noexcept
{
    const gp::USize totalVoxels =
        static_cast<gp::USize>(resolution) * static_cast<gp::USize>(resolution) * static_cast<gp::USize>(resolution);
    gp::Vector<gp::UInt8> hitCounts{};
    hitCounts.resize(totalVoxels, 0u);

    for (gp::UInt32 s = 0u; s < update.slabCount; ++s)
    {
        const Clipmap3DUpdateSlab& slab = update.slabs[s];
        EXPECT_LE(slab.minVoxel[0], slab.maxVoxel[0]);
        EXPECT_LE(slab.minVoxel[1], slab.maxVoxel[1]);
        EXPECT_LE(slab.minVoxel[2], slab.maxVoxel[2]);
        EXPECT_LE(slab.maxVoxel[0], resolution);
        EXPECT_LE(slab.maxVoxel[1], resolution);
        EXPECT_LE(slab.maxVoxel[2], resolution);

        for (gp::UInt32 z = slab.minVoxel[2]; z < slab.maxVoxel[2]; ++z)
        {
            for (gp::UInt32 y = slab.minVoxel[1]; y < slab.maxVoxel[1]; ++y)
            {
                for (gp::UInt32 x = slab.minVoxel[0]; x < slab.maxVoxel[0]; ++x)
                {
                    const gp::USize flat = (static_cast<gp::USize>(z) * resolution + y) * resolution + x;
                    ++hitCounts[flat];
                }
            }
        }
    }

    const gp::Int64 dx = update.scrollDeltaVoxels[0];
    const gp::Int64 dy = update.scrollDeltaVoxels[1];
    const gp::Int64 dz = update.scrollDeltaVoxels[2];
    const gp::Int64 resI64 = static_cast<gp::Int64>(resolution);

    gp::UInt64 expectedNewVoxels = 0ULL;
    for (gp::UInt32 z = 0u; z < resolution; ++z)
    {
        for (gp::UInt32 y = 0u; y < resolution; ++y)
        {
            for (gp::UInt32 x = 0u; x < resolution; ++x)
            {
                const gp::Int64 oldX = static_cast<gp::Int64>(x) + dx;
                const gp::Int64 oldY = static_cast<gp::Int64>(y) + dy;
                const gp::Int64 oldZ = static_cast<gp::Int64>(z) + dz;
                const bool wasInsideOld =
                    (oldX >= 0 && oldX < resI64) && (oldY >= 0 && oldY < resI64) && (oldZ >= 0 && oldZ < resI64);
                const gp::USize flat = (static_cast<gp::USize>(z) * resolution + y) * resolution + x;
                if (wasInsideOld)
                {
                    EXPECT_EQ(hitCounts[flat], 0u) << "Retained interior voxel (" << x << "," << y << "," << z
                                                   << ") must not be touched by scroll slabs.";
                }
                else
                {
                    EXPECT_EQ(hitCounts[flat], 1u)
                        << "Newly exposed voxel (" << x << "," << y << "," << z << ") must be covered exactly once.";
                    ++expectedNewVoxels;
                }
            }
        }
    }

    EXPECT_EQ(update.updatedVoxelCount, expectedNewVoxels);
}

}   // namespace

TEST(Clipmap3DTest, LevelExtentsScaleByPowerOfTwoAndResetForcesFullUpdate)
{
    Clipmap3DDesc desc{};
    desc.resolution = 16u;
    desc.snapGranularity = 1u;
    desc.levelCount = 4u;
    desc.level0HalfExtent = 8.0f;
    desc.extentScale = 2.0f;

    Clipmap3D clipmap(desc);
    EXPECT_FALSE(clipmap.isInitialized());
    EXPECT_EQ(clipmap.getLevelCount(), 4u);

    clipmap.update(math::Vector3F{ 0.0f, 0.0f, 0.0f });
    EXPECT_TRUE(clipmap.isInitialized());

    const Clipmap3DStats& stats = clipmap.getStats();
    EXPECT_EQ(stats.levelCount, 4u);
    EXPECT_EQ(stats.fullUpdateLevelCount, 4u);
    EXPECT_EQ(stats.partialUpdateLevelCount, 0u);
    EXPECT_EQ(stats.stationaryLevelCount, 0u);
    EXPECT_EQ(stats.updatedVoxelsThisFrame, 4ULL * 16ULL * 16ULL * 16ULL);
    EXPECT_EQ(stats.totalVoxelsAcrossLevels, 4ULL * 16ULL * 16ULL * 16ULL);

    Float32 expectedExtent = 8.0f;
    for (gp::UInt32 level = 0u; level < 4u; ++level)
    {
        const Clipmap3DLevelGpuData& gpu = clipmap.getLevelGpuData(level);
        EXPECT_FLOAT_EQ(gpu.centerAndHalfExtent[3], expectedExtent);
        EXPECT_FLOAT_EQ(gpu.voxelSizeAndInvExtent[0], (2.0f * expectedExtent) / 16.0f);
        EXPECT_TRUE(clipmap.getLevelUpdate(level).isFullUpdate);
        EXPECT_EQ(clipmap.getLevelUpdate(level).slabCount, 1u);
        expectedExtent *= 2.0f;
    }

    // Reset must force a full update on the next frame even at the same position.
    clipmap.reset();
    EXPECT_FALSE(clipmap.isInitialized());
    clipmap.update(math::Vector3F{ 0.0f, 0.0f, 0.0f });
    EXPECT_EQ(clipmap.getStats().fullUpdateLevelCount, 4u);
}

TEST(Clipmap3DTest, StationaryFocusTouchesZeroVoxels)
{
    Clipmap3DDesc desc{};
    desc.resolution = 16u;
    desc.snapGranularity = 1u;
    desc.levelCount = 3u;
    desc.level0HalfExtent = 8.0f;   // voxelSize = 1.0 at level 0

    Clipmap3D clipmap(desc);
    clipmap.update(math::Vector3F{ 0.0f, 0.0f, 0.0f });

    // Move by less than half a voxel on all axes: all levels remain stationary.
    clipmap.update(math::Vector3F{ 0.25f, -0.25f, 0.2f });

    const Clipmap3DStats& stats = clipmap.getStats();
    EXPECT_EQ(stats.fullUpdateLevelCount, 0u);
    EXPECT_EQ(stats.partialUpdateLevelCount, 0u);
    EXPECT_EQ(stats.stationaryLevelCount, 3u);
    EXPECT_EQ(stats.totalSlabsThisFrame, 0u);
    EXPECT_EQ(stats.updatedVoxelsThisFrame, 0ULL);
}

TEST(Clipmap3DTest, ScrollUpdatesTouchOnlyNewSlabsExactVolumeAndNoOverlap)
{
    Clipmap3DDesc desc{};
    desc.resolution = 16u;
    desc.snapGranularity = 1u;
    desc.levelCount = 2u;
    desc.level0HalfExtent = 8.0f;   // level 0 voxelSize = 1.0, level 1 voxelSize = 2.0

    Clipmap3D clipmap(desc);
    clipmap.update(math::Vector3F{ 0.0f, 0.0f, 0.0f });

    // 1-axis scroll (+3 voxels on level 0, +1 or +2 on level 1).
    clipmap.update(math::Vector3F{ 3.0f, 0.0f, 0.0f });
    {
        const Clipmap3DLevelUpdate& u0 = clipmap.getLevelUpdate(0u);
        EXPECT_FALSE(u0.isFullUpdate);
        EXPECT_EQ(u0.slabCount, 1u);
        EXPECT_EQ(u0.scrollDeltaVoxels[0], 3);
        EXPECT_EQ(u0.updatedVoxelCount, 3ULL * 16ULL * 16ULL);
        verifyDisjointScrollSlabs(16u, u0);
    }

    // 2-axis scroll (-2 X, +4 Z on level 0).
    clipmap.update(math::Vector3F{ 1.0f, 0.0f, 4.0f });
    {
        const Clipmap3DLevelUpdate& u0 = clipmap.getLevelUpdate(0u);
        EXPECT_FALSE(u0.isFullUpdate);
        EXPECT_EQ(u0.slabCount, 2u);
        EXPECT_EQ(u0.scrollDeltaVoxels[0], -2);
        EXPECT_EQ(u0.scrollDeltaVoxels[1], 0);
        EXPECT_EQ(u0.scrollDeltaVoxels[2], 4);
        EXPECT_EQ(u0.updatedVoxelCount, 16ULL * 16ULL * 16ULL - 14ULL * 16ULL * 12ULL);
        verifyDisjointScrollSlabs(16u, u0);
    }

    // 3-axis diagonal scroll (+2 X, -3 Y, +1 Z on level 0).
    clipmap.update(math::Vector3F{ 3.0f, -3.0f, 5.0f });
    {
        const Clipmap3DLevelUpdate& u0 = clipmap.getLevelUpdate(0u);
        EXPECT_FALSE(u0.isFullUpdate);
        EXPECT_EQ(u0.slabCount, 3u);
        EXPECT_EQ(u0.scrollDeltaVoxels[0], 2);
        EXPECT_EQ(u0.scrollDeltaVoxels[1], -3);
        EXPECT_EQ(u0.scrollDeltaVoxels[2], 1);
        const gp::UInt64 expected = 16ULL * 16ULL * 16ULL - 14ULL * 13ULL * 15ULL;
        EXPECT_EQ(u0.updatedVoxelCount, expected);
        verifyDisjointScrollSlabs(16u, u0);

        // Stat verifies partial update touched strictly fewer voxels than the full volume.
        EXPECT_LT(clipmap.getStats().updatedVoxelsThisFrame, clipmap.getStats().totalVoxelsAcrossLevels);
        EXPECT_EQ(clipmap.getStats().fullUpdateLevelCount, 0u);
    }
}

TEST(Clipmap3DTest, ToroidalAddressingIsInvariantAcrossScrolls)
{
    Clipmap3DDesc desc{};
    desc.resolution = 16u;
    desc.snapGranularity = 1u;
    desc.levelCount = 2u;
    desc.level0HalfExtent = 8.0f;   // voxelSize = 1.0

    Clipmap3D clipmap(desc);
    clipmap.update(math::Vector3F{ 0.0f, 0.0f, 0.0f });

    // Fixed world point inside level 0 across several positive and negative scrolls (including wrap-around).
    const math::Vector3F probePoint{ 2.5f, -1.5f, 3.5f };

    gp::UInt32 initialLogical[3]{};
    gp::UInt32 initialPhysical[3]{};
    gp::Float32 initialUvw[3]{};
    ASSERT_TRUE(clipmap.worldToLogicalVoxel(0u, probePoint, initialLogical));
    ASSERT_TRUE(
        clipmap.logicalToPhysical(0u, initialLogical[0], initialLogical[1], initialLogical[2], initialPhysical)
    );
    ASSERT_TRUE(clipmap.worldToToroidalUvw(0u, probePoint, initialUvw));

    const math::Vector3F focusPositions[] = {
        {  3.0f, -2.0f, 4.0f },
        {  5.0f, -4.0f, 6.0f },
        { -1.0f,  1.0f, 0.0f },
        {  4.0f, -3.0f, 2.0f },
    };

    for (const math::Vector3F& focus: focusPositions)
    {
        clipmap.update(focus);

        gp::UInt32 logical[3]{};
        gp::UInt32 physical[3]{};
        gp::Float32 uvw[3]{};
        ASSERT_TRUE(clipmap.worldToLogicalVoxel(0u, probePoint, logical));
        ASSERT_TRUE(clipmap.logicalToPhysical(0u, logical[0], logical[1], logical[2], physical));
        ASSERT_TRUE(clipmap.worldToToroidalUvw(0u, probePoint, uvw));

        EXPECT_EQ(physical[0], initialPhysical[0]);
        EXPECT_EQ(physical[1], initialPhysical[1]);
        EXPECT_EQ(physical[2], initialPhysical[2]);

        EXPECT_NEAR(uvw[0], initialUvw[0], 1e-5f);
        EXPECT_NEAR(uvw[1], initialUvw[1], 1e-5f);
        EXPECT_NEAR(uvw[2], initialUvw[2], 1e-5f);
    }

    // Level selection picks finest level containing query point with margin.
    clipmap.update(math::Vector3F{ 0.0f, 0.0f, 0.0f });
    EXPECT_EQ(clipmap.selectLevel(math::Vector3F{ 2.0f, 0.0f, 0.0f }, 1.0f), 0u);
    EXPECT_EQ(clipmap.selectLevel(math::Vector3F{ 10.0f, 0.0f, 0.0f }, 1.0f), 1u);
    EXPECT_EQ(clipmap.selectLevel(math::Vector3F{ 50.0f, 0.0f, 0.0f }, 1.0f), kClipmap3DInvalidLevel);
}

TEST(Clipmap3DTest, LargeJumpFallsBackToFullUpdateAndSnapGranularityQuantizesScroll)
{
    Clipmap3DDesc desc{};
    desc.resolution = 32u;
    desc.snapGranularity = 8u;       // 8-voxel brick snapping (as used by Global SDF)
    desc.levelCount = 2u;
    desc.level0HalfExtent = 16.0f;   // voxelSize = 1.0, snapWorld = 8.0

    Clipmap3D clipmap(desc);
    clipmap.update(math::Vector3F{ 0.0f, 0.0f, 0.0f });

    // Move 3 world units (< half of 8-unit snap quantum): zero voxels touched.
    clipmap.update(math::Vector3F{ 3.0f, -2.5f, 3.5f });
    EXPECT_EQ(clipmap.getStats().updatedVoxelsThisFrame, 0ULL);

    // Move 8 world units: snaps by exactly 8 voxels on level 0.
    clipmap.update(math::Vector3F{ 8.0f, 0.0f, 0.0f });
    EXPECT_FALSE(clipmap.getLevelUpdate(0u).isFullUpdate);
    EXPECT_EQ(clipmap.getLevelUpdate(0u).scrollDeltaVoxels[0], 8);
    EXPECT_EQ(clipmap.getLevelUpdate(0u).updatedVoxelCount, 8ULL * 32ULL * 32ULL);

    // Teleport 100 world units (>= resolution * voxelSize): forces full update on level 0.
    clipmap.update(math::Vector3F{ 100.0f, 0.0f, 0.0f });
    EXPECT_TRUE(clipmap.getLevelUpdate(0u).isFullUpdate);
    EXPECT_EQ(clipmap.getLevelUpdate(0u).slabCount, 1u);
    EXPECT_EQ(clipmap.getLevelUpdate(0u).updatedVoxelCount, 32ULL * 32ULL * 32ULL);
}

TEST(Clipmap3DGpuTest, ScrollUpdatesTouchOnlyNewSlabsInTexture3DOnVulkan)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    const gp::Vector<gp::UInt8> updateSpv = compileTestShader(
        "/Engine/RendererTests/gi/clipmaps/Clipmap3DProbe.hlsl",
        "updateSlabCS",
        rhi::shader::ShaderFrequency::Compute,
        shaderc::ShaderModel::SM_6_0,
        "GP_CLIPMAP_ENTRY_UPDATE"
    );
    const gp::Vector<gp::UInt8> verifySpv = compileTestShader(
        "/Engine/RendererTests/gi/clipmaps/Clipmap3DProbe.hlsl",
        "verifyVolumeCS",
        rhi::shader::ShaderFrequency::Compute,
        shaderc::ShaderModel::SM_6_0,
        "GP_CLIPMAP_ENTRY_VERIFY"
    );
    ASSERT_FALSE(updateSpv.isEmpty());
    ASSERT_FALSE(verifySpv.isEmpty());

    rhi::DynamicRHI* const dynRhi = rhi::getDynamicRHI();
    ASSERT_NE(dynRhi, nullptr);

    rhi::shader::ComputeShaderRef updateShader = dynRhi->createComputeShader(updateSpv, {});
    rhi::shader::ComputeShaderRef verifyShader = dynRhi->createComputeShader(verifySpv, {});
    ASSERT_TRUE(updateShader.isValid());
    ASSERT_TRUE(verifyShader.isValid());

    rhi::pipeline::ComputePipelineStateRef updatePso = dynRhi->createComputePipelineState(updateShader.get());
    rhi::pipeline::ComputePipelineStateRef verifyPso = dynRhi->createComputePipelineState(verifyShader.get());
    ASSERT_TRUE(updatePso.isValid());
    ASSERT_TRUE(verifyPso.isValid());

    constexpr gp::UInt32 kRes = 16u;
    constexpr gp::UInt32 kTotalVoxels = kRes * kRes * kRes;

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    rhi::resource::TextureRef volume = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create3D(
            "Clipmap3DTestVolume",
            static_cast<gp::Int32>(kRes),
            static_cast<gp::Int32>(kRes),
            static_cast<gp::Int32>(kRes),
            rhi::PixelFormat::R32_UInt
        )
            .setFlags(rhi::resource::TextureCreateFlags::UAV | rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    ASSERT_TRUE(volume.isValid());

    rhi::view::UnorderedAccessViewRef volumeUav = dynRhi->createUnorderedAccessView(
        cmdList,
        volume.get(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture3D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    ASSERT_TRUE(volumeUav.isValid());

    constexpr gp::UInt32 kStatsCount = 4u;
    rhi::resource::BufferRef statsBuffer = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "Clipmap3DTestStats",
            kStatsCount * sizeof(gp::UInt32),
            sizeof(gp::UInt32),
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
                rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::ShaderResource |
                rhi::resource::BufferUsageFlags::SourceCopy
        )
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    ASSERT_TRUE(statsBuffer.isValid());

    rhi::view::UnorderedAccessViewRef statsUav = dynRhi->createUnorderedAccessView(
        cmdList,
        statsBuffer.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(gp::UInt32))
            .setNumElements(kStatsCount)
            .asViewDesc()
    );
    ASSERT_TRUE(statsUav.isValid());

    const auto dispatchClipmapUpdate =
        [&cmdList, &updatePso, &updateShader, &volume, &volumeUav, &statsBuffer, &statsUav](
            const Clipmap3D& clipmap
        ) -> void
    {
        const Clipmap3DLevelUpdate& levelUpdate = clipmap.getLevelUpdate(0u);
        const Clipmap3DLevelGpuData& gpuData = clipmap.getLevelGpuData(0u);

        cmdList.clearUAVUint(statsUav.get(), rhi::resource::UIntVector4{ 0u, 0u, 0u, 0u });
        const rhi::sync::TransitionInfo clearBarrier(
            statsBuffer.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&clearBarrier, 1u));

        cmdList.setComputePipelineState(updatePso.get());
        for (gp::UInt32 s = 0u; s < levelUpdate.slabCount; ++s)
        {
            const Clipmap3DUpdateSlab& slab = levelUpdate.slabs[s];
            ClipmapProbeGlobals globals{};
            globals.level = gpuData;
            globals.slabMin[0] = slab.minVoxel[0];
            globals.slabMin[1] = slab.minVoxel[1];
            globals.slabMin[2] = slab.minVoxel[2];
            globals.slabMax[0] = slab.maxVoxel[0];
            globals.slabMax[1] = slab.maxVoxel[1];
            globals.slabMax[2] = slab.maxVoxel[2];

            rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
            sp.setUAVParameter(1u, volumeUav.get());
            sp.setUAVParameter(2u, statsUav.get());
            cmdList.setBatchedShaderParameters(updateShader.get(), sp);

            const gp::UInt32 gx = (slab.maxVoxel[0] - slab.minVoxel[0] + 3u) / 4u;
            const gp::UInt32 gy = (slab.maxVoxel[1] - slab.minVoxel[1] + 3u) / 4u;
            const gp::UInt32 gz = (slab.maxVoxel[2] - slab.minVoxel[2] + 3u) / 4u;
            cmdList.dispatchComputeShader(gx, gy, gz);
        }

        const rhi::sync::TransitionInfo writeBarriers[2] = {
            rhi::sync::TransitionInfo(
                volume.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                statsBuffer.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(writeBarriers, 2u));
    };

    const auto dispatchVerifyAndReadStats = [&cmdList, &verifyPso, &verifyShader, &volumeUav, &statsBuffer, &statsUav](
                                                const Clipmap3D& clipmap, gp::UInt32 outStats[kStatsCount]
                                            ) -> void
    {
        ClipmapProbeGlobals globals{};
        globals.level = clipmap.getLevelGpuData(0u);

        cmdList.setComputePipelineState(verifyPso.get());
        {
            rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
            sp.setUAVParameter(1u, volumeUav.get());
            sp.setUAVParameter(2u, statsUav.get());
            cmdList.setBatchedShaderParameters(verifyShader.get(), sp);
        }
        cmdList.dispatchComputeShader(kRes / 4u, kRes / 4u, kRes / 4u);

        const rhi::sync::TransitionInfo readbackBarrier(
            statsBuffer.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&readbackBarrier, 1u));
        cmdList.blockUntilGPUIdle(true);

        const void* const mapped = cmdList.lockBuffer(
            statsBuffer.get(), 0u, kStatsCount * sizeof(gp::UInt32), rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(outStats, mapped, kStatsCount * sizeof(gp::UInt32));
        cmdList.unlockBuffer(statsBuffer.get());

        const rhi::sync::TransitionInfo restoreBarrier(
            statsBuffer.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&restoreBarrier, 1u));
    };

    Clipmap3DDesc desc{};
    desc.resolution = kRes;
    desc.snapGranularity = 1u;
    desc.levelCount = 1u;
    desc.level0HalfExtent = 8.0f;   // voxelSize = 1.0

    Clipmap3D clipmap(desc);

    // Frame 0: full volume initialization writes all 4096 voxels.
    clipmap.update(math::Vector3F{ 0.0f, 0.0f, 0.0f });
    dispatchClipmapUpdate(clipmap);

    gp::UInt32 frame0Stats[kStatsCount]{};
    dispatchVerifyAndReadStats(clipmap, frame0Stats);
    EXPECT_EQ(frame0Stats[0], kTotalVoxels);
    EXPECT_EQ(frame0Stats[1], kTotalVoxels);
    EXPECT_EQ(frame0Stats[2], 0u);

    // Frame 1: diagonal scroll (+2, -1, +1) writes ONLY the 3 new slabs (4096 - 14*15*15 = 946 voxels),
    // while every retained interior voxel from Frame 0 remains intact in the 3D texture.
    clipmap.update(math::Vector3F{ 2.0f, -1.0f, 1.0f });
    constexpr gp::UInt32 kExpectedSlabWrites = kTotalVoxels - (14u * 15u * 15u);
    ASSERT_EQ(clipmap.getLevelUpdate(0u).slabCount, 3u);
    ASSERT_EQ(clipmap.getLevelUpdate(0u).updatedVoxelCount, static_cast<gp::UInt64>(kExpectedSlabWrites));

    dispatchClipmapUpdate(clipmap);

    gp::UInt32 frame1Stats[kStatsCount]{};
    dispatchVerifyAndReadStats(clipmap, frame1Stats);
    EXPECT_EQ(frame1Stats[0], kExpectedSlabWrites);
    EXPECT_EQ(frame1Stats[1], kTotalVoxels);
    EXPECT_EQ(frame1Stats[2], 0u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
