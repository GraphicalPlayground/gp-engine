// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"
#include "core/ResourceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/Meshlet.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "scene/GpuScene.hpp"
#include "scene/PackedTransform.hpp"
#include "shaders/ComputeShader.hpp"       // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "sync/Transition.hpp"             // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include "visbuffer/VisibilityBuffer.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

static_assert(kSwClusterIndirectArgsUintCount == 8u);
static_assert(kSwClusterPass2IndirectByteOffset == 16u);
static_assert(kSwClusterIndirectArgsReset[0] == 0u && kSwClusterIndirectArgsReset[1] == 1u);
static_assert(kSwClusterIndirectArgsReset[2] == 1u && kSwClusterIndirectArgsReset[3] == 0u);
static_assert(kSwClusterIndirectArgsReset[4] == 0u && kSwClusterIndirectArgsReset[5] == 1u);
static_assert(kSwClusterIndirectArgsReset[6] == 1u && kSwClusterIndirectArgsReset[7] == 0u);

static_assert(getSwRasterDispatchGroups(0u).x == 0u && getSwRasterDispatchGroups(0u).y == 1u);
static_assert(getSwRasterDispatchGroups(1u).x == 1u && getSwRasterDispatchGroups(1u).y == 1u);
static_assert(getSwRasterDispatchGroups(65535u).x == 65535u && getSwRasterDispatchGroups(65535u).y == 1u);
static_assert(getSwRasterDispatchGroups(65536u).x == 65535u && getSwRasterDispatchGroups(65536u).y == 2u);
static_assert(getSwRasterDispatchGroups(70000u).x == 65535u && getSwRasterDispatchGroups(70000u).y == 2u);
static_assert(getSwRasterDispatchGroups(131071u).y == 3u);

static_assert(getSwRasterClusterSlot(0u, 0u) == 0u);
static_assert(getSwRasterClusterSlot(65534u, 0u) == 65534u);
static_assert(getSwRasterClusterSlot(0u, 1u) == 65535u);
static_assert(getSwRasterClusterSlot(4464u, 1u) == 69999u);

/// @brief Every list slot maps to exactly one group of the wrapped grid, and padding stays below one row.
TEST(SwRasterDispatchTest, WrappedGridCoversEveryClusterOnce)
{
    const gp::UInt32 counts[] = { 1u, 128u, 65534u, 65535u, 65536u, 70000u, 131070u, 131071u, 200000u };
    for (const gp::UInt32 count: counts)
    {
        const SwRasterDispatchGroups groups = getSwRasterDispatchGroups(count);
        ASSERT_LE(groups.x, kSwRasterMaxGroupsX);
        ASSERT_GE(groups.x * groups.y, count);
        EXPECT_LT(groups.x * groups.y - count, groups.x) << "count " << count;

        gp::UInt32 covered = 0u;
        gp::UInt32 expectedSlot = 0u;
        for (gp::UInt32 y = 0u; y < groups.y; ++y)
        {
            for (gp::UInt32 x = 0u; x < groups.x; ++x)
            {
                const gp::UInt32 slot = getSwRasterClusterSlot(x, y);
                ASSERT_EQ(slot, expectedSlot);
                ++expectedSlot;
                covered += slot < count ? 1u : 0u;
            }
        }
        EXPECT_EQ(covered, count);
    }
}

namespace
{

[[nodiscard]] rhi::resource::BufferRef createDispatchTestBuffer(
    const char* const name,
    const gp::UInt32 byteSize,
    const gp::UInt32 stride,
    const void* const data,
    const rhi::resource::BufferUsageFlags usage,
    const rhi::sync::ResourceAccess finalAccess
)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::BufferRef buf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(name, byteSize, stride, usage | rhi::resource::BufferUsageFlags::Static)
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

[[nodiscard]] rhi::view::ShaderResourceViewRef
    createStructuredTestSrv(rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count)
{
    return rhi::getDynamicRHI()->createShaderResourceView(
        rhi::command::getImmediateCommandList(),
        buf,
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(stride)
            .setNumElements(count)
            .asViewDesc()
    );
}

[[nodiscard]] rhi::view::UnorderedAccessViewRef
    createStructuredTestUav(rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count)
{
    return rhi::getDynamicRHI()->createUnorderedAccessView(
        rhi::command::getImmediateCommandList(),
        buf,
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(stride)
            .setNumElements(count)
            .asViewDesc()
    );
}

/// @brief Copies `byteSize` bytes of a buffer already in `CopySrc` (and GPU-idle) into `outData`.
void readTestBuffer(rhi::resource::Buffer* const buf, void* const outData, const gp::UInt32 byteSize)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const void* const mapped = cmdList.lockBuffer(buf, 0u, byteSize, rhi::resource::ResourceLockMode::ReadOnly);
    ASSERT_NE(mapped, nullptr);
    gp::memory::copyMemory(outData, mapped, byteSize);
    cmdList.unlockBuffer(buf);
}

