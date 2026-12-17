// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/raster/RasterBins.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "../../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ResourceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "geometry/Meshlet.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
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

namespace
{

[[nodiscard]] rhi::resource::BufferRef createRasterBinTestBuffer(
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

void makeTestViewProj(gp::Float32 (&outVP)[16]) noexcept
{
    constexpr gp::Float32 kNear = 0.1f;
    constexpr gp::Float32 kFar = 100.0f;
    gp::memory::setMemory(outVP, 0, sizeof(outVP));
    outVP[0] = 1.0f;
    outVP[5] = 1.0f;
    outVP[10] = kNear / (kFar - kNear);
    outVP[11] = -1.0f;
    outVP[14] = (kNear * kFar) / (kFar - kNear);
}

}   // namespace

/// @brief CPU contract: `classifyClusterRasterBin` routes opaque clusters to `FixedFunction` and alpha-masked clusters
///        (via meshlet flag or material flag) to `Masked`.
TEST(RasterBinsTest, ClassifyClusterRasterBinRoutesOpaqueAndMasked)
{
    const gp::UInt32 kMeshletMasked = static_cast<gp::UInt32>(rendercore::MeshletFlags::AlphaMasked);
    const gp::UInt32 kMaterialMasked = static_cast<gp::UInt32>(GpuMaterialFlags::AlphaMasked);

    EXPECT_EQ(classifyClusterRasterBin(0u, 0u), RasterBinKind::FixedFunction);
    EXPECT_EQ(classifyClusterRasterBin(kMeshletMasked, 0u), RasterBinKind::Masked);
    EXPECT_EQ(classifyClusterRasterBin(0u, kMaterialMasked), RasterBinKind::Masked);
    EXPECT_EQ(classifyClusterRasterBin(kMeshletMasked, kMaterialMasked), RasterBinKind::Masked);

    const gp::UInt32 compiledShaders[kMaxCompiledRasterShaders] = { 3u, 9u };
    EXPECT_EQ(classifyClusterRasterBin(kMeshletMasked, kMaterialMasked, 9u, compiledShaders), RasterBinKind::Compiled);
    EXPECT_EQ(classifyClusterRasterBin(0u, 0u, 4u, compiledShaders), RasterBinKind::FixedFunction);
    EXPECT_EQ(classifyClusterRasterBin(0u, kMaterialMasked, 0u, compiledShaders), RasterBinKind::Masked);
}

/// @brief CPU contract: `SwRasterPermutationDomain` compiles once and specializes `kSpecAlphaMasked` (ID 0).
TEST(RasterBinsTest, SwRasterPermutationDomainIsBoundedSpecializationOnly)
{
    const SwRasterPermutationDomain fixedDomain = makeSwRasterDomain(RasterBinKind::FixedFunction);
    const SwRasterPermutationDomain maskedDomain = makeSwRasterDomain(RasterBinKind::Masked);

    EXPECT_EQ(fixedDomain.toCompilePermutationId(), 0u);
    EXPECT_EQ(maskedDomain.toCompilePermutationId(), 0u);
    EXPECT_NE(fixedDomain.toSpecializationId(), maskedDomain.toSpecializationId());

    rhi::shader::SpecializationContainer fixedSpecs{};
    rhi::shader::SpecializationContainer maskedSpecs{};
    fixedDomain.collectSpecializationConstants(fixedSpecs);
    maskedDomain.collectSpecializationConstants(maskedSpecs);
    ASSERT_EQ(fixedSpecs.size(), 1u);
    ASSERT_EQ(maskedSpecs.size(), 1u);
    EXPECT_EQ(fixedSpecs[0], 0u);
    EXPECT_EQ(maskedSpecs[0], 1u);
}

/// @brief Live Vulkan GPU test: `RasterBinBuild.hlsl` (`prepareCS` -> `binHwCS` + `binSwCS`) separates a mixed batch
///        of opaque and alpha-masked HW & SW clusters with exact counts and zero drops.
TEST(RasterBinsTest, RasterBinBuildPartitionsHwAndSwClusters)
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
    const rhi::shader::ComputeShaderRef prepCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/RasterBinBuild.hlsl",
            "prepareCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_0,
            "GP_RASTER_BIN_ENTRY_PREPARE"
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef hwCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/RasterBinBuild.hlsl", "binHwCS", rhi::shader::ShaderFrequency::Compute
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef swCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/RasterBinBuild.hlsl",
            "binSwCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_0,
            "GP_RASTER_BIN_ENTRY_SW"
        ),
        hash
    );
    ASSERT_TRUE(prepCS.isValid() && hwCS.isValid() && swCS.isValid());

    const rhi::pipeline::ComputePipelineStateRef prepPso = rhi->createComputePipelineState(prepCS.get());
    const rhi::pipeline::ComputePipelineStateRef hwPso = rhi->createComputePipelineState(hwCS.get());
    const rhi::pipeline::ComputePipelineStateRef swPso = rhi->createComputePipelineState(swCS.get());
    ASSERT_TRUE(prepPso.isValid() && hwPso.isValid() && swPso.isValid());

    constexpr gp::UInt32 kMaxClusters = 16u;
    constexpr gp::UInt32 kUintStride = static_cast<gp::UInt32>(sizeof(gp::UInt32));
    constexpr gp::UInt32 kDrawStride = static_cast<gp::UInt32>(sizeof(rhi::command::DrawIndirectParameters));
    constexpr rhi::resource::BufferUsageFlags kReadUsage =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    constexpr rhi::resource::BufferUsageFlags kRwIndirectUsage =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource |
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::DrawIndirect;

    // 4 materials: [0] opaque, [1] alpha-masked via flag, [2] alpha-masked via alphaCutoff > 0, [3] compiled shader 7
    // (also flagged masked: the compiled bin wins).
    GpuMaterial materials[4]{};
    materials[0].textures2AndFlags[1] = 0u;
    materials[0].materialParams[2] = 0.0f;
    materials[1].textures2AndFlags[1] = static_cast<gp::UInt32>(GpuMaterialFlags::AlphaMasked);
    materials[1].materialParams[2] = 0.5f;
    materials[2].textures2AndFlags[1] = 0u;
    materials[2].materialParams[2] = 0.4f;
    materials[3].textures2AndFlags[1] = static_cast<gp::UInt32>(GpuMaterialFlags::AlphaMasked);
    materials[3].reserved[1] = 7u;

    // 6 visible clusters:
    //   HW: slot 0 (opaque), slot 1 (meshlet flag masked), slot 2 (material flag masked)
    //   SW: slot 3 (opaque), slot 4 (material alphaCutoff > 0 masked), slot 5 (meshlet flag masked)
    //   Compiled: slot 6 (HW) and slot 7 (SW, moved to the HW compiled list)
    rendercore::VisibleCluster clusters[8]{};
    clusters[0] = { 0u, 0u, 0u, 0u };
    clusters[1] = { 0u, 1u, 0u, static_cast<gp::UInt32>(rendercore::MeshletFlags::AlphaMasked) };
    clusters[2] = { 0u, 2u, 1u, 0u };
    clusters[3] = { 0u, 3u, 0u, 0u };
    clusters[4] = { 0u, 4u, 2u, 0u };
    clusters[5] = { 0u, 5u, 0u, static_cast<gp::UInt32>(rendercore::MeshletFlags::AlphaMasked) };
    clusters[6] = { 0u, 6u, 3u, 0u };
    clusters[7] = { 0u, 7u, 3u, 0u };

    rhi::command::DrawIndirectParameters inHwArgsData[4]{};
    inHwArgsData[0] = { 12u, 1u, 0u, 0u };
    inHwArgsData[1] = { 18u, 1u, 0u, 1u };
    inHwArgsData[2] = { 24u, 1u, 0u, 2u };
    inHwArgsData[3] = { 30u, 1u, 0u, 6u };
    const gp::UInt32 inHwCountsData[kClusterCullCountSlotCount] = { 4u, 0u, 0u, 0u, 0u, 0u };

    const gp::UInt32 inSwIndicesData[4] = { 3u, 4u, 5u, 7u };
    const gp::UInt32 inSwArgsData[kSwClusterIndirectArgsUintCount] = { 4u, 1u, 1u, 4u, 0u, 1u, 1u, 0u };

    const rhi::resource::BufferRef matBuf = createRasterBinTestBuffer(
        "RBMaterials",
        sizeof(materials),
        sizeof(GpuMaterial),
        materials,
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef vcBuf = createRasterBinTestBuffer(
        "RBVisibleClusters",
        sizeof(clusters),
        sizeof(rendercore::VisibleCluster),
        clusters,
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef inHwArgsBuf = createRasterBinTestBuffer(
        "RBInHwArgs", sizeof(inHwArgsData), kDrawStride, inHwArgsData, kReadUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef inHwCountsBuf = createRasterBinTestBuffer(
        "RBInHwCounts",
        sizeof(inHwCountsData),
        kUintStride,
        inHwCountsData,
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef inSwIdxBuf = createRasterBinTestBuffer(
        "RBInSwIdx",
        sizeof(inSwIndicesData),
        kUintStride,
        inSwIndicesData,
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef inSwArgsBuf = createRasterBinTestBuffer(
        "RBInSwArgs", sizeof(inSwArgsData), kUintStride, inSwArgsData, kReadUsage, rhi::sync::ResourceAccess::SRVCompute
    );

    const rhi::resource::BufferRef outHwFixedBuf = createRasterBinTestBuffer(
        "RBOutHwFixed",
        kMaxClusters * kDrawStride,
        kDrawStride,
        nullptr,
        kRwIndirectUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef outHwMaskedBuf = createRasterBinTestBuffer(
        "RBOutHwMasked",
        kMaxClusters * kDrawStride,
        kDrawStride,
        nullptr,
        kRwIndirectUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef outHwCompiledBuf = createRasterBinTestBuffer(
        "RBOutHwCompiled",
        kMaxClusters * kDrawStride,
        kDrawStride,
        nullptr,
        kRwIndirectUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef outHwCountsBuf = createRasterBinTestBuffer(
        "RBOutHwCounts",
        kHwRasterBinCountUintCount * kUintStride,
        kUintStride,
        nullptr,
        kRwIndirectUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef outSwFixedBuf = createRasterBinTestBuffer(
        "RBOutSwFixed",
        kMaxClusters * kUintStride,
        kUintStride,
        nullptr,
        kRwIndirectUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef outSwMaskedBuf = createRasterBinTestBuffer(
        "RBOutSwMasked",
        kMaxClusters * kUintStride,
        kUintStride,
        nullptr,
        kRwIndirectUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef outSwArgsBuf = createRasterBinTestBuffer(
        "RBOutSwArgs",
        kSwRasterBinArgsUintCount * kUintStride,
        kUintStride,
        nullptr,
        kRwIndirectUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rhi::resource::BufferRef dispatchArgsBuf = createRasterBinTestBuffer(
        "RBDispatchArgs",
        6u * kUintStride,
        kUintStride,
        nullptr,
        kRwIndirectUsage,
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
    const auto makeUav = [rhi, &cmdList](
                             rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 count
                         ) -> rhi::view::UnorderedAccessViewRef
    {
        return rhi->createUnorderedAccessView(
            cmdList,
            buf,
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };

    const rhi::view::ShaderResourceViewRef matSrv = makeSrv(matBuf.get(), sizeof(GpuMaterial), 4u);
    const rhi::view::ShaderResourceViewRef vcSrv = makeSrv(vcBuf.get(), sizeof(rendercore::VisibleCluster), 8u);
    const rhi::view::ShaderResourceViewRef inHwArgsSrv = makeSrv(inHwArgsBuf.get(), kDrawStride, 4u);
    const rhi::view::ShaderResourceViewRef inHwCountsSrv =
        makeSrv(inHwCountsBuf.get(), kUintStride, kClusterCullCountSlotCount);
    const rhi::view::ShaderResourceViewRef inSwIdxSrv = makeSrv(inSwIdxBuf.get(), kUintStride, 4u);
    const rhi::view::ShaderResourceViewRef inSwArgsSrv =
        makeSrv(inSwArgsBuf.get(), kUintStride, kSwClusterIndirectArgsUintCount);

    const rhi::view::UnorderedAccessViewRef outHwFixedUav = makeUav(outHwFixedBuf.get(), kDrawStride, kMaxClusters);
    const rhi::view::UnorderedAccessViewRef outHwMaskedUav = makeUav(outHwMaskedBuf.get(), kDrawStride, kMaxClusters);
    const rhi::view::UnorderedAccessViewRef outHwCompiledUav =
        makeUav(outHwCompiledBuf.get(), kDrawStride, kMaxClusters);
    const rhi::view::UnorderedAccessViewRef outHwCountsUav =
        makeUav(outHwCountsBuf.get(), kUintStride, kHwRasterBinCountUintCount);
    const rhi::view::UnorderedAccessViewRef outSwFixedUav = makeUav(outSwFixedBuf.get(), kUintStride, kMaxClusters);
    const rhi::view::UnorderedAccessViewRef outSwMaskedUav = makeUav(outSwMaskedBuf.get(), kUintStride, kMaxClusters);
    const rhi::view::UnorderedAccessViewRef outSwArgsUav =
        makeUav(outSwArgsBuf.get(), kUintStride, kSwRasterBinArgsUintCount);
    const rhi::view::UnorderedAccessViewRef dispatchArgsUav = makeUav(dispatchArgsBuf.get(), kUintStride, 6u);

    RasterBinBuildParams paramsData{};
    paramsData.params[0] = kMaxClusters;
    paramsData.params[1] = 0u;
    paramsData.params[2] = 0u;
    paramsData.compiledShaders[0] = 7u;

    // 1. Prepare pass.
    cmdList.setComputePipelineState(prepPso.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(paramsData)), &paramsData);
        sp.setShaderResourceViewParameter(1u, inHwCountsSrv.get());
        sp.setShaderResourceViewParameter(2u, inSwArgsSrv.get());
        sp.setUAVParameter(3u, outHwCountsUav.get());
        sp.setUAVParameter(4u, outSwArgsUav.get());
        sp.setUAVParameter(5u, dispatchArgsUav.get());
        cmdList.setBatchedShaderParameters(prepCS.get(), sp);
    }
    cmdList.dispatchComputeShader(1u, 1u, 1u);

    const rhi::sync::TransitionInfo prepBarriers[3] = {
        rhi::sync::TransitionInfo(
            dispatchArgsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::IndirectArgs
        ),
        rhi::sync::TransitionInfo(
            outHwCountsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
        ),
        rhi::sync::TransitionInfo(
            outSwArgsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(prepBarriers, 3u));

    // 2. Bin HW clusters (indirect).
    cmdList.setComputePipelineState(hwPso.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(paramsData)), &paramsData);
        sp.setShaderResourceViewParameter(1u, inHwArgsSrv.get());
        sp.setShaderResourceViewParameter(2u, inHwCountsSrv.get());
        sp.setShaderResourceViewParameter(3u, vcSrv.get());
        sp.setShaderResourceViewParameter(4u, matSrv.get());
        sp.setUAVParameter(5u, outHwFixedUav.get());
        sp.setUAVParameter(6u, outHwMaskedUav.get());
        sp.setUAVParameter(7u, outHwCountsUav.get());
        sp.setUAVParameter(8u, outHwCompiledUav.get());
        cmdList.setBatchedShaderParameters(hwCS.get(), sp);
    }
    cmdList.dispatchIndirectComputeShader(dispatchArgsBuf.get(), 0u);

    // 3. Bin SW clusters (indirect).
    cmdList.setComputePipelineState(swPso.get());
    {
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(paramsData)), &paramsData);
        sp.setShaderResourceViewParameter(1u, inSwIdxSrv.get());
        sp.setShaderResourceViewParameter(2u, inSwArgsSrv.get());
        sp.setShaderResourceViewParameter(3u, vcSrv.get());
        sp.setShaderResourceViewParameter(4u, matSrv.get());
        sp.setUAVParameter(5u, outSwFixedUav.get());
        sp.setUAVParameter(6u, outSwMaskedUav.get());
        sp.setUAVParameter(7u, outSwArgsUav.get());
        sp.setUAVParameter(8u, outHwCompiledUav.get());
        sp.setUAVParameter(9u, outHwCountsUav.get());
        cmdList.setBatchedShaderParameters(swCS.get(), sp);
    }
    cmdList.dispatchIndirectComputeShader(dispatchArgsBuf.get(), 3u * kUintStride);

    const rhi::sync::TransitionInfo toRead[7] = {
        rhi::sync::TransitionInfo(
            outHwCompiledBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            outHwCountsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            outHwFixedBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            outHwMaskedBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            outSwArgsBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            outSwFixedBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            outSwMaskedBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toRead, 7u));
    cmdList.blockUntilGPUIdle(true);

    const auto readback = [&cmdList](rhi::resource::Buffer* const src, const gp::UInt32 byteSize, void* const dst)
    {
        void* const mapped = cmdList.lockBuffer(src, 0u, byteSize, rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(dst, mapped, byteSize);
        cmdList.unlockBuffer(src);
    };

    gp::UInt32 hwCounts[kHwRasterBinCountUintCount]{};
    rhi::command::DrawIndirectParameters hwFixed[kMaxClusters]{};
    rhi::command::DrawIndirectParameters hwMasked[kMaxClusters]{};
    gp::UInt32 swArgs[kSwRasterBinArgsUintCount]{};
    gp::UInt32 swFixed[kMaxClusters]{};
    gp::UInt32 swMasked[kMaxClusters]{};
    rhi::command::DrawIndirectParameters hwCompiled[kMaxClusters]{};

    readback(outHwCountsBuf.get(), sizeof(hwCounts), hwCounts);
    readback(outHwFixedBuf.get(), sizeof(hwFixed), hwFixed);
    readback(outHwMaskedBuf.get(), sizeof(hwMasked), hwMasked);
    readback(outSwArgsBuf.get(), sizeof(swArgs), swArgs);
    readback(outSwFixedBuf.get(), sizeof(swFixed), swFixed);
    readback(outSwMaskedBuf.get(), sizeof(swMasked), swMasked);
    readback(outHwCompiledBuf.get(), sizeof(hwCompiled), hwCompiled);

    // HW counts: Fixed = 1 ({1,1,1,0}), Masked = 2 ({2,1,1,0}).
    EXPECT_EQ(hwCounts[0], 1u);
    EXPECT_EQ(hwCounts[1], 1u);
    EXPECT_EQ(hwCounts[2], 1u);
    EXPECT_EQ(hwCounts[4], 2u);
    EXPECT_EQ(hwCounts[5], 1u);
    EXPECT_EQ(hwCounts[6], 1u);

    EXPECT_EQ(hwFixed[0].startInstanceLocation, 0u);
    EXPECT_EQ(hwFixed[0].vertexCountPerInstance, 12u);

    const gp::UInt32 hwMaskedSum = hwMasked[0].startInstanceLocation + hwMasked[1].startInstanceLocation;
    EXPECT_EQ(hwMaskedSum, 1u + 2u);
    EXPECT_NE(hwMasked[0].startInstanceLocation, hwMasked[1].startInstanceLocation);

    // SW counts: Fixed = 1 (slot 3), Masked = 2 (slots 4 and 5).
    EXPECT_EQ(swArgs[0], 1u);
    EXPECT_EQ(swArgs[1], 1u);
    EXPECT_EQ(swArgs[2], 1u);
    EXPECT_EQ(swArgs[3], 1u);
    EXPECT_EQ(swArgs[4], 2u);
    EXPECT_EQ(swArgs[5], 1u);
    EXPECT_EQ(swArgs[6], 1u);
    EXPECT_EQ(swArgs[7], 2u);

    EXPECT_EQ(swFixed[0], 3u);
    const gp::UInt32 swMaskedSum = swMasked[0] + swMasked[1];
    EXPECT_EQ(swMaskedSum, 4u + 5u);
    EXPECT_NE(swMasked[0], swMasked[1]);

    // Compiled: HW slot 6 keeps its args; SW slot 7 becomes a full-size HW draw. Neither reaches the SW bins.
    EXPECT_EQ(hwCounts[8], 2u);
    EXPECT_EQ(swArgs[11], 0u);
    const bool isHwFirst = hwCompiled[0].startInstanceLocation == 6u;
    const rhi::command::DrawIndirectParameters& fromHw = isHwFirst ? hwCompiled[0] : hwCompiled[1];
    const rhi::command::DrawIndirectParameters& fromSw = isHwFirst ? hwCompiled[1] : hwCompiled[0];
    EXPECT_EQ(fromHw.startInstanceLocation, 6u);
    EXPECT_EQ(fromHw.vertexCountPerInstance, 30u);
    EXPECT_EQ(fromSw.startInstanceLocation, 7u);
    EXPECT_EQ(fromSw.vertexCountPerInstance, rendercore::kMaxMeshletTriangles * 3u);
    EXPECT_EQ(fromSw.instanceCount, 1u);
}

/// @brief Live Vulkan GPU test: `MicropolyRaster.hlsl` specialized with `kSpecAlphaMasked = 1` discards transparent
///        texels (`u < 0.5`) and writes opaque texels (`u >= 0.5`), while `kSpecAlphaMasked = 0` writes every covered
///        pixel without paying for alpha masking.
TEST(RasterBinsTest, SwRasterMaskedDiscardsTransparentTexelsOpaqueIgnoresAlpha)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable";
    }
    if (!rhi::getRHIGlobals().supportsBufferAtomicInt64)
    {
        GTEST_SKIP() << "64-bit buffer atomics unavailable";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    ASSERT_NE(rhi, nullptr);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef clearCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/MicropolyRaster.hlsl",
            "clearCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef rasterCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/MicropolyRaster.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(clearCS.isValid() && rasterCS.isValid());

    rhi::shader::SpecializationContainer fixedSpecs{};
    rhi::shader::SpecializationContainer maskedSpecs{};
    makeSwRasterDomain(RasterBinKind::FixedFunction).collectSpecializationConstants(fixedSpecs);
    makeSwRasterDomain(RasterBinKind::Masked).collectSpecializationConstants(maskedSpecs);

    rhi::pipeline::ComputePipelineStateInitializer opaqueInit{};
    opaqueInit.computeShader = rasterCS.get();
    opaqueInit.specializationConstants = fixedSpecs;
    rhi::pipeline::ComputePipelineStateInitializer maskedInit{};
    maskedInit.computeShader = rasterCS.get();
    maskedInit.specializationConstants = maskedSpecs;

    const rhi::pipeline::ComputePipelineStateRef clearPso = rhi->createComputePipelineState(clearCS.get());
    const rhi::pipeline::ComputePipelineStateRef opaquePso = rhi->createComputePipelineState(opaqueInit);
    const rhi::pipeline::ComputePipelineStateRef maskedPso = rhi->createComputePipelineState(maskedInit);
    ASSERT_TRUE(clearPso.isValid() && opaquePso.isValid() && maskedPso.isValid());

    // 2x1 bindless alpha texture: left texel (u < 0.5) alpha=0, right texel (u >= 0.5) alpha=255.
    const rhi::resource::TextureRef alphaTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D("SwAlphaMask", 2, 1, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(alphaTex.isValid());
    {
        rhi::resource::TextureLockArgs lockArgs{};
        lockArgs.texture = alphaTex.get();
        lockArgs.mipIndex = 0u;
        lockArgs.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
        ASSERT_NE(locked.data, nullptr);
        const gp::UInt8 texels[8] = { 255u, 255u, 255u, 0u, 255u, 255u, 255u, 255u };
        gp::memory::copyMemory(locked.data, texels, sizeof(texels));
        rhi->unlockTexture(cmdList, lockArgs);
        const rhi::sync::TransitionInfo tr(
            alphaTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }
    const gp::UInt32 alphaSlot = alphaTex->getDefaultBindlessHandle().getIndex();

    const rhi::pipeline::SamplerStateRef pointSampler = rhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Point,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    ASSERT_TRUE(pointSampler.isValid());

    // Quad at z = -2.0 covering NDC [-0.5, +0.5]^2 with UVs [0, 1]^2.
    constexpr gp::UInt32 kWidth = 32u;
    constexpr gp::UInt32 kHeight = 32u;
    constexpr gp::UInt32 kPixelCount = kWidth * kHeight;

    const gp::Float32 positions[4u * 3u] = {
        -1.0f, -1.0f, -2.0f, 1.0f, -1.0f, -2.0f, 1.0f, 1.0f, -2.0f, -1.0f, 1.0f, -2.0f,
    };
    const gp::UInt32 uv0[4u] = { 0x00000000u, 0x0000FFFFu, 0xFFFFFFFFu, 0xFFFF0000u };
    const gp::UInt32 meshletVertices[4u] = { 0u, 1u, 2u, 3u };
    const gp::UInt8 meshletTriangles[8u] = { 0u, 1u, 2u, 0u, 2u, 3u, 0u, 0u };

    rendercore::Meshlet meshlet{};
    meshlet.vertexOffset = 0u;
    meshlet.triangleOffset = 0u;
    meshlet.vertexCount = 4u;
    meshlet.triangleCount = 2u;
    meshlet.flags = rendercore::MeshletFlags::LeafCluster | rendercore::MeshletFlags::AlphaMasked;

    const rendercore::PackedTransform3x4 worldFromLocal{};
    GpuSceneInstanceData instance{};
    instance.uv0ScaleBias[0] = 1.0f;
    instance.uv0ScaleBias[1] = 1.0f;
    instance.uv0ScaleBias[2] = 0.0f;
    instance.uv0ScaleBias[3] = 0.0f;

    rendercore::VisibleCluster vc{};
    vc.instanceIndex = 0u;
    vc.meshletIndex = 0u;
    vc.materialIndex = 0u;
    vc.flags = static_cast<gp::UInt32>(rendercore::MeshletFlags::AlphaMasked);

    GpuMaterial mat{};
    mat.baseColorFactor[0] = 1.0f;
    mat.baseColorFactor[1] = 1.0f;
    mat.baseColorFactor[2] = 1.0f;
    mat.baseColorFactor[3] = 1.0f;
    mat.textures0[0] = alphaSlot;
    mat.materialParams[2] = 0.5f;   // alphaCutoff
    mat.textures2AndFlags[1] = static_cast<gp::UInt32>(GpuMaterialFlags::AlphaMasked);

    const gp::UInt32 swIndices[1] = { 0u };
    const gp::UInt32 swArgs[4] = { 1u, 1u, 1u, 1u };
    const gp::UInt32 dummyUint[4] = { 0u, 0u, 0u, 0u };

    constexpr rhi::resource::BufferUsageFlags kReadUsage =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    constexpr rhi::resource::BufferUsageFlags kRawUsage =
        rhi::resource::BufferUsageFlags::ByteAddressBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    constexpr rhi::resource::BufferUsageFlags kRwUsage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                         rhi::resource::BufferUsageFlags::ShaderResource |
                                                         rhi::resource::BufferUsageFlags::UnorderedAccess;

    const rhi::resource::BufferRef posBuf = createRasterBinTestBuffer(
        "SwPos", sizeof(positions), 4u, positions, kRawUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef uvBuf =
        createRasterBinTestBuffer("SwUV", sizeof(uv0), 4u, uv0, kRawUsage, rhi::sync::ResourceAccess::SRVCompute);
    const rhi::resource::BufferRef xformBuf = createRasterBinTestBuffer(
        "SwXform",
        sizeof(worldFromLocal),
        sizeof(rendercore::PackedTransform3x4),
        &worldFromLocal,
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef instBuf = createRasterBinTestBuffer(
        "SwInst",
        sizeof(instance),
        sizeof(GpuSceneInstanceData),
        &instance,
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef meshletBuf = createRasterBinTestBuffer(
        "SwMeshlet",
        sizeof(meshlet),
        sizeof(rendercore::Meshlet),
        &meshlet,
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef mvBuf = createRasterBinTestBuffer(
        "SwMV", sizeof(meshletVertices), 4u, meshletVertices, kRawUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef mtBuf = createRasterBinTestBuffer(
        "SwMT", sizeof(meshletTriangles), 4u, meshletTriangles, kRawUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef vcBuf = createRasterBinTestBuffer(
        "SwVC", sizeof(vc), sizeof(rendercore::VisibleCluster), &vc, kReadUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef swIdxBuf = createRasterBinTestBuffer(
        "SwIdx", sizeof(swIndices), 4u, swIndices, kReadUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef swArgsBuf = createRasterBinTestBuffer(
        "SwArgs", sizeof(swArgs), 4u, swArgs, kReadUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef matBuf = createRasterBinTestBuffer(
        "SwMat", sizeof(mat), sizeof(GpuMaterial), &mat, kReadUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef dummyRawBuf = createRasterBinTestBuffer(
        "SwDummyRaw", sizeof(dummyUint), 4u, dummyUint, kRawUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef dummyFixupBuf =
        createRasterBinTestBuffer("SwDummyFixup", 16u, 16u, nullptr, kReadUsage, rhi::sync::ResourceAccess::SRVCompute);
    const rhi::resource::BufferRef dummyResBuf =
        createRasterBinTestBuffer("SwDummyRes", 16u, 16u, nullptr, kReadUsage, rhi::sync::ResourceAccess::SRVCompute);
    const rhi::resource::BufferRef visBuf = createRasterBinTestBuffer(
        "SwVis64",
        kPixelCount * static_cast<gp::UInt32>(sizeof(gp::UInt64)),
        static_cast<gp::UInt32>(sizeof(gp::UInt64)),
        nullptr,
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );

    SwRasterParams rasterParams{};
    makeTestViewProj(rasterParams.viewProj);
    rasterParams.rasterParams[0] = kWidth;
    rasterParams.rasterParams[1] = kHeight;
    rasterParams.rasterParams[2] = 0u;
    rasterParams.rasterParams[3] = 0u;

    const rhi::view::ViewDesc rawDesc =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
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

    const rhi::view::ShaderResourceViewRef posSrv = rhi->createShaderResourceView(cmdList, posBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef uvSrv = rhi->createShaderResourceView(cmdList, uvBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef xformSrv =
        makeSrv(xformBuf.get(), sizeof(rendercore::PackedTransform3x4), 1u);
    const rhi::view::ShaderResourceViewRef instSrv = makeSrv(instBuf.get(), sizeof(GpuSceneInstanceData), 1u);
    const rhi::view::ShaderResourceViewRef meshletSrv = makeSrv(meshletBuf.get(), sizeof(rendercore::Meshlet), 1u);
    const rhi::view::ShaderResourceViewRef mvSrv = rhi->createShaderResourceView(cmdList, mvBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef mtSrv = rhi->createShaderResourceView(cmdList, mtBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef vcSrv = makeSrv(vcBuf.get(), sizeof(rendercore::VisibleCluster), 1u);
    const rhi::view::ShaderResourceViewRef swIdxSrv = makeSrv(swIdxBuf.get(), 4u, 1u);
    const rhi::view::ShaderResourceViewRef swArgsSrv = makeSrv(swArgsBuf.get(), 4u, 4u);
    const rhi::view::ShaderResourceViewRef matSrv = makeSrv(matBuf.get(), sizeof(GpuMaterial), 1u);
    const rhi::view::ShaderResourceViewRef dummyRawSrv =
        rhi->createShaderResourceView(cmdList, dummyRawBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef dummyFixupSrv = makeSrv(dummyFixupBuf.get(), 16u, 1u);
    const rhi::view::ShaderResourceViewRef dummyResSrv = makeSrv(dummyResBuf.get(), 16u, 1u);
    const rhi::view::UnorderedAccessViewRef visUav = rhi->createUnorderedAccessView(
        cmdList,
        visBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<gp::UInt32>(sizeof(gp::UInt64)))
            .setNumElements(kPixelCount)
            .asViewDesc()
    );

    const auto runAndCountHalves =
        [&](rhi::pipeline::ComputePipelineState* const pso, gp::UInt32& outLeftHits, gp::UInt32& outRightHits)
    {
        cmdList.setComputePipelineState(clearPso.get());
        {
            rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(rasterParams)), &rasterParams);
            sp.setUAVParameter(1u, visUav.get());
            cmdList.setBatchedShaderParameters(clearCS.get(), sp);
        }
        cmdList.dispatchComputeShader(kWidth / 8u, kHeight / 8u, 1u);
        const rhi::sync::TransitionInfo uavBarrier(
            visBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&uavBarrier, 1u));

        cmdList.setComputePipelineState(pso);
        {
            rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
            sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(rasterParams)), &rasterParams);
            sp.setShaderResourceViewParameter(1u, posSrv.get());
            sp.setShaderResourceViewParameter(2u, xformSrv.get());
            sp.setShaderResourceViewParameter(3u, instSrv.get());
            sp.setShaderResourceViewParameter(4u, meshletSrv.get());
            sp.setShaderResourceViewParameter(5u, mvSrv.get());
            sp.setShaderResourceViewParameter(6u, mtSrv.get());
            sp.setShaderResourceViewParameter(7u, vcSrv.get());
            sp.setShaderResourceViewParameter(8u, swIdxSrv.get());
            sp.setUAVParameter(9u, visUav.get());
            sp.setShaderResourceViewParameter(10u, dummyRawSrv.get());
            sp.setShaderResourceViewParameter(11u, dummyFixupSrv.get());
            sp.setShaderResourceViewParameter(12u, dummyResSrv.get());
            sp.setShaderResourceViewParameter(13u, swArgsSrv.get());
            sp.setShaderResourceViewParameter(14u, uvSrv.get());
            sp.setShaderResourceViewParameter(15u, matSrv.get());
            sp.setShaderSampler(16u, pointSampler.get());
            cmdList.setBatchedShaderParameters(rasterCS.get(), sp);
        }
        cmdList.dispatchComputeShader(1u, 1u, 1u);

        const rhi::sync::TransitionInfo toCopy(
            visBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopy, 1u));
        cmdList.blockUntilGPUIdle(true);

        const gp::UInt64* const pixels = static_cast<const gp::UInt64*>(cmdList.lockBuffer(
            visBuf.get(),
            0u,
            kPixelCount * static_cast<gp::UInt32>(sizeof(gp::UInt64)),
            rhi::resource::ResourceLockMode::ReadOnly
        ));
        ASSERT_NE(pixels, nullptr);
        outLeftHits = 0u;
        outRightHits = 0u;
        for (gp::UInt32 y = 0u; y < kHeight; ++y)
        {
            for (gp::UInt32 x = 0u; x < kWidth; ++x)
            {
                const gp::UInt32 visId = static_cast<gp::UInt32>(pixels[y * kWidth + x] & 0xFFFFFFFFull);
                if (visId != 0u)
                {
                    if (x < (kWidth / 2u))
                    {
                        ++outLeftHits;
                    }
                    else
                    {
                        ++outRightHits;
                    }
                }
            }
        }
        cmdList.unlockBuffer(visBuf.get());

        const rhi::sync::TransitionInfo backUav(
            visBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&backUav, 1u));
    };

    gp::UInt32 maskedLeft = 0u;
    gp::UInt32 maskedRight = 0u;
    runAndCountHalves(maskedPso.get(), maskedLeft, maskedRight);
    EXPECT_EQ(maskedLeft, 0u) << "Masked SW raster must discard transparent left half (u < 0.5)";
    EXPECT_GT(maskedRight, 0u) << "Masked SW raster must write opaque right half (u >= 0.5)";

    gp::UInt32 opaqueLeft = 0u;
    gp::UInt32 opaqueRight = 0u;
    runAndCountHalves(opaquePso.get(), opaqueLeft, opaqueRight);
    EXPECT_GT(opaqueLeft, 0u) << "Opaque SW raster must ignore alpha and write left half";
    EXPECT_EQ(opaqueRight, maskedRight) << "Opaque and masked SW raster must agree on opaque right half";
}

}   // namespace gp::renderer::tests
