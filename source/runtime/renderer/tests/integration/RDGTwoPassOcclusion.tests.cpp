// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListImmediate.hpp"
#include "commands/CommandTypes.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ResourceEnums.hpp"
#include "culling/HzbPyramid.hpp"
#include "deferred/DeferredRenderer.hpp"
#include "device/DynamicRHI.hpp"
#include "execution/RDGHost.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "pipeline/ComputePipelineState.hpp"
#include "pipeline/SamplerState.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/Texture.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "scene/GpuScene.hpp"
#include "shaders/ComputeShader.hpp"
#include "shaders/ShaderParameters.hpp"
#include "sync/Transition.hpp"            // IWYU pragma: keep
#include "views/ShaderResourceView.hpp"   // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"
#include "views/ViewDesc.hpp"
#include <cmath>   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

constexpr gp::StringView kTwoPassFeatureName = "renderer/deferred";
constexpr gp::UInt32 kDisoccludedSlot = 1u + DeferredRenderer::kShadowCascadeCount;
constexpr gp::UInt32 kCountSlotTotal = kDisoccludedSlot + 1u;

/// @brief `$Globals` mirror of `InstanceCull.hlsl` (448 bytes).
struct TestInstanceCullGlobals
{
    gp::Float32 hzbViewProj[16]{};
    gp::Float32 cascadeViewProj[DeferredRenderer::kShadowCascadeCount][16]{};
    gp::Float32 frustumPlanes[6][4]{};
    gp::Float32 cullParams[4]{};
    gp::Float32 hzbSize[4]{};
};

static_assert(sizeof(TestInstanceCullGlobals) == 448u, "TestInstanceCullGlobals must match InstanceCull.hlsl.");

[[nodiscard]] gp::modules::IModule* createTwoPassDeferredRenderer(
    gp::memory::Malloc* const hostMalloc, gp::memory::Malloc** const outBoundShadowMalloc
) noexcept
{
    if (outBoundShadowMalloc != nullptr)
    {
        *outBoundShadowMalloc = hostMalloc;
    }
    return new DeferredRenderer();
}

void destroyTwoPassDeferredRenderer(gp::modules::IModule* const module) noexcept
{
    delete module;
}

/// @brief Builds a right-handed Reverse-Z (`1.0` near, `0.0` far) perspective view-projection for a camera at
///        `(camX, 0, 0)` looking along `-Z` with 90-degree FOV and 1:1 aspect.
void makeReverseZViewProj(const gp::Float32 camX, gp::Float32 (&outVP)[16]) noexcept
{
    constexpr gp::Float32 kNear = 0.1f;
    constexpr gp::Float32 kFar = 100.0f;
    gp::memory::setMemory(outVP, 0, sizeof(outVP));
    outVP[0] = 1.0f;
    outVP[5] = 1.0f;
    outVP[10] = kNear / (kFar - kNear);
    outVP[11] = -1.0f;
    outVP[12] = -camX;
    outVP[14] = (kNear * kFar) / (kFar - kNear);
}

/// @brief Extracts six normalized inward-pointing Reverse-Z frustum planes from a column-major view-projection matrix.
void extractReverseZFrustumPlanes(const gp::Float32 (&vp)[16], gp::Float32 (&outPlanes)[6][4]) noexcept
{
    const gp::Float32 r0[4] = { vp[0], vp[4], vp[8], vp[12] };
    const gp::Float32 r1[4] = { vp[1], vp[5], vp[9], vp[13] };
    const gp::Float32 r2[4] = { vp[2], vp[6], vp[10], vp[14] };
    const gp::Float32 r3[4] = { vp[3], vp[7], vp[11], vp[15] };

    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        outPlanes[0][i] = r3[i] + r0[i];
        outPlanes[1][i] = r3[i] - r0[i];
        outPlanes[2][i] = r3[i] + r1[i];
        outPlanes[3][i] = r3[i] - r1[i];
        outPlanes[4][i] = r3[i] - r2[i];
        outPlanes[5][i] = r2[i];
    }

    for (gp::UInt32 p = 0u; p < 6u; ++p)
    {
        const gp::Float32 len = gp::math::sqrt(
            outPlanes[p][0] * outPlanes[p][0] + outPlanes[p][1] * outPlanes[p][1] + outPlanes[p][2] * outPlanes[p][2]
        );
        if (len > 1e-6f)
        {
            const gp::Float32 invLen = 1.0f / len;
            outPlanes[p][0] *= invLen;
            outPlanes[p][1] *= invLen;
            outPlanes[p][2] *= invLen;
            outPlanes[p][3] *= invLen;
        }
    }
}

