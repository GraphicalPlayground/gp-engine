// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "debug/ShaderPrint.hpp"
#include "../../../rdg/tests/support/RDGDeviceTestFixture.hpp"
#include "../support/ComputeTestBuffers.hpp"
#include "../support/RendererTestRHI.hpp"
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "maths/base/Arithmetic.hpp"
#include "maths/vector/Vector4.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/TextureInitializer.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "shaders/ShaderParameters.hpp"
#include "sync/Transition.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"
#include <bit>

namespace gp::renderer::tests
{

namespace
{

using rdg::RDGBufferHandle;
using rdg::RDGTextureHandle;
using rhi::sync::ResourceAccess;

using ShaderPrintGraphTest = rdg::tests::RDGNullDeviceTest;

constexpr gp::UInt32 kOverlayWidth = 64u;
constexpr gp::UInt32 kOverlayHeight = 32u;
constexpr gp::UInt32 kWordStride = 4u;

/// @brief `$Globals` of `ShaderPrintProbe.hlsl`.
struct ShaderPrintProbeParams
{
    gp::UInt32 mode{ 0u };
    gp::UInt32 pad[3]{};
};

/// @brief One character record decoded from the print buffer.
struct PrintedGlyph
{
    gp::UInt32 cellX{ 0u };
    gp::UInt32 cellY{ 0u };
    gp::UInt32 character{ 0u };
    gp::UInt32 color{ 0u };
};

/// @brief Decodes the stored character records of `words`.
[[nodiscard]] gp::Vector<PrintedGlyph> decodeGlyphs(const gp::Vector<gp::UInt32>& words)
{
    gp::Vector<PrintedGlyph> glyphs{};
    const gp::UInt32 count = gp::math::min(words[kShaderPrintGlyphCountWord], kShaderPrintMaxGlyphs);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        const gp::UInt32 packed = words[kShaderPrintGlyphsWord + i * kShaderPrintGlyphWords];
        glyphs.pushBack(
            PrintedGlyph{
              packed & 0xFFFu, (packed >> 12u) & 0xFFFu, packed >> 24u, words[kShaderPrintGlyphsWord + i * 2u + 1u] }
        );
    }
    return glyphs;
}

/// @brief Returns the characters printed on `row`, left to right (the probe prints each row in one call).
[[nodiscard]] gp::String readRow(const gp::Vector<PrintedGlyph>& glyphs, const gp::UInt32 row)
{
    char text[32]{};
    gp::UInt32 length = 0u;
    for (const PrintedGlyph& glyph: glyphs)
    {
        if (glyph.cellY == row && glyph.cellX < 31u)
        {
            text[glyph.cellX] = static_cast<char>(glyph.character);
            length = gp::math::max(length, glyph.cellX + 1u);
        }
    }
    return gp::String(gp::StringView(text, length));
}

/// @brief Vulkan-only GPU tests of the print API and the overlay raster; skipped without a device.
class ShaderPrintGpuTest : public ::testing::Test
{
protected:
    ValidationRHIScope m_rhi{};

    virtual void SetUp() override
    {
        if (!m_rhi.initialize(kVulkanRHIModuleName))
        {
            GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
        }
    }

    virtual void TearDown() override
    {
        m_rhi.shutdown();
    }

