// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../../support/DeferredFrameHarness.hpp"
#include "../../support/RendererTestRHI.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"   // IWYU pragma: keep
#include "gi/GiTypes.hpp"
#include "gi/surfacecache/SurfaceCacheAtlas.hpp"
#include "validation/ValidationRHI.hpp"   // IWYU pragma: keep
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief One box of `DeferredFrameHarness::buildReferenceScene`.
struct ReferenceBox
{
    gp::Float32 center[3];       ///< World position.
    gp::Float32 halfExtent[3];   ///< Half size.
    gp::Float32 baseColor[3];    ///< Linear base color factor.
};

constexpr ReferenceBox kReferenceBoxes[] = {
    { { 0.0f, -0.1f, 0.0f }, { 4.0f, 0.1f, 4.0f },   { 0.7f, 0.7f, 0.7f } },
    { { -1.4f, 0.5f, 0.3f }, { 0.5f, 0.5f, 0.5f },   { 0.8f, 0.1f, 0.1f } },
    { { 1.3f, 0.5f, -0.4f }, { 0.5f, 0.5f, 0.5f },   { 0.1f, 0.7f, 0.2f } },
    { { 0.0f, 1.0f, -1.2f }, { 0.3f, 1.0f, 0.3f }, { 1.0f, 0.78f, 0.34f } },
};

/// @brief A box tilted about +Z: seen along Z its outline tells a mirrored tile from a correct one.
constexpr gp::Float32 kTiltedCenter[3] = { 0.0f, 3.0f, 0.0f };
constexpr gp::Float32 kTiltedHalfExtent[3] = { 0.6f, 0.15f, 0.2f };
constexpr gp::Float32 kTiltedCos = 0.8660254f;
constexpr gp::Float32 kTiltedSin = 0.5f;

/// @brief Counts texels whose coverage disagrees with the tilted box at the world point the card lookup gives them.
/// @param[in] card Card facing along +Z or -Z.
/// @param[in] desc Atlas layout.
/// @param[in] albedo Albedo atlas texels; alpha is the coverage.
/// @return Number of texels covered but outside the box, or empty but inside it.
[[nodiscard]] gp::UInt32 countMisplacedTexels(
    const SurfaceCacheCardGpu& card, const SurfaceCacheAtlasDesc& desc, const gp::Vector<gp::UInt8>& albedo
)
{
    const gp::Float32 pageSize = static_cast<gp::Float32>(desc.pageSize);
    const gp::UInt32 originX =
        static_cast<gp::UInt32>(card.atlasUvMinAndScale[0] * static_cast<gp::Float32>(desc.atlasWidth) + 0.5f);
    const gp::UInt32 originY =
        static_cast<gp::UInt32>(card.atlasUvMinAndScale[1] * static_cast<gp::Float32>(desc.atlasHeight) + 0.5f);
    gp::UInt32 misplacedCount = 0u;
    for (gp::UInt32 y = 0u; y < desc.pageSize; ++y)
    {
        for (gp::UInt32 x = 0u; x < desc.pageSize; ++x)
        {
            // Inverse of the lookup in SurfaceCacheCommon.hlsli: u grows along axis X, v against axis Y.
            const gp::Float32 localX =
                ((static_cast<gp::Float32>(x) + 0.5f) / pageSize * 2.0f - 1.0f) * card.worldAxisXAndHalfWidth[3];
            const gp::Float32 localY =
                (1.0f - (static_cast<gp::Float32>(y) + 0.5f) / pageSize * 2.0f) * card.worldAxisYAndHalfHeight[3];
            const gp::Float32 dx = localX * card.worldAxisXAndHalfWidth[0] + localY * card.worldAxisYAndHalfHeight[0];
            const gp::Float32 dy = localX * card.worldAxisXAndHalfWidth[1] + localY * card.worldAxisYAndHalfHeight[1];
            const bool isInside = gp::math::abs(kTiltedCos * dx + kTiltedSin * dy) <= kTiltedHalfExtent[0] &&
                                  gp::math::abs(kTiltedCos * dy - kTiltedSin * dx) <= kTiltedHalfExtent[1];
            const gp::USize texel = static_cast<gp::USize>(originY + y) * desc.atlasWidth + originX + x;
            misplacedCount += (isInside != (albedo[texel * 4u + 3u] != 0u)) ? 1u : 0u;
        }
    }
    return misplacedCount;
}

