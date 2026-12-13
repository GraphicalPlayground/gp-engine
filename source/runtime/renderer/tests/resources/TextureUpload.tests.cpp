// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/TextureUpload.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "resources/GpuResourceManager.hpp"
#include <bit>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Number of mips every probe texture carries.
constexpr UInt32 kProbeMipCount = 2u;

/// @brief Builds a layout of `dimension` with `R32_Float` texels and `mipCount` mips.
/// @param[in] dimension Texture shape.
/// @param[in] width Mip 0 width.
/// @param[in] height Mip 0 height.
/// @param[in] depthOrArraySize Depth, layer count, or 6 for a cube.
/// @param[in] mipCount Stored mips.
/// @return The layout.
[[nodiscard]] rendercore::TextureLayoutHeader makeLayout(
    const rendercore::TextureDimension dimension,
    const UInt32 width,
    const UInt32 height,
    const UInt32 depthOrArraySize,
    const UInt32 mipCount = 1u
) noexcept
{
    rendercore::TextureLayoutHeader layout{};
    layout.dimension = dimension;
    layout.width = width;
    layout.height = height;
    layout.depthOrArraySize = depthOrArraySize;
    layout.format = math::PixelFormat::R32_Float;
    layout.usage = rendercore::TextureUsage::Mask;
    layout.mipCount = static_cast<UInt8>(mipCount);
    return layout;
}

/// @brief Value of one probe texel: the layer in the thousands, the mip in the hundreds, then the texel position
///        (cube faces are uniform, so any texel a direction lands on reads the same value).
/// @param[in] dimension Texture shape.
/// @param[in] layer Array layer or cube face.
/// @param[in] mip Mip level.
/// @param[in] x Texel column.
/// @param[in] y Texel row.
/// @param[in] z Volume slice.
/// @return The texel value.
[[nodiscard]] Float32 makeTexelValue(
    const rendercore::TextureDimension dimension,
    const UInt32 layer,
    const UInt32 mip,
    const UInt32 x,
    const UInt32 y,
    const UInt32 z
) noexcept
{
    const UInt32 position = (dimension == rendercore::TextureDimension::TextureCube) ? 0u : z * 16u + y * 4u + x;
    return static_cast<Float32>(layer * 1000u + mip * 100u + position);
}

/// @brief A cooked `R32_Float` probe texture: every mip filled with `makeTexelValue`, and an upload desc over them.
struct ProbeTexture
{
    rendercore::TextureLayoutHeader layout{};
    gp::Vector<Float32> texels[kProbeMipCount]{};
    gp::ConstVectorView<UInt8> mips[kProbeMipCount]{};
    TextureUploadDesc desc{};

    /// @brief Fills every mip of `inLayout` (which must have `kProbeMipCount` mips).
    /// @param[in] inLayout Shape of the texture.
    explicit ProbeTexture(const rendercore::TextureLayoutHeader& inLayout) noexcept
        : layout(inLayout)
    {
        for (UInt32 mip = 0u; mip < kProbeMipCount; ++mip)
        {
            const TextureMipRegion region = computeTextureMipRegion(layout, mip);
            for (UInt32 layer = 0u; layer < region.layerCount; ++layer)
            {
                for (UInt32 z = 0u; z < region.depth; ++z)
                {
                    for (UInt32 y = 0u; y < region.height; ++y)
                    {
                        for (UInt32 x = 0u; x < region.width; ++x)
                        {
                            texels[mip].pushBack(makeTexelValue(layout.dimension, layer, mip, x, y, z));
                        }
                    }
                }
            }
            mips[mip] = gp::ConstVectorView<UInt8>(
                reinterpret_cast<const UInt8*>(texels[mip].data()), texels[mip].size() * sizeof(Float32)
            );
        }
        desc.debugName = "ProbeTexture";
        desc.layout = layout;
        desc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(mips, kProbeMipCount);
    }

    ProbeTexture(const ProbeTexture&) = delete;   // `mips` and `desc` point into this object.
    ProbeTexture& operator=(const ProbeTexture&) = delete;
};

