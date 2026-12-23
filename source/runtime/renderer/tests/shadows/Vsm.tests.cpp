// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/DeferredFrameHarness.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"     // IWYU pragma: keep
#include "device/DynamicRHI.hpp"
#include "geometry/Meshlet.hpp"
#include "memory/Memory.hpp"
#include "pipeline/BlendState.hpp"              // IWYU pragma: keep
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/ComputePipelineState.hpp"    // IWYU pragma: keep
#include "pipeline/DepthStencilState.hpp"       // IWYU pragma: keep
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/RasterizerState.hpp"         // IWYU pragma: keep
#include "pipeline/RasterizerStateDesc.hpp"
#include "resources/Buffer.hpp"                 // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/ComputeShader.hpp"   // IWYU pragma: keep
#include "shaders/PixelShader.hpp"     // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "shaders/VertexShader.hpp"    // IWYU pragma: keep
#include "shadows/vsm/VsmCache.hpp"
#include "shadows/vsm/VsmClipmap.hpp"
#include "shadows/vsm/VsmPageMarking.hpp"
#include "shadows/vsm/VsmPagePool.hpp"
#include "shadows/vsm/VsmPageRaster.hpp"
#include "shadows/vsm/VsmProjection.hpp"
#include "sync/Transition.hpp"             // IWYU pragma: keep
#include "threading/jobs/JobSystem.hpp"
#include "validation/ValidationRHI.hpp"    // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include <bit>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

[[nodiscard]] constexpr bool testConstexprAtlasLayout() noexcept
{
    UInt32 px = 0u;
    UInt32 py = 0u;
    if (!computeVsmAtlasLayout(256u, px, py))
    {
        return false;
    }
    return (px == 16u) && (py == 16u);
}

static_assert(testConstexprAtlasLayout(), "Constexpr VSM atlas layout evaluation failed.");

[[nodiscard]] constexpr bool testConstexprMarkedVisPack() noexcept
{
    const UInt32 packed = packVsmMarkedPageVis(3u, 2u, 77u, 105u);
    return isVsmMarkedPageVisValid(packed) && (unpackVsmMarkedPageVsmId(packed) == 3u) &&
           (unpackVsmMarkedPageLevel(packed) == 2u) && (unpackVsmMarkedPageX(packed) == 77u) &&
           (unpackVsmMarkedPageY(packed) == 105u);
}

static_assert(testConstexprMarkedVisPack(), "Constexpr VSM marked-page visualization pack/unpack failed.");

[[nodiscard]] rhi::resource::BufferRef createVsmTestBuffer(
    const char* const name,
    const UInt32 byteSize,
    const UInt32 stride,
    const void* const data,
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
            if (data != nullptr)
            {
                gp::memory::copyMemory(mapped, data, byteSize);
            }
            else
            {
                gp::memory::setMemory(mapped, 0, byteSize);
            }
            cmdList.unlockBuffer(buf.get());
        }
        const rhi::sync::TransitionInfo tr(buf.get(), rhi::sync::ResourceAccess::CopyDest, finalAccess);
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }
    return buf;
}

}   // namespace

TEST(VSMTest, AtlasLayoutAndPhysicalPageCoordinateMapping)
{
    UInt32 pagesX = 0u;
    UInt32 pagesY = 0u;
    EXPECT_FALSE(computeVsmAtlasLayout(0u, pagesX, pagesY));
    EXPECT_FALSE(computeVsmAtlasLayout(kVsmUnmappedPhysicalPage, pagesX, pagesY));

    ASSERT_TRUE(computeVsmAtlasLayout(64u, pagesX, pagesY));
    EXPECT_EQ(pagesX, 8u);
    EXPECT_EQ(pagesY, 8u);

    ASSERT_TRUE(computeVsmAtlasLayout(512u, pagesX, pagesY));
    EXPECT_EQ(pagesX, 32u);
    EXPECT_EQ(pagesY, 16u);

    // Static + dynamic slices (`arraySliceCount == 2`).
    VsmPoolDesc staticDesc{};
    staticDesc.maxVirtualMaps = 4u;
    staticDesc.maxPhysicalPages = 64u;
    staticDesc.enableStaticCache = true;
    staticDesc.allocateGpuBuffers = false;
    VsmPhysicalPagePool staticPool(staticDesc);
    ASSERT_TRUE(staticPool.isValid());

    const VsmPoolStats stats = staticPool.getStats();
    EXPECT_EQ(stats.maxVirtualMaps, 4u);
    EXPECT_EQ(stats.maxPhysicalPages, 64u);
    EXPECT_EQ(stats.allocatedPhysicalPages, 0u);
    EXPECT_EQ(stats.freePhysicalPages, 64u);
    EXPECT_EQ(stats.atlasPagesX, 8u);
    EXPECT_EQ(stats.atlasPagesY, 8u);
    EXPECT_EQ(stats.atlasWidth, 8u * kVsmPageSize);
    EXPECT_EQ(stats.atlasHeight, 8u * kVsmPageSize);
    EXPECT_EQ(stats.arraySliceCount, kVsmPhysicalSliceCountWithStatic);
    EXPECT_EQ(stats.vramBytes, 0u);

    UInt32 px = 0u;
    UInt32 py = 0u;
    ASSERT_TRUE(staticPool.getPhysicalPageCoord(19u, px, py));
    EXPECT_EQ(px, 3u);
    EXPECT_EQ(py, 2u);

    UInt32 tx = 0u;
    UInt32 ty = 0u;
    ASSERT_TRUE(staticPool.getPhysicalPageTexelOrigin(19u, tx, ty));
    EXPECT_EQ(tx, 3u * kVsmPageSize);
    EXPECT_EQ(ty, 2u * kVsmPageSize);
    EXPECT_FALSE(staticPool.getPhysicalPageCoord(64u, px, py));

    // Dynamic-only mode (`arraySliceCount == 1`).
    VsmPoolDesc dynDesc = staticDesc;
    dynDesc.enableStaticCache = false;
    VsmPhysicalPagePool dynPool(dynDesc);
    ASSERT_TRUE(dynPool.isValid());
    EXPECT_EQ(dynPool.getArraySliceCount(), 1u);
    EXPECT_EQ(dynPool.getStats().arraySliceCount, 1u);

    // Invalid pool capacities reject cleanly.
    VsmPoolDesc invalidDesc{};
    invalidDesc.maxVirtualMaps = 0u;
    invalidDesc.allocateGpuBuffers = false;
    VsmPhysicalPagePool invalidPool(invalidDesc);
    EXPECT_FALSE(invalidPool.isValid());
}

TEST(VSMTest, ClipmapSnappingAndStaticCachingYieldZeroRedrawsWhenStill)
{
    VsmPoolDesc desc{};
    desc.maxVirtualMaps = 11u;   // 4 directional clipmaps + 1 spot + 6 point faces.
    desc.maxPhysicalPages = 32u;
    desc.allocateGpuBuffers = false;

    VsmPhysicalPagePool pool(desc);
    ASSERT_TRUE(pool.isValid());
    EXPECT_EQ(pool.getStats().freePhysicalPages, 32u);

    const math::Vector3<Float32> sunDir{ 0.3f, 0.9f, 0.2f };
    const math::Vector3<Float32> camPos{ 1.1f, 2.0f, 1.1f };

    // Register 4 directional clipmaps (16K x 16K each, world-page-snapped).
    for (UInt32 l = 0u; l < 4u; ++l)
    {
        const VsmProjectionData proj = buildDirectionalClipmapProjection(sunDir, camPos, l, 16.0f, l);
        ASSERT_TRUE(pool.setVirtualMapProjection(l, proj));
    }
    // Register 1 spot light VSM (slot 4) and 6 point-light cubemap faces (slots 5..10).
    VsmProjectionData spotProj = buildDirectionalClipmapProjection(sunDir, camPos, 0u, 8.0f, 4u);
    spotProj.lightType = VsmLightType::Spot;
    spotProj.lightId = 1u;
    ASSERT_TRUE(pool.setVirtualMapProjection(4u, spotProj));
    for (UInt32 f = 0u; f < kVsmPointLightFaceCount; ++f)
    {
        VsmProjectionData ptProj = buildDirectionalClipmapProjection(sunDir, camPos, 0u, 8.0f, 5u + f);
        ptProj.lightType = VsmLightType::PointFace;
        ptProj.clipmapLevel = f;
        ptProj.lightId = 2u;
        ASSERT_TRUE(pool.setVirtualMapProjection(5u + f, ptProj));
    }
    EXPECT_EQ(pool.getStats().virtualMapCount, 11u);

    // Sub-page camera nudge inside the same page cell must produce the exact same snapped projection -> 0 invalidation.
    const VsmProjectionData projBefore = buildDirectionalClipmapProjection(sunDir, camPos, 0u, 16.0f, 0u);
    const VsmProjectionData projNudged =
        buildDirectionalClipmapProjection(sunDir, math::Vector3<Float32>{ 1.11f, 2.0f, 1.11f }, 0u, 16.0f, 0u);
    EXPECT_EQ(gp::memory::compareMemory(projBefore.viewProj, projNudged.viewProj, sizeof(projBefore.viewProj)), 0);

    // Build 16 visible virtual page requests across clipmap 0.
    gp::Vector<VsmPageCoord> visiblePages;
    for (UInt16 py = 62u; py < 66u; ++py)
    {
        for (UInt16 px = 62u; px < 66u; ++px)
        {
            visiblePages.pushBack(VsmPageCoord{ 0u, px, py });
        }
    }

    // Frame 1: cold cache -> all 16 pages allocate and must be rasterized.
    pool.beginFrame(1u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(visiblePages.data(), visiblePages.size()));
    EXPECT_EQ(pool.getDirtyPages().size(), 16u);
    EXPECT_EQ(pool.getStats().cachedHitsThisFrame, 0u);
    EXPECT_EQ(pool.getStats().allocatedPhysicalPages, 16u);
    EXPECT_EQ(pool.getStats().freePhysicalPages, 16u);
    pool.commitDirtyPagesRendered();

    // Frames 2 & 3 (camera & lights still): 100% cache hit -> 0 dirty pages / 0 redraws.
    for (UInt64 f = 2u; f <= 3u; ++f)
    {
        pool.beginFrame(f);
        pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(visiblePages.data(), visiblePages.size()));
        EXPECT_EQ(pool.getDirtyPages().size(), 0u);
        EXPECT_EQ(pool.getStats().cachedHitsThisFrame, 16u);
    }
    EXPECT_EQ(pool.getStats().totalCachedRedrawsSkipped, 32u);

    // Frame 4: a small dynamic object moves near clipmap center -> only intersecting pages invalidated.
    pool.invalidateDynamicBounds(
        math::Vector3<Float32>{ camPos.x - 0.05f, camPos.y - 0.05f, camPos.z - 0.05f },
        math::Vector3<Float32>{ camPos.x + 0.05f, camPos.y + 0.05f, camPos.z + 0.05f }
    );
    pool.beginFrame(4u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(visiblePages.data(), visiblePages.size()));
    EXPECT_GT(pool.getDirtyPages().size(), 0u);
    EXPECT_LT(pool.getDirtyPages().size(), 16u);
    EXPECT_GT(pool.getStats().cachedHitsThisFrame, 0u);
    pool.commitDirtyPagesRendered();

    // Frame 5: LRU eviction under VRAM pressure (pool capacity = 32, request 40 distinct pages).
    gp::Vector<VsmPageCoord> pressurePages;
    for (UInt16 py = 0u; py < 5u; ++py)
    {
        for (UInt16 px = 0u; px < 8u; ++px)
        {
            pressurePages.pushBack(VsmPageCoord{ 1u, px, py });
        }
    }
    pool.beginFrame(5u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(pressurePages.data(), pressurePages.size()));
    EXPECT_GT(pool.getStats().evictionsThisFrame, 0u);
    EXPECT_EQ(pool.getStats().allocatedPhysicalPages, 32u);
    EXPECT_EQ(pool.getStats().freePhysicalPages, 0u);
}

TEST(VSMTest, DirectionalClipmapProjectionMatchesThePreRefactorGolden)
{
    // Values the hand-rolled basis + column-major projection produced before P2.2 (`[column * 4 + row]` layout).
    constexpr Float32 kGoldenViewProj[16] = {
        -0.0133983269f,  -0.00649648998f, 0.00059188623f,   0.0f, 0.0f, 0.00920336042f, 0.00157836324f, 0.0f,
        -0.00803899672f, 0.0108274827f,   -0.000986477011f, 0.0f, 0.0f, 0.0781249925f,  0.490234375f,   1.0f
    };
    constexpr Float32 kGoldenCenterExtent[4] = { 3.59410548f, 1.09553456f, -5.99017525f, 64.0f };
    const VsmProjectionData proj = buildDirectionalClipmapProjection(
        math::Vector3F{ 0.3f, 0.8f, -0.5f }, math::Vector3F{ 3.0f, 2.0f, -6.0f }, 2u, 16.0f, 3u
    );
    for (UInt32 i = 0u; i < 16u; ++i)
    {
        EXPECT_NEAR(proj.viewProj[i], kGoldenViewProj[i], 1.0e-5f) << "float " << i;
    }
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        EXPECT_NEAR(proj.worldCenterExtent[i], kGoldenCenterExtent[i], 1.0e-4f) << "float " << i;
    }
    EXPECT_EQ(proj.pageTableOffset, 3u * kVsmPagesPerMap);
    EXPECT_EQ(proj.clipmapLevel, 2u);
    EXPECT_EQ(proj.lightType, VsmLightType::DirectionalClipmap);

    // A zero sun falls back to `+Y`; level and extent clamp to their minimums.
    constexpr Float32 kGoldenZeroSun[16] = { -0.25f, 0.0f,  0.0f, 0.0f, 0.0f,  0.0f, 0.03125f, 0.0f,
                                             0.0f,   0.25f, 0.0f, 0.0f, 0.75f, 1.5f, 0.4375f,  1.0f };
    const VsmProjectionData zeroSun =
        buildDirectionalClipmapProjection(math::Vector3F{ 0.0f }, math::Vector3F{ 3.0f, 2.0f, -6.0f }, 0u, 0.0f, 0u);
    for (UInt32 i = 0u; i < 16u; ++i)
    {
        EXPECT_NEAR(zeroSun.viewProj[i], kGoldenZeroSun[i], 1.0e-6f) << "float " << i;
    }
}

