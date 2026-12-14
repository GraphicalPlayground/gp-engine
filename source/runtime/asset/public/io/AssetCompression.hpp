// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Asset.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"

namespace gp::asset
{

/// @brief Default zstd compression level for cooked streaming payloads (balanced ratio and decode speed).
inline constexpr Int32 kDefaultZstdCompressionLevel = 3;

/// @brief Compresses `rawBytes` into a single standalone zstd frame.
/// @details Intended for cook-time per-page or per-chunk compression. The output frame embeds its exact content size
///          so decoders can validate the decompressed byte count against `expectedRawSize`.
/// @param[in] rawBytes Uncompressed source bytes (must be non-empty).
/// @param[out] outCompressed Receives the standalone zstd frame on success; cleared on failure.
/// @param[in] compressionLevel Zstd compression level (default `kDefaultZstdCompressionLevel`).
/// @return True on success, false if `rawBytes` is empty or zstd reports an error.
[[nodiscard]] GP_ASSET_API bool compressZstd(
    gp::ConstVectorView<UInt8> rawBytes,
    gp::Vector<UInt8>& outCompressed,
    Int32 compressionLevel = kDefaultZstdCompressionLevel
) noexcept;

/// @brief Decompresses a single standalone zstd frame into `outRaw` and verifies its exact decoded size.
/// @details Allocates `expectedRawSize` bytes once and decodes directly into it. Fails if the frame is corrupt,
///          truncated, or expands to any size other than `expectedRawSize`.
/// @param[in] storedBytes Compressed zstd frame bytes (must be non-empty).
/// @param[in] expectedRawSize Expected uncompressed byte count (must be greater than zero).
/// @param[out] outRaw Receives the exact `expectedRawSize` decoded bytes on success; cleared on failure.
/// @return True on success, false on invalid inputs, corrupt frame, or size mismatch.
[[nodiscard]] GP_ASSET_API bool
    decompressZstd(gp::ConstVectorView<UInt8> storedBytes, UInt64 expectedRawSize, gp::Vector<UInt8>& outRaw) noexcept;

}   // namespace gp::asset
