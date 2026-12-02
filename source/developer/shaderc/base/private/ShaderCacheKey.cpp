// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderCacheKey.hpp"
#include "ShaderCTypes.hpp"
#include "ShaderMacroDefinition.hpp"

namespace gp::shaderc
{

namespace
{

/// @brief Fixed domain-separation prefix hashed at the start of every `ShaderCacheKey`.
inline constexpr gp::StringView kShaderCacheKeyDomainPrefix("gp.shaderc.ddc.v1");

}   // namespace

gp::String ShaderCacheKey::toHexString(const bool uppercase) const noexcept
{
    char buffer[kHexBufferSize]{};
    if (!m_digest.toHexString(buffer, sizeof(buffer), uppercase))
    {
        return gp::String{};
    }
    return gp::String(gp::StringView(buffer, kHexBufferSize - 1u));
}

bool ShaderCacheKey::tryParseHex(const gp::StringView hexStr, ShaderCacheKey& outKey) noexcept
{
    gp::hashing::Hash256 parsed{};
    if (!gp::hashing::Hash256::tryParseHex(hexStr.data(), hexStr.size(), parsed))
    {
        return false;
    }
    outKey = ShaderCacheKey(parsed);
    return true;
}

ShaderCacheKeyBuilder::ShaderCacheKeyBuilder() noexcept
{
    reset();
}

void ShaderCacheKeyBuilder::reset() noexcept
{
    m_hasher.reset();
    appendString(kShaderCacheKeyDomainPrefix);
}

void ShaderCacheKeyBuilder::appendBytes(const void* const data, const gp::USize sizeInBytes) noexcept
{
    const gp::UInt64 length = static_cast<gp::UInt64>(sizeInBytes);
    m_hasher.update(&length, sizeof(length));
    if ((data != nullptr) && (sizeInBytes > 0u))
    {
        m_hasher.update(data, sizeInBytes);
    }
}

void ShaderCacheKeyBuilder::appendUInt32(const gp::UInt32 value) noexcept
{
    const gp::UInt8 bytes[4] = { static_cast<gp::UInt8>(value & 0xFFu),
                                 static_cast<gp::UInt8>((value >> 8u) & 0xFFu),
                                 static_cast<gp::UInt8>((value >> 16u) & 0xFFu),
                                 static_cast<gp::UInt8>((value >> 24u) & 0xFFu) };
    m_hasher.update(bytes, sizeof(bytes));
}

void ShaderCacheKeyBuilder::appendUInt64(const gp::UInt64 value) noexcept
{
    const gp::UInt8 bytes[8] = {
        static_cast<gp::UInt8>(value & 0xFFULL),          static_cast<gp::UInt8>((value >> 8u) & 0xFFULL),
        static_cast<gp::UInt8>((value >> 16u) & 0xFFULL), static_cast<gp::UInt8>((value >> 24u) & 0xFFULL),
        static_cast<gp::UInt8>((value >> 32u) & 0xFFULL), static_cast<gp::UInt8>((value >> 40u) & 0xFFULL),
        static_cast<gp::UInt8>((value >> 48u) & 0xFFULL), static_cast<gp::UInt8>((value >> 56u) & 0xFFULL)
    };
    m_hasher.update(bytes, sizeof(bytes));
}

void ShaderCacheKeyBuilder::appendString(const gp::StringView text) noexcept
{
    appendBytes(text.data(), text.size());
}

void ShaderCacheKeyBuilder::appendHash256(const gp::hashing::Hash256& hash) noexcept
{
    for (gp::USize i = 0u; i < 4u; ++i)
    {
        appendUInt64(hash.words[i]);
    }
}

void ShaderCacheKeyBuilder::appendMacroSet(const ShaderMacroSet& macros) noexcept
{
    macros.hashInto(m_hasher);
}

void ShaderCacheKeyBuilder::appendDependency(const ShaderSourceDependency& dependency) noexcept
{
    appendString(dependency.virtualPath.view());
    appendHash256(dependency.contentHash);
}

ShaderCacheKey ShaderCacheKeyBuilder::finalize() noexcept
{
    return ShaderCacheKey(m_hasher.finalize());
}

}   // namespace gp::shaderc
