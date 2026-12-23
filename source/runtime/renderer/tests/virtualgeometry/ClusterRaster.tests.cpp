// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"
#include "core/ResourceEnums.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/Meshlet.hpp"
#include "memory/Memory.hpp"
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/RasterizerStateDesc.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuScene.hpp"
#include "shaders/MeshShader.hpp"         // IWYU pragma: keep
#include "shaders/PixelShader.hpp"        // IWYU pragma: keep
#include "shaders/ShaderParameters.hpp"
#include "shaders/VertexShader.hpp"       // IWYU pragma: keep
#include "sync/Transition.hpp"            // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterCulling.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Uploads `data` into a new structured or raw buffer and transitions it to `finalAccess`.
[[nodiscard]] rhi::resource::BufferRef createTestBuffer(
    const char* const name,
    const gp::UInt32 byteSize,
    const gp::UInt32 stride,
    const void* const data,
    const rhi::resource::BufferUsageFlags usage,
    const rhi::sync::ResourceAccess finalAccess
)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    rhi::resource::BufferRef buffer = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(name, byteSize, stride, usage)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    if (!buffer.isValid())
    {
        return buffer;
    }
    void* const mapped = cmdList.lockBuffer(buffer.get(), 0u, byteSize, rhi::resource::ResourceLockMode::WriteOnly);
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
        cmdList.unlockBuffer(buffer.get());
    }
    const rhi::sync::TransitionInfo tr(buffer.get(), rhi::sync::ResourceAccess::CopyDest, finalAccess);
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    return buffer;
}

/// @brief Builds a right-handed Reverse-Z perspective view-projection at the origin looking along `-Z`.
void makeParityViewProj(gp::Float32 (&outVP)[16]) noexcept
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

/// @brief Reads back a 2D `R8G8B8A8_UNorm` texture into a tight RGBA8 vector.
[[nodiscard]] gp::Vector<gp::UInt8> readbackRgba8(rhi::resource::Texture* const tex, const gp::UInt32 extent)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    gp::Vector<gp::UInt8> pixels(static_cast<gp::USize>(extent) * extent * 4u, 0u);
    rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = tex;
    lockArgs.mipIndex = 0u;
    lockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
    const rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
    if (locked.data != nullptr)
    {
        const gp::UInt32 rowBytes = extent * 4u;
        for (gp::UInt32 y = 0u; y < extent; ++y)
        {
            gp::memory::copyMemory(
                pixels.data() + static_cast<gp::USize>(y) * rowBytes,
                static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride,
                rowBytes
            );
        }
        rhi->unlockTexture(cmdList, lockArgs);
    }
    return pixels;
}

}   // namespace

/// @brief Verifies `r.Cluster.UseMeshShaders` CVar is registered, defaults to true, and toggles cleanly.
TEST(ClusterRasterTest, CVarTogglesClusterMeshShaders)
{
    gp::console::IConsoleVariable* const var =
        gp::console::IConsoleManager::get().findConsoleVariable("r.Cluster.UseMeshShaders");
    ASSERT_NE(var, nullptr);
    const bool original = var->getBool();
    EXPECT_TRUE(original);

    (void)var->set(true);
    EXPECT_TRUE(var->getBool());
    (void)var->set(false);
    EXPECT_FALSE(var->getBool());
    static_cast<void>(var->set(original));
}

