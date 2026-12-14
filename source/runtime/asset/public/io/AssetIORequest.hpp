// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "Asset.hpp"
#include "AssetEnums.hpp"
#include "AssetTypes.hpp"
#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"

namespace gp::asset
{

/// @brief Monotonic handle identifying one submitted `AssetIORequest` for cancellation and correlation.
using AssetIORequestHandle = UInt64;

/// @brief Sentinel handle returned when a request cannot be submitted.
inline constexpr AssetIORequestHandle kInvalidAssetIORequestHandle = 0ull;

/// @brief Completion outcome of an asynchronous ranged asset read.
enum class AssetIOStatus : UInt8
{
    Ok = 0u,            //<! Positional read, decompression (if any), and validation all succeeded.
    Cancelled,          //<! Request was cancelled before completion or during shutdown.
    InvalidRequest,     //<! Request had an empty URI or unsupported parameters.
    IoError,            //<! File open or positional read failed at the storage layer.
    ShortRead,          //<! Storage layer returned fewer bytes than `storedSize`.
    DecompressFailed,   //<! Zstd frame was corrupt or decompressed size did not match `rawSize`.
    ValidationFailed    //<! Compression metadata mismatch or custom payload validation rejected the bytes.
};

/// @brief Low-level outcome of a positional read from `IAssetFileReader`.
enum class AssetFileReadStatus : UInt8
{
    Ok = 0u,   //<! Read call completed (inspect `outBytesRead` to detect short reads or EOF).
    IoError    //<! File could not be opened or the OS read failed.
};

/// @brief Pluggable positional file-reader contract used by `AssetIOThread` (ADR-0060).
/// @details Production code uses the default VFS-backed reader (`VirtualFileSystem::readBytesAt` ->
/// `FileHandle::readAt`).
///          Unit tests inject a fake reader to control ordering, cancellation timing, and short reads
///          deterministically.
class GP_ASSET_API IAssetFileReader
{
public:
    /// @brief Virtual destructor.
    virtual ~IAssetFileReader() noexcept = default;

    /// @brief Reads up to `bytesToRead` bytes starting at `offset` from `uri` into `outBuffer`.
    /// @param[in] uri Logical VFS URI or test file key.
    /// @param[in] offset Absolute byte offset from the beginning of the file.
    /// @param[out] outBuffer Destination buffer of at least `bytesToRead` bytes.
    /// @param[in] bytesToRead Number of bytes requested.
    /// @param[out] outBytesRead Receives the actual byte count read (`< bytesToRead` signals a short read).
    /// @return `AssetFileReadStatus::Ok` if the read call succeeded, or `AssetFileReadStatus::IoError`.
    [[nodiscard]] virtual AssetFileReadStatus
        readAt(gp::StringView uri, UInt64 offset, void* outBuffer, USize bytesToRead, USize& outBytesRead) noexcept = 0;
};

/// @brief Result delivered to a request's completion callback once I/O, decompression, and validation finish.
struct AssetIOResult
{
public:
    AssetIORequestHandle handle{ kInvalidAssetIORequestHandle };   //<! Handle returned by `AssetIOThread::submit`.
    AssetId assetId{ kInvalidAssetId };                            //<! Asset id copied from the request.
    ChunkType chunkType{ ChunkType::Unknown };                     //<! Chunk type copied from the request.
    AssetIOStatus status{ AssetIOStatus::Ok };                     //<! Final outcome of the request.
    gp::Vector<UInt8> data{};                                      //<! Decoded payload bytes when `status == Ok`.
};

/// @brief Optional payload validator invoked on the completion worker after decompression.
/// @param[in] payload Decoded chunk bytes.
/// @param[in] userData Opaque caller context pointer from `AssetIORequest::validateUserData`.
/// @return True if the payload is valid, false to fail the request with `AssetIOStatus::ValidationFailed`.
using AssetIOValidateFn = bool (*)(gp::ConstVectorView<UInt8> payload, void* userData);

/// @brief Completion callback invoked once an `AssetIORequest` finishes or is cancelled.
/// @param[in] result Ownership of the completed result (including decoded payload bytes on success).
/// @param[in] userData Opaque caller context pointer from `AssetIORequest::userData`.
using AssetIOCompletionFn = void (*)(AssetIOResult&& result, void* userData);

/// @brief Ranged asynchronous chunk read request submitted to `AssetIOThread`.
struct AssetIORequest
{
public:
    AssetId assetId{ kInvalidAssetId };                       //<! Stable asset identity for diagnostics and routing.
    gp::String uri{};                                         //<! Logical VFS URI (or fake file key) of the blob.
    ChunkType chunkType{ ChunkType::Unknown };                //<! Chunk kind being streamed.
    ChunkCompression compression{ ChunkCompression::None };   //<! Stored encoding of the requested byte range.
    UInt64 offset{ 0u };                                      //<! Byte offset of the stored chunk inside `uri`.
    UInt64 storedSize{ 0u };                                  //<! Exact byte count to read from storage.
    UInt64 rawSize{ 0u };                                     //<! Expected byte count after decompression.
    StreamPriority priority{ StreamPriority::Normal };        //<! Priority tier in the I/O queue.
    AssetIOValidateFn validateFn{ nullptr };                  //<! Optional post-decode validator run on worker job.
    void* validateUserData{ nullptr };                        //<! Opaque context pointer passed to `validateFn`.
    AssetIOCompletionFn onComplete{ nullptr };                //<! Callback receiving the finished `AssetIOResult`.
    void* userData{ nullptr };                                //<! Opaque context pointer passed to `onComplete`.
};

}   // namespace gp::asset
