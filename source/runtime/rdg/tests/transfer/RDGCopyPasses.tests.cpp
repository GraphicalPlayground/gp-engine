// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "transfer/RDGCopyPasses.hpp"
#include "../support/RDGDeviceTestFixture.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ResourceTypes.hpp"
#include "maths/color/Color.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "transfer/RDGClearPasses.hpp"

namespace gp::rdg::tests
{

namespace
{

using rhi::resource::BufferUsageFlags;
using rhi::sync::ResourceAccess;

constexpr gp::UInt32 kSourceWords = 64u;
constexpr gp::Int32 kExtent = 16;

[[nodiscard]] rhi::resource::BufferDesc makeBufferDesc(const gp::UInt32 numBytes) noexcept
{
    return rhi::resource::BufferCreateDesc::create("CopyBuffer", numBytes, 4u, BufferUsageFlags::StructuredBuffer);
}

[[nodiscard]] rhi::resource::TextureDesc makeTextureDesc() noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("CopyTexture", kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
        .setFlags(rhi::resource::TextureCreateFlags::UAV | rhi::resource::TextureCreateFlags::ShaderResource);
}

/// @brief Base fixture of both backends: a CPU-filled source buffer whose word `i` holds `i`.
template <typename InDeviceTest>
class RDGCopyPassesTestBase : public InDeviceTest
{
protected:
    rhi::resource::BufferRef m_source{};
    rhi::resource::BufferRef m_dest{};

    virtual void TearDown() override
    {
        // The buffers must die before the base tear-down shuts the RHI down.
        m_source.reset();
        m_dest.reset();
        InDeviceTest::TearDown();
    }

    /// @brief Creates the source (words `0..63`) and a zeroed `destBytes` destination, and imports both.
    void importBuffers(const gp::UInt32 destBytes, RDGBufferHandle& outSource, RDGBufferHandle& outDest) noexcept
    {
        gp::UInt32 words[kSourceWords]{};
        for (gp::UInt32 i = 0u; i < kSourceWords; ++i)
        {
            words[i] = i;
        }
        const gp::UInt32 zeros[kSourceWords]{};
        m_source = this->createFilledBuffer("CopySource", words, sizeof(words));
        m_dest = this->createFilledBuffer("CopyDest", zeros, destBytes);
        ASSERT_TRUE(m_source.isValid());
        ASSERT_TRUE(m_dest.isValid());
        outSource = this->m_builder.importExternalBuffer("CopySource", m_source.get(), ResourceAccess::CopySrc);
        outDest = this->m_builder.importExternalBuffer("CopyDest", m_dest.get(), ResourceAccess::CopySrc);
    }

    /// @brief Reads `numWords` words of the destination buffer back to the CPU.
    void readDest(const gp::UInt32 numWords, gp::UInt32* const outWords) noexcept
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        const void* const mapped =
            cmdList.lockBuffer(m_dest.get(), 0u, numWords * 4u, rhi::resource::ResourceLockMode::ReadOnly);
        ASSERT_NE(mapped, nullptr);
        gp::memory::copyMemory(outWords, mapped, numWords * 4u);
        cmdList.unlockBuffer(m_dest.get());
    }
};

using RDGCopyPassesNullTest = RDGCopyPassesTestBase<RDGNullDeviceTest>;
using RDGCopyPassesVulkanTest = RDGCopyPassesTestBase<RDGVulkanDeviceTest>;

}   // namespace

TEST_F(RDGCopyPassesNullTest, BufferRegionCopyReadsSourceAndWritesDest)
{
    const RDGBufferHandle source = m_builder.createBuffer("Source", makeBufferDesc(256u));
    const RDGBufferHandle dest = m_builder.createBuffer("Dest", makeBufferDesc(64u));

    const RDGPassHandle pass = addCopyBufferPass(m_builder, source, 16u, dest, 8u, 32u);

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, gp::Name("CopyBuffer"));
    EXPECT_EQ(node->flags, RDGPassFlags::Copy);
    EXPECT_FALSE(node->hasValidationError);
    ASSERT_EQ(node->reads.size(), 1u);
    EXPECT_EQ(node->reads[0].resourceKind, RDGResourceKind::Buffer);
    EXPECT_EQ(node->reads[0].resourceIndex, source.getIndex());
    EXPECT_EQ(node->reads[0].access, ResourceAccess::CopySrc);
    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(node->writes[0].resourceIndex, dest.getIndex());
    EXPECT_EQ(node->writes[0].access, ResourceAccess::CopyDest);
}

