// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/VisualizeTexture.hpp"
#include "../../../rdg/tests/support/RDGDeviceTestFixture.hpp"
#include "maths/vector/Vector4.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "transfer/RDGClearPasses.hpp"

namespace gp::renderer::tests
{

namespace
{

using rdg::RDGPassHandle;
using rdg::RDGTextureHandle;

/// @brief Graph-only tests on the null RHI: the capture only declares passes.
class VisualizeTextureCaptureTest : public rdg::tests::RDGNullDeviceTest
{
protected:
    /// @brief Creates a 4x4 RGBA8 texture compute passes can write.
    [[nodiscard]] RDGTextureHandle createWritableTexture(const char* const name) noexcept
    {
        return m_builder.createTexture(
            name,
            rhi::resource::TextureCreateDesc::create2D(name, 4, 4, rhi::PixelFormat::R8G8B8A8_UNorm)
                .setFlags(rhi::resource::TextureCreateFlags::UAV)
        );
    }

    /// @brief Adds one pass writing `texture`.
    void addWriter(const RDGTextureHandle texture) noexcept
    {
        ASSERT_TRUE(
            rdg::addClearUavPass(m_builder, texture, math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 0.0f)).isValid()
        );
    }

    /// @brief Returns whether the pass declared at `index` reads `texture`.
    [[nodiscard]] bool doesPassRead(const gp::UInt32 index, const RDGTextureHandle texture) const noexcept
    {
        const rdg::RDGPassNode* const node =
            m_builder.getPassNode(RDGPassHandle::make(index, m_builder.getGraphEpoch()));
        if (node == nullptr)
        {
            return false;
        }
        for (const rdg::RDGResourceAccessEdge& edge: node->reads)
        {
            if (edge.resourceKind == rdg::RDGResourceKind::Texture && edge.resourceIndex == texture.getIndex())
            {
                return true;
            }
        }
        return false;
    }
};

}   // namespace

TEST_F(VisualizeTextureCaptureTest, CapturesTheRequestedWriterVersion)
{
    VisualizeTextureCapture capture{};
    const RDGTextureHandle texture = createWritableTexture("Lit");
    const RDGTextureHandle other = createWritableTexture("Other");

    capture.begin(m_builder, gp::Name("Lit"), 2u);
    addWriter(texture);
    addWriter(other);
    EXPECT_FALSE(capture.getCapture().isValid());
    addWriter(texture);
    const gp::UInt32 copyIndex = m_builder.getPassCount() - 1u;
    addWriter(texture);
    capture.end(m_builder);

    EXPECT_EQ(capture.getWriterCount(), 3u);
    const RDGTextureHandle captured = capture.getCapture();
    const rdg::RDGTextureNode* const node = m_builder.getTextureNode(captured);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, gp::Name("VisualizeTextureCapture"));
    EXPECT_EQ(node->desc.format, rhi::PixelFormat::R8G8B8A8_UNorm);
    EXPECT_NE(
        node->desc.flags & rhi::resource::TextureCreateFlags::ShaderResource, rhi::resource::TextureCreateFlags::None
    );
    // The copy sits right after the second writer, before the third one overwrites the texture.
    EXPECT_TRUE(doesPassRead(copyIndex, texture));
    EXPECT_EQ(m_builder.getPassCount(), 5u);
}

TEST_F(VisualizeTextureCaptureTest, VersionPastTheLastWriterCapturesNothing)
{
    VisualizeTextureCapture capture{};
    const RDGTextureHandle texture = createWritableTexture("Lit");

    capture.begin(m_builder, gp::Name("Lit"), 3u);
    addWriter(texture);
    addWriter(texture);
    capture.end(m_builder);

    EXPECT_EQ(capture.getWriterCount(), 2u);
    EXPECT_FALSE(capture.getCapture().isValid());
    EXPECT_EQ(m_builder.getPassCount(), 2u);
}

TEST_F(VisualizeTextureCaptureTest, VersionZeroOrNoNameInstallsNoObserver)
{
    VisualizeTextureCapture capture{};
    const RDGTextureHandle texture = createWritableTexture("Lit");

    capture.begin(m_builder, gp::Name("Lit"), 0u);
    addWriter(texture);
    EXPECT_EQ(capture.getWriterCount(), 0u);
    capture.end(m_builder);

    capture.begin(m_builder, gp::Name{}, 1u);
    addWriter(texture);
    EXPECT_EQ(capture.getWriterCount(), 0u);
    capture.end(m_builder);
    EXPECT_FALSE(capture.getCapture().isValid());
}

TEST_F(VisualizeTextureCaptureTest, EndStopsCountingAndBeginResets)
{
    VisualizeTextureCapture capture{};
    const RDGTextureHandle texture = createWritableTexture("Lit");

    capture.begin(m_builder, gp::Name("Lit"), 1u);
    addWriter(texture);
    capture.end(m_builder);
    addWriter(texture);
    EXPECT_EQ(capture.getWriterCount(), 1u);
    EXPECT_TRUE(capture.getCapture().isValid());

    capture.begin(m_builder, gp::Name("Lit"), 5u);
    EXPECT_EQ(capture.getWriterCount(), 0u);
    EXPECT_FALSE(capture.getCapture().isValid());
    capture.end(m_builder);
}

}   // namespace gp::renderer::tests