/// @brief One texel the GPU probe samples, and the value it must read.
struct ProbeCase
{
    UInt32 dimension{ 0u };     //<! Probe dimension selector (see `TextureUploadProbe.hlsl`).
    UInt32 slot{ 0u };          //<! Bindless heap slot of the texture.
    Float32 lod{ 0.0f };        //<! Mip to sample.
    Float32 coord[3]{};         //<! uv, uv + layer, direction, or uvw.
    Float32 expected{ 0.0f };   //<! Value the texel was uploaded with.
};

/// @brief Normalized coordinate of the center of texel `index` in a mip `size` texels wide.
/// @param[in] index Texel index.
/// @param[in] size Mip extent.
/// @return `(index + 0.5) / size`.
[[nodiscard]] Float32 texelCenter(const UInt32 index, const UInt32 size) noexcept
{
    return (static_cast<Float32>(index) + 0.5f) / static_cast<Float32>(size);
}

/// @brief Null RHI behind `ValidationRHI`, for the tests that record uploads without reading them back.
class TextureUploadNullRHITest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
    }

    ValidationRHIScope m_rhi{};
};

}   // namespace

TEST(TextureUploadLayoutTest, AcceptsEveryDimensionWithinItsShapeRules)
{
    EXPECT_TRUE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture2D, 4u, 2u, 1u, 3u)));
    EXPECT_TRUE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture2DArray, 4u, 4u, 1u)));
    EXPECT_TRUE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture2DArray, 4u, 4u, 0xFFFFu)));
    EXPECT_TRUE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::TextureCube, 8u, 8u, 6u, 4u)));
    EXPECT_TRUE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture3D, 4u, 4u, 4u, 3u)));

    // Only a volume's depth lengthens the mip chain: 1x1x8 has 4 mips as a volume, 1 as an array.
    EXPECT_TRUE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture3D, 1u, 1u, 8u, 4u)));
    EXPECT_FALSE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture2DArray, 1u, 1u, 8u, 2u)));
}

TEST(TextureUploadLayoutTest, RejectsShapesTheDimensionForbids)
{
    EXPECT_FALSE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture2D, 4u, 4u, 2u)));
    EXPECT_FALSE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::TextureCube, 4u, 4u, 5u)));
    EXPECT_FALSE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::TextureCube, 4u, 2u, 6u)));
    EXPECT_FALSE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture2DArray, 4u, 4u, 0u)));
    EXPECT_FALSE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture3D, 4u, 4u, 0x10000u)));
    EXPECT_FALSE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture2D, 0u, 4u, 1u)));
    EXPECT_FALSE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture2D, 0x80000000u, 1u, 1u)));
    EXPECT_FALSE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture2D, 4u, 4u, 1u, 0u)));
    EXPECT_FALSE(isValidTextureLayout(makeLayout(rendercore::TextureDimension::Texture2D, 4u, 4u, 1u, 4u)));
    EXPECT_FALSE(isValidTextureLayout(makeLayout(static_cast<rendercore::TextureDimension>(7u), 4u, 4u, 1u)));

    rendercore::TextureLayoutHeader unknownFormat = makeLayout(rendercore::TextureDimension::Texture2D, 4u, 4u, 1u);
    unknownFormat.format = math::PixelFormat::Unknown;
    EXPECT_FALSE(isValidTextureLayout(unknownFormat));
}

TEST(TextureUploadLayoutTest, UploadDescChecksEveryPresentMipAgainstAllLayers)
{
    const ProbeTexture cube(makeLayout(rendercore::TextureDimension::TextureCube, 4u, 4u, 6u, kProbeMipCount));
    EXPECT_TRUE(isValidTextureUpload(cube.desc));

    // An empty view is a mip streamed in later.
    const gp::ConstVectorView<UInt8> tailOnly[kProbeMipCount]{ {}, cube.mips[1] };
    TextureUploadDesc streamed = cube.desc;
    streamed.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(tailOnly, kProbeMipCount);
    EXPECT_TRUE(isValidTextureUpload(streamed));

    // One face's worth of bytes is not a cube mip.
    const gp::ConstVectorView<UInt8> oneFace[kProbeMipCount]{
        gp::ConstVectorView<UInt8>(cube.mips[0].data(), cube.mips[0].size() / 6u), cube.mips[1]
    };
    TextureUploadDesc bad = cube.desc;
    bad.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(oneFace, kProbeMipCount);
    EXPECT_FALSE(isValidTextureUpload(bad));

    bad = cube.desc;
    bad.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(cube.mips, 1u);   // Header says 2 mips.
    EXPECT_FALSE(isValidTextureUpload(bad));

    bad = cube.desc;
    bad.layout.depthOrArraySize = 1u;   // Invalid layout, whatever the views hold.
    EXPECT_FALSE(isValidTextureUpload(bad));
}

