// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "transfer/RDGClearPasses.hpp"
#include "../support/RDGDeviceTestFixture.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "core/ResourceTypes.hpp"
#include "maths/color/Color.hpp"
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "transfer/RDGCopyPasses.hpp"
#include "transfer/RDGReadbackRing.hpp"
#include "views/ViewDesc.hpp"

namespace gp::rdg::tests
{

namespace
{

using rhi::resource::BufferUsageFlags;
using rhi::sync::ResourceAccess;

constexpr gp::UInt32 kWordCount = 64u;
constexpr gp::Int32 kExtent = 16;

/// @brief One readback slot holding every word of the cleared test buffer.
struct ClearedWords
{
    gp::UInt32 words[kWordCount];
};

[[nodiscard]] rhi::resource::BufferDesc makeUavBufferDesc(const BufferUsageFlags layoutUsage) noexcept
{
    return rhi::resource::BufferCreateDesc::create(
        "ClearTarget", kWordCount * 4u, 4u, layoutUsage | BufferUsageFlags::UnorderedAccess
    );
}

[[nodiscard]] rhi::resource::TextureDesc
    makeUavTextureDesc(const rhi::PixelFormat format, const gp::UInt8 numMips = 1u) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("ClearTexture", kExtent, kExtent, format)
        .setNumMips(numMips)
        .setFlags(rhi::resource::TextureCreateFlags::UAV | rhi::resource::TextureCreateFlags::ShaderResource);
}

class RDGClearPassesNullTest : public RDGNullDeviceTest
{
protected:
    /// @brief Returns the view the last clear call created (always the newest view of the graph).
    [[nodiscard]] const RDGViewNode* getNewestView() const noexcept
    {
        return m_builder.getViewNode(RDGUAVHandle::make(m_builder.getViewCount() - 1u, m_builder.getGraphEpoch()));
    }

    /// @brief Creates a live RHI buffer the graph imports, so writes to it are culling roots.
    [[nodiscard]] RDGBufferHandle importUavBuffer(rhi::resource::BufferRef& outBuffer) noexcept
    {
        outBuffer = rhi::command::getImmediateCommandList().createBuffer(
            rhi::resource::BufferCreateDesc::create(
                "ClearTarget",
                kWordCount * 4u,
                4u,
                BufferUsageFlags::StructuredBuffer | BufferUsageFlags::UnorderedAccess
            )
                .setInitialState(ResourceAccess::UAVCompute)
        );
        return m_builder.importExternalBuffer("ClearTarget", outBuffer.get(), ResourceAccess::UAVCompute);
    }
};

class RDGClearPassesVulkanTest : public RDGVulkanDeviceTest
{};

}   // namespace

TEST_F(RDGClearPassesNullTest, BufferClearWritesTheWholeBufferAsUavCompute)
{
    const RDGBufferHandle buffer =
        m_builder.createBuffer("Counters", makeUavBufferDesc(BufferUsageFlags::StructuredBuffer));

    const RDGPassHandle pass = addClearUavPass(m_builder, buffer, 7u);

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, gp::Name("ClearBufferUAV"));
    EXPECT_EQ(node->flags, RDGPassFlags::Compute);
    EXPECT_FALSE(node->hasValidationError);
    EXPECT_EQ(node->reads.size(), 0u);
    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(node->writes[0].resourceKind, RDGResourceKind::Buffer);
    EXPECT_EQ(node->writes[0].resourceIndex, buffer.getIndex());
    EXPECT_EQ(node->writes[0].access, ResourceAccess::UAVCompute);
}

TEST_F(RDGClearPassesNullTest, BufferViewTypeFollowsTheBufferLayout)
{
    const RDGBufferHandle structured =
        m_builder.createBuffer("Structured", makeUavBufferDesc(BufferUsageFlags::StructuredBuffer));
    ASSERT_TRUE(addClearUavPass(m_builder, structured, 0u).isValid());
    const RDGViewNode* view = getNewestView();
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->parentKind, RDGResourceKind::Buffer);
    EXPECT_EQ(view->parentIndex, structured.getIndex());
    EXPECT_EQ(view->desc.buffer.uav.bufferType, rhi::view::BufferViewType::Structured);
    EXPECT_EQ(view->desc.buffer.uav.range.stride, 4u);

    const RDGBufferHandle raw = m_builder.createBuffer("Raw", makeUavBufferDesc(BufferUsageFlags::ByteAddressBuffer));
    ASSERT_TRUE(addClearUavPass(m_builder, raw, 0u).isValid());
    view = getNewestView();
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->desc.buffer.uav.bufferType, rhi::view::BufferViewType::Raw);

    const RDGBufferHandle typed = m_builder.createBuffer("Typed", makeUavBufferDesc(BufferUsageFlags::None));
    ASSERT_TRUE(addClearUavPass(m_builder, typed, 0u).isValid());
    view = getNewestView();
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->desc.buffer.uav.bufferType, rhi::view::BufferViewType::Typed);
    EXPECT_EQ(view->desc.buffer.uav.format, rhi::PixelFormat::R32_UInt);
}

