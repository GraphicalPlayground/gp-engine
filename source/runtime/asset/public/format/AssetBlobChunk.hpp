// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "AssetEnums.hpp"
#include "CoreMinimal.hpp"
#include <type_traits>

namespace gp::asset
{

/// @brief One 32-byte entry of a blob's chunk table: where a typed payload lives and how it is stored.
struct AssetBlobChunk
{
public:
    ChunkType type{ ChunkType::Unknown };                     //<! Payload kind; unknown kinds are skipped.
    ChunkCompression compression{ ChunkCompression::None };   //<! How the stored bytes are encoded.
    UInt64 offset{ 0u };                                      //<! File offset of the stored bytes (16-byte aligned).
    UInt64 storedSize{ 0u };                                  //<! Bytes on disk.
    UInt64 rawSize{ 0u };                                     //<! Bytes after decompression.
};

static_assert(sizeof(AssetBlobChunk) == 32, "AssetBlobChunk must be 32 bytes.");
static_assert(std::is_trivially_copyable_v<AssetBlobChunk>);

}   // namespace gp::asset
