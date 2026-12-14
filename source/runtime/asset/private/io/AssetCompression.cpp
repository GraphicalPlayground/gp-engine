// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "io/AssetCompression.hpp"
#include "templates/NumericLimits.hpp"
#include <zstd.h>

namespace gp::asset
{

bool compressZstd(
    const gp::ConstVectorView<UInt8> rawBytes, gp::Vector<UInt8>& outCompressed, const Int32 compressionLevel
) noexcept
{
    outCompressed.clear();
    if (rawBytes.isEmpty())
    {
        return false;
    }

    const size_t maxBound = ZSTD_compressBound(static_cast<size_t>(rawBytes.size()));
    if (ZSTD_isError(maxBound) != 0u || maxBound == 0u)
    {
        return false;
    }

    outCompressed.resizeUninitialized(static_cast<USize>(maxBound));
    const size_t written = ZSTD_compress(
        outCompressed.data(), maxBound, rawBytes.data(), static_cast<size_t>(rawBytes.size()), compressionLevel
    );
    if (ZSTD_isError(written) != 0u || written == 0u)
    {
        outCompressed.clear();
        return false;
    }

    outCompressed.resize(static_cast<USize>(written));
    return true;
}

bool decompressZstd(
    const gp::ConstVectorView<UInt8> storedBytes, const UInt64 expectedRawSize, gp::Vector<UInt8>& outRaw
) noexcept
{
    outRaw.clear();
    if (storedBytes.isEmpty() || expectedRawSize == 0u ||
        expectedRawSize > static_cast<UInt64>(gp::NumericLimits<USize>::max()))
    {
        return false;
    }

    const USize targetSize = static_cast<USize>(expectedRawSize);
    outRaw.resizeUninitialized(targetSize);

    const size_t decoded = ZSTD_decompress(
        outRaw.data(), static_cast<size_t>(targetSize), storedBytes.data(), static_cast<size_t>(storedBytes.size())
    );
    if (ZSTD_isError(decoded) != 0u || static_cast<USize>(decoded) != targetSize)
    {
        outRaw.clear();
        return false;
    }

    return true;
}

}   // namespace gp::asset
