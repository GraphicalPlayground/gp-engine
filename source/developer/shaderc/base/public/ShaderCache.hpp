// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"    // IWYU pragma: keep
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "reflection/ShaderReflectionData.hpp"
#include "ShaderCacheKey.hpp"
#include "ShaderCEnums.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep
#include "ShaderCTypes.hpp"
#include "shaders/ShaderEnums.hpp"
#include "shaders/ShaderForward.hpp"
#include "threading/sync/Mutex.hpp"

namespace gp::shaderc
{

/// @brief Configuration options controlling the two-tier L1 (memory) + L2 (disk) shader Derived Data Cache.
struct ShaderCacheConfig
{
    /// @brief Root physical directory for L2 persistent disk cache files (empty disables disk storage).
    gp::String diskCacheDirectory{};

    /// @brief Maximum number of shader artifacts retained simultaneously in the L1 memory cache.
    gp::USize maxMemoryEntries{ 512u };

    /// @brief Maximum cumulative bytecode bytes retained in the L1 memory cache (default `64 MiB`).
    gp::USize maxMemoryBytes{ 64u * 1024u * 1024u };

    /// @brief Enables the L1 in-memory cache tier.
    bool enableMemoryCache{ true };

    /// @brief Enables the L2 persistent disk cache tier (requires non-empty `diskCacheDirectory`).
    bool enableDiskCache{ true };
};

/// @brief Cumulative hit, miss, eviction, and corruption telemetry reported by `ShaderCache`.
struct ShaderCacheStats
{
    /// @brief Number of lookups satisfied directly from L1 RAM.
    gp::UInt64 memoryHits{ 0ULL };

    /// @brief Number of lookups satisfied from L2 disk (and promoted to L1).
    gp::UInt64 diskHits{ 0ULL };

    /// @brief Number of lookups that missed both L1 and L2.
    gp::UInt64 misses{ 0ULL };

    /// @brief Number of entries stored via `put()`.
    gp::UInt64 stores{ 0ULL };

    /// @brief Number of L1 entries evicted due to entry-count or byte-budget limits.
    gp::UInt64 evictions{ 0ULL };

    /// @brief Number of L2 disk cache files rejected due to bad magic, version mismatch, truncation, or CRC failure.
    gp::UInt64 corruptedDiskEntries{ 0ULL };

    /// @brief Current number of entries resident in the L1 memory tier.
    gp::USize currentMemoryEntries{ 0u };

    /// @brief Current bytecode byte footprint resident in the L1 memory tier.
    gp::USize currentMemoryBytes{ 0u };
};

/// @brief Serializable compiled shader artifact stored inside `ShaderCache`.
struct ShaderCacheEntry
{
    /// @brief Target graphics API format that produced this bytecode.
    ShaderTargetFormat targetFormat{ ShaderTargetFormat::Invalid };

    /// @brief Programmable shader stage frequency.
    rhi::shader::ShaderFrequency frequency{ rhi::shader::ShaderFrequency::Vertex };

    /// @brief 128-bit bytecode content hash passed to `rhi::shader::Shader::setHash()`.
    rhi::shader::ShaderHash codeHash{};

    /// @brief Serialized backend bytecode blob (e.g., `GPVS` v1 for Vulkan).
    gp::Vector<gp::UInt8> bytecode{};

    /// @brief Platform-agnostic shader reflection payload preserved across DDC hits.
    ShaderReflectionData reflection{};

    /// @brief Transitive source dependencies recorded when this artifact was compiled.
    gp::Vector<ShaderSourceDependency> dependencies{};

    /// @brief Checks whether this cache entry holds a valid target format and non-empty bytecode.
    /// @return True if valid.
    [[nodiscard]] bool isValid() const noexcept
    {
        return isValidShaderTargetFormat(targetFormat) && !bytecode.isEmpty();
    }
};

/// @brief Thread-safe, two-tier Content-Addressed Derived Data Cache (L1 RAM + L2 Atomic Disk) for compiled shaders.
/// @details Modeled after production derived-data-cache (DDC) pipelines:
///          - **L1 (RAM):** Bounded LRU cache keyed by 256-bit `ShaderCacheKey`.
///          - **L2 (Disk):** Sharded two-hex-prefix directory layout (`<root>/<hh>/<64-hex>.gpshc`) written via
///            crash-safe `gp::platform::FileSystem::writeAtomic()` (ADR-0060).
///          - **Integrity:** Every L2 file carries a `'GPSC'` magic header, schema version, and CRC-32 payload
///            checksum; corrupted or outdated cache files are cleanly rejected and treated as misses.
class GP_SHADERC_API ShaderCache
{
public:
    /// @brief Magic number at the start of every L2 disk cache envelope (`'GPSC'` in little-endian).
    static constexpr gp::UInt32 kDiskFileMagic = 0x43535047u;

