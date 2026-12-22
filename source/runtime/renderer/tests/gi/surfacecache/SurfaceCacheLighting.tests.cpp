// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/EnergyLutTestBuilder.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"
#include "CoreMinimal.hpp"
#include "device/DynamicRHI.hpp"
#include "geometry/MeshCardsLayout.hpp"
#include "geometry/MeshSdfLayout.hpp"
#include "gi/sdf/GlobalSdfClipmap.hpp"
#include "gi/sdf/MeshSdfAtlas.hpp"
#include "gi/sdf/MeshSdfTypes.hpp"
#include "gi/surfacecache/SurfaceCacheAtlas.hpp"
#include "gi/surfacecache/SurfaceCacheTypes.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/PackedTransform.hpp"
#include "shaders/ComputeShader.hpp"   // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "sync/TransitionDesc.hpp"
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include <cmath>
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

/// @brief `$Globals` matching `SurfaceCacheCapture.hlsl`.
struct SurfaceCacheCaptureGlobals
{
    gp::UInt32 tileRect[4]{};
    gp::Float32 surfaceAlbedo[4]{};
    gp::Float32 surfaceNormalAndDepth[4]{};
    gp::Float32 surfaceEmissive[4]{};
};

static_assert(sizeof(SurfaceCacheCaptureGlobals) == 64u, "Must match SurfaceCacheCapture.hlsl $Globals.");

/// @brief `$Globals` matching `SurfaceCacheDirectLighting.hlsl`.
struct SurfaceCacheDirectLightingGlobals
{
    gp::UInt32 atlasAndCardParams[4]{};
    gp::UInt32 sdfParams[4]{};
    SurfaceCacheDirectionalLightGpu light{};
    Clipmap3DLevelGpuData levels[kClipmap3DMaxLevels]{};
};

static_assert(
    sizeof(SurfaceCacheDirectLightingGlobals) == 592u, "Must match SurfaceCacheDirectLighting.hlsl $Globals."
);

/// @brief `$Globals` matching `SurfaceCacheRadiosity.hlsl`.
struct SurfaceCacheRadiosityGlobals
{
    SurfaceCacheRadiosityParamsGpu params{};
    Clipmap3DLevelGpuData levels[kClipmap3DMaxLevels]{};
};

static_assert(sizeof(SurfaceCacheRadiosityGlobals) == 576u, "Must match SurfaceCacheRadiosity.hlsl $Globals.");

/// @brief `$Globals` matching `SurfaceCacheCombine.hlsl`.
struct SurfaceCacheCombineGlobals
{
    gp::UInt32 atlasAndCardParams[4]{};
};

static_assert(sizeof(SurfaceCacheCombineGlobals) == 16u, "Must match SurfaceCacheCombine.hlsl $Globals.");

/// @brief `$Globals` matching `SurfaceCacheLightingDebug.hlsl`.
struct SurfaceCacheLightingDebugGlobals
{
    gp::UInt32 debugParams[4]{};
};

static_assert(sizeof(SurfaceCacheLightingDebugGlobals) == 16u, "Must match SurfaceCacheLightingDebug.hlsl $Globals.");

/// @brief Exact Euclidean signed distance to an axis-aligned box centered at origin with half-extents `(hx, hy, hz)`.
[[nodiscard]] gp::Float32
    evalBoxSdf(const math::Vector3F& p, const gp::Float32 hx, const gp::Float32 hy, const gp::Float32 hz) noexcept
{
    const gp::Float32 qx = std::fabs(p.x) - hx;
    const gp::Float32 qy = std::fabs(p.y) - hy;
    const gp::Float32 qz = std::fabs(p.z) - hz;
    const gp::Float32 ox = gp::math::max(qx, 0.0f);
    const gp::Float32 oy = gp::math::max(qy, 0.0f);
    const gp::Float32 oz = gp::math::max(qz, 0.0f);
    const gp::Float32 outside = std::sqrt(ox * ox + oy * oy + oz * oz);
    const gp::Float32 inside = gp::math::min(gp::math::max(qx, gp::math::max(qy, qz)), 0.0f);
    return outside + inside;
}