TEST_F(RDGClearPassesNullTest, UIntTextureClearWritesOneMipOfEverySlice)
{
    const RDGTextureHandle texture = m_builder.createTexture("Ids", makeUavTextureDesc(rhi::PixelFormat::R32_UInt, 3u));

    const RDGPassHandle pass = addClearUavPass(m_builder, texture, rhi::resource::UIntVector4(9u), 2u);

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, gp::Name("ClearTextureUAV"));
    EXPECT_EQ(node->flags, RDGPassFlags::Compute);
    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(node->writes[0].resourceKind, RDGResourceKind::Texture);
    EXPECT_EQ(node->writes[0].access, ResourceAccess::UAVCompute);
    EXPECT_EQ(node->writes[0].subresource.mipIndex, 2u);
    EXPECT_EQ(node->writes[0].subresource.arraySlice, rhi::sync::SubresourceRange::kAllSubresources);
    const RDGViewNode* const view = getNewestView();
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->parentKind, RDGResourceKind::Texture);
    EXPECT_EQ(view->desc.texture.uav.mipRange.first, 2u);
    EXPECT_EQ(view->desc.texture.uav.dimension, rhi::view::TextureViewDimension::Texture2D);
}

TEST_F(RDGClearPassesNullTest, FloatTextureClearWritesTheRequestedMip)
{
    const RDGTextureHandle texture =
        m_builder.createTexture("Color", makeUavTextureDesc(rhi::PixelFormat::R16G16B16A16_Float, 2u));

    const RDGPassHandle pass =
        addClearUavPass(m_builder, texture, gp::math::Vector4<gp::Float32>(0.25f, 0.5f, 0.75f, 1.0f), 1u);

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->flags, RDGPassFlags::Compute);
    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(node->writes[0].subresource.mipIndex, 1u);
    const RDGViewNode* const view = getNewestView();
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->desc.texture.uav.mipRange.first, 1u);
}

TEST_F(RDGClearPassesNullTest, ExtraFlagsAreAddedToCompute)
{
    const RDGBufferHandle buffer =
        m_builder.createBuffer("Counters", makeUavBufferDesc(BufferUsageFlags::StructuredBuffer));
    const RDGTextureHandle ids = m_builder.createTexture("Ids", makeUavTextureDesc(rhi::PixelFormat::R32_UInt));
    const RDGTextureHandle color =
        m_builder.createTexture("Color", makeUavTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm));
    constexpr RDGPassFlags kAsync = RDGPassFlags::Compute | RDGPassFlags::AsyncCompute;

    const RDGPassNode* node = m_builder.getPassNode(addClearUavPass(m_builder, buffer, 0u, RDGPassFlags::AsyncCompute));
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->flags, kAsync);
    node = m_builder.getPassNode(
        addClearUavPass(m_builder, ids, rhi::resource::UIntVector4(0u), 0u, RDGPassFlags::AsyncCompute)
    );
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->flags, kAsync);
    node = m_builder.getPassNode(
        addClearUavPass(m_builder, color, gp::math::Vector4<gp::Float32>(0.0f), 0u, RDGPassFlags::NeverCull)
    );
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->flags, RDGPassFlags::Compute | RDGPassFlags::NeverCull);
}

TEST_F(RDGClearPassesNullTest, OutOfRangeMipAddsNoPassAndNoView)
{
    const RDGTextureHandle texture = m_builder.createTexture("Color", makeUavTextureDesc(rhi::PixelFormat::R32_UInt));
    const gp::UInt32 passCount = m_builder.getPassCount();
    const gp::UInt32 viewCount = m_builder.getViewCount();

    EXPECT_FALSE(addClearUavPass(m_builder, texture, rhi::resource::UIntVector4(0u), 1u).isValid());
    EXPECT_FALSE(addClearUavPass(m_builder, texture, gp::math::Vector4<gp::Float32>(0.0f), 1u).isValid());
    EXPECT_EQ(m_builder.getPassCount(), passCount);
    EXPECT_EQ(m_builder.getViewCount(), viewCount);
}

TEST_F(RDGClearPassesNullTest, StaleHandlesAddNoPass)
{
    ScopedCheckCapture capture;
    const gp::UInt32 passCount = m_builder.getPassCount();

    EXPECT_FALSE(addClearUavPass(m_builder, RDGBufferHandle::invalid(), 0u).isValid());
    EXPECT_FALSE(addClearUavPass(m_builder, RDGTextureHandle::invalid(), rhi::resource::UIntVector4(0u)).isValid());
    EXPECT_FALSE(
        addClearUavPass(m_builder, RDGTextureHandle::invalid(), gp::math::Vector4<gp::Float32>(0.0f)).isValid()
    );
    EXPECT_EQ(m_builder.getPassCount(), passCount);
}