TEST(TextureUploadRegionTest, SplitsEachDimensionIntoLayersSlicesAndRows)
{
    const TextureMipRegion plane =
        computeTextureMipRegion(makeLayout(rendercore::TextureDimension::Texture2D, 8u, 4u, 1u, 4u), 1u);
    EXPECT_EQ(plane.width, 4u);
    EXPECT_EQ(plane.height, 2u);
    EXPECT_EQ(plane.depth, 1u);
    EXPECT_EQ(plane.layerCount, 1u);
    EXPECT_EQ(plane.rowPitch, 16u);
    EXPECT_EQ(plane.rowCount, 2u);
    EXPECT_EQ(plane.slicePitch, 32u);

    const TextureMipRegion array =
        computeTextureMipRegion(makeLayout(rendercore::TextureDimension::Texture2DArray, 4u, 4u, 3u, 3u), 2u);
    EXPECT_EQ(array.width, 1u);
    EXPECT_EQ(array.depth, 1u);
    EXPECT_EQ(array.layerCount, 3u);   // Layers never shrink with the mip.
    EXPECT_EQ(array.slicePitch, 4u);

    const TextureMipRegion cube =
        computeTextureMipRegion(makeLayout(rendercore::TextureDimension::TextureCube, 4u, 4u, 6u), 0u);
    EXPECT_EQ(cube.layerCount, 6u);
    EXPECT_EQ(cube.depth, 1u);

    const TextureMipRegion volume =
        computeTextureMipRegion(makeLayout(rendercore::TextureDimension::Texture3D, 4u, 4u, 8u, 4u), 1u);
    EXPECT_EQ(volume.width, 2u);
    EXPECT_EQ(volume.height, 2u);
    EXPECT_EQ(volume.depth, 4u);   // Depth halves with the mip.
    EXPECT_EQ(volume.layerCount, 1u);
    EXPECT_EQ(volume.slicePitch, 16u);

    const TextureMipRegion pastChain =
        computeTextureMipRegion(makeLayout(rendercore::TextureDimension::Texture3D, 4u, 4u, 4u, 3u), 40u);
    EXPECT_EQ(pastChain.width, 1u);
    EXPECT_EQ(pastChain.height, 1u);
    EXPECT_EQ(pastChain.depth, 1u);
}

TEST(TextureUploadRegionTest, CountsBlockRowsForCompressedFormats)
{
    rendercore::TextureLayoutHeader layout = makeLayout(rendercore::TextureDimension::Texture2DArray, 8u, 8u, 2u, 3u);
    layout.format = math::PixelFormat::BC7_UNorm;

    const TextureMipRegion mip0 = computeTextureMipRegion(layout, 0u);
    EXPECT_EQ(mip0.rowPitch, 32u);   // 2 blocks of 16 bytes.
    EXPECT_EQ(mip0.rowCount, 2u);
    EXPECT_EQ(mip0.slicePitch, 64u);

    const TextureMipRegion mip2 = computeTextureMipRegion(layout, 2u);   // 2x2 texels still fill one block.
    EXPECT_EQ(mip2.rowPitch, 16u);
    EXPECT_EQ(mip2.rowCount, 1u);
}

