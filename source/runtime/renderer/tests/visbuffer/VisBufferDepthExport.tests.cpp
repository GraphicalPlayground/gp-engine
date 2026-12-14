// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"      // IWYU pragma: keep
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"
#include "core/ResourceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "device/RHIModuleDiscovery.hpp"
#include "memory/Memory.hpp"
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/ComputePipelineState.hpp"    // IWYU pragma: keep
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/RasterizerStateDesc.hpp"
#include "resources/Buffer.hpp"   // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "shaders/ComputeShader.hpp"       // IWYU pragma: keep
#include "shaders/PixelShader.hpp"         // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "shaders/VertexShader.hpp"        // IWYU pragma: keep
#include "sync/Transition.hpp"             // IWYU pragma: keep
#include "validation/ValidationRHI.hpp"    // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include "visbuffer/VisibilityBuffer.hpp"
#include <bit>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

[[nodiscard]] rhi::resource::BufferRef createDepthExportTestBuffer(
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

[[nodiscard]] gp::UInt64 packSwVis64(const gp::Float32 depth, const gp::UInt32 visId) noexcept
{
    return (static_cast<gp::UInt64>(std::bit_cast<gp::UInt32>(depth)) << 32u) | static_cast<gp::UInt64>(visId);
}

}   // namespace

