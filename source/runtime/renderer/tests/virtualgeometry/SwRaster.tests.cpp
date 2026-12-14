// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "containers/arrays/Vector.hpp"
#include "core/ClearValueBinding.hpp"
#include "core/ResourceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/Meshlet.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/ComputePipelineState.hpp"    // IWYU pragma: keep
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/RasterizerStateDesc.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "platforms/base/system/Time.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuScene.hpp"
#include "scene/PackedTransform.hpp"
#include "shaders/ComputeShader.hpp"       // IWYU pragma: keep
#include "shaders/PixelShader.hpp"         // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "shaders/VertexShader.hpp"        // IWYU pragma: keep
#include "sync/Transition.hpp"             // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include "visbuffer/VisibilityBuffer.hpp"
#include <bit>
#include <cmath>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

[[nodiscard]] rhi::resource::BufferRef createSwTestBuffer(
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

void makeSwTestViewProj(gp::Float32 (&outVP)[16]) noexcept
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

/// @brief Appends a `gridN x gridN` micro-triangle cluster (vertices `(gridN+1)^2 <= 64`, tris `2*gridN^2 <= 124`).
void appendMicroGridCluster(
    const gp::UInt32 gridN,
    const gp::Float32 halfExtent,
    const gp::Float32 baseZ,
    const gp::Float32 tiltX,
    const gp::Float32 tiltY,
    gp::Vector<gp::Float32>& positions,
    gp::Vector<gp::UInt32>& uv0,
    gp::Vector<gp::UInt32>& meshletVertices,
    gp::Vector<gp::UInt8>& meshletTriangles,
    rendercore::Meshlet& outMeshlet
)
{
    const gp::UInt32 firstVertex = static_cast<gp::UInt32>(positions.size() / 3u);
    outMeshlet.vertexOffset = static_cast<gp::UInt32>(meshletVertices.size());
    outMeshlet.triangleOffset = static_cast<gp::UInt32>(meshletTriangles.size());
    outMeshlet.vertexCount = static_cast<gp::UInt8>((gridN + 1u) * (gridN + 1u));
    outMeshlet.triangleCount = static_cast<gp::UInt8>(gridN * gridN * 2u);
    outMeshlet.flags = rendercore::MeshletFlags::LeafCluster;
    outMeshlet.materialSlot = 0u;

    for (gp::UInt32 y = 0u; y <= gridN; ++y)
    {
        for (gp::UInt32 x = 0u; x <= gridN; ++x)
        {
            const gp::Float32 u = static_cast<gp::Float32>(x) / static_cast<gp::Float32>(gridN);
            const gp::Float32 v = static_cast<gp::Float32>(y) / static_cast<gp::Float32>(gridN);
            const gp::Float32 px = (u * 2.0f - 1.0f) * halfExtent;
            const gp::Float32 py = (v * 2.0f - 1.0f) * halfExtent;
            const gp::Float32 pz = baseZ + tiltX * px + tiltY * py;
            positions.pushBack(px);
            positions.pushBack(py);
            positions.pushBack(pz);
            uv0.pushBack(0u);
            meshletVertices.pushBack(firstVertex + y * (gridN + 1u) + x);
        }
    }

    for (gp::UInt32 y = 0u; y < gridN; ++y)
    {
        for (gp::UInt32 x = 0u; x < gridN; ++x)
        {
            const gp::UInt8 i00 = static_cast<gp::UInt8>(y * (gridN + 1u) + x);
            const gp::UInt8 i10 = static_cast<gp::UInt8>(y * (gridN + 1u) + x + 1u);
            const gp::UInt8 i11 = static_cast<gp::UInt8>((y + 1u) * (gridN + 1u) + x + 1u);
            const gp::UInt8 i01 = static_cast<gp::UInt8>((y + 1u) * (gridN + 1u) + x);
            meshletTriangles.pushBack(i00);
            meshletTriangles.pushBack(i10);
            meshletTriangles.pushBack(i11);
            meshletTriangles.pushBack(i00);
            meshletTriangles.pushBack(i11);
            meshletTriangles.pushBack(i01);
        }
    }
    while ((meshletTriangles.size() % rendercore::kMeshletTriangleAlignment) != 0u)
    {
        meshletTriangles.pushBack(0u);
    }
}

void appendRectMicroGridCluster(
    const gp::UInt32 gridX,
    const gp::UInt32 gridY,
    const gp::Float32 minX,
    const gp::Float32 maxX,
    const gp::Float32 minY,
    const gp::Float32 maxY,
    const gp::Float32 baseZ,
    const gp::Float32 tiltX,
    const gp::Float32 tiltY,
    gp::Vector<gp::Float32>& positions,
    gp::Vector<gp::UInt32>& uv0,
    gp::Vector<gp::UInt32>& meshletVertices,
    gp::Vector<gp::UInt8>& meshletTriangles,
    gp::Vector<rendercore::Meshlet>& outMeshlets
)
{
    const gp::UInt32 basePosVertex = static_cast<gp::UInt32>(positions.size() / 3u);
    const gp::UInt32 vertCount = (gridX + 1u) * (gridY + 1u);
    const gp::UInt32 triCount = gridX * gridY * 2u;

    rendercore::Meshlet m{};
    m.vertexOffset = static_cast<gp::UInt32>(meshletVertices.size());
    m.triangleOffset = static_cast<gp::UInt32>(meshletTriangles.size());
    m.vertexCount = static_cast<gp::UInt8>(vertCount);
    m.triangleCount = static_cast<gp::UInt8>(triCount);
    m.flags = rendercore::MeshletFlags::LeafCluster;
    m.materialSlot = 0u;
    outMeshlets.pushBack(m);

    for (gp::UInt32 y = 0u; y <= gridY; ++y)
    {
        const gp::Float32 v = static_cast<gp::Float32>(y) / static_cast<gp::Float32>(gridY);
        const gp::Float32 py = minY + (maxY - minY) * v;
        for (gp::UInt32 x = 0u; x <= gridX; ++x)
        {
            const gp::Float32 u = static_cast<gp::Float32>(x) / static_cast<gp::Float32>(gridX);
            const gp::Float32 px = minX + (maxX - minX) * u;
            const gp::Float32 pz = baseZ + tiltX * px + tiltY * py;
            positions.pushBack(px);
            positions.pushBack(py);
            positions.pushBack(pz);
            uv0.pushBack(0u);
            meshletVertices.pushBack(basePosVertex + y * (gridX + 1u) + x);
        }
    }

    for (gp::UInt32 y = 0u; y < gridY; ++y)
    {
        for (gp::UInt32 x = 0u; x < gridX; ++x)
        {
            const gp::UInt8 i00 = static_cast<gp::UInt8>(y * (gridX + 1u) + x);
            const gp::UInt8 i10 = static_cast<gp::UInt8>(y * (gridX + 1u) + x + 1u);
            const gp::UInt8 i11 = static_cast<gp::UInt8>((y + 1u) * (gridX + 1u) + x + 1u);
            const gp::UInt8 i01 = static_cast<gp::UInt8>((y + 1u) * (gridX + 1u) + x);
            meshletTriangles.pushBack(i00);
            meshletTriangles.pushBack(i10);
            meshletTriangles.pushBack(i11);
            meshletTriangles.pushBack(i00);
            meshletTriangles.pushBack(i11);
            meshletTriangles.pushBack(i01);
        }
    }
    while ((meshletTriangles.size() % rendercore::kMeshletTriangleAlignment) != 0u)
    {
        meshletTriangles.pushBack(0u);
    }
}

}   // namespace

