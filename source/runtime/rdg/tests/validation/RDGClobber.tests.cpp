// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "validation/RDGClobber.hpp"
#include "../support/RDGDeviceTestFixture.hpp"
#include "builder/RDGPass.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "transfer/RDGReadbackRing.hpp"

namespace gp::rdg::tests
{

namespace
{

using rhi::resource::BufferUsageFlags;
using rhi::resource::TextureCreateFlags;
using rhi::sync::ResourceAccess;

constexpr gp::UInt32 kWordCount = 64u;

/// @brief Pass data for passes that only declare accesses.
struct EmptyPassData
{};

/// @brief One readback slot holding every word of the clobbered buffer.
struct ClobberedWords
{
    gp::UInt32 words[kWordCount];
};

[[nodiscard]] rhi::resource::TextureDesc makeTextureDesc(
    const rhi::PixelFormat format, const TextureCreateFlags flags, const gp::UInt8 numMips = 1u
) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("Texture", 16, 16, format).setNumMips(numMips).setFlags(flags);
}

[[nodiscard]] rhi::resource::BufferDesc makeBufferDesc(const BufferUsageFlags usage) noexcept
{
    return rhi::resource::BufferCreateDesc::create(
        "Buffer", kWordCount * 4u, 4u, BufferUsageFlags::StructuredBuffer | usage
    );
}

class RDGClobberTest : public RDGNullDeviceTest
{
protected:
    [[nodiscard]] const RDGPassNode& newestPass() const noexcept
    {
        const RDGPassNode* const result =
            m_builder.getPassNode(RDGPassHandle::make(m_builder.getPassCount() - 1u, m_builder.getGraphEpoch()));
        EXPECT_NE(result, nullptr);
        return *result;
    }
};

class RDGClobberVulkanTest : public RDGVulkanDeviceTest
{};

}   // namespace

TEST(RDGClobberValueTest, CVarDrivesTheQuery)
{
    EXPECT_FALSE(isClobberResourcesEnabled());
    {
        const ScopedConsoleVariable clobber("r.RDG.ClobberResources", "1");
        ASSERT_TRUE(clobber.isValid());
        EXPECT_TRUE(isClobberResourcesEnabled());
    }
    EXPECT_FALSE(isClobberResourcesEnabled());
}

TEST(RDGClobberValueTest, FloatValueIsQuietNaNOnEveryChannel)
{
    const gp::math::Vector4<gp::Float32> value = getClobberFloatValue();

    // NaN is the only value unequal to itself.
    EXPECT_NE(value.x, value.x);
    EXPECT_NE(value.y, value.y);
    EXPECT_NE(value.z, value.z);
    EXPECT_NE(value.w, value.w);
    EXPECT_EQ(kClobberUIntValue, 0xDEADBEEFu);
}

TEST_F(RDGClobberTest, TextureGetsOneClearPerMip)
{
    const RDGTextureHandle texture = m_builder.createTexture(
        "Color", makeTextureDesc(rhi::PixelFormat::R16G16B16A16_Float, TextureCreateFlags::UAV, 3u)
    );
    const gp::UInt32 passCountBefore = m_builder.getPassCount();

    ASSERT_EQ(addClobberPasses(m_builder, texture), 3u);

    ASSERT_EQ(m_builder.getPassCount(), passCountBefore + 3u);
    for (gp::UInt32 mip = 0u; mip < 3u; ++mip)
    {
        const RDGPassNode* const pass =
            m_builder.getPassNode(RDGPassHandle::make(passCountBefore + mip, m_builder.getGraphEpoch()));
        ASSERT_NE(pass, nullptr);
        ASSERT_EQ(pass->writes.size(), 1u);
        EXPECT_EQ(pass->writes[0].resourceKind, RDGResourceKind::Texture);
        EXPECT_EQ(pass->writes[0].resourceIndex, texture.getIndex());
        EXPECT_EQ(pass->writes[0].subresource.mipIndex, mip);
        EXPECT_EQ(pass->writes[0].access, ResourceAccess::UAVCompute);
    }
}

TEST_F(RDGClobberTest, IntegerTextureIsClobbered)
{
    const RDGTextureHandle texture =
        m_builder.createTexture("Ids", makeTextureDesc(rhi::PixelFormat::R32_UInt, TextureCreateFlags::UAV));

    ASSERT_EQ(addClobberPasses(m_builder, texture), 1u);
    EXPECT_EQ(newestPass().writes[0].resourceIndex, texture.getIndex());
}