TEST(VSMTest, GpuPageMarkingAndDirtyOnlyMicropolygonShadowRasterOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef markCS = rhi->createComputeShader(
        compileTestShader(
            "shadows/vsm/VsmMarkPages.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef rasterCS = rhi->createComputeShader(
        compileTestShader(
            "shadows/vsm/VsmRasterShadow.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(markCS.isValid() && rasterCS.isValid());

    const rhi::pipeline::ComputePipelineStateRef markPipe = rhi->createComputePipelineState(markCS.get());
    const rhi::pipeline::ComputePipelineStateRef rasterPipe = rhi->createComputePipelineState(rasterCS.get());
    ASSERT_TRUE(markPipe.isValid() && rasterPipe.isValid());

    // 1. Setup 1 directional sun clipmap VSM (16K x 16K) + 64 physical 128x128 pages in a 2-slice Texture2DArray.
    VsmPoolDesc poolDesc{};
    poolDesc.maxVirtualMaps = 1u;
    poolDesc.maxPhysicalPages = 64u;
    poolDesc.enableStaticCache = true;
    poolDesc.allocateGpuBuffers = true;
    VsmPhysicalPagePool pool(poolDesc);
    ASSERT_TRUE(pool.isValid());
    ASSERT_NE(pool.getPageTableBuffer(), nullptr);
    ASSERT_NE(pool.getPhysicalPagePoolTexture(), nullptr);

    rhi::resource::Texture* const poolTex = pool.getPhysicalPagePoolTexture();
    EXPECT_EQ(poolTex->getDesc().dimension, rhi::resource::TextureDimension::Texture2DArray);
    EXPECT_EQ(poolTex->getSizeX(), 8u * kVsmPageSize);
    EXPECT_EQ(poolTex->getSizeY(), 8u * kVsmPageSize);
    EXPECT_EQ(poolTex->getDesc().arraySize, kVsmPhysicalSliceCountWithStatic);
    EXPECT_EQ(poolTex->getFormat(), rhi::PixelFormat::R32_UInt);
    EXPECT_GT(pool.getStats().vramBytes, 0u);

    const math::Vector3<Float32> sunDir{ 0.0f, 1.0f, 0.0f };   // Straight overhead sun.
    const math::Vector3<Float32> camPos{ 0.0f, 0.0f, 0.0f };
    const VsmProjectionData sunProj = buildDirectionalClipmapProjection(sunDir, camPos, 0u, 8.0f, 0u);
    ASSERT_TRUE(pool.setVirtualMapProjection(0u, sunProj));
    ASSERT_TRUE(pool.syncPageTableToGpu());

    // 2. Create a 64x64 R32_Float Reverse-Z depth texture with uniform depth 0.5 (representing a ground plane under the
    //    camera) and an identity-like inverse VP mapping NDC [-1,1]x[-1,1] -> world [-1,1]x[0]x[-1,1].
    constexpr UInt32 kDepthExtent = 64u;
    const rhi::resource::TextureRef depthTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VsmTestDepth",
            static_cast<Int32>(kDepthExtent),
            static_cast<Int32>(kDepthExtent),
            rhi::PixelFormat::R32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(depthTex.isValid());
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = depthTex.get();
        la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        for (UInt32 y = 0u; y < kDepthExtent; ++y)
        {
            Float32* const row =
                reinterpret_cast<Float32*>(static_cast<UInt8*>(lr.data) + static_cast<USize>(y) * lr.stride);
            for (UInt32 x = 0u; x < kDepthExtent; ++x)
            {
                row[x] = 0.5f;
            }
        }
        rhi->unlockTexture(cmdList, la);
        const rhi::sync::TransitionInfo tr(
            depthTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }

    const rhi::resource::BufferRef projBuf = createVsmTestBuffer(
        "VsmProj",
        sizeof(VsmProjectionData),
        sizeof(VsmProjectionData),
        &sunProj,
        rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
            rhi::resource::BufferUsageFlags::ShaderResource,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::view::ShaderResourceViewRef projSrv = rhi->createShaderResourceView(
        cmdList,
        projBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(VsmProjectionData))
            .setNumElements(1u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef pageTableUav = rhi->createUnorderedAccessView(
        cmdList,
        pool.getPageTableBuffer(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(UInt32))
            .setNumElements(kVsmPagesPerMap)
            .asViewDesc()
    );
    const rhi::resource::TextureRef markedVisTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VsmTestMarkedVis",
            static_cast<Int32>(kDepthExtent),
            static_cast<Int32>(kDepthExtent),
            rhi::PixelFormat::R32_UInt
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    const rhi::view::UnorderedAccessViewRef markedVisUav = rhi->createUnorderedAccessView(
        cmdList,
        markedVisTex.get(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setFormat(rhi::PixelFormat::R32_UInt)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::resource::BufferRef markStatsBuf = createVsmTestBuffer(
        "VsmMarkStats",
        sizeof(VsmMarkStats),
        sizeof(UInt32),
        nullptr,
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
            rhi::resource::BufferUsageFlags::ShaderResource,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::view::UnorderedAccessViewRef markStatsUav = rhi->createUnorderedAccessView(
        cmdList,
        markStatsBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(UInt32))
            .setNumElements(sizeof(VsmMarkStats) / sizeof(UInt32))
            .asViewDesc()
    );

    // 3. Dispatch `VsmMarkPages.hlsl` on live Vulkan.
    VsmMarkPagesParams markParams{};
    // Column-major matrix mapping clip (nx, ny, nz, 1) -> world (nx * 0.5, 0.0, ny * 0.5, 1).
    markParams.invViewProj[0] = 0.5f;
    markParams.invViewProj[6] = 0.5f;
    markParams.invViewProj[15] = 1.0f;
    markParams.cameraPos[3] = 8.0f;
    markParams.markParams[0] = kDepthExtent;
    markParams.markParams[1] = kDepthExtent;
    markParams.markParams[2] = 1u;
    markParams.markParams[3] = 1u;

    cmdList.setComputePipelineState(markPipe.get());
    {
        rhi::shader::BatchedShaderParameters& mp = cmdList.getScratchShaderParameters();
        mp.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(markParams)), &markParams);
        mp.setShaderTexture(1u, depthTex.get());
        mp.setShaderResourceViewParameter(2u, projSrv.get());
        mp.setUAVParameter(3u, pageTableUav.get());
        mp.setUAVParameter(4u, markedVisUav.get());
        mp.setUAVParameter(5u, markStatsUav.get());
        cmdList.setBatchedShaderParameters(markCS.get(), mp);
        cmdList.dispatchComputeShader(kDepthExtent / 8u, kDepthExtent / 8u, 1u);
    }

    const rhi::sync::TransitionInfo ptToRead(
        pool.getPageTableBuffer(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&ptToRead, 1u));
    cmdList.blockUntilGPUIdle(true);

    // Read back GPU-marked virtual pages.
    gp::Vector<VsmPageCoord> gpuMarkedPages;
    {
        void* const ptr = cmdList.lockBuffer(
            pool.getPageTableBuffer(),
            0u,
            kVsmPagesPerMap * static_cast<UInt32>(sizeof(UInt32)),
            rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(ptr, nullptr);
        const UInt32* const entries = static_cast<const UInt32*>(ptr);
        for (UInt32 py = 0u; py < kVsmPageTableDim; ++py)
        {
            for (UInt32 px = 0u; px < kVsmPageTableDim; ++px)
            {
                if ((entries[py * kVsmPageTableDim + px] & static_cast<UInt32>(VsmPageFlags::Requested)) != 0u)
                {
                    gpuMarkedPages.pushBack(VsmPageCoord{ 0u, static_cast<UInt16>(px), static_cast<UInt16>(py) });
                }
            }
        }
        cmdList.unlockBuffer(pool.getPageTableBuffer());
    }
    ASSERT_GT(gpuMarkedPages.size(), 0u);
    ASSERT_LE(gpuMarkedPages.size(), 64u);

    // 4. Frame 1: process GPU-marked pages -> allocate dirty physical pages & rasterize micropolygon shadow caster.
    pool.beginFrame(1u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(gpuMarkedPages.data(), gpuMarkedPages.size()));
    const gp::ConstVectorView<VsmDirtyPageRecord> dirtyFrame1 = pool.getDirtyPages();
    ASSERT_EQ(dirtyFrame1.size(), gpuMarkedPages.size());

    // Build a 7x7 micropolygon shadow-caster cluster (98 micro-triangles) hovering at y = +2.0 over [-0.4, +0.4]^2.
    gp::Vector<Float32> positions;
    gp::Vector<UInt32> mVerts;
    gp::Vector<UInt8> mTris;
    constexpr UInt32 kGridN = 7u;
    for (UInt32 z = 0u; z <= kGridN; ++z)
    {
        for (UInt32 x = 0u; x <= kGridN; ++x)
        {
            const Float32 fx = -0.4f + 0.8f * (static_cast<Float32>(x) / static_cast<Float32>(kGridN));
            const Float32 fz = -0.4f + 0.8f * (static_cast<Float32>(z) / static_cast<Float32>(kGridN));
            positions.pushBack(fx);
            positions.pushBack(2.0f);
            positions.pushBack(fz);
            mVerts.pushBack(z * (kGridN + 1u) + x);
        }
    }
    for (UInt32 z = 0u; z < kGridN; ++z)
    {
        for (UInt32 x = 0u; x < kGridN; ++x)
        {
            const UInt8 i00 = static_cast<UInt8>(z * (kGridN + 1u) + x);
            const UInt8 i10 = static_cast<UInt8>(z * (kGridN + 1u) + x + 1u);
            const UInt8 i11 = static_cast<UInt8>((z + 1u) * (kGridN + 1u) + x + 1u);
            const UInt8 i01 = static_cast<UInt8>((z + 1u) * (kGridN + 1u) + x);
            mTris.pushBack(i00);
            mTris.pushBack(i10);
            mTris.pushBack(i11);
            mTris.pushBack(i00);
            mTris.pushBack(i11);
            mTris.pushBack(i01);
        }
    }
    while ((mTris.size() % 4u) != 0u)
    {
        mTris.pushBack(0u);
    }
    rendercore::Meshlet casterMeshlet{};
    casterMeshlet.vertexOffset = 0u;
    casterMeshlet.triangleOffset = 0u;
    casterMeshlet.vertexCount = static_cast<UInt8>((kGridN + 1u) * (kGridN + 1u));
    casterMeshlet.triangleCount = static_cast<UInt8>(kGridN * kGridN * 2u);
    casterMeshlet.flags = rendercore::MeshletFlags::LeafCluster;

    const rhi::resource::BufferUsageFlags rawSrvUsage = rhi::resource::BufferUsageFlags::Static |
                                                        rhi::resource::BufferUsageFlags::ByteAddressBuffer |
                                                        rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags structSrvUsage = rhi::resource::BufferUsageFlags::Static |
                                                           rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                           rhi::resource::BufferUsageFlags::ShaderResource;

    const rhi::resource::BufferRef posBuf = createVsmTestBuffer(
        "VsmCasterPos",
        static_cast<UInt32>(positions.size() * 4u),
        4u,
        positions.data(),
        rawSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef meshletBuf = createVsmTestBuffer(
        "VsmCasterMeshlet",
        sizeof(rendercore::Meshlet),
        sizeof(rendercore::Meshlet),
        &casterMeshlet,
        structSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef mVertBuf = createVsmTestBuffer(
        "VsmCasterMVert",
        static_cast<UInt32>(mVerts.size() * 4u),
        4u,
        mVerts.data(),
        rawSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef mTriBuf = createVsmTestBuffer(
        "VsmCasterMTri",
        static_cast<UInt32>(mTris.size()),
        4u,
        mTris.data(),
        rawSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );

    const rhi::view::ViewDesc rawDesc =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    const rhi::view::ShaderResourceViewRef posSrv = rhi->createShaderResourceView(cmdList, posBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef meshletSrv = rhi->createShaderResourceView(
        cmdList,
        meshletBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(rendercore::Meshlet))
            .setNumElements(1u)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef mVertSrv = rhi->createShaderResourceView(cmdList, mVertBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef mTriSrv = rhi->createShaderResourceView(cmdList, mTriBuf.get(), rawDesc);

    const rhi::view::UnorderedAccessViewRef physPoolUav = rhi->createUnorderedAccessView(
        cmdList,
        poolTex,
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2DArray)
            .setFormat(rhi::PixelFormat::R32_UInt)
            .setMipLevel(0u)
            .setArrayRange(0u, static_cast<UInt16>(kVsmPhysicalSliceCountWithStatic))
            .asViewDesc()
    );
    ASSERT_TRUE(physPoolUav.isValid());

    // Clear both Texture2DArray slices (dynamic = 0, static = 1) to 0 (Reverse-Z far).
    {
        const rhi::sync::TransitionInfo toCopyDest(
            poolTex, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopyDest
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopyDest, 1u));
        for (UInt32 slice = 0u; slice < kVsmPhysicalSliceCountWithStatic; ++slice)
        {
            rhi::resource::TextureLockArgs la{};
            la.texture = poolTex;
            la.arrayIndex = slice;
            la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
            const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
            ASSERT_NE(lr.data, nullptr);
            gp::memory::setMemory(lr.data, 0, static_cast<USize>(lr.stride) * static_cast<USize>(poolTex->getSizeY()));
            rhi->unlockTexture(cmdList, la);
        }
        const rhi::sync::TransitionInfo toUav(
            poolTex, rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toUav, 1u));
    }

    // Dispatch `VsmRasterShadow.hlsl` ONLY for dirty physical pages into the static slice (`kVsmPhysicalSliceStatic`).
    cmdList.setComputePipelineState(rasterPipe.get());
    for (USize d = 0u; d < dirtyFrame1.size(); ++d)
    {
        VsmRasterShadowParams rp{};
        gp::memory::copyMemory(rp.lightViewProj, sunProj.viewProj, sizeof(rp.lightViewProj));
        rp.rasterParams[0] = dirtyFrame1[d].physicalPageIndex;
        rp.rasterParams[1] = dirtyFrame1[d].pageX;
        rp.rasterParams[2] = dirtyFrame1[d].pageY;
        rp.rasterParams[3] = 0u;
        rp.poolParams[0] = pool.getAtlasPagesX();
        rp.poolParams[1] = kVsmPhysicalSliceStatic;

        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(rp)), &rp);
        sp.setShaderResourceViewParameter(1u, posSrv.get());
        sp.setShaderResourceViewParameter(2u, meshletSrv.get());
        sp.setShaderResourceViewParameter(3u, mVertSrv.get());
        sp.setShaderResourceViewParameter(4u, mTriSrv.get());
        sp.setUAVParameter(5u, physPoolUav.get());
        cmdList.setBatchedShaderParameters(rasterCS.get(), sp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
    }

    const rhi::sync::TransitionInfo depthToRead(
        poolTex, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&depthToRead, 1u));
    cmdList.blockUntilGPUIdle(true);

    // Verify crisp Reverse-Z micropolygon shadow depth written into the static slice, and 0 writes to dynamic slice.
    UInt32 staticOccluderTexels = 0u;
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = poolTex;
        la.arrayIndex = kVsmPhysicalSliceStatic;
        la.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        for (UInt32 y = 0u; y < poolTex->getSizeY(); ++y)
        {
            const UInt32* const row =
                reinterpret_cast<const UInt32*>(static_cast<const UInt8*>(lr.data) + static_cast<USize>(y) * lr.stride);
            for (UInt32 x = 0u; x < poolTex->getSizeX(); ++x)
            {
                if (row[x] != 0u)
                {
                    const Float32 z = std::bit_cast<Float32>(row[x]);
                    EXPECT_GT(z, 0.5f);   // Caster at y = +2.0 is closer to overhead sun than y = 0 (z = 0.5).
                    EXPECT_LE(z, 1.0f);
                    ++staticOccluderTexels;
                }
            }
        }
        rhi->unlockTexture(cmdList, la);
    }
    EXPECT_GT(staticOccluderTexels, 1000u);

    UInt32 dynamicNonZeroTexels = 0u;
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = poolTex;
        la.arrayIndex = kVsmPhysicalSliceDynamic;
        la.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        for (UInt32 y = 0u; y < poolTex->getSizeY(); ++y)
        {
            const UInt32* const row =
                reinterpret_cast<const UInt32*>(static_cast<const UInt8*>(lr.data) + static_cast<USize>(y) * lr.stride);
            for (UInt32 x = 0u; x < poolTex->getSizeX(); ++x)
            {
                if (row[x] != 0u)
                {
                    ++dynamicNonZeroTexels;
                }
            }
        }
        rhi->unlockTexture(cmdList, la);
    }
    EXPECT_EQ(dynamicNonZeroTexels, 0u);

    // Commit Frame 1 dirty pages -> Frame 2 (camera & sun still) must yield 0 dirty pages / 0 shadow dispatches.
    pool.commitDirtyPagesRendered();
    pool.beginFrame(2u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(gpuMarkedPages.data(), gpuMarkedPages.size()));
    EXPECT_EQ(pool.getDirtyPages().size(), 0u);
    EXPECT_EQ(pool.getStats().cachedHitsThisFrame, gpuMarkedPages.size());

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(VSMTest, PageMarkingDerivativeSelectionAndVisPacking)
{
    // Level 0 texel world size for baseHalfExtent = 8.0 is 16.0 / 16384 = 0.0009765625 m.
    constexpr Float32 kBaseExtent = 8.0f;
    constexpr Float32 kTexel0 = (2.0f * kBaseExtent) / static_cast<Float32>(kVsmVirtualResolution);

    EXPECT_EQ(selectVsmClipmapLevelFromFootprint(kTexel0 * 0.5f, kBaseExtent, 4u), 0u);
    EXPECT_EQ(selectVsmClipmapLevelFromFootprint(kTexel0 * 1.0f, kBaseExtent, 4u), 0u);
    EXPECT_EQ(selectVsmClipmapLevelFromFootprint(kTexel0 * 2.1f, kBaseExtent, 4u), 1u);
    EXPECT_EQ(selectVsmClipmapLevelFromFootprint(kTexel0 * 4.1f, kBaseExtent, 4u), 2u);
    EXPECT_EQ(selectVsmClipmapLevelFromFootprint(kTexel0 * 8.1f, kBaseExtent, 4u), 3u);
    EXPECT_EQ(selectVsmClipmapLevelFromFootprint(kTexel0 * 64.0f, kBaseExtent, 4u), 3u);
    EXPECT_EQ(selectVsmClipmapLevelFromFootprint(kTexel0 * 64.0f, kBaseExtent, 1u), 0u);

    EXPECT_FALSE(isVsmMarkedPageVisValid(0u));
    const UInt32 packed = packVsmMarkedPageVis(5u, 3u, 127u, 64u);
    EXPECT_TRUE(isVsmMarkedPageVisValid(packed));
    EXPECT_EQ(unpackVsmMarkedPageVsmId(packed), 5u);
    EXPECT_EQ(unpackVsmMarkedPageLevel(packed), 3u);
    EXPECT_EQ(unpackVsmMarkedPageX(packed), 127u);
    EXPECT_EQ(unpackVsmMarkedPageY(packed), 64u);

    const Float32 camPos[3] = { 1.0f, 2.0f, 3.0f };
    const VsmMarkPagesParams params =
        makeVsmMarkPagesParams(math::Matrix4x4F::identity(), camPos, 0.1f, 1280u, 720u, 4u, 6u);
    EXPECT_FLOAT_EQ(params.cameraPos[0], 1.0f);
    EXPECT_FLOAT_EQ(params.cameraPos[1], 2.0f);
    EXPECT_FLOAT_EQ(params.cameraPos[2], 3.0f);
    EXPECT_FLOAT_EQ(params.cameraPos[3], 0.5f);   // Clamped to >= 0.5.
    EXPECT_EQ(params.markParams[0], 1280u);
    EXPECT_EQ(params.markParams[1], 720u);
    EXPECT_EQ(params.markParams[2], 4u);
    EXPECT_EQ(params.markParams[3], 6u);
}

TEST(VSMTest, GpuPageMarkingSelectsClipmapLevelFromScreenSpaceDerivativeOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef markCS = rhi->createComputeShader(
        compileTestShader(
            "shadows/vsm/VsmMarkPages.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(markCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef markPipe = rhi->createComputePipelineState(markCS.get());
    ASSERT_TRUE(markPipe.isValid());

    constexpr UInt32 kClipmapCount = 4u;
    constexpr UInt32 kDepthExtent = 64u;
    constexpr Float32 kBaseExtent = 4.0f;

    VsmPoolDesc poolDesc{};
    poolDesc.maxVirtualMaps = kClipmapCount;
    poolDesc.maxPhysicalPages = 32u;
    poolDesc.enableStaticCache = true;
    poolDesc.allocateGpuBuffers = true;
    VsmPhysicalPagePool pool(poolDesc);
    ASSERT_TRUE(pool.isValid());

    const math::Vector3F sunDir{ 0.0f, 1.0f, 0.0f };
    const math::Vector3F camPos{ 0.0f, 2.0f, 0.0f };
    VsmProjectionData projections[kClipmapCount]{};
    for (UInt32 l = 0u; l < kClipmapCount; ++l)
    {
        projections[l] = buildDirectionalClipmapProjection(sunDir, camPos, l, kBaseExtent, l);
        ASSERT_TRUE(pool.setVirtualMapProjection(l, projections[l]));
    }
    ASSERT_TRUE(pool.syncPageTableToGpu());

    // Perspective Reverse-Z camera at (0, 2, 0) looking along +Z.
    const math::Matrix4x4F view =
        math::Matrix4x4F::lookAtLH(camPos, math::Vector3F{ 0.0f, 2.0f, 1.0f }, math::Vector3F{ 0.0f, 1.0f, 0.0f });
    const math::Matrix4x4F proj = math::Matrix4x4F::perspectiveInfiniteReverseZLH(1.04719755f, 1.0f, 0.1f);
    const math::Matrix4x4F invViewProj = (proj * view).inversed();

    // 64x64 depth buffer with 3 bands:
    //   y in [0..15]  : sky (depth = 0.0 -> unmarked)
    //   y in [16..39] : near surface at z = 0.2 m (depth = 0.1 / 0.2 = 0.5 -> small footprint -> fine clipmap)
    //   y in [40..63] : far surface at z = 2.0 m (depth = 0.1 / 2.0 = 0.05 -> 10x larger footprint -> coarser clipmap)
    const rhi::resource::TextureRef depthTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VsmDerivDepth",
            static_cast<Int32>(kDepthExtent),
            static_cast<Int32>(kDepthExtent),
            rhi::PixelFormat::R32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(depthTex.isValid());
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = depthTex.get();
        la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        for (UInt32 y = 0u; y < kDepthExtent; ++y)
        {
            Float32* const row =
                reinterpret_cast<Float32*>(static_cast<UInt8*>(lr.data) + static_cast<USize>(y) * lr.stride);
            const Float32 d = (y < 16u) ? 0.0f : ((y < 40u) ? 0.5f : 0.05f);
            for (UInt32 x = 0u; x < kDepthExtent; ++x)
            {
                row[x] = d;
            }
        }
        rhi->unlockTexture(cmdList, la);
        const rhi::sync::TransitionInfo tr(
            depthTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }

    const rhi::resource::BufferRef projBuf = createVsmTestBuffer(
        "VsmDerivProj",
        kClipmapCount * static_cast<UInt32>(sizeof(VsmProjectionData)),
        sizeof(VsmProjectionData),
        projections,
        rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
            rhi::resource::BufferUsageFlags::ShaderResource,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::view::ShaderResourceViewRef projSrv = rhi->createShaderResourceView(
        cmdList,
        projBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(VsmProjectionData))
            .setNumElements(kClipmapCount)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef pageTableUav = rhi->createUnorderedAccessView(
        cmdList,
        pool.getPageTableBuffer(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(UInt32))
            .setNumElements(kClipmapCount * kVsmPagesPerMap)
            .asViewDesc()
    );
    const rhi::resource::TextureRef markedVisTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VsmDerivMarkedVis",
            static_cast<Int32>(kDepthExtent),
            static_cast<Int32>(kDepthExtent),
            rhi::PixelFormat::R32_UInt
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    const rhi::view::UnorderedAccessViewRef markedVisUav = rhi->createUnorderedAccessView(
        cmdList,
        markedVisTex.get(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setFormat(rhi::PixelFormat::R32_UInt)
            .setMipLevel(0u)
            .asViewDesc()
    );
    const rhi::resource::BufferRef markStatsBuf = createVsmTestBuffer(
        "VsmDerivMarkStats",
        sizeof(VsmMarkStats),
        sizeof(UInt32),
        nullptr,
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
            rhi::resource::BufferUsageFlags::ShaderResource,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::view::UnorderedAccessViewRef markStatsUav = rhi->createUnorderedAccessView(
        cmdList,
        markStatsBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(UInt32))
            .setNumElements(sizeof(VsmMarkStats) / sizeof(UInt32))
            .asViewDesc()
    );

    const Float32 camArr[3] = { camPos.x, camPos.y, camPos.z };
    const VsmMarkPagesParams markParams = makeVsmMarkPagesParams(
        invViewProj, camArr, kBaseExtent, kDepthExtent, kDepthExtent, kClipmapCount, kClipmapCount
    );

    cmdList.setComputePipelineState(markPipe.get());
    {
        rhi::shader::BatchedShaderParameters& mp = cmdList.getScratchShaderParameters();
        mp.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(markParams)), &markParams);
        mp.setShaderTexture(1u, depthTex.get());
        mp.setShaderResourceViewParameter(2u, projSrv.get());
        mp.setUAVParameter(3u, pageTableUav.get());
        mp.setUAVParameter(4u, markedVisUav.get());
        mp.setUAVParameter(5u, markStatsUav.get());
        cmdList.setBatchedShaderParameters(markCS.get(), mp);
        cmdList.dispatchComputeShader(kDepthExtent / 8u, kDepthExtent / 8u, 1u);
    }

    const rhi::sync::TransitionInfo toRead[2] = {
        rhi::sync::TransitionInfo(
            markedVisTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            markStatsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toRead, 2u));
    cmdList.blockUntilGPUIdle(true);

    // Verify stats.
    VsmMarkStats stats{};
    {
        void* const ptr =
            cmdList.lockBuffer(markStatsBuf.get(), 0u, sizeof(VsmMarkStats), rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(&stats, ptr, sizeof(VsmMarkStats));
        cmdList.unlockBuffer(markStatsBuf.get());
    }
    EXPECT_GT(stats.uniquePagesMarked, 0u);
    EXPECT_EQ(stats.pixelsMarked, kDepthExtent * (kDepthExtent - 16u));

    // Verify visualization texture: sky unmarked, near band finer clipmap than far band.
    UInt32 skyMarked = 0u;
    UInt32 nearLevel = 0xFFFFFFFFu;
    UInt32 farLevel = 0u;
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = markedVisTex.get();
        la.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        for (UInt32 y = 0u; y < kDepthExtent; ++y)
        {
            const UInt32* const row =
                reinterpret_cast<const UInt32*>(static_cast<const UInt8*>(lr.data) + static_cast<USize>(y) * lr.stride);
            for (UInt32 x = 0u; x < kDepthExtent; ++x)
            {
                if (y < 16u)
                {
                    if (row[x] != 0u)
                    {
                        ++skyMarked;
                    }
                }
                else if (y == 28u && x == 32u)
                {
                    ASSERT_TRUE(isVsmMarkedPageVisValid(row[x]));
                    nearLevel = unpackVsmMarkedPageLevel(row[x]);
                }
                else if (y == 52u && x == 32u)
                {
                    ASSERT_TRUE(isVsmMarkedPageVisValid(row[x]));
                    farLevel = unpackVsmMarkedPageLevel(row[x]);
                }
            }
        }
        rhi->unlockTexture(cmdList, la);
    }
    EXPECT_EQ(skyMarked, 0u);
    EXPECT_LT(nearLevel, farLevel);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(VSMTest, CameraMotionInvalidatesOnlyEdgePages)
{
    VsmPoolDesc desc{};
    desc.maxVirtualMaps = 4u;
    desc.maxPhysicalPages = 64u;
    desc.allocateGpuBuffers = false;

    VsmPhysicalPagePool pool(desc);
    ASSERT_TRUE(pool.isValid());

    const math::Vector3F sunDir{ 0.3f, 0.9f, 0.2f };
    const math::Vector3F lightDir = sunDir / sunDir.length();
    const math::Vector3F worldUp{ 0.0f, 1.0f, 0.0f };
    const math::Matrix4x4F lightView = math::Matrix4x4F::lookAtLH(math::Vector3F{ 0.0f }, lightDir, worldUp);
    const math::Vector3F lightRight = lightView.transposed().transformDirection(math::Vector3F{ 1.0f, 0.0f, 0.0f });
    const math::Vector3F lightUp = lightView.transposed().transformDirection(math::Vector3F{ 0.0f, 1.0f, 0.0f });

    constexpr Float32 kBaseExtent = 16.0f;
    constexpr Float32 kPageWorldSize = (2.0f * kBaseExtent) / static_cast<Float32>(kVsmPageTableDim);

    VsmClipmapLevelState levelState{};
    // Start inside the interior of a page cell (away from exact integer `floor()` boundaries) so
    // architecture-dependent FMA rounding (e.g., ARM64 NEON `fmadd`) cannot straddle a page edge on +1-page shifts.
    const math::Vector3F camPos0 =
        math::Vector3F{ 0.0f, 2.0f, 0.0f } + lightRight * (kPageWorldSize * 0.25f) + lightUp * (kPageWorldSize * 0.25f);
    const VsmClipmapUpdateResult initUpdate =
        updateDirectionalClipmapLevel(sunDir, camPos0, 0u, kBaseExtent, 0u, levelState);
    EXPECT_TRUE(initUpdate.requiresFullInvalidation);
    ASSERT_TRUE(pool.setVirtualMapProjection(0u, initUpdate.projection));

    // Request a 4x4 interior block (`[60..63] x [60..63]`) + one far-left boundary page `(0, 60)` to test free-list
    // reclamation when it scrolls off the window.
    gp::Vector<VsmPageCoord> windowPages;
    for (UInt16 py = 60u; py < 64u; ++py)
    {
        for (UInt16 px = 60u; px < 64u; ++px)
        {
            windowPages.pushBack(VsmPageCoord{ 0u, px, py });
        }
    }
    gp::Vector<VsmPageCoord> frame1Pages = windowPages;
    frame1Pages.pushBack(VsmPageCoord{ 0u, 0u, 60u });

    // Frame 1: cold cache -> all 17 pages allocate and rasterize.
    pool.beginFrame(1u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(frame1Pages.data(), frame1Pages.size()));
    EXPECT_EQ(pool.getDirtyPages().size(), 17u);
    EXPECT_EQ(pool.getStats().allocatedPhysicalPages, 17u);
    pool.commitDirtyPagesRendered();

    // Frame 2: sub-page camera nudge -> 0 scroll delta, 0 dirty pages, 16/16 cache hits.
    const math::Vector3F camPosNudge = camPos0 + lightRight * (kPageWorldSize * 0.25f);
    const VsmClipmapUpdateResult nudgeUpdate =
        updateDirectionalClipmapLevel(sunDir, camPosNudge, 0u, kBaseExtent, 0u, levelState);
    EXPECT_FALSE(nudgeUpdate.requiresFullInvalidation);
    EXPECT_EQ(nudgeUpdate.deltaPageX, 0);
    EXPECT_EQ(nudgeUpdate.deltaPageY, 0);
    pool.beginFrame(2u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(windowPages.data(), windowPages.size()));
    EXPECT_EQ(pool.getDirtyPages().size(), 0u);
    EXPECT_EQ(pool.getStats().cachedHitsThisFrame, 16u);

    // Frame 3: move camera by +1 page along lightRight -> only the 4 newly exposed edge pages (`px == 63`) are dirty;
    // the 12 overlapping interior pages hit cache, and `(0, 60)` scrolls off and returns to the free list.
    const math::Vector3F camPosScrollX = camPos0 + lightRight * kPageWorldSize;
    const VsmClipmapUpdateResult scrollX =
        updateDirectionalClipmapLevel(sunDir, camPosScrollX, 0u, kBaseExtent, 0u, levelState);
    EXPECT_FALSE(scrollX.requiresFullInvalidation);
    EXPECT_EQ(scrollX.deltaPageX, 1);
    EXPECT_EQ(scrollX.deltaPageY, 0);

    // Verify a fixed world point shifts by `(-deltaPageX, +deltaPageY)` with identical Reverse-Z depth.
    const auto projectPoint = [](const VsmProjectionData& proj, const math::Vector3F& p) -> math::Vector3F
    {
        const Float32(&m)[16] = proj.viewProj;
        const Float32 cx = m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12];
        const Float32 cy = m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13];
        const Float32 cz = m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14];
        const Float32 cw = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        const Float32 invW = 1.0f / cw;
        return math::Vector3F{ (cx * invW) * 0.5f + 0.5f, 0.5f - (cy * invW) * 0.5f, cz * invW };
    };
    const math::Vector3F probeWorld{ 0.5f, 1.5f, -0.5f };
    const math::Vector3F uvdBefore = projectPoint(initUpdate.projection, probeWorld);
    const math::Vector3F uvdAfter = projectPoint(scrollX.projection, probeWorld);
    EXPECT_NEAR((uvdAfter.x - uvdBefore.x) * static_cast<Float32>(kVsmPageTableDim), -1.0f, 1e-4f);
    EXPECT_NEAR((uvdAfter.y - uvdBefore.y) * static_cast<Float32>(kVsmPageTableDim), 0.0f, 1e-4f);
    EXPECT_NEAR(uvdAfter.z, uvdBefore.z, 1e-5f);

    const UInt32 freeBeforeScroll = pool.getStats().freePhysicalPages;
    ASSERT_TRUE(pool.scrollVirtualMapPages(0u, scrollX.projection, scrollX.deltaPageX, scrollX.deltaPageY));
    // Boundary page `(0, 60)` scrolled off `newX = -1`, reclaiming 1 physical slot to the free list.
    EXPECT_EQ(pool.getStats().freePhysicalPages, freeBeforeScroll + 1u);

    pool.beginFrame(3u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(windowPages.data(), windowPages.size()));
    EXPECT_EQ(pool.getStats().cachedHitsThisFrame, 12u);
    ASSERT_EQ(pool.getDirtyPages().size(), 4u);
    for (USize i = 0u; i < pool.getDirtyPages().size(); ++i)
    {
        EXPECT_EQ(pool.getDirtyPages()[i].pageX, 63u);
    }
    pool.commitDirtyPagesRendered();

    // Frame 4: move camera by +1 page along lightUp -> only the 4 newly exposed top edge pages (`py == 60`) are dirty.
    const math::Vector3F camPosScrollY = camPosScrollX + lightUp * kPageWorldSize;
    const VsmClipmapUpdateResult scrollY =
        updateDirectionalClipmapLevel(sunDir, camPosScrollY, 0u, kBaseExtent, 0u, levelState);
    EXPECT_FALSE(scrollY.requiresFullInvalidation);
    EXPECT_EQ(scrollY.deltaPageX, 0);
    EXPECT_EQ(scrollY.deltaPageY, 1);
    ASSERT_TRUE(pool.scrollVirtualMapPages(0u, scrollY.projection, scrollY.deltaPageX, scrollY.deltaPageY));

    pool.beginFrame(4u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(windowPages.data(), windowPages.size()));
    EXPECT_EQ(pool.getStats().cachedHitsThisFrame, 12u);
    ASSERT_EQ(pool.getDirtyPages().size(), 4u);
    for (USize i = 0u; i < pool.getDirtyPages().size(); ++i)
    {
        EXPECT_EQ(pool.getDirtyPages()[i].pageY, 60u);
    }
}

TEST(VSMTest, SpotAndPointLightProjectionsAndSceneAssignment)
{
    const auto projectPoint = [](const VsmProjectionData& proj, const math::Vector3F& p) -> math::Vector3F
    {
        const Float32(&m)[16] = proj.viewProj;
        const Float32 cx = m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12];
        const Float32 cy = m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13];
        const Float32 cz = m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14];
        const Float32 cw = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        const Float32 invW = 1.0f / cw;
        return math::Vector3F{ (cx * invW) * 0.5f + 0.5f, 0.5f - (cy * invW) * 0.5f, cz * invW };
    };

    // 1. Spot light: 1 virtual map, Reverse-Z depth decreases with distance.
    GpuLight spot{};
    spot.type = GpuLightType::Spot;
    spot.position[0] = 2.0f;
    spot.position[1] = 5.0f;
    spot.position[2] = -3.0f;
    spot.direction[0] = 0.0f;
    spot.direction[1] = -1.0f;
    spot.direction[2] = 0.0f;
    spot.range = 12.0f;
    spot.spotCosOuter = 0.8660254f;   // 30 deg half-angle (60 deg full cone).

    const VsmProjectionData spotProj = buildSpotLightVsmProjection(spot, 7u, 4u);
    EXPECT_EQ(spotProj.lightType, VsmLightType::Spot);
    EXPECT_EQ(spotProj.lightId, 7u);
    EXPECT_EQ(spotProj.pageTableOffset, 4u * kVsmPagesPerMap);

    const math::Vector3F spotNear = projectPoint(spotProj, math::Vector3F{ 2.0f, 3.0f, -3.0f });
    const math::Vector3F spotFar = projectPoint(spotProj, math::Vector3F{ 2.0f, -1.0f, -3.0f });
    EXPECT_NEAR(spotNear.x, 0.5f, 1e-4f);
    EXPECT_NEAR(spotNear.y, 0.5f, 1e-4f);
    EXPECT_GT(spotNear.z, spotFar.z);
    EXPECT_GT(spotFar.z, 0.0f);
    EXPECT_LT(spotNear.z, 1.0f);

    // 2. Point light: 6 cubemap faces (`+X, -X, +Y, -Y, +Z, -Z`), each centering its own axis.
    GpuLight point{};
    point.type = GpuLightType::Point;
    point.position[0] = -1.0f;
    point.position[1] = 3.0f;
    point.position[2] = 4.0f;
    point.range = 10.0f;

    const math::Vector3F faceOffsets[kVsmPointLightFaceCount] = {
        {  2.0f,  0.0f,  0.0f },
        { -2.0f,  0.0f,  0.0f },
        {  0.0f,  2.0f,  0.0f },
        {  0.0f, -2.0f,  0.0f },
        {  0.0f,  0.0f,  2.0f },
        {  0.0f,  0.0f, -2.0f },
    };
    for (UInt32 f = 0u; f < kVsmPointLightFaceCount; ++f)
    {
        const VsmProjectionData faceProj = buildPointLightFaceVsmProjection(point, f, 9u, 5u + f);
        EXPECT_EQ(faceProj.lightType, VsmLightType::PointFace);
        EXPECT_EQ(faceProj.clipmapLevel, f);
        EXPECT_EQ(faceProj.lightId, 9u);
        const math::Vector3F target{
            point.position[0] + faceOffsets[f].x,
            point.position[1] + faceOffsets[f].y,
            point.position[2] + faceOffsets[f].z,
        };
        const math::Vector3F uvd = projectPoint(faceProj, target);
        EXPECT_NEAR(uvd.x, 0.5f, 1e-4f) << "face " << f;
        EXPECT_NEAR(uvd.y, 0.5f, 1e-4f) << "face " << f;
        EXPECT_GT(uvd.z, 0.0f) << "face " << f;
        EXPECT_LT(uvd.z, 1.0f) << "face " << f;
    }

    // 3. Scene light assignment: 4 directional clipmaps + 2 spot lights + 1 point light (6 faces) = 12 VSMs.
    GpuLight lights[4]{};
    lights[0].type = GpuLightType::Directional;
    lights[1] = spot;
    lights[2] = spot;
    lights[2].position[0] = -4.0f;
    lights[3] = point;

    VsmPoolDesc poolDesc{};
    poolDesc.maxVirtualMaps = 16u;
    poolDesc.maxPhysicalPages = 32u;
    poolDesc.allocateGpuBuffers = false;
    VsmPhysicalPagePool pool(poolDesc);
    ASSERT_TRUE(pool.isValid());

    VsmClipmapLevelState states[4]{};
    const VsmSceneLightAssignment assigned = updateVsmSceneLights(
        pool,
        math::Vector3F{ 0.3f, 0.9f, 0.2f },
        math::Vector3F{ 0.0f, 1.0f, 0.0f },
        8.0f,
        4u,
        states,
        gp::ConstVectorView<GpuLight>(lights, 4u)
    );
    EXPECT_EQ(assigned.clipmapCount, 4u);
    EXPECT_EQ(assigned.spotVsmCount, 2u);
    EXPECT_EQ(assigned.pointFaceVsmCount, 6u);
    EXPECT_EQ(assigned.totalVsmCount, 12u);
    EXPECT_EQ(pool.getStats().virtualMapCount, 12u);
}

TEST(VSMTest, DirtyPagePackedViewZoomsPageToFullNdcAndFeedsMultiViewVg)
{
    VsmClipmapLevelState state{};
    const math::Vector3F sunDir{ 0.0f, 1.0f, 0.0f };
    const math::Vector3F camPos{ 0.0f, 0.0f, 0.0f };
    constexpr Float32 kBaseExtent = 16.0f;
    const VsmClipmapUpdateResult update = updateDirectionalClipmapLevel(sunDir, camPos, 0u, kBaseExtent, 0u, state);

    // Page `(63, 64)`: verify that a world point projecting to the center of `(63, 64)` in the full 16K VSM maps
    // to exact NDC `(0, 0)` in `makeVsmPageViewProjection(..., 63, 64)` with identical Reverse-Z depth.
    constexpr UInt32 kPageX = 63u;
    constexpr UInt32 kPageY = 64u;
    const math::Matrix4x4F pageVP = makeVsmPageViewProjection(update.projection, kPageX, kPageY);
    const math::Matrix4x4F invPageVP = pageVP.inversed();

    // Unproject NDC `(0, 0, 0.5)` from page space back to world space, then project into the full 16K VSM.
    const math::Vector4<Float32> worldH = invPageVP * math::Vector4<Float32>{ 0.0f, 0.0f, 0.5f, 1.0f };
    const math::Vector3F worldCenter{ worldH.x / worldH.w, worldH.y / worldH.w, worldH.z / worldH.w };

    const Float32(&m)[16] = update.projection.viewProj;
    const Float32 cx = m[0] * worldCenter.x + m[4] * worldCenter.y + m[8] * worldCenter.z + m[12];
    const Float32 cy = m[1] * worldCenter.x + m[5] * worldCenter.y + m[9] * worldCenter.z + m[13];
    const Float32 cz = m[2] * worldCenter.x + m[6] * worldCenter.y + m[10] * worldCenter.z + m[14];
    const Float32 cw = m[3] * worldCenter.x + m[7] * worldCenter.y + m[11] * worldCenter.z + m[15];
    const Float32 u = (cx / cw) * 0.5f + 0.5f;
    const Float32 v = 0.5f - (cy / cw) * 0.5f;

    EXPECT_NEAR(u * static_cast<Float32>(kVsmPageTableDim), static_cast<Float32>(kPageX) + 0.5f, 1e-3f);
    EXPECT_NEAR(v * static_cast<Float32>(kVsmPageTableDim), static_cast<Float32>(kPageY) + 0.5f, 1e-3f);
    EXPECT_NEAR(cz / cw, 0.5f, 1e-4f);

    // Pack 3 dirty pages into multi-view VG `PackedView` records.
    const VsmDirtyPageRecord dirty[3] = {
        { 0u, 0u, 63u, 64u },
        { 0u, 1u, 64u, 64u },
        { 0u, 2u, 64u, 63u },
    };
    gp::Vector<rendercore::PackedView> views;
    const UInt32 count = buildVsmDirtyPagePackedViews(
        gp::ConstVectorView<VsmProjectionData>(&update.projection, 1u),
        gp::ConstVectorView<VsmDirtyPageRecord>(dirty, 3u),
        1.0f,
        true,
        views
    );
    ASSERT_EQ(count, 3u);
    ASSERT_EQ(views.size(), 3u);
    for (UInt32 i = 0u; i < count; ++i)
    {
        EXPECT_FLOAT_EQ(views[i].viewportSize[0], static_cast<Float32>(kVsmPageSize));
        EXPECT_FLOAT_EQ(views[i].viewportSize[1], static_cast<Float32>(kVsmPageSize));
        EXPECT_NE(views[i].viewFlags & rendercore::kPackedViewFlagSwRaster, 0u);
        EXPECT_EQ(views[i].hzbIndex, rendercore::kPackedViewNoHzb);
    }

    // Per-page HZB index enables `ClusterCullFlags::HZB`.
    const rendercore::PackedView hzbView = makeVsmDirtyPagePackedView(update.projection, dirty[0], 1.0f, true, 0u);
    EXPECT_EQ(hzbView.hzbIndex, 0u);
    EXPECT_NE(hzbView.cullFlags & static_cast<UInt32>(ClusterCullFlags::HZB), 0u);
}

TEST(VSMTest, GpuHwAndSwPageRasterWithPerPageHzbAndVgShadowsNoCsmOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::VertexShaderRef hwVS = rhi->createVertexShader(
        compileTestShader(
            "shadows/vsm/VsmPageRasterHw.hlsl",
            "mainVS",
            rhi::shader::ShaderFrequency::Vertex,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::PixelShaderRef hwPS = rhi->createPixelShader(
        compileTestShader(
            "shadows/vsm/VsmPageRasterHw.hlsl",
            "mainPS",
            rhi::shader::ShaderFrequency::Pixel,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef swCS = rhi->createComputeShader(
        compileTestShader(
            "shadows/vsm/VsmRasterShadow.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef hzbCS = rhi->createComputeShader(
        compileTestShader(
            "shadows/vsm/VsmPageHzb.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute, shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(hwVS.isValid() && hwPS.isValid() && swCS.isValid() && hzbCS.isValid());

    const rhi::pipeline::ComputePipelineStateRef swPipe = rhi->createComputePipelineState(swCS.get());
    const rhi::pipeline::ComputePipelineStateRef hzbPipe = rhi->createComputePipelineState(hzbCS.get());
    ASSERT_TRUE(swPipe.isValid() && hzbPipe.isValid());

    // Build HW graphics pipeline for `VsmPageRasterHw.hlsl` targeting a 128x128 D32_Float scratch depth buffer.
    const rhi::pipeline::BlendStateRef blendState = rhi->createBlendState(rhi::pipeline::BlendStateDesc{});
    const rhi::pipeline::RasterizerStateRef rastState = rhi->createRasterizerState(
        rhi::pipeline::RasterizerStateDesc(
            rhi::pipeline::RasterizerFillMode::Solid, rhi::pipeline::RasterizerCullMode::None, false
        )
    );
    const rhi::pipeline::DepthStencilStateRef dsState = rhi->createDepthStencilState(
        rhi::pipeline::DepthStencilStateDesc(true, rhi::pipeline::CompareFunction::DepthNearOrEqual)
    );

    rhi::pipeline::GraphicsPipelineStateInitializer psoInit{};
    psoInit.blendState = blendState.get();
    psoInit.rasterizerState = rastState.get();
    psoInit.depthStencilState = dsState.get();
    psoInit.primitiveType = rhi::pipeline::PrimitiveType::TriangleList;
    psoInit.renderTargetsEnabled = 0u;
    psoInit.depthStencilTargetFormat = rhi::PixelFormat::D32_Float;
    psoInit.depthStencilTargetFlag = rhi::resource::TextureCreateFlags::DepthStencilTargetable;
    psoInit.depthTargetLoadAction = rhi::command::RenderTargetLoadAction::Clear;
    psoInit.depthTargetStoreAction = rhi::command::RenderTargetStoreAction::Store;
    psoInit.depthStencilAccess = rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;
    psoInit.boundShaderState.setVertexShader(hwVS.get());
    psoInit.boundShaderState.setPixelShader(hwPS.get());
    const rhi::pipeline::GraphicsPipelineStateRef hwPipe = rhi->createGraphicsPipelineState(psoInit);
    ASSERT_TRUE(hwPipe.isValid());

    // 1. VSM pool (no CSM!): 1 directional clipmap, 16 physical pages in a 2-slice Texture2DArray.
    VsmPoolDesc poolDesc{};
    poolDesc.maxVirtualMaps = 1u;
    poolDesc.maxPhysicalPages = 16u;
    poolDesc.enableStaticCache = true;
    poolDesc.allocateGpuBuffers = true;
    VsmPhysicalPagePool pool(poolDesc);
    ASSERT_TRUE(pool.isValid());
    rhi::resource::Texture* const poolTex = pool.getPhysicalPagePoolTexture();
    ASSERT_NE(poolTex, nullptr);

    VsmClipmapLevelState clipState{};
    const VsmClipmapUpdateResult clipUpdate = updateDirectionalClipmapLevel(
        math::Vector3F{ 0.0f, 1.0f, 0.0f }, math::Vector3F{ 0.0f }, 0u, 8.0f, 0u, clipState
    );
    ASSERT_TRUE(pool.setVirtualMapProjection(0u, clipUpdate.projection));

    // Allocate 1 dirty page `(64, 64)`.
    const VsmPageCoord pageCoord{ 0u, 64u, 64u };
    pool.beginFrame(1u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(&pageCoord, 1u));
    ASSERT_EQ(pool.getDirtyPages().size(), 1u);
    const VsmDirtyPageRecord dirtyPage = pool.getDirtyPages()[0];

    // Compute world-space corners of page `(64, 64)` from `invPageVP` so Cluster 0 (HW) fills the left half at
    // `z_ndc = 0.6` and Cluster 1 (SW) fills the right half at `z_ndc = 0.8`.
    const math::Matrix4x4F pageVP = makeVsmPageViewProjection(clipUpdate.projection, dirtyPage.pageX, dirtyPage.pageY);
    const math::Matrix4x4F invPageVP = pageVP.inversed();
    const auto unprojectPage = [&invPageVP](const Float32 nx, const Float32 ny, const Float32 nz) -> math::Vector3F
    {
        const math::Vector4<Float32> h = invPageVP * math::Vector4<Float32>{ nx, ny, nz, 1.0f };
        return math::Vector3F{ h.x / h.w, h.y / h.w, h.z / h.w };
    };

    gp::Vector<Float32> positions;
    gp::Vector<UInt32> mVerts;
    gp::Vector<UInt8> mTris;
    const auto appendQuad = [&](const Float32 x0, const Float32 x1, const Float32 zNdc) -> rendercore::Meshlet
    {
        const UInt32 baseVert = static_cast<UInt32>(positions.size() / 3u);
        const UInt32 baseMVert = static_cast<UInt32>(mVerts.size());
        const UInt32 baseMTri = static_cast<UInt32>(mTris.size());
        const math::Vector3F q[4] = {
            unprojectPage(x0, -1.0f, zNdc),
            unprojectPage(x1, -1.0f, zNdc),
            unprojectPage(x1, 1.0f, zNdc),
            unprojectPage(x0, 1.0f, zNdc),
        };
        for (UInt32 i = 0u; i < 4u; ++i)
        {
            positions.pushBack(q[i].x);
            positions.pushBack(q[i].y);
            positions.pushBack(q[i].z);
            mVerts.pushBack(baseVert + i);
        }
        const UInt8 idx[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
        for (UInt32 i = 0u; i < 6u; ++i)
        {
            mTris.pushBack(idx[i]);
        }
        while ((mTris.size() % 4u) != 0u)
        {
            mTris.pushBack(0u);
        }
        rendercore::Meshlet m{};
        m.vertexOffset = baseMVert;
        m.triangleOffset = baseMTri;
        m.vertexCount = 4u;
        m.triangleCount = 2u;
        m.flags = rendercore::MeshletFlags::LeafCluster;
        return m;
    };

    rendercore::Meshlet meshlets[2]{};
    meshlets[0] = appendQuad(-1.0f, 0.0f, 0.6f);   // HW cluster: left half, Reverse-Z depth 0.6.
    meshlets[1] = appendQuad(0.0f, 1.0f, 0.8f);    // SW cluster: right half, Reverse-Z depth 0.8.

    const rhi::resource::BufferUsageFlags rawSrvUsage = rhi::resource::BufferUsageFlags::Static |
                                                        rhi::resource::BufferUsageFlags::ByteAddressBuffer |
                                                        rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags structSrvUsage = rhi::resource::BufferUsageFlags::Static |
                                                           rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                           rhi::resource::BufferUsageFlags::ShaderResource;

    const rhi::resource::BufferRef posBuf = createVsmTestBuffer(
        "VsmHwSwPos",
        static_cast<UInt32>(positions.size() * 4u),
        4u,
        positions.data(),
        rawSrvUsage,
        rhi::sync::ResourceAccess::SRVGraphics | rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef meshletBuf = createVsmTestBuffer(
        "VsmHwSwMeshlets",
        sizeof(meshlets),
        sizeof(rendercore::Meshlet),
        meshlets,
        structSrvUsage,
        rhi::sync::ResourceAccess::SRVGraphics | rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef mVertBuf = createVsmTestBuffer(
        "VsmHwSwMVert",
        static_cast<UInt32>(mVerts.size() * 4u),
        4u,
        mVerts.data(),
        rawSrvUsage,
        rhi::sync::ResourceAccess::SRVGraphics | rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef mTriBuf = createVsmTestBuffer(
        "VsmHwSwMTri",
        static_cast<UInt32>(mTris.size()),
        4u,
        mTris.data(),
        rawSrvUsage,
        rhi::sync::ResourceAccess::SRVGraphics | rhi::sync::ResourceAccess::SRVCompute
    );

    const rhi::view::ViewDesc rawDesc =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    const rhi::view::ShaderResourceViewRef posSrv = rhi->createShaderResourceView(cmdList, posBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef meshletSrv = rhi->createShaderResourceView(
        cmdList,
        meshletBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(rendercore::Meshlet))
            .setNumElements(2u)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef mVertSrv = rhi->createShaderResourceView(cmdList, mVertBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef mTriSrv = rhi->createShaderResourceView(cmdList, mTriBuf.get(), rawDesc);

    const rhi::view::UnorderedAccessViewRef physPoolUav = rhi->createUnorderedAccessView(
        cmdList,
        poolTex,
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2DArray)
            .setFormat(rhi::PixelFormat::R32_UInt)
            .setMipLevel(0u)
            .setArrayRange(0u, static_cast<UInt16>(kVsmPhysicalSliceCountWithStatic))
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef physPoolSrv = rhi->createShaderResourceView(
        cmdList,
        poolTex,
        rhi::view::ViewDesc::createTextureSRV()
            .setDimension(rhi::resource::TextureDimension::Texture2DArray)
            .setFormat(rhi::PixelFormat::R32_UInt)
            .setMipRange(0u, 1u)
            .setArrayRange(0u, static_cast<UInt16>(kVsmPhysicalSliceCountWithStatic))
            .asViewDesc()
    );
    ASSERT_TRUE(physPoolUav.isValid() && physPoolSrv.isValid());

    // Clear physical page pool to 0 (Reverse-Z far).
    {
        const rhi::sync::TransitionInfo toCopy(
            poolTex, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopyDest
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopy, 1u));
        for (UInt32 slice = 0u; slice < kVsmPhysicalSliceCountWithStatic; ++slice)
        {
            rhi::resource::TextureLockArgs la{};
            la.texture = poolTex;
            la.arrayIndex = slice;
            la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
            const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
            ASSERT_NE(lr.data, nullptr);
            gp::memory::setMemory(lr.data, 0, static_cast<USize>(lr.stride) * static_cast<USize>(poolTex->getSizeY()));
            rhi->unlockTexture(cmdList, la);
        }
        const rhi::sync::TransitionInfo toGfxUav(
            poolTex, rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::UAVGraphics
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toGfxUav, 1u));
    }

    // 2. HW raster pass for Cluster 0 into `VSM.PhysicalPagePool` (static slice).
    const rhi::resource::TextureRef scratchDepth = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VsmHwScratchDepth",
            static_cast<Int32>(kVsmPageSize),
            static_cast<Int32>(kVsmPageSize),
            rhi::PixelFormat::D32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::DepthStencilTargetable)
            .setClearValue(rhi::resource::ClearValueBinding::kDepthFar)
            .setInitialState(rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite)
    );
    ASSERT_TRUE(scratchDepth.isValid());

    {
        rhi::command::RenderPassInfo rpInfo(
            scratchDepth.get(),
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "VsmHwPageRaster");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<Float32>(kVsmPageSize), static_cast<Float32>(kVsmPageSize), 1.0f
        );
        cmdList.setScissorRect(false, 0u, 0u, kVsmPageSize, kVsmPageSize);
        cmdList.setGraphicsPipelineState(hwPipe.get());

        VsmHwRasterParams hwParams{};
        rendercore::toGpuColumnMajor(pageVP, hwParams.pageViewProj);
        hwParams.pageParams[0] = dirtyPage.physicalPageIndex;
        hwParams.pageParams[1] = pool.getAtlasPagesX();
        hwParams.pageParams[2] = kVsmPhysicalSliceStatic;
        hwParams.pageParams[3] = 0u;

        rhi::shader::BatchedShaderParameters& vsParams = cmdList.getScratchShaderParameters();
        vsParams.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(hwParams)), &hwParams);
        vsParams.setShaderResourceViewParameter(1u, posSrv.get());
        vsParams.setShaderResourceViewParameter(2u, meshletSrv.get());
        vsParams.setShaderResourceViewParameter(3u, mVertSrv.get());
        vsParams.setShaderResourceViewParameter(4u, mTriSrv.get());
        cmdList.setBatchedShaderParameters(hwVS.get(), vsParams);

        rhi::shader::BatchedShaderParameters& psParams = cmdList.getScratchShaderParameters();
        psParams.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(hwParams)), &hwParams);
        psParams.setUAVParameter(1u, physPoolUav.get());
        cmdList.setBatchedShaderParameters(hwPS.get(), psParams);

        cmdList.drawPrimitive(0u, 2u, 1u);
        cmdList.endRenderPass();
    }

    // 3. SW compute raster pass for Cluster 1 into the exact same physical page (static slice).
    {
        const rhi::sync::TransitionInfo toComputeUav(
            poolTex, rhi::sync::ResourceAccess::UAVGraphics, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toComputeUav, 1u));

        cmdList.setComputePipelineState(swPipe.get());
        VsmRasterShadowParams swParams{};
        gp::memory::copyMemory(swParams.lightViewProj, clipUpdate.projection.viewProj, sizeof(swParams.lightViewProj));
        swParams.rasterParams[0] = dirtyPage.physicalPageIndex;
        swParams.rasterParams[1] = dirtyPage.pageX;
        swParams.rasterParams[2] = dirtyPage.pageY;
        swParams.rasterParams[3] = 1u;
        swParams.poolParams[0] = pool.getAtlasPagesX();
        swParams.poolParams[1] = kVsmPhysicalSliceStatic;

        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(swParams)), &swParams);
        sp.setShaderResourceViewParameter(1u, posSrv.get());
        sp.setShaderResourceViewParameter(2u, meshletSrv.get());
        sp.setShaderResourceViewParameter(3u, mVertSrv.get());
        sp.setShaderResourceViewParameter(4u, mTriSrv.get());
        sp.setUAVParameter(5u, physPoolUav.get());
        cmdList.setBatchedShaderParameters(swCS.get(), sp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
    }

    // 4. Build per-page 7-mip Reverse-Z `min`-depth HZB (`64x64 -> 1x1`) directly from `VSM.PhysicalPagePool`.
    const rhi::resource::TextureRef pageHzbTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VsmPageHzb",
            static_cast<Int32>(kVsmPageSize / 2u),
            static_cast<Int32>(kVsmPageSize / 2u),
            rhi::PixelFormat::R32_Float
        )
            .setNumMips(static_cast<UInt8>(kVsmPageHzbMipCount))
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    ASSERT_TRUE(pageHzbTex.isValid());

    rhi::view::UnorderedAccessViewRef hzbMipUavs[kVsmPageHzbMipCount]{};
    for (UInt32 mip = 0u; mip < kVsmPageHzbMipCount; ++mip)
    {
        hzbMipUavs[mip] = rhi->createUnorderedAccessView(
            cmdList,
            pageHzbTex.get(),
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture2D)
                .setFormat(rhi::PixelFormat::R32_Float)
                .setMipLevel(static_cast<UInt8>(mip))
                .asViewDesc()
        );
        ASSERT_TRUE(hzbMipUavs[mip].isValid());
    }

    {
        const rhi::sync::TransitionInfo toSrv(
            poolTex, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toSrv, 1u));

        cmdList.setComputePipelineState(hzbPipe.get());
        VsmPageHzbParams hzbParams{};
        hzbParams.physicalPageIndex = dirtyPage.physicalPageIndex;
        hzbParams.atlasPagesX = pool.getAtlasPagesX();
        hzbParams.sliceIndex = kVsmPhysicalSliceStatic;

        rhi::shader::BatchedShaderParameters& hp = cmdList.getScratchShaderParameters();
        hp.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(hzbParams)), &hzbParams);
        hp.setShaderResourceViewParameter(1u, physPoolSrv.get());
        for (UInt32 mip = 0u; mip < kVsmPageHzbMipCount; ++mip)
        {
            hp.setUAVParameter(2u + mip, hzbMipUavs[mip].get());
        }
        cmdList.setBatchedShaderParameters(hzbCS.get(), hp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
    }

    const rhi::sync::TransitionInfo toRead[2] = {
        rhi::sync::TransitionInfo(poolTex, rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::CopySrc),
        rhi::sync::TransitionInfo(
            pageHzbTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toRead, 2u));
    cmdList.blockUntilGPUIdle(true);

    // 5. Verify both HW (0.6) and SW (0.8) depths merged into the physical page, and shadow queries work with no CSM.
    UInt32 originX = 0u;
    UInt32 originY = 0u;
    ASSERT_TRUE(pool.getPhysicalPageTexelOrigin(dirtyPage.physicalPageIndex, originX, originY));

    UInt32 hwCount = 0u;
    UInt32 swCount = 0u;
    Float32 cpuMinDepth = 1.0f;
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = poolTex;
        la.arrayIndex = kVsmPhysicalSliceStatic;
        la.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        for (UInt32 py = 0u; py < kVsmPageSize; ++py)
        {
            const UInt32* const row = reinterpret_cast<const UInt32*>(
                static_cast<const UInt8*>(lr.data) + static_cast<USize>(originY + py) * lr.stride
            );
            for (UInt32 px = 0u; px < kVsmPageSize; ++px)
            {
                const Float32 z = std::bit_cast<Float32>(row[originX + px]);
                cpuMinDepth = gp::math::min(cpuMinDepth, z);
                if (z > 0.55f && z < 0.65f)
                {
                    ++hwCount;
                }
                else if (z > 0.75f && z < 0.85f)
                {
                    ++swCount;
                }
            }
        }
        rhi->unlockTexture(cmdList, la);
    }
    EXPECT_GT(hwCount, 6000u);
    EXPECT_GT(swCount, 6000u);
    EXPECT_NEAR(cpuMinDepth, 0.6f, 1e-3f);

    // 6. Verify per-page HZB Mip 6 (1x1) equals the global minimum Reverse-Z depth (`0.6`, occluding any behind-caster
    //    receiver with `z < 0.6` while leaving receivers with `z >= 0.6` lit!).
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = pageHzbTex.get();
        la.mipIndex = kVsmPageHzbMipCount - 1u;
        la.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        const Float32 hzbMin = *reinterpret_cast<const Float32*>(lr.data);
        EXPECT_NEAR(hzbMin, cpuMinDepth, 1e-5f);
        rhi->unlockTexture(cmdList, la);
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

