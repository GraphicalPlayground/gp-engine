// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "DerivedDataCache.hpp"
#include "format/AssetBlobValidation.hpp"
#include "vfs/VirtualFileSystem.hpp"

namespace gp::cooker
{

DerivedDataCache::DerivedDataCache(const gp::StringView rootUri) noexcept
    : m_rootUri(rootUri)
{}

gp::PathBuffer DerivedDataCache::makeBlobUri(const asset::AssetId id, const asset::AssetType type) const noexcept
{
    constexpr char kHexDigits[] = "0123456789abcdef";

    gp::PathBuffer uri(m_rootUri.view());
    uri.pushBack('/');
    for (Int32 shift = 60; shift >= 0; shift -= 4)
    {
        uri.pushBack(kHexDigits[(id >> static_cast<UInt32>(shift)) & 0xFu]);
    }

    uri.pushBack('.');
    const UInt32 fourCC = static_cast<UInt32>(type);
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        const char c = static_cast<char>((fourCC >> (i * 8u)) & 0xFFu);
        uri.pushBack(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    }
    return uri;
}

bool DerivedDataCache::tryLoad(
    const asset::AssetId id,
    const asset::AssetType type,
    const UInt64 sourceHash,
    const UInt32 cookerVersion,
    gp::Vector<UInt8>& outBlob
) const noexcept
{
    outBlob.clear();
    const gp::PathBuffer uri = makeBlobUri(id, type);
    if (!vfs::VirtualFileSystem::isFile(uri.view()) ||
        !vfs::VirtualFileSystem::readAllBytes(uri.view(), outBlob).hasValue())
    {
        outBlob.clear();
        return false;
    }

    asset::AssetBlobView view{};
    const bool isHit = asset::validateAssetBlob(outBlob, type, view) == asset::AssetBlobError::None &&
                       view.getHeader().assetId == id && view.getHeader().sourceHash == sourceHash &&
                       view.getHeader().cookerVersion == cookerVersion;
    if (!isHit)
    {
        outBlob.clear();
    }
    return isHit;
}

bool DerivedDataCache::store(const asset::AssetType type, const gp::ConstVectorView<UInt8> blob) const noexcept
{
    asset::AssetBlobView view{};
    if (asset::validateAssetBlob(blob, type, view) != asset::AssetBlobError::None ||
        !vfs::VirtualFileSystem::createDirectoryTree(m_rootUri.view()).hasValue())
    {
        return false;
    }

    const gp::PathBuffer uri = makeBlobUri(view.getHeader().assetId, type);
    return vfs::VirtualFileSystem::writeAtomic(uri.view(), blob.data(), blob.size()).hasValue();
}

}   // namespace gp::cooker