    /// @brief Schema version of the L2 disk cache envelope; bump whenever the binary layout changes.
    static constexpr gp::UInt32 kDiskFileVersion = 1u;

public:
    /// @brief Constructs an uninitialized shader cache with default configuration.
    ShaderCache() noexcept = default;

    /// @brief Destroys the shader cache and releases L1 memory.
    ~ShaderCache() noexcept = default;

    ShaderCache(const ShaderCache&) = delete;
    ShaderCache& operator=(const ShaderCache&) = delete;
    ShaderCache(ShaderCache&&) = delete;
    ShaderCache& operator=(ShaderCache&&) = delete;

public:
    /// @brief Configures the cache tiers and ensures the L2 disk directory exists when disk caching is enabled.
    /// @param[in] config Cache configuration parameters.
    /// @return True on success; false if disk caching is enabled with a directory that could not be created.
    [[nodiscard]] bool initialize(const ShaderCacheConfig& config) noexcept;

    /// @brief Looks up a compiled shader artifact by its 256-bit content-addressed `key`.
    /// @details Checks L1 RAM first, then L2 disk. On an L2 disk hit, verifies magic/version/CRC-32 and promotes the
    ///          entry into L1 RAM if L1 is enabled.
    /// @param[in] key 256-bit content-addressed cache key.
    /// @param[out] outEntry Receives the cached artifact on hit.
    /// @return True on cache hit; false on miss, invalid key, or corrupted disk entry.
    [[nodiscard]] bool tryGet(const ShaderCacheKey& key, ShaderCacheEntry& outEntry) noexcept;

    /// @brief Stores a compiled shader artifact into L1 RAM and/or L2 disk under `key`.
    /// @param[in] key Valid non-zero 256-bit cache key.
    /// @param[in] entry Valid compiled shader entry to store.
    /// @return True if stored into at least one active cache tier; false on invalid input or write failure.
    [[nodiscard]] bool put(const ShaderCacheKey& key, const ShaderCacheEntry& entry) noexcept;

    /// @brief Removes `key` from both L1 RAM and L2 disk (if present).
    /// @param[in] key Cache key to invalidate.
    /// @return True if an entry was removed from L1 or L2; false if absent from both.
    bool invalidate(const ShaderCacheKey& key) noexcept;

    /// @brief Clears all entries resident in the L1 memory tier without touching L2 disk files.
    void clearMemory() noexcept;

    /// @brief Deletes all files inside the configured L2 disk cache directory and recreates the root directory.
    /// @return True if disk cache is disabled or was cleared cleanly; false on OS deletion error.
    [[nodiscard]] bool clearDisk() noexcept;

    /// @brief Returns a snapshot of cumulative cache telemetry counters.
    /// @return Current `ShaderCacheStats`.
    [[nodiscard]] ShaderCacheStats getStats() const noexcept;

    /// @brief Returns the active cache configuration.
    /// @return Immutable reference to `ShaderCacheConfig`.
    [[nodiscard]] const ShaderCacheConfig& getConfig() const noexcept
    {
        return m_config;
    }

    /// @brief Builds the sharded physical file path `<root>/<hh>/<64-hex>.gpshc` for `key`.
    /// @param[in] key Valid 256-bit cache key.
    /// @param[out] outPath Receives the full physical file path.
    /// @return True if `diskCacheDirectory` is configured and `key` is valid; false otherwise.
    [[nodiscard]] bool buildDiskEntryPath(const ShaderCacheKey& key, gp::String& outPath) const noexcept;

private:
    /// @brief One L1 memory slot with monotonic LRU access stamp.
    struct MemorySlot
    {
        ShaderCacheKey key{};
        ShaderCacheEntry entry{};
        gp::UInt64 lastAccessTick{ 0ULL };
    };

    /// @brief Inserts or updates an L1 slot and enforces `maxMemoryEntries` / `maxMemoryBytes` LRU eviction.
    void insertMemoryLocked(const ShaderCacheKey& key, const ShaderCacheEntry& entry) noexcept;

    /// @brief Serializes `entry` into the CRC-32-protected `GPSC` binary envelope.
    [[nodiscard]] static gp::Vector<gp::UInt8> serializeEntry(const ShaderCacheEntry& entry) noexcept;

    /// @brief Deserializes and validates magic, version, CRC-32, and bounds of a `GPSC` binary envelope.
    [[nodiscard]] static bool
        deserializeEntry(gp::ConstVectorView<gp::UInt8> bytes, ShaderCacheEntry& outEntry) noexcept;

private:
    ShaderCacheConfig m_config{};
    gp::Vector<MemorySlot> m_memorySlots{};
    ShaderCacheStats m_stats{};
    gp::UInt64 m_accessCounter{ 0ULL };
    mutable gp::thread::Mutex m_mutex{};
};

}   // namespace gp::shaderc