namespace
{

/// @brief Minimal single-triangle mesh fixture for P4.5 `GpuScene` + VSM cache tests (CPU/NullRHI).
struct VsmCacheTestMesh final
{
    UInt8 positions[3u * 12u]{};
    UInt8 tangentFrames[3u * 8u]{};
    UInt8 uv0[3u * 4u]{};
    UInt32 indices32[3u]{ 0u, 1u, 2u };
    rendercore::MeshLod lod{};
    rendercore::MeshSection section{};
    MeshUploadDesc desc{};

    explicit VsmCacheTestMesh(const Float32 sphereRadius) noexcept
    {
        lod.vertexCount = 3u;
        lod.indexCount = 3u;
        lod.sectionCount = 1u;
        section.indexCount = 3u;
        desc.layout.vertexCount = 3u;
        desc.layout.indexCount = 3u;
        desc.layout.lodCount = 1u;
        desc.layout.sectionCount = 1u;
        desc.layout.indexFormat = rendercore::IndexFormat::UInt32;
        desc.layout.bounds.sphereRadius = sphereRadius;
        desc.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
        desc.sections = gp::ConstVectorView<rendercore::MeshSection>(&section, 1u);
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
            gp::ConstVectorView<UInt8>(positions, sizeof(positions));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
            gp::ConstVectorView<UInt8>(tangentFrames, sizeof(tangentFrames));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
            gp::ConstVectorView<UInt8>(uv0, sizeof(uv0));
        desc.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices32), sizeof(indices32));
    }
};