/// @brief Builds a valid cooked `ChunkType::DistanceField` byte payload for a local-space box `(hx, hy, hz)`.
[[nodiscard]] gp::Vector<gp::UInt8> buildBoxSdfChunk(
    const gp::UInt32 brickEdge,
    const gp::Float32 halfExtent,
    const gp::Float32 narrowBandVoxels,
    const gp::Float32 hx,
    const gp::Float32 hy,
    const gp::Float32 hz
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
                            const gp::Float32 d = evalBoxSdf(math::Vector3F{ wx, wy, wz }, hx, hy, hz);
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

/// @brief Builds a single-card `ChunkType::SurfaceCards` payload for one cardinal face of a box.
[[nodiscard]] gp::Vector<gp::UInt8> makeSingleAxisCardChunk(
    const rendercore::MeshCardAxis axis, const gp::Float32 halfW, const gp::Float32 halfH, const gp::Float32 halfD
) noexcept
{
    rendercore::MeshCardsHeader header{};
    header.localBoundsMin[0] = -halfW;
    header.localBoundsMin[1] = -halfH;
    header.localBoundsMin[2] = -halfD;
    header.localBoundsMax[0] = halfW;
    header.localBoundsMax[1] = halfH;
    header.localBoundsMax[2] = halfD;
    header.cardCount = 1u;
    header.cardAxisMask = 1u << static_cast<gp::UInt32>(axis);

    rendercore::MeshCardDesc card{};
    card.localCenter[0] = 0.0f;
    card.localCenter[1] = 0.0f;
    card.localCenter[2] = 0.0f;
    card.localExtent[0] = halfW;
    card.localExtent[1] = halfH;
    card.localExtent[2] = halfD;
    card.axisDirection = static_cast<gp::UInt32>(axis);
    card.surfaceAreaWeight = 4.0f * halfW * halfH;

    gp::Vector<gp::UInt8> bytes{};
    bytes.resize(sizeof(header) + sizeof(card), 0u);
    gp::memory::copyMemory(bytes.data(), &header, sizeof(header));
    gp::memory::copyMemory(bytes.data() + sizeof(header), &card, sizeof(card));
    return bytes;
}

/// @brief Converts an IEEE 754 binary16 half-float (`UInt16`) to `Float32` for `R16G16B16A16_Float` readback.
[[nodiscard]] gp::Float32 halfToFloat(const gp::UInt16 bits) noexcept
{
    const gp::UInt32 sign = (static_cast<gp::UInt32>(bits & 0x8000u)) << 16u;
    const gp::UInt32 exp = (bits >> 10u) & 0x1Fu;
    const gp::UInt32 mant = bits & 0x03FFu;

    gp::UInt32 outBits = 0u;
    if (exp == 0u)
    {
        if (mant == 0u)
        {
            outBits = sign;
        }
        else
        {
            gp::UInt32 m = mant;
            gp::Int32 e = -14;
            while ((m & 0x0400u) == 0u)
            {
                m <<= 1u;
                --e;
            }
            m &= 0x03FFu;
            outBits = sign | (static_cast<gp::UInt32>(e + 127) << 23u) | (m << 13u);
        }
    }
    else if (exp == 31u)
    {
        outBits = sign | 0x7F800000u | (mant << 13u);
    }
    else
    {
        outBits = sign | ((exp + 112u) << 23u) | (mant << 13u);
    }

    gp::Float32 result = 0.0f;
    gp::memory::copyMemory(&result, &outBits, sizeof(result));
    return result;
}

/// @brief Reads back a single RGBA `Float32` pixel from a locked `R16G16B16A16_Float` texture.
struct Float4Pixel
{
    gp::Float32 r{ 0.0f };
    gp::Float32 g{ 0.0f };
    gp::Float32 b{ 0.0f };
    gp::Float32 a{ 0.0f };
};

[[nodiscard]] Float4Pixel sampleLockedRgba16F(
    const gp::UInt8* const basePtr, const gp::UInt32 rowPitch, const gp::UInt32 x, const gp::UInt32 y
) noexcept
{
    const gp::UInt16* const px = reinterpret_cast<const gp::UInt16*>(basePtr + static_cast<gp::USize>(y) * rowPitch) +
                                 static_cast<gp::USize>(x) * 4u;
    return Float4Pixel{
        halfToFloat(px[0]),
        halfToFloat(px[1]),
        halfToFloat(px[2]),
        halfToFloat(px[3]),
    };
}

/// @brief Builds a `GlobalSdfInstanceGpu` for a translated (unit-scale) box SDF.
[[nodiscard]] GlobalSdfInstanceGpu makeTranslatedSdfInstance(
    const gp::UInt32 meshSdfIndex, const math::Vector3F& center, const gp::Float32 halfExtent
) noexcept
{
    GlobalSdfInstanceGpu inst{};
    inst.localFromWorld = rendercore::toPackedTransform(math::Matrix3x4F::translation(-center.x, -center.y, -center.z));
    inst.worldBoundsMin[0] = center.x - halfExtent;
    inst.worldBoundsMin[1] = center.y - halfExtent;
    inst.worldBoundsMin[2] = center.z - halfExtent;
    inst.localToWorldScale = 1.0f;
    inst.worldBoundsMax[0] = center.x + halfExtent;
    inst.worldBoundsMax[1] = center.y + halfExtent;
    inst.worldBoundsMax[2] = center.z + halfExtent;
    inst.meshSdfIndex = meshSdfIndex;
    return inst;
}

}   // namespace

TEST(SurfaceCacheLightingTest, ResidentCardDispatchGatheringTracksAllocationAndEviction)
{
    SurfaceCacheAtlasDesc desc{};
    desc.atlasWidth = 128u;
    desc.atlasHeight = 128u;
    desc.pageSize = 64u;   // 2x2 = 4 pages
    desc.maxCapturedTilesPerFrame = 4u;
    desc.maxCapturedTexelsPerFrame = 4u * 64u * 64u;

    SurfaceCacheAtlas atlas(desc);
    EXPECT_EQ(atlas.getDirectLightingAtlas(), nullptr);
    EXPECT_EQ(atlas.getIndirectLightingAtlas(), nullptr);
    EXPECT_EQ(atlas.getFinalLightingAtlas(), nullptr);

    const gp::Vector<gp::UInt8> wallCard = makeSingleAxisCardChunk(rendercore::MeshCardAxis::PosX, 2.0f, 2.0f, 0.25f);
    const gp::Vector<gp::UInt8> floorCard = makeSingleAxisCardChunk(rendercore::MeshCardAxis::PosY, 2.0f, 2.0f, 0.25f);
    ASSERT_EQ(
        atlas.addInstanceCards(
            1u, math::Matrix3x4F::identity(), gp::ConstVectorView<gp::UInt8>(wallCard.data(), wallCard.size())
        ),
        1u
    );
    ASSERT_EQ(
        atlas.addInstanceCards(
            2u, math::Matrix3x4F::identity(), gp::ConstVectorView<gp::UInt8>(floorCard.data(), floorCard.size())
        ),
        1u
    );

    gp::Vector<SurfaceCacheResidentCardDispatch> dispatches{};
    atlas.gatherResidentCardDispatches(dispatches);
    EXPECT_TRUE(dispatches.isEmpty());

    gp::Vector<SurfaceCacheCaptureJob> jobs{};
    atlas.selectCaptureJobs(math::Vector3F{ 0.0f, 0.0f, 0.0f }, 1ULL, jobs);
    ASSERT_EQ(jobs.size(), 2u);

    atlas.gatherResidentCardDispatches(dispatches);
    ASSERT_EQ(dispatches.size(), 2u);
    EXPECT_EQ(dispatches[0].resolution, 64u);
    EXPECT_EQ(dispatches[1].resolution, 64u);

    atlas.removeInstanceCards(1u);
    atlas.gatherResidentCardDispatches(dispatches);
    ASSERT_EQ(dispatches.size(), 1u);
    EXPECT_EQ(dispatches[0].cardId, 1u);
}