/// @brief Live Vulkan parity test: rasterizes two overlapping meshlets via both the universal vertex-pulling baseline
///        (`ClusterGeometry.hlsl:mainVS` + `multiDrawPrimitiveIndirect` / `vkCmdDrawIndirectCount`) and
///        `VK_EXT_mesh_shader` (`ClusterGeometry.hlsl:mainMS` + `dispatchIndirectMeshShader` /
///        `vkCmdDrawMeshTasksIndirectEXT`) and asserts pixel-exact output across all 64x64 RGBA pixels.
TEST(ClusterRasterTest, VertexPullingAndMeshShaderRenderPixelIdenticallyOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rhi::getRHIGlobals().supportsMeshShadersTier0)
    {
        GTEST_SKIP() << "VK_EXT_mesh_shader unavailable on this GPU.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    // Compile shaders (VS, MS, PS).
    const rhi::shader::ShaderHash hash{};
    const rhi::shader::VertexShaderRef clusterVS = rhi->createVertexShader(
        compileTestShader("virtualgeometry/ClusterGeometry.hlsl", "mainVS", rhi::shader::ShaderFrequency::Vertex), hash
    );
    const rhi::shader::MeshShaderRef clusterMS = rhi->createMeshShader(
        compileTestShader("virtualgeometry/ClusterGeometry.hlsl", "mainMS", rhi::shader::ShaderFrequency::Mesh), hash
    );
    const rhi::shader::PixelShaderRef parityPS = rhi->createPixelShader(
        compileTestShader(
            "/Engine/RendererTests/virtualgeometry/ClusterParity.hlsl", "mainPS", rhi::shader::ShaderFrequency::Pixel
        ),
        hash
    );
    ASSERT_TRUE(clusterVS.isValid() && clusterMS.isValid() && parityPS.isValid());

    // Fixed-function states (Reverse-Z depth write).
    const rhi::pipeline::BlendStateRef blendState = rhi->createBlendState(rhi::pipeline::BlendStateDesc{});
    const rhi::pipeline::RasterizerStateRef rasterState = rhi->createRasterizerState(
        rhi::pipeline::RasterizerStateDesc(
            rhi::pipeline::RasterizerFillMode::Solid, rhi::pipeline::RasterizerCullMode::None, false
        )
    );
    const rhi::pipeline::DepthStencilStateRef depthState = rhi->createDepthStencilState(
        rhi::pipeline::DepthStencilStateDesc(true, rhi::pipeline::CompareFunction::DepthNearOrEqual)
    );
    ASSERT_TRUE(blendState.isValid() && rasterState.isValid() && depthState.isValid());

    rhi::pipeline::GraphicsPipelineStateInitializer psoInit{};
    psoInit.blendState = blendState.get();
    psoInit.rasterizerState = rasterState.get();
    psoInit.depthStencilState = depthState.get();
    psoInit.primitiveType = rhi::pipeline::PrimitiveType::TriangleList;
    psoInit.renderTargetsEnabled = 1u;
    psoInit.renderTargetFormats[0] = rhi::PixelFormat::R8G8B8A8_UNorm;
    psoInit.renderTargetFlags[0] =
        rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource;
    psoInit.depthStencilTargetFormat = rhi::PixelFormat::D32_Float;
    psoInit.depthStencilTargetFlag = rhi::resource::TextureCreateFlags::DepthStencilTargetable;
    psoInit.depthTargetLoadAction = rhi::command::RenderTargetLoadAction::Clear;
    psoInit.depthTargetStoreAction = rhi::command::RenderTargetStoreAction::Store;
    psoInit.depthStencilAccess = rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop;
    psoInit.boundShaderState.setPixelShader(parityPS.get());

    psoInit.boundShaderState.setVertexShader(clusterVS.get());
    const rhi::pipeline::GraphicsPipelineStateRef vsPipeline = rhi->createGraphicsPipelineState(psoInit);

    psoInit.boundShaderState.setVertexShader(nullptr);
    psoInit.boundShaderState.setMeshShader(clusterMS.get());
    const rhi::pipeline::GraphicsPipelineStateRef msPipeline = rhi->createGraphicsPipelineState(psoInit);
    ASSERT_TRUE(vsPipeline.isValid() && msPipeline.isValid());

    // Build 2 overlapping quads (8 vertices, 2 meshlets of 2 triangles each, 2 instances with different materials).
    const gp::Float32 positions[8u * 3u] = {
        // Meshlet 0: back quad at z = -4.0
        -2.5f,
        -2.5f,
        -4.0f,
        2.5f,
        -2.5f,
        -4.0f,
        2.5f,
        2.5f,
        -4.0f,
        -2.5f,
        2.5f,
        -4.0f,
        // Meshlet 1: front quad at z = -2.5 (overlaps center)
        -1.0f,
        -1.0f,
        -2.5f,
        1.0f,
        -1.0f,
        -2.5f,
        1.0f,
        1.0f,
        -2.5f,
        -1.0f,
        1.0f,
        -2.5f,
    };
    // Octahedral (0, 0) encodes normal (0, 0, +1); tangent (0, 0) + sign +1 -> 0x00000000.
    const gp::UInt32 tangentFrames[8u * 2u] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    const gp::UInt32 uv0[8u] = { 0x00000000u, 0x0000FFFFu, 0xFFFFFFFFu, 0xFFFF0000u,
                                 0x00000000u, 0x0000FFFFu, 0xFFFFFFFFu, 0xFFFF0000u };
    const gp::UInt32 meshletVertices[8u] = { 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u };
    // 2 meshlets * 6 bytes each, 4-byte aligned (meshlet 0 at byte 0, meshlet 1 at byte 8).
    const gp::UInt8 meshletTriangles[16u] = { 0u, 1u, 2u, 0u, 2u, 3u, 0u, 0u, 0u, 1u, 2u, 0u, 2u, 3u, 0u, 0u };

    rendercore::Meshlet meshlets[2]{};
    meshlets[0].vertexOffset = 0u;
    meshlets[0].triangleOffset = 0u;
    meshlets[0].vertexCount = 4u;
    meshlets[0].triangleCount = 2u;
    meshlets[0].flags = rendercore::MeshletFlags::LeafCluster;
    meshlets[0].materialSlot = 0u;

    meshlets[1].vertexOffset = 4u;
    meshlets[1].triangleOffset = 8u;
    meshlets[1].vertexCount = 4u;
    meshlets[1].triangleCount = 2u;
    meshlets[1].flags = rendercore::MeshletFlags::LeafCluster;
    meshlets[1].materialSlot = 1u;

    rendercore::PackedTransform3x4 transforms[2]{};
    for (gp::UInt32 i = 0u; i < 2u; ++i)
    {
        transforms[i].rows[0][0] = 1.0f;
        transforms[i].rows[1][1] = 1.0f;
        transforms[i].rows[2][2] = 1.0f;
    }

    GpuSceneInstanceData instances[2]{};
    instances[0].indexCount = 6u;
    instances[0].materialIndex = 1u;
    instances[0].meshletRange[0] = 0u;
    instances[0].meshletRange[1] = 1u;
    instances[1].indexCount = 6u;
    instances[1].materialIndex = 2u;
    instances[1].meshletRange[0] = 1u;
    instances[1].meshletRange[1] = 1u;

    const rendercore::VisibleCluster visibleClusters[2] = {
        rendercore::VisibleCluster{ 0u, 0u, 1u, static_cast<gp::UInt32>(rendercore::MeshletFlags::LeafCluster) },
        rendercore::VisibleCluster{ 1u, 1u, 2u, static_cast<gp::UInt32>(rendercore::MeshletFlags::LeafCluster) }
    };
    const rhi::command::DrawIndirectParameters clusterArgs[2] = {
        rhi::command::DrawIndirectParameters{ 6u, 1u, 0u, 0u },
        rhi::command::DrawIndirectParameters{ 6u, 1u, 0u, 1u }
    };
    // Dual drawIndirectCount / VkDrawMeshTasksIndirectCommandEXT counts buffer: { 2, 1, 1, 0, 1, 1 }.
    const gp::UInt32 clusterCounts[kClusterCullCountSlotCount] = { 2u, 1u, 1u, 0u, 1u, 1u };

    const rhi::resource::BufferUsageFlags kRawUsage = rhi::resource::BufferUsageFlags::Static |
                                                      rhi::resource::BufferUsageFlags::ByteAddressBuffer |
                                                      rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kStructUsage = rhi::resource::BufferUsageFlags::Static |
                                                         rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                         rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kIndirectUsage = kStructUsage | rhi::resource::BufferUsageFlags::DrawIndirect;

    const rhi::resource::BufferRef posBuf = createTestBuffer(
        "ParityPos", sizeof(positions), 4u, positions, kRawUsage, rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef tanBuf = createTestBuffer(
        "ParityTan", sizeof(tangentFrames), 4u, tangentFrames, kRawUsage, rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef uvBuf =
        createTestBuffer("ParityUV", sizeof(uv0), 4u, uv0, kRawUsage, rhi::sync::ResourceAccess::SRVGraphicsNonPixel);
    const rhi::resource::BufferRef xformBuf = createTestBuffer(
        "ParityXform",
        sizeof(transforms),
        sizeof(rendercore::PackedTransform3x4),
        transforms,
        kStructUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef instBuf = createTestBuffer(
        "ParityInst",
        sizeof(instances),
        sizeof(GpuSceneInstanceData),
        instances,
        kStructUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef meshletBuf = createTestBuffer(
        "ParityMeshlet",
        sizeof(meshlets),
        sizeof(rendercore::Meshlet),
        meshlets,
        kStructUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef mVertBuf = createTestBuffer(
        "ParityMVert",
        sizeof(meshletVertices),
        4u,
        meshletVertices,
        kRawUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef mTriBuf = createTestBuffer(
        "ParityMTri",
        sizeof(meshletTriangles),
        4u,
        meshletTriangles,
        kRawUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef visClusterBuf = createTestBuffer(
        "ParityVisCluster",
        sizeof(visibleClusters),
        sizeof(rendercore::VisibleCluster),
        visibleClusters,
        kStructUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef argsBuf = createTestBuffer(
        "ParityClusterArgs",
        sizeof(clusterArgs),
        sizeof(rhi::command::DrawIndirectParameters),
        clusterArgs,
        kIndirectUsage,
        rhi::sync::ResourceAccess::IndirectArgs
    );
    const rhi::resource::BufferRef countsBuf = createTestBuffer(
        "ParityClusterCounts",
        sizeof(clusterCounts),
        sizeof(gp::UInt32),
        clusterCounts,
        kIndirectUsage,
        rhi::sync::ResourceAccess::IndirectArgs
    );

    const rhi::view::ViewDesc rawDesc =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    auto makeStructSrv = [rhi, &cmdList](rhi::resource::Buffer* const buf, const gp::UInt32 stride, const gp::UInt32 n)
    {
        return rhi->createShaderResourceView(
            cmdList,
            buf,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(stride)
                .setNumElements(n)
                .asViewDesc()
        );
    };

    const rhi::view::ShaderResourceViewRef posSrv = rhi->createShaderResourceView(cmdList, posBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef tanSrv = rhi->createShaderResourceView(cmdList, tanBuf.get(), rawDesc);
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
    const rhi::view::ShaderResourceViewRef argsSrv =
        makeStructSrv(argsBuf.get(), sizeof(rhi::command::DrawIndirectParameters), 2u);

    constexpr gp::UInt32 kExtent = 64u;
    const rhi::resource::TextureRef colorVs = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "ParityColorVS",
            static_cast<gp::Int32>(kExtent),
            static_cast<gp::Int32>(kExtent),
            rhi::PixelFormat::R8G8B8A8_UNorm
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(rhi::resource::ClearValueBinding::kBlack)
            .setInitialState(rhi::sync::ResourceAccess::RTV)
    );
    const rhi::resource::TextureRef colorMs = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "ParityColorMS",
            static_cast<gp::Int32>(kExtent),
            static_cast<gp::Int32>(kExtent),
            rhi::PixelFormat::R8G8B8A8_UNorm
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(rhi::resource::ClearValueBinding::kBlack)
            .setInitialState(rhi::sync::ResourceAccess::RTV)
    );
    const rhi::resource::TextureRef depthTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "ParityDepth", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), rhi::PixelFormat::D32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::DepthStencilTargetable)
            .setClearValue(rhi::resource::ClearValueBinding::kDepthFar)
            .setInitialState(rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite)
    );
    ASSERT_TRUE(colorVs.isValid() && colorMs.isValid() && depthTex.isValid());

    gp::Float32 viewProj[16]{};
    makeParityViewProj(viewProj);

    // Path A: Vertex-Pulling Indirect Cluster Draw (vkCmdDrawIndirectCount).
    {
        rhi::command::RenderPassInfo rpInfo(
            colorVs.get(),
            rhi::command::RenderTargetActions::ClearStore,
            depthTex.get(),
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "ClusterParityVS");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kExtent), static_cast<gp::Float32>(kExtent), 1.0f
        );
        cmdList.setGraphicsPipelineState(vsPipeline.get(), 0u, true);

        rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
        p.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(viewProj)), viewProj);
        p.setShaderResourceViewParameter(1u, posSrv.get());
        p.setShaderResourceViewParameter(2u, tanSrv.get());
        p.setShaderResourceViewParameter(3u, uvSrv.get());
        p.setShaderResourceViewParameter(4u, xformSrv.get());
        p.setShaderResourceViewParameter(5u, instSrv.get());
        p.setShaderResourceViewParameter(6u, meshletSrv.get());
        p.setShaderResourceViewParameter(7u, mVertSrv.get());
        p.setShaderResourceViewParameter(8u, mTriSrv.get());
        p.setShaderResourceViewParameter(9u, visClusterSrv.get());
        cmdList.setBatchedShaderParameters(clusterVS.get(), p);
        cmdList.multiDrawPrimitiveIndirect(argsBuf.get(), 0u, countsBuf.get(), 0u, 2u);
        cmdList.endRenderPass();
    }

    // Transition argsBuf from IndirectArgs -> SRVGraphicsNonPixel for Path B (mesh shader reads gDrawClusterArgs).
    const rhi::sync::TransitionInfo argsToSrv(
        argsBuf.get(), rhi::sync::ResourceAccess::IndirectArgs, rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&argsToSrv, 1u));

    // Path B: VK_EXT_mesh_shader Indirect Cluster Draw (vkCmdDrawMeshTasksIndirectEXT).
    {
        rhi::command::RenderPassInfo rpInfo(
            colorMs.get(),
            rhi::command::RenderTargetActions::ClearStore,
            depthTex.get(),
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "ClusterParityMS");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kExtent), static_cast<gp::Float32>(kExtent), 1.0f
        );
        cmdList.setGraphicsPipelineState(msPipeline.get(), 0u, true);

        rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
        p.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(viewProj)), viewProj);
        p.setShaderResourceViewParameter(1u, posSrv.get());
        p.setShaderResourceViewParameter(2u, tanSrv.get());
        p.setShaderResourceViewParameter(3u, uvSrv.get());
        p.setShaderResourceViewParameter(4u, xformSrv.get());
        p.setShaderResourceViewParameter(5u, instSrv.get());
        p.setShaderResourceViewParameter(6u, meshletSrv.get());
        p.setShaderResourceViewParameter(7u, mVertSrv.get());
        p.setShaderResourceViewParameter(8u, mTriSrv.get());
        p.setShaderResourceViewParameter(9u, visClusterSrv.get());
        p.setShaderResourceViewParameter(10u, argsSrv.get());
        cmdList.setBatchedShaderParameters(clusterMS.get(), p);
        cmdList.dispatchIndirectMeshShader(countsBuf.get(), 0u);
        cmdList.endRenderPass();
    }

    const rhi::sync::TransitionInfo toCopySrc[2] = {
        rhi::sync::TransitionInfo(colorVs.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::CopySrc),
        rhi::sync::TransitionInfo(colorMs.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::CopySrc),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toCopySrc, 2u));
    cmdList.blockUntilGPUIdle(true);

    const gp::Vector<gp::UInt8> pixelsVs = readbackRgba8(colorVs.get(), kExtent);
    const gp::Vector<gp::UInt8> pixelsMs = readbackRgba8(colorMs.get(), kExtent);

    gp::UInt32 litPixels = 0u;
    gp::UInt32 mismatchedPixels = 0u;
    for (gp::UInt32 i = 0u; i < kExtent * kExtent; ++i)
    {
        const gp::USize o = static_cast<gp::USize>(i) * 4u;
        if (pixelsVs[o] > 0u || pixelsVs[o + 1u] > 0u || pixelsVs[o + 2u] > 0u)
        {
            ++litPixels;
        }
        if (pixelsVs[o] != pixelsMs[o] || pixelsVs[o + 1u] != pixelsMs[o + 1u] ||
            pixelsVs[o + 2u] != pixelsMs[o + 2u] || pixelsVs[o + 3u] != pixelsMs[o + 3u])
        {
            ++mismatchedPixels;
        }
    }

    const gp::USize centerOff = (static_cast<gp::USize>(kExtent / 2u) * kExtent + (kExtent / 2u)) * 4u;
    EXPECT_GT(litPixels, 500u) << "centerVS=(" << static_cast<gp::UInt32>(pixelsVs[centerOff]) << ","
                               << static_cast<gp::UInt32>(pixelsVs[centerOff + 1u]) << ","
                               << static_cast<gp::UInt32>(pixelsVs[centerOff + 2u]) << ","
                               << static_cast<gp::UInt32>(pixelsVs[centerOff + 3u]) << ") centerMS=("
                               << static_cast<gp::UInt32>(pixelsMs[centerOff]) << ","
                               << static_cast<gp::UInt32>(pixelsMs[centerOff + 1u]) << ","
                               << static_cast<gp::UInt32>(pixelsMs[centerOff + 2u]) << ","
                               << static_cast<gp::UInt32>(pixelsMs[centerOff + 3u]) << ")";
    EXPECT_EQ(mismatchedPixels, 0u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