    /// @brief Runs `ShaderPrintProbe.hlsl` in `mode` on a zeroed print buffer, left in `SRVCompute`.
    [[nodiscard]] rhi::resource::BufferRef runPrintProbe(const gp::UInt32 mode)
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        const rhi::shader::ComputeShaderRef shader =
            createComputeTestShader("/Engine/RendererTests/debug/ShaderPrintProbe.hlsl", "mainCS");
        EXPECT_TRUE(shader.isValid());
        rhi::resource::BufferRef buffer = createComputeTestBuffer(
            "ShaderPrint", kShaderPrintBufferWords * kWordStride, kWordStride, nullptr, ResourceAccess::UAVCompute
        );
        const rhi::view::UnorderedAccessViewRef uav =
            createComputeTestUav(buffer.get(), kWordStride, kShaderPrintBufferWords);
        if (!shader.isValid() || !buffer.isValid() || !uav.isValid())
        {
            return rhi::resource::BufferRef{};
        }
        const rhi::pipeline::ComputePipelineStateRef pso =
            rhi::getDynamicRHI()->createComputePipelineState(shader.get());
        ShaderPrintProbeParams params{};
        params.mode = mode;
        cmdList.setComputePipelineState(pso.get());
        rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
        p.setShaderParameter(0u, 0u, sizeof(params), &params);
        p.setUAVParameter(1u, uav.get());
        cmdList.setBatchedShaderParameters(shader.get(), p);
        cmdList.dispatchComputeShader(1u, 1u, 1u);
        const rhi::sync::TransitionInfo toSrv(buffer.get(), ResourceAccess::UAVCompute, ResourceAccess::SRVCompute);
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toSrv, 1u));
        return buffer;
    }

    /// @brief Reads `buffer` (in `SRVCompute`) back.
    [[nodiscard]] gp::Vector<gp::UInt32> readPrintBuffer(rhi::resource::Buffer* const buffer)
    {
        rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
        const rhi::sync::TransitionInfo toCopy(buffer, ResourceAccess::SRVCompute, ResourceAccess::CopySrc);
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopy, 1u));
        cmdList.blockUntilGPUIdle(true);
        gp::Vector<gp::UInt32> words{};
        words.resize(kShaderPrintBufferWords, 0u);
        EXPECT_TRUE(readComputeTestBuffer(buffer, words.data(), kShaderPrintBufferWords * kWordStride));
        return words;
    }
};

}   // namespace

TEST(ShaderPrintTest, DrawGlobalsCarryTheViewTheOutputAndTheFont)
{
    const math::Matrix4x4F viewProjection = math::Matrix4x4F::translation(1.0f, 2.0f, 3.0f);

    const ShaderPrintDrawGlobals globals = makeShaderPrintDrawGlobals(viewProjection, 640u, 360u, true);

    gp::Float32 expectedMatrix[16]{};
    rendercore::toGpuColumnMajor(viewProjection, expectedMatrix);
    for (gp::UInt32 i = 0u; i < 16u; ++i)
    {
        EXPECT_FLOAT_EQ(globals.viewProjection[i], expectedMatrix[i]) << "element " << i;
    }
    EXPECT_EQ(globals.outputSize[0], 640u);
    EXPECT_EQ(globals.outputSize[1], 360u);
    EXPECT_EQ(globals.outputSize[2], 1u);
    EXPECT_EQ(globals.outputSize[3], 0u);
    gp::UInt32 expectedFont[kShaderPrintFontWords]{};
    packShaderPrintFont(expectedFont);
    for (gp::UInt32 i = 0u; i < kShaderPrintFontWords; ++i)
    {
        EXPECT_EQ(globals.font[i], expectedFont[i]) << "word " << i;
    }
    EXPECT_EQ(makeShaderPrintDrawGlobals(viewProjection, 1u, 1u, false).outputSize[2], 0u);
}

TEST_F(ShaderPrintGraphTest, CreateBufferDeclaresTheWholeLayoutAndClearsIt)
{
    const gp::UInt32 passCount = m_builder.getPassCount();

    const RDGBufferHandle buffer = createShaderPrintBuffer(m_builder);

    const rdg::RDGBufferNode* const node = m_builder.getBufferNode(buffer);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, gp::Name("ShaderPrint"));
    EXPECT_EQ(node->desc.size, kShaderPrintBufferWords * kWordStride);
    EXPECT_EQ(node->desc.stride, kWordStride);
    EXPECT_EQ(m_builder.getPassCount(), passCount + 1u);
}