[[nodiscard]] GeometryPoolDesc makeVsmCacheTestPoolDesc() noexcept
{
    GeometryPoolDesc desc{};
    const UInt32 capacities[kGeometryArenaCount]{ 64u, 64u, 64u, 0u, 0u, 0u, 256u, 256u, 8u, 0u, 128u, 128u };
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
    {
        desc.capacities[i] = capacities[i];
    }
    desc.maxAllocations = 16u;
    return desc;
}

[[nodiscard]] VsmPageCoord
    projectWorldToVsmPage(const VsmProjectionData& proj, const math::Vector3F& p, const UInt32 vsmId) noexcept
{
    const Float32(&vp)[16] = proj.viewProj;
    const Float32 cx = vp[0] * p.x + vp[4] * p.y + vp[8] * p.z + vp[12];
    const Float32 cy = vp[1] * p.x + vp[5] * p.y + vp[9] * p.z + vp[13];
    const Float32 cw = vp[3] * p.x + vp[7] * p.y + vp[11] * p.z + vp[15];
    const Float32 invW = (gp::math::abs(cw) > 1e-6f) ? (1.0f / cw) : 1.0f;
    const Float32 u = (cx * invW) * 0.5f + 0.5f;
    const Float32 v = 0.5f - (cy * invW) * 0.5f;
    const UInt16 px = static_cast<UInt16>(gp::math::clamp(gp::math::floor(u * kVsmPageTableDim), 0.0f, 127.0f));
    const UInt16 py = static_cast<UInt16>(gp::math::clamp(gp::math::floor(v * kVsmPageTableDim), 0.0f, 127.0f));
    return VsmPageCoord{ vsmId, px, py };
}

}   // namespace

