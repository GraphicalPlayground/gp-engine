// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"     // IWYU pragma: keep
#include "device/DynamicRHI.hpp"
#include "geometry/Meshlet.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"               // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "shaders/ComputeShader.hpp"           // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "shadows/VirtualShadowMaps.hpp"
#include "sync/Transition.hpp"             // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include <bit>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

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

TEST(VSMTest, ClipmapSnappingAndStaticCachingYieldZeroRedrawsWhenStill)
{
    VsmPoolDesc desc{};
    desc.maxVirtualMaps = 11u;   // 4 directional clipmaps + 1 spot + 6 point faces.
    desc.maxPhysicalPages = 32u;
    desc.allocateGpuBuffers = false;

    VsmPhysicalPagePool pool(desc);
    ASSERT_TRUE(pool.isValid());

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

    // Sub-page camera nudge inside the same page cell must produce the exact same snapped projection -> 0 invalidation!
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
    pool.commitDirtyPagesRendered();

    // Frames 2 & 3 (camera & lights still): 100% cache hit -> 0 dirty pages / 0 redraws!
    for (UInt64 f = 2u; f <= 3u; ++f)
    {
        pool.beginFrame(f);
        pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(visiblePages.data(), visiblePages.size()));
        EXPECT_EQ(pool.getDirtyPages().size(), 0u);
        EXPECT_EQ(pool.getStats().cachedHitsThisFrame, 16u);
    }
    EXPECT_EQ(pool.getStats().totalCachedRedrawsSkipped, 32u);

    // Frame 4: a small dynamic object moves near clipmap center -> ONLY intersecting pages invalidated!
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
            "shadows/VsmMarkPages.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute, shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef rasterCS = rhi->createComputeShader(
        compileTestShader(
            "shadows/VsmRasterShadow.hlsl",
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

    // 1. Setup 1 directional sun clipmap VSM (16K x 16K) + 64 physical 128x128 pages on Vulkan.
    VsmPoolDesc poolDesc{};
    poolDesc.maxVirtualMaps = 1u;
    poolDesc.maxPhysicalPages = 64u;
    poolDesc.allocateGpuBuffers = true;
    VsmPhysicalPagePool pool(poolDesc);
    ASSERT_TRUE(pool.isValid());
    ASSERT_NE(pool.getPageTableBuffer(), nullptr);
    ASSERT_NE(pool.getPhysicalDepthBuffer(), nullptr);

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
            auto* const row =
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

    // 3. Dispatch `VsmMarkPages.hlsl` on live Vulkan!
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
        const auto* const entries = static_cast<const UInt32*>(ptr);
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
    const UInt32 totalPhysicalTexels = poolDesc.maxPhysicalPages * kVsmPageSize * kVsmPageSize;
    const rhi::view::UnorderedAccessViewRef physPoolUav = rhi->createUnorderedAccessView(
        cmdList,
        pool.getPhysicalDepthBuffer(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(UInt32))
            .setNumElements(totalPhysicalTexels)
            .asViewDesc()
    );

    // Clear physical depth pool to 0 (Reverse-Z far).
    {
        void* const ptr = cmdList.lockBuffer(
            pool.getPhysicalDepthBuffer(),
            0u,
            totalPhysicalTexels * static_cast<UInt32>(sizeof(UInt32)),
            rhi::resource::ResourceLockMode::WriteOnly
        );
        ASSERT_NE(ptr, nullptr);
        gp::memory::setMemory(ptr, 0, totalPhysicalTexels * sizeof(UInt32));
        cmdList.unlockBuffer(pool.getPhysicalDepthBuffer());
    }

    // Dispatch `VsmRasterShadow.hlsl` ONLY for dirty physical pages!
    cmdList.setComputePipelineState(rasterPipe.get());
    for (USize d = 0u; d < dirtyFrame1.size(); ++d)
    {
        VsmRasterShadowParams rp{};
        gp::memory::copyMemory(rp.lightViewProj, sunProj.viewProj, sizeof(rp.lightViewProj));
        rp.rasterParams[0] = dirtyFrame1[d].physicalPageIndex;
        rp.rasterParams[1] = dirtyFrame1[d].pageX;
        rp.rasterParams[2] = dirtyFrame1[d].pageY;
        rp.rasterParams[3] = 0u;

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
        pool.getPhysicalDepthBuffer(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&depthToRead, 1u));
    cmdList.blockUntilGPUIdle(true);

    // Verify crisp Reverse-Z micropolygon shadow depth written into the physical shadow pool!
    UInt32 occluderTexels = 0u;
    {
        void* const ptr = cmdList.lockBuffer(
            pool.getPhysicalDepthBuffer(),
            0u,
            totalPhysicalTexels * static_cast<UInt32>(sizeof(UInt32)),
            rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(ptr, nullptr);
        const auto* const depths = static_cast<const UInt32*>(ptr);
        for (UInt32 i = 0u; i < totalPhysicalTexels; ++i)
        {
            if (depths[i] != 0u)
            {
                const Float32 z = std::bit_cast<Float32>(depths[i]);
                EXPECT_GT(z, 0.5f);   // Caster at y = +2.0 is closer to overhead sun than y = 0 (z = 0.5).
                EXPECT_LE(z, 1.0f);
                ++occluderTexels;
            }
        }
        cmdList.unlockBuffer(pool.getPhysicalDepthBuffer());
    }
    EXPECT_GT(occluderTexels, 1000u);

    // Commit Frame 1 dirty pages -> Frame 2 (camera & sun still) MUST yield 0 dirty pages / 0 shadow dispatches!
    pool.commitDirtyPagesRendered();
    pool.beginFrame(2u);
    pool.processRequestedPages(gp::ConstVectorView<VsmPageCoord>(gpuMarkedPages.data(), gpuMarkedPages.size()));
    EXPECT_EQ(pool.getDirtyPages().size(), 0u);
    EXPECT_EQ(pool.getStats().cachedHitsThisFrame, gpuMarkedPages.size());

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