TEST_F(ShaderPrintGraphTest, OverlayPassesNeedAPrintBuffer)
{
    const gp::UInt32 passCount = m_builder.getPassCount();
    const ShaderPrintDrawGlobals globals =
        makeShaderPrintDrawGlobals(math::Matrix4x4F::identity(), kOverlayWidth, kOverlayHeight, false);

    EXPECT_FALSE(addShaderPrintOverlayPasses(m_builder, ShaderPrintShaders{}, RDGBufferHandle{}, globals).isValid());
    EXPECT_EQ(m_builder.getPassCount(), passCount);
}

TEST_F(ShaderPrintGraphTest, OverlayPassesClearThenRasterLinesThenGlyphs)
{
    const RDGBufferHandle buffer = createShaderPrintBuffer(m_builder);
    const gp::UInt32 passCount = m_builder.getPassCount();
    const ShaderPrintDrawGlobals globals =
        makeShaderPrintDrawGlobals(math::Matrix4x4F::identity(), kOverlayWidth, kOverlayHeight, false);

    const RDGTextureHandle overlay = addShaderPrintOverlayPasses(m_builder, ShaderPrintShaders{}, buffer, globals);

    const rdg::RDGTextureNode* const node = m_builder.getTextureNode(overlay);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, gp::Name("ShaderPrintOverlay"));
    EXPECT_EQ(node->desc.format, rhi::PixelFormat::R8G8B8A8_UNorm);
    EXPECT_EQ(static_cast<gp::UInt32>(node->desc.extent.x), kOverlayWidth);
    EXPECT_EQ(static_cast<gp::UInt32>(node->desc.extent.y), kOverlayHeight);
    EXPECT_NE(
        node->desc.flags & rhi::resource::TextureCreateFlags::ShaderResource, rhi::resource::TextureCreateFlags::None
    );
    ASSERT_EQ(m_builder.getPassCount(), passCount + 3u);
    const rdg::RDGPassNode* const lines =
        m_builder.getPassNode(rdg::RDGPassHandle::make(passCount + 1u, m_builder.getGraphEpoch()));
    const rdg::RDGPassNode* const glyphs =
        m_builder.getPassNode(rdg::RDGPassHandle::make(passCount + 2u, m_builder.getGraphEpoch()));
    ASSERT_NE(lines, nullptr);
    ASSERT_NE(glyphs, nullptr);
    EXPECT_EQ(lines->name, gp::Name("ShaderPrintLines"));
    EXPECT_EQ(glyphs->name, gp::Name("ShaderPrintGlyphs"));
}

TEST_F(ShaderPrintGpuTest, PrintersAppendTheExpectedRecords)
{
    const rhi::resource::BufferRef buffer = runPrintProbe(0u);
    ASSERT_TRUE(buffer.isValid());

    const gp::Vector<gp::UInt32> words = readPrintBuffer(buffer.get());

    const gp::Vector<PrintedGlyph> glyphs = decodeGlyphs(words);
    EXPECT_EQ(readRow(glyphs, 0u), gp::String("1234"));
    EXPECT_EQ(readRow(glyphs, 1u), gp::String("-7"));
    EXPECT_EQ(readRow(glyphs, 2u), gp::String("2.500"));
    EXPECT_EQ(readRow(glyphs, 3u), gp::String("-1.000"));
    EXPECT_EQ(readRow(glyphs, 4u), gp::String("a"));
    EXPECT_EQ(words[kShaderPrintGlyphCountWord], 4u + 2u + 5u + 6u + 1u);
    for (const PrintedGlyph& glyph: glyphs)
    {
        // White is 0xFFFFFFFF, red is 0xFF0000FF (RGBA8, red in the low byte).
        EXPECT_EQ(glyph.color, (glyph.cellY == 4u) ? 0xFF0000FFu : 0xFFFFFFFFu);
    }

    // One line plus the box's twelve edges, each along one axis.
    ASSERT_EQ(words[kShaderPrintLineCountWord], 13u);
    const gp::UInt32* const line = &words[kShaderPrintHeaderWords];
    EXPECT_FLOAT_EQ(std::bit_cast<gp::Float32>(line[0]), 1.0f);
    EXPECT_FLOAT_EQ(std::bit_cast<gp::Float32>(line[2]), 3.0f);
    EXPECT_FLOAT_EQ(std::bit_cast<gp::Float32>(line[4]), 4.0f);
    EXPECT_FLOAT_EQ(std::bit_cast<gp::Float32>(line[6]), 6.0f);
    EXPECT_EQ(line[3], 0xFF0000FFu);
    const gp::Float32 extent[3] = { 1.0f, 2.0f, 3.0f };
    gp::UInt32 edgesPerAxis[3]{};
    for (gp::UInt32 edge = 1u; edge < 13u; ++edge)
    {
        const gp::UInt32* const record = &words[kShaderPrintHeaderWords + edge * kShaderPrintLineWords];
        gp::UInt32 changedAxes = 0u;
        for (gp::UInt32 axis = 0u; axis < 3u; ++axis)
        {
            const gp::Float32 length =
                std::bit_cast<gp::Float32>(record[4u + axis]) - std::bit_cast<gp::Float32>(record[axis]);
            if (length != 0.0f)
            {
                EXPECT_FLOAT_EQ(length, extent[axis]) << "edge " << edge;
                ++edgesPerAxis[axis];
                ++changedAxes;
            }
        }
        EXPECT_EQ(changedAxes, 1u) << "edge " << edge;
    }
    EXPECT_EQ(edgesPerAxis[0], 4u);
    EXPECT_EQ(edgesPerAxis[1], 4u);
    EXPECT_EQ(edgesPerAxis[2], 4u);
}