/// @brief Builds a full-chain Hi-Z texture on the live GPU from a synthetic Reverse-Z depth field where pixels with
///        `x < occluderRightCol` hold `0.85f` (near occluder) and the rest hold `0.0f` (far plane).
[[nodiscard]] rhi::resource::TextureRef buildSyntheticHzbOnGpu(
    rhi::shader::ComputeShader* const hzbShader,
    rhi::pipeline::ComputePipelineState* const hzbPipeline,
    rhi::resource::Buffer* const spdCounterBuffer,
    rhi::view::UnorderedAccessView* const spdCounterUav,
    const gp::UInt32 extent,
    const gp::UInt32 occluderRightCol
)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const gp::UInt32 mipCount = computeHzbMipCount(extent, extent);

    gp::Vector<gp::Float32> depthData(static_cast<gp::USize>(extent) * extent, 0.0f);
    for (gp::UInt32 y = 0u; y < extent; ++y)
    {
        for (gp::UInt32 x = 0u; x < extent; ++x)
        {
            depthData[static_cast<gp::USize>(y) * extent + x] = (x < occluderRightCol) ? 0.85f : 0.0f;
        }
    }

    const rhi::resource::TextureCreateDesc srcDesc = rhi::resource::TextureCreateDesc::create2D(
                                                         "TwoPassSrcDepth",
                                                         static_cast<gp::Int32>(extent),
                                                         static_cast<gp::Int32>(extent),
                                                         rhi::PixelFormat::R32_Float
    )
                                                         .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
                                                         .setInitialState(rhi::sync::ResourceAccess::SRVCompute);
    const rhi::resource::TextureRef srcTex = cmdList.createTexture(srcDesc);
    EXPECT_TRUE(srcTex.isValid());

    rhi::resource::UpdateTextureRegion2D region{};
    region.width = extent;
    region.height = extent;
    rhi->updateTexture2D(
        cmdList,
        srcTex.get(),
        0u,
        region,
        extent * static_cast<gp::UInt32>(sizeof(gp::Float32)),
        reinterpret_cast<const gp::UInt8*>(depthData.data())
    );

    const rhi::resource::TextureCreateDesc hzbDesc =
        rhi::resource::TextureCreateDesc::create2D(
            "TwoPassHZB", static_cast<gp::Int32>(extent), static_cast<gp::Int32>(extent), rhi::PixelFormat::R32_Float
        )
            .setNumMips(static_cast<gp::UInt8>(mipCount))
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute);
    const rhi::resource::TextureRef hzbTex = cmdList.createTexture(hzbDesc);
    EXPECT_TRUE(hzbTex.isValid());

    const rhi::resource::TextureCreateDesc dummyDesc =
        rhi::resource::TextureCreateDesc::create2DArray(
            "TwoPassDummyMips", 1, 1, static_cast<gp::UInt16>(kMaxHzbMipCount), rhi::PixelFormat::R32_Float
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(rhi::sync::ResourceAccess::UAVCompute);
    const rhi::resource::TextureRef dummyTex = cmdList.createTexture(dummyDesc);
    EXPECT_TRUE(dummyTex.isValid());

    rhi::view::UnorderedAccessViewRef mipUavs[kMaxHzbMipCount]{};
    for (gp::UInt32 mip = 0u; mip < mipCount; ++mip)
    {
        const rhi::view::ViewDesc uavDesc = rhi::view::ViewDesc::createTextureUAV()
                                                .setDimension(rhi::resource::TextureDimension::Texture2D)
                                                .setMipLevel(static_cast<gp::UInt8>(mip))
                                                .asViewDesc();
        mipUavs[mip] = rhi->createUnorderedAccessView(cmdList, hzbTex.get(), uavDesc);
    }
    for (gp::UInt32 mip = mipCount; mip < kMaxHzbMipCount; ++mip)
    {
        const rhi::view::ViewDesc dummySliceDesc = rhi::view::ViewDesc::createTextureUAV()
                                                       .setDimension(rhi::resource::TextureDimension::Texture2D)
                                                       .setMipLevel(0u)
                                                       .setArrayRange(static_cast<gp::UInt16>(mip), 1u)
                                                       .asViewDesc();
        mipUavs[mip] = rhi->createUnorderedAccessView(cmdList, dummyTex.get(), dummySliceDesc);
    }

    const BuildHzbParams hzbGlobals = makeBuildHzbParams(extent, extent, extent, extent);
    cmdList.setComputePipelineState(hzbPipeline);
    rhi::shader::BatchedShaderParameters& params = cmdList.getScratchShaderParameters();
    params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(hzbGlobals)), &hzbGlobals);
    params.setShaderTexture(1u, srcTex.get());
    for (gp::UInt32 mip = 0u; mip < kMaxHzbMipCount; ++mip)
    {
        params.setUAVParameter(2u + mip, mipUavs[mip].get());
    }
    params.setUAVParameter(2u + kMaxHzbMipCount, spdCounterUav);
    cmdList.setBatchedShaderParameters(hzbShader, params);
    cmdList.dispatchComputeShader(hzbGlobals.spdParams[2], hzbGlobals.spdParams[3], 1u);

    const rhi::sync::TransitionInfo postTransitions[2] = {
        rhi::sync::TransitionInfo(
            hzbTex.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::SRVCompute
        ),
        rhi::sync::TransitionInfo(
            spdCounterBuffer, rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(postTransitions, 2u));
    cmdList.blockUntilGPUIdle(true);
    return hzbTex;
}

