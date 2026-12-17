// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

namespace gp::asset
{

/// @brief Builds a little-endian four-character code, so the bytes read `abcd` in a hex dump of the file.
/// @param[in] a First character.
/// @param[in] b Second character.
/// @param[in] c Third character.
/// @param[in] d Fourth character.
/// @return The packed code.
[[nodiscard]] consteval UInt32 makeFourCC(const char a, const char b, const char c, const char d) noexcept
{
    return static_cast<UInt32>(static_cast<UInt8>(a)) | (static_cast<UInt32>(static_cast<UInt8>(b)) << 8u) |
           (static_cast<UInt32>(static_cast<UInt8>(c)) << 16u) | (static_cast<UInt32>(static_cast<UInt8>(d)) << 24u);
}

/// @brief Kind of cooked asset; the value is also the blob's `magic` field.
enum class AssetType : UInt32
{
    Unknown = 0u,
    Mesh = makeFourCC('G', 'P', 'M', 'S'),       //<! Vertex streams, LODs, meshlets (`rendercore` layouts).
    Texture = makeFourCC('G', 'P', 'T', 'X'),    //<! Texture layout + mips.
    Material = makeFourCC('G', 'P', 'M', 'T'),   //<! `MaterialBlobData`; depends on its textures.
    Scene = makeFourCC('G', 'P', 'S', 'C'),      //<! Entity table; depends on its meshes and materials.
    Manifest = makeFourCC('G', 'P', 'M', 'F')    //<! `AssetId` -> cooked URI table.
};

/// @brief Payload type of one chunk of a cooked blob.
/// @details Values are stable on disk. Readers skip types they do not know, so new chunk kinds never break older
///          readers. `VertexStream0 + n` follows `rendercore::VertexStream`; `MipLevel0 + n` is mip `n`.
enum class ChunkType : UInt32
{
    Unknown = 0u,

    // Mesh (v1)
    MeshLayout = 1u,         //<! `rendercore::MeshLayoutHeader`.
    IndexBuffer = 4u,        //<! `UInt16` or `UInt32` indices, per `MeshLayoutHeader::indexFormat`.
    Meshlets = 5u,           //<! `rendercore::Meshlet[meshletCount]`.
    MeshletBounds = 6u,      //<! `rendercore::MeshletBounds[meshletCount]`.
    MeshletVertices = 7u,    //<! `UInt32` meshlet vertex remap.
    MeshletTriangles = 8u,   //<! `UInt8x3` local triangles, 4-byte aligned per meshlet.
    VertexStream0 = 16u,     //<! First vertex stream; 6 values reserved (`VertexStream0` .. `VertexStream0 + 5`).

    // Texture (v1)
    TextureLayout = 32u,   //<! `rendercore::TextureLayoutHeader` + `rendercore::MipEntry[mipCount]`.
    MipTail = 33u,         //<! Every mip below `kMipTailMaxBytes`, packed.

    // Material / scene / manifest (v1)
    Material = 48u,          //<! `MaterialBlobData`.
    Scene = 49u,             //<! `SceneBlobHeader` + tables (see `SceneBlob.hpp`).
    ManifestEntries = 50u,   //<! `AssetManifestEntry[]`.
    ManifestStrings = 51u,   //<! UTF-8 string pool referenced by `AssetManifestEntry`.
    MaterialShader = 52u,    //<! `MaterialShaderBlobHeader` + parameter records + names + generated HLSL.

    // Reserved for later phases (cluster LOD, distance fields, skinning)
    ClusterDag = 64u,
    ClusterPages = 65u,
    DistanceField = 66u,
    SurfaceCards = 67u,
    SkinBindPose = 68u,

    MipLevel0 = 256u   //<! Mip `n` streamed on its own is `MipLevel0 + n` (n < 32).
};

/// @brief Compression of one chunk's stored bytes.
enum class ChunkCompression : UInt32
{
    None = 0u,   //<! Stored bytes are the raw bytes.
    Zstd = 1u    //<! Stored bytes are one zstd frame of `rawSize` bytes.
};

/// @brief Scheduling priority for asynchronous asset I/O and streaming requests.
/// @details Higher numeric values are serviced first by `AssetIOThread`. Requests sharing the same priority are
///          serviced in FIFO submission order.
enum class StreamPriority : UInt8
{
    Low = 0u,       //<! Background prefetching and non-urgent streaming.
    Normal = 1u,    //<! Standard streaming priority for visible world assets.
    High = 2u,      //<! Near-camera or gameplay-important assets.
    Critical = 3u   //<! Blocking or immediate-visibility loads.
};

/// @brief Lifecycle state of a tracked asset inside `AssetStreamer`.
enum class AssetState : UInt8
{
    Unloaded = 0u,   //<! Not resident and no load in flight.
    Loading,         //<! Asynchronous I/O, dependency closure, or commit is in flight.
    Loaded,          //<! Dependencies and asset payload are committed and ready for use.
    Failed           //<! Load, validation, dependency, or handler commit failed.
};

/// @brief Returns the chunk type of vertex stream `streamIndex`.
/// @param[in] streamIndex `rendercore::VertexStream` value.
/// @return `VertexStream0 + streamIndex`.
[[nodiscard]] constexpr ChunkType makeVertexStreamChunk(const UInt32 streamIndex) noexcept
{
    return static_cast<ChunkType>(static_cast<UInt32>(ChunkType::VertexStream0) + streamIndex);
}

/// @brief Returns the chunk type of a mip stored on its own.
/// @param[in] mipIndex Mip level.
/// @return `MipLevel0 + mipIndex`.
[[nodiscard]] constexpr ChunkType makeMipLevelChunk(const UInt32 mipIndex) noexcept
{
    return static_cast<ChunkType>(static_cast<UInt32>(ChunkType::MipLevel0) + mipIndex);
}

}   // namespace gp::asset
