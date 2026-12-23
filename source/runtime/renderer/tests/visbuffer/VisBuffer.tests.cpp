// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/EnergyLutTestBuilder.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "console/IConsoleManager.hpp"
#include "console/IConsoleVariable.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ClearValueBinding.hpp"
#include "core/ResourceEnums.hpp"
#include "deferred/DeferredRenderer.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "execution/RDGHost.hpp"
#include "geometry/Meshlet.hpp"
#include "lighting/lightgrid/LightGrid.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "memory/Memory.hpp"
#include "pipeline/BlendStateDesc.hpp"
#include "pipeline/ComputePipelineState.hpp"    // IWYU pragma: keep
#include "pipeline/DepthStencilStateDesc.hpp"
#include "pipeline/GraphicsPipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "pipeline/RasterizerStateDesc.hpp"
#include "pipeline/SamplerStateDesc.hpp"
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/MaterialDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuScene.hpp"
#include "shaders/ComputeShader.hpp"       // IWYU pragma: keep
#include "shaders/MeshShader.hpp"          // IWYU pragma: keep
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

constexpr gp::StringView kDeferredFeatureName = "renderer/deferred";

[[nodiscard]] gp::modules::IModule*
    createDeferredModule(gp::memory::Malloc* const hostMalloc, gp::memory::Malloc** const outBoundShadowMalloc) noexcept
{
    if (outBoundShadowMalloc != nullptr)
    {
        *outBoundShadowMalloc = hostMalloc;
    }
    return new DeferredRenderer();
}

void destroyDeferredModule(gp::modules::IModule* const module) noexcept
{
    delete module;
}

[[nodiscard]] gp::rdg::RDGPassHandle findPassByName(const gp::rdg::RDGBuilder& builder, const char* const name) noexcept
{
    for (gp::UInt32 i = 0u; i < builder.getPassCount(); ++i)
    {
        const gp::rdg::RDGPassHandle pass = gp::rdg::RDGPassHandle::make(i, builder.getGraphEpoch());
        if (builder.getPassNode(pass)->name == gp::Name(name))
        {
            return pass;
        }
    }
    return {};
}

/// @brief Uploads `data` into a new structured or raw buffer and transitions it to `finalAccess`.
[[nodiscard]] rhi::resource::BufferRef createVisTestBuffer(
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
void makeVisTestViewProj(gp::Float32 (&outVP)[16]) noexcept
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

/// @brief Reads back a 2D `R32_UInt` texture into a tight `UInt32` vector.
[[nodiscard]] gp::Vector<gp::UInt32> readbackR32UInt(rhi::resource::Texture* const tex, const gp::UInt32 extent)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    gp::Vector<gp::UInt32> pixels(static_cast<gp::USize>(extent) * extent, 0u);
    rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = tex;
    lockArgs.mipIndex = 0u;
    lockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
    const rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
    if (locked.data != nullptr)
    {
        const gp::UInt32 rowBytes = extent * static_cast<gp::UInt32>(sizeof(gp::UInt32));
        for (gp::UInt32 y = 0u; y < extent; ++y)
        {
            gp::memory::copyMemory(
                reinterpret_cast<gp::UInt8*>(pixels.data()) + static_cast<gp::USize>(y) * rowBytes,
                static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride,
                rowBytes
            );
        }
        rhi->unlockTexture(cmdList, lockArgs);
    }
    return pixels;
}

}   // namespace

/// @brief Verifies packed Visibility Buffer ID round-trips, boundary clamping, 64-bit SW word packing, and full
///        `(InstanceID, ClusterID, TriangleID)` resolution against `VisibleCluster`.
TEST(VisBufferTest, PackedIdRoundTripAndBoundaryChecks)
{
    EXPECT_FALSE(isVisBufferValid(kVisBufferEmptyId));

    const gp::UInt32 testSlots[] = { 0u, 1u, 17u, 1024u, 65535u, kVisBufferMaxClusterSlot };
    const gp::UInt32 testTriangles[] = { 0u, 1u, 63u, 123u, kVisBufferMaxTriangleId };
    for (const gp::UInt32 slot: testSlots)
    {
        for (const gp::UInt32 tri: testTriangles)
        {
            const gp::UInt32 packed = packVisBufferId(slot, tri);
            EXPECT_TRUE(isVisBufferValid(packed));
            EXPECT_NE(packed, kVisBufferEmptyId);
            EXPECT_EQ(unpackVisBufferClusterSlot(packed), slot);
            EXPECT_EQ(unpackVisBufferTriangleId(packed), tri);

            const gp::UInt32 depthBits = 0x3F400000u;
            const gp::UInt64 packed64 = packVisBuffer64(depthBits, packed);
            EXPECT_EQ(unpackVisBuffer64DepthBits(packed64), depthBits);
            EXPECT_EQ(unpackVisBuffer64Id(packed64), packed);
        }
    }

    // Overflow inputs reject cleanly to the empty sentinel.
    EXPECT_EQ(packVisBufferId(kVisBufferMaxClusterSlot + 1u, 0u), kVisBufferEmptyId);
    EXPECT_EQ(packVisBufferId(0u, kVisBufferMaxTriangleId + 1u), kVisBufferEmptyId);

    // Full (InstanceID, ClusterID, TriangleID) resolution through `VisibleCluster`.
    const rendercore::VisibleCluster clusters[2] = {
        rendercore::VisibleCluster{ 101u, 4096u,  7u, static_cast<gp::UInt32>(rendercore::MeshletFlags::LeafCluster) },
        rendercore::VisibleCluster{ 202u, 8192u, 13u, static_cast<gp::UInt32>(rendercore::MeshletFlags::AlphaMasked) }
    };
    const gp::ConstVectorView<rendercore::VisibleCluster> clusterView(clusters, 2u);

    const VisBufferHit skyHit = resolveVisBufferHit(kVisBufferEmptyId, clusterView);
    EXPECT_FALSE(skyHit.isValid);

    const VisBufferHit oobHit = resolveVisBufferHit(packVisBufferId(2u, 0u), clusterView);
    EXPECT_FALSE(oobHit.isValid);

    const VisBufferHit hit0 = resolveVisBufferHit(packVisBufferId(0u, 42u), clusterView);
    EXPECT_TRUE(hit0.isValid);
    EXPECT_EQ(hit0.instanceId, 101u);
    EXPECT_EQ(hit0.clusterId, 4096u);
    EXPECT_EQ(hit0.triangleId, 42u);
    EXPECT_EQ(hit0.materialIndex, 7u);
    EXPECT_EQ(hit0.visibleClusterSlot, 0u);

    const VisBufferHit hit1 = resolveVisBufferHit(packVisBufferId(1u, 123u), clusterView);
    EXPECT_TRUE(hit1.isValid);
    EXPECT_EQ(hit1.instanceId, 202u);
    EXPECT_EQ(hit1.clusterId, 8192u);
    EXPECT_EQ(hit1.triangleId, 123u);
    EXPECT_EQ(hit1.materialIndex, 13u);
    EXPECT_EQ(hit1.visibleClusterSlot, 1u);
}

/// @brief Verifies `r.Renderer.UseVisBuffer` CVar is registered, defaults to true, and toggles cleanly.
TEST(VisBufferTest, CVarTogglesUseVisBuffer)
{
    gp::console::IConsoleVariable* const var =
        gp::console::IConsoleManager::get().findConsoleVariable("r.Renderer.UseVisBuffer");
    ASSERT_NE(var, nullptr);
    const bool original = var->getBool();
    EXPECT_TRUE(original);

    static_cast<void>(var->set(true));
    EXPECT_TRUE(var->getBool());
    static_cast<void>(var->set(false));
    EXPECT_FALSE(var->getBool());
    static_cast<void>(var->set(original));
}