TEST(TextureUploadRegionTest, RegionBytesMatchTheCookedMipSizeForEveryDimension)
{
    const rendercore::TextureLayoutHeader layouts[4]{
        makeLayout(rendercore::TextureDimension::Texture2D, 16u, 8u, 1u, 5u),
        makeLayout(rendercore::TextureDimension::Texture2DArray, 16u, 8u, 5u, 5u),
        makeLayout(rendercore::TextureDimension::TextureCube, 16u, 16u, 6u, 5u),
        makeLayout(rendercore::TextureDimension::Texture3D, 16u, 8u, 32u, 6u),
    };
    for (const rendercore::TextureLayoutHeader& layout: layouts)
    {
        for (UInt32 mip = 0u; mip < layout.mipCount; ++mip)
        {
            const TextureMipRegion region = computeTextureMipRegion(layout, mip);
            EXPECT_EQ(region.slicePitch * region.depth * region.layerCount, rendercore::computeMipByteSize(layout, mip))
                << "dimension " << static_cast<UInt32>(layout.dimension) << ", mip " << mip;
        }
    }
}

TEST(TextureUploadCreateDescTest, MapsEveryDimensionToItsRhiShape)
{
    struct Expectation
    {
        rendercore::TextureLayoutHeader layout{};
        rhi::resource::TextureDimension dimension{};
        UInt16 depth{ 1u };
        UInt16 arraySize{ 1u };
    };

    const Expectation expectations[4]{
        {      makeLayout(rendercore::TextureDimension::Texture2D, 8u, 4u, 1u, 2u),
         rhi::resource::TextureDimension::Texture2D,
         1u, 1u },
        { makeLayout(rendercore::TextureDimension::Texture2DArray, 8u, 4u, 7u, 2u),
         rhi::resource::TextureDimension::Texture2DArray,
         1u, 7u },
        {    makeLayout(rendercore::TextureDimension::TextureCube, 8u, 8u, 6u, 2u),
         rhi::resource::TextureDimension::TextureCube,
         1u, 1u },
        {      makeLayout(rendercore::TextureDimension::Texture3D, 8u, 4u, 5u, 2u),
         rhi::resource::TextureDimension::Texture3D,
         5u, 1u },
    };

    for (const Expectation& expected: expectations)
    {
        const rhi::resource::TextureCreateDesc desc = makeTextureCreateDesc("Mapped", expected.layout);
        EXPECT_EQ(desc.dimension, expected.dimension);
        EXPECT_EQ(desc.extent.x, static_cast<Int32>(expected.layout.width));
        EXPECT_EQ(desc.extent.y, static_cast<Int32>(expected.layout.height));
        EXPECT_EQ(desc.depth, expected.depth);
        EXPECT_EQ(desc.arraySize, expected.arraySize);
        EXPECT_EQ(desc.numMips, expected.layout.mipCount);
        EXPECT_EQ(desc.format, math::PixelFormat::R32_Float);
        EXPECT_EQ(desc.initialState, rhi::sync::ResourceAccess::SRVGraphics);
        EXPECT_EQ(desc.debugName, gp::StringView("Mapped"));
        EXPECT_NE(
            desc.flags & rhi::resource::TextureCreateFlags::ShaderResource, rhi::resource::TextureCreateFlags::None
        );
        EXPECT_EQ(desc.flags & rhi::resource::TextureCreateFlags::SRGB, rhi::resource::TextureCreateFlags::None);
    }
}

TEST(TextureUploadCreateDescTest, CarriesTheSrgbFlag)
{
    rendercore::TextureLayoutHeader layout = makeLayout(rendercore::TextureDimension::TextureCube, 4u, 4u, 6u);
    layout.format = math::PixelFormat::R8G8B8A8_UNorm;
    layout.flags = rendercore::TextureLayoutFlags::SRGB;

    const rhi::resource::TextureCreateDesc desc = makeTextureCreateDesc("Srgb", layout);
    EXPECT_NE(desc.flags & rhi::resource::TextureCreateFlags::SRGB, rhi::resource::TextureCreateFlags::None);
    EXPECT_NE(desc.flags & rhi::resource::TextureCreateFlags::ShaderResource, rhi::resource::TextureCreateFlags::None);
}