/// @brief Finds a pass by exact name in `builder`.
[[nodiscard]] gp::rdg::RDGPassHandle findPassByName(const gp::rdg::RDGBuilder& builder, const char* const name)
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

class RDGTwoPassOcclusionGraphTest : public ::testing::TestWithParam<const char*>
{
protected:
    ValidationRHIScope m_rhi{};
    gp::rdg::RDGHost m_host;
    bool m_hasViewport{ false };

    virtual void SetUp() override
    {
        if (!m_rhi.initialize(GetParam()))
        {
            GTEST_SKIP() << GetParam() << " is unavailable on this host.";
        }
        m_hasViewport = gp::StringView(GetParam()) == rhi::kNullRHIModuleName;

        gp::rdg::RDGHostDesc desc{};
        desc.width = 256u;
        desc.height = 128u;
        desc.backBufferFormat = rhi::PixelFormat::B8G8R8A8_UNorm;
        desc.createViewport = m_hasViewport;
        ASSERT_TRUE(m_host.initialize(desc));
        ASSERT_TRUE(m_rhi.getModuleManager().registerStaticModule(
            kTwoPassFeatureName, &createTwoPassDeferredRenderer, &destroyTwoPassDeferredRenderer
        ));
    }

    virtual void TearDown() override
    {
        m_host.shutdown();
        static_cast<void>(
            m_rhi.getModuleManager().unloadModule(kTwoPassFeatureName, gp::modules::ModuleShutdownPhase::Exit)
        );
        m_rhi.shutdown();
    }
};

}   // namespace