TEST_F(RDGClearPassesNullTest, RecordsBufferAndTextureClearsWithoutValidationErrors)
{
    rhi::resource::BufferRef physicalBuffer{};
    const RDGBufferHandle buffer = importUavBuffer(physicalBuffer);
    ASSERT_TRUE(buffer.isValid());
    const RDGTextureHandle texture =
        m_builder.createTexture("Color", makeUavTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm));
    RDGPooledTextureHandle extracted{};
    m_builder.queueTextureExtraction(texture, &extracted, ResourceAccess::SRVCompute);

    ASSERT_TRUE(addClearUavPass(m_builder, buffer, 0xABCDu).isValid());
    ASSERT_TRUE(addClearUavPass(m_builder, texture, gp::math::Vector4<gp::Float32>(1.0f)).isValid());

    ASSERT_TRUE(executeGraph());
    EXPECT_EQ(m_builder.getCompiledGraph().livePassCount, 2u);
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGClearPassesVulkanTest, ClearedBufferReadsBackTheValue)
{
    RDGReadbackRing<ClearedWords> ring{};
    ASSERT_TRUE(ring.initialize(rhi::command::getImmediateCommandList(), "ClearReadback"));
    const RDGBufferHandle buffer =
        m_builder.createBuffer("Counters", makeUavBufferDesc(BufferUsageFlags::StructuredBuffer));

    ASSERT_TRUE(addClearUavPass(m_builder, buffer, 0xDEADBEEFu).isValid());
    ASSERT_TRUE(ring.enqueue(m_builder, buffer).isValid());
    ASSERT_TRUE(executeGraph());

    ClearedWords readback{};
    ASSERT_TRUE(ring.tryRead(RDGReadbackBufferRing::kReadLatencyFrames, readback));
    for (gp::UInt32 i = 0u; i < kWordCount; ++i)
    {
        ASSERT_EQ(readback.words[i], 0xDEADBEEFu) << "word " << i;
    }
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

TEST_F(RDGClearPassesVulkanTest, ClearedTextureReadsBackTheValue)
{
    rhi::resource::TextureCreateDesc readbackDesc =
        rhi::resource::TextureCreateDesc::create2D("ClearReadback", kExtent, kExtent, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource);
    readbackDesc.initialState = ResourceAccess::CopySrc;
    rhi::resource::TextureRef readback = rhi::command::getImmediateCommandList().createTexture(readbackDesc);
    ASSERT_TRUE(readback.isValid());
    const RDGTextureHandle texture =
        m_builder.createTexture("Color", makeUavTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm));
    const RDGTextureHandle readbackTarget = m_builder.importExternalTexture(
        "ClearReadback", readback.get(), ResourceAccess::CopySrc, ResourceAccess::CopySrc
    );

    ASSERT_TRUE(addClearUavPass(m_builder, texture, gp::math::Vector4<gp::Float32>(0.0f, 1.0f, 0.0f, 1.0f)).isValid());
    ASSERT_TRUE(addCopyTexturePass(m_builder, texture, readbackTarget).isValid());
    ASSERT_TRUE(executeGraph());

    gp::Vector<gp::math::Color> pixels{};
    rhi::command::getImmediateCommandList().readSurfaceData(
        readback.get(), rhi::resource::IntRect({ 0, 0 }, { kExtent, kExtent }), pixels
    );
    ASSERT_EQ(pixels.size(), static_cast<gp::USize>(kExtent * kExtent));
    for (const gp::math::Color& pixel: pixels)
    {
        ASSERT_TRUE(pixel.r == 0u && pixel.g == 255u && pixel.b == 0u && pixel.a == 255u);
    }
    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

TEST_F(RDGClearPassesVulkanTest, UIntTextureClearRecordsWithoutErrors)
{
    const RDGTextureHandle texture = m_builder.createTexture("Ids", makeUavTextureDesc(rhi::PixelFormat::R32_UInt));
    RDGPooledTextureHandle extracted{};
    m_builder.queueTextureExtraction(texture, &extracted, ResourceAccess::SRVCompute);

    ASSERT_TRUE(addClearUavPass(m_builder, texture, rhi::resource::UIntVector4(42u)).isValid());
    ASSERT_TRUE(executeGraph());

    EXPECT_EQ(getReportedErrorCount(), 0u) << m_vulkanErrors.m_lastMessage.data();
}

}   // namespace gp::rdg::tests