TEST_F(RDGClobberTest, TexturesWithoutUavUsageOrWithMsaaAreSkipped)
{
    const RDGTextureHandle renderTarget = m_builder.createTexture(
        "RenderTarget", makeTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm, TextureCreateFlags::RenderTargetable)
    );
    rhi::resource::TextureDesc msaaDesc = makeTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm, TextureCreateFlags::UAV);
    msaaDesc.numSamples = 4u;
    const RDGTextureHandle msaa = m_builder.createTexture("Msaa", msaaDesc);
    const gp::UInt32 passCountBefore = m_builder.getPassCount();

    EXPECT_EQ(addClobberPasses(m_builder, renderTarget), 0u);
    EXPECT_EQ(addClobberPasses(m_builder, msaa), 0u);
    EXPECT_EQ(m_builder.getPassCount(), passCountBefore);
}

TEST_F(RDGClobberTest, UavBufferGetsOneWholeBufferClear)
{
    const RDGBufferHandle buffer =
        m_builder.createBuffer("Counters", makeBufferDesc(BufferUsageFlags::UnorderedAccess));

    ASSERT_EQ(addClobberPasses(m_builder, buffer), 1u);

    const RDGPassNode& pass = newestPass();
    ASSERT_EQ(pass.writes.size(), 1u);
    EXPECT_EQ(pass.writes[0].resourceKind, RDGResourceKind::Buffer);
    EXPECT_EQ(pass.writes[0].resourceIndex, buffer.getIndex());
    EXPECT_EQ(pass.writes[0].access, ResourceAccess::UAVCompute);
}

TEST_F(RDGClobberTest, BufferWithoutUavUsageIsSkipped)
{
    const RDGBufferHandle buffer = m_builder.createBuffer("ReadOnly", makeBufferDesc(BufferUsageFlags::ShaderResource));
    const gp::UInt32 passCountBefore = m_builder.getPassCount();

    EXPECT_EQ(addClobberPasses(m_builder, buffer), 0u);
    EXPECT_EQ(m_builder.getPassCount(), passCountBefore);
}

TEST_F(RDGClobberTest, CreationAddsClobberPassesOnlyWhenEnabled)
{
#if !GP_ENABLE_RDG_VALIDATION
    GTEST_SKIP() << "The creation hook is compiled out without GP_ENABLE_RDG_VALIDATION.";
#else
    static_cast<void>(m_builder.createBuffer("Off", makeBufferDesc(BufferUsageFlags::UnorderedAccess)));
    EXPECT_EQ(m_builder.getPassCount(), 0u);

    const ScopedConsoleVariable clobber("r.RDG.ClobberResources", "1");
    const RDGBufferHandle buffer = m_builder.createBuffer("On", makeBufferDesc(BufferUsageFlags::UnorderedAccess));
    ASSERT_EQ(m_builder.getPassCount(), 1u);
    EXPECT_EQ(newestPass().writes[0].resourceIndex, buffer.getIndex());

    const RDGTextureHandle texture =
        m_builder.createTexture("Color", makeTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm, TextureCreateFlags::UAV));
    ASSERT_EQ(m_builder.getPassCount(), 2u);
    EXPECT_EQ(newestPass().writes[0].resourceIndex, texture.getIndex());
#endif
}

TEST_F(RDGClobberTest, CreationInsideASetupCallbackIsNotClobbered)
{
    const ScopedConsoleVariable clobber("r.RDG.ClobberResources", "1");
    RDGBuilder* const builder = &m_builder;

    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "CreatesInSetup",
        RDGPassFlags::Compute,
        [builder](RDGPassBuilder&, EmptyPassData&) -> void
    {
        static_cast<void>(builder->createBuffer("Inner", makeBufferDesc(BufferUsageFlags::UnorderedAccess)));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));

    EXPECT_EQ(m_builder.getPassCount(), 1u);
}

TEST_F(RDGClobberVulkanTest, TransientReadBeforeWriteSeesTheClobberValue)
{
#if !GP_ENABLE_RDG_VALIDATION
    GTEST_SKIP() << "The creation hook is compiled out without GP_ENABLE_RDG_VALIDATION.";
#else
    RDGReadbackRing<ClobberedWords> ring{};
    ASSERT_TRUE(ring.initialize(rhi::command::getImmediateCommandList(), "ClobberReadback"));
    const ScopedConsoleVariable clobber("r.RDG.ClobberResources", "1");

    // Nothing writes `Uninitialized`: the readback is its first reader.
    const RDGBufferHandle buffer =
        m_builder.createBuffer("Uninitialized", makeBufferDesc(BufferUsageFlags::UnorderedAccess));
    ASSERT_TRUE(ring.enqueue(m_builder, buffer).isValid());
    ASSERT_TRUE(executeGraph());

    ClobberedWords readback{};
    ASSERT_TRUE(ring.tryRead(RDGReadbackBufferRing::kReadLatencyFrames, readback));
    for (gp::UInt32 i = 0u; i < kWordCount; ++i)
    {
        ASSERT_EQ(readback.words[i], kClobberUIntValue) << "word " << i;
    }
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
#endif
}

}   // namespace gp::rdg::tests