TEST_P(RDGTwoPassOcclusionGraphTest, TwoPassLoopOrdersPass1HzbCullPass2AndFinalHzbCleanly)
{
    DeferredRenderer* const renderer =
        static_cast<DeferredRenderer*>(m_host.addFeatureModule(m_rhi.getModuleManager(), kTwoPassFeatureName));
    ASSERT_NE(renderer, nullptr);
    renderer->getRendererSettings() = DeferredRendererSettings{ 128u, 64u };
    renderer->getRendererSettings().useVisibilityBuffer = false;   // Checks the legacy GBuffer passes by name.

    gp::rdg::RDGBuilder& builder = m_host.beginFrame();
    ASSERT_EQ(builder.compile().status, gp::rdg::RDGCompileStatus::Success);

    const gp::rdg::RDGPassHandle instanceCull = findPassByName(builder, "InstanceCull");
    const gp::rdg::RDGPassHandle depthPass1 = findPassByName(builder, "DepthPrePass");
    const gp::rdg::RDGPassHandle hzbPass1 = findPassByName(builder, "BuildHZBPass1");
    const gp::rdg::RDGPassHandle cullPass2 = findPassByName(builder, "InstanceCullPass2");
    const gp::rdg::RDGPassHandle depthPass2 = findPassByName(builder, "DepthPrePassPass2");
    const gp::rdg::RDGPassHandle hzbFinal = findPassByName(builder, "BuildHZB");
    const gp::rdg::RDGPassHandle gbuffer = findPassByName(builder, "GBuffer");
    const gp::rdg::RDGPassHandle velocity = findPassByName(builder, "Velocity");

    ASSERT_TRUE(instanceCull.isValid() && depthPass1.isValid() && hzbPass1.isValid());
    ASSERT_TRUE(cullPass2.isValid() && depthPass2.isValid() && hzbFinal.isValid());
    ASSERT_TRUE(gbuffer.isValid() && velocity.isValid());

    // Strict two-pass occlusion DAG chain:
    // InstanceCull -> DepthPrePass -> BuildHZBPass1 -> InstanceCullPass2 -> DepthPrePassPass2 -> BuildHZB / GBuffer /
    // Velocity.
    EXPECT_TRUE(builder.getPassDependents(instanceCull).contains(depthPass1.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(depthPass1).contains(hzbPass1.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(hzbPass1).contains(cullPass2.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(cullPass2).contains(depthPass2.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(depthPass2).contains(hzbFinal.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(depthPass2).contains(gbuffer.getIndex()));
    EXPECT_TRUE(builder.getPassDependents(depthPass2).contains(velocity.getIndex()));

    const gp::rdg::RDGTextureHandle hzbPass1Tex = builder.findTextureByName("HZBPass1");
    const gp::rdg::RDGTextureHandle hzbFinalTex = builder.findTextureByName("HZB");
    ASSERT_TRUE(hzbPass1Tex.isValid() && hzbFinalTex.isValid());
    EXPECT_EQ(builder.getTextureNode(hzbPass1Tex)->desc.numMips, static_cast<gp::UInt8>(computeHzbMipCount(128u, 64u)));
    EXPECT_EQ(builder.getTextureNode(hzbFinalTex)->desc.numMips, static_cast<gp::UInt8>(computeHzbMipCount(128u, 64u)));

    EXPECT_TRUE(m_host.endFrame(nullptr, m_hasViewport));
    for (gp::UInt32 frame = 0u; frame < 3u; ++frame)
    {
        EXPECT_TRUE(m_host.renderFrame(nullptr, nullptr, nullptr, m_hasViewport));
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

INSTANTIATE_TEST_SUITE_P(
    Backends,
    RDGTwoPassOcclusionGraphTest,
    ::testing::Values(rhi::kNullRHIModuleName.data(), kVulkanRHIModuleName.data())
);

TEST(RDGTwoPassOcclusionVulkanTest, CameraStrafeDisoccludesPass1CulledInstanceWithZeroPopping)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << kVulkanRHIModuleName << " is unavailable on this host.";
    }

    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    ASSERT_NE(rhi, nullptr);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();

    const rhi::shader::ShaderHash hash{};
    const rhi::shader::ComputeShaderRef hzbShader = rhi->createComputeShader(
        compileTestShader("culling/BuildHZB.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute), hash
    );
    const rhi::shader::ComputeShaderRef cullShader = rhi->createComputeShader(
        compileTestShader("culling/InstanceCull.hlsl", "mainCS", rhi::shader::ShaderFrequency::Compute), hash
    );
    ASSERT_TRUE(hzbShader.isValid() && cullShader.isValid());

    const rhi::pipeline::ComputePipelineStateRef hzbPipeline = rhi->createComputePipelineState(hzbShader.get());
    const rhi::pipeline::ComputePipelineStateRef cullPipeline = rhi->createComputePipelineState(cullShader.get());
    ASSERT_TRUE(hzbPipeline.isValid() && cullPipeline.isValid());

    const rhi::pipeline::SamplerStateRef pointClampSampler = rhi->createSamplerState(
        rhi::pipeline::SamplerStateDesc(
            rhi::pipeline::SamplerFilter::Point,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp,
            rhi::pipeline::SamplerAddressMode::Clamp
        )
    );
    ASSERT_TRUE(pointClampSampler.isValid());

    // Persistent SPD counter buffer initialized to 0 once; BuildHZB resets it in-shader.
    const rhi::resource::BufferCreateDesc spdCounterDesc =
        rhi::resource::BufferCreateDesc::create(
            "TwoPassSpdCounter",
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
                rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::ShaderResource
        )
            .setInitialState(rhi::sync::ResourceAccess::CopyDest);
    const rhi::resource::BufferRef spdCounter = cmdList.createBuffer(spdCounterDesc);
    ASSERT_TRUE(spdCounter.isValid());
    {
        void* const p = cmdList.lockBuffer(
            spdCounter.get(),
            0u,
            static_cast<gp::UInt32>(sizeof(gp::UInt32)),
            rhi::resource::ResourceLockMode::WriteOnly
        );
        ASSERT_NE(p, nullptr);
        gp::memory::setMemory(p, 0, sizeof(gp::UInt32));
        cmdList.unlockBuffer(spdCounter.get());
    }
    const rhi::sync::TransitionInfo spdCounterInit(
        spdCounter.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::UAVCompute
    );
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&spdCounterInit, 1u));
    const rhi::view::UnorderedAccessViewRef spdCounterUav = rhi->createUnorderedAccessView(
        cmdList,
        spdCounter.get(),
        rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<gp::UInt32>(sizeof(gp::UInt32)))
            .setNumElements(1u)
            .asViewDesc()
    );
    ASSERT_TRUE(spdCounterUav.isValid());

    // Build two 64x64 full-chain Hi-Z pyramids (7 mips down to 1x1):
    // - prevHzb: occluder covers x in [0..37] (depth 0.85), sky at x in [38..63] (depth 0.0).
    // - strafedHzbPass1: after camera strafes left (camX = -3.0), occluder covers only x in [0..29] (depth 0.85),
    //   leaving target instance 1's new projection (x ~ 41) completely unoccluded (depth 0.0).
    constexpr gp::UInt32 kHzbSize = 64u;
    const gp::UInt32 kHzbMips = computeHzbMipCount(kHzbSize, kHzbSize);
    const rhi::resource::TextureRef prevHzb = buildSyntheticHzbOnGpu(
        hzbShader.get(), hzbPipeline.get(), spdCounter.get(), spdCounterUav.get(), kHzbSize, 38u
    );
    const rhi::resource::TextureRef strafedHzbPass1 = buildSyntheticHzbOnGpu(
        hzbShader.get(), hzbPipeline.get(), spdCounter.get(), spdCounterUav.get(), kHzbSize, 30u
    );
    ASSERT_TRUE(prevHzb.isValid() && strafedHzbPass1.isValid());

    // 3 scene instances (all stay inside the frustum for both camX = 0 and camX = -3):
    //   0: visible right-side object (2.0, 0, -6.0), r = 0.25 -> px ~ 42 in prevHzb (unoccluded).
    //   1: target behind occluder (0.0, 0, -10.0), r = 0.40 -> px ~ 32 in prevHzb (OCCLUDED in Pass 1),
    //      then px ~ 41 in strafedHzbPass1 (DISOCCLUDED in Pass 2 on camera strafe!).
    //   2: visible far-right object (2.5, 0, -8.0), r = 0.25 -> px ~ 42 in prevHzb (unoccluded).
    constexpr gp::UInt32 kInstanceCount = 3u;
    const gp::Float32 boundsData[kInstanceCount][4] = {
        { 2.0f, 0.0f,  -6.0f, 0.25f },
        { 0.0f, 0.0f, -10.0f, 0.40f },
        { 2.5f, 0.0f,  -8.0f, 0.25f },
    };
    GpuSceneInstanceData instanceData[kInstanceCount]{};
    for (gp::UInt32 i = 0u; i < kInstanceCount; ++i)
    {
        instanceData[i].indexCount = 36u;
        instanceData[i].firstIndex = i * 36u;
    }

    const rhi::resource::BufferUsageFlags kReadOnlyStruct = rhi::resource::BufferUsageFlags::Static |
                                                            rhi::resource::BufferUsageFlags::StructuredBuffer |
                                                            rhi::resource::BufferUsageFlags::ShaderResource;
    const rhi::resource::BufferUsageFlags kRwStruct =
        rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::StructuredBuffer |
        rhi::resource::BufferUsageFlags::UnorderedAccess | rhi::resource::BufferUsageFlags::ShaderResource |
        rhi::resource::BufferUsageFlags::DrawIndirect;

    const rhi::resource::BufferRef boundsBuf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create("TestBounds", sizeof(boundsData), 16u, kReadOnlyStruct)
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    const rhi::resource::BufferRef instDataBuf = cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::create(
            "TestInstData", sizeof(instanceData), static_cast<gp::UInt32>(sizeof(GpuSceneInstanceData)), kReadOnlyStruct
        )
            .setInitialState(rhi::sync::ResourceAccess::CopyDest)
    );
    ASSERT_TRUE(boundsBuf.isValid() && instDataBuf.isValid());
    {
        void* const b =
            cmdList.lockBuffer(boundsBuf.get(), 0u, sizeof(boundsData), rhi::resource::ResourceLockMode::WriteOnly);
        ASSERT_NE(b, nullptr);
        gp::memory::copyMemory(b, boundsData, sizeof(boundsData));
        cmdList.unlockBuffer(boundsBuf.get());

        void* const d =
            cmdList.lockBuffer(instDataBuf.get(), 0u, sizeof(instanceData), rhi::resource::ResourceLockMode::WriteOnly);
        ASSERT_NE(d, nullptr);
        gp::memory::copyMemory(d, instanceData, sizeof(instanceData));
        cmdList.unlockBuffer(instDataBuf.get());
    }
    const rhi::sync::TransitionInfo staticToSrv[2] = {
        rhi::sync::TransitionInfo(
            boundsBuf.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        ),
        rhi::sync::TransitionInfo(
            instDataBuf.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        ),
    };
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(staticToSrv, 2u));

    const rhi::view::ShaderResourceViewRef boundsSrv = rhi->createShaderResourceView(
        cmdList,
        boundsBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(16u)
            .setNumElements(kInstanceCount)
            .asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef instDataSrv = rhi->createShaderResourceView(
        cmdList,
        instDataBuf.get(),
        rhi::view::ViewDesc::createBufferSRV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(static_cast<gp::UInt32>(sizeof(GpuSceneInstanceData)))
            .setNumElements(kInstanceCount)
            .asViewDesc()
    );

    constexpr gp::UInt32 kArgStride = static_cast<gp::UInt32>(sizeof(rhi::command::DrawIndexedIndirectParameters));
    constexpr gp::UInt32 kTotalArgs = (1u + DeferredRenderer::kShadowCascadeCount) * kInstanceCount;

    const auto runTwoPassScenario =
        [rhi, &cmdList, &prevHzb, &cullPipeline, &cullShader, &pointClampSampler, &boundsSrv, &instDataSrv, kHzbMips](
            rhi::resource::Texture* const pass2Hzb,
            const gp::Float32 currCamX,
            gp::UInt32& outPass1Visible,
            gp::UInt32& outPass1Occluded,
            gp::UInt32& outPass2Disoccluded,
            gp::UInt32& outTotalVisible,
            gp::UInt32& outDisoccludedInstanceId
        ) -> void
    {
        const rhi::resource::BufferRef indirectArgs = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::create("TestIndirectArgs", kTotalArgs * kArgStride, kArgStride, kRwStruct)
                .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
        );
        const rhi::resource::BufferRef indirectCounts = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::create(
                "TestIndirectCounts",
                kCountSlotTotal * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                kRwStruct
            )
                .setInitialState(rhi::sync::ResourceAccess::CopyDest)
        );
        const rhi::resource::BufferRef occIndices = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::create(
                "TestOccIndices",
                kInstanceCount * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                kRwStruct
            )
                .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
        );
        const rhi::resource::BufferRef occCount = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::create(
                "TestOccCount",
                static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                kRwStruct
            )
                .setInitialState(rhi::sync::ResourceAccess::CopyDest)
        );
        const rhi::resource::BufferRef disoccArgs = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::create(
                "TestDisoccArgs", kInstanceCount * kArgStride, kArgStride, kRwStruct
            )
                .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
        );

        // Zero counts before Pass 1 (mirrors SceneUpload).
        {
            void* const c = cmdList.lockBuffer(
                indirectCounts.get(),
                0u,
                kCountSlotTotal * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                rhi::resource::ResourceLockMode::WriteOnly
            );
            ASSERT_NE(c, nullptr);
            gp::memory::setMemory(c, 0, kCountSlotTotal * sizeof(gp::UInt32));
            cmdList.unlockBuffer(indirectCounts.get());

            void* const o = cmdList.lockBuffer(
                occCount.get(),
                0u,
                static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                rhi::resource::ResourceLockMode::WriteOnly
            );
            ASSERT_NE(o, nullptr);
            gp::memory::setMemory(o, 0, sizeof(gp::UInt32));
            cmdList.unlockBuffer(occCount.get());
        }
        const rhi::sync::TransitionInfo zeroToUav[2] = {
            rhi::sync::TransitionInfo(
                indirectCounts.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                occCount.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(zeroToUav, 2u));

        const rhi::view::UnorderedAccessViewRef indirectArgsUav = rhi->createUnorderedAccessView(
            cmdList,
            indirectArgs.get(),
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(kArgStride)
                .setNumElements(kTotalArgs)
                .asViewDesc()
        );
        const rhi::view::UnorderedAccessViewRef indirectCountsUav = rhi->createUnorderedAccessView(
            cmdList,
            indirectCounts.get(),
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(static_cast<gp::UInt32>(sizeof(gp::UInt32)))
                .setNumElements(kCountSlotTotal)
                .asViewDesc()
        );
        const rhi::view::UnorderedAccessViewRef occIndicesUav = rhi->createUnorderedAccessView(
            cmdList,
            occIndices.get(),
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(static_cast<gp::UInt32>(sizeof(gp::UInt32)))
                .setNumElements(kInstanceCount)
                .asViewDesc()
        );
        const rhi::view::UnorderedAccessViewRef occCountUav = rhi->createUnorderedAccessView(
            cmdList,
            occCount.get(),
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(static_cast<gp::UInt32>(sizeof(gp::UInt32)))
                .setNumElements(1u)
                .asViewDesc()
        );
        const rhi::view::UnorderedAccessViewRef disoccArgsUav = rhi->createUnorderedAccessView(
            cmdList,
            disoccArgs.get(),
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(kArgStride)
                .setNumElements(kInstanceCount)
                .asViewDesc()
        );

        gp::Float32 prevVP[16]{};
        gp::Float32 currVP[16]{};
        makeReverseZViewProj(0.0f, prevVP);
        makeReverseZViewProj(currCamX, currVP);

        // Pass 1: frustum against currVP, Hi-Z against prevHzb + prevVP.
        TestInstanceCullGlobals pass1Globals{};
        gp::memory::copyMemory(pass1Globals.hzbViewProj, prevVP, sizeof(prevVP));
        extractReverseZFrustumPlanes(currVP, pass1Globals.frustumPlanes);
        pass1Globals.cullParams[0] = static_cast<gp::Float32>(kInstanceCount);
        pass1Globals.cullParams[1] = 1.0f;
        pass1Globals.cullParams[2] = 1.0f;
        pass1Globals.cullParams[3] = static_cast<gp::Float32>(kHzbMips - 1u);
        pass1Globals.hzbSize[0] = static_cast<gp::Float32>(kHzbSize);
        pass1Globals.hzbSize[1] = static_cast<gp::Float32>(kHzbSize);
        pass1Globals.hzbSize[2] = static_cast<gp::Float32>(kInstanceCount);
        pass1Globals.hzbSize[3] = 0.0f;

        cmdList.setComputePipelineState(cullPipeline.get());
        {
            rhi::shader::BatchedShaderParameters& params = cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(pass1Globals)), &pass1Globals);
            params.setShaderTexture(1u, prevHzb.get());
            params.setShaderSampler(2u, pointClampSampler.get());
            params.setUAVParameter(3u, indirectArgsUav.get());
            params.setShaderResourceViewParameter(4u, boundsSrv.get());
            params.setShaderResourceViewParameter(5u, instDataSrv.get());
            params.setUAVParameter(6u, indirectCountsUav.get());
            params.setUAVParameter(7u, occIndicesUav.get());
            params.setUAVParameter(8u, occCountUav.get());
            params.setUAVParameter(9u, disoccArgsUav.get());
            cmdList.setBatchedShaderParameters(cullShader.get(), params);
            cmdList.dispatchComputeShader(1u, 1u, 1u);
        }

        const rhi::sync::TransitionInfo pass1Readback[2] = {
            rhi::sync::TransitionInfo(
                indirectCounts.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            ),
            rhi::sync::TransitionInfo(
                occCount.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(pass1Readback, 2u));
        cmdList.blockUntilGPUIdle(true);

        {
            const gp::UInt32* const c = static_cast<const gp::UInt32*>(cmdList.lockBuffer(
                indirectCounts.get(),
                0u,
                kCountSlotTotal * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                rhi::resource::ResourceLockMode::ReadOnly
            ));
            ASSERT_NE(c, nullptr);
            outPass1Visible = c[0];
            cmdList.unlockBuffer(indirectCounts.get());

            const gp::UInt32* const o = static_cast<const gp::UInt32*>(cmdList.lockBuffer(
                occCount.get(),
                0u,
                static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                rhi::resource::ResourceLockMode::ReadOnly
            ));
            ASSERT_NE(o, nullptr);
            outPass1Occluded = o[0];
            cmdList.unlockBuffer(occCount.get());
        }

        // Pass 2: re-test Pass-1-occluded instances against current-frame pass2Hzb + currVP.
        const rhi::sync::TransitionInfo pass2Barrier[4] = {
            rhi::sync::TransitionInfo(
                indirectArgs.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                indirectCounts.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                occIndices.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::UAVCompute
            ),
            rhi::sync::TransitionInfo(
                occCount.get(), rhi::sync::ResourceAccess::CopySrc, rhi::sync::ResourceAccess::UAVCompute
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(pass2Barrier, 4u));

        TestInstanceCullGlobals pass2Globals = pass1Globals;
        gp::memory::copyMemory(pass2Globals.hzbViewProj, currVP, sizeof(currVP));
        pass2Globals.hzbSize[3] = 1.0f;

        cmdList.setComputePipelineState(cullPipeline.get());
        {
            rhi::shader::BatchedShaderParameters& params = cmdList.getScratchShaderParameters();
            params.setShaderParameter(0u, 0u, static_cast<gp::UInt32>(sizeof(pass2Globals)), &pass2Globals);
            params.setShaderTexture(1u, pass2Hzb);
            params.setShaderSampler(2u, pointClampSampler.get());
            params.setUAVParameter(3u, indirectArgsUav.get());
            params.setShaderResourceViewParameter(4u, boundsSrv.get());
            params.setShaderResourceViewParameter(5u, instDataSrv.get());
            params.setUAVParameter(6u, indirectCountsUav.get());
            params.setUAVParameter(7u, occIndicesUav.get());
            params.setUAVParameter(8u, occCountUav.get());
            params.setUAVParameter(9u, disoccArgsUav.get());
            cmdList.setBatchedShaderParameters(cullShader.get(), params);
            cmdList.dispatchComputeShader(1u, 1u, 1u);
        }

        const rhi::sync::TransitionInfo pass2Readback[2] = {
            rhi::sync::TransitionInfo(
                indirectCounts.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            ),
            rhi::sync::TransitionInfo(
                disoccArgs.get(), rhi::sync::ResourceAccess::UAVCompute, rhi::sync::ResourceAccess::CopySrc
            ),
        };
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(pass2Readback, 2u));
        cmdList.blockUntilGPUIdle(true);

        {
            const gp::UInt32* const c = static_cast<const gp::UInt32*>(cmdList.lockBuffer(
                indirectCounts.get(),
                0u,
                kCountSlotTotal * static_cast<gp::UInt32>(sizeof(gp::UInt32)),
                rhi::resource::ResourceLockMode::ReadOnly
            ));
            ASSERT_NE(c, nullptr);
            outTotalVisible = c[0];
            outPass2Disoccluded = c[kDisoccludedSlot];
            cmdList.unlockBuffer(indirectCounts.get());

            outDisoccludedInstanceId = 0xFFFFFFFFu;
            if (outPass2Disoccluded > 0u)
            {
                const rhi::command::DrawIndexedIndirectParameters* const args =
                    static_cast<const rhi::command::DrawIndexedIndirectParameters*>(
                        cmdList.lockBuffer(disoccArgs.get(), 0u, kArgStride, rhi::resource::ResourceLockMode::ReadOnly)
                    );
                ASSERT_NE(args, nullptr);
                outDisoccludedInstanceId = args[0].startInstanceLocation;
                cmdList.unlockBuffer(disoccArgs.get());
            }
        }
    };

    // Scenario A: Camera strafe (`camX = -3.0f`) suddenly disoccludes instance 1 while keeping instances 0 and 2 in
    // view.
    gp::UInt32 strafePass1Visible = 0u;
    gp::UInt32 strafePass1Occluded = 0u;
    gp::UInt32 strafePass2Disoccluded = 0u;
    gp::UInt32 strafeTotalVisible = 0u;
    gp::UInt32 strafeDisoccludedId = 0u;
    runTwoPassScenario(
        strafedHzbPass1.get(),
        -3.0f,
        strafePass1Visible,
        strafePass1Occluded,
        strafePass2Disoccluded,
        strafeTotalVisible,
        strafeDisoccludedId
    );
    EXPECT_EQ(strafePass1Visible, 2u);
    EXPECT_EQ(strafePass1Occluded, 1u);
    EXPECT_GT(strafePass2Disoccluded, 0u) << "Camera strafe must disocclude Pass-1-culled instance in Pass 2.";
    EXPECT_EQ(strafePass2Disoccluded, 1u);
    EXPECT_EQ(strafeDisoccludedId, 1u);
    EXPECT_EQ(strafeTotalVisible, 3u) << "GBuffer/Velocity must receive Pass 1 + Pass 2 union (zero popping).";

    // Scenario B: Steady camera (`camX = 0.0f`) keeps instance 1 behind the occluder -> 0 disoccluded draws in Pass 2.
    gp::UInt32 steadyPass1Visible = 0u;
    gp::UInt32 steadyPass1Occluded = 0u;
    gp::UInt32 steadyPass2Disoccluded = 0u;
    gp::UInt32 steadyTotalVisible = 0u;
    gp::UInt32 steadyDisoccludedId = 0u;
    runTwoPassScenario(
        prevHzb.get(),
        0.0f,
        steadyPass1Visible,
        steadyPass1Occluded,
        steadyPass2Disoccluded,
        steadyTotalVisible,
        steadyDisoccludedId
    );
    EXPECT_EQ(steadyPass1Visible, 2u);
    EXPECT_EQ(steadyPass1Occluded, 1u);
    EXPECT_EQ(steadyPass2Disoccluded, 0u);
    EXPECT_EQ(steadyTotalVisible, 2u);

    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
        << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::renderer::tests
