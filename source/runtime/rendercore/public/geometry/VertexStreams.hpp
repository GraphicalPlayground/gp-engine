// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/packing/OctahedralPacking.hpp"
#include "maths/vector/Vector3.hpp"
#include "templates/Enums.hpp"
#include <type_traits>

namespace gp::rendercore
{

/// @brief Identifies one split vertex stream (ADR-0066, D9).
/// @details Streams are stored Structure-of-Arrays: each stream is its own tightly packed array (one buffer per
///          stream kind in the `GeometryPool`), and shaders pull them by vertex index. Position-only passes (depth,
///          shadow, Hi-Z, BLAS build) therefore read 12 bytes per vertex instead of a whole interleaved vertex.
/// @note The enumerator values are serialized (stream index in `MeshStreamTable`, bit index in `VertexStreamMask`)
///       and mirrored in `RenderCoreLayouts.hlsli`; never reorder them.
enum class VertexStream : UInt8
{
    Position = 0,       //<! `VertexPosition`, required.
    TangentFrame = 1,   //<! `VertexTangentFrame`, required.
    UV0 = 2,            //<! `VertexUV`, required.
    UV1 = 3,            //<! `VertexUV`, optional.
    Color = 4,          //<! `VertexColor`, optional.
    Skin = 5,           //<! `VertexSkin`, optional (reserved for GPU skinning).
    Count = 6           //<! Number of stream kinds.
};

/// @brief Number of vertex stream kinds.
inline constexpr UInt32 kVertexStreamCount = static_cast<UInt32>(VertexStream::Count);

/// @brief Set of vertex streams present in a mesh; bit `i` is `VertexStream(i)`.
enum class VertexStreamMask : UInt8
{
    None = 0x00,
    Position = 1u << 0u,
    TangentFrame = 1u << 1u,
    UV0 = 1u << 2u,
    UV1 = 1u << 3u,
    Color = 1u << 4u,
    Skin = 1u << 5u,
    Required = Position | TangentFrame | UV0   //<! Streams every cooked mesh carries.
};

/// @brief Index element type of a mesh's index stream.
enum class IndexFormat : UInt8
{
    UInt16 = 0,   //<! 2-byte indices; only valid when every LOD has at most 65535 vertices.
    UInt32 = 1    //<! 4-byte indices.
};

/// @brief `Position` stream element: exact object-space position (12 bytes, `Float32x3`).
/// @details Kept unquantized so the stream is directly usable as a ray-tracing BLAS vertex buffer.
using VertexPosition = math::Vector3<Float32>;

/// @brief `TangentFrame` stream element: octahedral normal and tangent (8 bytes, `SNorm16x2` x 2).
/// @details The bitangent handedness lives in the least significant bit of `tangent.x` (set means `-1`), so the
///          whole frame fits in 8 bytes; see `VertexPacking.hpp`.
struct VertexTangentFrame
{
public:
    math::Oct16 normal{};    //<! Octahedral unit normal.
    math::Oct16 tangent{};   //<! Octahedral unit tangent; LSB of `x` holds the bitangent sign.

public:
    /// @brief Compares both vectors bit for bit.
    /// @param[in] other Value to compare against.
    /// @return True if both encoded vectors are equal.
    [[nodiscard]] constexpr bool operator==(const VertexTangentFrame& other) const noexcept = default;
};

/// @brief `UV0` / `UV1` stream element: texture coordinate quantized over its section's UV range (4 bytes,
///        `UNorm16x2`).
/// @details Decoded as `uv = unorm * scale + bias` with the section's `UVScaleBias`.
struct VertexUV
{
public:
    UInt16 u{ 0u };   //<! `UNorm16` U coordinate inside the section UV range.
    UInt16 v{ 0u };   //<! `UNorm16` V coordinate inside the section UV range.

public:
    /// @brief Compares both coordinates bit for bit.
    /// @param[in] other Value to compare against.
    /// @return True if both coordinates are equal.
    [[nodiscard]] constexpr bool operator==(const VertexUV& other) const noexcept = default;
};

/// @brief `Color` stream element: linear RGBA vertex color (4 bytes, `UNorm8x4`).
struct VertexColor
{
public:
    UInt8 r{ 0u };   //<! Red, `UNorm8`.
    UInt8 g{ 0u };   //<! Green, `UNorm8`.
    UInt8 b{ 0u };   //<! Blue, `UNorm8`.
    UInt8 a{ 0u };   //<! Alpha, `UNorm8`.

public:
    /// @brief Compares all channels bit for bit.
    /// @param[in] other Value to compare against.
    /// @return True if all channels are equal.
    [[nodiscard]] constexpr bool operator==(const VertexColor& other) const noexcept = default;
};

/// @brief `Skin` stream element: four joint influences (16 bytes, `UInt16x4` joints + `UNorm16x4` weights).
/// @note Written by the mesh cooker from glTF `JOINTS_0` / `WEIGHTS_0` (`packVertexSkin`); read by `SkinVertices.hlsl`.
struct VertexSkin
{
public:
    UInt16 joints[4]{};    //<! Indices into the instance's bone palette.
    UInt16 weights[4]{};   //<! `UNorm16` weights; they sum to 65535 after cooking.
};

/// @brief Byte stride of one element of a vertex stream.
/// @param[in] stream Stream kind; must not be `VertexStream::Count`.
/// @return Element size in bytes, or `0` for `VertexStream::Count`.
[[nodiscard]] constexpr UInt32 getVertexStreamStride(const VertexStream stream) noexcept
{
    switch (stream)
    {
    case VertexStream::Position:
        return sizeof(VertexPosition);
    case VertexStream::TangentFrame:
        return sizeof(VertexTangentFrame);
    case VertexStream::UV0:
    case VertexStream::UV1:
        return sizeof(VertexUV);
    case VertexStream::Color:
        return sizeof(VertexColor);
    case VertexStream::Skin:
        return sizeof(VertexSkin);
    default:
        break;
    }
    return 0u;
}

/// @brief Converts a stream kind to its bit in a `VertexStreamMask`.
/// @param[in] stream Stream kind; must not be `VertexStream::Count`.
/// @return The single-bit mask for `stream`.
[[nodiscard]] constexpr VertexStreamMask toVertexStreamMask(const VertexStream stream) noexcept
{
    return static_cast<VertexStreamMask>(1u << static_cast<UInt32>(stream));
}

/// @brief Picks the smallest index format able to address `maxLodVertexCount` vertices.
/// @param[in] maxLodVertexCount Largest vertex count of any LOD (index values are relative to their LOD).
/// @return `IndexFormat::UInt16` when every index fits in 16 bits, `IndexFormat::UInt32` otherwise.
[[nodiscard]] constexpr IndexFormat selectIndexFormat(const UInt32 maxLodVertexCount) noexcept
{
    return maxLodVertexCount <= 65535u ? IndexFormat::UInt16 : IndexFormat::UInt32;
}

/// @brief Byte stride of one index.
/// @param[in] format Index format.
/// @return `2` for `IndexFormat::UInt16`, `4` for `IndexFormat::UInt32`.
[[nodiscard]] constexpr UInt32 getIndexStride(const IndexFormat format) noexcept
{
    return format == IndexFormat::UInt16 ? 2u : 4u;
}

static_assert(sizeof(VertexPosition) == 12, "Position stream must be Float32x3 (BLAS-ready).");
static_assert(sizeof(VertexTangentFrame) == 8, "TangentFrame stream must be two SNorm16x2.");
static_assert(sizeof(VertexUV) == 4, "UV stream must be UNorm16x2.");
static_assert(sizeof(VertexColor) == 4, "Color stream must be UNorm8x4.");
static_assert(sizeof(VertexSkin) == 16, "Skin stream must be UInt16x4 + UNorm16x4.");
static_assert(std::is_trivially_copyable_v<VertexPosition>);
static_assert(std::is_trivially_copyable_v<VertexTangentFrame>);
static_assert(std::is_trivially_copyable_v<VertexUV>);
static_assert(std::is_trivially_copyable_v<VertexColor>);
static_assert(std::is_trivially_copyable_v<VertexSkin>);

}   // namespace gp::rendercore

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rendercore::VertexStreamMask);
