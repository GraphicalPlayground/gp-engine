// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "device/DynamicRHI.hpp"
#include "geometry/MeshSdfLayout.hpp"
#include "gi/sdf/GlobalSdfClipmap.hpp"
#include "gi/sdf/MeshSdfAtlas.hpp"
#include "gi/sdf/MeshSdfTypes.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"               // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/PackedTransform.hpp"
#include "shaders/ComputeShader.hpp"   // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "sync/TransitionDesc.hpp"
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include <cmath>                           // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief `$Globals` matching `GlobalSdfCompose.hlsl`.
struct GlobalSdfComposeGlobals
{
    Clipmap3DLevelGpuData level{};
    gp::UInt32 slabMin[4]{};
    gp::UInt32 slabMax[4]{};
    gp::UInt32 atlasParams[4]{};
};

static_assert(sizeof(GlobalSdfComposeGlobals) == 112u, "Must match GlobalSdfCompose.hlsl $Globals.");

/// @brief `$Globals` matching `GlobalSdfDebug.hlsl`.
struct GlobalSdfDebugGlobals
{
    gp::Float32 invViewProjection[16]{};
    gp::Float32 cameraPositionAndMaxDist[4]{};
    gp::UInt32 targetSizeAndLevels[4]{};
    Clipmap3DLevelGpuData levels[kClipmap3DMaxLevels]{};
};

static_assert(sizeof(GlobalSdfDebugGlobals) == 608u, "Must match GlobalSdfDebug.hlsl $Globals.");

/// @brief Builds a valid cooked `ChunkType::DistanceField` byte payload from a local-space SDF callback.
template <typename InSdfFn>
[[nodiscard]] gp::Vector<gp::UInt8> buildCookedSdfChunk(
    const gp::UInt32 brickEdge,
    const gp::Float32 halfExtent,
    const gp::Float32 narrowBandVoxels,
    const InSdfFn& evalLocalSdf
) noexcept
{
    using rendercore::kMeshSdfBrickDim;
    using rendercore::kMeshSdfBrickVoxelCount;
    using rendercore::kMeshSdfInvalidBrick;
    using rendercore::kMeshSdfSolidInsideBrick;

    const gp::UInt32 dim = brickEdge * kMeshSdfBrickDim;
    const gp::Float32 voxelSize = (2.0f * halfExtent) / static_cast<gp::Float32>(dim);
    const gp::Float32 band = narrowBandVoxels * voxelSize;

    gp::Vector<gp::UInt32> indirection{};
    gp::Vector<gp::UInt8> bricks{};
    gp::UInt8 tempBrick[kMeshSdfBrickVoxelCount]{};
    gp::UInt32 residentCount = 0u;

    for (gp::UInt32 bz = 0u; bz < brickEdge; ++bz)
    {
        for (gp::UInt32 by = 0u; by < brickEdge; ++by)
        {
            for (gp::UInt32 bx = 0u; bx < brickEdge; ++bx)
            {
                bool allOutside = true;
                bool allInside = true;

                for (gp::UInt32 lz = 0u; lz < kMeshSdfBrickDim; ++lz)
                {
                    const gp::Float32 wz =
                        -halfExtent + (static_cast<gp::Float32>(bz * kMeshSdfBrickDim + lz) + 0.5f) * voxelSize;
                    for (gp::UInt32 ly = 0u; ly < kMeshSdfBrickDim; ++ly)
                    {
                        const gp::Float32 wy =
                            -halfExtent + (static_cast<gp::Float32>(by * kMeshSdfBrickDim + ly) + 0.5f) * voxelSize;
                        for (gp::UInt32 lx = 0u; lx < kMeshSdfBrickDim; ++lx)
                        {
                            const gp::Float32 wx =
                                -halfExtent + (static_cast<gp::Float32>(bx * kMeshSdfBrickDim + lx) + 0.5f) * voxelSize;
                            const gp::Float32 d = evalLocalSdf(math::Vector3F{ wx, wy, wz });
                            const gp::UInt8 q = rendercore::encodeMeshSdfDistance(d, band);
                            tempBrick[(lz * kMeshSdfBrickDim + ly) * kMeshSdfBrickDim + lx] = q;
                            if (q < 255u)
                            {
                                allOutside = false;
                            }
                            if (q > 0u)
                            {
                                allInside = false;
                            }
                        }
                    }
                }

                if (allOutside)
                {
                    indirection.pushBack(kMeshSdfInvalidBrick);
                }
                else if (allInside)
                {
                    indirection.pushBack(kMeshSdfSolidInsideBrick);
                }
                else
                {
                    indirection.pushBack(residentCount);
                    bricks.append(tempBrick, kMeshSdfBrickVoxelCount);
                    ++residentCount;
                }
            }
        }
    }

    rendercore::MeshSdfHeader header{};
    header.localBoundsMin[0] = -halfExtent;
    header.localBoundsMin[1] = -halfExtent;
    header.localBoundsMin[2] = -halfExtent;
    header.narrowBandHalfWidth = band;
    header.localBoundsMax[0] = halfExtent;
    header.localBoundsMax[1] = halfExtent;
    header.localBoundsMax[2] = halfExtent;
    header.mipCount = 1u;
    header.totalIndirectionCount = static_cast<gp::UInt32>(indirection.size());
    header.totalBrickCount = residentCount;

    rendercore::MeshSdfMipHeader mip0{};
    mip0.brickCount[0] = brickEdge;
    mip0.brickCount[1] = brickEdge;
    mip0.brickCount[2] = brickEdge;
    mip0.firstIndirectionOffset = 0u;
    mip0.firstBrickIndex = 0u;
    mip0.residentBrickCount = residentCount;
    mip0.voxelSize = voxelSize;

    gp::Vector<gp::UInt8> outBytes{};
    const gp::USize totalBytes =
        sizeof(header) + sizeof(mip0) + indirection.size() * sizeof(gp::UInt32) + bricks.size();
    outBytes.resize(totalBytes, 0u);

    gp::UInt8* dst = outBytes.data();
    gp::memory::copyMemory(dst, &header, sizeof(header));
    dst += sizeof(header);
    gp::memory::copyMemory(dst, &mip0, sizeof(mip0));
    dst += sizeof(mip0);
    gp::memory::copyMemory(dst, indirection.data(), indirection.size() * sizeof(gp::UInt32));
    dst += indirection.size() * sizeof(gp::UInt32);
    if (!bricks.isEmpty())
    {
        gp::memory::copyMemory(dst, bricks.data(), bricks.size());
    }
    return outBytes;
}

