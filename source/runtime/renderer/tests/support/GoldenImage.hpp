// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"                   // IWYU pragma: keep

namespace gp::renderer::tests
{

/// @brief How far a rendered image may drift from its golden before the comparison fails.
/// @details GPU output is not bit-exact across drivers or across async-compute interleavings (atomics in the light
///          grid and the luminance histogram), so a pixel only counts as different past `channelThreshold`, and the
///          image fails only when more than `maxDifferingFraction` of its pixels differ.
struct GoldenTolerance
{
    /// @brief Largest per-channel difference (0..255) that still counts as equal.
    gp::UInt32 channelThreshold{ 8u };

    /// @brief Largest fraction of differing pixels that still passes.
    gp::Float32 maxDifferingFraction{ 0.005f };
};

/// @brief Outcome of `compareWithGolden`.
struct GoldenComparison
{
    /// @brief True when no golden existed and the image was recorded as the new one.
    bool isRecorded{ false };

    /// @brief True when the image is within tolerance of the golden (always true when recorded).
    bool isMatch{ false };

    /// @brief Pixels whose largest channel difference exceeds the threshold.
    gp::UInt32 differingPixelCount{ 0u };

    /// @brief Largest channel difference over the whole image.
    gp::UInt32 maxChannelDelta{ 0u };
};

/// @brief Compares an RGBA8 image with `tests/integration/golden/<name>.png`, recording it when the golden is absent.
/// @details The rendered image is always written to `<repo>/.cache/renderer-golden/<name>.png`, and on a mismatch a
///          difference image (`<name>.diff.png`, red where pixels differ) next to it, so a failure can be inspected.
///          To accept a new look, delete the golden and run the test again.
/// @param[in] name File stem, unique per test case.
/// @param[in] rgba Tightly packed RGBA8 pixels, `width * height * 4` bytes.
/// @param[in] width Image width.
/// @param[in] height Image height.
/// @param[in] tolerance Accepted drift.
/// @param[out] outComparison Receives the counters.
/// @return False when a file could not be read or written; the cause is reported to GoogleTest.
[[nodiscard]] bool compareWithGolden(
    gp::StringView name,
    gp::ConstVectorView<gp::UInt8> rgba,
    gp::UInt32 width,
    gp::UInt32 height,
    const GoldenTolerance& tolerance,
    GoldenComparison& outComparison
) noexcept;

/// @brief Counts the distinct RGB colors of an RGBA8 image, saturating at `limit`.
/// @details A cheap "did anything render" check: a black or flat frame has one color, a lit scene hundreds.
/// @param[in] rgba Tightly packed RGBA8 pixels.
/// @param[in] limit Count at which to stop.
/// @return Distinct colors, at most `limit`.
[[nodiscard]] gp::UInt32 countDistinctColors(gp::ConstVectorView<gp::UInt8> rgba, gp::UInt32 limit) noexcept;

}   // namespace gp::renderer::tests