[[nodiscard]] rhi::shader::ComputeShaderRef
    createTestComputeShader(const char* const path, const char* const entry, const shaderc::ShaderModel model)
{
    return rhi::getDynamicRHI()->createComputeShader(
        compileTestShader(path, entry, rhi::shader::ShaderFrequency::Compute, model), rhi::shader::ShaderHash{}
    );
}

}   // namespace

/// @brief Live Vulkan test of AUDIT C.1.6: 70,000 one-pixel SW clusters (past the 65,535 groups-per-dimension limit)
///        are appended by the shipped `appendSwRasterCluster`, then rasterized by `MicropolyRaster.hlsl:mainCS` from
///        the wrapped args they leave. Every cluster must write its own pixel.
TEST(SwRasterDispatchTest, SeventyThousandClustersAllRasterizeThroughWrappedDispatchOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rhi::getRHIGlobals().supportsBufferAtomicInt64)
    {
        GTEST_SKIP() << "shaderBufferInt64Atomics unavailable on this GPU.";
    }

    constexpr gp::UInt32 kWidth = 280u;
    constexpr gp::UInt32 kHeight = 250u;
    constexpr gp::UInt32 kClusterCount = kWidth * kHeight;   // 70,000: one cluster per pixel.
    static_assert(kClusterCount > kSwRasterMaxGroupsX);

    const rhi::shader::ComputeShaderRef appendCS = createTestComputeShader(
        "/Engine/RendererTests/virtualgeometry/SwRasterAppendProbe.hlsl", "mainCS", shaderc::ShaderModel::SM_6_6
    );
    const rhi::shader::ComputeShaderRef clearCS =
        createTestComputeShader("virtualgeometry/MicropolyRaster.hlsl", "clearCS", shaderc::ShaderModel::SM_6_6);
    const rhi::shader::ComputeShaderRef rasterCS =
        createTestComputeShader("virtualgeometry/MicropolyRaster.hlsl", "mainCS", shaderc::ShaderModel::SM_6_6);
    ASSERT_TRUE(appendCS.isValid() && clearCS.isValid() && rasterCS.isValid());
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    const rhi::pipeline::ComputePipelineStateRef appendPso = rhi->createComputePipelineState(appendCS.get());
    const rhi::pipeline::ComputePipelineStateRef clearPso = rhi->createComputePipelineState(clearCS.get());
    const rhi::pipeline::ComputePipelineStateRef rasterPso = rhi->createComputePipelineState(rasterCS.get());
    ASSERT_TRUE(appendPso.isValid() && clearPso.isValid() && rasterPso.isValid());

    // Cluster `c` is one triangle (+-0.4 px) around the center of pixel `c`; identity view-projection, NDC depth 0.5.
    gp::Vector<gp::Float32> positions{};
    gp::Vector<gp::UInt32> meshletVertices{};
    gp::Vector<gp::UInt8> meshletTriangles{};
    gp::Vector<rendercore::Meshlet> meshlets(kClusterCount, rendercore::Meshlet{});
    gp::Vector<rendercore::VisibleCluster> visibleClusters(kClusterCount, rendercore::VisibleCluster{});
    positions.reserve(static_cast<gp::USize>(kClusterCount) * 9u);
    meshletVertices.reserve(static_cast<gp::USize>(kClusterCount) * 3u);
    meshletTriangles.reserve(static_cast<gp::USize>(kClusterCount) * rendercore::kMeshletTriangleAlignment);
    const gp::Float32 halfX = 0.4f * 2.0f / static_cast<gp::Float32>(kWidth);
    const gp::Float32 halfY = 0.4f * 2.0f / static_cast<gp::Float32>(kHeight);
    for (gp::UInt32 c = 0u; c < kClusterCount; ++c)
    {
        const gp::Float32 cx =
            (static_cast<gp::Float32>(c % kWidth) + 0.5f) * 2.0f / static_cast<gp::Float32>(kWidth) - 1.0f;
        const gp::Float32 cy =
            1.0f - (static_cast<gp::Float32>(c / kWidth) + 0.5f) * 2.0f / static_cast<gp::Float32>(kHeight);
        const gp::Float32 corners[9] = { cx - halfX, cy - halfY, 0.5f,       cx + halfX, cy - halfY,
                                         0.5f,       cx,         cy + halfY, 0.5f };
        for (const gp::Float32 value: corners)
        {
            positions.pushBack(value);
        }
        for (gp::UInt32 v = 0u; v < 3u; ++v)
        {
            meshletVertices.pushBack(c * 3u + v);
        }
        meshlets[c].vertexOffset = c * 3u;
        meshlets[c].triangleOffset = c * rendercore::kMeshletTriangleAlignment;
        meshlets[c].vertexCount = 3u;
        meshlets[c].triangleCount = 1u;
        meshlets[c].flags = rendercore::MeshletFlags::LeafCluster;
        meshletTriangles.pushBack(0u);
        meshletTriangles.pushBack(1u);
        meshletTriangles.pushBack(2u);
        meshletTriangles.pushBack(0u);
        visibleClusters[c] = rendercore::VisibleCluster{ 0u, c, 0u, rendercore::kVisibleClusterFlagSwRaster };
    }
    rendercore::PackedTransform3x4 transform{};
    transform.rows[0][0] = 1.0f;
    transform.rows[1][1] = 1.0f;
    transform.rows[2][2] = 1.0f;
    const GpuSceneInstanceData instance{};

    const rhi::resource::BufferUsageFlags kRaw =
        rhi::resource::BufferUsageFlags::ByteAddressBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kStruct =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kStructRW = kStruct | rhi::resource::BufferUsageFlags::UnorderedAccess;
    const rhi::sync::ResourceAccess kSrv = rhi::sync::ResourceAccess::SRVCompute;
    const rhi::sync::ResourceAccess kUav = rhi::sync::ResourceAccess::UAVCompute;

    const rhi::resource::BufferRef posBuf = createDispatchTestBuffer(
        "SwDispatchPos", static_cast<gp::UInt32>(positions.size() * 4u), 4u, positions.data(), kRaw, kSrv
    );
    const rhi::resource::BufferRef xformBuf =
        createDispatchTestBuffer("SwDispatchXform", sizeof(transform), sizeof(transform), &transform, kStruct, kSrv);
    const rhi::resource::BufferRef instBuf =
        createDispatchTestBuffer("SwDispatchInst", sizeof(instance), sizeof(instance), &instance, kStruct, kSrv);
    const rhi::resource::BufferRef meshletBuf = createDispatchTestBuffer(
        "SwDispatchMeshlets",
        kClusterCount * static_cast<gp::UInt32>(sizeof(rendercore::Meshlet)),
        sizeof(rendercore::Meshlet),
        meshlets.data(),
        kStruct,
        kSrv
    );
    const rhi::resource::BufferRef mVertBuf = createDispatchTestBuffer(
        "SwDispatchMVert", static_cast<gp::UInt32>(meshletVertices.size() * 4u), 4u, meshletVertices.data(), kRaw, kSrv
    );
    const rhi::resource::BufferRef mTriBuf = createDispatchTestBuffer(
        "SwDispatchMTri", static_cast<gp::UInt32>(meshletTriangles.size()), 4u, meshletTriangles.data(), kRaw, kSrv
    );
    const rhi::resource::BufferRef visClusterBuf = createDispatchTestBuffer(
        "SwDispatchVisClusters",
        kClusterCount * static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)),
        sizeof(rendercore::VisibleCluster),
        visibleClusters.data(),
        kStruct,
        kSrv
    );
    const rhi::resource::BufferRef swArgsBuf = createDispatchTestBuffer(
        "SwDispatchArgs",
        kSwRasterArgsUintsPerPass * 4u,
        4u,
        kSwClusterIndirectArgsReset,
        kStructRW | rhi::resource::BufferUsageFlags::DrawIndirect,
        kUav
    );
    const rhi::resource::BufferRef swIdxBuf =
        createDispatchTestBuffer("SwDispatchIndices", kClusterCount * 4u, 4u, nullptr, kStructRW, kUav);
    const rhi::resource::BufferRef swVisBuf =
        createDispatchTestBuffer("SwDispatchVis64", kWidth * kHeight * 8u, 8u, nullptr, kStructRW, kUav);
    ASSERT_TRUE(swArgsBuf.isValid() && swIdxBuf.isValid() && swVisBuf.isValid() && meshletBuf.isValid());

    const rhi::view::ViewDesc rawDesc =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rhi::view::ShaderResourceViewRef posSrv = rhi->createShaderResourceView(cmdList, posBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef mVertSrv = rhi->createShaderResourceView(cmdList, mVertBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef mTriSrv = rhi->createShaderResourceView(cmdList, mTriBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef xformSrv =
        createStructuredTestSrv(xformBuf.get(), sizeof(rendercore::PackedTransform3x4), 1u);
    const rhi::view::ShaderResourceViewRef instSrv =
        createStructuredTestSrv(instBuf.get(), sizeof(GpuSceneInstanceData), 1u);
    const rhi::view::ShaderResourceViewRef meshletSrv =
        createStructuredTestSrv(meshletBuf.get(), sizeof(rendercore::Meshlet), kClusterCount);
    const rhi::view::ShaderResourceViewRef visClusterSrv =
        createStructuredTestSrv(visClusterBuf.get(), sizeof(rendercore::VisibleCluster), kClusterCount);
    const rhi::view::ShaderResourceViewRef swIdxSrv = createStructuredTestSrv(swIdxBuf.get(), 4u, kClusterCount);
    const rhi::view::ShaderResourceViewRef swArgsSrv =
        createStructuredTestSrv(swArgsBuf.get(), 4u, kSwRasterArgsUintsPerPass);
    const rhi::view::UnorderedAccessViewRef swIdxUav = createStructuredTestUav(swIdxBuf.get(), 4u, kClusterCount);
    const rhi::view::UnorderedAccessViewRef swArgsUav =
        createStructuredTestUav(swArgsBuf.get(), 4u, kSwRasterArgsUintsPerPass);
    const rhi::view::UnorderedAccessViewRef swVisUav = createStructuredTestUav(swVisBuf.get(), 8u, kWidth * kHeight);

    // 1. Append every cluster through the shipped emitter helper.
    {
        const gp::UInt32 probeParams[4] = { kClusterCount, kClusterCount, 0u, 0u };
        cmdList.setComputePipelineState(appendPso.get());
        rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
        p.setShaderParameter(0u, 0u, sizeof(probeParams), probeParams);
        p.setUAVParameter(1u, swArgsUav.get());
        p.setUAVParameter(2u, swIdxUav.get());
        cmdList.setBatchedShaderParameters(appendCS.get(), p);
        cmdList.dispatchComputeShader((kClusterCount + 63u) / 64u, 1u, 1u);
    }
    // 2. Clear the 64-bit visibility buffer.
    {
        SwRasterParams clearParams{};
        clearParams.rasterParams[0] = kWidth;
        clearParams.rasterParams[1] = kHeight;
        cmdList.setComputePipelineState(clearPso.get());
        rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
        p.setShaderParameter(0u, 0u, sizeof(clearParams), &clearParams);
        p.setUAVParameter(1u, swVisUav.get());
        cmdList.setBatchedShaderParameters(clearCS.get(), p);
        cmdList.dispatchComputeShader((kWidth + 7u) / 8u, (kHeight + 7u) / 8u, 1u);
    }
    {
        const rhi::sync::TransitionInfo barriers[3] = {
            rhi::sync::TransitionInfo(
                swArgsBuf.get(), kUav, rhi::sync::ResourceAccess::IndirectArgs | rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(swIdxBuf.get(), kUav, kSrv),
            rhi::sync::TransitionInfo(swVisBuf.get(), kUav, kUav),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(barriers, 3u));
    }
    // 3. Rasterize from the wrapped args the appends left.
    {
        SwRasterParams rasterParams{};
        rasterParams.viewProj[0] = 1.0f;
        rasterParams.viewProj[5] = 1.0f;
        rasterParams.viewProj[10] = 1.0f;
        rasterParams.viewProj[15] = 1.0f;
        rasterParams.rasterParams[0] = kWidth;
        rasterParams.rasterParams[1] = kHeight;
        cmdList.setComputePipelineState(rasterPso.get());
        rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
        p.setShaderParameter(0u, 0u, sizeof(rasterParams), &rasterParams);
        p.setShaderResourceViewParameter(1u, posSrv.get());
        p.setShaderResourceViewParameter(2u, xformSrv.get());
        p.setShaderResourceViewParameter(3u, instSrv.get());
        p.setShaderResourceViewParameter(4u, meshletSrv.get());
        p.setShaderResourceViewParameter(5u, mVertSrv.get());
        p.setShaderResourceViewParameter(6u, mTriSrv.get());
        p.setShaderResourceViewParameter(7u, visClusterSrv.get());
        p.setShaderResourceViewParameter(8u, swIdxSrv.get());
        p.setUAVParameter(9u, swVisUav.get());
        p.setShaderResourceViewParameter(13u, swArgsSrv.get());
        cmdList.setBatchedShaderParameters(rasterCS.get(), p);
        cmdList.dispatchIndirectComputeShader(swArgsBuf.get(), 0u);
    }
    {
        const rhi::sync::TransitionInfo toRead[2] = {
            rhi::sync::TransitionInfo(
                swArgsBuf.get(),
                rhi::sync::ResourceAccess::IndirectArgs | rhi::sync::ResourceAccess::SRVCompute,
                rhi::sync::ResourceAccess::CopySrc
            ),
            rhi::sync::TransitionInfo(swVisBuf.get(), kUav, rhi::sync::ResourceAccess::CopySrc),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toRead, 2u));
    }
    cmdList.blockUntilGPUIdle(true);

    gp::UInt32 args[kSwRasterArgsUintsPerPass]{};
    readTestBuffer(swArgsBuf.get(), args, sizeof(args));
    const SwRasterDispatchGroups expectedGroups = getSwRasterDispatchGroups(kClusterCount);
    EXPECT_EQ(args[0], expectedGroups.x);
    EXPECT_EQ(args[1], expectedGroups.y);
    EXPECT_EQ(args[1], 2u);
    EXPECT_EQ(args[2], 1u);
    EXPECT_EQ(args[kSwRasterArgsClusterCountIndex], kClusterCount);

    gp::Vector<gp::UInt64> vis(kWidth * kHeight, 0ull);
    readTestBuffer(swVisBuf.get(), vis.data(), static_cast<gp::UInt32>(vis.size() * sizeof(gp::UInt64)));
    gp::UInt32 written = 0u;
    gp::UInt32 misplaced = 0u;
    for (gp::UInt32 pixel = 0u; pixel < kWidth * kHeight; ++pixel)
    {
        const gp::UInt32 visId = unpackVisBuffer64Id(vis[pixel]);
        if (isVisBufferValid(visId))
        {
            ++written;
            misplaced += unpackVisBufferClusterSlot(visId) != pixel ? 1u : 0u;
        }
    }
    EXPECT_EQ(written, kClusterCount);
    EXPECT_EQ(misplaced, 0u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief Live Vulkan test of AUDIT C.1.8: the shipped classifier never routes a cluster whose bounding cube crosses
///        the Reverse-Z near plane (or reaches behind the eye) to `MicropolyRaster.hlsl`, which does not clip.
TEST(SwRasterDispatchTest, NearPlaneStraddlingClustersNeverClassifyAsSoftwareOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    const rhi::shader::ComputeShaderRef classifyCS = createTestComputeShader(
        "/Engine/RendererTests/virtualgeometry/SwRasterClassifyProbe.hlsl", "mainCS", shaderc::ShaderModel::SM_6_6
    );
    ASSERT_TRUE(classifyCS.isValid());
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    const rhi::pipeline::ComputePipelineStateRef classifyPso = rhi->createComputePipelineState(classifyCS.get());
    ASSERT_TRUE(classifyPso.isValid());

    // Reverse-Z perspective, near 0.1 / far 100, looking down -Z (same matrix as `SwRaster.tests.cpp`).
    struct ClassifyParams
    {
        gp::Float32 viewProj[16]{};
        gp::Float32 viewportSize[4]{ 128.0f, 128.0f, 0.0f, 0.0f };
        gp::UInt32 probeParams[4]{};
    };

    ClassifyParams params{};
    params.viewProj[0] = 1.0f;
    params.viewProj[5] = 1.0f;
    params.viewProj[10] = 0.1f / (100.0f - 0.1f);
    params.viewProj[11] = -1.0f;
    params.viewProj[14] = (0.1f * 100.0f) / (100.0f - 0.1f);

    // xyz: center, w: radius. Expected routing per sphere below.
    const gp::Float32 spheres[][4] = {
        { 0.0f, 0.0f,  -2.0f, 0.01f }, // Tiny and far: software.
        { 0.0f, 0.0f,  -0.2f, 0.01f }, // Small, whole cube in front of the near plane: software.
        { 0.0f, 0.0f,  -0.1f, 0.01f }, // Straddles the near plane (corners at w = 0.09 and 0.11): hardware.
        { 0.0f, 0.0f, -0.05f, 0.01f }, // Between the eye and the near plane: hardware.
        { 0.0f, 0.0f,   0.0f, 0.01f }, // Around the eye: hardware.
        { 0.0f, 0.0f,   1.0f, 0.01f }, // Behind the eye: hardware.
    };
    const gp::UInt32 expected[] = { 1u, 1u, 0u, 0u, 0u, 0u };
    constexpr gp::UInt32 kSphereCount = static_cast<gp::UInt32>(sizeof(expected) / sizeof(expected[0]));
    static_assert(sizeof(spheres) == kSphereCount * 4u * sizeof(gp::Float32));
    params.probeParams[0] = kSphereCount;
    params.probeParams[1] = 124u;

    const rhi::resource::BufferRef sphereBuf = createDispatchTestBuffer(
        "SwClassifySpheres",
        sizeof(spheres),
        16u,
        spheres,
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef resultBuf = createDispatchTestBuffer(
        "SwClassifyResults",
        kSphereCount * 4u,
        4u,
        nullptr,
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess,
        rhi::sync::ResourceAccess::UAVCompute
    );
    ASSERT_TRUE(sphereBuf.isValid() && resultBuf.isValid());
    const rhi::view::ShaderResourceViewRef sphereSrv = createStructuredTestSrv(sphereBuf.get(), 16u, kSphereCount);
    const rhi::view::UnorderedAccessViewRef resultUav = createStructuredTestUav(resultBuf.get(), 4u, kSphereCount);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    cmdList.setComputePipelineState(classifyPso.get());
    rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
    p.setShaderParameter(0u, 0u, sizeof(params), &params);
    p.setShaderResourceViewParameter(1u, sphereSrv.get());
    p.setUAVParameter(2u, resultUav.get());
    cmdList.setBatchedShaderParameters(classifyCS.get(), p);
    cmdList.dispatchComputeShader(1u, 1u, 1u);
    const rhi::sync::TransitionInfo toRead(
        resultBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toRead, 1u));
    cmdList.blockUntilGPUIdle(true);

    gp::UInt32 results[kSphereCount]{};
    readTestBuffer(resultBuf.get(), results, sizeof(results));
    for (gp::UInt32 i = 0u; i < kSphereCount; ++i)
    {
        EXPECT_EQ(results[i], expected[i]) << "sphere " << i;
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
