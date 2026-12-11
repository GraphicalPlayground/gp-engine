// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/BindlessTable.hpp"
#include "../support/RendererTestRHI.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "RDGBase.hpp"
#include "resources/Texture.hpp"          // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"
#include "views/ShaderResourceView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Creates a minimal 1x1 shader-resource texture on the active RHI and a view over all its mips.
/// @param[in] name Debug name of the texture.
/// @return The view; it keeps the texture alive.
[[nodiscard]] rhi::view::ShaderResourceViewRef createDummyView(const char* const name) noexcept
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rhi::resource::TextureRef texture = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(name, 1, 1, rhi::PixelFormat::R8G8B8A8_UNorm)
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::SRVGraphics)
    );
    if (!texture.isValid())
    {
        return rhi::view::ShaderResourceViewRef{};
    }
    return cmdList.createShaderResourceView(
        texture.get(), rhi::view::ViewDesc::createTextureSRV().setDimensionFromTexture(texture.get()).asViewDesc()
    );
}

/// @brief Null RHI behind `ValidationRHI`; views and textures are destroyed before the RHI shuts down.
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

        const rhi::view::ShaderResourceViewRef whiteView = createDummyView("White");
        const rhi::view::ShaderResourceViewRef blackView = createDummyView("Black");
        const rhi::view::ShaderResourceViewRef normalView = createDummyView("Normal");
        const rhi::view::ShaderResourceViewRef albedoView = createDummyView("Albedo");
        ASSERT_TRUE(whiteView.isValid() && blackView.isValid() && normalView.isValid() && albedoView.isValid());

        const TextureHandle whiteHandle{ 0u, 1u };
        const TextureHandle blackHandle{ 1u, 1u };
        const TextureHandle normalHandle{ 2u, 1u };
        const TextureHandle albedoHandle{ 3u, 1u };

        const UInt32 whiteIdx = table.registerTexture(whiteHandle, whiteView.get());
        const UInt32 blackIdx = table.registerTexture(blackHandle, blackView.get());
        const UInt32 normalIdx = table.registerTexture(normalHandle, normalView.get());
        const UInt32 albedoIdx = table.registerTexture(albedoHandle, albedoView.get());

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
        const rhi::view::ShaderResourceViewRef fallbackView = createDummyView("FallbackWhite");
        const rhi::view::ShaderResourceViewRef viewA = createDummyView("TexA");
        const rhi::view::ShaderResourceViewRef viewB = createDummyView("TexB");
        const rhi::view::ShaderResourceViewRef viewC = createDummyView("TexC");
        ASSERT_TRUE(fallbackView.isValid() && viewA.isValid() && viewB.isValid() && viewC.isValid());

        const TextureHandle fallbackHandle{ 0u, 1u };
        const UInt32 fallbackIdx = table.registerTexture(fallbackHandle, fallbackView.get());
        table.setFallbackTexture(FallbackTexture::White, fallbackHandle);

        const TextureHandle handleA{ 1u, 1u };
        const UInt32 idxA = table.registerTexture(handleA, viewA.get());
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
        const UInt32 idxB = table.registerTexture(handleB, viewB.get());
        EXPECT_NE(idxB, idxA);

        // Once the retirement frame arrives, the synthetic slot is recycled.
        table.advanceFrame();
        EXPECT_EQ(table.getPendingSlotReleaseCount(), 0u);
        const TextureHandle handleC{ 3u, 1u };
        const UInt32 idxC = table.registerTexture(handleC, viewC.get());
        EXPECT_EQ(idxC, idxA);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(BindlessTableTest, ReRegisteringAHandleSwapsItsViewInPlace)
{
    {
        BindlessTable table{};
        const rhi::view::ShaderResourceViewRef coarseView = createDummyView("Coarse");
        const rhi::view::ShaderResourceViewRef fineView = createDummyView("Fine");
        ASSERT_TRUE(coarseView.isValid() && fineView.isValid());

        // A streaming texture swaps its view as finer mips land: one entry, new index, old slot retired.
        const TextureHandle handle{ 0u, 1u };
        const UInt32 coarseIdx = table.registerTexture(handle, coarseView.get());
        const UInt64 revision = table.getRevision();
        const UInt32 fineIdx = table.registerTexture(handle, fineView.get());

        EXPECT_NE(fineIdx, coarseIdx);
        EXPECT_EQ(table.getTextureIndex(handle, FallbackTexture::White), fineIdx);
        EXPECT_EQ(table.getRegisteredTextureCount(), 1u);
        EXPECT_EQ(table.getPendingSlotReleaseCount(), 1u);   // Frames in flight may still read the coarse slot.
        EXPECT_GT(table.getRevision(), revision);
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