TEST(VSMTest, StaticSceneStillCameraRasterizesZeroPagesPerFrame)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    GpuResourceManager resources(makeVsmCacheTestPoolDesc());
    const VsmCacheTestMesh meshData(0.25f);
    const MeshHandle mesh = resources.createMesh(meshData.desc);
    ASSERT_TRUE(mesh.isValid());

    RenderScene scene{};
    for (Int32 i = -2; i <= 2; ++i)
    {
        RenderInstanceDesc inst{};
        inst.mesh = mesh;
        inst.worldFromLocal =
            math::Matrix3x4F::translation(math::Vector3F{ static_cast<Float32>(i) * 2.0f, 0.0f, 0.0f });
        inst.flags = RenderInstanceFlags::CastShadows;
        ASSERT_TRUE(scene.addInstance(inst).isValid());
    }

    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());

    VsmPoolDesc poolDesc{};
    poolDesc.maxVirtualMaps = 4u;
    poolDesc.maxPhysicalPages = 64u;
    poolDesc.enableStaticCache = true;
    poolDesc.allocateGpuBuffers = false;
    VsmPhysicalPagePool pool(poolDesc);
    ASSERT_TRUE(pool.isValid());

    const math::Vector3F sunDir{ 0.25f, 0.9f, 0.35f };
    const math::Vector3F camPos{ 0.0f, 3.0f, 0.0f };
    VsmClipmapLevelState clipStates[4]{};

    gp::Vector<VsmPageCoord> visiblePages;
    for (UInt16 py = 60u; py < 64u; ++py)
    {
        for (UInt16 px = 60u; px < 64u; ++px)
        {
            visiblePages.pushBack(VsmPageCoord{ 0u, px, py });
        }
    }

    // Frame 1: cold cache -> initial sync + 16 visible pages rasterize.
    scene.beginFrame();
    gpuScene.sync(scene, resources);
    EXPECT_EQ(gpuScene.getDirtyBoundsRecords().size(), 5u);

    pool.beginFrame(1u);
    static_cast<void>(updateVsmSceneLights(pool, sunDir, camPos, 16.0f, 4u, clipStates, {}));
    static_cast<void>(invalidateVsmCacheFromGpuScene(pool, gpuScene));
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(visiblePages.data(), visiblePages.size()));
    EXPECT_EQ(pool.getStats().dirtyPagesThisFrame, 16u);
    EXPECT_EQ(pool.getStats().cachedHitsThisFrame, 0u);
    pool.commitDirtyPagesRendered();

    // Frames 2..5: static scene, still camera -> 0 dirty bounds, 0 pages rasterized per frame, 16/16 cache hits.
    for (UInt64 frame = 2u; frame <= 5u; ++frame)
    {
        scene.beginFrame();
        gpuScene.sync(scene, resources);
        EXPECT_EQ(gpuScene.getDirtyBoundsRecords().size(), 0u);

        pool.beginFrame(frame);
        static_cast<void>(updateVsmSceneLights(pool, sunDir, camPos, 16.0f, 4u, clipStates, {}));
        const VsmCacheInvalidationStats invStats = invalidateVsmCacheFromGpuScene(pool, gpuScene);
        EXPECT_EQ(invStats.instancesProcessed, 0u);
        EXPECT_EQ(invStats.staticBoundsInvalidated, 0u);
        EXPECT_EQ(invStats.dynamicBoundsInvalidated, 0u);

        pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(visiblePages.data(), visiblePages.size()));
        const VsmPoolStats stats = pool.getStats();
        EXPECT_EQ(stats.dirtyPagesThisFrame, 0u);
        EXPECT_EQ(stats.cachedHitsThisFrame, 16u);
        EXPECT_EQ(pool.getDirtyPages().size(), 0u);
        pool.commitDirtyPagesRendered();
    }

    gpuScene.release();
}