TEST_F(RDGCopyPassesNullTest, BufferRegionCopyRejectsOutOfRangeAndEmptyRegions)
{
    const RDGBufferHandle source = m_builder.createBuffer("Source", makeBufferDesc(256u));
    const RDGBufferHandle dest = m_builder.createBuffer("Dest", makeBufferDesc(64u));
    const gp::UInt32 passCount = m_builder.getPassCount();

    EXPECT_TRUE(addCopyBufferPass(m_builder, source, 192u, dest, 0u, 64u).isValid());   // both ranges end exactly
    EXPECT_FALSE(addCopyBufferPass(m_builder, source, 0u, dest, 0u, 0u).isValid());
    EXPECT_FALSE(addCopyBufferPass(m_builder, source, 0u, dest, 0u, 65u).isValid());
    EXPECT_FALSE(addCopyBufferPass(m_builder, source, 0u, dest, 4u, 64u).isValid());
    EXPECT_FALSE(addCopyBufferPass(m_builder, source, 196u, dest, 0u, 64u).isValid());
    EXPECT_FALSE(addCopyBufferPass(m_builder, source, 512u, dest, 0u, 4u).isValid());
    EXPECT_FALSE(addCopyBufferPass(m_builder, source, 0xFFFFFFFFFFFFFFF0ULL, dest, 0u, 32u).isValid());
    EXPECT_EQ(m_builder.getPassCount(), passCount + 1u);
}

TEST_F(RDGCopyPassesNullTest, StaleHandlesAddNoCopyPass)
{
    ScopedCheckCapture capture;
    const RDGBufferHandle buffer = m_builder.createBuffer("Buffer", makeBufferDesc(64u));
    const RDGTextureHandle texture = m_builder.createTexture("Texture", makeTextureDesc());
    const gp::UInt32 passCount = m_builder.getPassCount();

    EXPECT_FALSE(addCopyBufferPass(m_builder, RDGBufferHandle::invalid(), buffer).isValid());
    EXPECT_FALSE(addCopyBufferPass(m_builder, buffer, RDGBufferHandle::invalid()).isValid());
    EXPECT_FALSE(addCopyBufferPass(m_builder, RDGBufferHandle::invalid(), 0u, buffer, 0u, 4u).isValid());
    EXPECT_FALSE(addCopyTexturePass(m_builder, RDGTextureHandle::invalid(), texture).isValid());
    EXPECT_FALSE(addCopyTexturePass(m_builder, texture, RDGTextureHandle::invalid()).isValid());
    EXPECT_EQ(m_builder.getPassCount(), passCount);
}

TEST_F(RDGCopyPassesNullTest, CopyingABufferOntoItselfIsRejectedByThePassBuilder)
{
    ScopedCheckCapture capture;
    const RDGBufferHandle buffer = m_builder.createBuffer("Buffer", makeBufferDesc(64u));

    const RDGPassHandle pass = addCopyBufferPass(m_builder, buffer, 0u, buffer, 32u, 32u);

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_TRUE(node->hasValidationError);
    EXPECT_GT(ScopedCheckCapture::s_hitCount, 0u);
}

TEST_F(RDGCopyPassesNullTest, TextureCopyReadsSourceAndWritesDestOverWholeTextures)
{
    const RDGTextureHandle source = m_builder.createTexture("Source", makeTextureDesc());
    const RDGTextureHandle dest = m_builder.createTexture("Dest", makeTextureDesc());

    const RDGPassHandle pass = addCopyTexturePass(m_builder, source, dest);

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, gp::Name("CopyTexture"));
    EXPECT_EQ(node->flags, RDGPassFlags::Copy);
    ASSERT_EQ(node->reads.size(), 1u);
    EXPECT_EQ(node->reads[0].resourceKind, RDGResourceKind::Texture);
    EXPECT_EQ(node->reads[0].resourceIndex, source.getIndex());
    EXPECT_EQ(node->reads[0].access, ResourceAccess::CopySrc);
    EXPECT_EQ(node->reads[0].subresource.mipIndex, rhi::sync::SubresourceRange::kAllSubresources);
    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(node->writes[0].resourceIndex, dest.getIndex());
    EXPECT_EQ(node->writes[0].access, ResourceAccess::CopyDest);
}

