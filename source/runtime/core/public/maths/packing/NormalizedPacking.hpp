// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "CoreMinimal.hpp"
#include "templates/NumericLimits.hpp"

namespace gp::math
{

/// @brief Quantizes a float in `[0, 1]` to an unsigned normalized integer (`UNorm8`, `UNorm16`, ...).
/// @details Follows the D3D/Vulkan conversion rules, so the GPU decodes the bits back to the same value:
///          clamp to `[0, 1]`, scale by `2^N - 1`, round to nearest. NaN encodes to 0.
/// @tparam InIntType Unsigned storage type; its bit width defines `N`.
/// @param[in] value Value to quantize; out-of-range values are clamped.
/// @return The quantized value.
template <concepts::IsUnsignedIntegral InIntType>
[[nodiscard]] constexpr InIntType toUNorm(const Float32 value) noexcept
{
    static_assert(sizeof(InIntType) <= 2, "Float32 cannot represent 2^N - 1 exactly beyond 16 bits.");
    constexpr Float32 kMaxValue = static_cast<Float32>(gp::NumericLimits<InIntType>::max());

    // NaN fails every comparison, so it falls through to 0.
    const Float32 clamped = value > 0.0f ? (value < 1.0f ? value : 1.0f) : 0.0f;
    return static_cast<InIntType>(clamped * kMaxValue + 0.5f);
}

/// @brief Expands an unsigned normalized integer back to a float in `[0, 1]`.
/// @tparam InIntType Unsigned storage type; its bit width defines `N`.
/// @param[in] bits Quantized value.
/// @return `bits / (2^N - 1)`.
template <concepts::IsUnsignedIntegral InIntType>
[[nodiscard]] constexpr Float32 fromUNorm(const InIntType bits) noexcept
{
    constexpr Float32 kMaxValue = static_cast<Float32>(gp::NumericLimits<InIntType>::max());
    return static_cast<Float32>(bits) / kMaxValue;
}

/// @brief Quantizes a float in `[-1, 1]` to a signed normalized integer (`SNorm8`, `SNorm16`, ...).
/// @details Follows the D3D/Vulkan conversion rules: clamp to `[-1, 1]`, scale by `2^(N-1) - 1`, round to nearest
///          (away from zero on ties). The most negative integer is never produced, so the encoding is symmetric
///          and `0.0f` maps exactly to 0. NaN encodes to 0.
/// @tparam InIntType Signed storage type; its bit width defines `N`.
/// @param[in] value Value to quantize; out-of-range values are clamped.
/// @return The quantized value.
template <concepts::IsSignedIntegral InIntType>
[[nodiscard]] constexpr InIntType toSNorm(const Float32 value) noexcept
{
    static_assert(sizeof(InIntType) <= 2, "Float32 cannot represent 2^N - 1 exactly beyond 16 bits.");
    constexpr Float32 kMaxValue = static_cast<Float32>(gp::NumericLimits<InIntType>::max());

    // NaN fails every comparison, so it falls through to 0.
    const Float32 clamped = value > -1.0f ? (value < 1.0f ? value : 1.0f) : (value <= -1.0f ? -1.0f : 0.0f);
    const Float32 scaled = clamped * kMaxValue;
    return static_cast<InIntType>(scaled >= 0.0f ? scaled + 0.5f : scaled - 0.5f);
}

/// @brief Expands a signed normalized integer back to a float in `[-1, 1]`.
/// @details The most negative integer (never produced by `toSNorm`) decodes to `-1`, as on the GPU.
/// @tparam InIntType Signed storage type; its bit width defines `N`.
/// @param[in] bits Quantized value.
/// @return `max(bits / (2^(N-1) - 1), -1)`.
template <concepts::IsSignedIntegral InIntType>
[[nodiscard]] constexpr Float32 fromSNorm(const InIntType bits) noexcept
{
    constexpr Float32 kMaxValue = static_cast<Float32>(gp::NumericLimits<InIntType>::max());

    const Float32 value = static_cast<Float32>(bits) / kMaxValue;
    return value < -1.0f ? -1.0f : value;
}

}   // namespace gp::math
