// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "hashing/HashingTypes.hpp"
#include "hashing/Sha256.hpp"
#include "ShaderC.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep
#include <compare>

namespace gp::shaderc
{

/// @brief 256-bit content-addressed key uniquely identifying a compiled shader artifact in the Derived Data Cache.
/// @details Wraps `gp::hashing::Hash256` (SHA-256) so cache lookups across memory and disk are collision-resistant,
///          platform-independent, and directly representable as 64-character lowercase hex filenames.
class GP_SHADERC_API ShaderCacheKey
{
public:
    /// @brief Required buffer capacity (64 hex characters + null terminator) for `toHexString()`.
    static constexpr gp::USize kHexBufferSize = gp::hashing::Hash256::kHexBufferSize;

    /// @brief Constructs a zeroed (invalid) cache key.
    constexpr ShaderCacheKey() noexcept = default;

    /// @brief Constructs a cache key from a 256-bit SHA-256 digest.
    /// @param[in] digest Content digest.
    constexpr explicit ShaderCacheKey(const gp::hashing::Hash256& digest) noexcept
        : m_digest(digest)
    {}

    /// @brief Checks whether all 256 bits are zero.
    /// @return True if zeroed.
    [[nodiscard]] constexpr bool isZero() const noexcept
    {
        return m_digest.isZero();
    }

    /// @brief Checks whether the key holds a non-zero digest.
    /// @return True when valid (`!isZero()`).
    [[nodiscard]] constexpr bool isValid() const noexcept
    {
        return m_digest.isValid();
    }

    /// @brief Returns the underlying 256-bit digest.
    /// @return Immutable reference to `gp::hashing::Hash256`.
    [[nodiscard]] constexpr const gp::hashing::Hash256& getDigest() const noexcept
    {
        return m_digest;
    }

    /// @brief Folds the 256-bit key down to a 64-bit hash suitable for in-memory hash tables.
    /// @return Mixed 64-bit hash value.
    [[nodiscard]] constexpr gp::UInt64 foldTo64() const noexcept
    {
        return m_digest.foldTo64();
    }

    /// @brief Folds the 256-bit key down to a 128-bit digest compatible with `rhi::shader::ShaderHash`.
    /// @return Mixed 128-bit digest.
    [[nodiscard]] constexpr gp::hashing::Hash128 foldTo128() const noexcept
    {
        return m_digest.foldTo128();
    }

    /// @brief Formats this key as a 64-character hexadecimal `gp::String`.
    /// @param[in] uppercase True for uppercase `'A'..'F'`; false for lowercase `'a'..'f'`.
    /// @return 64-character hex string.
    [[nodiscard]] gp::String toHexString(bool uppercase = false) const noexcept;

    /// @brief Parses a 64-character hexadecimal string into a `ShaderCacheKey`.
    /// @param[in] hexStr Input hex string view (must have length 64).
    /// @param[out] outKey Receives the parsed key on success.
    /// @return True if parsing succeeded; false otherwise.
    [[nodiscard]] static bool tryParseHex(gp::StringView hexStr, ShaderCacheKey& outKey) noexcept;

    /// @brief Exact 256-bit equality comparison.
    /// @param[in] rhs Key to compare against.
    /// @return True when both digests match.
    [[nodiscard]] constexpr bool operator==(const ShaderCacheKey& rhs) const noexcept = default;

    /// @brief Lexicographic 256-bit ordering comparison.
    /// @param[in] rhs Key to compare against.
    /// @return `std::strong_ordering` result.
    [[nodiscard]] constexpr std::strong_ordering operator<=>(const ShaderCacheKey& rhs) const noexcept = default;

private:
    gp::hashing::Hash256 m_digest{};
};

/// @brief Streaming SHA-256 builder that constructs deterministic `ShaderCacheKey` digests.
/// @details Uses length-prefixed framing for variable-length inputs (strings, byte buffers) so adjacent fields can
///          never collide via boundary ambiguity (e.g. `("ab", "c")` vs `("a", "bc")`).
class GP_SHADERC_API ShaderCacheKeyBuilder
{
public:
    /// @brief Constructs a fresh cache key builder seeded with the engine shader-cache domain tag.
    ShaderCacheKeyBuilder() noexcept;

    /// @brief Resets the internal SHA-256 accumulator back to the initial domain-separated state.
    void reset() noexcept;

    /// @brief Appends a length-prefixed raw byte span into the digest.
    /// @param[in] data Pointer to bytes (may be `nullptr` only when `sizeInBytes == 0`).
    /// @param[in] sizeInBytes Number of bytes to hash.
    void appendBytes(const void* data, gp::USize sizeInBytes) noexcept;

    /// @brief Appends a 32-bit unsigned integer in little-endian byte order.
    /// @param[in] value Value to hash.
    void appendUInt32(gp::UInt32 value) noexcept;

    /// @brief Appends a 64-bit unsigned integer in little-endian byte order.
    /// @param[in] value Value to hash.
    void appendUInt64(gp::UInt64 value) noexcept;

    /// @brief Appends a length-prefixed UTF-8 string view into the digest.
    /// @param[in] text String view to hash.
    void appendString(gp::StringView text) noexcept;

    /// @brief Appends a 256-bit content hash (e.g., an included header's digest).
    /// @param[in] hash 256-bit digest to mix in.
    void appendHash256(const gp::hashing::Hash256& hash) noexcept;

    /// @brief Appends a canonical, order-independent representation of `macros`.
    /// @param[in] macros Macro set to hash.
    void appendMacroSet(const ShaderMacroSet& macros) noexcept;

    /// @brief Appends a resolved source dependency (virtual path + content hash).
    /// @param[in] dependency Source dependency record.
    void appendDependency(const ShaderSourceDependency& dependency) noexcept;

    /// @brief Finalizes the SHA-256 accumulator and returns the resulting `ShaderCacheKey`.
    /// @note The builder can be reused after calling `reset()`.
    /// @return Deterministic 256-bit `ShaderCacheKey`.
    [[nodiscard]] ShaderCacheKey finalize() noexcept;

private:
    gp::hashing::Sha256 m_hasher{};
};

}   // namespace gp::shaderc
