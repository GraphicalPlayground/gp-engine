// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "GoldenImage.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/String.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "TestShaderCompiler.hpp"
#include <gtest/gtest.h>

GP_THIRD_PARTY_INCLUDES_START
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image.h>
#include <stb_image_write.h>
GP_THIRD_PARTY_INCLUDES_END

namespace gp::renderer::tests
{

namespace
{

/// @brief Builds `<root>/<folder>/<name><suffix>`.
/// @param[in] root Repository root.
/// @param[in] folder Folder below the root.
/// @param[in] name File stem.
/// @param[in] suffix Extension, dot included.
/// @return Joined path.
[[nodiscard]] gp::String makePath(
    const gp::String& root, const gp::StringView folder, const gp::StringView name, const gp::StringView suffix
) noexcept
{
    gp::String path = root;
    path.append("/");
    path.append(folder);
    path.append("/");
    path.append(name);
    path.append(suffix);
    return path;
}

/// @brief Writes an RGBA8 image as PNG.
/// @param[in] path Destination file.
/// @param[in] rgba Pixels.
/// @param[in] width Image width.
/// @param[in] height Image height.
/// @return True on success.
[[nodiscard]] bool writePng(
    const gp::String& path, const gp::UInt8* const rgba, const gp::UInt32 width, const gp::UInt32 height
) noexcept
{
    return stbi_write_png(
               path.cString(), static_cast<int>(width), static_cast<int>(height), 4, rgba, static_cast<int>(width * 4u)
           ) != 0;
}

}   // namespace

bool compareWithGolden(
    const gp::StringView name,
    const gp::ConstVectorView<gp::UInt8> rgba,
    const gp::UInt32 width,
    const gp::UInt32 height,
    const GoldenTolerance& tolerance,
    GoldenComparison& outComparison
) noexcept
{
    outComparison = GoldenComparison{};
    const gp::USize pixelCount = static_cast<gp::USize>(width) * height;
    if (rgba.size() != pixelCount * 4u)
    {
        ADD_FAILURE() << "Image of " << rgba.size() << " bytes does not match " << width << "x" << height << " RGBA8.";
        return false;
    }
    gp::String repoRoot{};
    if (!findTestRepoRoot(repoRoot))
    {
        ADD_FAILURE() << "Repository root not found above the test executable.";
        return false;
    }

    constexpr gp::StringView kActualFolder = ".cache/renderer-golden";
    constexpr gp::StringView kGoldenFolder = "source/runtime/renderer/tests/integration/golden";
    gp::String actualDir = repoRoot;
    actualDir.append("/");
    actualDir.append(kActualFolder);
    static_cast<void>(gp::platform::FileSystem::createDirectoryTree(actualDir));
    const gp::String actualPath = makePath(repoRoot, kActualFolder, name, ".png");
    if (!writePng(actualPath, rgba.data(), width, height))
    {
        ADD_FAILURE() << "Failed to write " << actualPath.cString();
        return false;
    }

    const gp::String goldenPath = makePath(repoRoot, kGoldenFolder, name, ".png");
    if (!gp::platform::FileSystem::isFile(goldenPath))
    {
        gp::String goldenDir = repoRoot;
        goldenDir.append("/");
        goldenDir.append(kGoldenFolder);
        static_cast<void>(gp::platform::FileSystem::createDirectoryTree(goldenDir));
        if (!writePng(goldenPath, rgba.data(), width, height))
        {
            ADD_FAILURE() << "Failed to record " << goldenPath.cString();
            return false;
        }
        outComparison.isRecorded = true;
        outComparison.isMatch = true;
        return true;
    }

    int goldenWidth = 0;
    int goldenHeight = 0;
    int goldenChannels = 0;
    stbi_uc* const golden = stbi_load(goldenPath.cString(), &goldenWidth, &goldenHeight, &goldenChannels, 4);
    if (golden == nullptr)
    {
        ADD_FAILURE() << "Failed to read " << goldenPath.cString();
        return false;
    }
    if (static_cast<gp::UInt32>(goldenWidth) != width || static_cast<gp::UInt32>(goldenHeight) != height)
    {
        stbi_image_free(golden);
        ADD_FAILURE() << "Golden " << goldenPath.cString() << " is " << goldenWidth << "x" << goldenHeight
                      << ", the render is " << width << "x" << height << ".";
        return false;
    }

    gp::Vector<gp::UInt8> diff(pixelCount * 4u, 0u);
    for (gp::USize pixel = 0u; pixel < pixelCount; ++pixel)
    {
        gp::UInt32 pixelDelta = 0u;
        for (gp::USize channel = 0u; channel < 4u; ++channel)
        {
            const gp::Int32 a = static_cast<gp::Int32>(rgba[pixel * 4u + channel]);
            const gp::Int32 b = static_cast<gp::Int32>(golden[pixel * 4u + channel]);
            const gp::UInt32 delta = static_cast<gp::UInt32>((a > b) ? (a - b) : (b - a));
            pixelDelta = (delta > pixelDelta) ? delta : pixelDelta;
        }
        outComparison.maxChannelDelta =
            (pixelDelta > outComparison.maxChannelDelta) ? pixelDelta : outComparison.maxChannelDelta;
        const bool isDifferent = pixelDelta > tolerance.channelThreshold;
        outComparison.differingPixelCount += isDifferent ? 1u : 0u;
        // Differences in red over a dimmed copy of the golden, so the failing region stays recognizable.
        diff[pixel * 4u + 0u] = isDifferent ? 255u : static_cast<gp::UInt8>(golden[pixel * 4u + 0u] / 3u);
        diff[pixel * 4u + 1u] = isDifferent ? 0u : static_cast<gp::UInt8>(golden[pixel * 4u + 1u] / 3u);
        diff[pixel * 4u + 2u] = isDifferent ? 0u : static_cast<gp::UInt8>(golden[pixel * 4u + 2u] / 3u);
        diff[pixel * 4u + 3u] = 255u;
    }
    stbi_image_free(golden);

    const gp::Float32 differingFraction =
        static_cast<gp::Float32>(outComparison.differingPixelCount) / static_cast<gp::Float32>(pixelCount);
    outComparison.isMatch = differingFraction <= tolerance.maxDifferingFraction;
    if (!outComparison.isMatch)
    {
        static_cast<void>(writePng(makePath(repoRoot, kActualFolder, name, ".diff.png"), diff.data(), width, height));
    }
    return true;
}

gp::UInt32 countDistinctColors(const gp::ConstVectorView<gp::UInt8> rgba, const gp::UInt32 limit) noexcept
{
    gp::Vector<gp::UInt32> colors{};
    for (gp::USize offset = 0u; offset + 3u < rgba.size() && colors.size() < limit; offset += 4u)
    {
        const gp::UInt32 color = static_cast<gp::UInt32>(rgba[offset]) |
                                 (static_cast<gp::UInt32>(rgba[offset + 1u]) << 8u) |
                                 (static_cast<gp::UInt32>(rgba[offset + 2u]) << 16u);
        bool isKnown = false;
        for (const gp::UInt32 known: colors)
        {
            if (known == color)
            {
                isKnown = true;
                break;
            }
        }
        if (!isKnown)
        {
            colors.pushBack(color);
        }
    }
    return static_cast<gp::UInt32>(colors.size());
}

}   // namespace gp::renderer::tests