TEST(VSMTest, StaticDynamicSeparationAndGpuSceneDirtyBoundsInvalidation)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    GpuResourceManager resources(makeVsmCacheTestPoolDesc());
    const VsmCacheTestMesh meshData(0.05f);
    const MeshHandle mesh = resources.createMesh(meshData.desc);
    ASSERT_TRUE(mesh.isValid());

    const math::Vector3F posStaticOld{ -4.0f, 0.0f, -4.0f };
    const math::Vector3F posStaticNew{ 4.0f, 0.0f, -4.0f };
    const math::Vector3F posDynOld{ -4.0f, 0.0f, 4.0f };
    const math::Vector3F posDynNew{ 4.0f, 0.0f, 4.0f };
    const math::Vector3F posUntouched{ 0.0f, 0.0f, 0.0f };

    RenderScene scene{};
    RenderInstanceDesc staticDesc{};
    staticDesc.mesh = mesh;
    staticDesc.worldFromLocal = math::Matrix3x4F::translation(posStaticOld);
    staticDesc.flags = RenderInstanceFlags::CastShadows;
    const RenderInstanceHandle staticHandle = scene.addInstance(staticDesc);
    ASSERT_TRUE(staticHandle.isValid());

    RenderInstanceDesc dynDesc{};
    dynDesc.mesh = mesh;
    dynDesc.worldFromLocal = math::Matrix3x4F::translation(posDynOld);
    dynDesc.flags = RenderInstanceFlags::CastShadows | RenderInstanceFlags::Dynamic;
    const RenderInstanceHandle dynHandle = scene.addInstance(dynDesc);
    ASSERT_TRUE(dynHandle.isValid());

    GpuScene gpuScene{};
    ASSERT_TRUE(gpuScene.initialize());

    VsmPoolDesc poolDesc{};
    poolDesc.maxVirtualMaps = 1u;
    poolDesc.maxPhysicalPages = 32u;
    poolDesc.enableStaticCache = true;
    poolDesc.allocateGpuBuffers = false;
    VsmPhysicalPagePool pool(poolDesc);
    ASSERT_TRUE(pool.isValid());

    VsmClipmapLevelState clipState{};
    const VsmClipmapUpdateResult clipUpdate = updateDirectionalClipmapLevel(
        math::Vector3F{ 0.0f, 1.0f, 0.0f }, math::Vector3F{ 0.0f }, 0u, 8.0f, 0u, clipState
    );
    ASSERT_TRUE(pool.setVirtualMapProjection(0u, clipUpdate.projection));

    const VsmPageCoord pageStaticOld = projectWorldToVsmPage(clipUpdate.projection, posStaticOld, 0u);
    const VsmPageCoord pageStaticNew = projectWorldToVsmPage(clipUpdate.projection, posStaticNew, 0u);
    const VsmPageCoord pageDynOld = projectWorldToVsmPage(clipUpdate.projection, posDynOld, 0u);
    const VsmPageCoord pageDynNew = projectWorldToVsmPage(clipUpdate.projection, posDynNew, 0u);
    const VsmPageCoord pageUntouched = projectWorldToVsmPage(clipUpdate.projection, posUntouched, 0u);
    const VsmPageCoord allPages[5] = { pageStaticOld, pageStaticNew, pageDynOld, pageDynNew, pageUntouched };

    // Frame 1: warm cache for all 5 pages.
    scene.beginFrame();
    gpuScene.sync(scene, resources);
    pool.beginFrame(1u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(allPages, 5u));
    EXPECT_EQ(pool.getDirtyPages().size(), 5u);
    pool.commitDirtyPagesRendered();

    // Frame 2: move BOTH the static instance (Old->New) and the dynamic instance (Old->New).
    scene.beginFrame();
    const RenderInstanceHandle movedHandles[2] = { staticHandle, dynHandle };
    const math::Matrix3x4F movedTransforms[2] = {
        math::Matrix3x4F::translation(posStaticNew),
        math::Matrix3x4F::translation(posDynNew),
    };
    scene.updateInstanceTransforms(
        gp::ConstVectorView<RenderInstanceHandle>(movedHandles, 2u),
        gp::ConstVectorView<math::Matrix3x4F>(movedTransforms, 2u)
    );
    gpuScene.sync(scene, resources);
    ASSERT_EQ(gpuScene.getDirtyBoundsRecords().size(), 2u);

    pool.beginFrame(2u);
    const VsmCacheInvalidationStats invStats = invalidateVsmCacheFromGpuScene(pool, gpuScene);
    EXPECT_EQ(invStats.instancesProcessed, 2u);
    EXPECT_EQ(invStats.staticBoundsInvalidated, 2u);    // Old + new static bounds.
    EXPECT_EQ(invStats.dynamicBoundsInvalidated, 2u);   // Old + new dynamic bounds.

    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(allPages, 5u));

    // Verify untouched page remained cached with 0 redraws.
    EXPECT_EQ(pool.getStats().cachedHitsThisFrame, 1u);
    EXPECT_TRUE(isVsmPageCleanCached(pool.getPageTableEntry(0u, pageUntouched.pageX, pageUntouched.pageY)));

    // Verify static/dynamic separation: static pages have `DirtyStatic` only; dynamic pages have `DirtyDynamic` only.
    const UInt32 staticBit = static_cast<UInt32>(VsmPageFlags::DirtyStatic);
    const UInt32 dynamicBit = static_cast<UInt32>(VsmPageFlags::DirtyDynamic);
    EXPECT_NE(pool.getPageTableEntry(0u, pageStaticOld.pageX, pageStaticOld.pageY) & staticBit, 0u);
    EXPECT_NE(pool.getPageTableEntry(0u, pageStaticNew.pageX, pageStaticNew.pageY) & staticBit, 0u);
    EXPECT_EQ(pool.getPageTableEntry(0u, pageDynOld.pageX, pageDynOld.pageY) & staticBit, 0u);
    EXPECT_NE(pool.getPageTableEntry(0u, pageDynOld.pageX, pageDynOld.pageY) & dynamicBit, 0u);
    EXPECT_EQ(pool.getPageTableEntry(0u, pageDynNew.pageX, pageDynNew.pageY) & staticBit, 0u);
    EXPECT_NE(pool.getPageTableEntry(0u, pageDynNew.pageX, pageDynNew.pageY) & dynamicBit, 0u);

    gp::Vector<VsmDirtyPageRecord> staticWork{};
    gp::Vector<VsmDirtyPageRecord> dynamicWork{};
    partitionDirtyVsmPages(pool, staticWork, dynamicWork);
    EXPECT_EQ(staticWork.size(), 2u);
    EXPECT_EQ(dynamicWork.size(), 2u);

    gpuScene.release();
}