TEST_F(RDGCopyPassesNullTest, RecordsBufferAndTextureCopiesWithoutValidationErrors)
{
    RDGBufferHandle source{};
    RDGBufferHandle dest{};
    importBuffers(64u, source, dest);
    const RDGTextureHandle textureSource = m_builder.createTexture("TextureSource", makeTextureDesc());
    const RDGTextureHandle textureDest = m_builder.createTexture("TextureDest", makeTextureDesc());
    RDGPooledTextureHandle extracted{};
    m_builder.queueTextureExtraction(textureDest, &extracted);

    ASSERT_TRUE(addCopyBufferPass(m_builder, source, dest).isValid());
    ASSERT_TRUE(addClearUavPass(m_builder, textureSource, gp::math::Vector4<gp::Float32>(1.0f)).isValid());
    ASSERT_TRUE(addCopyTexturePass(m_builder, textureSource, textureDest).isValid());

    ASSERT_TRUE(executeGraph());
    EXPECT_EQ(m_builder.getCompiledGraph().livePassCount, 3u);
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGCopyPassesVulkanTest, WholeBufferCopyMovesTheSmallerSize)
{
    RDGBufferHandle source{};
    RDGBufferHandle dest{};
    importBuffers(16u, source, dest);

    ASSERT_TRUE(addCopyBufferPass(m_builder, source, dest).isValid());
    ASSERT_TRUE(executeGraph());

    gp::UInt32 words[4]{};
    readDest(4u, words);
    for (gp::UInt32 i = 0u; i < 4u; ++i)
    {
        EXPECT_EQ(words[i], i);
    }
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

TEST_F(RDGCopyPassesVulkanTest, RegionCopiesLandAtTheirOffsets)
{
    RDGBufferHandle source{};
    RDGBufferHandle dest{};
    importBuffers(16u, source, dest);

    // Two regions into one destination, ordered by the graph's write-after-write edge.
    ASSERT_TRUE(addCopyBufferPass(m_builder, source, 40u * 4u, dest, 0u, 8u).isValid());
    ASSERT_TRUE(addCopyBufferPass(m_builder, source, 7u * 4u, dest, 8u, 8u).isValid());
    ASSERT_TRUE(executeGraph());

    gp::UInt32 words[4]{};
    readDest(4u, words);
    EXPECT_EQ(words[0], 40u);
    EXPECT_EQ(words[1], 41u);
    EXPECT_EQ(words[2], 7u);
    EXPECT_EQ(words[3], 8u);
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

TEST_F(RDGCopyPassesVulkanTest, TextureCopyCarriesTexels)
{
    rhi::resource::TextureCreateDesc readbackDesc =
        rhi::resource::TextureCreateDesc::create2D("CopyReadback", kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource);
    readbackDesc.initialState = ResourceAccess::CopySrc;
    rhi::resource::TextureRef readback = rhi::command::getImmediateCommandList().createTexture(readbackDesc);
    ASSERT_TRUE(readback.isValid());
    const RDGTextureHandle source = m_builder.createTexture("Source", makeTextureDesc());
    const RDGTextureHandle middle = m_builder.createTexture("Middle", makeTextureDesc());
    const RDGTextureHandle readbackTarget = m_builder.importExternalTexture(
        "CopyReadback", readback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc
    );

    ASSERT_TRUE(addClearUavPass(m_builder, source, gp::math::Vector4<gp::Float32>(0.0f, 0.0f, 1.0f, 1.0f)).isValid());
    ASSERT_TRUE(addCopyTexturePass(m_builder, source, middle).isValid());
    ASSERT_TRUE(addCopyTexturePass(m_builder, middle, readbackTarget).isValid());
    ASSERT_TRUE(executeGraph());

    gp::Vector<gp::math::Color> pixels{};
    rhi::command::getImmediateCommandList().readSurfaceData(
        readback.get(), rhi::resource::IntRect({ 0, 0 }, { kExtent, kExtent }), pixels
    );
    ASSERT_EQ(pixels.size(), static_cast<gp::USize>(kExtent * kExtent));
    for (const gp::math::Color& pixel: pixels)
    {
        ASSERT_TRUE(pixel.r == 0u && pixel.g == 0u && pixel.b == 255u && pixel.a == 255u);
    }
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

}   // namespace gp::rdg::tests