/// @brief Ray-sphere intersection returning nearest positive `t` (`< 0` on miss).
[[nodiscard]] gp::Float32 intersectSphere(
    const math::Vector3F& ro, const math::Vector3F& rd, const math::Vector3F& center, const gp::Float32 radius
) noexcept
{
    const math::Vector3F oc = ro - center;
    const gp::Float32 b = oc.dot(rd);
    const gp::Float32 c = oc.dot(oc) - radius * radius;
    const gp::Float32 disc = b * b - c;
    if (disc < 0.0f)
    {
        return -1.0f;
    }
    const gp::Float32 t = -b - gp::math::sqrt(disc);
    return (t > 0.0f) ? t : -1.0f;
}

}   // namespace

TEST(MeshSdfAtlasTest, RegisterUnregisterRecyclesBrickSlots)
{
    ValidationRHIScope rhi{};
    ASSERT_TRUE(rhi.initialize(rhi::kNullRHIModuleName));

    MeshSdfAtlas atlas(4u);
    EXPECT_EQ(atlas.getAtlasEdgeBricks(), 4u);
    EXPECT_EQ(atlas.getStats().maxBrickCount, 64u);
    EXPECT_EQ(atlas.getStats().allocatedBrickCount, 0u);

    const gp::Vector<gp::UInt8> sphereChunk = buildCookedSdfChunk(
        2u,
        1.5f,
        4.0f,
        [](const math::Vector3F& p) noexcept -> gp::Float32
    {
        return p.length() - 1.0f;
    }
    );
    ASSERT_TRUE(
        rendercore::isValidMeshSdfChunk(gp::ConstVectorView<gp::UInt8>(sphereChunk.data(), sphereChunk.size()))
    );

    gp::UInt32 sdfIndex = kInvalidMeshSdfIndex;
    ASSERT_TRUE(
        atlas.registerMeshSdf(42u, gp::ConstVectorView<gp::UInt8>(sphereChunk.data(), sphereChunk.size()), sdfIndex)
    );
    EXPECT_EQ(sdfIndex, 0u);
    EXPECT_EQ(atlas.findMeshSdfIndex(42u), 0u);
    EXPECT_GT(atlas.getStats().allocatedBrickCount, 0u);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    EXPECT_TRUE(atlas.syncToGpu(cmdList));
    EXPECT_NE(atlas.getBrickAtlasTexture(), nullptr);
    EXPECT_NE(atlas.getMeshHeadersBuffer(), nullptr);
    EXPECT_NE(atlas.getIndirectionBuffer(), nullptr);

    atlas.unregisterMeshSdf(42u);
    EXPECT_EQ(atlas.findMeshSdfIndex(42u), kInvalidMeshSdfIndex);
    EXPECT_EQ(atlas.getStats().allocatedBrickCount, 0u);
    EXPECT_EQ(atlas.getStats().registeredMeshCount, 0u);

    // Reject empty/corrupt chunks.
    gp::UInt32 badIndex = 0u;
    EXPECT_FALSE(atlas.registerMeshSdf(99u, gp::ConstVectorView<gp::UInt8>{}, badIndex));

    atlas.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(GlobalSdfGpuTest, SphereTracedNormalsMatchRasterNormalsOnVulkan)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    const gp::Vector<gp::UInt8> composeSpv =
        compileTestShader("gi/sdf/GlobalSdfCompose.hlsl", "composeSlabCS", rhi::shader::ShaderFrequency::Compute);
    const gp::Vector<gp::UInt8> debugSpv =
        compileTestShader("gi/sdf/GlobalSdfDebug.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute);
    ASSERT_FALSE(composeSpv.isEmpty());
    ASSERT_FALSE(debugSpv.isEmpty());

    rhi::DynamicRHI* const dynRhi = rhi::getDynamicRHI();
    ASSERT_NE(dynRhi, nullptr);

    rhi::shader::ComputeShaderRef composeShader = dynRhi->createComputeShader(composeSpv, {});
    rhi::shader::ComputeShaderRef debugShader = dynRhi->createComputeShader(debugSpv, {});
    ASSERT_TRUE(composeShader.isValid());
    ASSERT_TRUE(debugShader.isValid());

    rhi::pipeline::ComputePipelineStateRef composePso = dynRhi->createComputePipelineState(composeShader.get());
    rhi::pipeline::ComputePipelineStateRef debugPso = dynRhi->createComputePipelineState(debugShader.get());
    ASSERT_TRUE(composePso.isValid());
    ASSERT_TRUE(debugPso.isValid());

    rhi::pipeline::SamplerStateRef linearClampSampler = dynRhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    rhi::pipeline::SamplerStateRef linearWrapSampler = dynRhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Wrap,
            rhi::pipeline::SamplerAddressMode::Wrap,
            rhi::pipeline::SamplerAddressMode::Wrap
        )
    );
    ASSERT_TRUE(linearClampSampler.isValid());
    ASSERT_TRUE(linearWrapSampler.isValid());

    // 1. Cook a unit sphere (radius 1.0) into sparse 8^3 SDF bricks and upload to MeshSdfAtlas.
    constexpr gp::Float32 kSphereRadius = 1.0f;
    const math::Vector3F kSphereCenter{ 0.0f, 0.0f, 0.0f };
    const gp::Vector<gp::UInt8> sphereChunk = buildCookedSdfChunk(
        2u,
        1.5f,
        4.0f,
        [](const math::Vector3F& p) noexcept -> gp::Float32
    {
        return p.length() - kSphereRadius;
    }
    );

    MeshSdfAtlas atlas(4u);
    gp::UInt32 sphereSdfIndex = kInvalidMeshSdfIndex;
    ASSERT_TRUE(atlas.registerMeshSdf(
        1u, gp::ConstVectorView<gp::UInt8>(sphereChunk.data(), sphereChunk.size()), sphereSdfIndex
    ));

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    ASSERT_TRUE(atlas.syncToGpu(cmdList));

    // 2. Build one instance at the origin.
    GlobalSdfInstanceGpu instance{};
    instance.localFromWorld = rendercore::toPackedTransform(math::Matrix3x4F::identity());
    instance.worldBoundsMin[0] = -1.5f;
    instance.worldBoundsMin[1] = -1.5f;
    instance.worldBoundsMin[2] = -1.5f;
    instance.localToWorldScale = 1.0f;
    instance.worldBoundsMax[0] = 1.5f;
    instance.worldBoundsMax[1] = 1.5f;
    instance.worldBoundsMax[2] = 1.5f;
    instance.meshSdfIndex = sphereSdfIndex;

    rhi::resource::BufferRef instancesBuf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "GlobalSdfTestInstances",
            sizeof(GlobalSdfInstanceGpu),
            sizeof(GlobalSdfInstanceGpu),
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
                rhi::resource::BufferUsageFlags::ShaderResource
        )
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    ASSERT_TRUE(instancesBuf.isValid());
    {
        void* const mapped = cmdList.lockBuffer(
            instancesBuf.get(), 0u, sizeof(GlobalSdfInstanceGpu), rhi::resource::ResourceLockMode::WriteOnly
        );
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(mapped, &instance, sizeof(instance));
        cmdList.unlockBuffer(instancesBuf.get());
    }

    // 3. Create GlobalSdfClipmap (32^3, 2 levels: halfExtent 4.0 and 8.0, voxelSize 0.25 at level 0).
    GlobalSdfClipmapDesc clipDesc{};
    clipDesc.resolution = 32u;
    clipDesc.snapGranularity = 8u;
    clipDesc.levelCount = 2u;
    clipDesc.level0HalfExtent = 4.0f;

    GlobalSdfClipmap globalSdf(clipDesc);
    ASSERT_TRUE(globalSdf.initialize());

    // Views for compose and debug passes.
    rhi::view::ShaderResourceViewRef instancesSrv = dynRhi->createShaderResourceView(
        cmdList,
        instancesBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GlobalSdfInstanceGpu))
            .setNumElements(1u)
            .asViewDesc()
    );
    rhi::view::ShaderResourceViewRef headersSrv = dynRhi->createShaderResourceView(
        cmdList,
        atlas.getMeshHeadersBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(MeshSdfGpuHeader))
            .setNumElements(atlas.getMeshHeaderCount())
            .asViewDesc()
    );
    rhi::view::ShaderResourceViewRef indirectionSrv = dynRhi->createShaderResourceView(
        cmdList,
        atlas.getIndirectionBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(gp::UInt32))
            .setNumElements(atlas.getIndirectionCount())
            .asViewDesc()
    );
    rhi::view::UnorderedAccessViewRef globalSdfUav = dynRhi->createUnorderedAccessView(
        cmdList,
        globalSdf.getVolumeTexture(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture3D)
            .setMipLevel(0u)
            .asViewDesc()
    );

    constexpr gp::UInt32 kWidth = 64u;
    constexpr gp::UInt32 kHeight = 64u;
    rhi::resource::TextureRef debugOutTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "GlobalSdfDebugOut",
            static_cast<gp::Int32>(kWidth),
            static_cast<gp::Int32>(kHeight),
            rhi::PixelFormat::R32G32B32A32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::UAV | rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    ASSERT_TRUE(debugOutTex.isValid());

    rhi::view::UnorderedAccessViewRef debugOutUav = dynRhi->createUnorderedAccessView(
        cmdList,
        debugOutTex.get(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );

    const auto composeGlobalSdf = [&cmdList,
                                   &composePso,
                                   &composeShader,
                                   &globalSdf,
                                   &atlas,
                                   &instancesSrv,
                                   &headersSrv,
                                   &indirectionSrv,
                                   &linearClampSampler,
                                   &globalSdfUav]() -> void
    {
        const rhi::sync::TransitionInfo toUav(
            globalSdf.getVolumeTexture(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toUav, 1u));

        cmdList.setComputePipelineState(composePso.get());
        const Clipmap3D& clipmap = globalSdf.getClipmap();
        for (gp::UInt32 level = 0u; level < clipmap.getLevelCount(); ++level)
        {
            const Clipmap3DLevelUpdate& levelUpdate = clipmap.getLevelUpdate(level);
            const Clipmap3DLevelGpuData& levelGpu = clipmap.getLevelGpuData(level);
            for (gp::UInt32 s = 0u; s < levelUpdate.slabCount; ++s)
            {
                const Clipmap3DUpdateSlab& slab = levelUpdate.slabs[s];
                GlobalSdfComposeGlobals globals{};
                globals.level = levelGpu;
                globals.slabMin[0] = slab.minVoxel[0];
                globals.slabMin[1] = slab.minVoxel[1];
                globals.slabMin[2] = slab.minVoxel[2];
                globals.slabMin[3] = level;
                globals.slabMax[0] = slab.maxVoxel[0];
                globals.slabMax[1] = slab.maxVoxel[1];
                globals.slabMax[2] = slab.maxVoxel[2];
                globals.slabMax[3] = 1u;
                globals.atlasParams[0] = atlas.getAtlasEdgeBricks();

                rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
                sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
                sp.setShaderResourceViewParameter(1u, instancesSrv.get());
                sp.setShaderResourceViewParameter(2u, headersSrv.get());
                sp.setShaderResourceViewParameter(3u, indirectionSrv.get());
                sp.setShaderTexture(4u, atlas.getBrickAtlasTexture());
                sp.setShaderSampler(5u, linearClampSampler.get());
                sp.setUAVParameter(6u, globalSdfUav.get());
                cmdList.setBatchedShaderParameters(composeShader.get(), sp);

                const gp::UInt32 gx = (slab.maxVoxel[0] - slab.minVoxel[0] + 3u) / 4u;
                const gp::UInt32 gy = (slab.maxVoxel[1] - slab.minVoxel[1] + 3u) / 4u;
                const gp::UInt32 gz = (slab.maxVoxel[2] - slab.minVoxel[2] + 3u) / 4u;
                cmdList.dispatchComputeShader(gx, gy, gz);
            }
        }

        const rhi::sync::TransitionInfo toSrv(
            globalSdf.getVolumeTexture(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toSrv, 1u));
    };

    const math::Vector3F cameraPos{ 0.0f, 0.0f, -3.5f };
    const math::Matrix4x4F view =
        math::Matrix4x4F::lookAtLH(cameraPos, kSphereCenter, math::Vector3F{ 0.0f, 1.0f, 0.0f });
    const math::Matrix4x4F proj = math::Matrix4x4F::perspectiveInfiniteReverseZLH(1.04719755f, 1.0f, 0.1f);
    const math::Matrix4x4F viewProj = proj * view;
    const math::Matrix4x4F invViewProj = viewProj.inversed();

    const auto renderAndVerifyNormals = [&]() -> void
    {
        GlobalSdfDebugGlobals debugGlobals{};
        rendercore::toGpuColumnMajor(invViewProj, debugGlobals.invViewProjection);
        debugGlobals.cameraPositionAndMaxDist[0] = cameraPos.x;
        debugGlobals.cameraPositionAndMaxDist[1] = cameraPos.y;
        debugGlobals.cameraPositionAndMaxDist[2] = cameraPos.z;
        debugGlobals.cameraPositionAndMaxDist[3] = 10.0f;
        debugGlobals.targetSizeAndLevels[0] = kWidth;
        debugGlobals.targetSizeAndLevels[1] = kHeight;
        debugGlobals.targetSizeAndLevels[2] = globalSdf.getClipmap().getLevelCount();
        debugGlobals.targetSizeAndLevels[3] = 64u;
        for (gp::UInt32 l = 0u; l < globalSdf.getClipmap().getLevelCount(); ++l)
        {
            debugGlobals.levels[l] = globalSdf.getClipmap().getLevelGpuData(l);
        }

        cmdList.setComputePipelineState(debugPso.get());
        {
            rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(debugGlobals)), &debugGlobals);
            sp.setShaderTexture(1u, globalSdf.getVolumeTexture());
            sp.setShaderSampler(2u, linearWrapSampler.get());
            sp.setUAVParameter(3u, debugOutUav.get());
            cmdList.setBatchedShaderParameters(debugShader.get(), sp);
        }
        cmdList.dispatchComputeShader(kWidth / 8u, kHeight / 8u, 1u);

        const rhi::sync::TransitionInfo toCopySrc(
            debugOutTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopySrc, 1u));
        cmdList.blockUntilGPUIdle(true);

        rhi::resource::TextureLockArgs lockArgs{};
        lockArgs.texture = debugOutTex.get();
        lockArgs.mipIndex = 0u;
        lockArgs.arrayIndex = 0u;
        lockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lockResult = cmdList.lockTexture(lockArgs);
        const void* const mapped = lockResult.data;
        const gp::UInt32 rowStride = lockResult.stride;
        ASSERT_NE(mapped, nullptr);

        gp::UInt32 interiorHits = 0u;
        gp::Float32 dotSum = 0.0f;
        gp::Float32 minDot = 1.0f;

        for (gp::UInt32 py = 0u; py < kHeight; ++py)
        {
            const gp::Float32* const row = reinterpret_cast<const gp::Float32*>(
                static_cast<const gp::UInt8*>(mapped) + static_cast<gp::USize>(py) * rowStride
            );
            for (gp::UInt32 px = 0u; px < kWidth; ++px)
            {
                const gp::Float32 uvx = (static_cast<gp::Float32>(px) + 0.5f) / static_cast<gp::Float32>(kWidth);
                const gp::Float32 uvy = (static_cast<gp::Float32>(py) + 0.5f) / static_cast<gp::Float32>(kHeight);
                const gp::Float32 ndcX = uvx * 2.0f - 1.0f;
                const gp::Float32 ndcY = 1.0f - uvy * 2.0f;

                const math::Vector4<gp::Float32> midClip =
                    invViewProj * math::Vector4<gp::Float32>{ ndcX, ndcY, 0.5f, 1.0f };
                const math::Vector3F midWorld{ midClip.x / midClip.w, midClip.y / midClip.w, midClip.z / midClip.w };
                const math::Vector3F rayDir = (midWorld - cameraPos).getSafeNormal();

                const gp::Float32 hitT = intersectSphere(cameraPos, rayDir, kSphereCenter, kSphereRadius);
                if (hitT > 0.0f)
                {
                    const math::Vector3F rasterHitPos = cameraPos + rayDir * hitT;
                    const math::Vector3F rasterNormal = (rasterHitPos - kSphereCenter).getSafeNormal();
                    // Check interior of the sphere silhouette (avoid grazing silhouette aliasing).
                    if (-rayDir.dot(rasterNormal) > 0.4f)
                    {
                        const gp::Float32* const rgba = row + px * 4u;
                        EXPECT_GT(rgba[3], 0.5f)
                            << "SDF trace missed interior sphere pixel (" << px << "," << py << ").";
                        const math::Vector3F sdfNormal =
                            math::Vector3F{ rgba[0] * 2.0f - 1.0f, rgba[1] * 2.0f - 1.0f, rgba[2] * 2.0f - 1.0f }
                                .getSafeNormal();
                        const gp::Float32 alignment = sdfNormal.dot(rasterNormal);
                        dotSum += alignment;
                        minDot = gp::math::min(minDot, alignment);
                        ++interiorHits;
                    }
                }
            }
        }

        cmdList.unlockTexture(lockArgs);
        const rhi::sync::TransitionInfo restoreUav(
            debugOutTex.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&restoreUav, 1u));

        ASSERT_GT(interiorHits, 250u);
        const gp::Float32 meanDot = dotSum / static_cast<gp::Float32>(interiorHits);
        EXPECT_GT(meanDot, 0.985f);
        EXPECT_GT(minDot, 0.90f);
    };

    // Frame 0: full compose + sphere-traced normal parity check.
    globalSdf.update(math::Vector3F{ 0.0f, 0.0f, 0.0f });
    composeGlobalSdf();
    renderAndVerifyNormals();

    // Frame 1: scroll by 8 voxels (+2.0 m on level 0) -> partial slab compose only, normals must still match!
    globalSdf.update(math::Vector3F{ 2.0f, 0.0f, 0.0f });
    EXPECT_FALSE(globalSdf.getClipmap().getLevelUpdate(0u).isFullUpdate);
    EXPECT_EQ(globalSdf.getClipmap().getLevelUpdate(0u).slabCount, 1u);
    composeGlobalSdf();
    renderAndVerifyNormals();

    globalSdf.release();
    atlas.release();
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