/// @brief Live Vulkan GPU test (P3.8 Done gate): runs compute `VisBufferDepthExport.hlsl` + `copyBufferToTexture` into
///        `SceneDepth` (`D32_Float`), then draws depth-tested quads (translucency / decals, `DepthWrite = false`,
///        Reverse-Z `DepthNearOrEqual`) and verifies pixel-exact occlusion against both HW and SW surfaces.
TEST(VisBufferDepthExportTest, ExportedDepthTestsTranslucencyAndDecalsAgainstHwAndSwSurfacesOnVulkan)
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
    const rhi::shader::ComputeShaderRef exportCS = rhi->createComputeShader(
        compileTestShader(
            "visbuffer/VisBufferDepthExport.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::VertexShaderRef probeVS = rhi->createVertexShader(
        compileTestShader(
            "/Engine/RendererTests/visbuffer/DepthTestQuadProbe.hlsl", "mainVS", rhi::shader::ShaderFrequency::Vertex
        ),
        hash
    );
    const rhi::shader::PixelShaderRef probePS = rhi->createPixelShader(
        compileTestShader(
            "/Engine/RendererTests/visbuffer/DepthTestQuadProbe.hlsl", "mainPS", rhi::shader::ShaderFrequency::Pixel
        ),
        hash
    );
    ASSERT_TRUE(exportCS.isValid() && probeVS.isValid() && probePS.isValid());

    const rhi::pipeline::ComputePipelineStateRef exportPso = rhi->createComputePipelineState(exportCS.get());
    ASSERT_TRUE(exportPso.isValid());

    const rhi::pipeline::BlendStateRef blendState = rhi->createBlendState(rhi::pipeline::BlendStateDesc{});
    const rhi::pipeline::RasterizerStateRef rasterState = rhi->createRasterizerState(
        rhi::pipeline::RasterizerStateDesc(
            rhi::pipeline::RasterizerFillMode::Solid, rhi::pipeline::RasterizerCullMode::None, false
        )
    );
    // Translucency / decal depth state: depth-read-only Reverse-Z `>=` (`DepthNearOrEqual`).
    const rhi::pipeline::DepthStencilStateRef readOnlyDepthState = rhi->createDepthStencilState(
        rhi::pipeline::DepthStencilStateDesc(false, rhi::pipeline::CompareFunction::DepthNearOrEqual)
    );
    rhi::pipeline::GraphicsPipelineStateInitializer probeInit{};
    probeInit.boundShaderState.setVertexShader(probeVS.get());
    probeInit.boundShaderState.setPixelShader(probePS.get());
    probeInit.blendState = blendState.get();
    probeInit.rasterizerState = rasterState.get();
    probeInit.depthStencilState = readOnlyDepthState.get();
    probeInit.primitiveType = rhi::pipeline::PrimitiveType::TriangleList;
    probeInit.renderTargetsEnabled = 1u;
    probeInit.renderTargetFormats[0] = rhi::PixelFormat::R32_UInt;
    probeInit.renderTargetFlags[0] = rhi::resource::TextureCreateFlags::RenderTargetable;
    probeInit.depthStencilTargetFormat = rhi::PixelFormat::D32_Float;
    probeInit.depthStencilTargetFlag = rhi::resource::TextureCreateFlags::DepthStencilTargetable;
    probeInit.depthTargetLoadAction = rhi::command::RenderTargetLoadAction::Load;
    probeInit.depthTargetStoreAction = rhi::command::RenderTargetStoreAction::Store;
    probeInit.depthStencilAccess = rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop;
    const rhi::pipeline::GraphicsPipelineStateRef probePso = rhi->createGraphicsPipelineState(probeInit);
    ASSERT_TRUE(probePso.isValid());

    constexpr gp::UInt32 kExtent = 32u;
    constexpr gp::UInt32 kPixelCount = kExtent * kExtent;

    // Seed initial HW SceneDepth and SW VisBuffer64 across 4 vertical bands:
    //   Band 0 (x in [0,  8)): HW depth = 0.3, SW depth = 0.1 (visId 77) -> HW wins (depth 0.3, visId 10)
    //   Band 1 (x in [8, 16)): HW depth = 0.3, SW depth = 0.8 (visId 99) -> SW wins (depth 0.8, visId 99)
    //   Band 2 (x in [16,24)): HW depth = 0.0, SW depth = 0.7 (visId 42) -> SW wins (depth 0.7, visId 42)
    //   Band 3 (x in [24,32)): HW depth = 0.0, SW empty                  -> Sky     (depth 0.0, visId 0)
    gp::Vector<gp::Float32> hwDepthData(kPixelCount, 0.0f);
    gp::Vector<gp::UInt32> hwVisData(kPixelCount, 0u);
    gp::Vector<gp::UInt64> swVis64Data(kPixelCount, 0ull);
    for (gp::UInt32 y = 0u; y < kExtent; ++y)
    {
        for (gp::UInt32 x = 0u; x < kExtent; ++x)
        {
            const gp::UInt32 idx = y * kExtent + x;
            if (x < 8u)
            {
                hwDepthData[idx] = 0.3f;
                hwVisData[idx] = 10u;
                swVis64Data[idx] = packSwVis64(0.1f, 77u);
            }
            else if (x < 16u)
            {
                hwDepthData[idx] = 0.3f;
                hwVisData[idx] = 10u;
                swVis64Data[idx] = packSwVis64(0.8f, 99u);
            }
            else if (x < 24u)
            {
                hwDepthData[idx] = 0.0f;
                hwVisData[idx] = 0u;
                swVis64Data[idx] = packSwVis64(0.7f, 42u);
            }
        }
    }

    constexpr rhi::resource::BufferUsageFlags kReadUsage =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::ShaderResource;
    constexpr rhi::resource::BufferUsageFlags kRwUsage = rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                         rhi::resource::BufferUsageFlags::ShaderResource |
                                                         rhi::resource::BufferUsageFlags::UnorderedAccess;

    const rhi::resource::BufferRef hwDepthSeedBuf = createDepthExportTestBuffer(
        "DEHwDepthSeed",
        kPixelCount * static_cast<gp::UInt32>(sizeof(gp::Float32)),
        static_cast<gp::UInt32>(sizeof(gp::Float32)),
        hwDepthData.data(),
        kReadUsage,
        rhi::sync::ResourceAccess::CopySrc
    );
    const rhi::resource::BufferRef hwVisSeedBuf = createDepthExportTestBuffer(
        "DEHwVisSeed",
        kPixelCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
        static_cast<gp::UInt32>(sizeof(gp::UInt32)),
        hwVisData.data(),
        kReadUsage,
        rhi::sync::ResourceAccess::CopySrc
    );
    const rhi::resource::BufferRef swVis64Buf = createDepthExportTestBuffer(
        "DESwVis64",
        kPixelCount * static_cast<gp::UInt32>(sizeof(gp::UInt64)),
        static_cast<gp::UInt32>(sizeof(gp::UInt64)),
        swVis64Data.data(),
        kReadUsage,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef exportedDepthBuf = createDepthExportTestBuffer(
        "DEExportedDepth",
        kPixelCount * static_cast<gp::UInt32>(sizeof(gp::Float32)),
        static_cast<gp::UInt32>(sizeof(gp::Float32)),
        nullptr,
        kRwUsage,
        rhi::sync::ResourceAccess::UAVCompute
    );

    const rhi::resource::TextureRef sceneDepth = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "DESceneDepth",
            static_cast<gp::Int32>(kExtent),
            static_cast<gp::Int32>(kExtent),
            rhi::PixelFormat::D32_Float
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::DepthStencilTargetable |
                rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(rhi::resource::ClearValueBinding::kDepthFar)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    const rhi::resource::TextureRef visTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "DEVisBuffer", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), kVisBufferFormat
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable |
                rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV
            )
            .setClearValue(rhi::resource::ClearValueBinding::kTransparent)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    const rhi::resource::TextureRef translucencyOut = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "DETranslucencyOut",
            static_cast<gp::Int32>(kExtent),
            static_cast<gp::Int32>(kExtent),
            rhi::PixelFormat::R32_UInt
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(rhi::resource::ClearValueBinding::kTransparent)
            .setInitialState(rhi::sync::ResourceAccess::RTV)
    );
    ASSERT_TRUE(sceneDepth.isValid() && visTex.isValid() && translucencyOut.isValid());

    // Upload initial HW depth + vis buffer contents.
    cmdList.copyBufferToTexture(hwDepthSeedBuf.get(), 0u, sceneDepth.get());
    cmdList.copyBufferToTexture(hwVisSeedBuf.get(), 0u, visTex.get());

    const rhi::sync::TransitionInfo toExport[2] = {
        rhi::sync::TransitionInfo(
            sceneDepth.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        ),
        rhi::sync::TransitionInfo(
            visTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::UAVCompute
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toExport, 2u));

    const rhi::view::ShaderResourceViewRef swVis64Srv = rhi->createShaderResourceView(
        cmdList,
        swVis64Buf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<gp::UInt32>(sizeof(gp::UInt64)))
            .setNumElements(kPixelCount)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef depthSrv = rhi->createShaderResourceView(
        cmdList,
        sceneDepth.get(),
        rhi::view::ViewDesc::createTextureSRV().setDimension(rhi::resource::TextureDimension::Texture2D).asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef visUav = rhi->createUnorderedAccessView(
        cmdList,
        visTex.get(),
        rhi::view::ViewDesc::createTextureUAV().setDimension(rhi::resource::TextureDimension::Texture2D).asViewDesc()
    );
    const rhi::view::UnorderedAccessViewRef exportedDepthUav = rhi->createUnorderedAccessView(
        cmdList,
        exportedDepthBuf.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<gp::UInt32>(sizeof(gp::Float32)))
            .setNumElements(kPixelCount)
            .asViewDesc()
    );

    // 1. Run compute Depth Export.
    cmdList.setComputePipelineState(exportPso.get());
    {
        VisBufferDepthExportParams params{};
        params.params[0] = kExtent;
        params.params[1] = kExtent;
        rhi::shader::BatchedShaderParameters& sp = cmdList.getScratchShaderParameters();
        sp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(params)), &params);
        sp.setShaderResourceViewParameter(1u, swVis64Srv.get());
        sp.setShaderResourceViewParameter(2u, depthSrv.get());
        sp.setUAVParameter(3u, visUav.get());
        sp.setUAVParameter(4u, exportedDepthUav.get());
        cmdList.setBatchedShaderParameters(exportCS.get(), sp);
    }
    cmdList.dispatchComputeShader(kExtent / kVisBufferDepthExportTileSize, kExtent / kVisBufferDepthExportTileSize, 1u);

    // 2. Copy exported depth buffer into hardware `D32_Float` SceneDepth.
    const rhi::sync::TransitionInfo toCopy[2] = {
        rhi::sync::TransitionInfo(
            exportedDepthBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            sceneDepth.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::CopyDest
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toCopy, 2u));
    cmdList.copyBufferToTexture(exportedDepthBuf.get(), 0u, sceneDepth.get());

    const rhi::sync::TransitionInfo toDepthRead(
        sceneDepth.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::DSVRead
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toDepthRead, 1u));

    // 3. Draw a depth-tested translucency/decal quad at Reverse-Z depth = 0.5:
    //    Should PASS on Band 0 (0.5 >= 0.3) and Band 3 (0.5 >= 0.0),
    //    and FAIL on Band 1 (0.5 < 0.8) and Band 2 (0.5 < 0.7).
    {
        rhi::command::RenderPassInfo rp(
            translucencyOut.get(),
            rhi::command::RenderTargetActions::ClearStore,
            sceneDepth.get(),
            rhi::command::DepthStencilTargetActions::LoadDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthReadStencilNop
        );
        cmdList.beginRenderPass(rp, "TranslucencyDepthTest");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kExtent), static_cast<gp::Float32>(kExtent), 1.0f
        );
        cmdList.setGraphicsPipelineState(probePso.get(), 0u, true);
        const gp::Float32 probeDepth[4] = { 0.5f, 0.0f, 0.0f, 0.0f };
        rhi::shader::BatchedShaderParameters& vp = cmdList.getScratchShaderParameters();
        vp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(probeDepth)), probeDepth);
        cmdList.setBatchedShaderParameters(probeVS.get(), vp);
        cmdList.drawPrimitive(0u, 1u, 1u);
        cmdList.endRenderPass();
    }

    const rhi::sync::TransitionInfo toRead[2] = {
        rhi::sync::TransitionInfo(
            visTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            translucencyOut.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::CopySrc
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toRead, 2u));
    cmdList.blockUntilGPUIdle(true);

    const auto readbackTex = [&](rhi::resource::Texture* const tex, gp::Vector<gp::UInt32>& out)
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

    gp::Vector<gp::UInt32> visOut{};
    gp::Vector<gp::UInt32> transOut{};
    readbackTex(visTex.get(), visOut);
    readbackTex(translucencyOut.get(), transOut);

    for (gp::UInt32 y = 0u; y < kExtent; ++y)
    {
        for (gp::UInt32 x = 0u; x < kExtent; ++x)
        {
            const gp::UInt32 idx = y * kExtent + x;
            if (x < 8u)
            {
                EXPECT_EQ(visOut[idx], 10u);
                EXPECT_EQ(transOut[idx], 1u);
            }
            else if (x < 16u)
            {
                EXPECT_EQ(visOut[idx], 99u);
                EXPECT_EQ(transOut[idx], 0u);
            }
            else if (x < 24u)
            {
                EXPECT_EQ(visOut[idx], 42u);
                EXPECT_EQ(transOut[idx], 0u);
            }
            else
            {
                EXPECT_EQ(visOut[idx], 0u);
                EXPECT_EQ(transOut[idx], 1u);
            }
        }
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