/// @brief Verifies RDG switches between legacy `DepthPrePass` and `VisBufferPass1`/`VisBufferPass2` via
///        `useVisibilityBuffer` while keeping legacy `GBuffer` active during bring-up with zero validation failures.
TEST(VisBufferTest, DeferredGraphSwitchesBetweenLegacyDepthAndVisBuffer)
{
    ValidationRHIScope rhiScope{};
    ASSERT_TRUE(rhiScope.initialize(rhi::kNullRHIModuleName));

    gp::rdg::RDGHost host{};
    gp::rdg::RDGHostDesc desc{};
    desc.width = 64u;
    desc.height = 48u;
    desc.backBufferFormat = rhi::PixelFormat::B8G8R8A8_UNorm;
    desc.createViewport = true;
    ASSERT_TRUE(host.initialize(desc));
    ASSERT_TRUE(rhiScope.getModuleManager().registerStaticModule(
        kDeferredFeatureName, &createDeferredModule, &destroyDeferredModule
    ));

    DeferredRenderer* const renderer =
        static_cast<DeferredRenderer*>(host.addFeatureModule(rhiScope.getModuleManager(), kDeferredFeatureName));
    ASSERT_NE(renderer, nullptr);
    renderer->getRendererSettings() = DeferredRendererSettings{ 64u, 48u };
    renderer->getRendererSettings().useVisibilityBuffer = false;

    // Frame 0: legacy path (`useVisibilityBuffer == false`).
    {
        gp::rdg::RDGBuilder& builder = host.beginFrame();
        EXPECT_TRUE(findPassByName(builder, "DepthPrePass").isValid());
        EXPECT_TRUE(findPassByName(builder, "DepthPrePassPass2").isValid());
        EXPECT_FALSE(findPassByName(builder, "VisBufferPass1").isValid());
        EXPECT_FALSE(findPassByName(builder, "VisBufferPass2").isValid());
        EXPECT_FALSE(builder.findTextureByName("VisibilityBuffer").isValid());
        EXPECT_TRUE(host.endFrame(nullptr, true));
    }

    // Frame 1: Visibility Buffer path (`useVisibilityBuffer == true`): fat `GBuffer` + `DeferredLighting` retired,
    // replaced by `VisBufferPass1/2` -> `VisBufferTileClear` -> `VisBufferTileClassify` -> `VisBufferShade`.
    renderer->getRendererSettings().useVisibilityBuffer = true;
    {
        gp::rdg::RDGBuilder& builder = host.beginFrame();
        const gp::rdg::RDGPassHandle visPass1 = findPassByName(builder, "VisBufferPass1");
        const gp::rdg::RDGPassHandle visPass2 = findPassByName(builder, "VisBufferPass2");
        const gp::rdg::RDGPassHandle tileClear = findPassByName(builder, "VisBufferTileClear");
        const gp::rdg::RDGPassHandle tileClassify = findPassByName(builder, "VisBufferTileClassify");
        const gp::rdg::RDGPassHandle visShade = findPassByName(builder, "VisBufferShade");
        const gp::rdg::RDGPassHandle taa = findPassByName(builder, "TAA");
        const gp::rdg::RDGPassHandle bloomDown = findPassByName(builder, "BloomDownsample");
        ASSERT_TRUE(visPass1.isValid());
        ASSERT_TRUE(visPass2.isValid());
        ASSERT_TRUE(tileClear.isValid());
        ASSERT_TRUE(tileClassify.isValid());
        ASSERT_TRUE(visShade.isValid());
        ASSERT_TRUE(taa.isValid());
        ASSERT_TRUE(bloomDown.isValid());
        EXPECT_FALSE(findPassByName(builder, "DepthPrePass").isValid());
        EXPECT_FALSE(findPassByName(builder, "DepthPrePassPass2").isValid());
        EXPECT_FALSE(findPassByName(builder, "GBuffer").isValid());
        EXPECT_FALSE(findPassByName(builder, "Velocity").isValid());
        EXPECT_FALSE(findPassByName(builder, "DeferredLighting").isValid());

        const gp::rdg::RDGTextureHandle visTex = builder.findTextureByName("VisibilityBuffer");
        ASSERT_TRUE(visTex.isValid());
        const gp::rdg::RDGTextureNode* const visNode = builder.getTextureNode(visTex);
        ASSERT_NE(visNode, nullptr);
        EXPECT_EQ(visNode->desc.format, kVisBufferFormat);
        EXPECT_EQ(visNode->desc.extent.x, 64);
        EXPECT_EQ(visNode->desc.extent.y, 48);

        // Verify all 5 demodulated VisBuffer AOVs exist with expected formats (RND-904).
        const gp::rdg::RDGTextureHandle aovBaseColor = builder.findTextureByName("AovBaseColor");
        const gp::rdg::RDGTextureHandle aovWorldNormal = builder.findTextureByName("AovWorldNormal");
        const gp::rdg::RDGTextureHandle aovRoughMetal = builder.findTextureByName("AovRoughnessMetallic");
        const gp::rdg::RDGTextureHandle aovLinearDepth = builder.findTextureByName("AovLinearDepth");
        const gp::rdg::RDGTextureHandle aovVelocity = builder.findTextureByName("VelocityBuffer");
        ASSERT_TRUE(aovBaseColor.isValid());
        ASSERT_TRUE(aovWorldNormal.isValid());
        ASSERT_TRUE(aovRoughMetal.isValid());
        ASSERT_TRUE(aovLinearDepth.isValid());
        ASSERT_TRUE(aovVelocity.isValid());
        EXPECT_EQ(builder.getTextureNode(aovBaseColor)->desc.format, rhi::PixelFormat::R8G8B8A8_UNorm);
        EXPECT_EQ(builder.getTextureNode(aovWorldNormal)->desc.format, rhi::PixelFormat::R16G16B16A16_Float);
        EXPECT_EQ(builder.getTextureNode(aovRoughMetal)->desc.format, rhi::PixelFormat::R8G8B8A8_UNorm);
        EXPECT_EQ(builder.getTextureNode(aovLinearDepth)->desc.format, rhi::PixelFormat::R32_Float);
        EXPECT_EQ(builder.getTextureNode(aovVelocity)->desc.format, rhi::PixelFormat::R16G16_Float);

        EXPECT_TRUE(host.endFrame(nullptr, true));
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();

    host.shutdown();
    static_cast<void>(
        rhiScope.getModuleManager().unloadModule(kDeferredFeatureName, gp::modules::ModuleShutdownPhase::Exit)
    );
}

/// @brief Live Vulkan GPU test: rasterizes an opaque back cluster and an alpha-masked front cluster (with a bindless
///        half-transparent alpha mask) into an `R32_UInt` Visibility Buffer + Reverse-Z `D32_Float` depth via both
///        vertex pulling (`mainVS`/`mainPS`) and `VK_EXT_mesh_shader` (`mainMS`/`mainPSMesh`), verifying exact
///        `(InstanceID, ClusterID, TriangleID)` round-trips, alpha-mask fallthrough to the back cluster, and
///        pixel-exact VS/MS parity with zero validation failures.
TEST(VisBufferTest, RasterizesPackedIdsWithOpaqueAndAlphaMaskedClustersOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rhi::getRHIGlobals().supportsBindlessResources)
    {
        GTEST_SKIP() << "Bindless resources unavailable on this GPU.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const bool testMeshShader = rhi::getRHIGlobals().supportsMeshShadersTier0;

    // Create VisBuffer VS/PS (and MS/MeshPS if supported).
    const rhi::shader::ShaderHash hash{};
    const rhi::shader::VertexShaderRef visVS = rhi->createVertexShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainVS", rhi::shader::ShaderFrequency::Vertex), hash
    );
    const rhi::shader::PixelShaderRef visPS = rhi->createPixelShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainPS", rhi::shader::ShaderFrequency::Pixel), hash
    );
    ASSERT_TRUE(visVS.isValid() && visPS.isValid());

    rhi::shader::MeshShaderRef visMS{};
    rhi::shader::PixelShaderRef visMeshPS{};
    if (testMeshShader)
    {
        visMS = rhi->createMeshShader(
            compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainMS", rhi::shader::ShaderFrequency::Mesh), hash
        );
        visMeshPS = rhi->createPixelShader(
            compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainPSMesh", rhi::shader::ShaderFrequency::Pixel), hash
        );
        ASSERT_TRUE(visMS.isValid() && visMeshPS.isValid());
    }

    // Fixed-function states (Reverse-Z depth write, point clamp sampler for alpha mask).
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
    ASSERT_TRUE(blendState.isValid() && rasterState.isValid() && depthState.isValid() && samplerState.isValid());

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
    const rhi::pipeline::GraphicsPipelineStateRef vsPipeline = rhi->createGraphicsPipelineState(psoInit);
    ASSERT_TRUE(vsPipeline.isValid());

    rhi::pipeline::GraphicsPipelineStateRef msPipeline{};
    if (testMeshShader)
    {
        psoInit.boundShaderState.setVertexShader(nullptr);
        psoInit.boundShaderState.setMeshShader(visMS.get());
        psoInit.boundShaderState.setPixelShader(visMeshPS.get());
        msPipeline = rhi->createGraphicsPipelineState(psoInit);
        ASSERT_TRUE(msPipeline.isValid());
    }

    // Create a 2x1 bindless alpha mask texture: left texel (u < 0.5) alpha=0 (clipped), right texel (u >= 0.5)
    // alpha=255.
    const rhi::resource::TextureRef alphaMaskTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D("VisAlphaMask", 2, 1, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(alphaMaskTex.isValid());
    {
        rhi::resource::TextureLockArgs lockArgs{};
        lockArgs.texture = alphaMaskTex.get();
        lockArgs.mipIndex = 0u;
        lockArgs.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
        ASSERT_NE(locked.data, nullptr);
        const gp::UInt8 texels[8] = { 255u, 255u, 255u, 0u, 255u, 255u, 255u, 255u };
        gp::memory::copyMemory(locked.data, texels, sizeof(texels));
        rhi->unlockTexture(cmdList, lockArgs);
        const rhi::sync::TransitionInfo tr(
            alphaMaskTex.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVGraphicsPixel
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
    }
    const gp::UInt32 alphaMaskSlot = alphaMaskTex->getDefaultBindlessHandle().getIndex();

    // Two overlapping quads:
    //   Cluster 0 (instance 0, meshlet 0, material 0 = opaque):      back quad at z = -4.0, [-2.5, +2.5]^2
    //   Cluster 1 (instance 1, meshlet 1, material 1 = alpha-masked): front quad at z = -2.5, [-1.2, +1.2]^2
    //   Front quad's left half (u < 0.5) is clipped by alpha cutoff 0.5, exposing back cluster 0; right half writes
    //   cluster 1.
    const gp::Float32 positions[8u * 3u] = {
        -2.5f, -2.5f, -4.0f, 2.5f, -2.5f, -4.0f, 2.5f, 2.5f, -4.0f, -2.5f, 2.5f, -4.0f,
        -1.2f, -1.2f, -2.5f, 1.2f, -1.2f, -2.5f, 1.2f, 1.2f, -2.5f, -1.2f, 1.2f, -2.5f,
    };
    const gp::UInt32 uv0[8u] = {
        0x00000000u, 0x0000FFFFu, 0xFFFFFFFFu, 0xFFFF0000u, 0x00000000u, 0x0000FFFFu, 0xFFFFFFFFu, 0xFFFF0000u,
    };
    const gp::UInt32 meshletVertices[8u] = { 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u };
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
    meshlets[1].flags = rendercore::MeshletFlags::LeafCluster | rendercore::MeshletFlags::AlphaMasked;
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
    instances[0].materialIndex = 0u;
    instances[0].meshletRange[0] = 0u;
    instances[0].meshletRange[1] = 1u;
    instances[1].indexCount = 6u;
    instances[1].materialIndex = 1u;
    instances[1].meshletRange[0] = 1u;
    instances[1].meshletRange[1] = 1u;

    GpuMaterial materials[2]{};
    materials[0].materialParams[2] = 0.0f;   // Opaque
    materials[1].materialParams[2] = 0.5f;   // Alpha-masked (cutoff 0.5)
    materials[1].textures0[0] = alphaMaskSlot;

    const rendercore::VisibleCluster visibleClusters[2] = {
        rendercore::VisibleCluster{0u, 0u,                   0u,                                         static_cast<gp::UInt32>(rendercore::MeshletFlags::LeafCluster)        },
        rendercore::VisibleCluster{
                                   1u, 1u,
                                   1u, static_cast<gp::UInt32>(rendercore::MeshletFlags::LeafCluster | rendercore::MeshletFlags::AlphaMasked) }
    };
    const rhi::command::DrawIndirectParameters clusterArgs[2] = {
        rhi::command::DrawIndirectParameters{ 6u, 1u, 0u, 0u },
        rhi::command::DrawIndirectParameters{ 6u, 1u, 0u, 1u }
    };
    const gp::UInt32 clusterCounts[kClusterCullCountSlotCount] = { 2u, 1u, 1u, 0u, 1u, 1u };

    const rhi::resource::BufferUsageFlags kRawUsage = rhi::resource::BufferUsageFlags::Static |
                                                      rhi::resource::BufferUsageFlags::ByteAddressBuffer |
                                                      rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kStructUsage = rhi::resource::BufferUsageFlags::Static |
                                                         rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                         rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kIndirectUsage = kStructUsage | rhi::resource::BufferUsageFlags::DrawIndirect;

    const rhi::resource::BufferRef posBuf = createVisTestBuffer(
        "VisPos", sizeof(positions), 4u, positions, kRawUsage, rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef uvBuf =
        createVisTestBuffer("VisUV", sizeof(uv0), 4u, uv0, kRawUsage, rhi::sync::ResourceAccess::SRVGraphicsNonPixel);
    const rhi::resource::BufferRef xformBuf = createVisTestBuffer(
        "VisXform",
        sizeof(transforms),
        sizeof(rendercore::PackedTransform3x4),
        transforms,
        kStructUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef instBuf = createVisTestBuffer(
        "VisInst",
        sizeof(instances),
        sizeof(GpuSceneInstanceData),
        instances,
        kStructUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef meshletBuf = createVisTestBuffer(
        "VisMeshlet",
        sizeof(meshlets),
        sizeof(rendercore::Meshlet),
        meshlets,
        kStructUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef mVertBuf = createVisTestBuffer(
        "VisMVert",
        sizeof(meshletVertices),
        4u,
        meshletVertices,
        kRawUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef mTriBuf = createVisTestBuffer(
        "VisMTri",
        sizeof(meshletTriangles),
        4u,
        meshletTriangles,
        kRawUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef visClusterBuf = createVisTestBuffer(
        "VisCluster",
        sizeof(visibleClusters),
        sizeof(rendercore::VisibleCluster),
        visibleClusters,
        kStructUsage,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel
    );
    const rhi::resource::BufferRef matBuf = createVisTestBuffer(
        "VisMat",
        sizeof(materials),
        sizeof(GpuMaterial),
        materials,
        kStructUsage,
        rhi::sync::ResourceAccess::SRVGraphicsPixel
    );
    const rhi::resource::BufferRef argsBuf = createVisTestBuffer(
        "VisArgs",
        sizeof(clusterArgs),
        sizeof(rhi::command::DrawIndirectParameters),
        clusterArgs,
        kIndirectUsage,
        rhi::sync::ResourceAccess::IndirectArgs
    );
    const rhi::resource::BufferRef countsBuf = createVisTestBuffer(
        "VisCounts",
        sizeof(clusterCounts),
        sizeof(gp::UInt32),
        clusterCounts,
        kIndirectUsage,
        rhi::sync::ResourceAccess::IndirectArgs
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
    const rhi::view::ShaderResourceViewRef matSrv = makeStructSrv(matBuf.get(), sizeof(GpuMaterial), 2u);
    const rhi::view::ShaderResourceViewRef argsSrv =
        makeStructSrv(argsBuf.get(), sizeof(rhi::command::DrawIndirectParameters), 2u);

    constexpr gp::UInt32 kExtent = 64u;
    const rhi::resource::TextureRef visTexVs = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VisBufferVS", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), kVisBufferFormat
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(rhi::resource::ClearValueBinding::kTransparent)
            .setInitialState(rhi::sync::ResourceAccess::RTV)
    );
    const rhi::resource::TextureRef visTexMs = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VisBufferMS", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), kVisBufferFormat
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(rhi::resource::ClearValueBinding::kTransparent)
            .setInitialState(rhi::sync::ResourceAccess::RTV)
    );
    const rhi::resource::TextureRef depthTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "VisDepth", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), rhi::PixelFormat::D32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::DepthStencilTargetable)
            .setClearValue(rhi::resource::ClearValueBinding::kDepthFar)
            .setInitialState(rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite)
    );
    ASSERT_TRUE(visTexVs.isValid() && visTexMs.isValid() && depthTex.isValid());

    gp::Float32 viewProj[16]{};
    makeVisTestViewProj(viewProj);

    // Path A: Vertex-Pulling Visibility Buffer Raster (`mainVS` + `mainPS`).
    {
        rhi::command::RenderPassInfo rpInfo(
            visTexVs.get(),
            rhi::command::RenderTargetActions::ClearStore,
            depthTex.get(),
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "VisBufferVS");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kExtent), static_cast<gp::Float32>(kExtent), 1.0f
        );
        cmdList.setGraphicsPipelineState(vsPipeline.get(), 0u, true);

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

        cmdList.multiDrawPrimitiveIndirect(argsBuf.get(), 0u, countsBuf.get(), 0u, 2u);
        cmdList.endRenderPass();
    }

    // Path B: Mesh Shader Visibility Buffer Raster (`mainMS` + `mainPSMesh`).
    if (testMeshShader)
    {
        const rhi::sync::TransitionInfo argsToSrv(
            argsBuf.get(), rhi::sync::ResourceAccess::IndirectArgs, rhi::sync::ResourceAccess::SRVGraphicsNonPixel
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&argsToSrv, 1u));

        rhi::command::RenderPassInfo rpInfo(
            visTexMs.get(),
            rhi::command::RenderTargetActions::ClearStore,
            depthTex.get(),
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "VisBufferMS");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kExtent), static_cast<gp::Float32>(kExtent), 1.0f
        );
        cmdList.setGraphicsPipelineState(msPipeline.get(), 0u, true);

        rhi::shader::BatchedShaderParameters& mp = cmdList.getScratchShaderParameters();
        mp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(viewProj)), viewProj);
        mp.setShaderResourceViewParameter(1u, posSrv.get());
        mp.setShaderResourceViewParameter(2u, uvSrv.get());
        mp.setShaderResourceViewParameter(3u, xformSrv.get());
        mp.setShaderResourceViewParameter(4u, instSrv.get());
        mp.setShaderResourceViewParameter(5u, meshletSrv.get());
        mp.setShaderResourceViewParameter(6u, mVertSrv.get());
        mp.setShaderResourceViewParameter(7u, mTriSrv.get());
        mp.setShaderResourceViewParameter(8u, visClusterSrv.get());
        mp.setShaderResourceViewParameter(9u, argsSrv.get());
        cmdList.setBatchedShaderParameters(visMS.get(), mp);

        rhi::shader::BatchedShaderParameters& pp = cmdList.getScratchShaderParameters();
        pp.setShaderResourceViewParameter(0u, matSrv.get());
        pp.setShaderSampler(1u, samplerState.get());
        cmdList.setBatchedShaderParameters(visMeshPS.get(), pp);

        cmdList.dispatchIndirectMeshShader(countsBuf.get(), 0u);
        cmdList.endRenderPass();
    }

    const rhi::sync::TransitionInfo toCopySrc[2] = {
        rhi::sync::TransitionInfo(visTexVs.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::CopySrc),
        rhi::sync::TransitionInfo(visTexMs.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::CopySrc),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toCopySrc, testMeshShader ? 2u : 1u));
    cmdList.blockUntilGPUIdle(true);

    const gp::Vector<gp::UInt32> visVs = readbackR32UInt(visTexVs.get(), kExtent);
    const gp::ConstVectorView<rendercore::VisibleCluster> clusterView(visibleClusters, 2u);

    // Sky corner (0, 0) must remain `kVisBufferEmptyId`.
    EXPECT_EQ(visVs[0u], kVisBufferEmptyId);

    // Count resolved hits per (clusterId, triangleId) across the full 64x64 buffer.
    gp::UInt32 hitCounts[2][2]{};
    gp::UInt32 skyCount = 0u;
    for (gp::UInt32 i = 0u; i < kExtent * kExtent; ++i)
    {
        const gp::UInt32 visId = visVs[i];
        if (!isVisBufferValid(visId))
        {
            ++skyCount;
            continue;
        }
        const VisBufferHit hit = resolveVisBufferHit(visId, clusterView);
        ASSERT_TRUE(hit.isValid);
        ASSERT_LT(hit.clusterId, 2u);
        ASSERT_LT(hit.triangleId, 2u);
        EXPECT_EQ(hit.instanceId, hit.clusterId);
        ++hitCounts[hit.clusterId][hit.triangleId];
    }

    EXPECT_GT(skyCount, 100u);
    // Both triangles of back opaque cluster 0 and front alpha-masked cluster 1 must be present.
    EXPECT_GT(hitCounts[0][0], 50u);
    EXPECT_GT(hitCounts[0][1], 50u);
    EXPECT_GT(hitCounts[1][0], 50u);
    EXPECT_GT(hitCounts[1][1], 50u);

    // Verify alpha-mask fallthrough: left-of-center (x = 26, y = 32) lies inside the front quad's clipped left half
    // (u < 0.5) so it must resolve to back cluster 0; right-of-center (x = 38, y = 32) lies in the opaque right half
    // (u >= 0.5) so it must resolve to front cluster 1.
    const VisBufferHit leftCenterHit = resolveVisBufferHit(visVs[32u * kExtent + 26u], clusterView);
    const VisBufferHit rightCenterHit = resolveVisBufferHit(visVs[32u * kExtent + 38u], clusterView);
    ASSERT_TRUE(leftCenterHit.isValid);
    ASSERT_TRUE(rightCenterHit.isValid);
    EXPECT_EQ(leftCenterHit.instanceId, 0u);
    EXPECT_EQ(leftCenterHit.clusterId, 0u);
    EXPECT_EQ(rightCenterHit.instanceId, 1u);
    EXPECT_EQ(rightCenterHit.clusterId, 1u);

    // Verify pixel-exact parity between vertex-pulling and `VK_EXT_mesh_shader` Visibility Buffer passes.
    if (testMeshShader)
    {
        const gp::Vector<gp::UInt32> visMs = readbackR32UInt(visTexMs.get(), kExtent);
        gp::UInt32 mismatchedPixels = 0u;
        for (gp::UInt32 i = 0u; i < kExtent * kExtent; ++i)
        {
            if (visVs[i] != visMs[i])
            {
                ++mismatchedPixels;
            }
        }
        EXPECT_EQ(mismatchedPixels, 0u);
    }

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

