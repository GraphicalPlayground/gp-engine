// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "TextureEncode.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/color/ColorTransfer.hpp"
#include "maths/simd/packing/PackVector4F.hpp"
#include "memory/Memory.hpp"
#include "threading/atomics/Atomic.hpp"
#include "threading/jobs/JobSystem.hpp"
#include "threading/jobs/ParallelFor.hpp"
#include <cmath>

GP_THIRD_PARTY_INCLUDES_START
#include <astcenc.h>
#include <cmp_core.h>
GP_THIRD_PARTY_INCLUDES_END

namespace gp::cooker
{

namespace
{

/// @brief Minimum block count worth fanning out onto worker threads (smaller mips encode inline).
constexpr UInt32 kMinParallelBlocks = 32u;

/// @brief Maximum worker count passed to `astcenc_context_alloc`.
constexpr UInt32 kMaxAstcThreads = 32u;

/// @brief BC7 modes tried on color images: all but 0, 2 and 3, the slow multi-subset modes of opaque blocks.
/// @details Encodes three times faster than all modes, within 0.5% of their squared error on photographed materials.
constexpr UInt8 kColorModeMaskBC7 = 0xF2u;

/// @brief BC7 modes tried on linear data such as packed masks: all but 0 and 3.
/// @details Nearly twice as fast as all modes for 1% more squared error. Mode 2 stays: without it the error grows by up
///          to 40%, because the channels of a mask do not vary together.
constexpr UInt8 kLinearModeMaskBC7 = 0xF6u;

/// @brief Quantizes a `[0, 1]` value to `UNorm8`.
/// @param[in] value Value, clamped.
/// @return Rounded byte.
[[nodiscard]] UInt8 toUNorm8(const Float32 value) noexcept
{
    return static_cast<UInt8>(std::lround(gp::math::clamp(value, 0.0f, 1.0f) * 255.0f));
}

/// @brief Converts linear texels to 8-bit RGBA, sRGB-encoding RGB when asked.
/// @param[in] texels Linear RGBA texels.
/// @param[in] texelCount Texel count.
/// @param[in] isSRGB True to apply the sRGB OETF to RGB.
/// @param[out] outBytes Receives `texelCount * 4` bytes.
void toRGBA8(
    const Float32* const texels, const USize texelCount, const bool isSRGB, gp::Vector<UInt8>& outBytes
) noexcept
{
    outBytes.resize(texelCount * 4u);
    for (USize i = 0u; i < texelCount * 4u; ++i)
    {
        const bool isColor = isSRGB && (i % 4u) != 3u;
        outBytes[i] =
            toUNorm8(isColor ? math::ColorTransfer::encodeSRGB(gp::math::clamp(texels[i], 0.0f, 1.0f)) : texels[i]);
    }
}

/// @brief Converts linear texels to little-endian RGBA binary16.
/// @param[in] texels Linear RGBA texels.
/// @param[in] texelCount Texel count.
/// @param[in] shouldClampNegative True to clamp below zero (unsigned float formats).
/// @param[out] outHalves Receives `texelCount * 4` halves.
void toRGBA16F(
    const Float32* const texels, const USize texelCount, const bool shouldClampNegative, gp::Vector<UInt16>& outHalves
) noexcept
{
    outHalves.resize(texelCount * 4u);
    for (USize i = 0u; i < texelCount * 4u; ++i)
    {
        outHalves[i] = simd::detail::halfFromFloat(shouldClampNegative ? gp::math::max(texels[i], 0.0f) : texels[i]);
    }
}

/// @brief Copies one 4x4 RGBA block from `texels`, repeating the last row/column on partial edge blocks.
/// @tparam InValue Channel storage type (`UInt8` or `UInt16`).
/// @param[in] texels `width * height * 4` source values.
/// @param[in] width Image width.
/// @param[in] height Image height.
/// @param[in] blockX Block column index.
/// @param[in] blockY Block row index.
/// @param[out] outBlock Receives 16 RGBA texels (`64` values).
template <typename InValue>
void extractBlock4x4(
    const InValue* const texels,
    const UInt32 width,
    const UInt32 height,
    const UInt32 blockX,
    const UInt32 blockY,
    InValue (&outBlock)[16u * 4u]
) noexcept
{
    for (UInt32 i = 0u; i < 16u; ++i)
    {
        const UInt32 x = gp::math::min(blockX * 4u + (i % 4u), width - 1u);
        const UInt32 y = gp::math::min(blockY * 4u + (i / 4u), height - 1u);
        gp::memory::copyMemory(
            &outBlock[i * 4u], &texels[(static_cast<USize>(y) * width + x) * 4u], sizeof(InValue) * 4u
        );
    }
}

/// @brief Runs a block-range encoder inline or across `jobSystem` via `ParallelFor`.
/// @details Uses `FiberStackTier::Large512KiB` so third-party block codecs never overflow a 64 KiB standard fiber.
/// @tparam InEncodeRange Callable `(UInt32 startBlock, UInt32 blockCount) -> bool`.
/// @param[in] totalBlocks Number of blocks in the mip.
/// @param[in] minBatchSize Minimum blocks per worker batch.
/// @param[in,out] jobSystem Optional job system; nullptr runs on the calling thread.
/// @param[in] encodeRange Per-batch encoding functor (must be thread-safe across disjoint block ranges).
/// @return False if any batch reported an encoding error.
template <typename InEncodeRange>
[[nodiscard]] bool dispatchBlockRanges(
    const UInt32 totalBlocks,
    const UInt32 minBatchSize,
    gp::thread::JobSystem* const jobSystem,
    const InEncodeRange& encodeRange
) noexcept
{
    if (totalBlocks == 0u)
    {
        return true;
    }

    if (jobSystem == nullptr || !jobSystem->isInitialized() || totalBlocks < kMinParallelBlocks)
    {
        return encodeRange(0u, totalBlocks);
    }

    struct BatchContext
    {
        const InEncodeRange* encodeRange{ nullptr };
        gp::thread::Atomic<UInt32> hasFailure{ 0u };
    };

    BatchContext context{};
    context.encodeRange = &encodeRange;

    gp::thread::ParallelForDesc desc{};
    desc.elementCount = totalBlocks;
    desc.minBatchSize = minBatchSize;
    desc.strategy = gp::thread::JobSplitStrategy::Adaptive;
    desc.priority = gp::thread::JobPriority::Normal;
    desc.stackTier = gp::thread::FiberStackTier::Large512KiB;

    const gp::thread::JobSystemResult result = gp::thread::ParallelFor::dispatchWithDesc(
        *jobSystem,
        desc,
        [](const UInt32 startIndex, const UInt32 count, void* const userData, const gp::thread::JobContext&) -> void
    {
        BatchContext& ctx = *static_cast<BatchContext*>(userData);
        if (!(*ctx.encodeRange)(startIndex, count))
        {
            ctx.hasFailure.store(1u);
        }
    },
        &context
    );

    if (result != gp::thread::JobSystemResult::Success)
    {
        return encodeRange(0u, totalBlocks);
    }
    return context.hasFailure.load() == 0u;
}

/// @brief Encodes every 4x4 block of an RGBA image through a per-block callback, parallelized on `jobSystem`.
/// @tparam InValue Source channel type (`UInt8` or `UInt16`).
/// @tparam InEncode Callable `(const InValue* block16x4, UInt8* outBlock) -> bool`.
/// @param[in] texels `width * height * 4` source values.
/// @param[in] width Image width.
/// @param[in] height Image height.
/// @param[in] blockBytes Encoded block size.
/// @param[in] minBatchSize Minimum blocks per worker batch.
/// @param[in,out] jobSystem Optional job system.
/// @param[out] outBytes Receives the blocks, row-major.
/// @param[in] encodeBlock Per-block encoder callback.
/// @return False if any block failed.
template <typename InValue, typename InEncode>
[[nodiscard]] bool encodeBlocks(
    const InValue* const texels,
    const UInt32 width,
    const UInt32 height,
    const UInt32 blockBytes,
    const UInt32 minBatchSize,
    gp::thread::JobSystem* const jobSystem,
    gp::Vector<UInt8>& outBytes,
    const InEncode& encodeBlock
) noexcept
{
    const UInt32 blocksX = (width + 3u) / 4u;
    const UInt32 blocksY = (height + 3u) / 4u;
    const UInt32 totalBlocks = blocksX * blocksY;
    outBytes.resize(static_cast<USize>(totalBlocks) * blockBytes);

    return dispatchBlockRanges(
        totalBlocks,
        minBatchSize,
        jobSystem,
        [texels, width, height, blocksX, blockBytes, &outBytes, &encodeBlock](
            const UInt32 startBlock, const UInt32 blockCount
        ) -> bool
    {
        InValue block[16u * 4u]{};
        for (UInt32 b = startBlock; b < startBlock + blockCount; ++b)
        {
            extractBlock4x4(texels, width, height, b % blocksX, b / blocksX, block);
            if (!encodeBlock(block, &outBytes[static_cast<USize>(b) * blockBytes]))
            {
                return false;
            }
        }
        return true;
    }
    );
}

/// @brief Encodes a mip to BC7 using per-batch `CMP_Core` options configured with `quality`.
/// @param[in] texels Linear RGBA texels.
/// @param[in] width Mip width.
/// @param[in] height Mip height.
/// @param[in] isSRGB True to apply sRGB encoding before compression.
/// @param[in] quality BC7 quality in `[0, 1]`.
/// @param[in,out] jobSystem Optional job system.
/// @param[out] outBytes Receives 16 bytes per 4x4 block.
/// @return False if options creation or block compression failed.
[[nodiscard]] bool encodeBC7(
    const Float32* const texels,
    const UInt32 width,
    const UInt32 height,
    const bool isSRGB,
    const Float32 quality,
    gp::thread::JobSystem* const jobSystem,
    gp::Vector<UInt8>& outBytes
) noexcept
{
    // The library fills a global table when the first options are created, and flags it ready before it is full. The
    // static runs that once, before any other thread can encode.
    static const bool s_isLibraryReady = []() -> bool
    {
        void* options = nullptr;
        return CreateOptionsBC7(&options) == 0 && DestroyOptionsBC7(options) == 0;
    }();
    if (!s_isLibraryReady)
    {
        return false;
    }

    gp::Vector<UInt8> rgba8{};
    toRGBA8(texels, static_cast<USize>(width) * static_cast<USize>(height), isSRGB, rgba8);

    const UInt32 blocksX = (width + 3u) / 4u;
    const UInt32 blocksY = (height + 3u) / 4u;
    const UInt32 totalBlocks = blocksX * blocksY;
    const Float32 clampedQuality = gp::math::clamp(quality, 0.0f, 1.0f);
    outBytes.resize(static_cast<USize>(totalBlocks) * 16u);

    const UInt8* const srcRgba = rgba8.data();
    return dispatchBlockRanges(
        totalBlocks,
        16u,
        jobSystem,
        [srcRgba, width, height, blocksX, clampedQuality, isSRGB, &outBytes](
            const UInt32 startBlock, const UInt32 blockCount
        ) -> bool
    {
        void* options = nullptr;
        if (CreateOptionsBC7(&options) != 0 || options == nullptr)
        {
            return false;
        }
        SetQualityBC7(options, clampedQuality);
        SetMaskBC7(options, isSRGB ? kColorModeMaskBC7 : kLinearModeMaskBC7);

        bool isSuccess = true;
        UInt8 block[16u * 4u]{};
        for (UInt32 b = startBlock; b < startBlock + blockCount; ++b)
        {
            extractBlock4x4(srcRgba, width, height, b % blocksX, b / blocksX, block);
            if (CompressBlockBC7(block, 16u, &outBytes[static_cast<USize>(b) * 16u], options) != 0)
            {
                isSuccess = false;
                break;
            }
        }
        DestroyOptionsBC7(options);
        return isSuccess;
    }
    );
}

/// @brief Encodes a mip with ARM's ASTC encoder, parallelized across `jobSystem` when available.
/// @param[in] texels Linear RGBA texels.
/// @param[in] width Mip width.
/// @param[in] height Mip height.
/// @param[in] format ASTC target format.
/// @param[in] isSRGB True to encode sRGB 8-bit values.
/// @param[in,out] jobSystem Optional job system.
/// @param[out] outBytes Receives 16 bytes per block.
/// @return False if the encoder rejected the configuration or the image.
[[nodiscard]] bool encodeASTC(
    const Float32* const texels,
    const UInt32 width,
    const UInt32 height,
    const math::PixelFormat format,
    const bool isSRGB,
    gp::thread::JobSystem* const jobSystem,
    gp::Vector<UInt8>& outBytes
) noexcept
{
    const math::PixelFormatInfo& info = math::getPixelFormatInfo(format);
    const bool isHDR = info.isHDR;
    const astcenc_profile profile = isHDR ? ASTCENC_PRF_HDR : (isSRGB ? ASTCENC_PRF_LDR_SRGB : ASTCENC_PRF_LDR);

    astcenc_config config{};
    if (astcenc_config_init(profile, info.blockSizeX, info.blockSizeY, 1u, ASTCENC_PRE_MEDIUM, 0u, &config) !=
        ASTCENC_SUCCESS)
    {
        return false;
    }

    const UInt64 totalBlocks = info.getBlockCountForWidth(width) * info.getBlockCountForHeight(height);
    const bool useParallel = jobSystem != nullptr && jobSystem->isInitialized() && totalBlocks >= kMinParallelBlocks &&
                             jobSystem->getTotalWorkerSlotCount() > 1u;
    const UInt32 threadCount = useParallel ? gp::math::min(jobSystem->getTotalWorkerSlotCount(), kMaxAstcThreads) : 1u;

    astcenc_context* context = nullptr;
    if (astcenc_context_alloc(&config, threadCount, &context) != ASTCENC_SUCCESS)
    {
        return false;
    }

    gp::Vector<UInt8> bytes{};
    gp::Vector<Float32> floats{};
    void* slice = nullptr;
    astcenc_image image{ width, height, 1u, isHDR ? ASTCENC_TYPE_F32 : ASTCENC_TYPE_U8, &slice };
    if (isHDR)
    {
        floats.resize(static_cast<USize>(width) * height * 4u);
        gp::memory::copyMemory(floats.data(), texels, floats.size() * sizeof(Float32));
        slice = floats.data();
    }
    else
    {
        toRGBA8(texels, static_cast<USize>(width) * height, isSRGB, bytes);
        slice = bytes.data();
    }

    const astcenc_swizzle swizzle{ ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A };
    outBytes.resize(info.get2DTextureMipSizeInBytes(width, height, 0u));

    bool isSuccess = false;
    if (threadCount == 1u)
    {
        isSuccess =
            astcenc_compress_image(context, &image, &swizzle, outBytes.data(), outBytes.size(), 0u) == ASTCENC_SUCCESS;
    }
    else
    {
        struct AstcJobData
        {
            astcenc_context* context{ nullptr };
            astcenc_image* image{ nullptr };
            const astcenc_swizzle* swizzle{ nullptr };
            UInt8* outData{ nullptr };
            USize outSize{ 0u };
            gp::thread::Atomic<UInt32> hasFailure{ 0u };
        };

        AstcJobData jobData{};
        jobData.context = context;
        jobData.image = &image;
        jobData.swizzle = &swizzle;
        jobData.outData = outBytes.data();
        jobData.outSize = outBytes.size();

        gp::thread::ParallelForDesc desc{};
        desc.elementCount = threadCount;
        desc.minBatchSize = 1u;
        desc.maxBatchCount = threadCount;
        desc.strategy = gp::thread::JobSplitStrategy::FixedBatchSize;
        desc.priority = gp::thread::JobPriority::Normal;
        desc.stackTier = gp::thread::FiberStackTier::Large512KiB;

        const gp::thread::JobSystemResult result = gp::thread::ParallelFor::dispatchWithDesc(
            *jobSystem,
            desc,
            [](const UInt32 startIndex, const UInt32 count, void* const userData, const gp::thread::JobContext&) -> void
        {
            AstcJobData& data = *static_cast<AstcJobData*>(userData);
            for (UInt32 threadIndex = startIndex; threadIndex < startIndex + count; ++threadIndex)
            {
                if (astcenc_compress_image(
                        data.context, data.image, data.swizzle, data.outData, data.outSize, threadIndex
                    ) != ASTCENC_SUCCESS)
                {
                    data.hasFailure.store(1u);
                }
            }
        },
            &jobData
        );

        isSuccess = (result == gp::thread::JobSystemResult::Success) && (jobData.hasFailure.load() == 0u);
    }

    astcenc_context_free(context);
    return isSuccess;
}

}   // namespace

bool encodeTexels(
    const Float32* const texels,
    const UInt32 width,
    const UInt32 height,
    const math::PixelFormat format,
    const bool isSRGB,
    gp::Vector<UInt8>& outBytes,
    const Float32 quality,
    gp::thread::JobSystem* const jobSystem
) noexcept
{
    const USize texelCount = static_cast<USize>(width) * static_cast<USize>(height);
    gp::Vector<UInt8> rgba8{};
    gp::Vector<UInt16> rgba16f{};
    switch (format)
    {
    case math::PixelFormat::R8G8B8A8_UNorm:
        toRGBA8(texels, texelCount, isSRGB, outBytes);
        return true;
    case math::PixelFormat::R16G16B16A16_Float:
        toRGBA16F(texels, texelCount, false, rgba16f);
        outBytes.resize(texelCount * 8u);
        gp::memory::copyMemory(
            outBytes.data(), rgba16f.data(), outBytes.size()
        );   // Little-endian hosts only, like the runtime.
        return true;
    case math::PixelFormat::BC7_UNorm:
        return encodeBC7(texels, width, height, isSRGB, quality, jobSystem, outBytes);
    case math::PixelFormat::BC5_UNorm:
        toRGBA8(texels, texelCount, false, rgba8);
        return encodeBlocks(
            rgba8.data(),
            width,
            height,
            16u,
            64u,
            jobSystem,
            outBytes,
            [](const UInt8* const block, UInt8* const outBlock) -> bool
        {
            UInt8 red[16]{};
            UInt8 green[16]{};
            for (UInt32 i = 0u; i < 16u; ++i)
            {
                red[i] = block[i * 4u];
                green[i] = block[i * 4u + 1u];
            }
            return CompressBlockBC5(red, 4u, green, 4u, outBlock, nullptr) == 0;
        }
        );
    case math::PixelFormat::BC4_UNorm:
        toRGBA8(texels, texelCount, false, rgba8);
        return encodeBlocks(
            rgba8.data(),
            width,
            height,
            8u,
            64u,
            jobSystem,
            outBytes,
            [](const UInt8* const block, UInt8* const outBlock) -> bool
        {
            UInt8 red[16]{};
            for (UInt32 i = 0u; i < 16u; ++i)
            {
                red[i] = block[i * 4u];
            }
            return CompressBlockBC4(red, 4u, outBlock, nullptr) == 0;
        }
        );
    case math::PixelFormat::BC6H_UFloat:
        toRGBA16F(texels, texelCount, true, rgba16f);
        return encodeBlocks(
            rgba16f.data(),
            width,
            height,
            16u,
            16u,
            jobSystem,
            outBytes,
            [](const UInt16* const block, UInt8* const outBlock) -> bool
        {
            UInt16 rgb[16u * 3u]{};
            for (UInt32 i = 0u; i < 16u; ++i)
            {
                gp::memory::copyMemory(&rgb[i * 3u], &block[i * 4u], sizeof(UInt16) * 3u);
            }
            return CompressBlockBC6(rgb, 12u, outBlock, nullptr) == 0;
        }
        );
    case math::PixelFormat::ASTC_4x4_UNorm:
    case math::PixelFormat::ASTC_6x6_UNorm:
    case math::PixelFormat::ASTC_8x8_UNorm:
    case math::PixelFormat::ASTC_10x10_UNorm:
    case math::PixelFormat::ASTC_12x12_UNorm:
    case math::PixelFormat::ASTC_4x4_Float:
        return encodeASTC(texels, width, height, format, isSRGB, jobSystem, outBytes);
    default:
        break;
    }
    return false;
}

}   // namespace gp::cooker
