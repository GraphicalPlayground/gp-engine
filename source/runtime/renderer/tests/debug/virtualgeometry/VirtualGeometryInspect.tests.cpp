// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/virtualgeometry/VirtualGeometryInspect.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"     // IWYU pragma: keep
#include "core/ResourceEnums.hpp"
#include "debug/ShaderPrint.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "geometry/ClusterPage.hpp"
#include "geometry/ClusterPageResidency.hpp"
#include "geometry/Meshlet.hpp"   // IWYU pragma: keep
#include "geometry/VisibleCluster.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/Texture.hpp"           // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "shaders/ComputeShader.hpp"       // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "sync/Transition.hpp"             // IWYU pragma: keep
#include "validation/ValidationRHI.hpp"    // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include "virtualgeometry/raster/RasterBins.hpp"
#include "visbuffer/VisibilityBuffer.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

[[nodiscard]] rhi::resource::BufferRef createInspectTestBuffer(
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

/// @brief Live Vulkan GPU test (P3.9): verifies pixel picking resolves exact cluster, triangle, instance, DAG group,
///        page, physical slot, material/shading bin, raster bin, LOD level, and HW/SW path, accumulates an exact
///        hierarchy/LOD-depth histogram, and emits ShaderPrint glyphs for the picked pixel.
TEST(VirtualGeometryInspectTest, PicksClusterGroupPageInstanceAndComputesLodHistogramOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    ASSERT_NE(rhi, nullptr);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef inspectCS = rhi->createComputeShader(
        compileTestShader(
            "debug/virtualgeometry/VirtualGeometryInspect.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute
        ),
        hash
    );
    ASSERT_TRUE(inspectCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef inspectPso = rhi->createComputePipelineState(inspectCS.get());
    ASSERT_TRUE(inspectPso.isValid());

    constexpr gp::UInt32 kExtent = 16u;
    constexpr gp::UInt32 kPixelCount = kExtent * kExtent;

    // Top-left 8x8 (64 px): cluster 0, tri 3 (LOD 0, HW opaque).
    // Top-right 8x8 (64 px): cluster 1, tri 5 (LOD 2, SW masked).
    // Bottom 16x8 (128 px): sky (0).
    gp::Vector<gp::UInt32> visData(kPixelCount, 0u);
    for (gp::UInt32 y = 0u; y < 8u; ++y)
    {
        for (gp::UInt32 x = 0u; x < kExtent; ++x)
        {
            visData[y * kExtent + x] = (x < 8u) ? packVisBufferId(0u, 3u) : packVisBufferId(1u, 5u);
        }
    }

    rendercore::VisibleCluster clusters[2]{};
    clusters[0].instanceIndex = 3u;
    clusters[0].meshletIndex = 0u;
    clusters[0].materialIndex = 1u;
    clusters[0].flags = (0u << rendercore::kVisibleClusterLodShift);

    clusters[1].instanceIndex = 9u;
    clusters[1].meshletIndex = 1u;
    clusters[1].materialIndex = 2u;
    clusters[1].flags = (2u << rendercore::kVisibleClusterLodShift) | rendercore::kVisibleClusterFlagSwRaster;

    rendercore::ClusterPageFixupEntry fixups[2]{};
    fixups[0].pageIndex = 2u;
    fixups[0].localClusterIndex = 0u;
    fixups[0].groupIndex = 7u;
    fixups[1].pageIndex = 4u;
    fixups[1].localClusterIndex = 1u;
    fixups[1].groupIndex = 11u;

    rendercore::PageResidencyEntry residency[5]{};
    residency[2].physicalSlot = 5u;
    residency[2].flags = rendercore::PageResidencyFlags::Pinned;
    residency[4].physicalSlot = 12u;
    residency[4].flags = rendercore::PageResidencyFlags::Resident;

    GpuMaterial materials[3]{};
    materials[1].textures2AndFlags[1] = 0u;
    materials[1].materialParams[2] = 0.0f;
    materials[2].textures2AndFlags[1] = static_cast<gp::UInt32>(GpuMaterialFlags::AlphaMasked);
    materials[2].materialParams[2] = 0.5f;

    constexpr rhi::resource::BufferUsageFlags kReadUsage =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    constexpr rhi::resource::BufferUsageFlags kRwUsage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                         rhi::resource::BufferUsageFlags::ShaderResource |
                                                         rhi::resource::BufferUsageFlags::UnorderedAccess;

    const rhi::resource::BufferRef visSeedBuf = createInspectTestBuffer(
        "VGVisSeed",
        kPixelCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
        static_cast<gp::UInt32>(sizeof(gp::UInt32)),
        visData.data(),
        kReadUsage,
        rhi::sync::ResourceAccess::CopySrc
    );
    const rhi::resource::TextureRef visTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VGVisTex", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), kVisBufferFormat
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(visTex.isValid());
    cmdList.copyBufferToTexture(visSeedBuf.get(), 0u, visTex.get());
    const rhi::sync::TransitionInfo visToSrv(
        visTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&visToSrv, 1u));

    const rhi::resource::BufferRef vcBuf = createInspectTestBuffer(
        "VGVC",
        sizeof(clusters),
        sizeof(rendercore::VisibleCluster),
        clusters,
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef fixupBuf = createInspectTestBuffer(
        "VGFixups",
        sizeof(fixups),
        sizeof(rendercore::ClusterPageFixupEntry),
        fixups,
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef resBuf = createInspectTestBuffer(
        "VGRes",
        sizeof(residency),
        sizeof(rendercore::PageResidencyEntry),
        residency,
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef matBuf = createInspectTestBuffer(
        "VGMat", sizeof(materials), sizeof(GpuMaterial), materials, kReadUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef outBuf = createInspectTestBuffer(
        "VGOut",
        sizeof(VirtualGeometryInspectData),
        sizeof(gp::UInt32),
        nullptr,
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef printBuf = createInspectTestBuffer(
        "VGPrint",
        kShaderPrintBufferWords * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
        sizeof(gp::UInt32),
        nullptr,
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );

    const auto makeSrv = [rhi, &cmdList](
                             rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count
                         ) -> rhi::view::ShaderResourceViewRef
    {
        return rhi->createShaderResourceView(
            cmdList,
            buf,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };
    const rhi::view::ShaderResourceViewRef visSrv = rhi->createShaderResourceView(
        cmdList,
        visTex.get(),
        rhi::view::ViewDesc::createTextureSRV().setDimension(rhi::resource::TextureDimension::Texture2D).asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef vcSrv = makeSrv(vcBuf.get(), sizeof(rendercore::VisibleCluster), 2u);
    const rhi::view::ShaderResourceViewRef fixupSrv =
        makeSrv(fixupBuf.get(), sizeof(rendercore::ClusterPageFixupEntry), 2u);
    const rhi::view::ShaderResourceViewRef resSrv = makeSrv(resBuf.get(), sizeof(rendercore::PageResidencyEntry), 5u);
    const rhi::view::ShaderResourceViewRef matSrv = makeSrv(matBuf.get(), sizeof(GpuMaterial), 3u);
    const rhi::view::UnorderedAccessViewRef outUav = rhi->createUnorderedAccessView(
        cmdList,
        outBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(gp::UInt32))
            .setNumElements(kVirtualGeometryInspectUintCount)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef printUav = rhi->createUnorderedAccessView(
        cmdList,
        printBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(sizeof(gp::UInt32))
            .setNumElements(kShaderPrintBufferWords)
            .asViewDesc()
    );

    // Pick pixel (12, 4) inside top-right SW masked cluster 1.
    VirtualGeometryInspectParams params{};
    params.dimensions[0] = kExtent;
    params.dimensions[1] = kExtent;
    params.dimensions[2] = 12u;
    params.dimensions[3] = 4u;
    params.flags[0] = 1u;   // enableShaderPrint
    params.flags[1] = 1u;   // hasPageFixups

    cmdList.setComputePipelineState(inspectPso.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        sp.setShaderResourceViewParameter(1u, visSrv.get());
        sp.setShaderResourceViewParameter(2u, vcSrv.get());
        sp.setShaderResourceViewParameter(3u, fixupSrv.get());
        sp.setShaderResourceViewParameter(4u, resSrv.get());
        sp.setShaderResourceViewParameter(5u, matSrv.get());
        sp.setUAVParameter(6u, outUav.get());
        sp.setUAVParameter(7u, printUav.get());
        cmdList.setBatchedShaderParameters(inspectCS.get(), sp);
    }
    cmdList.dispatchComputeShader(
        kExtent / kVirtualGeometryInspectTileSize, kExtent / kVirtualGeometryInspectTileSize, 1u
    );

    const rhi::sync::TransitionInfo toRead[2] = {
        rhi::sync::TransitionInfo(
            outBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            printBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toRead, 2u));
    cmdList.blockUntilGPUIdle(true);

    VirtualGeometryInspectData result{};
    {
        void* const p = cmdList.lockBuffer(outBuf.get(), 0u, sizeof(result), rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(p, nullptr);
        gp::memory::copyMemory(&result, p, sizeof(result));
        cmdList.unlockBuffer(outBuf.get());
    }

    gp::UInt32 printHeader[4]{};
    {
        void* const p =
            cmdList.lockBuffer(printBuf.get(), 0u, sizeof(printHeader), rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(p, nullptr);
        gp::memory::copyMemory(printHeader, p, sizeof(printHeader));
        cmdList.unlockBuffer(printBuf.get());
    }

    EXPECT_EQ(result.pick.valid, 1u);
    EXPECT_EQ(result.pick.pixelX, 12u);
    EXPECT_EQ(result.pick.pixelY, 4u);
    EXPECT_EQ(result.pick.clusterSlot, 1u);
    EXPECT_EQ(result.pick.triangleId, 5u);
    EXPECT_EQ(result.pick.instanceIndex, 9u);
    EXPECT_EQ(result.pick.meshletIndex, 1u);
    EXPECT_EQ(result.pick.groupIndex, 11u);
    EXPECT_EQ(result.pick.pageIndex, 4u);
    EXPECT_EQ(result.pick.physicalSlot, 12u);
    EXPECT_EQ(result.pick.pageFlags, static_cast<gp::UInt32>(rendercore::PageResidencyFlags::Resident));
    EXPECT_EQ(result.pick.materialIndex, 2u);
    EXPECT_EQ(result.pick.rasterBin, static_cast<gp::UInt32>(RasterBinKind::Masked));
    EXPECT_EQ(result.pick.lodLevel, 2u);
    EXPECT_EQ(result.pick.isSwRaster, 1u);

    EXPECT_EQ(result.lodHistogram[0], 64u);
    EXPECT_EQ(result.lodHistogram[1], 0u);
    EXPECT_EQ(result.lodHistogram[2], 64u);
    for (gp::UInt32 i = 3u; i < kVirtualGeometryMaxLodBuckets; ++i)
    {
        EXPECT_EQ(result.lodHistogram[i], 0u);
    }

    // ShaderPrint emitted crosshair '+' + 'C:1 L:2 I:9' glyphs.
    EXPECT_GT(printHeader[1], 0u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