TEST(VSMTest, GpuCacheInvalidationShaderInvalidatesOldAndNewBoundsOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    ASSERT_NE(rhi, nullptr);

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef invCS = rhi->createComputeShader(
        compileTestShader(
            "shadows/vsm/VsmCacheInvalidation.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(invCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef invPipe = rhi->createComputePipelineState(invCS.get());
    ASSERT_TRUE(invPipe.isValid());

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    VsmPoolDesc poolDesc{};
    poolDesc.maxVirtualMaps = 1u;
    poolDesc.maxPhysicalPages = 16u;
    poolDesc.enableStaticCache = true;
    poolDesc.allocateGpuBuffers = true;
    VsmPhysicalPagePool pool(poolDesc);
    ASSERT_TRUE(pool.isValid());

    VsmClipmapLevelState clipState{};
    const VsmClipmapUpdateResult clipUpdate = updateDirectionalClipmapLevel(
        math::Vector3F{ 0.0f, 1.0f, 0.0f }, math::Vector3F{ 0.0f }, 0u, 8.0f, 0u, clipState
    );
    ASSERT_TRUE(pool.setVirtualMapProjection(0u, clipUpdate.projection));

    const math::Vector3F posStaticOld{ -4.0f, 0.0f, -4.0f };
    const math::Vector3F posStaticNew{ 4.0f, 0.0f, -4.0f };
    const math::Vector3F posDynOld{ -4.0f, 0.0f, 4.0f };
    const math::Vector3F posDynNew{ 4.0f, 0.0f, 4.0f };
    const math::Vector3F posUntouched{ 0.0f, 0.0f, 0.0f };

    const VsmPageCoord pageStaticOld = projectWorldToVsmPage(clipUpdate.projection, posStaticOld, 0u);
    const VsmPageCoord pageStaticNew = projectWorldToVsmPage(clipUpdate.projection, posStaticNew, 0u);
    const VsmPageCoord pageDynOld = projectWorldToVsmPage(clipUpdate.projection, posDynOld, 0u);
    const VsmPageCoord pageDynNew = projectWorldToVsmPage(clipUpdate.projection, posDynNew, 0u);
    const VsmPageCoord pageUntouched = projectWorldToVsmPage(clipUpdate.projection, posUntouched, 0u);
    const VsmPageCoord allPages[5] = { pageStaticOld, pageStaticNew, pageDynOld, pageDynNew, pageUntouched };

    pool.beginFrame(1u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(allPages, 5u));
    pool.commitDirtyPagesRendered();
    ASSERT_TRUE(pool.syncPageTableToGpu());

    GpuSceneDirtyBoundsRecord records[2]{};
    records[0].prevBounds[0] = posStaticOld.x;
    records[0].prevBounds[1] = posStaticOld.y;
    records[0].prevBounds[2] = posStaticOld.z;
    records[0].prevBounds[3] = 0.05f;
    records[0].currBounds[0] = posStaticNew.x;
    records[0].currBounds[1] = posStaticNew.y;
    records[0].currBounds[2] = posStaticNew.z;
    records[0].currBounds[3] = 0.05f;
    records[0].flags = static_cast<UInt32>(RenderInstanceFlags::CastShadows);

    records[1].prevBounds[0] = posDynOld.x;
    records[1].prevBounds[1] = posDynOld.y;
    records[1].prevBounds[2] = posDynOld.z;
    records[1].prevBounds[3] = 0.05f;
    records[1].currBounds[0] = posDynNew.x;
    records[1].currBounds[1] = posDynNew.y;
    records[1].currBounds[2] = posDynNew.z;
    records[1].currBounds[3] = 0.05f;
    records[1].flags = static_cast<UInt32>(RenderInstanceFlags::CastShadows | RenderInstanceFlags::Dynamic);

    const rhi::resource::BufferUsageFlags structSrvUsage = rhi::resource::BufferUsageFlags::Static |
                                                           rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                           rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferRef boundsBuf = createVsmTestBuffer(
        "VsmInvBounds",
        sizeof(records),
        sizeof(GpuSceneDirtyBoundsRecord),
        records,
        structSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef projBuf = createVsmTestBuffer(
        "VsmInvProj",
        sizeof(VsmProjectionData),
        sizeof(VsmProjectionData),
        &clipUpdate.projection,
        structSrvUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );

    const rhi::view::ShaderResourceViewRef boundsSrv = rhi->createShaderResourceView(
        cmdList,
        boundsBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(GpuSceneDirtyBoundsRecord))
            .setNumElements(2u)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef projSrv = rhi->createShaderResourceView(
        cmdList,
        projBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(VsmProjectionData))
            .setNumElements(1u)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef pageTableUav = rhi->createUnorderedAccessView(
        cmdList,
        pool.getPageTableBuffer(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(UInt32))
            .setNumElements(kVsmPagesPerMap)
            .asViewDesc()
    );

    VsmCacheInvalidationParams params{};
    params.recordCount = 2u;
    params.vsmCount = 1u;

    cmdList.setComputePipelineState(invPipe.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(params)), &params);
        sp.setShaderResourceViewParameter(1u, boundsSrv.get());
        sp.setShaderResourceViewParameter(2u, projSrv.get());
        sp.setUAVParameter(3u, pageTableUav.get());
        cmdList.setBatchedShaderParameters(invCS.get(), sp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
    }

    const rhi::sync::TransitionInfo toRead(
        pool.getPageTableBuffer(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toRead, 1u));
    cmdList.blockUntilGPUIdle(true);

    gp::Vector<UInt32> readback(kVsmPagesPerMap, 0u);
    {
        void* const ptr = cmdList.lockBuffer(
            pool.getPageTableBuffer(), 0u, kVsmPagesPerMap * sizeof(UInt32), rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(ptr, nullptr);
        gp::memory::copyMemory(readback.data(), ptr, kVsmPagesPerMap * sizeof(UInt32));
        cmdList.unlockBuffer(pool.getPageTableBuffer());
    }

    const auto entryAt = [&readback](const VsmPageCoord& c) -> UInt32
    {
        return readback[static_cast<USize>(c.pageY) * kVsmPageTableDim + c.pageX];
    };

    const UInt32 staticBit = static_cast<UInt32>(VsmPageFlags::DirtyStatic);
    const UInt32 dynamicBit = static_cast<UInt32>(VsmPageFlags::DirtyDynamic);
    const UInt32 cachedBit = static_cast<UInt32>(VsmPageFlags::Cached);

    EXPECT_NE(entryAt(pageStaticOld) & staticBit, 0u);
    EXPECT_EQ(entryAt(pageStaticOld) & cachedBit, 0u);
    EXPECT_NE(entryAt(pageStaticNew) & staticBit, 0u);
    EXPECT_EQ(entryAt(pageStaticNew) & cachedBit, 0u);

    EXPECT_NE(entryAt(pageDynOld) & dynamicBit, 0u);
    EXPECT_EQ(entryAt(pageDynOld) & staticBit, 0u);
    EXPECT_EQ(entryAt(pageDynOld) & cachedBit, 0u);
    EXPECT_NE(entryAt(pageDynNew) & dynamicBit, 0u);
    EXPECT_EQ(entryAt(pageDynNew) & staticBit, 0u);
    EXPECT_EQ(entryAt(pageDynNew) & cachedBit, 0u);

    EXPECT_TRUE(isVsmPageCleanCached(entryAt(pageUntouched)));

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(VSMTest, SmrtProjectionParamsAndPenumbraWidthScaling)
{
    constexpr Float32 kMaxDepthDelta = 0.5f;
    constexpr Float32 kMaxPenumbraUv = 16.0f / static_cast<Float32>(kVsmVirtualResolution);

    EXPECT_FLOAT_EQ(computeSmrtPenumbraRadiusUv(0.0f, kMaxDepthDelta, kMaxPenumbraUv), 0.0f);
    EXPECT_FLOAT_EQ(computeSmrtPenumbraRadiusUv(-0.1f, kMaxDepthDelta, kMaxPenumbraUv), 0.0f);

    const Float32 rNear = computeSmrtPenumbraRadiusUv(0.05f, kMaxDepthDelta, kMaxPenumbraUv);
    const Float32 rMid = computeSmrtPenumbraRadiusUv(0.20f, kMaxDepthDelta, kMaxPenumbraUv);
    const Float32 rFar = computeSmrtPenumbraRadiusUv(0.45f, kMaxDepthDelta, kMaxPenumbraUv);
    const Float32 rSaturated = computeSmrtPenumbraRadiusUv(1.0f, kMaxDepthDelta, kMaxPenumbraUv);

    EXPECT_GT(rNear, 0.0f);
    EXPECT_GT(rMid, rNear);
    EXPECT_GT(rFar, rMid);
    EXPECT_FLOAT_EQ(rSaturated, kMaxPenumbraUv);

    VsmSmrtSettings smrt{};
    smrt.rayCount = 16u;
    smrt.stepsPerRay = 12u;
    smrt.rayMaxDepthDelta = kMaxDepthDelta;
    smrt.depthBias = 1.0e-4f;
    smrt.useNoise = false;

    const VsmProjectionParams params = makeVsmProjectionParams(
        math::Matrix4x4F::identity(),
        math::Vector3F{ 0.0f, 3.0f, 4.0f },
        kMaxPenumbraUv,
        smrt,
        128u,
        128u,
        0u,
        4u,
        2u,
        7u
    );
    EXPECT_NEAR(params.lightDirAndPenumbra[1], 0.6f, 1e-5f);
    EXPECT_NEAR(params.lightDirAndPenumbra[2], 0.8f, 1e-5f);
    EXPECT_FLOAT_EQ(params.lightDirAndPenumbra[3], kMaxPenumbraUv);
    EXPECT_FLOAT_EQ(params.smrtParams[2], 16.0f);
    EXPECT_FLOAT_EQ(params.smrtParams[3], 12.0f);
    EXPECT_EQ(params.targetParams[0], 128u);
    EXPECT_EQ(params.targetParams[1], 128u);
    EXPECT_EQ(params.poolParams[0], 2u);
    EXPECT_EQ(params.poolParams[1], 0u);
    EXPECT_EQ(params.poolParams[2], 7u);
}

TEST(VSMTest, GpuSmrtProjectionWidensPenumbraWithOccluderDistanceOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    ASSERT_NE(rhi, nullptr);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef projCS = rhi->createComputeShader(
        compileTestShader(
            "shadows/vsm/VsmProjection.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(projCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef projPipe = rhi->createComputePipelineState(projCS.get());
    ASSERT_TRUE(projPipe.isValid());

    VsmPoolDesc poolDesc{};
    poolDesc.maxVirtualMaps = 1u;
    poolDesc.maxPhysicalPages = 16u;
    poolDesc.enableStaticCache = true;
    poolDesc.allocateGpuBuffers = true;
    VsmPhysicalPagePool pool(poolDesc);
    ASSERT_TRUE(pool.isValid());

    VsmClipmapLevelState clipState{};
    const VsmClipmapUpdateResult clipUpdate = updateDirectionalClipmapLevel(
        math::Vector3F{ 0.0f, 1.0f, 0.0f }, math::Vector3F{ 0.0f }, 0u, 8.0f, 0u, clipState
    );
    ASSERT_TRUE(pool.setVirtualMapProjection(0u, clipUpdate.projection));

    const VsmPageCoord pageCoord{ 0u, 64u, 64u };
    pool.beginFrame(1u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(&pageCoord, 1u));
    ASSERT_EQ(pool.getDirtyPages().size(), 1u);
    const VsmDirtyPageRecord dirtyPage = pool.getDirtyPages()[0];
    pool.commitDirtyPagesRendered();
    ASSERT_TRUE(pool.syncPageTableToGpu());

    UInt32 originX = 0u;
    UInt32 originY = 0u;
    ASSERT_TRUE(pool.getPhysicalPageTexelOrigin(dirtyPage.physicalPageIndex, originX, originY));

    // Populate `VSM.PhysicalPagePool` for page `(64, 64)`:
    //   - Top half (`y < 64`, static slice 1): near occluder at Reverse-Z `0.36` (`deltaZ = 0.06` over receiver
    //   `0.30`).
    //   - Bottom half (`y >= 64`, dynamic slice 0): far occluder at Reverse-Z `0.72` (`deltaZ = 0.42` over receiver
    //   `0.30`).
    rhi::resource::Texture* const poolTex = pool.getPhysicalPagePoolTexture();
    ASSERT_NE(poolTex, nullptr);
    {
        const rhi::sync::TransitionInfo toCopy(
            poolTex, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopyDest
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopy, 1u));

        constexpr Float32 kNearOccluderZ = 0.36f;
        constexpr Float32 kFarOccluderZ = 0.72f;
        const UInt32 nearBits = std::bit_cast<UInt32>(kNearOccluderZ);
        const UInt32 farBits = std::bit_cast<UInt32>(kFarOccluderZ);

        // Slice 0 (dynamic): far occluder on bottom-left quadrant.
        {
            rhi::resource::TextureLockArgs la{};
            la.texture = poolTex;
            la.arrayIndex = kVsmPhysicalSliceDynamic;
            la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
            const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
            ASSERT_NE(lr.data, nullptr);
            gp::memory::setMemory(lr.data, 0, static_cast<USize>(lr.stride) * static_cast<USize>(poolTex->getSizeY()));
            for (UInt32 py = 64u; py < kVsmPageSize; ++py)
            {
                UInt32* const row = reinterpret_cast<UInt32*>(
                    static_cast<UInt8*>(lr.data) + static_cast<USize>(originY + py) * lr.stride
                );
                for (UInt32 px = 0u; px < 64u; ++px)
                {
                    row[originX + px] = farBits;
                }
            }
            rhi->unlockTexture(cmdList, la);
        }

        // Slice 1 (static): near occluder on top-left quadrant.
        {
            rhi::resource::TextureLockArgs la{};
            la.texture = poolTex;
            la.arrayIndex = kVsmPhysicalSliceStatic;
            la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
            const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
            ASSERT_NE(lr.data, nullptr);
            gp::memory::setMemory(lr.data, 0, static_cast<USize>(lr.stride) * static_cast<USize>(poolTex->getSizeY()));
            for (UInt32 py = 0u; py < 64u; ++py)
            {
                UInt32* const row = reinterpret_cast<UInt32*>(
                    static_cast<UInt8*>(lr.data) + static_cast<USize>(originY + py) * lr.stride
                );
                for (UInt32 px = 0u; px < 64u; ++px)
                {
                    row[originX + px] = nearBits;
                }
            }
            rhi->unlockTexture(cmdList, la);
        }

        const rhi::sync::TransitionInfo toSrv(
            poolTex, rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toSrv, 1u));
    }

    // Create `128x128` receiver depth buffer at uniform Reverse-Z `0.30` with camera `viewProj == pageVP`.
    constexpr UInt32 kMaskSize = kVsmPageSize;
    constexpr Float32 kReceiverZ = 0.30f;
    const rhi::resource::TextureRef depthTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VsmSmrtSceneDepth",
            static_cast<Int32>(kMaskSize),
            static_cast<Int32>(kMaskSize),
            rhi::PixelFormat::R32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(depthTex.isValid());
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = depthTex.get();
        la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        for (UInt32 y = 0u; y < kMaskSize; ++y)
        {
            Float32* const row =
                reinterpret_cast<Float32*>(static_cast<UInt8*>(lr.data) + static_cast<USize>(y) * lr.stride);
            for (UInt32 x = 0u; x < kMaskSize; ++x)
            {
                row[x] = kReceiverZ;
            }
        }
        rhi->unlockTexture(cmdList, la);

        const rhi::sync::TransitionInfo toSrv(
            depthTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toSrv, 1u));
    }

    const rhi::resource::TextureRef shadowMaskTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VsmSmrtShadowMask",
            static_cast<Int32>(kMaskSize),
            static_cast<Int32>(kMaskSize),
            rhi::PixelFormat::R32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    ASSERT_TRUE(shadowMaskTex.isValid());

    const rhi::resource::BufferRef projBuf = createVsmTestBuffer(
        "VsmSmrtProj",
        sizeof(VsmProjectionData),
        sizeof(VsmProjectionData),
        &clipUpdate.projection,
        rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
            rhi::resource::BufferUsageFlags::ShaderResource,
        rhi::sync::ResourceAccess::SRVCompute
    );

    const rhi::view::ShaderResourceViewRef projSrv = rhi->createShaderResourceView(
        cmdList,
        projBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(VsmProjectionData))
            .setNumElements(1u)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef pageTableSrv = rhi->createShaderResourceView(
        cmdList,
        pool.getPageTableBuffer(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(UInt32))
            .setNumElements(kVsmPagesPerMap)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef physPoolSrv = rhi->createShaderResourceView(
        cmdList,
        poolTex,
        rhi::view::ViewDesc::createTextureSRV()
            .setDimension(rhi::resource::TextureDimension::Texture2DArray)
            .setFormat(rhi::PixelFormat::R32_UInt)
            .setMipRange(0u, 1u)
            .setArrayRange(0u, static_cast<UInt16>(kVsmPhysicalSliceCountWithStatic))
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef shadowMaskUav = rhi->createUnorderedAccessView(
        cmdList,
        shadowMaskTex.get(),
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .setFormat(rhi::PixelFormat::R32_Float)
            .setMipLevel(0u)
            .asViewDesc()
    );

    const rhi::sync::TransitionInfo ptToSrv(
        pool.getPageTableBuffer(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&ptToSrv, 1u));

    const math::Matrix4x4F pageVP = makeVsmPageViewProjection(clipUpdate.projection, dirtyPage.pageX, dirtyPage.pageY);
    const math::Matrix4x4F invPageVP = pageVP.inversed();

    VsmSmrtSettings smrt{};
    smrt.rayCount = 16u;
    smrt.stepsPerRay = 16u;
    smrt.rayMaxDepthDelta = 0.50f;
    smrt.depthBias = 1.0e-4f;
    smrt.useNoise = false;

    constexpr Float32 kMaxPenumbraUv = 18.0f / static_cast<Float32>(kVsmVirtualResolution);
    const VsmProjectionParams params = makeVsmProjectionParams(
        invPageVP,
        math::Vector3F{ 0.0f, 1.0f, 0.0f },
        kMaxPenumbraUv,
        smrt,
        kMaskSize,
        kMaskSize,
        0u,
        pool.getAtlasPagesX(),
        pool.getArraySliceCount(),
        0u
    );

    cmdList.setComputePipelineState(projPipe.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<UInt32>(sizeof(params)), &params);
        sp.setShaderTexture(1u, depthTex.get());
        sp.setShaderResourceViewParameter(2u, projSrv.get());
        sp.setShaderResourceViewParameter(3u, pageTableSrv.get());
        sp.setShaderResourceViewParameter(4u, physPoolSrv.get());
        sp.setUAVParameter(5u, shadowMaskUav.get());
        cmdList.setBatchedShaderParameters(projCS.get(), sp);
        cmdList.dispatchComputeShader(kMaskSize / 8u, kMaskSize / 8u, 1u);
    }

    const rhi::sync::TransitionInfo maskToRead(
        shadowMaskTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&maskToRead, 1u));
    cmdList.blockUntilGPUIdle(true);

    UInt32 nearPenumbraPx = 0u;
    UInt32 farPenumbraPx = 0u;
    Float32 nearUmbra = 1.0f;
    Float32 nearLit = 0.0f;
    Float32 farUmbra = 1.0f;
    Float32 farLit = 0.0f;
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = shadowMaskTex.get();
        la.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);

        const Float32* const nearRow =
            reinterpret_cast<const Float32*>(static_cast<const UInt8*>(lr.data) + static_cast<USize>(32u) * lr.stride);
        const Float32* const farRow =
            reinterpret_cast<const Float32*>(static_cast<const UInt8*>(lr.data) + static_cast<USize>(96u) * lr.stride);

        nearUmbra = nearRow[4u];
        nearLit = nearRow[123u];
        farUmbra = farRow[4u];
        farLit = farRow[123u];

        for (UInt32 x = 0u; x < kMaskSize; ++x)
        {
            if (nearRow[x] > 0.05f && nearRow[x] < 0.95f)
            {
                ++nearPenumbraPx;
            }
            if (farRow[x] > 0.05f && farRow[x] < 0.95f)
            {
                ++farPenumbraPx;
            }
        }
        rhi->unlockTexture(cmdList, la);
    }

    EXPECT_LT(nearUmbra, 0.05f);
    EXPECT_GT(nearLit, 0.95f);
    EXPECT_LT(farUmbra, 0.05f);
    EXPECT_GT(farLit, 0.95f);
    EXPECT_GT(farPenumbraPx, nearPenumbraPx + 4u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief Missing pages are taken coarsest level first, in at most `maxNewBlocks` blocks, and never past the pool size.
TEST(VSMTest, PageSelectionTakesCoarseLevelsFirstWithinBlockAndPoolLimits)
{
    VsmPoolDesc poolDesc{};
    poolDesc.maxVirtualMaps = 4u;
    poolDesc.maxPhysicalPages = 4u;
    poolDesc.allocateGpuBuffers = false;
    const VsmPhysicalPagePool pool(poolDesc);
    ASSERT_TRUE(pool.isValid());

    // Level 0 asks first, in two blocks; level 2 asks last, for two pages of one block.
    const UInt32 marked[5]{ packVsmMarkedPageVis(0u, 0u, 0u, 0u),
                            packVsmMarkedPageVis(0u, 0u, 1u, 0u),
                            packVsmMarkedPageVis(0u, 0u, kVsmPageBlockDim, 0u),
                            packVsmMarkedPageVis(2u, 2u, 5u, 5u),
                            packVsmMarkedPageVis(2u, 2u, 6u, 5u) };
    const gp::ConstVectorView<UInt32> markedView(marked, 5u);

    gp::Vector<VsmPageCoord> pages{};
    selectVsmPagesForFrame(pool, markedView, 3u, 1u, pages);
    ASSERT_EQ(pages.size(), 2u);
    EXPECT_EQ(pages[0u].vsmId, 2u);
    EXPECT_EQ(pages[1u].vsmId, 2u);

    selectVsmPagesForFrame(pool, markedView, 3u, 2u, pages);
    ASSERT_EQ(pages.size(), 4u);
    EXPECT_EQ(pages[2u].vsmId, 0u);
    EXPECT_EQ(pages[3u].pageX, 1u);

    selectVsmPagesForFrame(pool, markedView, 3u, 8u, pages);
    EXPECT_EQ(pages.size(), 4u);
}

/// @brief The bias rises when pages overflow the pool and only drops once a finer level is sure to fit.
TEST(VSMTest, LevelBiasFollowsPagePressureWithoutOscillating)
{
    EXPECT_EQ(updateVsmLevelBias(0u, 2049u, 2048u), 1u);
    EXPECT_EQ(updateVsmLevelBias(1u, 1024u, 2048u), 1u);
    EXPECT_EQ(updateVsmLevelBias(1u, 512u, 2048u), 0u);
    EXPECT_EQ(updateVsmLevelBias(0u, 10u, 2048u), 0u);
    EXPECT_EQ(updateVsmLevelBias(kVsmMaxClipmapLevels - 1u, 4096u, 2048u), kVsmMaxClipmapLevels - 1u);
}

TEST(VSMTest, PageMarkingSurvivesProjectionsSharingHeapMemoryOnVulkan)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    {
        gp::thread::JobSystem jobSystem{};
        gp::thread::JobSystemDesc jobDesc{};
        jobDesc.workerThreadCount = 3u;
        ASSERT_EQ(jobSystem.initialize(jobDesc), gp::thread::JobSystemResult::Success);
        DeferredFrameHarness harness{};
        ASSERT_TRUE(harness.initialize(rhi.getModuleManager()));
        harness.buildReferenceScene();
        // Size of one Vulkan transient heap: the projections always land on memory the frame has already cleared.
        harness.setTransientHeapClear(128u * 1024u * 1024u);
        // The marked page count comes back a few frames late.
        ASSERT_TRUE(harness.renderFrames(8u, &jobSystem));

        const VsmPoolStats& stats = harness.getRenderer()->getVsmPoolStats();
        ASSERT_TRUE(stats.isEnabled);
        EXPECT_GT(stats.markedPagesThisFrame, 0u) << "The projections were overwritten before the pages were marked.";
        EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
            << rhi::validation::getLastValidationFailureMessage().data();
        harness.shutdown();
        jobSystem.shutdown();
    }
    rhi.shutdown();
}

}   // namespace gp::renderer::tests