TEST(SurfaceCacheLightingGpuTest, RedWallBleedsOntoWhiteFloorInCardViewOnVulkan)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable in this environment.";
    }

    rhi::DynamicRHI* const dynRhi = rhi::getDynamicRHI();
    ASSERT_NE(dynRhi, nullptr);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    // Compile the P5.3 Global SDF compose shader and the P5.4/P5.5 surface cache shaders.
    const gp::Vector<gp::UInt8> composeSpv =
        compileTestShader("gi/sdf/GlobalSdfCompose.hlsl", "composeSlabCS", rhi::shader::ShaderFrequency::Compute);
    const gp::Vector<gp::UInt8> captureSpv = compileTestShader(
        "gi/surfacecache/SurfaceCacheCapture.hlsl", "captureCardCS", rhi::shader::ShaderFrequency::Compute
    );
    const gp::Vector<gp::UInt8> directSpv = compileTestShader(
        "gi/surfacecache/SurfaceCacheDirectLighting.hlsl", "directLightingCS", rhi::shader::ShaderFrequency::Compute
    );
    const gp::Vector<gp::UInt8> radiositySpv = compileTestShader(
        "gi/surfacecache/SurfaceCacheRadiosity.hlsl", "traceRadiosityCS", rhi::shader::ShaderFrequency::Compute
    );
    const gp::Vector<gp::UInt8> combineSpv = compileTestShader(
        "gi/surfacecache/SurfaceCacheCombine.hlsl", "combineLightingCS", rhi::shader::ShaderFrequency::Compute
    );
    const gp::Vector<gp::UInt8> debugSpv = compileTestShader(
        "gi/surfacecache/SurfaceCacheLightingDebug.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute
    );
    ASSERT_FALSE(composeSpv.isEmpty());
    ASSERT_FALSE(captureSpv.isEmpty());
    ASSERT_FALSE(directSpv.isEmpty());
    ASSERT_FALSE(radiositySpv.isEmpty());
    ASSERT_FALSE(combineSpv.isEmpty());
    ASSERT_FALSE(debugSpv.isEmpty());

    const rhi::shader::ComputeShaderRef composeShader = dynRhi->createComputeShader(composeSpv, {});
    const rhi::shader::ComputeShaderRef captureShader = dynRhi->createComputeShader(captureSpv, {});
    const rhi::shader::ComputeShaderRef directShader = dynRhi->createComputeShader(directSpv, {});
    const rhi::shader::ComputeShaderRef radiosityShader = dynRhi->createComputeShader(radiositySpv, {});
    const rhi::shader::ComputeShaderRef combineShader = dynRhi->createComputeShader(combineSpv, {});
    const rhi::shader::ComputeShaderRef debugShader = dynRhi->createComputeShader(debugSpv, {});
    ASSERT_TRUE(composeShader.isValid() && captureShader.isValid() && directShader.isValid());
    ASSERT_TRUE(radiosityShader.isValid() && combineShader.isValid() && debugShader.isValid());

    const rhi::pipeline::ComputePipelineStateRef composePso = dynRhi->createComputePipelineState(composeShader.get());
    const rhi::pipeline::ComputePipelineStateRef capturePso = dynRhi->createComputePipelineState(captureShader.get());
    const rhi::pipeline::ComputePipelineStateRef directPso = dynRhi->createComputePipelineState(directShader.get());
    const rhi::pipeline::ComputePipelineStateRef radiosityPso =
        dynRhi->createComputePipelineState(radiosityShader.get());
    const rhi::pipeline::ComputePipelineStateRef combinePso = dynRhi->createComputePipelineState(combineShader.get());
    const rhi::pipeline::ComputePipelineStateRef debugPso = dynRhi->createComputePipelineState(debugShader.get());
    ASSERT_TRUE(composePso.isValid() && capturePso.isValid() && directPso.isValid());
    ASSERT_TRUE(radiosityPso.isValid() && combinePso.isValid() && debugPso.isValid());

    // 1. Build Cornell-style 3-box scene in Global SDF:
    //    - Red Wall:      x in [-0.5, 0.0], y in [0.0, 4.0], z in [-2.0, 2.0] (center (-0.25, 2.0, 0.0))
    //    - White Floor:   x in [0.0, 4.0],  y in [-0.5, 0.0], z in [-2.0, 2.0] (center (2.0, -0.25, 0.0))
    //    - Shadow Roof:   x in [2.0, 3.0],  y in [1.8, 2.2], z in [-2.0, 2.0] (center (2.5, 2.0, 0.0))
    //      Casts an SDF shadow onto the white floor strip near x = 0.8 under lightDir = normalize(0.6, 0.8, 0.0),
    //      while leaving the red wall and far floor (x = 3.2) directly lit!
    MeshSdfAtlas sdfAtlas(16u);
    ASSERT_TRUE(sdfAtlas.initialize());

    const gp::Vector<gp::UInt8> wallSdfChunk = buildBoxSdfChunk(4u, 2.5f, 4.0f, 0.25f, 2.0f, 2.0f);
    const gp::Vector<gp::UInt8> floorSdfChunk = buildBoxSdfChunk(4u, 2.5f, 4.0f, 2.0f, 0.25f, 2.0f);
    const gp::Vector<gp::UInt8> roofSdfChunk = buildBoxSdfChunk(4u, 2.5f, 4.0f, 0.5f, 0.2f, 2.0f);

    gp::UInt32 wallSdfIndex = kInvalidMeshSdfIndex;
    gp::UInt32 floorSdfIndex = kInvalidMeshSdfIndex;
    gp::UInt32 roofSdfIndex = kInvalidMeshSdfIndex;
    ASSERT_TRUE(sdfAtlas.registerMeshSdf(
        1u, gp::ConstVectorView<gp::UInt8>(wallSdfChunk.data(), wallSdfChunk.size()), wallSdfIndex
    ));
    ASSERT_TRUE(sdfAtlas.registerMeshSdf(
        2u, gp::ConstVectorView<gp::UInt8>(floorSdfChunk.data(), floorSdfChunk.size()), floorSdfIndex
    ));
    ASSERT_TRUE(sdfAtlas.registerMeshSdf(
        3u, gp::ConstVectorView<gp::UInt8>(roofSdfChunk.data(), roofSdfChunk.size()), roofSdfIndex
    ));
    ASSERT_TRUE(sdfAtlas.syncToGpu(cmdList));

    GlobalSdfClipmapDesc clipDesc{};
    clipDesc.levelCount = 2u;
    clipDesc.resolution = 64u;
    clipDesc.snapGranularity = 8u;
    clipDesc.level0HalfExtent = 5.0f;
    GlobalSdfClipmap globalSdf(clipDesc);
    ASSERT_TRUE(globalSdf.initialize());

    globalSdf.update(math::Vector3F{ 1.5f, 1.5f, 0.0f });

    GlobalSdfInstanceGpu instances[3] = {
        makeTranslatedSdfInstance(wallSdfIndex, math::Vector3F{ -0.25f, 2.0f, 0.0f }, 2.5f),
        makeTranslatedSdfInstance(floorSdfIndex, math::Vector3F{ 2.0f, -0.25f, 0.0f }, 2.5f),
        makeTranslatedSdfInstance(roofSdfIndex, math::Vector3F{ 2.5f, 2.0f, 0.0f }, 2.5f),
    };

    const rhi::resource::BufferRef instanceBuf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "SurfaceCacheLighting.SdfInstances",
            sizeof(instances),
            sizeof(GlobalSdfInstanceGpu),
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
                rhi::resource::BufferUsageFlags::ShaderResource
        )
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    ASSERT_TRUE(instanceBuf.isValid());
    {
        void* const dst = cmdList.lockBuffer(
            instanceBuf.get(),
            0u,
            static_cast<gp::UInt32>(sizeof(instances)),
            rhi::resource::ResourceLockMode::WriteOnly
        );
        ASSERT_NE(dst, nullptr);
        gp::memory::copyMemory(dst, instances, sizeof(instances));
        cmdList.unlockBuffer(instanceBuf.get());
    }

    const rhi::view::ShaderResourceViewRef headersSrv = dynRhi->createShaderResourceView(
        cmdList,
        sdfAtlas.getMeshHeadersBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(MeshSdfGpuHeader))
            .setNumElements(sdfAtlas.getMeshHeaderCount())
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef indirectionSrv = dynRhi->createShaderResourceView(
        cmdList,
        sdfAtlas.getIndirectionBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(gp::UInt32))
            .setNumElements(sdfAtlas.getIndirectionCount())
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef instancesSrv = dynRhi->createShaderResourceView(
        cmdList,
        instanceBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GlobalSdfInstanceGpu))
            .setNumElements(3u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef globalSdfUav = dynRhi->createUnorderedAccessView(
        cmdList,
        globalSdf.getVolumeTexture(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture3D)
            .setMipLevel(0u)
            .asViewDesc()
    );

    const rhi::pipeline::SamplerStateRef linearClampSampler = dynRhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    const rhi::pipeline::SamplerStateRef linearWrapSampler = dynRhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Wrap,
            rhi::pipeline::SamplerAddressMode::Wrap,
            rhi::pipeline::SamplerAddressMode::Wrap
        )
    );
    ASSERT_TRUE(linearClampSampler.isValid() && linearWrapSampler.isValid());
    EnergyLutTestBuilder energyLut{};
    ASSERT_TRUE(energyLut.build());

    // Compose Global SDF clipmap.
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
                globals.slabMax[3] = 3u;
                globals.atlasParams[0] = sdfAtlas.getAtlasEdgeBricks();

                rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
                sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
                sp.setShaderResourceViewParameter(1u, instancesSrv.get());
                sp.setShaderResourceViewParameter(2u, headersSrv.get());
                sp.setShaderResourceViewParameter(3u, indirectionSrv.get());
                sp.setShaderTexture(4u, sdfAtlas.getBrickAtlasTexture());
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
    }

    // 2. Initialize SurfaceCacheAtlas (128x128 with 64x64 tiles -> 2x2 pages).
    SurfaceCacheAtlasDesc cacheDesc{};
    cacheDesc.atlasWidth = 128u;
    cacheDesc.atlasHeight = 128u;
    cacheDesc.pageSize = 64u;
    cacheDesc.maxCapturedTilesPerFrame = 4u;
    cacheDesc.maxCapturedTexelsPerFrame = 4u * 64u * 64u;

    SurfaceCacheAtlas cacheAtlas(cacheDesc);
    ASSERT_TRUE(cacheAtlas.initialize());
    ASSERT_NE(cacheAtlas.getDirectLightingAtlas(), nullptr);
    ASSERT_NE(cacheAtlas.getIndirectLightingAtlas(), nullptr);
    ASSERT_NE(cacheAtlas.getFinalLightingAtlas(), nullptr);

    const gp::Vector<gp::UInt8> wallCardChunk =
        makeSingleAxisCardChunk(rendercore::MeshCardAxis::PosX, 2.0f, 2.0f, 0.25f);
    const gp::Vector<gp::UInt8> floorCardChunk =
        makeSingleAxisCardChunk(rendercore::MeshCardAxis::PosY, 2.0f, 2.0f, 0.25f);
    ASSERT_EQ(
        cacheAtlas.addInstanceCards(
            1u,
            math::Matrix3x4F::translation(-0.25f, 2.0f, 0.0f),
            gp::ConstVectorView<gp::UInt8>(wallCardChunk.data(), wallCardChunk.size())
        ),
        1u
    );
    ASSERT_EQ(
        cacheAtlas.addInstanceCards(
            2u,
            math::Matrix3x4F::translation(2.0f, -0.25f, 0.0f),
            gp::ConstVectorView<gp::UInt8>(floorCardChunk.data(), floorCardChunk.size())
        ),
        1u
    );

    gp::Vector<SurfaceCacheCaptureJob> jobs{};
    cacheAtlas.selectCaptureJobs(math::Vector3F{ 0.0f, 1.0f, 0.0f }, 1ULL, jobs);
    ASSERT_EQ(jobs.size(), 2u);
    ASSERT_TRUE(cacheAtlas.syncCardsToGpu(cmdList));

    // Locate page origins for red wall (card 0) and white floor (card 1).
    gp::UInt32 wallOriginX = 0u;
    gp::UInt32 wallOriginY = 0u;
    gp::UInt32 floorOriginX = 0u;
    gp::UInt32 floorOriginY = 0u;
    for (const SurfaceCacheCaptureJob& job: jobs)
    {
        if (job.cardId == 0u)
        {
            wallOriginX = job.pageOriginX;
            wallOriginY = job.pageOriginY;
        }
        else if (job.cardId == 1u)
        {
            floorOriginX = job.pageOriginX;
            floorOriginY = job.pageOriginY;
        }
    }

    const rhi::view::ShaderResourceViewRef cardsSrv = dynRhi->createShaderResourceView(
        cmdList,
        cacheAtlas.getCardsGpuBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(SurfaceCacheCardGpu))
            .setNumElements(2u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef albedoUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getAlbedoAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef normalUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getNormalAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef emissiveUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getEmissiveAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef depthUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getDepthAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef directUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getDirectLightingAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef indirectUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getIndirectLightingAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef finalUav = dynRhi->createUnorderedAccessView(
        cmdList,
        cacheAtlas.getFinalLightingAtlas(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setMipLevel(0u)
            .asViewDesc()
    );

    // 3. Capture Red Wall (+X, linearDepth=0 -> x=0.0) and White Floor (+Y, linearDepth=0 -> y=0.0).
    {
        const rhi::sync::TransitionInfo toUav[4] = {
            rhi::sync::TransitionInfo(
                cacheAtlas.getAlbedoAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getNormalAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getEmissiveAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getDepthAtlas(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toUav, 4u));

        cmdList.setComputePipelineState(capturePso.get());
        for (const SurfaceCacheCaptureJob& job: jobs)
        {
            SurfaceCacheCaptureGlobals globals{};
            globals.tileRect[0] = job.pageOriginX;
            globals.tileRect[1] = job.pageOriginY;
            globals.tileRect[2] = job.resolution;
            globals.tileRect[3] = job.resolution;

            if (job.cardId == 0u)
            {
                // Red Wall: saturated red albedo, facing +X, front face depth = 0.0.
                globals.surfaceAlbedo[0] = 0.95f;
                globals.surfaceAlbedo[1] = 0.04f;
                globals.surfaceAlbedo[2] = 0.04f;
                globals.surfaceAlbedo[3] = 1.0f;
                globals.surfaceNormalAndDepth[0] = 1.0f;
                globals.surfaceNormalAndDepth[1] = 0.0f;
                globals.surfaceNormalAndDepth[2] = 0.0f;
                globals.surfaceNormalAndDepth[3] = 0.0f;
            }
            else
            {
                // White Floor: neutral white albedo, facing +Y, front face depth = 0.0.
                globals.surfaceAlbedo[0] = 0.90f;
                globals.surfaceAlbedo[1] = 0.90f;
                globals.surfaceAlbedo[2] = 0.90f;
                globals.surfaceAlbedo[3] = 1.0f;
                globals.surfaceNormalAndDepth[0] = 0.0f;
                globals.surfaceNormalAndDepth[1] = 1.0f;
                globals.surfaceNormalAndDepth[2] = 0.0f;
                globals.surfaceNormalAndDepth[3] = 0.0f;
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
                cacheAtlas.getAlbedoAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getNormalAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getEmissiveAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getDepthAtlas(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toSrv, 4u));
    }

    // 4. Direct Lighting pass (Global SDF shadowed directional sun along normalize(+0.6, +0.8, 0.0)).
    {
        const rhi::sync::TransitionInfo toUav[2] = {
            rhi::sync::TransitionInfo(
                cacheAtlas.getDirectLightingAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getFinalLightingAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toUav, 2u));

        SurfaceCacheDirectLightingGlobals globals{};
        globals.atlasAndCardParams[0] = cacheDesc.atlasWidth;
        globals.atlasAndCardParams[1] = cacheDesc.atlasHeight;
        globals.atlasAndCardParams[2] = cacheDesc.pageSize;
        globals.atlasAndCardParams[3] = 2u;
        globals.sdfParams[0] = clipDesc.levelCount;
        globals.sdfParams[1] = 64u;
        globals.light.directionAndShadowBias[0] = 0.6f;
        globals.light.directionAndShadowBias[1] = 0.8f;
        globals.light.directionAndShadowBias[2] = 0.0f;
        globals.light.directionAndShadowBias[3] = 0.12f;
        globals.light.radianceAndMaxShadowDist[0] = 12.0f;
        globals.light.radianceAndMaxShadowDist[1] = 12.0f;
        globals.light.radianceAndMaxShadowDist[2] = 12.0f;
        globals.light.radianceAndMaxShadowDist[3] = 12.0f;
        globals.light.skyRadianceAndShadowMode[3] = 0.0f;   // Global SDF shadowed
        for (gp::UInt32 lvl = 0u; lvl < clipDesc.levelCount; ++lvl)
        {
            globals.levels[lvl] = globalSdf.getClipmap().getLevelGpuData(lvl);
        }

        cmdList.setComputePipelineState(directPso.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        sp.setShaderResourceViewParameter(1u, cardsSrv.get());
        sp.setShaderTexture(2u, cacheAtlas.getAlbedoAtlas());
        sp.setShaderTexture(3u, cacheAtlas.getNormalAtlas());
        sp.setShaderTexture(4u, cacheAtlas.getEmissiveAtlas());
        sp.setShaderTexture(5u, cacheAtlas.getDepthAtlas());
        sp.setShaderTexture(6u, globalSdf.getVolumeTexture());
        sp.setShaderSampler(7u, linearWrapSampler.get());
        sp.setUAVParameter(8u, directUav.get());
        sp.setUAVParameter(9u, finalUav.get());
        sp.setShaderTexture(10u, energyLut.getLut().getTexture());
        sp.setShaderSampler(11u, linearClampSampler.get());
        cmdList.setBatchedShaderParameters(directShader.get(), sp);
        cmdList.dispatchComputeShader(cacheDesc.pageSize / 8u, cacheDesc.pageSize / 8u, 2u);

        const rhi::sync::TransitionInfo toSrv[2] = {
            rhi::sync::TransitionInfo(
                cacheAtlas.getDirectLightingAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getFinalLightingAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toSrv, 2u));
    }

    // Helper lambda to run one radiosity bounce + combine into FinalLighting.
    const auto runRadiosityBounce = [&cmdList,
                                     &cacheAtlas,
                                     &cacheDesc,
                                     &clipDesc,
                                     &globalSdf,
                                     &radiosityPso,
                                     &radiosityShader,
                                     &combinePso,
                                     &combineShader,
                                     &cardsSrv,
                                     &linearWrapSampler,
                                     &linearClampSampler,
                                     &indirectUav,
                                     &finalUav](const gp::UInt32 bounceIndex) noexcept -> void
    {
        // Trace hemisphere rays from every resident card texel against Global SDF -> read Prev FinalLighting.
        const rhi::sync::TransitionInfo indirectToUav(
            cacheAtlas.getIndirectLightingAtlas(),
            rhi::sync::ResourceAccess::SRVCompute,
            rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&indirectToUav, 1u));

        SurfaceCacheRadiosityGlobals radGlobals{};
        radGlobals.params.atlasAndCardParams[0] = cacheDesc.atlasWidth;
        radGlobals.params.atlasAndCardParams[1] = cacheDesc.atlasHeight;
        radGlobals.params.atlasAndCardParams[2] = cacheDesc.pageSize;
        radGlobals.params.atlasAndCardParams[3] = 2u;
        radGlobals.params.traceAndBounceParams[0] = 32u;   // 32 cosine-weighted hemisphere rays/texel
        radGlobals.params.traceAndBounceParams[1] = 64u;
        radGlobals.params.traceAndBounceParams[2] = bounceIndex;
        radGlobals.params.traceAndBounceParams[3] = clipDesc.levelCount;
        radGlobals.params.skyRadianceAndRayBias[3] = 0.12f;
        radGlobals.params.maxTraceDistAndClamp[0] = 10.0f;
        radGlobals.params.maxTraceDistAndClamp[1] = 16.0f;
        for (gp::UInt32 lvl = 0u; lvl < clipDesc.levelCount; ++lvl)
        {
            radGlobals.levels[lvl] = globalSdf.getClipmap().getLevelGpuData(lvl);
        }

        cmdList.setComputePipelineState(radiosityPso.get());
        {
            rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(radGlobals)), &radGlobals);
            sp.setShaderResourceViewParameter(1u, cardsSrv.get());
            sp.setShaderTexture(2u, cacheAtlas.getAlbedoAtlas());
            sp.setShaderTexture(3u, cacheAtlas.getNormalAtlas());
            sp.setShaderTexture(4u, cacheAtlas.getDepthAtlas());
            sp.setShaderTexture(5u, cacheAtlas.getFinalLightingAtlas());
            sp.setShaderTexture(6u, globalSdf.getVolumeTexture());
            sp.setShaderSampler(7u, linearWrapSampler.get());
            sp.setShaderSampler(8u, linearClampSampler.get());
            sp.setUAVParameter(9u, indirectUav.get());
            cmdList.setBatchedShaderParameters(radiosityShader.get(), sp);
            cmdList.dispatchComputeShader(cacheDesc.pageSize / 8u, cacheDesc.pageSize / 8u, 2u);
        }

        // Combine Direct + Indirect + Emissive -> FinalLighting.
        const rhi::sync::TransitionInfo prepCombine[2] = {
            rhi::sync::TransitionInfo(
                cacheAtlas.getIndirectLightingAtlas(),
                rhi::sync::ResourceAccess::UAVCompute,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                cacheAtlas.getFinalLightingAtlas(),
                rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(prepCombine, 2u));

        SurfaceCacheCombineGlobals combineGlobals{};
        combineGlobals.atlasAndCardParams[0] = cacheDesc.atlasWidth;
        combineGlobals.atlasAndCardParams[1] = cacheDesc.atlasHeight;
        combineGlobals.atlasAndCardParams[2] = cacheDesc.pageSize;
        combineGlobals.atlasAndCardParams[3] = 2u;

        cmdList.setComputePipelineState(combinePso.get());
        {
            rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(combineGlobals)), &combineGlobals);
            sp.setShaderResourceViewParameter(1u, cardsSrv.get());
            sp.setShaderTexture(2u, cacheAtlas.getDirectLightingAtlas());
            sp.setShaderTexture(3u, cacheAtlas.getIndirectLightingAtlas());
            sp.setShaderTexture(4u, cacheAtlas.getEmissiveAtlas());
            sp.setUAVParameter(5u, finalUav.get());
            cmdList.setBatchedShaderParameters(combineShader.get(), sp);
            cmdList.dispatchComputeShader(cacheDesc.pageSize / 8u, cacheDesc.pageSize / 8u, 2u);
        }

        const rhi::sync::TransitionInfo finalToSrv(
            cacheAtlas.getFinalLightingAtlas(),
            rhi::sync::ResourceAccess::UAVCompute,
            rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&finalToSrv, 1u));
    };

    // Helper to read back a single RGBA16F atlas pixel at (x, y).
    const auto readAtlasPixel =
        [&cmdList](rhi::resource::Texture* const tex, const gp::UInt32 x, const gp::UInt32 y) noexcept -> Float4Pixel
    {
        const rhi::sync::TransitionInfo toCopySrc(
            tex, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::CopySrc
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopySrc, 1u));
        cmdList.blockUntilGPUIdle(true);

        rhi::resource::TextureLockArgs lockArgs{};
        lockArgs.texture = tex;
        lockArgs.mipIndex = 0u;
        lockArgs.arrayIndex = 0u;
        lockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult locked = cmdList.lockTexture(lockArgs);
        Float4Pixel px{};
        if (locked.data != nullptr)
        {
            px = sampleLockedRgba16F(static_cast<const gp::UInt8*>(locked.data), locked.stride, x, y);
            cmdList.unlockTexture(lockArgs);
        }

        const rhi::sync::TransitionInfo backToSrv(
            tex, rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&backToSrv, 1u));
        return px;
    };

    // 5. Run Bounce 1 and verify direct lighting, SDF shadowing, and red-to-white color bleed!
    runRadiosityBounce(0u);

    // Sample DirectLighting on Red Wall center (u=0.5, v=0.5 -> (0, 2, 0)) -> brightly lit red!
    const Float4Pixel wallDirect =
        readAtlasPixel(cacheAtlas.getDirectLightingAtlas(), wallOriginX + 32u, wallOriginY + 32u);
    EXPECT_GT(wallDirect.r, 1.5f);
    EXPECT_GT(wallDirect.r, wallDirect.g * 10.0f);
    EXPECT_GT(wallDirect.r, wallDirect.b * 10.0f);

    // Sample DirectLighting on White Floor:
    //   - Near wall (u=0.20 -> x=0.80): SDF-shadowed by the roof slab!
    //   - Far from wall (u=0.85 -> x=3.40): Unshadowed direct sun!
    const Float4Pixel floorShadowedDirect =
        readAtlasPixel(cacheAtlas.getDirectLightingAtlas(), floorOriginX + 13u, floorOriginY + 32u);
    const Float4Pixel floorLitDirect =
        readAtlasPixel(cacheAtlas.getDirectLightingAtlas(), floorOriginX + 54u, floorOriginY + 32u);
    EXPECT_LT(floorShadowedDirect.r, 0.05f);
    EXPECT_GT(floorLitDirect.r, 1.5f);
    EXPECT_NEAR(floorLitDirect.r, floorLitDirect.g, 0.05f);

    // Sample Bounce-1 IndirectLighting on the shadowed White Floor near the Red Wall (x = 0.80):
    // Red wall MUST bleed strongly onto the white floor!
    const Float4Pixel floorIndirectBounce1 =
        readAtlasPixel(cacheAtlas.getIndirectLightingAtlas(), floorOriginX + 13u, floorOriginY + 32u);
    const Float4Pixel wallIndirectBounce1 =
        readAtlasPixel(cacheAtlas.getIndirectLightingAtlas(), wallOriginX + 32u, wallOriginY + 48u);
    EXPECT_GT(floorIndirectBounce1.r, 0.15f);
    EXPECT_GT(floorIndirectBounce1.r, floorIndirectBounce1.g * 5.0f);
    EXPECT_GT(floorIndirectBounce1.r, floorIndirectBounce1.b * 5.0f);

    // 6. Run Bounce 2 (multi-bounce radiosity with identical stratified ray directions so energy growth is monotonic).
    runRadiosityBounce(0u);

    const Float4Pixel floorIndirectBounce2 =
        readAtlasPixel(cacheAtlas.getIndirectLightingAtlas(), floorOriginX + 13u, floorOriginY + 32u);
    const Float4Pixel wallIndirectBounce2 =
        readAtlasPixel(cacheAtlas.getIndirectLightingAtlas(), wallOriginX + 32u, wallOriginY + 48u);
    EXPECT_GT(floorIndirectBounce2.r, 0.15f);
    EXPECT_GT(floorIndirectBounce2.r, floorIndirectBounce2.g * 4.0f);
    EXPECT_GT(floorIndirectBounce2.r, floorIndirectBounce2.b * 4.0f);
    // Bounce 2 picks up the floor's bounce-1 indirect light -> total indirect energy increases over bounce 1.
    const gp::Float32 bounce1Energy = floorIndirectBounce1.r + wallIndirectBounce1.r;
    const gp::Float32 bounce2Energy = floorIndirectBounce2.r + wallIndirectBounce2.r;
    EXPECT_GT(bounce2Energy, bounce1Energy);

    // 7. Render the 2x2 SurfaceCacheLightingDebug card view (Albedo | Direct / Indirect | Final) and verify
    //    the red-wall bleed onto the white floor is visible in the card view itself!
    constexpr gp::UInt32 kDebugEdge = 128u;
    const rhi::resource::TextureRef debugTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "SurfaceCacheLightingDebugOut",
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

    SurfaceCacheLightingDebugGlobals debugGlobals{};
    debugGlobals.debugParams[0] = kDebugEdge;
    debugGlobals.debugParams[1] = kDebugEdge;
    debugGlobals.debugParams[2] = cacheDesc.atlasWidth;
    debugGlobals.debugParams[3] = cacheDesc.pageSize;

    cmdList.setComputePipelineState(debugPso.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(debugGlobals)), &debugGlobals);
        sp.setShaderTexture(1u, cacheAtlas.getAlbedoAtlas());
        sp.setShaderTexture(2u, cacheAtlas.getDirectLightingAtlas());
        sp.setShaderTexture(3u, cacheAtlas.getIndirectLightingAtlas());
        sp.setShaderTexture(4u, cacheAtlas.getFinalLightingAtlas());
        sp.setShaderSampler(5u, linearClampSampler.get());
        sp.setUAVParameter(6u, debugUav.get());
        cmdList.setBatchedShaderParameters(debugShader.get(), sp);
        cmdList.dispatchComputeShader(kDebugEdge / 8u, kDebugEdge / 8u, 1u);
    }

    const rhi::sync::TransitionInfo debugToCopySrc(
        debugTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&debugToCopySrc, 1u));
    cmdList.blockUntilGPUIdle(true);

    rhi::resource::TextureLockArgs debugLockArgs{};
    debugLockArgs.texture = debugTex.get();
    debugLockArgs.mipIndex = 0u;
    debugLockArgs.arrayIndex = 0u;
    debugLockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
    const rhi::resource::TextureLockResult debugLocked = cmdList.lockTexture(debugLockArgs);
    ASSERT_NE(debugLocked.data, nullptr);

    const auto readDebugPixel = [&debugLocked](const gp::UInt32 x, const gp::UInt32 y) noexcept -> Float4Pixel
    {
        const gp::Float32* const px =
            reinterpret_cast<const gp::Float32*>(
                static_cast<const gp::UInt8*>(debugLocked.data) + static_cast<gp::USize>(y) * debugLocked.stride
            ) +
            static_cast<gp::USize>(x) * 4u;
        return Float4Pixel{ px[0], px[1], px[2], px[3] };
    };

    // Map shadowed white-floor atlas pixel (floorOriginX + 13, floorOriginY + 32) into the 64x64 quadrants:
    const gp::UInt32 qx = (floorOriginX + 13u) / 2u;
    const gp::UInt32 qy = (floorOriginY + 32u) / 2u;

    // Top-left quadrant (Albedo): white floor is neutral white!
    const Float4Pixel cardViewAlbedo = readDebugPixel(qx, qy);
    EXPECT_NEAR(cardViewAlbedo.r, 0.90f, 0.05f);
    EXPECT_NEAR(cardViewAlbedo.g, 0.90f, 0.05f);
    EXPECT_NEAR(cardViewAlbedo.b, 0.90f, 0.05f);

    // Bottom-left quadrant (IndirectLighting): white floor shows strong red bleed from the red wall!
    const Float4Pixel cardViewIndirect = readDebugPixel(qx, 64u + qy);
    EXPECT_GT(cardViewIndirect.r, 0.15f);
    EXPECT_GT(cardViewIndirect.r, cardViewIndirect.g * 4.0f);
    EXPECT_GT(cardViewIndirect.r, cardViewIndirect.b * 4.0f);

    // Bottom-right quadrant (FinalLighting): shadowed white floor is visibly red-tinted in the final card view!
    const Float4Pixel cardViewFinal = readDebugPixel(64u + qx, 64u + qy);
    EXPECT_GT(cardViewFinal.r, 0.15f);
    EXPECT_GT(cardViewFinal.r, cardViewFinal.g * 4.0f);
    EXPECT_GT(cardViewFinal.r, cardViewFinal.b * 4.0f);

    cmdList.unlockTexture(debugLockArgs);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