/// @brief Live Vulkan GPU test of `RND-1102`: rasterizes two overlapping tilted micro-triangle grids (148
/// micro-triangles
///        total) through BOTH hardware `VisBufferRaster.hlsl` (`R32_UInt` + `D32_Float`) and compute software
///        rasterizer `MicropolyRaster.hlsl` (lock-free 64-bit `InterlockedMax` into `uint64_t` buffer), verifying
///        pixel-exact visID parity, Reverse-Z depth ordering, zero shared-edge cracks, and 0 `ValidationRHI` failures.
TEST(SwRasterTest, PixelExactDepthAndVisIdParityAgainstHwRasterOnMicroTriangleGridOnVulkan)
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

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::VertexShaderRef visVS = rhi->createVertexShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainVS", rhi::shader::ShaderFrequency::Vertex), hash
    );
    const rhi::shader::PixelShaderRef visPS = rhi->createPixelShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainPS", rhi::shader::ShaderFrequency::Pixel), hash
    );
    const rhi::shader::ComputeShaderRef swClearCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/MicropolyRaster.hlsl",
            "clearCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef swMainCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/MicropolyRaster.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(visVS.isValid() && visPS.isValid() && swClearCS.isValid() && swMainCS.isValid());

    const rhi::pipeline::BlendStateRef blendState = rhi->createBlendState(rhi::pipeline::BlendStateDesc{});
    const rhi::pipeline::RasterizerStateRef rasterState = rhi->createRasterizerState(
        rhi::pipeline::RasterizerStateDesc(
            rhi::pipeline::RasterizerFillMode::Solid, rhi::pipeline::RasterizerCullMode::None, false
        )
    );
    const rhi::pipeline::DepthStencilStateRef depthState = rhi->createDepthStencilState(
        rhi::pipeline::DepthStencilStateDesc(true, rhi::pipeline::CompareFunction::DepthNearOrEqual)
    );
    const rhi::pipeline::SamplerStateRef samplerState = rhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Point,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );

    rhi::pipeline::GraphicsPipelineStateInitializer psoInit{};
    psoInit.blendState = blendState.get();
    psoInit.rasterizerState = rasterState.get();
    psoInit.depthStencilState = depthState.get();
    psoInit.primitiveType = rhi::pipeline::PrimitiveType::TriangleList;
    psoInit.renderTargetsEnabled = 1u;
    psoInit.renderTargetFormats[0] = kVisBufferFormat;
    psoInit.depthStencilTargetFormat = rhi::PixelFormat::D32_Float;
    psoInit.depthStencilTargetFlag = rhi::resource::TextureCreateFlags::DepthStencilTargetable;
    psoInit.depthTargetLoadAction = rhi::command::RenderTargetLoadAction::Clear;
    psoInit.depthTargetStoreAction = rhi::command::RenderTargetStoreAction::Store;
    psoInit.depthStencilAccess = rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;
    psoInit.boundShaderState.setVertexShader(visVS.get());
    psoInit.boundShaderState.setPixelShader(visPS.get());

    const rhi::pipeline::GraphicsPipelineStateRef hwPipeline = rhi->createGraphicsPipelineState(psoInit);
    const rhi::pipeline::ComputePipelineStateRef swClearPipeline = rhi->createComputePipelineState(swClearCS.get());
    const rhi::pipeline::ComputePipelineStateRef swMainPipeline = rhi->createComputePipelineState(swMainCS.get());
    ASSERT_TRUE(hwPipeline.isValid() && swClearPipeline.isValid() && swMainPipeline.isValid());

    // Build two overlapping tilted micro-triangle clusters:
    //   Cluster 0 (back): 7x7 grid = 98 micro-triangles at z ~= -4.0
    //   Cluster 1 (front): 5x5 grid = 50 micro-triangles at z ~= -2.5
    gp::Vector<gp::Float32> positions{};
    gp::Vector<gp::UInt32> uv0{};
    gp::Vector<gp::UInt32> meshletVertices{};
    gp::Vector<gp::UInt8> meshletTriangles{};
    rendercore::Meshlet meshlets[2]{};
    appendMicroGridCluster(
        7u, 1.5f, -4.0f, 0.15f, 0.05f, positions, uv0, meshletVertices, meshletTriangles, meshlets[0]
    );
    appendMicroGridCluster(
        5u, 0.7f, -2.5f, -0.05f, -0.10f, positions, uv0, meshletVertices, meshletTriangles, meshlets[1]
    );

    rendercore::PackedTransform3x4 transforms[2]{};
    for (gp::UInt32 i = 0u; i < 2u; ++i)
    {
        transforms[i].rows[0][0] = 1.0f;
        transforms[i].rows[1][1] = 1.0f;
        transforms[i].rows[2][2] = 1.0f;
    }

    GpuSceneInstanceData instances[2]{};
    instances[0].indexCount = static_cast<gp::UInt32>(meshlets[0].triangleCount) * 3u;
    instances[0].meshletRange[0] = 0u;
    instances[0].meshletRange[1] = 1u;
    instances[1].indexCount = static_cast<gp::UInt32>(meshlets[1].triangleCount) * 3u;
    instances[1].meshletRange[0] = 1u;
    instances[1].meshletRange[1] = 1u;

    GpuMaterial materials[1]{};
    const rendercore::VisibleCluster visibleClusters[2] = {
        rendercore::VisibleCluster{ 0u, 0u, 0u, static_cast<gp::UInt32>(rendercore::MeshletFlags::LeafCluster) },
        rendercore::VisibleCluster{ 1u, 1u, 0u, static_cast<gp::UInt32>(rendercore::MeshletFlags::LeafCluster) },
    };
    const rhi::command::DrawIndirectParameters hwArgs[2] = {
        rhi::command::DrawIndirectParameters{ static_cast<gp::UInt32>(meshlets[0].triangleCount) * 3u, 1u, 0u, 0u },
        rhi::command::DrawIndirectParameters{ static_cast<gp::UInt32>(meshlets[1].triangleCount) * 3u, 1u, 0u, 1u },
    };
    const gp::UInt32 hwCounts[kClusterCullCountSlotCount] = { 2u, 1u, 1u, 0u, 1u, 1u };
    const gp::UInt32 swClusterIndices[2] = { 0u, 1u };
    const gp::UInt32 swIndirectArgs[kSwRasterArgsUintsPerPass] = { 2u, 1u, 1u, 2u };

    constexpr gp::UInt32 kExtent = 128u;
    const rhi::resource::BufferUsageFlags kRawUsage = rhi::resource::BufferUsageFlags::Static |
                                                      rhi::resource::BufferUsageFlags::ByteAddressBuffer |
                                                      rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kStructUsage = rhi::resource::BufferUsageFlags::Static |
                                                         rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                         rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kIndirectUsage = kStructUsage | rhi::resource::BufferUsageFlags::DrawIndirect;
    const rhi::sync::ResourceAccess kAllSrv =
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel | rhi::sync::ResourceAccess::SRVCompute;

    const rhi::resource::BufferRef posBuf = createSwTestBuffer(
        "SwPos",
        static_cast<gp::UInt32>(positions.size() * sizeof(gp::Float32)),
        4u,
        positions.data(),
        kRawUsage,
        kAllSrv
    );
    const rhi::resource::BufferRef uvBuf = createSwTestBuffer(
        "SwUV", static_cast<gp::UInt32>(uv0.size() * sizeof(gp::UInt32)), 4u, uv0.data(), kRawUsage, kAllSrv
    );
    const rhi::resource::BufferRef xformBuf = createSwTestBuffer(
        "SwXform", sizeof(transforms), sizeof(rendercore::PackedTransform3x4), transforms, kStructUsage, kAllSrv
    );
    const rhi::resource::BufferRef instBuf =
        createSwTestBuffer("SwInst", sizeof(instances), sizeof(GpuSceneInstanceData), instances, kStructUsage, kAllSrv);
    const rhi::resource::BufferRef meshletBuf =
        createSwTestBuffer("SwMeshlet", sizeof(meshlets), sizeof(rendercore::Meshlet), meshlets, kStructUsage, kAllSrv);
    const rhi::resource::BufferRef mVertBuf = createSwTestBuffer(
        "SwMVert",
        static_cast<gp::UInt32>(meshletVertices.size() * sizeof(gp::UInt32)),
        4u,
        meshletVertices.data(),
        kRawUsage,
        kAllSrv
    );
    const rhi::resource::BufferRef mTriBuf = createSwTestBuffer(
        "SwMTri", static_cast<gp::UInt32>(meshletTriangles.size()), 4u, meshletTriangles.data(), kRawUsage, kAllSrv
    );
    const rhi::resource::BufferRef visClusterBuf = createSwTestBuffer(
        "SwVisCluster",
        sizeof(visibleClusters),
        sizeof(rendercore::VisibleCluster),
        visibleClusters,
        kStructUsage,
        kAllSrv
    );
    const rhi::resource::BufferRef matBuf = createSwTestBuffer(
        "SwMat",
        sizeof(materials),
        sizeof(GpuMaterial),
        materials,
        kStructUsage,
        rhi::sync::ResourceAccess::SRVGraphicsPixel
    );
    const rhi::resource::BufferRef hwArgsBuf = createSwTestBuffer(
        "SwHwArgs",
        sizeof(hwArgs),
        sizeof(rhi::command::DrawIndirectParameters),
        hwArgs,
        kIndirectUsage,
        rhi::sync::ResourceAccess::IndirectArgs
    );
    const rhi::resource::BufferRef hwCountsBuf = createSwTestBuffer(
        "SwHwCounts", sizeof(hwCounts), 4u, hwCounts, kIndirectUsage, rhi::sync::ResourceAccess::IndirectArgs
    );
    const rhi::resource::BufferRef swIdxBuf = createSwTestBuffer(
        "SwIndices", sizeof(swClusterIndices), 4u, swClusterIndices, kStructUsage, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef swArgsBuf = createSwTestBuffer(
        "SwIndirectArgs",
        sizeof(swIndirectArgs),
        4u,
        swIndirectArgs,
        kIndirectUsage,
        rhi::sync::ResourceAccess::IndirectArgs | rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef swVis64Buf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "SwVisBuffer64",
            kExtent * kExtent * static_cast<gp::UInt32>(sizeof(gp::UInt64)),
            static_cast<gp::UInt32>(sizeof(gp::UInt64)),
            rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
                rhi::resource::BufferUsageFlags::ShaderResource
        )
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );

    const rhi::view::ViewDesc rawDesc =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    const auto makeStructSrv = [rhi, &cmdList](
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
        makeStructSrv(xformBuf.get(), sizeof(rendercore::PackedTransform3x4), 2u);
    const rhi::view::ShaderResourceViewRef instSrv = makeStructSrv(instBuf.get(), sizeof(GpuSceneInstanceData), 2u);
    const rhi::view::ShaderResourceViewRef meshletSrv =
        makeStructSrv(meshletBuf.get(), sizeof(rendercore::Meshlet), 2u);
    const rhi::view::ShaderResourceViewRef mVertSrv = rhi->createShaderResourceView(cmdList, mVertBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef mTriSrv = rhi->createShaderResourceView(cmdList, mTriBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef visClusterSrv =
        makeStructSrv(visClusterBuf.get(), sizeof(rendercore::VisibleCluster), 2u);
    const rhi::view::ShaderResourceViewRef matSrv = makeStructSrv(matBuf.get(), sizeof(GpuMaterial), 1u);
    const rhi::view::ShaderResourceViewRef swIdxSrv = makeStructSrv(swIdxBuf.get(), 4u, 2u);
    const rhi::view::ShaderResourceViewRef swArgsSrv = makeStructSrv(swArgsBuf.get(), 4u, kSwRasterArgsUintsPerPass);
    const rhi::view::UnorderedAccessViewRef swVis64Uav = rhi->createUnorderedAccessView(
        cmdList,
        swVis64Buf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<gp::UInt32>(sizeof(gp::UInt64)))
            .setNumElements(kExtent * kExtent)
            .asViewDesc()
    );

    const rhi::resource::TextureRef hwVisTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "SwParityHwVis", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), kVisBufferFormat
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(rhi::resource::ClearValueBinding::kTransparent)
            .setInitialState(rhi::sync::ResourceAccess::RTV)
    );
    const rhi::resource::TextureRef hwDepthTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "SwParityHwDepth",
            static_cast<gp::Int32>(kExtent),
            static_cast<gp::Int32>(kExtent),
            rhi::PixelFormat::D32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::DepthStencilTargetable)
            .setClearValue(rhi::resource::ClearValueBinding::kDepthFar)
            .setInitialState(rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite)
    );

    gp::Float32 viewProj[16]{};
    makeSwTestViewProj(viewProj);

    // 1. Reference HW Visibility Buffer raster pass.
    {
        rhi::command::RenderPassInfo rpInfo(
            hwVisTex.get(),
            rhi::command::RenderTargetActions::ClearStore,
            hwDepthTex.get(),
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "SwParityHW");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kExtent), static_cast<gp::Float32>(kExtent), 1.0f
        );
        cmdList.setGraphicsPipelineState(hwPipeline.get(), 0u, true);

        rhi::shader::BatchedShaderParameters& vp = cmdList.getScratchShaderParameters();
        vp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(viewProj)), viewProj);
        vp.setShaderResourceViewParameter(1u, posSrv.get());
        vp.setShaderResourceViewParameter(2u, uvSrv.get());
        vp.setShaderResourceViewParameter(3u, xformSrv.get());
        vp.setShaderResourceViewParameter(4u, instSrv.get());
        vp.setShaderResourceViewParameter(5u, meshletSrv.get());
        vp.setShaderResourceViewParameter(6u, mVertSrv.get());
        vp.setShaderResourceViewParameter(7u, mTriSrv.get());
        vp.setShaderResourceViewParameter(8u, visClusterSrv.get());
        cmdList.setBatchedShaderParameters(visVS.get(), vp);

        rhi::shader::BatchedShaderParameters& pp = cmdList.getScratchShaderParameters();
        pp.setShaderResourceViewParameter(0u, matSrv.get());
        pp.setShaderSampler(1u, samplerState.get());
        cmdList.setBatchedShaderParameters(visPS.get(), pp);

        cmdList.multiDrawPrimitiveIndirect(hwArgsBuf.get(), 0u, hwCountsBuf.get(), 0u, 2u);
        cmdList.endRenderPass();
    }

    // 2. Compute Software Rasterizer (`MicropolyRaster.hlsl`: `clearCS` + indirect `mainCS`).
    {
        SwRasterParams clearParams{};
        clearParams.rasterParams[0] = kExtent;
        clearParams.rasterParams[1] = kExtent;
        cmdList.setComputePipelineState(swClearPipeline.get());
        rhi::shader::BatchedShaderParameters& cp = cmdList.getScratchShaderParameters();
        cp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(clearParams)), &clearParams);
        cp.setUAVParameter(1u, swVis64Uav.get());
        cmdList.setBatchedShaderParameters(swClearCS.get(), cp);
        cmdList.dispatchComputeShader(kExtent / 8u, kExtent / 8u, 1u);
    }
    {
        const rhi::sync::TransitionInfo uavBarrier(
            swVis64Buf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&uavBarrier, 1u));

        SwRasterParams swParams{};
        gp::memory::copyMemory(swParams.viewProj, viewProj, sizeof(swParams.viewProj));
        swParams.rasterParams[0] = kExtent;
        swParams.rasterParams[1] = kExtent;
        swParams.rasterParams[2] = 0u;   // Match HW RasterizerCullMode::None

        cmdList.setComputePipelineState(swMainPipeline.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(swParams)), &swParams);
        sp.setShaderResourceViewParameter(1u, posSrv.get());
        sp.setShaderResourceViewParameter(2u, xformSrv.get());
        sp.setShaderResourceViewParameter(3u, instSrv.get());
        sp.setShaderResourceViewParameter(4u, meshletSrv.get());
        sp.setShaderResourceViewParameter(5u, mVertSrv.get());
        sp.setShaderResourceViewParameter(6u, mTriSrv.get());
        sp.setShaderResourceViewParameter(7u, visClusterSrv.get());
        sp.setShaderResourceViewParameter(8u, swIdxSrv.get());
        sp.setUAVParameter(9u, swVis64Uav.get());
        sp.setShaderResourceViewParameter(13u, swArgsSrv.get());
        cmdList.setBatchedShaderParameters(swMainCS.get(), sp);
        cmdList.dispatchIndirectComputeShader(swArgsBuf.get(), 0u);
    }

    const rhi::sync::TransitionInfo toRead[2] = {
        rhi::sync::TransitionInfo(hwVisTex.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::CopySrc),
        rhi::sync::TransitionInfo(
            swVis64Buf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toRead, 2u));
    cmdList.blockUntilGPUIdle(true);

    // Read back HW `R32_UInt` Visibility Buffer and SW `uint64_t` buffer.
    gp::Vector<gp::UInt32> hwVis(static_cast<gp::USize>(kExtent) * kExtent, 0u);
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = hwVisTex.get();
        la.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        const gp::UInt32 rowBytes = kExtent * static_cast<gp::UInt32>(sizeof(gp::UInt32));
        for (gp::UInt32 y = 0u; y < kExtent; ++y)
        {
            gp::memory::copyMemory(
                reinterpret_cast<gp::UInt8*>(hwVis.data()) + static_cast<gp::USize>(y) * rowBytes,
                static_cast<const gp::UInt8*>(lr.data) + static_cast<gp::USize>(y) * lr.stride,
                rowBytes
            );
        }
        rhi->unlockTexture(cmdList, la);
    }

    gp::Vector<gp::UInt64> swVis64(static_cast<gp::USize>(kExtent) * kExtent, 0ull);
    {
        void* const p = cmdList.lockBuffer(
            swVis64Buf.get(),
            0u,
            static_cast<gp::UInt32>(swVis64.size() * sizeof(gp::UInt64)),
            rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(p, nullptr);
        gp::memory::copyMemory(swVis64.data(), p, swVis64.size() * sizeof(gp::UInt64));
        cmdList.unlockBuffer(swVis64Buf.get());
    }

    gp::UInt32 hwHits = 0u;
    gp::UInt32 swHits = 0u;
    gp::UInt32 cluster0Hits = 0u;
    gp::UInt32 cluster1Hits = 0u;
    gp::UInt32 mismatchedVisIds = 0u;
    gp::Float32 maxCluster0Depth = 0.0f;
    gp::Float32 minCluster1Depth = 1.0f;

    for (gp::USize i = 0u; i < hwVis.size(); ++i)
    {
        const gp::UInt32 hwId = hwVis[i];
        const gp::UInt64 swWord = swVis64[i];
        const gp::UInt32 swId = unpackVisBuffer64Id(swWord);
        const gp::Float32 swDepth = std::bit_cast<gp::Float32>(unpackVisBuffer64DepthBits(swWord));

        if (isVisBufferValid(hwId))
        {
            ++hwHits;
        }
        if (isVisBufferValid(swId))
        {
            ++swHits;
            EXPECT_GT(swDepth, 0.0f);
            EXPECT_LE(swDepth, 1.0f);
            const gp::UInt32 slot = unpackVisBufferClusterSlot(swId);
            if (slot == 0u)
            {
                ++cluster0Hits;
                maxCluster0Depth = gp::math::max(maxCluster0Depth, swDepth);
            }
            else if (slot == 1u)
            {
                ++cluster1Hits;
                minCluster1Depth = gp::math::min(minCluster1Depth, swDepth);
            }
        }
        if (hwId != swId)
        {
            ++mismatchedVisIds;
        }
    }

    EXPECT_GT(hwHits, 1000u);
    EXPECT_EQ(swHits, hwHits);
    EXPECT_GT(cluster0Hits, 500u);
    EXPECT_GT(cluster1Hits, 500u);
    // Reverse-Z depth ordering: front cluster 1 must strictly exceed back cluster 0 depth everywhere.
    EXPECT_GT(minCluster1Depth, maxCluster0Depth);
    // Pixel-exact visID parity across the entire 128x128 micro-triangle grid!
    EXPECT_EQ(mismatchedVisIds, 0u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

// =====================================================================================================================
// RND-1103: HW + SW Visibility Buffer Merge (Zero Seams + Exact Depth Parity)
// =====================================================================================================================

TEST(SwRasterTest, HwSwVisBufferMergeHasZeroSeamsAndExactDepthParityOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rhi::getRHIGlobals().supportsBufferAtomicInt64)
    {
        GTEST_SKIP() << "shaderBufferInt64Atomics unavailable on this Vulkan device.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    ASSERT_NE(rhi, nullptr);

    constexpr gp::UInt32 kExtent = 128u;
    constexpr gp::UInt32 kPixelCount = kExtent * kExtent;

    // Build 4 clusters:
    //   Cluster 0 (HW): left half of a contiguous 12x6 tilted grid (`x in [-1.2, 0.0]`, 72 tris, `z = -3.5 + 0.15*x`).
    //   Cluster 1 (SW): right half of the SAME grid (`x in [0.0, +1.2]`, 72 tris, sharing exact `x == 0` seam!).
    //   Cluster 2 (HW): background quad (`z = -5.0`) behind both halves -> SW Cluster 1 must beat it.
    //   Cluster 3 (HW): foreground quad (`z = -2.0`) overlapping upper-right of Cluster 1 -> HW must beat SW Cluster 1.
    gp::Vector<gp::Float32> positions;
    gp::Vector<gp::UInt32> uv0;
    gp::Vector<gp::UInt32> meshletVerts;
    gp::Vector<gp::UInt8> meshletTris;
    gp::Vector<rendercore::Meshlet> meshlets;

    appendRectMicroGridCluster(
        6u, 6u, -1.2f, 0.0f, -0.7f, 0.7f, -3.5f, 0.15f, -0.10f, positions, uv0, meshletVerts, meshletTris, meshlets
    );
    appendRectMicroGridCluster(
        6u, 6u, 0.0f, 1.2f, -0.7f, 0.7f, -3.5f, 0.15f, -0.10f, positions, uv0, meshletVerts, meshletTris, meshlets
    );
    appendRectMicroGridCluster(
        1u, 1u, -1.5f, 1.5f, -1.2f, 1.2f, -5.0f, 0.0f, 0.0f, positions, uv0, meshletVerts, meshletTris, meshlets
    );
    appendRectMicroGridCluster(
        1u, 1u, 0.25f, 0.95f, 0.05f, 0.65f, -2.0f, 0.0f, 0.0f, positions, uv0, meshletVerts, meshletTris, meshlets
    );
    ASSERT_EQ(meshlets.size(), 4u);

    rendercore::PackedTransform3x4 idXform{};
    idXform.rows[0][0] = 1.0f;
    idXform.rows[1][1] = 1.0f;
    idXform.rows[2][2] = 1.0f;
    const gp::Vector<rendercore::PackedTransform3x4> xforms = { idXform };
    GpuSceneInstanceData inst{};
    inst.meshletRange[0] = 0u;
    inst.meshletRange[1] = 4u;
    inst.meshletRange[2] = 0u;
    inst.meshletRange[3] = 0u;
    const gp::Vector<GpuSceneInstanceData> instances = { inst };

    GpuMaterial opaqueMat{};
    opaqueMat.baseColorFactor[0] = 1.0f;
    opaqueMat.baseColorFactor[1] = 1.0f;
    opaqueMat.baseColorFactor[2] = 1.0f;
    opaqueMat.baseColorFactor[3] = 1.0f;
    const gp::Vector<GpuMaterial> materials = { opaqueMat };

    gp::Vector<rendercore::VisibleCluster> visClusters(4u);
    for (gp::UInt32 c = 0u; c < 4u; ++c)
    {
        visClusters[c].instanceIndex = 0u;
        visClusters[c].meshletIndex = c;
        visClusters[c].materialIndex = 0u;
        visClusters[c].flags = (c == 1u) ? rendercore::kVisibleClusterFlagSwRaster : 0u;
    }

    // Reference HW args: all 4 clusters (0, 1, 2, 3).
    gp::Vector<rhi::command::DrawIndirectParameters> refHwArgs(4u);
    for (gp::UInt32 c = 0u; c < 4u; ++c)
    {
        refHwArgs[c].vertexCountPerInstance = static_cast<gp::UInt32>(meshlets[c].triangleCount) * 3u;
        refHwArgs[c].instanceCount = 1u;
        refHwArgs[c].startVertexLocation = 0u;
        refHwArgs[c].startInstanceLocation = c;
    }
    const gp::Vector<gp::UInt32> refHwCounts = { 4u };

    // Hybrid HW args: only HW clusters (0, 2, 3); SW cluster (1) routed exclusively to `MicropolyRaster.hlsl`.
    gp::Vector<rhi::command::DrawIndirectParameters> hybHwArgs(3u);
    const gp::UInt32 hybHwSlots[3u] = { 0u, 2u, 3u };
    for (gp::UInt32 i = 0u; i < 3u; ++i)
    {
        const gp::UInt32 c = hybHwSlots[i];
        hybHwArgs[i].vertexCountPerInstance = static_cast<gp::UInt32>(meshlets[c].triangleCount) * 3u;
        hybHwArgs[i].instanceCount = 1u;
        hybHwArgs[i].startVertexLocation = 0u;
        hybHwArgs[i].startInstanceLocation = c;
    }
    const gp::Vector<gp::UInt32> hybHwCounts = { 3u };
    const gp::Vector<gp::UInt32> swIndices = { 1u };
    const gp::Vector<gp::UInt32> swDispatchArgs = { 1u, 1u, 1u, 1u };

    const auto makeBuf = [&](const char* name,
                             const rhi::resource::BufferUsageFlags usage,
                             const void* data,
                             const gp::UInt32 bytes,
                             const gp::UInt32 stride) -> rhi::resource::BufferRef
    {
        rhi::command::CommandListImmediate& cl = rhi::command::getImmediateCommandList();
        const rhi::sync::ResourceAccess initialState =
            ((usage & rhi::resource::BufferUsageFlags::UnorderedAccess) != rhi::resource::BufferUsageFlags::None)
                ? rhi::sync::ResourceAccess::UAVCompute
                : (((usage & rhi::resource::BufferUsageFlags::DrawIndirect) != rhi::resource::BufferUsageFlags::None)
                       ? (rhi::sync::ResourceAccess::IndirectArgs | rhi::sync::ResourceAccess::SRVCompute)
                       : (rhi::sync::ResourceAccess::SRVGraphicsNonPixel | rhi::sync::ResourceAccess::SRVGraphicsPixel |
                          rhi::sync::ResourceAccess::SRVCompute));
        if (data != nullptr)
        {
            return createSwTestBuffer(
                name, bytes, stride, data, usage | rhi::resource::BufferUsageFlags::Static, initialState
            );
        }
        return cl.createBuffer(
            rhi::resource::BufferCreateDesc::create(name, bytes, stride, usage).setInitialState(initialState)
        );
    };

    const rhi::resource::BufferUsageFlags rawBufUsage =
        rhi::resource::BufferUsageFlags::ByteAddressBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags structSrvUsage =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags indirectUsage = rhi::resource::BufferUsageFlags::DrawIndirect |
                                                          rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                          rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags swVisUsage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                       rhi::resource::BufferUsageFlags::UnorderedAccess |
                                                       rhi::resource::BufferUsageFlags::ShaderResource;

    const rhi::resource::BufferRef posBuf =
        makeBuf("MergePos", rawBufUsage, positions.data(), static_cast<gp::UInt32>(positions.size() * 4u), 4u);
    const rhi::resource::BufferRef uvBuf =
        makeBuf("MergeUV0", rawBufUsage, uv0.data(), static_cast<gp::UInt32>(uv0.size() * 4u), 4u);
    const rhi::resource::BufferRef xformBuf = makeBuf(
        "MergeXform",
        structSrvUsage,
        xforms.data(),
        static_cast<gp::UInt32>(sizeof(rendercore::PackedTransform3x4)),
        static_cast<gp::UInt32>(sizeof(rendercore::PackedTransform3x4))
    );
    const rhi::resource::BufferRef instBuf = makeBuf(
        "MergeInst",
        structSrvUsage,
        instances.data(),
        static_cast<gp::UInt32>(sizeof(GpuSceneInstanceData)),
        static_cast<gp::UInt32>(sizeof(GpuSceneInstanceData))
    );
    const rhi::resource::BufferRef matBuf = makeBuf(
        "MergeMat",
        structSrvUsage,
        materials.data(),
        static_cast<gp::UInt32>(sizeof(GpuMaterial)),
        static_cast<gp::UInt32>(sizeof(GpuMaterial))
    );
    const rhi::resource::BufferRef meshletBuf = makeBuf(
        "MergeMeshlet",
        structSrvUsage,
        meshlets.data(),
        static_cast<gp::UInt32>(meshlets.size() * sizeof(rendercore::Meshlet)),
        static_cast<gp::UInt32>(sizeof(rendercore::Meshlet))
    );
    const rhi::resource::BufferRef mVertBuf =
        makeBuf("MergeMVert", rawBufUsage, meshletVerts.data(), static_cast<gp::UInt32>(meshletVerts.size() * 4u), 4u);
    const gp::UInt32 mTriBytes = static_cast<gp::UInt32>((meshletTris.size() + 3u) & ~3u);
    meshletTris.resize(mTriBytes, 0u);
    const rhi::resource::BufferRef mTriBuf = makeBuf("MergeMTri", rawBufUsage, meshletTris.data(), mTriBytes, 4u);
    const rhi::resource::BufferRef visClusterBuf = makeBuf(
        "MergeVisCluster",
        structSrvUsage,
        visClusters.data(),
        static_cast<gp::UInt32>(visClusters.size() * sizeof(rendercore::VisibleCluster)),
        static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster))
    );
    const rhi::resource::BufferRef refHwArgsBuf = makeBuf(
        "MergeRefHwArgs",
        indirectUsage,
        refHwArgs.data(),
        static_cast<gp::UInt32>(refHwArgs.size() * sizeof(rhi::command::DrawIndirectParameters)),
        static_cast<gp::UInt32>(sizeof(rhi::command::DrawIndirectParameters))
    );
    const rhi::resource::BufferRef refHwCountsBuf =
        makeBuf("MergeRefHwCounts", indirectUsage, refHwCounts.data(), 4u, 4u);
    const rhi::resource::BufferRef hybHwArgsBuf = makeBuf(
        "MergeHybHwArgs",
        indirectUsage,
        hybHwArgs.data(),
        static_cast<gp::UInt32>(hybHwArgs.size() * sizeof(rhi::command::DrawIndirectParameters)),
        static_cast<gp::UInt32>(sizeof(rhi::command::DrawIndirectParameters))
    );
    const rhi::resource::BufferRef hybHwCountsBuf =
        makeBuf("MergeHybHwCounts", indirectUsage, hybHwCounts.data(), 4u, 4u);
    const rhi::resource::BufferRef swIdxBuf =
        makeBuf("MergeSwIdx", structSrvUsage, swIndices.data(), static_cast<gp::UInt32>(swIndices.size() * 4u), 4u);
    const rhi::resource::BufferRef swArgsBuf = makeBuf("MergeSwArgs", indirectUsage, swDispatchArgs.data(), 16u, 4u);
    const rhi::resource::BufferRef swVis64Buf =
        makeBuf("MergeSwVis64", swVisUsage, nullptr, kPixelCount * static_cast<gp::UInt32>(sizeof(gp::UInt64)), 8u);

    const rhi::view::ViewDesc rawSrv =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    const auto makeStructSrv = [&](rhi::resource::Buffer* buf, const gp::UInt32 stride, const gp::UInt32 count)
    {
        return rhi->createShaderResourceView(
            rhi::command::getImmediateCommandList(),
            buf,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };

    const rhi::view::ShaderResourceViewRef posSrv =
        rhi->createShaderResourceView(rhi::command::getImmediateCommandList(), posBuf.get(), rawSrv);
    const rhi::view::ShaderResourceViewRef uvSrv =
        rhi->createShaderResourceView(rhi::command::getImmediateCommandList(), uvBuf.get(), rawSrv);
    const rhi::view::ShaderResourceViewRef xformSrv =
        makeStructSrv(xformBuf.get(), static_cast<gp::UInt32>(sizeof(rendercore::PackedTransform3x4)), 1u);
    const rhi::view::ShaderResourceViewRef instSrv =
        makeStructSrv(instBuf.get(), static_cast<gp::UInt32>(sizeof(GpuSceneInstanceData)), 1u);
    const rhi::view::ShaderResourceViewRef matSrv =
        makeStructSrv(matBuf.get(), static_cast<gp::UInt32>(sizeof(GpuMaterial)), 1u);
    const rhi::view::ShaderResourceViewRef meshletSrv =
        makeStructSrv(meshletBuf.get(), static_cast<gp::UInt32>(sizeof(rendercore::Meshlet)), 4u);
    const rhi::view::ShaderResourceViewRef mVertSrv =
        rhi->createShaderResourceView(rhi::command::getImmediateCommandList(), mVertBuf.get(), rawSrv);
    const rhi::view::ShaderResourceViewRef mTriSrv =
        rhi->createShaderResourceView(rhi::command::getImmediateCommandList(), mTriBuf.get(), rawSrv);
    const rhi::view::ShaderResourceViewRef visClusterSrv =
        makeStructSrv(visClusterBuf.get(), static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), 4u);
    const rhi::view::ShaderResourceViewRef swIdxSrv = makeStructSrv(swIdxBuf.get(), 4u, 1u);
    const rhi::view::ShaderResourceViewRef swArgsSrv = makeStructSrv(swArgsBuf.get(), 4u, kSwRasterArgsUintsPerPass);
    const rhi::view::ShaderResourceViewRef swVis64Srv = makeStructSrv(swVis64Buf.get(), 8u, kPixelCount);
    const rhi::view::UnorderedAccessViewRef swVis64Uav = rhi->createUnorderedAccessView(
        rhi::command::getImmediateCommandList(),
        swVis64Buf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(8u)
            .setNumElements(kPixelCount)
            .asViewDesc()
    );

    const auto makeVisTex = [&](const char* name)
    {
        return rhi::command::getImmediateCommandList().createTexture(
            rhi::resource::TextureCreateDesc::create2D(
                name, static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), kVisBufferFormat
            )
                .setFlags(
                    rhi::resource::TextureCreateFlags::RenderTargetable |
                    rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV
                )
                .setClearValue(rhi::resource::ClearValueBinding::kTransparent)
                .setInitialState(rhi::sync::ResourceAccess::RTV)
        );
    };
    const auto makeDepthTex = [&](const char* name)
    {
        return rhi::command::getImmediateCommandList().createTexture(
            rhi::resource::TextureCreateDesc::create2D(
                name, static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), rhi::PixelFormat::D32_Float
            )
                .setFlags(
                    rhi::resource::TextureCreateFlags::DepthStencilTargetable |
                    rhi::resource::TextureCreateFlags::ShaderResource
                )
                .setClearValue(rhi::resource::ClearValueBinding::kDepthFar)
                .setInitialState(rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite)
        );
    };

    const rhi::resource::TextureRef refVisTex = makeVisTex("MergeRefVis");
    const rhi::resource::TextureRef refDepthTex = makeDepthTex("MergeRefDepth");
    const rhi::resource::TextureRef hybVisTex = makeVisTex("MergeHybVis");
    const rhi::resource::TextureRef hybDepthTex = makeDepthTex("MergeHybDepth");
    ASSERT_TRUE(refVisTex.isValid() && refDepthTex.isValid() && hybVisTex.isValid() && hybDepthTex.isValid());

    // Shaders & Pipelines
    const rhi::shader::VertexShaderRef visVS = rhi->createVertexShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainVS", rhi::shader::ShaderFrequency::Vertex),
        rhi::shader::ShaderHash{}
    );
    const rhi::shader::PixelShaderRef visPS = rhi->createPixelShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainPS", rhi::shader::ShaderFrequency::Pixel),
        rhi::shader::ShaderHash{}
    );
    const rhi::shader::ComputeShaderRef swClearCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/MicropolyRaster.hlsl",
            "clearCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        rhi::shader::ShaderHash{}
    );
    const rhi::shader::ComputeShaderRef swMainCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/MicropolyRaster.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        rhi::shader::ShaderHash{}
    );
    const rhi::shader::ComputeShaderRef depthExportCS = rhi->createComputeShader(
        compileTestShader(
            "visbuffer/VisBufferDepthExport.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        rhi::shader::ShaderHash{}
    );
    ASSERT_TRUE(visVS.isValid() && visPS.isValid() && swClearCS.isValid() && swMainCS.isValid() && depthExportCS.isValid());

    const rhi::pipeline::BlendStateRef blendState = rhi->createBlendState(rhi::pipeline::BlendStateDesc{});
    const rhi::pipeline::RasterizerStateRef rasterState = rhi->createRasterizerState(
        rhi::pipeline::RasterizerStateDesc(
            rhi::pipeline::RasterizerFillMode::Solid, rhi::pipeline::RasterizerCullMode::None, false
        )
    );
    const rhi::pipeline::DepthStencilStateRef depthState = rhi->createDepthStencilState(
        rhi::pipeline::DepthStencilStateDesc(true, rhi::pipeline::CompareFunction::DepthNearOrEqual)
    );
    const rhi::pipeline::SamplerStateRef samplerState = rhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Point,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );

    rhi::pipeline::GraphicsPipelineStateInitializer hwInit{};
    hwInit.boundShaderState.setVertexShader(visVS.get());
    hwInit.boundShaderState.setPixelShader(visPS.get());
    hwInit.blendState = blendState.get();
    hwInit.rasterizerState = rasterState.get();
    hwInit.depthStencilState = depthState.get();
    hwInit.primitiveType = rhi::pipeline::PrimitiveType::TriangleList;
    hwInit.renderTargetsEnabled = 1u;
    hwInit.renderTargetFormats[0] = kVisBufferFormat;
    hwInit.renderTargetFlags[0] = rhi::resource::TextureCreateFlags::RenderTargetable;
    hwInit.depthStencilTargetFormat = rhi::PixelFormat::D32_Float;
    hwInit.depthStencilTargetFlag = rhi::resource::TextureCreateFlags::DepthStencilTargetable;
    hwInit.depthTargetLoadAction = rhi::command::RenderTargetLoadAction::Clear;
    hwInit.depthTargetStoreAction = rhi::command::RenderTargetStoreAction::Store;
    hwInit.depthStencilAccess = rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;
    const rhi::pipeline::GraphicsPipelineStateRef hwPipeline = rhi->createGraphicsPipelineState(hwInit);

    const rhi::pipeline::ComputePipelineStateRef depthExportPipeline =
        rhi->createComputePipelineState(depthExportCS.get());

    const rhi::pipeline::ComputePipelineStateRef swClearPipeline = rhi->createComputePipelineState(swClearCS.get());
    const rhi::pipeline::ComputePipelineStateRef swMainPipeline = rhi->createComputePipelineState(swMainCS.get());
    ASSERT_TRUE(
        hwPipeline.isValid() && depthExportPipeline.isValid() && swClearPipeline.isValid() && swMainPipeline.isValid()
    );

    const rhi::resource::BufferRef exportedDepthBuf = rhi::command::getImmediateCommandList().createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "MergeExportedDepth",
            kPixelCount * static_cast<gp::UInt32>(sizeof(gp::Float32)),
            static_cast<gp::UInt32>(sizeof(gp::Float32)),
            rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
                rhi::resource::BufferUsageFlags::ShaderResource
        )
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    const rhi::view::UnorderedAccessViewRef exportedDepthUav = rhi->createUnorderedAccessView(
        rhi::command::getImmediateCommandList(),
        exportedDepthBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<gp::UInt32>(sizeof(gp::Float32)))
            .setNumElements(kPixelCount)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef hybDepthSrv = rhi->createShaderResourceView(
        rhi::command::getImmediateCommandList(), hybDepthTex.get(),         rhi::view::ViewDesc::createTextureSRV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef hybVisUav = rhi->createUnorderedAccessView(
        rhi::command::getImmediateCommandList(), hybVisTex.get(),         rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .asViewDesc()
    );

    gp::Float32 viewProj[16]{};
    makeSwTestViewProj(viewProj);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const auto drawHwPass = [&](rhi::resource::Texture* visTarget,
                                rhi::resource::Texture* depthTarget,
                                rhi::resource::Buffer* argsBuf,
                                rhi::resource::Buffer* countsBuf,
                                const gp::UInt32 maxDraws)
    {
        rhi::command::RenderPassInfo rpInfo(
            visTarget,
            rhi::command::RenderTargetActions::ClearStore,
            depthTarget,
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "HwVisPass");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kExtent), static_cast<gp::Float32>(kExtent), 1.0f
        );
        cmdList.setGraphicsPipelineState(hwPipeline.get(), 0u, true);

        rhi::shader::BatchedShaderParameters& vp = cmdList.getScratchShaderParameters();
        vp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(viewProj)), viewProj);
        vp.setShaderResourceViewParameter(1u, posSrv.get());
        vp.setShaderResourceViewParameter(2u, uvSrv.get());
        vp.setShaderResourceViewParameter(3u, xformSrv.get());
        vp.setShaderResourceViewParameter(4u, instSrv.get());
        vp.setShaderResourceViewParameter(5u, meshletSrv.get());
        vp.setShaderResourceViewParameter(6u, mVertSrv.get());
        vp.setShaderResourceViewParameter(7u, mTriSrv.get());
        vp.setShaderResourceViewParameter(8u, visClusterSrv.get());
        cmdList.setBatchedShaderParameters(visVS.get(), vp);

        rhi::shader::BatchedShaderParameters& pp = cmdList.getScratchShaderParameters();
        pp.setShaderResourceViewParameter(0u, matSrv.get());
        pp.setShaderSampler(1u, samplerState.get());
        cmdList.setBatchedShaderParameters(visPS.get(), pp);

        cmdList.multiDrawPrimitiveIndirect(argsBuf, 0u, countsBuf, 0u, maxDraws);
        cmdList.endRenderPass();
    };

    // 1. Reference pass: all 4 clusters via HW rasterizer.
    drawHwPass(refVisTex.get(), refDepthTex.get(), refHwArgsBuf.get(), refHwCountsBuf.get(), 4u);

    // 2. Hybrid pass: HW clusters (0, 2, 3) -> SW cluster (1) -> `VisBufferMerge.hlsl`.
    drawHwPass(hybVisTex.get(), hybDepthTex.get(), hybHwArgsBuf.get(), hybHwCountsBuf.get(), 3u);
    {
        SwRasterParams clearParams{};
        clearParams.rasterParams[0] = kExtent;
        clearParams.rasterParams[1] = kExtent;
        cmdList.setComputePipelineState(swClearPipeline.get());
        rhi::shader::BatchedShaderParameters& cp = cmdList.getScratchShaderParameters();
        cp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(clearParams)), &clearParams);
        cp.setUAVParameter(1u, swVis64Uav.get());
        cmdList.setBatchedShaderParameters(swClearCS.get(), cp);
        cmdList.dispatchComputeShader(kExtent / 8u, kExtent / 8u, 1u);
    }
    {
        const rhi::sync::TransitionInfo uavBarrier(
            swVis64Buf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&uavBarrier, 1u));

        SwRasterParams swParams{};
        gp::memory::copyMemory(swParams.viewProj, viewProj, sizeof(swParams.viewProj));
        swParams.rasterParams[0] = kExtent;
        swParams.rasterParams[1] = kExtent;
        swParams.rasterParams[2] = 0u;
        cmdList.setComputePipelineState(swMainPipeline.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(swParams)), &swParams);
        sp.setShaderResourceViewParameter(1u, posSrv.get());
        sp.setShaderResourceViewParameter(2u, xformSrv.get());
        sp.setShaderResourceViewParameter(3u, instSrv.get());
        sp.setShaderResourceViewParameter(4u, meshletSrv.get());
        sp.setShaderResourceViewParameter(5u, mVertSrv.get());
        sp.setShaderResourceViewParameter(6u, mTriSrv.get());
        sp.setShaderResourceViewParameter(7u, visClusterSrv.get());
        sp.setShaderResourceViewParameter(8u, swIdxSrv.get());
        sp.setUAVParameter(9u, swVis64Uav.get());
        sp.setShaderResourceViewParameter(13u, swArgsSrv.get());
        cmdList.setBatchedShaderParameters(swMainCS.get(), sp);
        cmdList.dispatchIndirectComputeShader(swArgsBuf.get(), 0u);
    }
    {
        const rhi::sync::TransitionInfo toExport[3] = {
            rhi::sync::TransitionInfo(
                swVis64Buf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                hybDepthTex.get(),
                rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                hybVisTex.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toExport, 3u));

        cmdList.setComputePipelineState(depthExportPipeline.get());
        VisBufferDepthExportParams epGlobals{};
        epGlobals.params[0] = kExtent;
        epGlobals.params[1] = kExtent;
        rhi::shader::BatchedShaderParameters& ep = cmdList.getScratchShaderParameters();
        ep.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(epGlobals)), &epGlobals);
        ep.setShaderResourceViewParameter(1u, swVis64Srv.get());
        ep.setShaderResourceViewParameter(2u, hybDepthSrv.get());
        ep.setUAVParameter(3u, hybVisUav.get());
        ep.setUAVParameter(4u, exportedDepthUav.get());
        cmdList.setBatchedShaderParameters(depthExportCS.get(), ep);
        cmdList.dispatchComputeShader(
            (kExtent + kVisBufferDepthExportTileSize - 1u) / kVisBufferDepthExportTileSize,
            (kExtent + kVisBufferDepthExportTileSize - 1u) / kVisBufferDepthExportTileSize,
            1u
        );

        const rhi::sync::TransitionInfo toCopy[2] = {
            rhi::sync::TransitionInfo(
                exportedDepthBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            ),
            rhi::sync::TransitionInfo(
                hybDepthTex.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::CopyDest
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toCopy, 2u));
        cmdList.copyBufferToTexture(exportedDepthBuf.get(), 0u, hybDepthTex.get());
    }

    const rhi::sync::TransitionInfo toRead[2] = {
        rhi::sync::TransitionInfo(refVisTex.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::CopySrc),
        rhi::sync::TransitionInfo(
            hybVisTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toRead, 2u));
    cmdList.blockUntilGPUIdle(true);

    const auto readbackTex = [&](rhi::resource::Texture* tex, gp::Vector<gp::UInt32>& out)
    {
        out.assign(kPixelCount, 0u);
        rhi::resource::TextureLockArgs la{};
        la.texture = tex;
        la.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        const gp::UInt32 rowBytes = kExtent * static_cast<gp::UInt32>(sizeof(gp::UInt32));
        for (gp::UInt32 y = 0u; y < kExtent; ++y)
        {
            gp::memory::copyMemory(
                reinterpret_cast<gp::UInt8*>(out.data()) + static_cast<gp::USize>(y) * rowBytes,
                static_cast<const gp::UInt8*>(lr.data) + static_cast<gp::USize>(y) * lr.stride,
                rowBytes
            );
        }
        rhi->unlockTexture(cmdList, la);
    };

    gp::Vector<gp::UInt32> refVis;
    gp::Vector<gp::UInt32> hybVis;
    readbackTex(refVisTex.get(), refVis);
    readbackTex(hybVisTex.get(), hybVis);

    gp::UInt32 refHits = 0u;
    gp::UInt32 hybHits = 0u;
    gp::UInt32 clusterHits[4u] = {};
    gp::UInt32 mismatchedVisIds = 0u;

    for (gp::USize i = 0u; i < kPixelCount; ++i)
    {
        if (isVisBufferValid(refVis[i]))
        {
            ++refHits;
        }
        if (isVisBufferValid(hybVis[i]))
        {
            ++hybHits;
            const gp::UInt32 slot = unpackVisBufferClusterSlot(hybVis[i]);
            if (slot < 4u)
            {
                ++clusterHits[slot];
            }
        }
        if (refVis[i] != hybVis[i])
        {
            ++mismatchedVisIds;
        }
    }

    EXPECT_GT(refHits, 1000u);
    EXPECT_EQ(hybHits, refHits);
    // Every cluster (adjacent HW left, adjacent SW right, HW background, HW foreground) must be visible.
    EXPECT_GT(clusterHits[0], 100u);
    EXPECT_GT(clusterHits[1], 100u);
    EXPECT_GT(clusterHits[2], 100u);
    EXPECT_GT(clusterHits[3], 50u);
    // Zero seams between adjacent HW and SW clusters and exact depth merge parity!
    EXPECT_EQ(mismatchedVisIds, 0u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(SwRasterTest, HwSwMergeFullFrameMicroTriangleBenchmarkOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rhi::getRHIGlobals().supportsBufferAtomicInt64)
    {
        GTEST_SKIP() << "shaderBufferInt64Atomics unavailable on this Vulkan device.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    ASSERT_NE(rhi, nullptr);

    constexpr gp::UInt32 kWidth = 1280u;
    constexpr gp::UInt32 kHeight = 720u;
    constexpr gp::UInt32 kPixelCount = kWidth * kHeight;
    constexpr gp::UInt32 kGridTiles = 8u;
    constexpr gp::UInt32 kClusterCount = kGridTiles * kGridTiles;   // 64 clusters x 98 tris = 6,272 micro-triangles.

    gp::Vector<gp::Float32> positions;
    gp::Vector<gp::UInt32> uv0;
    gp::Vector<gp::UInt32> meshletVerts;
    gp::Vector<gp::UInt8> meshletTris;
    gp::Vector<rendercore::Meshlet> meshlets;

    for (gp::UInt32 ty = 0u; ty < kGridTiles; ++ty)
    {
        for (gp::UInt32 tx = 0u; tx < kGridTiles; ++tx)
        {
            const gp::Float32 x0 = -0.8f + (1.6f * static_cast<gp::Float32>(tx) / static_cast<gp::Float32>(kGridTiles));
            const gp::Float32 x1 =
                -0.8f + (1.6f * static_cast<gp::Float32>(tx + 1u) / static_cast<gp::Float32>(kGridTiles));
            const gp::Float32 y0 =
                -0.45f + (0.9f * static_cast<gp::Float32>(ty) / static_cast<gp::Float32>(kGridTiles));
            const gp::Float32 y1 =
                -0.45f + (0.9f * static_cast<gp::Float32>(ty + 1u) / static_cast<gp::Float32>(kGridTiles));
            appendRectMicroGridCluster(
                7u, 7u, x0, x1, y0, y1, -6.0f, 0.05f, -0.05f, positions, uv0, meshletVerts, meshletTris, meshlets
            );
        }
    }
    ASSERT_EQ(meshlets.size(), kClusterCount);

    rendercore::PackedTransform3x4 idXform{};
    idXform.rows[0][0] = 1.0f;
    idXform.rows[1][1] = 1.0f;
    idXform.rows[2][2] = 1.0f;
    const gp::Vector<rendercore::PackedTransform3x4> xforms = { idXform };
    GpuSceneInstanceData inst{};
    inst.meshletRange[0] = 0u;
    inst.meshletRange[1] = kClusterCount;
    const gp::Vector<GpuSceneInstanceData> instances = { inst };
    GpuMaterial opaqueMat{};
    opaqueMat.baseColorFactor[3] = 1.0f;
    const gp::Vector<GpuMaterial> materials = { opaqueMat };

    gp::Vector<rendercore::VisibleCluster> visClusters(kClusterCount);
    gp::Vector<rhi::command::DrawIndirectParameters> hwArgs(kClusterCount);
    gp::Vector<gp::UInt32> swIndices(kClusterCount);
    for (gp::UInt32 c = 0u; c < kClusterCount; ++c)
    {
        visClusters[c].instanceIndex = 0u;
        visClusters[c].meshletIndex = c;
        visClusters[c].materialIndex = 0u;
        visClusters[c].flags = rendercore::kVisibleClusterFlagSwRaster;
        hwArgs[c].vertexCountPerInstance = static_cast<gp::UInt32>(meshlets[c].triangleCount) * 3u;
        hwArgs[c].instanceCount = 1u;
        hwArgs[c].startInstanceLocation = c;
        swIndices[c] = c;
    }
    const gp::Vector<gp::UInt32> hwCounts = { kClusterCount };
    const gp::Vector<gp::UInt32> swDispatchArgs = { kClusterCount, 1u, 1u, kClusterCount };

    const auto makeBuf = [&](const char* name,
                             const rhi::resource::BufferUsageFlags usage,
                             const void* data,
                             const gp::UInt32 bytes,
                             const gp::UInt32 stride) -> rhi::resource::BufferRef
    {
        rhi::command::CommandListImmediate& cl = rhi::command::getImmediateCommandList();
        const rhi::sync::ResourceAccess initialState =
            ((usage & rhi::resource::BufferUsageFlags::UnorderedAccess) != rhi::resource::BufferUsageFlags::None)
                ? rhi::sync::ResourceAccess::UAVCompute
                : (((usage & rhi::resource::BufferUsageFlags::DrawIndirect) != rhi::resource::BufferUsageFlags::None)
                       ? (rhi::sync::ResourceAccess::IndirectArgs | rhi::sync::ResourceAccess::SRVCompute)
                       : (rhi::sync::ResourceAccess::SRVGraphicsNonPixel | rhi::sync::ResourceAccess::SRVGraphicsPixel |
                          rhi::sync::ResourceAccess::SRVCompute));
        if (data != nullptr)
        {
            return createSwTestBuffer(
                name, bytes, stride, data, usage | rhi::resource::BufferUsageFlags::Static, initialState
            );
        }
        return cl.createBuffer(
            rhi::resource::BufferCreateDesc::create(name, bytes, stride, usage).setInitialState(initialState)
        );
    };

    const rhi::resource::BufferUsageFlags rawBufUsage =
        rhi::resource::BufferUsageFlags::ByteAddressBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags structSrvUsage =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags indirectUsage = rhi::resource::BufferUsageFlags::DrawIndirect |
                                                          rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                          rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags swVisUsage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                       rhi::resource::BufferUsageFlags::UnorderedAccess |
                                                       rhi::resource::BufferUsageFlags::ShaderResource;

    const rhi::resource::BufferRef posBuf =
        makeBuf("BenchPos", rawBufUsage, positions.data(), static_cast<gp::UInt32>(positions.size() * 4u), 4u);
    const rhi::resource::BufferRef uvBuf =
        makeBuf("BenchUV0", rawBufUsage, uv0.data(), static_cast<gp::UInt32>(uv0.size() * 4u), 4u);
    const rhi::resource::BufferRef xformBuf = makeBuf(
        "BenchXform",
        structSrvUsage,
        xforms.data(),
        static_cast<gp::UInt32>(sizeof(rendercore::PackedTransform3x4)),
        static_cast<gp::UInt32>(sizeof(rendercore::PackedTransform3x4))
    );
    const rhi::resource::BufferRef instBuf = makeBuf(
        "BenchInst",
        structSrvUsage,
        instances.data(),
        static_cast<gp::UInt32>(sizeof(GpuSceneInstanceData)),
        static_cast<gp::UInt32>(sizeof(GpuSceneInstanceData))
    );
    const rhi::resource::BufferRef matBuf = makeBuf(
        "BenchMat",
        structSrvUsage,
        materials.data(),
        static_cast<gp::UInt32>(sizeof(GpuMaterial)),
        static_cast<gp::UInt32>(sizeof(GpuMaterial))
    );
    const rhi::resource::BufferRef meshletBuf = makeBuf(
        "BenchMeshlet",
        structSrvUsage,
        meshlets.data(),
        static_cast<gp::UInt32>(meshlets.size() * sizeof(rendercore::Meshlet)),
        static_cast<gp::UInt32>(sizeof(rendercore::Meshlet))
    );
    const rhi::resource::BufferRef mVertBuf =
        makeBuf("BenchMVert", rawBufUsage, meshletVerts.data(), static_cast<gp::UInt32>(meshletVerts.size() * 4u), 4u);
    const gp::UInt32 mTriBytes = static_cast<gp::UInt32>((meshletTris.size() + 3u) & ~3u);
    meshletTris.resize(mTriBytes, 0u);
    const rhi::resource::BufferRef mTriBuf = makeBuf("BenchMTri", rawBufUsage, meshletTris.data(), mTriBytes, 4u);
    const rhi::resource::BufferRef visClusterBuf = makeBuf(
        "BenchVisCluster",
        structSrvUsage,
        visClusters.data(),
        static_cast<gp::UInt32>(visClusters.size() * sizeof(rendercore::VisibleCluster)),
        static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster))
    );
    const rhi::resource::BufferRef hwArgsBuf = makeBuf(
        "BenchHwArgs",
        indirectUsage,
        hwArgs.data(),
        static_cast<gp::UInt32>(hwArgs.size() * sizeof(rhi::command::DrawIndirectParameters)),
        static_cast<gp::UInt32>(sizeof(rhi::command::DrawIndirectParameters))
    );
    const rhi::resource::BufferRef hwCountsBuf = makeBuf("BenchHwCounts", indirectUsage, hwCounts.data(), 4u, 4u);
    const rhi::resource::BufferRef swIdxBuf =
        makeBuf("BenchSwIdx", structSrvUsage, swIndices.data(), static_cast<gp::UInt32>(swIndices.size() * 4u), 4u);
    const rhi::resource::BufferRef swArgsBuf = makeBuf("BenchSwArgs", indirectUsage, swDispatchArgs.data(), 16u, 4u);
    const rhi::resource::BufferRef swVis64Buf =
        makeBuf("BenchSwVis64", swVisUsage, nullptr, kPixelCount * static_cast<gp::UInt32>(sizeof(gp::UInt64)), 8u);

    const rhi::view::ViewDesc rawSrv =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    const auto makeStructSrv = [&](rhi::resource::Buffer* buf, const gp::UInt32 stride, const gp::UInt32 count)
    {
        return rhi->createShaderResourceView(
            rhi::command::getImmediateCommandList(),
            buf,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(count)
                .asViewDesc()
        );
    };

    const rhi::view::ShaderResourceViewRef posSrv =
        rhi->createShaderResourceView(rhi::command::getImmediateCommandList(), posBuf.get(), rawSrv);
    const rhi::view::ShaderResourceViewRef uvSrv =
        rhi->createShaderResourceView(rhi::command::getImmediateCommandList(), uvBuf.get(), rawSrv);
    const rhi::view::ShaderResourceViewRef xformSrv =
        makeStructSrv(xformBuf.get(), static_cast<gp::UInt32>(sizeof(rendercore::PackedTransform3x4)), 1u);
    const rhi::view::ShaderResourceViewRef instSrv =
        makeStructSrv(instBuf.get(), static_cast<gp::UInt32>(sizeof(GpuSceneInstanceData)), 1u);
    const rhi::view::ShaderResourceViewRef matSrv =
        makeStructSrv(matBuf.get(), static_cast<gp::UInt32>(sizeof(GpuMaterial)), 1u);
    const rhi::view::ShaderResourceViewRef meshletSrv =
        makeStructSrv(meshletBuf.get(), static_cast<gp::UInt32>(sizeof(rendercore::Meshlet)), kClusterCount);
    const rhi::view::ShaderResourceViewRef mVertSrv =
        rhi->createShaderResourceView(rhi::command::getImmediateCommandList(), mVertBuf.get(), rawSrv);
    const rhi::view::ShaderResourceViewRef mTriSrv =
        rhi->createShaderResourceView(rhi::command::getImmediateCommandList(), mTriBuf.get(), rawSrv);
    const rhi::view::ShaderResourceViewRef visClusterSrv =
        makeStructSrv(visClusterBuf.get(), static_cast<gp::UInt32>(sizeof(rendercore::VisibleCluster)), kClusterCount);
    const rhi::view::ShaderResourceViewRef swIdxSrv = makeStructSrv(swIdxBuf.get(), 4u, kClusterCount);
    const rhi::view::ShaderResourceViewRef swArgsSrv = makeStructSrv(swArgsBuf.get(), 4u, kSwRasterArgsUintsPerPass);
    const rhi::view::ShaderResourceViewRef swVis64Srv = makeStructSrv(swVis64Buf.get(), 8u, kPixelCount);
    const rhi::view::UnorderedAccessViewRef swVis64Uav = rhi->createUnorderedAccessView(
        rhi::command::getImmediateCommandList(),
        swVis64Buf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(8u)
            .setNumElements(kPixelCount)
            .asViewDesc()
    );

    const rhi::resource::TextureRef visTex = rhi::command::getImmediateCommandList().createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "BenchVis", static_cast<gp::Int32>(kWidth), static_cast<gp::Int32>(kHeight), kVisBufferFormat
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable |
                rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV
            )
            .setClearValue(rhi::resource::ClearValueBinding::kTransparent)
            .setInitialState(rhi::sync::ResourceAccess::RTV)
    );
    const rhi::resource::TextureRef depthTex = rhi::command::getImmediateCommandList().createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "BenchDepth", static_cast<gp::Int32>(kWidth), static_cast<gp::Int32>(kHeight), rhi::PixelFormat::D32_Float
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::DepthStencilTargetable |
                rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(rhi::resource::ClearValueBinding::kDepthFar)
            .setInitialState(rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite)
    );
    ASSERT_TRUE(visTex.isValid() && depthTex.isValid());

    const rhi::shader::VertexShaderRef visVS = rhi->createVertexShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainVS", rhi::shader::ShaderFrequency::Vertex),
        rhi::shader::ShaderHash{}
    );
    const rhi::shader::PixelShaderRef visPS = rhi->createPixelShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainPS", rhi::shader::ShaderFrequency::Pixel),
        rhi::shader::ShaderHash{}
    );
    const rhi::shader::ComputeShaderRef swClearCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/MicropolyRaster.hlsl",
            "clearCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        rhi::shader::ShaderHash{}
    );
    const rhi::shader::ComputeShaderRef swMainCS = rhi->createComputeShader(
        compileTestShader(
            "virtualgeometry/raster/MicropolyRaster.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        rhi::shader::ShaderHash{}
    );
    const rhi::shader::ComputeShaderRef depthExportCS = rhi->createComputeShader(
        compileTestShader(
            "visbuffer/VisBufferDepthExport.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        rhi::shader::ShaderHash{}
    );

    const rhi::pipeline::BlendStateRef blendState = rhi->createBlendState(rhi::pipeline::BlendStateDesc{});
    const rhi::pipeline::RasterizerStateRef rasterState = rhi->createRasterizerState(
        rhi::pipeline::RasterizerStateDesc(
            rhi::pipeline::RasterizerFillMode::Solid, rhi::pipeline::RasterizerCullMode::None, false
        )
    );
    const rhi::pipeline::DepthStencilStateRef depthState = rhi->createDepthStencilState(
        rhi::pipeline::DepthStencilStateDesc(true, rhi::pipeline::CompareFunction::DepthNearOrEqual)
    );
    const rhi::pipeline::SamplerStateRef samplerState = rhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Point,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );

    rhi::pipeline::GraphicsPipelineStateInitializer hwInit{};
    hwInit.boundShaderState.setVertexShader(visVS.get());
    hwInit.boundShaderState.setPixelShader(visPS.get());
    hwInit.blendState = blendState.get();
    hwInit.rasterizerState = rasterState.get();
    hwInit.depthStencilState = depthState.get();
    hwInit.primitiveType = rhi::pipeline::PrimitiveType::TriangleList;
    hwInit.renderTargetsEnabled = 1u;
    hwInit.renderTargetFormats[0] = kVisBufferFormat;
    hwInit.renderTargetFlags[0] = rhi::resource::TextureCreateFlags::RenderTargetable;
    hwInit.depthStencilTargetFormat = rhi::PixelFormat::D32_Float;
    hwInit.depthStencilTargetFlag = rhi::resource::TextureCreateFlags::DepthStencilTargetable;
    hwInit.depthTargetLoadAction = rhi::command::RenderTargetLoadAction::Clear;
    hwInit.depthTargetStoreAction = rhi::command::RenderTargetStoreAction::Store;
    hwInit.depthStencilAccess = rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;
    const rhi::pipeline::GraphicsPipelineStateRef hwPipeline = rhi->createGraphicsPipelineState(hwInit);

    const rhi::pipeline::ComputePipelineStateRef depthExportPipeline =
        rhi->createComputePipelineState(depthExportCS.get());

    const rhi::pipeline::ComputePipelineStateRef swClearPipeline = rhi->createComputePipelineState(swClearCS.get());
    const rhi::pipeline::ComputePipelineStateRef swMainPipeline = rhi->createComputePipelineState(swMainCS.get());

    const rhi::resource::BufferRef benchExportedDepthBuf = rhi::command::getImmediateCommandList().createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "BenchExportedDepth",
            kPixelCount * static_cast<gp::UInt32>(sizeof(gp::Float32)),
            static_cast<gp::UInt32>(sizeof(gp::Float32)),
            rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
                rhi::resource::BufferUsageFlags::ShaderResource
        )
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    const rhi::view::UnorderedAccessViewRef benchExportedDepthUav = rhi->createUnorderedAccessView(
        rhi::command::getImmediateCommandList(),
        benchExportedDepthBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<gp::UInt32>(sizeof(gp::Float32)))
            .setNumElements(kPixelCount)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef benchDepthSrv = rhi->createShaderResourceView(
        rhi::command::getImmediateCommandList(), depthTex.get(),         rhi::view::ViewDesc::createTextureSRV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef benchVisUav = rhi->createUnorderedAccessView(
        rhi::command::getImmediateCommandList(), visTex.get(),         rhi::view::ViewDesc::createTextureUAV()
            .setDimension(rhi::resource::TextureDimension::Texture2D)
            .asViewDesc()
    );

    gp::Float32 viewProj[16]{};
    makeSwTestViewProj(viewProj);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const auto runHwIter = [&]()
    {
        rhi::command::RenderPassInfo rpInfo(
            visTex.get(),
            rhi::command::RenderTargetActions::ClearStore,
            depthTex.get(),
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "BenchHwVis");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kWidth), static_cast<gp::Float32>(kHeight), 1.0f
        );
        cmdList.setGraphicsPipelineState(hwPipeline.get(), 0u, true);
        rhi::shader::BatchedShaderParameters& vp = cmdList.getScratchShaderParameters();
        vp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(viewProj)), viewProj);
        vp.setShaderResourceViewParameter(1u, posSrv.get());
        vp.setShaderResourceViewParameter(2u, uvSrv.get());
        vp.setShaderResourceViewParameter(3u, xformSrv.get());
        vp.setShaderResourceViewParameter(4u, instSrv.get());
        vp.setShaderResourceViewParameter(5u, meshletSrv.get());
        vp.setShaderResourceViewParameter(6u, mVertSrv.get());
        vp.setShaderResourceViewParameter(7u, mTriSrv.get());
        vp.setShaderResourceViewParameter(8u, visClusterSrv.get());
        cmdList.setBatchedShaderParameters(visVS.get(), vp);
        rhi::shader::BatchedShaderParameters& pp = cmdList.getScratchShaderParameters();
        pp.setShaderResourceViewParameter(0u, matSrv.get());
        pp.setShaderSampler(1u, samplerState.get());
        cmdList.setBatchedShaderParameters(visPS.get(), pp);
        cmdList.multiDrawPrimitiveIndirect(hwArgsBuf.get(), 0u, hwCountsBuf.get(), 0u, kClusterCount);
        cmdList.endRenderPass();
    };

    const auto runSwMergeIter = [&]()
    {
        SwRasterParams swParams{};
        gp::memory::copyMemory(swParams.viewProj, viewProj, sizeof(swParams.viewProj));
        swParams.rasterParams[0] = kWidth;
        swParams.rasterParams[1] = kHeight;
        swParams.rasterParams[2] = 0u;
        cmdList.setComputePipelineState(swClearPipeline.get());
        rhi::shader::BatchedShaderParameters& cp = cmdList.getScratchShaderParameters();
        cp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(swParams)), &swParams);
        cp.setUAVParameter(1u, swVis64Uav.get());
        cmdList.setBatchedShaderParameters(swClearCS.get(), cp);
        cmdList.dispatchComputeShader((kWidth + 7u) / 8u, (kHeight + 7u) / 8u, 1u);

        const rhi::sync::TransitionInfo uavBarrier(
            swVis64Buf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&uavBarrier, 1u));

        cmdList.setComputePipelineState(swMainPipeline.get());
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(swParams)), &swParams);
        sp.setShaderResourceViewParameter(1u, posSrv.get());
        sp.setShaderResourceViewParameter(2u, xformSrv.get());
        sp.setShaderResourceViewParameter(3u, instSrv.get());
        sp.setShaderResourceViewParameter(4u, meshletSrv.get());
        sp.setShaderResourceViewParameter(5u, mVertSrv.get());
        sp.setShaderResourceViewParameter(6u, mTriSrv.get());
        sp.setShaderResourceViewParameter(7u, visClusterSrv.get());
        sp.setShaderResourceViewParameter(8u, swIdxSrv.get());
        sp.setUAVParameter(9u, swVis64Uav.get());
        sp.setShaderResourceViewParameter(13u, swArgsSrv.get());
        cmdList.setBatchedShaderParameters(swMainCS.get(), sp);
        cmdList.dispatchIndirectComputeShader(swArgsBuf.get(), 0u);

        const rhi::sync::TransitionInfo toExport[3] = {
            rhi::sync::TransitionInfo(
                swVis64Buf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                depthTex.get(),
                rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite,
                rhi::sync::ResourceAccess::SRVCompute
            ),
            rhi::sync::TransitionInfo(
                visTex.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toExport, 3u));

        cmdList.setComputePipelineState(depthExportPipeline.get());
        VisBufferDepthExportParams epGlobals{};
        epGlobals.params[0] = kWidth;
        epGlobals.params[1] = kHeight;
        rhi::shader::BatchedShaderParameters& ep = cmdList.getScratchShaderParameters();
        ep.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(epGlobals)), &epGlobals);
        ep.setShaderResourceViewParameter(1u, swVis64Srv.get());
        ep.setShaderResourceViewParameter(2u, benchDepthSrv.get());
        ep.setUAVParameter(3u, benchVisUav.get());
        ep.setUAVParameter(4u, benchExportedDepthUav.get());
        cmdList.setBatchedShaderParameters(depthExportCS.get(), ep);
        cmdList.dispatchComputeShader(
            (kWidth + kVisBufferDepthExportTileSize - 1u) / kVisBufferDepthExportTileSize,
            (kHeight + kVisBufferDepthExportTileSize - 1u) / kVisBufferDepthExportTileSize,
            1u
        );

        const rhi::sync::TransitionInfo toCopy[2] = {
            rhi::sync::TransitionInfo(
                benchExportedDepthBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            ),
            rhi::sync::TransitionInfo(
                depthTex.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::CopyDest
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toCopy, 2u));
        cmdList.copyBufferToTexture(benchExportedDepthBuf.get(), 0u, depthTex.get());

        const rhi::sync::TransitionInfo toReset[4] = {
            rhi::sync::TransitionInfo(
                swVis64Buf.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                benchExportedDepthBuf.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                depthTex.get(),
                rhi::sync::ResourceAccess::CopyDest,
                rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite
            ),
            rhi::sync::TransitionInfo(
                visTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::RTV
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toReset, 4u));
    };

    constexpr gp::UInt32 kWarmup = 5u;
    constexpr gp::UInt32 kIters = 20u;

    for (gp::UInt32 i = 0u; i < kWarmup; ++i)
    {
        runHwIter();
    }
    cmdList.blockUntilGPUIdle(true);
    const gp::UInt64 t0 = gp::platform::Time::nowNanoseconds();
    for (gp::UInt32 i = 0u; i < kIters; ++i)
    {
        runHwIter();
    }
    cmdList.blockUntilGPUIdle(true);
    const gp::UInt64 t1 = gp::platform::Time::nowNanoseconds();
    const gp::Float64 hwMs = static_cast<gp::Float64>(t1 - t0) / 1.0e6 / kIters;

    for (gp::UInt32 i = 0u; i < kWarmup; ++i)
    {
        runSwMergeIter();
    }
    cmdList.blockUntilGPUIdle(true);
    const gp::UInt64 t2 = gp::platform::Time::nowNanoseconds();
    for (gp::UInt32 i = 0u; i < kIters; ++i)
    {
        runSwMergeIter();
    }
    cmdList.blockUntilGPUIdle(true);
    const gp::UInt64 t3 = gp::platform::Time::nowNanoseconds();
    const gp::Float64 swMergeMs = static_cast<gp::Float64>(t3 - t2) / 1.0e6 / kIters;

    // 1280x720, 64 clusters (6272 micro-tris); timings land in the gtest XML report (`--gtest_output=xml`).
    RecordProperty("HwMsPerFrame", hwMs);
    RecordProperty("SwMergeMsPerFrame", swMergeMs);

    EXPECT_GT(hwMs, 0.0);
    EXPECT_GT(swMergeMs, 0.0);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