/// @brief Reads a 4-byte-per-texel or 2-byte-per-texel atlas back to the CPU.
/// @param[in] texture Atlas in its resting `SRVCompute` state.
/// @param[in] width Atlas width in texels.
/// @param[in] height Atlas height in texels.
/// @param[in] texelBytes Bytes of one texel.
/// @param[out] outTexels Receives the tightly packed texels.
/// @return True when the texture could be locked.
[[nodiscard]] bool readAtlas(
    gp::rhi::resource::Texture* const texture,
    const gp::UInt32 width,
    const gp::UInt32 height,
    const gp::UInt32 texelBytes,
    gp::Vector<gp::UInt8>& outTexels
)
{
    using gp::rhi::sync::ResourceAccess;
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    const gp::rhi::sync::TransitionInfo toCopy(texture, ResourceAccess::SRVCompute, ResourceAccess::CopySrc);
    cmdList.transition(gp::ConstVectorView<gp::rhi::sync::TransitionInfo>(&toCopy, 1u));
    cmdList.blockUntilGPUIdle(true);

    gp::rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = texture;
    lockArgs.lockMode = gp::rhi::resource::ResourceLockMode::ReadOnly;
    const gp::rhi::resource::TextureLockResult locked = cmdList.lockTexture(lockArgs);
    if (locked.data == nullptr)
    {
        return false;
    }
    const gp::UInt32 rowBytes = width * texelBytes;
    outTexels.resize(static_cast<gp::USize>(rowBytes) * height, 0u);
    for (gp::UInt32 y = 0u; y < height; ++y)
    {
        gp::memory::copyMemory(
            outTexels.data() + static_cast<gp::USize>(y) * rowBytes,
            static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride,
            rowBytes
        );
    }
    cmdList.unlockTexture(lockArgs);
    const gp::rhi::sync::TransitionInfo toRest(texture, ResourceAccess::CopySrc, ResourceAccess::SRVCompute);
    cmdList.transition(gp::ConstVectorView<gp::rhi::sync::TransitionInfo>(&toRest, 1u));
    return true;
}

}   // namespace

