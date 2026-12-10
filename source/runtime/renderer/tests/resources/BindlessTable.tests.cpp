// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/BindlessTable.hpp"
#include "../support/RendererTestRHI.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "RDGBase.hpp"
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Creates a minimal 1x1 shader-resource texture on the active RHI.
[[nodiscard]] rhi::resource::TextureRef createDummyTexture(const char* const name) noexcept
{
    return rhi::command::getImmediateCommandList().createTexture(
        rhi::resource::TextureCreateDesc::create2D(name, 1, 1, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::SRVGraphics)
    );
}

/// @brief Null RHI behind `ValidationRHI`; textures are destroyed before the RHI shuts down.
class BindlessTableTest : public ::testing::Test
{
protected:
    virtual void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
    }

    ValidationRHIScope m_rhi{};
};

}   // namespace

TEST_F(BindlessTableTest, RegistersTexturesAndResolvesFallbacksOnNullRHI)
{
    {
        BindlessTable table{};
        const UInt64 initialRevision = table.getRevision();

        const rhi::resource::TextureRef whiteTex = createDummyTexture("White");
        const rhi::resource::TextureRef blackTex = createDummyTexture("Black");
        const rhi::resource::TextureRef normalTex = createDummyTexture("Normal");
        const rhi::resource::TextureRef albedoTex = createDummyTexture("Albedo");
        ASSERT_TRUE(whiteTex.isValid() && blackTex.isValid() && normalTex.isValid() && albedoTex.isValid());

        const TextureHandle whiteHandle{ 0u, 1u };
        const TextureHandle blackHandle{ 1u, 1u };
        const TextureHandle normalHandle{ 2u, 1u };
        const TextureHandle albedoHandle{ 3u, 1u };

        const UInt32 whiteIdx = table.registerTexture(whiteHandle, whiteTex.get());
        const UInt32 blackIdx = table.registerTexture(blackHandle, blackTex.get());
        const UInt32 normalIdx = table.registerTexture(normalHandle, normalTex.get());
        const UInt32 albedoIdx = table.registerTexture(albedoHandle, albedoTex.get());

        EXPECT_NE(whiteIdx, kInvalidBindlessIndex);
        EXPECT_NE(blackIdx, kInvalidBindlessIndex);
        EXPECT_NE(normalIdx, kInvalidBindlessIndex);
        EXPECT_NE(albedoIdx, kInvalidBindlessIndex);
        EXPECT_NE(whiteIdx, blackIdx);
        EXPECT_NE(whiteIdx, normalIdx);
        EXPECT_NE(albedoIdx, whiteIdx);

        table.setFallbackTexture(FallbackTexture::White, whiteHandle);
        table.setFallbackTexture(FallbackTexture::Black, blackHandle);
        table.setFallbackTexture(FallbackTexture::FlatNormal, normalHandle);

        EXPECT_EQ(table.getRegisteredTextureCount(), 4u);
        EXPECT_GT(table.getRevision(), initialRevision);
        EXPECT_TRUE(table.isRegistered(albedoHandle));
        EXPECT_EQ(table.getTextureIndex(albedoHandle, FallbackTexture::White), albedoIdx);

        // Invalid, unregistered, and stale-generation handles resolve to the requested fallback.
        EXPECT_EQ(table.getTextureIndex(TextureHandle::invalid(), FallbackTexture::White), whiteIdx);
        EXPECT_EQ(table.getTextureIndex(TextureHandle::invalid(), FallbackTexture::Black), blackIdx);
        EXPECT_EQ(table.getTextureIndex(TextureHandle::invalid(), FallbackTexture::FlatNormal), normalIdx);
        EXPECT_EQ(table.getTextureIndex(TextureHandle{ 3u, 3u }, FallbackTexture::FlatNormal), normalIdx);
        EXPECT_EQ(table.getTextureIndex(TextureHandle{ 99u, 1u }, FallbackTexture::Black), blackIdx);
        EXPECT_FALSE(table.isRegistered(TextureHandle{ 3u, 3u }));
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(BindlessTableTest, UnregisterAndDeferredSyntheticSlotRecycling)
{
    {
        BindlessTable table{};
        const rhi::resource::TextureRef fallbackTex = createDummyTexture("FallbackWhite");
        const rhi::resource::TextureRef texA = createDummyTexture("TexA");
        const rhi::resource::TextureRef texB = createDummyTexture("TexB");
        const rhi::resource::TextureRef texC = createDummyTexture("TexC");
        ASSERT_TRUE(fallbackTex.isValid() && texA.isValid() && texB.isValid() && texC.isValid());

        const TextureHandle fallbackHandle{ 0u, 1u };
        const UInt32 fallbackIdx = table.registerTexture(fallbackHandle, fallbackTex.get());
        table.setFallbackTexture(FallbackTexture::White, fallbackHandle);

        const TextureHandle handleA{ 1u, 1u };
        const UInt32 idxA = table.registerTexture(handleA, texA.get());
        const UInt64 revBeforeUnregister = table.getRevision();

        table.unregisterTexture(handleA);
        EXPECT_FALSE(table.isRegistered(handleA));
        EXPECT_EQ(table.getTextureIndex(handleA, FallbackTexture::White), fallbackIdx);
        EXPECT_EQ(table.getRegisteredTextureCount(), 1u);
        EXPECT_EQ(table.getPendingSlotReleaseCount(), 1u);
        EXPECT_GT(table.getRevision(), revBeforeUnregister);

        // Before `kMaxFramesInFlight` frames elapse, the freed slot is NOT recycled.
        for (UInt32 f = 0u; f < rdg::kMaxFramesInFlight - 1u; ++f)
        {
            table.advanceFrame();
        }
        EXPECT_EQ(table.getPendingSlotReleaseCount(), 1u);
        const TextureHandle handleB{ 2u, 1u };
        const UInt32 idxB = table.registerTexture(handleB, texB.get());
        EXPECT_NE(idxB, idxA);

        // Once the retirement frame arrives, the synthetic slot is recycled.
        table.advanceFrame();
        EXPECT_EQ(table.getPendingSlotReleaseCount(), 0u);
        const TextureHandle handleC{ 3u, 1u };
        const UInt32 idxC = table.registerTexture(handleC, texC.get());
        EXPECT_EQ(idxC, idxA);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(BindlessTableTest, RejectsInvalidInputsAndHandlesNullSampler)
{
    BindlessTable table{};
    EXPECT_EQ(table.registerTexture(TextureHandle::invalid(), nullptr), kInvalidBindlessIndex);
    EXPECT_EQ(table.registerTexture(TextureHandle{ 0u, 1u }, nullptr), kInvalidBindlessIndex);
    EXPECT_EQ(BindlessTable::getSamplerIndex(nullptr), kInvalidBindlessIndex);
    EXPECT_EQ(table.getRegisteredTextureCount(), 0u);
}

}   // namespace gp::renderer::tests