/// @brief Live Vulkan end-to-end test of RND-903: rasterizes a StandardPbr cluster and an EmissivePbr cluster into
///        `VisibilityBuffer` (`R32_UInt`), runs `VisBufferTileClassify.hlsl` (`clearCS` + `mainCS`) to build compacted
///        per-shading-model tile worklists and indirect dispatch counts, then runs `VisBufferShade.hlsl` via
///        `dispatchIndirectComputeShader` sampling `BindlessTable` + 64-bit BDA geometry into `SceneColorHDR`.
TEST(VisBufferTest, TileBinnedIndirectComputeShadingWritesSkyStandardAndEmissiveOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    if (!rhi::getRHIGlobals().supportsBindlessResources || !rhi::getRHIGlobals().supportsBufferDeviceAddress)
    {
        GTEST_SKIP() << "Bindless or Buffer Device Address unavailable on this GPU.";
    }

    // The shade pass reads the layered BSDF energy tables (binding 30).
    EnergyLutTestBuilder energyLut{};
    ASSERT_TRUE(energyLut.build());

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::VertexShaderRef visVS = rhi->createVertexShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainVS", rhi::shader::ShaderFrequency::Vertex), hash
    );
    const rhi::shader::PixelShaderRef visPS = rhi->createPixelShader(
        compileTestShader("visbuffer/VisBufferRaster.hlsl", "mainPS", rhi::shader::ShaderFrequency::Pixel), hash
    );
    const rhi::shader::ComputeShaderRef clearCS = rhi->createComputeShader(
        compileTestShader(
            "visbuffer/VisBufferTileClassify.hlsl",
            "clearCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef classifyCS = rhi->createComputeShader(
        compileTestShader(
            "visbuffer/VisBufferTileClassify.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    const rhi::shader::ComputeShaderRef shadeCS = rhi->createComputeShader(
        compileTestShader(
            "visbuffer/VisBufferShade.hlsl",
            "mainCS",
            rhi::shader::ShaderFrequency::Compute,
            shaderc::ShaderModel::SM_6_6
        ),
        hash
    );
    ASSERT_TRUE(visVS.isValid() && visPS.isValid() && clearCS.isValid() && classifyCS.isValid() && shadeCS.isValid());

    const rhi::pipeline::BlendStateRef blendState = rhi->createBlendState(rhi::pipeline::BlendStateDesc{});
    const rhi::pipeline::RasterizerStateRef rasterState = rhi->createRasterizerState(
        rhi::pipeline::RasterizerStateDesc(
            rhi::pipeline::RasterizerFillMode::Solid, rhi::pipeline::RasterizerCullMode::None, false
        )
    );
    const rhi::pipeline::DepthStencilStateRef depthState = rhi->createDepthStencilState(
        rhi::pipeline::DepthStencilStateDesc(true, rhi::pipeline::CompareFunction::DepthNearOrEqual)
    );
    const rhi::pipeline::SamplerStateRef clampSampler = rhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Bilinear,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    ASSERT_TRUE(blendState.isValid() && rasterState.isValid() && depthState.isValid() && clampSampler.isValid());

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
    const rhi::pipeline::GraphicsPipelineStateRef visPipeline = rhi->createGraphicsPipelineState(psoInit);
    const rhi::pipeline::ComputePipelineStateRef clearPipeline = rhi->createComputePipelineState(clearCS.get());
    const rhi::pipeline::ComputePipelineStateRef classifyPipeline = rhi->createComputePipelineState(classifyCS.get());
    const rhi::pipeline::ComputePipelineStateRef shadePipeline = rhi->createComputePipelineState(shadeCS.get());
    ASSERT_TRUE(
        visPipeline.isValid() && clearPipeline.isValid() && classifyPipeline.isValid() && shadePipeline.isValid()
    );

    // 1x1 white bindless texture (baseColor / ORM / emissive) + 1x1 flat normal (128, 128, 255, 255).
    const auto makeSolidTex = [rhi,
                               &cmdList](const char* const name, const gp::UInt8 rgba[4]) -> rhi::resource::TextureRef
    {
        rhi::resource::TextureRef tex = cmdList.createTexture(
            rhi::resource::TextureCreateDesc::create2D(name, 1, 1, rhi::PixelFormat::R8G8B8A8_UNorm)
                .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
                .setInitialState(rhi::sync::ResourceAccess::CopyDest)
        );
        rhi::resource::TextureLockArgs la{};
        la.texture = tex.get();
        la.lockMode = rhi::resource::ResourceLockMode::WriteOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        gp::memory::copyMemory(lr.data, rgba, 4u);
        rhi->unlockTexture(cmdList, la);
        const rhi::sync::TransitionInfo tr(
            tex.get(),
            rhi::sync::ResourceAccess::CopyDest,
            rhi::sync::ResourceAccess::SRVGraphicsPixel | rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&tr, 1u));
        return tex;
    };
    const gp::UInt8 kWhiteRgba[4] = { 255u, 255u, 255u, 255u };
    const gp::UInt8 kFlatNormalRgba[4] = { 128u, 128u, 255u, 255u };
    const rhi::resource::TextureRef whiteTex = makeSolidTex("VisShadeWhite", kWhiteRgba);
    const rhi::resource::TextureRef flatNormalTex = makeSolidTex("VisShadeFlatN", kFlatNormalRgba);
    const gp::UInt32 whiteSlot = whiteTex->getDefaultBindlessHandle().getIndex();
    const gp::UInt32 flatNSlot = flatNormalTex->getDefaultBindlessHandle().getIndex();

    // Two side-by-side quads at z = -3.0: left = StandardPbr (mat 0), right = EmissivePbr (mat 1, +4.0 emissive R).
    const gp::Float32 positions[8u * 3u] = {
        -2.2f, -1.2f, -3.0f, -0.2f, -1.2f, -3.0f, -0.2f, 1.2f, -3.0f, -2.2f, 1.2f, -3.0f,
        0.2f,  -1.2f, -3.0f, 2.2f,  -1.2f, -3.0f, 2.2f,  1.2f, -3.0f, 0.2f,  1.2f, -3.0f,
    };
    const gp::UInt32 tangentFrames[8u * 2u] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    const gp::UInt32 uv0[8u] = { 0u, 0xFFFFu, 0xFFFFFFFFu, 0xFFFF0000u, 0u, 0xFFFFu, 0xFFFFFFFFu, 0xFFFF0000u };
    const gp::UInt32 meshletVertices[8u] = { 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u };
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
    // Instance 1 moved +0.3 in X since the previous frame: only it carries a previous-transform payload slice, so
    // static instance 0 stays at 0 motion.
    constexpr gp::UInt32 kShadeSceneFrame = 5u;
    rendercore::PackedTransform3x4 prevTransforms[1] = { transforms[1] };
    prevTransforms[0].rows[0][3] = -0.3f;

    GpuSceneInstanceData instances[2]{};
    instances[0].indexCount = 6u;
    instances[0].materialIndex = 0u;
    instances[0].meshletRange[0] = 0u;
    instances[0].meshletRange[1] = 1u;
    instances[1].indexCount = 6u;
    instances[1].materialIndex = 1u;
    instances[1].meshletRange[0] = 1u;
    instances[1].meshletRange[1] = 1u;
    instances[1].payload.payloadOffset = 0u;
    instances[1].payload.payloadFlags = static_cast<gp::UInt32>(rendercore::InstancePayloadFlags::HasPrevTransform);
    instances[1].payload.lastUpdateFrame = kShadeSceneFrame;

    GpuMaterial materials[2]{};
    for (gp::UInt32 i = 0u; i < 2u; ++i)
    {
        materials[i].baseColorFactor[0] = 0.5f;
        materials[i].baseColorFactor[1] = 0.5f;
        materials[i].baseColorFactor[2] = 0.5f;
        materials[i].materialParams[0] = 0.0f;   // dielectric
        materials[i].materialParams[1] = 0.6f;   // roughness
        materials[i].materialParams[2] = 0.0f;   // opaque
        materials[i].textures0[0] = whiteSlot;
        materials[i].textures0[1] = whiteSlot;
        materials[i].textures0[2] = flatNSlot;
        materials[i].textures0[3] = whiteSlot;
        materials[i].textures1[0] = whiteSlot;
    }
    // Material 1: EmissivePbr (+4.0 linear HDR red emissive).
    materials[1].emissiveOcclusion[0] = 4.0f;
    materials[1].textures2AndFlags[1] = static_cast<gp::UInt32>(GpuMaterialFlags::HasEmissive);

    const rendercore::VisibleCluster visibleClusters[2] = {
        rendercore::VisibleCluster{ 0u, 0u, 0u, static_cast<gp::UInt32>(rendercore::MeshletFlags::LeafCluster) },
        rendercore::VisibleCluster{ 1u, 1u, 1u, static_cast<gp::UInt32>(rendercore::MeshletFlags::LeafCluster) }
    };
    const rhi::command::DrawIndirectParameters clusterArgs[2] = {
        rhi::command::DrawIndirectParameters{ 6u, 1u, 0u, 0u },
        rhi::command::DrawIndirectParameters{ 6u, 1u, 0u, 1u }
    };
    const gp::UInt32 clusterCounts[kClusterCullCountSlotCount] = { 2u, 1u, 1u, 0u, 1u, 1u };

    const rhi::resource::BufferUsageFlags kRawBda =
        rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::ByteAddressBuffer |
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::ShaderDeviceAddress;
    const rhi::resource::BufferUsageFlags kStructBda =
        rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::ShaderDeviceAddress;
    const rhi::resource::BufferUsageFlags kIndirectUsage =
        rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::DrawIndirect;
    const rhi::sync::ResourceAccess kAllSrv =
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel | rhi::sync::ResourceAccess::SRVCompute;

    const rhi::resource::BufferRef posBuf =
        createVisTestBuffer("ShadePos", sizeof(positions), 4u, positions, kRawBda, kAllSrv);
    const rhi::resource::BufferRef tanBuf =
        createVisTestBuffer("ShadeTan", sizeof(tangentFrames), 4u, tangentFrames, kRawBda, kAllSrv);
    const rhi::resource::BufferRef uvBuf = createVisTestBuffer("ShadeUV", sizeof(uv0), 4u, uv0, kRawBda, kAllSrv);
    const rhi::resource::BufferRef xformBuf = createVisTestBuffer(
        "ShadeXform", sizeof(transforms), sizeof(rendercore::PackedTransform3x4), transforms, kStructBda, kAllSrv
    );
    const rhi::resource::BufferRef prevXformBuf = createVisTestBuffer(
        "ShadePayload",
        sizeof(prevTransforms),
        sizeof(GpuSceneInstancePayloadElement),
        prevTransforms,
        kStructBda,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef instBuf = createVisTestBuffer(
        "ShadeInst", sizeof(instances), sizeof(GpuSceneInstanceData), instances, kStructBda, kAllSrv
    );
    const rhi::resource::BufferRef meshletBuf = createVisTestBuffer(
        "ShadeMeshlet", sizeof(meshlets), sizeof(rendercore::Meshlet), meshlets, kStructBda, kAllSrv
    );
    const rhi::resource::BufferRef mVertBuf =
        createVisTestBuffer("ShadeMVert", sizeof(meshletVertices), 4u, meshletVertices, kRawBda, kAllSrv);
    const rhi::resource::BufferRef mTriBuf =
        createVisTestBuffer("ShadeMTri", sizeof(meshletTriangles), 4u, meshletTriangles, kRawBda, kAllSrv);
    const rhi::resource::BufferRef visClusterBuf = createVisTestBuffer(
        "ShadeVisCluster",
        sizeof(visibleClusters),
        sizeof(rendercore::VisibleCluster),
        visibleClusters,
        kStructBda,
        kAllSrv
    );
    const rhi::resource::BufferRef matBuf = createVisTestBuffer(
        "ShadeMat",
        sizeof(materials),
        sizeof(GpuMaterial),
        materials,
        kStructBda,
        rhi::sync::ResourceAccess::SRVGraphicsPixel | rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef argsBuf = createVisTestBuffer(
        "ShadeArgs",
        sizeof(clusterArgs),
        sizeof(rhi::command::DrawIndirectParameters),
        clusterArgs,
        kIndirectUsage,
        rhi::sync::ResourceAccess::IndirectArgs
    );
    const rhi::resource::BufferRef countsBuf = createVisTestBuffer(
        "ShadeCounts",
        sizeof(clusterCounts),
        sizeof(gp::UInt32),
        clusterCounts,
        kIndirectUsage,
        rhi::sync::ResourceAccess::IndirectArgs
    );

    constexpr gp::UInt32 kExtent = 64u;
    constexpr gp::UInt32 kTilesPerAxis = kExtent / kVisShadeTileSize;
    constexpr gp::UInt32 kMaxTilesPerBin = kTilesPerAxis * kTilesPerAxis;
    // One white directional light of 2 lux travelling -Z (onto the quads), no local lights: every froxel is empty.
    GpuLight sunLight{};
    sunLight.type = GpuLightType::Directional;
    sunLight.direction[0] = 0.0f;
    sunLight.direction[1] = 0.0f;
    sunLight.direction[2] = -1.0f;
    sunLight.color[0] = 2.0f;
    sunLight.color[1] = 2.0f;
    sunLight.color[2] = 2.0f;
    // Same camera as `makeVisTestViewProj` (90 degree FOV, square); the grid only reads its view-depth row.
    const math::Matrix4x4F gridViewProj = math::Matrix4x4F::perspectiveReverseZRH(1.57079633f, 1.0f, 0.1f, 100.0f);
    const LightGridParams lightGridParams =
        makeLightGridParams(kExtent, kExtent, 0.1f, 100.0f, gridViewProj, RasterLightCounts{ 1u, 0u });
    const gp::UInt32 gridCellEntries = lightGridParams.lights[3] + 1u;
    const gp::Vector<gp::UInt32> zeroCells(static_cast<gp::USize>(gridCellEntries) * 2u, 0u);
    const gp::UInt32 zeroIndex = 0u;
    const rhi::resource::BufferRef lightGridBuf = createVisTestBuffer(
        "ShadeLightGridCells",
        gridCellEntries * 8u,
        8u,
        zeroCells.data(),
        kStructBda,
        rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef lightIndicesBuf = createVisTestBuffer(
        "ShadeLightGridIndices", 4u, 4u, &zeroIndex, kStructBda, rhi::sync::ResourceAccess::SRVCompute
    );
    const rhi::resource::BufferRef lightsBuf = createVisTestBuffer(
        "ShadeRasterLights",
        sizeof(GpuLight),
        sizeof(GpuLight),
        &sunLight,
        kStructBda,
        rhi::sync::ResourceAccess::SRVCompute
    );

    const rhi::resource::BufferUsageFlags kRwIndirect =
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::DrawIndirect;
    const rhi::resource::BufferRef tileIndirectBuf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "ShadeTileIndirectArgs", kVisTileIndirectArgsUintCount * 4u, 4u, kRwIndirect
        )
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    const rhi::resource::BufferRef tileWorklistBuf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "ShadeTileWorklists", kVisShadingModelCount * kMaxTilesPerBin * 4u, 4u, kRwIndirect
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
    const auto makeStructUav = [rhi, &cmdList](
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

    const rhi::view::ShaderResourceViewRef posSrv = rhi->createShaderResourceView(cmdList, posBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef uvSrv = rhi->createShaderResourceView(cmdList, uvBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef xformSrv =
        makeStructSrv(xformBuf.get(), sizeof(rendercore::PackedTransform3x4), 2u);
    const rhi::view::ShaderResourceViewRef prevXformSrv = makeStructSrv(
        prevXformBuf.get(),
        sizeof(GpuSceneInstancePayloadElement),
        static_cast<gp::UInt32>(sizeof(prevTransforms[0]) / sizeof(GpuSceneInstancePayloadElement))
    );
    const rhi::view::ShaderResourceViewRef instSrv = makeStructSrv(instBuf.get(), sizeof(GpuSceneInstanceData), 2u);
    const rhi::view::ShaderResourceViewRef meshletSrv =
        makeStructSrv(meshletBuf.get(), sizeof(rendercore::Meshlet), 2u);
    const rhi::view::ShaderResourceViewRef mVertSrv = rhi->createShaderResourceView(cmdList, mVertBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef mTriSrv = rhi->createShaderResourceView(cmdList, mTriBuf.get(), rawDesc);
    const rhi::view::ShaderResourceViewRef visClusterSrv =
        makeStructSrv(visClusterBuf.get(), sizeof(rendercore::VisibleCluster), 2u);
    const rhi::view::ShaderResourceViewRef matSrv = makeStructSrv(matBuf.get(), sizeof(GpuMaterial), 2u);
    const rhi::view::ShaderResourceViewRef lightGridSrv = makeStructSrv(lightGridBuf.get(), 8u, gridCellEntries);
    const rhi::view::ShaderResourceViewRef lightIndicesSrv = makeStructSrv(lightIndicesBuf.get(), 4u, 1u);
    const rhi::view::ShaderResourceViewRef lightsSrv = makeStructSrv(lightsBuf.get(), sizeof(GpuLight), 1u);
    const rhi::view::ShaderResourceViewRef worklistSrv =
        makeStructSrv(tileWorklistBuf.get(), sizeof(gp::UInt32), kVisShadingModelCount * kMaxTilesPerBin);
    const rhi::view::UnorderedAccessViewRef indirectUav =
        makeStructUav(tileIndirectBuf.get(), sizeof(gp::UInt32), kVisTileIndirectArgsUintCount);
    const rhi::view::UnorderedAccessViewRef worklistUav =
        makeStructUav(tileWorklistBuf.get(), sizeof(gp::UInt32), kVisShadingModelCount * kMaxTilesPerBin);

    // Dummy 1x1 shadow cascade (0.0), SSAO (1.0 = 255), SkyIBL (0.25 blue sky).
    const rhi::resource::TextureRef visTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "ShadeVisBuffer", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), kVisBufferFormat
        )
            .setFlags(
                rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource
            )
            .setClearValue(rhi::resource::ClearValueBinding::kTransparent)
            .setInitialState(rhi::sync::ResourceAccess::RTV)
    );
    const rhi::resource::TextureRef depthTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "ShadeDepth", static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), rhi::PixelFormat::D32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::DepthStencilTargetable)
            .setClearValue(rhi::resource::ClearValueBinding::kDepthFar)
            .setInitialState(rhi::sync::ResourceAccess::DSVRead | rhi::sync::ResourceAccess::DSVWrite)
    );
    const rhi::resource::TextureRef hdrOut = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "ShadeHdrOut",
            static_cast<gp::Int32>(kExtent),
            static_cast<gp::Int32>(kExtent),
            rhi::PixelFormat::R16G16B16A16_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::UAV | rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
    );
    const rhi::view::UnorderedAccessViewRef hdrOutUav = rhi->createUnorderedAccessView(
        cmdList,
        hdrOut.get(),
        rhi::view::ViewDesc::createTextureUAV().setDimension(rhi::resource::TextureDimension::Texture2D).asViewDesc()
    );
    const auto makeAovTex = [&cmdList](const char* const name, const rhi::PixelFormat fmt) -> rhi::resource::TextureRef
    {
        return cmdList.createTexture(
            rhi::resource::TextureCreateDesc::create2D(
                name, static_cast<gp::Int32>(kExtent), static_cast<gp::Int32>(kExtent), fmt
            )
                .setFlags(rhi::resource::TextureCreateFlags::UAV | rhi::resource::TextureCreateFlags::ShaderResource)
                .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
        );
    };
    const auto makeTexUav = [rhi, &cmdList](rhi::resource::Texture* const tex) -> rhi::view::UnorderedAccessViewRef
    {
        return rhi->createUnorderedAccessView(
            cmdList,
            tex,
            rhi::view::ViewDesc::createTextureUAV()
                .setDimension(rhi::resource::TextureDimension::Texture2D)
                .asViewDesc()
        );
    };
    const rhi::resource::TextureRef aovBaseColorTex = makeAovTex("ShadeAovBaseColor", rhi::PixelFormat::R8G8B8A8_UNorm);
    const rhi::resource::TextureRef aovWorldNormalTex =
        makeAovTex("ShadeAovWorldNormal", rhi::PixelFormat::R16G16B16A16_Float);
    const rhi::resource::TextureRef aovRoughMetalTex =
        makeAovTex("ShadeAovRoughMetal", rhi::PixelFormat::R8G8B8A8_UNorm);
    const rhi::resource::TextureRef aovLinearDepthTex = makeAovTex("ShadeAovLinearDepth", rhi::PixelFormat::R32_Float);
    const rhi::resource::TextureRef aovMotionTex = makeAovTex("ShadeAovMotionVectors", rhi::PixelFormat::R16G16_Float);
    const rhi::view::UnorderedAccessViewRef aovBaseColorUav = makeTexUav(aovBaseColorTex.get());
    const rhi::view::UnorderedAccessViewRef aovWorldNormalUav = makeTexUav(aovWorldNormalTex.get());
    const rhi::view::UnorderedAccessViewRef aovRoughMetalUav = makeTexUav(aovRoughMetalTex.get());
    const rhi::view::UnorderedAccessViewRef aovLinearDepthUav = makeTexUav(aovLinearDepthTex.get());
    const rhi::view::UnorderedAccessViewRef aovMotionUav = makeTexUav(aovMotionTex.get());
    const gp::UInt8 kSkyRgba[4] = { 25u, 50u, 150u, 255u };
    const rhi::resource::TextureRef skyIblTex = makeSolidTex("ShadeSkyIBL", kSkyRgba);
    const rhi::resource::TextureRef ssaoTex = makeSolidTex("ShadeSSAO", kWhiteRgba);
    const rhi::resource::TextureRef shadowDummyTex = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D("ShadeShadowDummy", 1, 1, rhi::PixelFormat::R32_Float)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );

    gp::Float32 viewProj[16]{};
    makeVisTestViewProj(viewProj);

    // 1. Rasterize Visibility Buffer (`R32_UInt`).
    {
        rhi::command::RenderPassInfo rpInfo(
            visTex.get(),
            rhi::command::RenderTargetActions::ClearStore,
            depthTex.get(),
            rhi::command::DepthStencilTargetActions::ClearDepthStencilStoreDepthStencil,
            rhi::resource::ExclusiveDepthStencil::kDepthWriteStencilNop
        );
        cmdList.beginRenderPass(rpInfo, "ShadeTestVisRaster");
        cmdList.setViewport(
            0.0f, 0.0f, 0.0f, static_cast<gp::Float32>(kExtent), static_cast<gp::Float32>(kExtent), 1.0f
        );
        cmdList.setGraphicsPipelineState(visPipeline.get(), 0u, true);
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
        pp.setShaderSampler(1u, clampSampler.get());
        cmdList.setBatchedShaderParameters(visPS.get(), pp);
        cmdList.multiDrawPrimitiveIndirect(argsBuf.get(), 0u, countsBuf.get(), 0u, 2u);
        cmdList.endRenderPass();
    }

    const rhi::sync::TransitionInfo visToSrv(
        visTex.get(), rhi::sync::ResourceAccess::RTV, rhi::sync::ResourceAccess::SRVCompute
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&visToSrv, 1u));

    // 2. Clear tile indirect args (`clearCS`).
    {
        cmdList.setComputePipelineState(clearPipeline.get());
        rhi::shader::BatchedShaderParameters& cp = cmdList.getScratchShaderParameters();
        cp.setUAVParameter(0u, indirectUav.get());
        cmdList.setBatchedShaderParameters(clearCS.get(), cp);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
    }
    const rhi::sync::TransitionInfo clearBarrier(
        tileIndirectBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&clearBarrier, 1u));

    // 3. Classify 8x8 tiles by shading model (`mainCS`).
    {
        const gp::UInt32 classifyParams[4] = { kExtent, kExtent, kMaxTilesPerBin, 0u };
        cmdList.setComputePipelineState(classifyPipeline.get());
        rhi::shader::BatchedShaderParameters& cp = cmdList.getScratchShaderParameters();
        cp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(classifyParams)), classifyParams);
        cp.setShaderTexture(1u, visTex.get());
        cp.setShaderResourceViewParameter(2u, visClusterSrv.get());
        cp.setShaderResourceViewParameter(3u, matSrv.get());
        cp.setUAVParameter(4u, indirectUav.get());
        cp.setUAVParameter(5u, worklistUav.get());
        cmdList.setBatchedShaderParameters(classifyCS.get(), cp);
        cmdList.dispatchComputeShader(kTilesPerAxis, kTilesPerAxis, 1u);
    }
    const rhi::sync::TransitionInfo postClassify[2] = {
        rhi::sync::TransitionInfo(
            tileIndirectBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::IndirectArgs
        ),
        rhi::sync::TransitionInfo(
            tileWorklistBuf.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(postClassify, 2u));

    // 4. Indirect compute shading per shading model bin (`VisBufferShade.hlsl`) + 5 demodulated AOVs (RND-904).
    struct VisShadeTestGlobals
    {
        gp::Float32 viewProjection[16]{};
        gp::Float32 inverseViewProjection[16]{};
        gp::Float32 currUnjitteredViewProj[16]{};
        gp::Float32 prevUnjitteredViewProj[16]{};
        gp::Float32 cascadeViewProj[4][16]{};
        gp::Float32 cascadeSplits[4]{};
        gp::Float32 shadowParams[4]{};
        gp::Float32 cameraPosition[4]{};
        gp::UInt32 targetSize[4]{};
        gp::UInt32 shadeParams[4]{};
        GeometryPoolAddresses geometryPool{};
        LightGridParams lightGrid{};
    };

    static_assert(sizeof(VisShadeTestGlobals) == 752u);

    VisShadeTestGlobals globals{};
    gp::memory::copyMemory(globals.viewProjection, viewProj, sizeof(globals.viewProjection));
    gp::memory::copyMemory(globals.currUnjitteredViewProj, viewProj, sizeof(globals.currUnjitteredViewProj));
    gp::memory::copyMemory(globals.prevUnjitteredViewProj, viewProj, sizeof(globals.prevUnjitteredViewProj));
    // Identity-like inverse for sky view direction (only needs non-zero far point).
    globals.inverseViewProjection[0] = 1.0f;
    globals.inverseViewProjection[5] = 1.0f;
    globals.inverseViewProjection[10] = 1.0f;
    globals.inverseViewProjection[15] = 1.0f;
    globals.shadowParams[0] = 0.0f;     // Shadows disabled
    globals.shadowParams[3] = 1.0f;
    globals.cameraPosition[3] = 1.0f;   // ambientIntensity
    globals.targetSize[0] = kExtent;
    globals.targetSize[1] = kExtent;
    globals.lightGrid = lightGridParams;
    globals.shadeParams[1] = kMaxTilesPerBin;
    globals.shadeParams[2] = kShadeSceneFrame;
    globals.shadeParams[3] = std::bit_cast<gp::UInt32>(1.0f);   // Pre-exposure.
    globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::Position)] = posBuf->getDeviceAddress();
    globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::TangentFrame)] = tanBuf->getDeviceAddress();
    globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::UV0)] = uvBuf->getDeviceAddress();
    globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::Meshlet)] = meshletBuf->getDeviceAddress();
    globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::MeshletVertex)] = mVertBuf->getDeviceAddress();
    globals.geometryPool.arenas[static_cast<gp::UInt32>(GeometryArena::MeshletTriangle)] = mTriBuf->getDeviceAddress();

    cmdList.setComputePipelineState(shadePipeline.get());
    for (gp::UInt32 bin = 0u; bin < kVisShadingModelCount; ++bin)
    {
        globals.shadeParams[0] = bin;
        rhi::shader::BatchedShaderParameters& cp = cmdList.getScratchShaderParameters();
        cp.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(globals)), &globals);
        cp.setShaderTexture(1u, visTex.get());
        cp.setShaderResourceViewParameter(2u, visClusterSrv.get());
        cp.setShaderResourceViewParameter(3u, xformSrv.get());
        cp.setShaderResourceViewParameter(4u, prevXformSrv.get());
        cp.setShaderResourceViewParameter(5u, instSrv.get());
        cp.setShaderResourceViewParameter(6u, matSrv.get());
        cp.setShaderResourceViewParameter(7u, worklistSrv.get());
        cp.setShaderResourceViewParameter(8u, lightGridSrv.get());
        for (gp::UInt32 c = 0u; c < 4u; ++c)
        {
            cp.setShaderTexture(9u + c, shadowDummyTex.get());
        }
        cp.setShaderTexture(13u, ssaoTex.get());
        cp.setShaderTexture(14u, skyIblTex.get());
        cp.setShaderSampler(15u, clampSampler.get());
        cp.setShaderSampler(16u, clampSampler.get());
        cp.setUAVParameter(17u, hdrOutUav.get());
        cp.setUAVParameter(18u, aovBaseColorUav.get());
        cp.setUAVParameter(19u, aovWorldNormalUav.get());
        cp.setUAVParameter(20u, aovRoughMetalUav.get());
        cp.setUAVParameter(21u, aovLinearDepthUav.get());
        cp.setUAVParameter(22u, aovMotionUav.get());
        cp.setShaderResourceViewParameter(26u, lightIndicesSrv.get());
        cp.setShaderResourceViewParameter(27u, lightsSrv.get());
        cp.setShaderTexture(30u, energyLut.getLut().getTexture());
        cmdList.setBatchedShaderParameters(shadeCS.get(), cp);
        cmdList.dispatchIndirectComputeShader(tileIndirectBuf.get(), bin * 12u);
    }

    const rhi::sync::TransitionInfo toReadback[7] = {
        rhi::sync::TransitionInfo(
            tileIndirectBuf.get(), rhi::sync::ResourceAccess::IndirectArgs, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            hdrOut.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            aovBaseColorTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            aovWorldNormalTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            aovRoughMetalTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            aovLinearDepthTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
        rhi::sync::TransitionInfo(
            aovMotionTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(toReadback, 7u));
    cmdList.blockUntilGPUIdle(true);

    // Verify tile classification indirect dispatch counts: Sky > 0, StandardPbr > 0, EmissivePbr > 0, ExtendedPbr == 0.
    gp::UInt32 indirectCounts[kVisTileIndirectArgsUintCount]{};
    {
        void* const mapped = cmdList.lockBuffer(
            tileIndirectBuf.get(), 0u, sizeof(indirectCounts), rhi::resource::ResourceLockMode::ReadOnly
        );
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(indirectCounts, mapped, sizeof(indirectCounts));
        cmdList.unlockBuffer(tileIndirectBuf.get());
    }
    EXPECT_GT(indirectCounts[0u], 0u);   // Sky tiles
    EXPECT_EQ(indirectCounts[1u], 1u);
    EXPECT_EQ(indirectCounts[2u], 1u);
    EXPECT_GT(indirectCounts[3u], 0u);   // StandardPbr tiles
    EXPECT_GT(indirectCounts[6u], 0u);   // EmissivePbr tiles
    EXPECT_EQ(indirectCounts[9u], 0u);   // ExtendedPbr tiles (none in scene)

    // Read back RGBA16F HDR output and verify Sky, StandardPbr (left quad), and EmissivePbr (right quad) radiance.
    const auto halfToFloat = [](const gp::UInt16 h) noexcept -> gp::Float32
    {
        const gp::UInt32 sign = (static_cast<gp::UInt32>(h) & 0x8000u) << 16u;
        const gp::UInt32 exp = (static_cast<gp::UInt32>(h) >> 10u) & 0x1Fu;
        const gp::UInt32 mant = static_cast<gp::UInt32>(h) & 0x03FFu;
        gp::UInt32 f = 0u;
        if (exp == 0u)
        {
            f = sign;
        }
        else if (exp == 31u)
        {
            f = sign | 0x7F800000u | (mant << 13u);
        }
        else
        {
            f = sign | ((exp + 112u) << 23u) | (mant << 13u);
        }
        gp::Float32 out = 0.0f;
        gp::memory::copyMemory(&out, &f, sizeof(out));
        return out;
    };

    gp::Vector<gp::UInt16> hdrHalf(static_cast<gp::USize>(kExtent) * kExtent * 4u, 0u);
    {
        rhi::resource::TextureLockArgs la{};
        la.texture = hdrOut.get();
        la.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        ASSERT_NE(lr.data, nullptr);
        const gp::UInt32 rowBytes = kExtent * 8u;
        for (gp::UInt32 y = 0u; y < kExtent; ++y)
        {
            gp::memory::copyMemory(
                reinterpret_cast<gp::UInt8*>(hdrHalf.data()) + static_cast<gp::USize>(y) * rowBytes,
                static_cast<const gp::UInt8*>(lr.data) + static_cast<gp::USize>(y) * lr.stride,
                rowBytes
            );
        }
        rhi->unlockTexture(cmdList, la);
    }

    const auto sampleHdrR = [&hdrHalf, &halfToFloat](const gp::UInt32 x, const gp::UInt32 y) noexcept -> gp::Float32
    {
        return halfToFloat(hdrHalf[(static_cast<gp::USize>(y) * kExtent + x) * 4u + 0u]);
    };
    const auto sampleHdrB = [&hdrHalf, &halfToFloat](const gp::UInt32 x, const gp::UInt32 y) noexcept -> gp::Float32
    {
        return halfToFloat(hdrHalf[(static_cast<gp::USize>(y) * kExtent + x) * 4u + 2u]);
    };

    // Sky corner (0, 0): blue sky from SkyIBL (`150/255 ~= 0.588`).
    EXPECT_GT(sampleHdrB(0u, 0u), 0.4f);
    EXPECT_LT(sampleHdrR(0u, 0u), 0.2f);

    // Left quad (StandardPbr at x = 20, y = 32): lit by sun + IBL, no emissive.
    const gp::Float32 standardR = sampleHdrR(20u, 32u);
    EXPECT_GT(standardR, 0.2f);
    EXPECT_LT(standardR, 2.0f);

    // Right quad (EmissivePbr at x = 44, y = 32): identical lighting + 4.0 HDR red emissive!
    const gp::Float32 emissiveR = sampleHdrR(44u, 32u);
    EXPECT_GT(emissiveR, standardR + 3.5f);

    // Read back and verify all 5 demodulated AOVs (`baseColor`, `worldNormal`, `roughnessMetallic`, `linearDepth`,
    // `motionVectors`) for sky (0, 0), static quad (20, 32), and moving quad (44, 32) (RND-904).
    const auto readbackTexBytes =
        [rhi, &cmdList](rhi::resource::Texture* const tex, const gp::UInt32 bytesPerPixel) -> gp::Vector<gp::UInt8>
    {
        gp::Vector<gp::UInt8> out(static_cast<gp::USize>(kExtent) * kExtent * bytesPerPixel, 0u);
        rhi::resource::TextureLockArgs la{};
        la.texture = tex;
        la.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
        const rhi::resource::TextureLockResult lr = rhi->lockTexture(cmdList, la);
        if (lr.data != nullptr)
        {
            const gp::UInt32 rowBytes = kExtent * bytesPerPixel;
            for (gp::UInt32 y = 0u; y < kExtent; ++y)
            {
                gp::memory::copyMemory(
                    out.data() + static_cast<gp::USize>(y) * rowBytes,
                    static_cast<const gp::UInt8*>(lr.data) + static_cast<gp::USize>(y) * lr.stride,
                    rowBytes
                );
            }
            rhi->unlockTexture(cmdList, la);
        }
        return out;
    };

    const gp::Vector<gp::UInt8> baseColorBytes = readbackTexBytes(aovBaseColorTex.get(), 4u);
    const gp::Vector<gp::UInt8> worldNormalBytes = readbackTexBytes(aovWorldNormalTex.get(), 8u);
    const gp::Vector<gp::UInt8> roughMetalBytes = readbackTexBytes(aovRoughMetalTex.get(), 4u);
    const gp::Vector<gp::UInt8> linearDepthBytes = readbackTexBytes(aovLinearDepthTex.get(), 4u);
    const gp::Vector<gp::UInt8> motionBytes = readbackTexBytes(aovMotionTex.get(), 4u);

    const gp::USize skyIdx = 0u;
    const gp::USize staticIdx = static_cast<gp::USize>(32u) * kExtent + 20u;
    const gp::USize movingIdx = static_cast<gp::USize>(32u) * kExtent + 44u;

    // 1. BaseColor (`R8G8B8A8_UNorm`, sqrt-encoded albedo): sky = 0, geometry = sqrt(0.5) * 255 ~= 180.
    EXPECT_EQ(baseColorBytes[skyIdx * 4u + 0u], 0u);
    EXPECT_EQ(baseColorBytes[skyIdx * 4u + 3u], 0u);
    EXPECT_NEAR(static_cast<gp::Float32>(baseColorBytes[staticIdx * 4u + 0u]), 180.0f, 4.0f);
    EXPECT_EQ(baseColorBytes[staticIdx * 4u + 3u], 255u);

    // 2. WorldNormal (`R16G16B16A16_Float`, N * 0.5 + 0.5): sky = (0.5, 0.5, 0.5), quad = (0.5, 0.5, 1.0).
    gp::UInt16 normalHalf[4]{};
    gp::memory::copyMemory(normalHalf, worldNormalBytes.data() + skyIdx * 8u, sizeof(normalHalf));
    EXPECT_NEAR(halfToFloat(normalHalf[0]), 0.5f, 0.02f);
    EXPECT_NEAR(halfToFloat(normalHalf[1]), 0.5f, 0.02f);
    EXPECT_NEAR(halfToFloat(normalHalf[2]), 0.5f, 0.02f);
    gp::memory::copyMemory(normalHalf, worldNormalBytes.data() + staticIdx * 8u, sizeof(normalHalf));
    EXPECT_NEAR(halfToFloat(normalHalf[0]), 0.5f, 0.02f);
    EXPECT_NEAR(halfToFloat(normalHalf[1]), 0.5f, 0.02f);
    EXPECT_NEAR(halfToFloat(normalHalf[2]), 1.0f, 0.02f);

    // 3. RoughnessMetallic (`R8G8B8A8_UNorm`, metallic/roughness/bakedAO/1): dielectric 0, roughness 0.6 (~153), AO
    // 255.
    EXPECT_EQ(roughMetalBytes[staticIdx * 4u + 0u], 0u);
    EXPECT_NEAR(static_cast<gp::Float32>(roughMetalBytes[staticIdx * 4u + 1u]), 153.0f, 3.0f);
    EXPECT_EQ(roughMetalBytes[staticIdx * 4u + 2u], 255u);

    // 4. LinearDepth (`R32_Float`, camera distance in meters): sky = 0.0, quad at z = -3.0 is ~3.2 m.
    gp::Float32 skyDepth = -1.0f;
    gp::Float32 staticDepth = -1.0f;
    gp::memory::copyMemory(&skyDepth, linearDepthBytes.data() + skyIdx * 4u, sizeof(skyDepth));
    gp::memory::copyMemory(&staticDepth, linearDepthBytes.data() + staticIdx * 4u, sizeof(staticDepth));
    EXPECT_FLOAT_EQ(skyDepth, 0.0f);
    EXPECT_GT(staticDepth, 2.5f);
    EXPECT_LT(staticDepth, 4.5f);

    // 5. MotionVectors (`R16G16_Float`, unjittered UV delta): sky = (0,0), static quad = (0,0), moving quad = (+0.05,
    // 0).
    gp::UInt16 mvHalf[2]{};
    gp::memory::copyMemory(mvHalf, motionBytes.data() + skyIdx * 4u, sizeof(mvHalf));
    EXPECT_NEAR(halfToFloat(mvHalf[0]), 0.0f, 1e-3f);
    EXPECT_NEAR(halfToFloat(mvHalf[1]), 0.0f, 1e-3f);
    gp::memory::copyMemory(mvHalf, motionBytes.data() + staticIdx * 4u, sizeof(mvHalf));
    EXPECT_NEAR(halfToFloat(mvHalf[0]), 0.0f, 1e-3f);
    EXPECT_NEAR(halfToFloat(mvHalf[1]), 0.0f, 1e-3f);
    gp::memory::copyMemory(mvHalf, motionBytes.data() + movingIdx * 4u, sizeof(mvHalf));
    EXPECT_GT(halfToFloat(mvHalf[0]), 0.02f);
    EXPECT_LT(halfToFloat(mvHalf[0]), 0.08f);
    EXPECT_NEAR(halfToFloat(mvHalf[1]), 0.0f, 1e-3f);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
