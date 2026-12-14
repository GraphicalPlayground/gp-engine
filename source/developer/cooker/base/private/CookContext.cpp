// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "CookContext.hpp"
#include "hashing/XxHash.hpp"

namespace gp::cooker
{

CookContext::CookContext(
    const CookPlatform platform, DerivedDataCache* const derivedDataCache, gp::thread::JobSystem* const jobSystem
) noexcept
    : m_platform(platform)
    , m_derivedDataCache(derivedDataCache)
    , m_jobSystem(jobSystem)
{}

CookPlatform CookContext::getPlatform() const noexcept
{
    return m_platform;
}

DerivedDataCache* CookContext::getDerivedDataCache() const noexcept
{
    return m_derivedDataCache;
}

gp::thread::JobSystem* CookContext::getJobSystem() const noexcept
{
    return m_jobSystem;
}

asset::AssetId CookContext::registerAsset(const gp::StringView uri) noexcept
{
    gp::PathBuffer normalized{};
    if (!asset::normalizeAssetUri(uri, normalized))
    {
        return asset::kInvalidAssetId;
    }

    const asset::AssetId id = asset::makeAssetId(normalized.view());
    if (const gp::String* const known = m_urisById.findPtr(id))
    {
        return known->view() == normalized.view() ? id : asset::kInvalidAssetId;
    }

    m_urisById.insert(id, gp::String(normalized.view()));
    return id;
}

gp::StringView CookContext::findAssetUri(const asset::AssetId id) const noexcept
{
    const gp::String* const uri = m_urisById.findPtr(id);
    return uri != nullptr ? uri->view() : gp::StringView{};
}

UInt64 CookContext::makeSourceHash(
    const gp::ConstVectorView<UInt8> sourceBytes, const gp::ConstVectorView<UInt8> settingsBytes
) const noexcept
{
    hashing::XxHash64 hasher{};
    hasher.updateByte(static_cast<UInt8>(m_platform));
    hasher.update(settingsBytes.data(), settingsBytes.size());
    hasher.update(sourceBytes.data(), sourceBytes.size());
    return hasher.finalize();
}

}   // namespace gp::cooker