TEST_F(TextureUploadNullRHITest, RecordsEveryMipOfEveryDimension)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rendercore::TextureLayoutHeader layouts[4]{
        makeLayout(rendercore::TextureDimension::Texture2D, 4u, 4u, 1u, kProbeMipCount),
        makeLayout(rendercore::TextureDimension::Texture2DArray, 4u, 4u, 3u, kProbeMipCount),
        makeLayout(rendercore::TextureDimension::TextureCube, 4u, 4u, 6u, kProbeMipCount),
        makeLayout(rendercore::TextureDimension::Texture3D, 4u, 4u, 4u, kProbeMipCount),
    };
    for (const rendercore::TextureLayoutHeader& layout: layouts)
    {
        const ProbeTexture source(layout);
        const rhi::resource::TextureRef texture = cmdList.createTexture(makeTextureCreateDesc("Recorded", layout));
        ASSERT_TRUE(texture.isValid());
        for (UInt32 mip = 0u; mip < kProbeMipCount; ++mip)
        {
            EXPECT_TRUE(recordTextureMipUpload(cmdList, texture.get(), layout, mip, source.mips[mip]))
                << "dimension " << static_cast<UInt32>(layout.dimension) << ", mip " << mip;
        }
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(TextureUploadNullRHITest, RejectsANullTextureAMissingMipAndAWrongSize)
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const ProbeTexture source(makeLayout(rendercore::TextureDimension::Texture2DArray, 4u, 4u, 2u, kProbeMipCount));
    const rhi::resource::TextureRef texture = cmdList.createTexture(makeTextureCreateDesc("Rejects", source.layout));
    ASSERT_TRUE(texture.isValid());

    EXPECT_FALSE(recordTextureMipUpload(cmdList, nullptr, source.layout, 0u, source.mips[0]));
    EXPECT_FALSE(recordTextureMipUpload(cmdList, texture.get(), source.layout, kProbeMipCount, source.mips[1]));
    EXPECT_FALSE(recordTextureMipUpload(cmdList, texture.get(), source.layout, 0u, source.mips[1]));
    EXPECT_FALSE(recordTextureMipUpload(cmdList, texture.get(), source.layout, 0u, gp::ConstVectorView<UInt8>{}));
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

/// @brief Every dimension is created and streamed through `GpuResourceManager` (mip 1 at creation, mip 0 later), then
///        sampled on the GPU through its bindless slot: each texel reads the value uploaded for its layer, mip and
///        position.
TEST(TextureUploadGpuTest, SamplesEveryDimensionThroughBindlessOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    {
        GpuResourceManager resources{};
        const UInt32 fallbackSlot = resources.getBindlessTable().getFallbackIndex(FallbackTexture::White);

        const ProbeTexture plane(makeLayout(rendercore::TextureDimension::Texture2D, 4u, 4u, 1u, kProbeMipCount));
        const ProbeTexture array(makeLayout(rendercore::TextureDimension::Texture2DArray, 4u, 4u, 3u, kProbeMipCount));
        const ProbeTexture cube(makeLayout(rendercore::TextureDimension::TextureCube, 4u, 4u, 6u, kProbeMipCount));
        const ProbeTexture volume(makeLayout(rendercore::TextureDimension::Texture3D, 4u, 4u, 4u, kProbeMipCount));
        const ProbeTexture* const textures[4]{ &plane, &array, &cube, &volume };

        UInt32 slots[4]{};
        for (UInt32 i = 0u; i < 4u; ++i)
        {
            const gp::ConstVectorView<UInt8> tailOnly[kProbeMipCount]{ {}, textures[i]->mips[1] };
            TextureUploadDesc desc = textures[i]->desc;
            desc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(tailOnly, kProbeMipCount);
            const TextureHandle handle = resources.createTexture(desc);
            ASSERT_TRUE(handle.isValid()) << "dimension " << i;
            ASSERT_TRUE(resources.uploadTextureMip(handle, 0u, textures[i]->mips[0])) << "dimension " << i;
            ASSERT_EQ(resources.getTextureMinResidentMip(handle), 0u);
            slots[i] = resources.getTextureBindlessIndex(handle, FallbackTexture::White);
            ASSERT_NE(slots[i], fallbackSlot) << "dimension " << i;
        }

        gp::Vector<ProbeCase> cases{};
        const rendercore::TextureDimension kPlane = rendercore::TextureDimension::Texture2D;
        const rendercore::TextureDimension kArray = rendercore::TextureDimension::Texture2DArray;
        const rendercore::TextureDimension kCube = rendercore::TextureDimension::TextureCube;
        const rendercore::TextureDimension kVolume = rendercore::TextureDimension::Texture3D;
        cases.pushBack(
            {
              0u,
              slots[0],
              0.0f,
              { texelCenter(1u, 4u), texelCenter(2u, 4u), 0.0f },
              makeTexelValue(kPlane, 0u, 0u, 1u, 2u, 0u)
        }
        );
        cases.pushBack(
            {
              0u,
              slots[0],
              1.0f,
              { texelCenter(1u, 2u), texelCenter(0u, 2u), 0.0f },
              makeTexelValue(kPlane, 0u, 1u, 1u, 0u, 0u)
        }
        );
        cases.pushBack(
            {
              1u,
              slots[1],
              0.0f,
              { texelCenter(3u, 4u), texelCenter(1u, 4u), 2.0f },
              makeTexelValue(kArray, 2u, 0u, 3u, 1u, 0u)
        }
        );
        cases.pushBack(
            {
              1u,
              slots[1],
              1.0f,
              { texelCenter(0u, 2u), texelCenter(1u, 2u), 1.0f },
              makeTexelValue(kArray, 1u, 1u, 0u, 1u, 0u)
        }
        );
        const Float32 kFaceDirections[6][3]{
            {  1.0f,  0.0f,  0.0f },
            { -1.0f,  0.0f,  0.0f },
            {  0.0f,  1.0f,  0.0f },
            {  0.0f, -1.0f,  0.0f },
            {  0.0f,  0.0f,  1.0f },
            {  0.0f,  0.0f, -1.0f },
        };
        for (UInt32 face = 0u; face < 6u; ++face)
        {
            for (UInt32 mip = 0u; mip < kProbeMipCount; ++mip)
            {
                cases.pushBack(
                    {
                      2u,
                      slots[2],
                      static_cast<Float32>(mip),
                      { kFaceDirections[face][0], kFaceDirections[face][1], kFaceDirections[face][2] },
                      makeTexelValue(kCube, face, mip, 0u, 0u, 0u)
                }
                );
            }
        }
        cases.pushBack(
            {
              3u,
              slots[3],
              0.0f,
              { texelCenter(1u, 4u), texelCenter(2u, 4u), texelCenter(3u, 4u) },
              makeTexelValue(kVolume, 0u, 0u, 1u, 2u, 3u)
        }
        );
        cases.pushBack(
            {
              3u,
              slots[3],
              1.0f,
              { texelCenter(1u, 2u), texelCenter(1u, 2u), texelCenter(1u, 2u) },
              makeTexelValue(kVolume, 0u, 1u, 1u, 1u, 1u)
        }
        );

        gp::Vector<Float32> inputs{};
        for (const ProbeCase& c: cases)
        {
            appendFloat4(inputs, std::bit_cast<Float32>(c.dimension), std::bit_cast<Float32>(c.slot), c.lod);
            appendFloat4(inputs, c.coord[0], c.coord[1], c.coord[2]);
        }

        const rhi::pipeline::SamplerStateRef pointClamp = rhi::getDynamicRHI()->createSamplerState(
            rhi::pipeline::SamplerStateDesc(
                rhi::pipeline::SamplerFilter::Point,
                rhi::pipeline::SamplerAddressMode::Clamp,
                rhi::pipeline::SamplerAddressMode::Clamp,
                rhi::pipeline::SamplerAddressMode::Clamp
            )
        );
        ASSERT_TRUE(pointClamp.isValid());

        ShaderProbeDesc desc{};
        desc.path = "/Engine/RendererTests/resources/TextureUploadProbe.hlsl";
        desc.caseCount = static_cast<UInt32>(cases.size());
        desc.inputsPerCase = 2u;
        desc.resultsPerCase = 1u;
        desc.sampler = pointClamp.get();
        gp::Vector<Float32> results{};
        ASSERT_TRUE(runShaderProbe(desc, inputs, results));

        for (UInt32 i = 0u; i < desc.caseCount; ++i)
        {
            EXPECT_FLOAT_EQ(results[i * 4u], cases[i].expected)
                << "case " << i << " (dimension " << cases[i].dimension << ", lod " << cases[i].lod << ")";
        }
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
