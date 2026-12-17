// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "geometry/VertexStreams.hpp"
#include "maths/packing/NormalizedPacking.hpp"
#include "maths/packing/OctahedralPacking.hpp"
#include "maths/vector/Vector2.hpp"
#include "maths/vector/Vector3.hpp"
#include "maths/vector/Vector4.hpp"
#include <type_traits>

namespace gp::rendercore
{

/// @brief Affine map from a section's `UNorm16` UVs back to real texture coordinates (16 bytes, one `float4`).
/// @details `uv = unorm * scale + bias`: one `fma` in the vertex shader. `bias` is the minimum of the section's UV
///          bounding box and `scale` its size, so the 16 bits are spent on the range actually used. This keeps a
///          uniform `range / 65535` step even on tiled UVs, where `Float16` would lose precision.
struct UVScaleBias
{
public:
    Float32 scaleU{ 1.0f };   //<! U range of the section.
    Float32 scaleV{ 1.0f };   //<! V range of the section.
    Float32 biasU{ 0.0f };    //<! Minimum U of the section.
    Float32 biasV{ 0.0f };    //<! Minimum V of the section.
};

static_assert(sizeof(UVScaleBias) == 16, "UVScaleBias must be one float4.");
static_assert(std::is_trivially_copyable_v<UVScaleBias>);

/// @brief Mask of the bit of `VertexTangentFrame::tangent.x` that stores the bitangent sign.
inline constexpr Int16 kBitangentSignBit = 1;

/// @brief Packs a tangent frame into the 8-byte `TangentFrame` stream element.
/// @details Both vectors are octahedral-encoded to `SNorm16x2`. The bitangent sign (`bitangent = sign * cross(n, t)`)
///          replaces the least significant bit of `tangent.x`: set means `-1`. Losing that bit moves the tangent by
///          at most `1 / 32767` in octahedral space, far below the encoding error, and saves a whole component.
/// @param[in] normal Unit normal.
/// @param[in] tangent Unit tangent.
/// @param[in] bitangentSign Handedness of the frame; negative values mean `-1`, everything else `+1`.
/// @return The packed frame.
[[nodiscard]] constexpr VertexTangentFrame packTangentFrame(
    const math::Vector3<Float32>& normal, const math::Vector3<Float32>& tangent, const Float32 bitangentSign
) noexcept
{
    VertexTangentFrame frame{ math::encodeOct16(normal), math::encodeOct16(tangent) };
    const Int16 signBit = bitangentSign < 0.0f ? kBitangentSignBit : Int16{ 0 };
    frame.tangent.x = static_cast<Int16>((frame.tangent.x & ~kBitangentSignBit) | signBit);
    return frame;
}

/// @brief Decodes the unit normal of a packed tangent frame.
/// @param[in] frame Packed frame.
/// @return Unit normal.
[[nodiscard]] inline math::Vector3<Float32> unpackNormal(const VertexTangentFrame frame) noexcept
{
    return math::decodeOct16(frame.normal);
}

/// @brief Decodes the unit tangent of a packed tangent frame.
/// @details The sign bit is decoded as part of `tangent.x`; its effect is within the octahedral quantization error.
/// @param[in] frame Packed frame.
/// @return Unit tangent.
[[nodiscard]] inline math::Vector3<Float32> unpackTangent(const VertexTangentFrame frame) noexcept
{
    return math::decodeOct16(frame.tangent);
}

/// @brief Decodes the bitangent sign of a packed tangent frame.
/// @param[in] frame Packed frame.
/// @return `-1.0f` or `+1.0f`.
[[nodiscard]] constexpr Float32 unpackBitangentSign(const VertexTangentFrame frame) noexcept
{
    return (frame.tangent.x & kBitangentSignBit) != 0 ? -1.0f : 1.0f;
}

/// @brief Builds the scale/bias mapping a section's UV bounding box onto `[0, 1]^2`.
/// @details A zero-size axis keeps a scale of `1`: every packed value is `0` there, so the decode returns `bias`.
/// @param[in] minUV Component-wise minimum UV of the section.
/// @param[in] maxUV Component-wise maximum UV of the section.
/// @return The section's scale/bias.
[[nodiscard]] constexpr UVScaleBias
    computeUVScaleBias(const math::Vector2<Float32>& minUV, const math::Vector2<Float32>& maxUV) noexcept
{
    const Float32 rangeU = maxUV.x - minUV.x;
    const Float32 rangeV = maxUV.y - minUV.y;
    return UVScaleBias{ rangeU > 0.0f ? rangeU : 1.0f, rangeV > 0.0f ? rangeV : 1.0f, minUV.x, minUV.y };
}

/// @brief Quantizes a UV to the `UV0` / `UV1` stream element.
/// @param[in] uv Texture coordinate inside the section UV bounding box.
/// @param[in] scaleBias The section's scale/bias.
/// @return The packed UV; coordinates outside the box are clamped.
[[nodiscard]] constexpr VertexUV packUV(const math::Vector2<Float32>& uv, const UVScaleBias& scaleBias) noexcept
{
    return VertexUV{ math::toUNorm<UInt16>((uv.x - scaleBias.biasU) / scaleBias.scaleU),
                     math::toUNorm<UInt16>((uv.y - scaleBias.biasV) / scaleBias.scaleV) };
}

/// @brief Decodes a packed UV, exactly as the vertex shader does.
/// @param[in] packed Packed UV.
/// @param[in] scaleBias The section's scale/bias.
/// @return Texture coordinate.
[[nodiscard]] constexpr math::Vector2<Float32> unpackUV(const VertexUV packed, const UVScaleBias& scaleBias) noexcept
{
    return math::Vector2<Float32>{ math::fromUNorm(packed.u) * scaleBias.scaleU + scaleBias.biasU,
                                   math::fromUNorm(packed.v) * scaleBias.scaleV + scaleBias.biasV };
}

/// @brief Quantizes a linear RGBA color to the `Color` stream element.
/// @param[in] color Linear color, each channel in `[0, 1]` (clamped).
/// @return The packed color.
[[nodiscard]] constexpr VertexColor packColor(const math::Vector4<Float32>& color) noexcept
{
    return VertexColor{ math::toUNorm<UInt8>(color.x),
                        math::toUNorm<UInt8>(color.y),
                        math::toUNorm<UInt8>(color.z),
                        math::toUNorm<UInt8>(color.w) };
}

/// @brief Quantizes four joint influences to the `Skin` stream element.
/// @details Negative weights count as zero and the rest are normalized, so the four `UNorm16` weights always sum to
///          exactly 65535: the rounding remainder goes to the largest weight. A vertex without any positive weight
///          binds fully to its first joint, so the skinning shader never divides by zero.
/// @param[in] joints Palette indices (rounded and clamped to `[0, 65535]`).
/// @param[in] weights Influence weights, any scale.
/// @return The packed skin element.
[[nodiscard]] constexpr VertexSkin
    packVertexSkin(const math::Vector4<Float32>& joints, const math::Vector4<Float32>& weights) noexcept
{
    constexpr UInt32 kWeightTotal = 65535u;
    VertexSkin skin{};
    Float32 positive[4]{};
    Float32 sum = 0.0f;
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        const Float32 joint = joints[static_cast<Int32>(i)];
        skin.joints[i] = (joint <= 0.0f)       ? UInt16{ 0u }
                         : (joint >= 65535.0f) ? UInt16{ 65535u }
                                               : static_cast<UInt16>(joint + 0.5f);
        positive[i] = (weights[static_cast<Int32>(i)] > 0.0f) ? weights[static_cast<Int32>(i)] : 0.0f;
        sum += positive[i];
    }
    if (!(sum > 0.0f))
    {
        skin.weights[0] = static_cast<UInt16>(kWeightTotal);
        return skin;
    }

    UInt32 total = 0u;
    UInt32 largest = 0u;
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        const UInt32 quantized = static_cast<UInt32>(positive[i] / sum * static_cast<Float32>(kWeightTotal) + 0.5f);
        skin.weights[i] = static_cast<UInt16>(quantized < kWeightTotal ? quantized : kWeightTotal);
        total += skin.weights[i];
        largest = (positive[i] > positive[largest]) ? i : largest;
    }
    skin.weights[largest] = static_cast<UInt16>(
        static_cast<Int32>(skin.weights[largest]) + (static_cast<Int32>(kWeightTotal) - static_cast<Int32>(total))
    );
    return skin;
}

}   // namespace gp::rendercore