TEST(SurfaceCacheCardRasterTest, CardsHoldTheirOwnersSurfaceAndMaterial)
{
    ValidationRHIScope rhi{};
    if (!rhi.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }
    const GiMethod previousMethod = getConfiguredGiMethod();
    setConfiguredGiMethod(GiMethod::Dynamic);
    {
        DeferredFrameHarness harness{};
        ASSERT_TRUE(harness.initialize(rhi.getModuleManager()));
        harness.buildReferenceScene();
        harness.addTiltedBox(
            { kTiltedCenter[0], kTiltedCenter[1], kTiltedCenter[2] },
            { kTiltedHalfExtent[0], kTiltedHalfExtent[1], kTiltedHalfExtent[2] },
            kTiltedCos,
            kTiltedSin
        );
        // 30 cards at 8 tiles per frame, plus frames in which the material table settles.
        ASSERT_TRUE(harness.renderFrames(8u));
        EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
            << rhi::validation::getLastValidationFailureMessage().data();

        const SurfaceCacheAtlas& atlas = harness.getRenderer()->getSurfaceCacheAtlas();
        const SurfaceCacheAtlasDesc& desc = atlas.getDesc();
        EXPECT_EQ(atlas.getStats().dirtyCardCount, 0u);
        EXPECT_EQ(atlas.getStats().capturedCardsThisFrame, 0u) << "A static scene must stop capturing.";
        gp::Vector<gp::UInt8> albedo{};
        gp::Vector<gp::UInt8> normal{};
        gp::Vector<gp::UInt8> depth{};
        ASSERT_TRUE(readAtlas(atlas.getAlbedoAtlas(), desc.atlasWidth, desc.atlasHeight, 4u, albedo));
        ASSERT_TRUE(readAtlas(atlas.getNormalAtlas(), desc.atlasWidth, desc.atlasHeight, 4u, normal));
        ASSERT_TRUE(readAtlas(atlas.getDepthAtlas(), desc.atlasWidth, desc.atlasHeight, 2u, depth));

        gp::UInt32 checkedCount = 0u;
        gp::UInt32 tiltedCount = 0u;
        for (const SurfaceCacheCardGpu& card: atlas.getCardsGpuData())
        {
            if (gp::math::abs(card.worldCenterAndHalfDepth[1] - kTiltedCenter[1]) < 1e-2f)
            {
                const bool facesZ = card.worldAxisXAndHalfWidth[2] == 0.0f && card.worldAxisYAndHalfHeight[2] == 0.0f;
                if (facesZ)
                {
                    // Texel centers lying exactly on an edge may round either way.
                    EXPECT_LE(countMisplacedTexels(card, desc, albedo), 8u) << "The tile is mirrored or shifted.";
                    ++tiltedCount;
                }
                continue;
            }
            const ReferenceBox* box = nullptr;
            for (const ReferenceBox& candidate: kReferenceBoxes)
            {
                const gp::Float32 dx = candidate.center[0] - card.worldCenterAndHalfDepth[0];
                const gp::Float32 dy = candidate.center[1] - card.worldCenterAndHalfDepth[1];
                const gp::Float32 dz = candidate.center[2] - card.worldCenterAndHalfDepth[2];
                box = (dx * dx + dy * dy + dz * dz < 1e-4f) ? &candidate : box;
            }
            ASSERT_NE(box, nullptr);
            ASSERT_GT(card.atlasUvMinAndScale[2], 0.0f) << "Every card fits the atlas, so every card is resident.";

            // The tile's center sees the middle of the box face; its corner lies outside the box.
            const gp::UInt32 originX =
                static_cast<gp::UInt32>(card.atlasUvMinAndScale[0] * static_cast<gp::Float32>(desc.atlasWidth) + 0.5f);
            const gp::UInt32 originY =
                static_cast<gp::UInt32>(card.atlasUvMinAndScale[1] * static_cast<gp::Float32>(desc.atlasHeight) + 0.5f);
            const gp::USize center =
                static_cast<gp::USize>(originY + desc.pageSize / 2u) * desc.atlasWidth + originX + desc.pageSize / 2u;
            const gp::USize corner = static_cast<gp::USize>(originY) * desc.atlasWidth + originX;
            EXPECT_EQ(albedo[corner * 4u + 3u], 0u) << "Texels no triangle covers must stay empty.";
            ASSERT_EQ(albedo[center * 4u + 3u], 255u);

            const math::Vector3F axisX(
                card.worldAxisXAndHalfWidth[0], card.worldAxisXAndHalfWidth[1], card.worldAxisXAndHalfWidth[2]
            );
            const math::Vector3F axisY(
                card.worldAxisYAndHalfHeight[0], card.worldAxisYAndHalfHeight[1], card.worldAxisYAndHalfHeight[2]
            );
            const math::Vector3F cardNormal = axisX.cross(axisY);
            const gp::Float32 n[3]{ cardNormal.x, cardNormal.y, cardNormal.z };
            gp::Float32 faceDistance = 0.0f;
            for (gp::UInt32 c = 0u; c < 3u; ++c)
            {
                EXPECT_NEAR(static_cast<gp::Float32>(albedo[center * 4u + c]), box->baseColor[c] * 255.0f, 1.5f);
                EXPECT_NEAR(static_cast<gp::Float32>(normal[center * 4u + c]), (n[c] * 0.5f + 0.5f) * 255.0f, 2.5f);
                faceDistance += gp::math::abs(n[c]) * box->halfExtent[c];
            }
            gp::UInt16 storedDepth = 0u;
            gp::memory::copyMemory(&storedDepth, depth.data() + center * 2u, sizeof(storedDepth));
            EXPECT_NEAR(
                static_cast<gp::Float32>(storedDepth) / 65535.0f,
                0.5f - 0.5f * faceDistance / card.worldCenterAndHalfDepth[3],
                1e-3f
            );
            ++checkedCount;
        }
        EXPECT_EQ(checkedCount, 24u);
        EXPECT_EQ(tiltedCount, 2u);
    }
    setConfiguredGiMethod(previousMethod);
    rhi.shutdown();
}

}   // namespace gp::renderer::tests
