// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "AssetTypes.hpp"
#include "hashing/XxHash.hpp"
#include "vfs/VirtualFileSystem.hpp"

namespace gp::asset
{

bool normalizeAssetUri(const gp::StringView uri, gp::PathBuffer& outNormalized) noexcept
{
    outNormalized.clear();

    const gp::USize hashPos = uri.find('#');
    const gp::StringView path = hashPos == gp::StringView::npos ? uri : uri.substr(0u, hashPos);
    const gp::StringView fragment = hashPos == gp::StringView::npos ? gp::StringView{} : uri.substr(hashPos);

    const gp::Expected<vfs::ParsedUri, vfs::VfsError> parsed = vfs::VirtualFileSystem::parseUri(path);
    if (!parsed.hasValue() || parsed.value().isSchemeRoot())
    {
        return false;
    }

    const gp::StringView scheme = parsed.value().scheme.view();
    const gp::StringView relativePath = parsed.value().relativePath.view();
    if (scheme.size() + relativePath.size() + fragment.size() > outNormalized.capacity())
    {
        return false;
    }

    outNormalized.append(scheme);
    outNormalized.append(relativePath);
    outNormalized.append(fragment);
    return true;
}

AssetId makeAssetId(const gp::StringView uri) noexcept
{
    gp::PathBuffer normalized{};
    if (!normalizeAssetUri(uri, normalized))
    {
        return kInvalidAssetId;
    }

    const AssetId id = hashing::XxHash64::hash(normalized.data(), normalized.size());
    // 0 is the invalid sentinel; remap the (astronomically unlikely) real 0 digest.
    return id == kInvalidAssetId ? 1ull : id;
}

}   // namespace gp::asset