TEST_F(ShaderPrintGpuTest, PrintedValueAndLineShowInTheOverlay)
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rhi::resource::BufferRef buffer = runPrintProbe(1u);
    ASSERT_TRUE(buffer.isValid());
    const rhi::shader::ComputeShaderRef linesCS =
        createComputeTestShader("debug/ShaderPrintDraw.hlsl", "rasterLinesCS");
    const rhi::shader::ComputeShaderRef glyphsCS =
        createComputeTestShader("debug/ShaderPrintDraw.hlsl", "rasterGlyphsCS");
    ASSERT_TRUE(linesCS.isValid() && glyphsCS.isValid());
    const rhi::pipeline::ComputePipelineStateRef linesPso = rhi->createComputePipelineState(linesCS.get());
    const rhi::pipeline::ComputePipelineStateRef glyphsPso = rhi->createComputePipelineState(glyphsCS.get());

    const rhi::resource::TextureRef overlay = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create2D(
            "ShaderPrintOverlay",
            static_cast<gp::Int32>(kOverlayWidth),
            static_cast<gp::Int32>(kOverlayHeight),
            rhi::PixelFormat::R8G8B8A8_UNorm
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource | rhi::resource::TextureCreateFlags::UAV)
            .setInitialState(ResourceAccess::UAVCompute)
    );
    ASSERT_TRUE(overlay.isValid());
    const rhi::view::UnorderedAccessViewRef overlayUav = rhi->createUnorderedAccessView(
        cmdList,
        overlay.get(),
        rhi::view::ViewDesc::createTextureUAV().setDimension(rhi::resource::TextureDimension::Texture2D).asViewDesc()
    );
    const rhi::view::ShaderResourceViewRef printSrv =
        createComputeTestSrv(buffer.get(), kWordStride, kShaderPrintBufferWords);
    ASSERT_TRUE(overlayUav.isValid() && printSrv.isValid());
    cmdList.clearUAVFloat(overlayUav.get(), math::Vector4<gp::Float32>(0.0f, 0.0f, 0.0f, 0.0f));

    // Identity view: world xy is NDC, so the line runs along pixel row 24 from x = 16 to x = 48.
    const ShaderPrintDrawGlobals globals =
        makeShaderPrintDrawGlobals(math::Matrix4x4F::identity(), kOverlayWidth, kOverlayHeight, false);
    const auto dispatch = [&cmdList, &globals, &printSrv, &overlayUav](
                              rhi::pipeline::ComputePipelineState* const pso,
                              rhi::shader::ComputeShader* const shader,
                              const gp::UInt32 groupCount
                          ) -> void
    {
        cmdList.setComputePipelineState(pso);
        rhi::shader::BatchedShaderParameters& p = cmdList.getScratchShaderParameters();
        p.setShaderParameter(0u, 0u, sizeof(globals), &globals);
        p.setShaderResourceViewParameter(1u, printSrv.get());
        p.setUAVParameter(2u, overlayUav.get());
        cmdList.setBatchedShaderParameters(shader, p);
        cmdList.dispatchComputeShader(groupCount, 1u, 1u);
    };
    dispatch(linesPso.get(), linesCS.get(), kShaderPrintMaxLines / kShaderPrintLinesPerGroup);
    const rhi::sync::TransitionInfo uavToUav(overlay.get(), ResourceAccess::UAVCompute, ResourceAccess::UAVCompute);
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&uavToUav, 1u));
    dispatch(glyphsPso.get(), glyphsCS.get(), kShaderPrintMaxGlyphs);
    const rhi::sync::TransitionInfo toCopy(overlay.get(), ResourceAccess::UAVCompute, ResourceAccess::CopySrc);
    cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopy, 1u));
    cmdList.blockUntilGPUIdle(true);

    rhi::resource::TextureLockArgs lockArgs{};
    lockArgs.texture = overlay.get();
    lockArgs.mipIndex = 0u;
    lockArgs.lockMode = rhi::resource::ResourceLockMode::ReadOnly;
    const rhi::resource::TextureLockResult locked = rhi->lockTexture(cmdList, lockArgs);
    ASSERT_NE(locked.data, nullptr);
    const auto pixelAt = [&locked](const gp::UInt32 x, const gp::UInt32 y) -> gp::UInt32
    {
        gp::UInt32 texel = 0u;
        gp::memory::copyMemory(
            &texel, static_cast<const gp::UInt8*>(locked.data) + static_cast<gp::USize>(y) * locked.stride + x * 4u, 4u
        );
        return texel;
    };

    constexpr gp::UInt32 kWhite = 0xFFFFFFFFu;
    constexpr gp::UInt32 kOpaqueBlack = 0xFF000000u;
    constexpr gp::UInt32 kRed = 0xFF0000FFu;
    gp::UInt32 mismatches = 0u;
    for (gp::UInt32 y = 0u; y < kOverlayHeight; ++y)
    {
        for (gp::UInt32 x = 0u; x < kOverlayWidth; ++x)
        {
            gp::UInt32 expected = 0u;
            const gp::UInt32 cellX = x / kShaderPrintCellSize;
            const gp::UInt32 cellY = y / kShaderPrintCellSize;
            if (cellY == 1u && (cellX == 1u || cellX == 2u))
            {
                // "42" starts at cell (1, 1); each glyph sits at column 1, row 1 of its cell.
                const gp::UInt32 column = x % kShaderPrintCellSize;
                const gp::UInt32 row = y % kShaderPrintCellSize;
                const bool isInGlyph =
                    column >= 1u && column <= kShaderPrintGlyphColumns && row >= 1u && row <= kShaderPrintGlyphRows;
                const gp::UInt32 character = (cellX == 1u) ? '4' : '2';
                const bool isLit =
                    isInGlyph && ((getShaderPrintGlyphColumn(character, column - 1u) >> (row - 1u)) & 1u) != 0u;
                expected = isLit ? kWhite : kOpaqueBlack;
            }
            else if (y == 24u && x >= 16u && x <= 48u)
            {
                expected = kRed;
            }
            if (pixelAt(x, y) != expected)
            {
                ++mismatches;
                ADD_FAILURE() << "pixel (" << x << ", " << y << "): " << pixelAt(x, y) << " expected " << expected;
                if (mismatches > 8u)
                {
                    break;
                }
            }
        }
    }
    rhi->unlockTexture(cmdList, lockArgs);
    EXPECT_EQ(mismatches, 0u);
}

}   // namespace gp::renderer::tests
