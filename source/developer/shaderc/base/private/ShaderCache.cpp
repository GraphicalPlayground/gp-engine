// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderCache.hpp"
#include "hashing/Crc32.hpp"
#include "logging/LogMacros.hpp"
#include "memory/Memory.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "threading/sync/UniqueLock.hpp"
#include <utility>

namespace gp::shaderc
{

namespace
{

/// @brief Byte size of the fixed L2 disk envelope header (`magic`, `version`, `payloadCrc32`).
inline constexpr gp::USize kDiskHeaderBytes = 12u;

/// @brief Appends a little-endian 32-bit integer to `outBytes`.
/// @param[in,out] outBytes Destination byte buffer.
/// @param[in] value Value to serialize.
void writeUInt32(gp::Vector<gp::UInt8>& outBytes, const gp::UInt32 value) noexcept
{
    outBytes.pushBack(static_cast<gp::UInt8>(value & 0xFFu));
    outBytes.pushBack(static_cast<gp::UInt8>((value >> 8u) & 0xFFu));
    outBytes.pushBack(static_cast<gp::UInt8>((value >> 16u) & 0xFFu));
    outBytes.pushBack(static_cast<gp::UInt8>((value >> 24u) & 0xFFu));
}

/// @brief Appends a little-endian 64-bit integer to `outBytes`.
/// @param[in,out] outBytes Destination byte buffer.
/// @param[in] value Value to serialize.
void writeUInt64(gp::Vector<gp::UInt8>& outBytes, const gp::UInt64 value) noexcept
{
    writeUInt32(outBytes, static_cast<gp::UInt32>(value & 0xFFFFFFFFULL));
    writeUInt32(outBytes, static_cast<gp::UInt32>((value >> 32u) & 0xFFFFFFFFULL));
}

/// @brief Appends a length-prefixed UTF-8 string to `outBytes`.
/// @param[in,out] outBytes Destination byte buffer.
/// @param[in] text String view to serialize.
void writeString(gp::Vector<gp::UInt8>& outBytes, const gp::StringView text) noexcept
{
    writeUInt32(outBytes, static_cast<gp::UInt32>(text.size()));
    const gp::USize oldSize = outBytes.size();
    if (!text.isEmpty())
    {
        outBytes.resizeUninitialized(oldSize + text.size());
        gp::memory::copyMemory(outBytes.data() + oldSize, text.data(), text.size());
    }
}

/// @brief Reads a little-endian 32-bit integer from `bytes` at `offset`, advancing `offset`.
/// @param[in] bytes Source buffer.
/// @param[in,out] offset Current byte cursor.
/// @param[out] outValue Receives decoded value.
/// @return True on success; false if out of bounds.
[[nodiscard]] bool
    readUInt32(const gp::ConstVectorView<gp::UInt8> bytes, gp::USize& offset, gp::UInt32& outValue) noexcept
{
    if ((offset + 4u) > bytes.size())
    {
        return false;
    }
    outValue = static_cast<gp::UInt32>(bytes[offset]) | (static_cast<gp::UInt32>(bytes[offset + 1u]) << 8u) |
               (static_cast<gp::UInt32>(bytes[offset + 2u]) << 16u) |
               (static_cast<gp::UInt32>(bytes[offset + 3u]) << 24u);
    offset += 4u;
    return true;
}

/// @brief Reads a little-endian 64-bit integer from `bytes` at `offset`, advancing `offset`.
/// @param[in] bytes Source buffer.
/// @param[in,out] offset Current byte cursor.
/// @param[out] outValue Receives decoded value.
/// @return True on success; false if out of bounds.
[[nodiscard]] bool
    readUInt64(const gp::ConstVectorView<gp::UInt8> bytes, gp::USize& offset, gp::UInt64& outValue) noexcept
{
    gp::UInt32 lo = 0u;
    gp::UInt32 hi = 0u;
    if (!readUInt32(bytes, offset, lo) || !readUInt32(bytes, offset, hi))
    {
        return false;
    }
    outValue = static_cast<gp::UInt64>(lo) | (static_cast<gp::UInt64>(hi) << 32u);
    return true;
}

/// @brief Reads a single byte from `bytes` at `offset`, advancing `offset`.
/// @param[in] bytes Source buffer.
/// @param[in,out] offset Current byte cursor.
/// @param[out] outValue Receives decoded byte.
/// @return True on success; false if out of bounds.
[[nodiscard]] bool
    readUInt8(const gp::ConstVectorView<gp::UInt8> bytes, gp::USize& offset, gp::UInt8& outValue) noexcept
{
    if (offset >= bytes.size())
    {
        return false;
    }
    outValue = bytes[offset++];
    return true;
}

/// @brief Reads a length-prefixed UTF-8 string from `bytes` at `offset`, advancing `offset`.
/// @param[in] bytes Source buffer.
/// @param[in,out] offset Current byte cursor.
/// @param[out] outString Receives decoded string.
/// @return True on success; false if truncated.
[[nodiscard]] bool
    readString(const gp::ConstVectorView<gp::UInt8> bytes, gp::USize& offset, gp::String& outString) noexcept
{
    gp::UInt32 length = 0u;
    if (!readUInt32(bytes, offset, length) || (static_cast<gp::USize>(length) > (bytes.size() - offset)))
    {
        return false;
    }
    outString = gp::String(
        gp::StringView(reinterpret_cast<const char*>(bytes.data() + offset), static_cast<gp::USize>(length))
    );
    offset += static_cast<gp::USize>(length);
    return true;
}

/// @brief Computes a CRC-32 checksum over a byte buffer.
/// @param[in] data Pointer to bytes.
/// @param[in] size Byte count.
/// @return 32-bit CRC checksum.
[[nodiscard]] gp::UInt32 computeCrc32(const void* const data, const gp::USize size) noexcept
{
    gp::hashing::Crc32 hasher{};
    if ((data != nullptr) && (size > 0u))
    {
        hasher.update(data, size);
    }
    return hasher.finalize();
}

}   // namespace

bool ShaderCache::initialize(const ShaderCacheConfig& config) noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    m_config = config;
    m_memorySlots.clear();
    m_stats = ShaderCacheStats{};
    m_accessCounter = 0ULL;

    if (m_config.enableDiskCache && !m_config.diskCacheDirectory.isEmpty())
    {
        const gp::Expected<bool, gp::platform::FileError> dirResult =
            gp::platform::FileSystem::createDirectoryTree(m_config.diskCacheDirectory.view());
        if (!dirResult.hasValue())
        {
            GP_LOG_ERROR(
                LogShaderC, "Failed to create shader DDC directory '{}'.", m_config.diskCacheDirectory.cString()
            );
            return false;
        }
    }

    return true;
}

bool ShaderCache::tryGet(const ShaderCacheKey& key, ShaderCacheEntry& outEntry) noexcept
{
    if (!key.isValid())
    {
        return false;
    }

    gp::String diskPath{};
    bool checkDisk = false;

    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);

        // Tier 1: L1 RAM lookup.
        if (m_config.enableMemoryCache)
        {
            for (MemorySlot& slot: m_memorySlots)
            {
                if (slot.key == key)
                {
                    slot.lastAccessTick = ++m_accessCounter;
                    outEntry = slot.entry;
                    ++m_stats.memoryHits;
                    return true;
                }
            }
        }

        checkDisk = m_config.enableDiskCache && !m_config.diskCacheDirectory.isEmpty();
        if (checkDisk)
        {
            static_cast<void>(buildDiskEntryPath(key, diskPath));
        }
        else
        {
            ++m_stats.misses;
            return false;
        }
    }

    // Tier 2: L2 Disk lookup outside mutex to avoid blocking concurrent L1 readers/writers during OS I/O.
    gp::Vector<gp::UInt8> rawBytes{};
    const gp::Expected<gp::USize, gp::platform::FileError> readResult =
        gp::platform::FileSystem::readAllBytes(diskPath.view(), rawBytes);
    if (!readResult.hasValue())
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        ++m_stats.misses;
        return false;
    }

    ShaderCacheEntry decoded{};
    if (!deserializeEntry(gp::ConstVectorView<gp::UInt8>(rawBytes), decoded))
    {
        GP_LOG_WARNING(LogShaderC, "Rejected corrupted shader DDC file '{}'; removing.", diskPath.cString());
        static_cast<void>(gp::platform::FileSystem::removeFile(diskPath.view()));

        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        ++m_stats.corruptedDiskEntries;
        ++m_stats.misses;
        return false;
    }

    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        ++m_stats.diskHits;
        if (m_config.enableMemoryCache)
        {
            insertMemoryLocked(key, decoded);
        }
    }

    outEntry = std::move(decoded);
    return true;
}

bool ShaderCache::put(const ShaderCacheKey& key, const ShaderCacheEntry& entry) noexcept
{
    if (!key.isValid() || !entry.isValid())
    {
        return false;
    }

    bool storedAny = false;
    gp::String diskPath{};
    bool writeDisk = false;

    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        if (m_config.enableMemoryCache)
        {
            insertMemoryLocked(key, entry);
            storedAny = true;
        }

        writeDisk = m_config.enableDiskCache && !m_config.diskCacheDirectory.isEmpty();
        if (writeDisk)
        {
            static_cast<void>(buildDiskEntryPath(key, diskPath));
        }
    }

    if (writeDisk && !diskPath.isEmpty())
    {
        // Ensure shard subdirectory exists (`<root>/<hh>`).
        gp::USize lastSlash = 0u;
        for (gp::USize i = diskPath.size(); i > 0u; --i)
        {
            if ((diskPath[i - 1u] == '/') || (diskPath[i - 1u] == '\\'))
            {
                lastSlash = i - 1u;
                break;
            }
        }
        if (lastSlash > 0u)
        {
            const gp::StringView shardDir(diskPath.data(), lastSlash);
            const gp::Expected<bool, gp::platform::FileError> shardResult =
                gp::platform::FileSystem::createDirectoryTree(shardDir);
            if (shardResult.hasValue())
            {
                const gp::Vector<gp::UInt8> serialized = serializeEntry(entry);
                const gp::Expected<bool, gp::platform::FileError> writeResult =
                    gp::platform::FileSystem::writeAtomic(diskPath.view(), serialized.data(), serialized.size());
                if (writeResult.hasValue())
                {
                    storedAny = true;
                }
                else
                {
                    GP_LOG_WARNING(LogShaderC, "Failed to write shader DDC entry '{}'.", diskPath.cString());
                }
            }
        }
    }

    if (storedAny)
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        ++m_stats.stores;
    }

    return storedAny;
}

bool ShaderCache::invalidate(const ShaderCacheKey& key) noexcept
{
    if (!key.isValid())
    {
        return false;
    }

    bool removed = false;
    gp::String diskPath{};
    bool hasDisk = false;

    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        for (gp::USize i = 0u; i < m_memorySlots.size(); ++i)
        {
            if (m_memorySlots[i].key == key)
            {
                m_stats.currentMemoryBytes -= m_memorySlots[i].entry.bytecode.size();
                m_memorySlots.removeAtSwap(i);
                m_stats.currentMemoryEntries = m_memorySlots.size();
                removed = true;
                break;
            }
        }

        hasDisk = m_config.enableDiskCache && !m_config.diskCacheDirectory.isEmpty();
        if (hasDisk)
        {
            static_cast<void>(buildDiskEntryPath(key, diskPath));
        }
    }

    if (hasDisk && !diskPath.isEmpty())
    {
        const gp::Expected<bool, gp::platform::FileError> removeResult =
            gp::platform::FileSystem::removeFile(diskPath.view());
        if (removeResult.hasValue())
        {
            removed = true;
        }
    }

    return removed;
}

void ShaderCache::clearMemory() noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    m_memorySlots.clear();
    m_stats.currentMemoryEntries = 0u;
    m_stats.currentMemoryBytes = 0u;
}

bool ShaderCache::clearDisk() noexcept
{
    gp::String rootDir{};
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        if (!m_config.enableDiskCache || m_config.diskCacheDirectory.isEmpty())
        {
            return true;
        }
        rootDir = m_config.diskCacheDirectory;
    }

    if (gp::platform::FileSystem::exists(rootDir.view()))
    {
        const gp::Expected<bool, gp::platform::FileError> rmResult =
            gp::platform::FileSystem::removeDirectoryTree(rootDir.view());
        if (!rmResult.hasValue())
        {
            return false;
        }
    }

    const gp::Expected<bool, gp::platform::FileError> mkResult =
        gp::platform::FileSystem::createDirectoryTree(rootDir.view());
    return mkResult.hasValue();
}

ShaderCacheStats ShaderCache::getStats() const noexcept
{
    gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
    return m_stats;
}

bool ShaderCache::buildDiskEntryPath(const ShaderCacheKey& key, gp::String& outPath) const noexcept
{
    if (!key.isValid() || m_config.diskCacheDirectory.isEmpty())
    {
        return false;
    }

    const gp::String hex = key.toHexString(false);
    if (hex.size() != 64u)
    {
        return false;
    }

    const gp::StringView shardPrefix(hex.data(), 2u);
    outPath.clear();
    outPath.reserve(m_config.diskCacheDirectory.size() + 76u);
    outPath.append(m_config.diskCacheDirectory.view());
    const char lastChar = m_config.diskCacheDirectory[m_config.diskCacheDirectory.size() - 1u];
    if ((lastChar != '/') && (lastChar != '\\'))
    {
        outPath.pushBack('/');
    }
    outPath.append(shardPrefix);
    outPath.pushBack('/');
    outPath.append(hex.view());
    outPath.append(gp::StringView(".gpshc"));
    return true;
}

void ShaderCache::insertMemoryLocked(const ShaderCacheKey& key, const ShaderCacheEntry& entry) noexcept
{
    // Update existing slot in place if already resident.
    for (MemorySlot& slot: m_memorySlots)
    {
        if (slot.key == key)
        {
            m_stats.currentMemoryBytes -= slot.entry.bytecode.size();
            slot.entry = entry;
            slot.lastAccessTick = ++m_accessCounter;
            m_stats.currentMemoryBytes += slot.entry.bytecode.size();
            return;
        }
    }

    const gp::USize incomingBytes = entry.bytecode.size();
    if ((m_config.maxMemoryEntries == 0u) || (incomingBytes > m_config.maxMemoryBytes))
    {
        return;
    }

    // Evict least-recently-used slots until entry-count and byte budgets accommodate the new entry.
    while (!m_memorySlots.isEmpty() && ((m_memorySlots.size() >= m_config.maxMemoryEntries) ||
                                        ((m_stats.currentMemoryBytes + incomingBytes) > m_config.maxMemoryBytes)))
    {
        gp::USize lruIndex = 0u;
        gp::UInt64 oldestTick = m_memorySlots[0u].lastAccessTick;
        for (gp::USize i = 1u; i < m_memorySlots.size(); ++i)
        {
            if (m_memorySlots[i].lastAccessTick < oldestTick)
            {
                oldestTick = m_memorySlots[i].lastAccessTick;
                lruIndex = i;
            }
        }

        m_stats.currentMemoryBytes -= m_memorySlots[lruIndex].entry.bytecode.size();
        m_memorySlots.removeAtSwap(lruIndex);
        ++m_stats.evictions;
    }

    MemorySlot newSlot{};
    newSlot.key = key;
    newSlot.entry = entry;
    newSlot.lastAccessTick = ++m_accessCounter;
    m_memorySlots.pushBack(std::move(newSlot));

    m_stats.currentMemoryEntries = m_memorySlots.size();
    m_stats.currentMemoryBytes += incomingBytes;
}

gp::Vector<gp::UInt8> ShaderCache::serializeEntry(const ShaderCacheEntry& entry) noexcept
{
    gp::Vector<gp::UInt8> payload{};
    payload.reserve(64u + entry.bytecode.size());

    payload.pushBack(static_cast<gp::UInt8>(entry.targetFormat));
    payload.pushBack(static_cast<gp::UInt8>(entry.frequency));
    writeUInt64(payload, entry.codeHash.low);
    writeUInt64(payload, entry.codeHash.high);

    writeUInt32(payload, static_cast<gp::UInt32>(entry.bytecode.size()));
    if (!entry.bytecode.isEmpty())
    {
        const gp::USize oldSize = payload.size();
        payload.resizeUninitialized(oldSize + entry.bytecode.size());
        gp::memory::copyMemory(payload.data() + oldSize, entry.bytecode.data(), entry.bytecode.size());
    }

    const gp::Vector<gp::UInt8> reflectionBytes = entry.reflection.serialize();
    writeUInt32(payload, static_cast<gp::UInt32>(reflectionBytes.size()));
    if (!reflectionBytes.isEmpty())
    {
        const gp::USize oldSize = payload.size();
        payload.resizeUninitialized(oldSize + reflectionBytes.size());
        gp::memory::copyMemory(payload.data() + oldSize, reflectionBytes.data(), reflectionBytes.size());
    }

    writeUInt32(payload, static_cast<gp::UInt32>(entry.dependencies.size()));
    for (const ShaderSourceDependency& dep: entry.dependencies)
    {
        writeString(payload, dep.virtualPath.view());
        for (gp::USize w = 0u; w < 4u; ++w)
        {
            writeUInt64(payload, dep.contentHash.words[w]);
        }
        writeUInt64(payload, dep.lastWriteTimestampNs);
    }

    const gp::UInt32 payloadCrc = computeCrc32(payload.data(), payload.size());

    gp::Vector<gp::UInt8> envelope{};
    envelope.reserve(kDiskHeaderBytes + payload.size());
    writeUInt32(envelope, kDiskFileMagic);
    writeUInt32(envelope, kDiskFileVersion);
    writeUInt32(envelope, payloadCrc);

    const gp::USize headerEnd = envelope.size();
    envelope.resizeUninitialized(headerEnd + payload.size());
    gp::memory::copyMemory(envelope.data() + headerEnd, payload.data(), payload.size());
    return envelope;
}

bool ShaderCache::deserializeEntry(const gp::ConstVectorView<gp::UInt8> bytes, ShaderCacheEntry& outEntry) noexcept
{
    outEntry = ShaderCacheEntry{};
    if (bytes.size() < kDiskHeaderBytes)
    {
        return false;
    }

    gp::USize offset = 0u;
    gp::UInt32 magic = 0u;
    gp::UInt32 version = 0u;
    gp::UInt32 storedCrc = 0u;
    if (!readUInt32(bytes, offset, magic) || !readUInt32(bytes, offset, version) ||
        !readUInt32(bytes, offset, storedCrc))
    {
        return false;
    }

    if ((magic != kDiskFileMagic) || (version != kDiskFileVersion))
    {
        return false;
    }

    const gp::UInt32 actualCrc = computeCrc32(bytes.data() + kDiskHeaderBytes, bytes.size() - kDiskHeaderBytes);
    if (actualCrc != storedCrc)
    {
        return false;
    }

    gp::UInt8 rawFormat = 0u;
    gp::UInt8 rawFreq = 0u;
    if (!readUInt8(bytes, offset, rawFormat) || !readUInt8(bytes, offset, rawFreq) ||
        !readUInt64(bytes, offset, outEntry.codeHash.low) || !readUInt64(bytes, offset, outEntry.codeHash.high))
    {
        return false;
    }

    const ShaderTargetFormat format = static_cast<ShaderTargetFormat>(rawFormat);
    if (!isValidShaderTargetFormat(format) || (rawFreq >= rhi::shader::kShaderFrequencyCount))
    {
        return false;
    }
    outEntry.targetFormat = format;
    outEntry.frequency = static_cast<rhi::shader::ShaderFrequency>(rawFreq);

    gp::UInt32 bytecodeSize = 0u;
    if (!readUInt32(bytes, offset, bytecodeSize) || (bytecodeSize == 0u) ||
        (static_cast<gp::USize>(bytecodeSize) > (bytes.size() - offset)))
    {
        return false;
    }

    outEntry.bytecode.resizeUninitialized(static_cast<gp::USize>(bytecodeSize));
    gp::memory::copyMemory(outEntry.bytecode.data(), bytes.data() + offset, static_cast<gp::USize>(bytecodeSize));
    offset += static_cast<gp::USize>(bytecodeSize);

    gp::UInt32 reflectionSize = 0u;
    if (!readUInt32(bytes, offset, reflectionSize) ||
        (static_cast<gp::USize>(reflectionSize) > (bytes.size() - offset)))
    {
        return false;
    }
    if (reflectionSize > 0u)
    {
        const gp::ConstVectorView<gp::UInt8> reflView(bytes.data() + offset, static_cast<gp::USize>(reflectionSize));
        if (!ShaderReflectionData::deserialize(reflView, outEntry.reflection))
        {
            return false;
        }
        offset += static_cast<gp::USize>(reflectionSize);
    }

    gp::UInt32 depCount = 0u;
    if (!readUInt32(bytes, offset, depCount))
    {
        return false;
    }

    // Bounds check: each dependency needs at least 44 bytes (4 len + 32 hash + 8 timestamp).
    if (static_cast<gp::USize>(depCount) > ((bytes.size() - offset) / 44u))
    {
        return false;
    }

    outEntry.dependencies.reserve(static_cast<gp::USize>(depCount));
    for (gp::UInt32 i = 0u; i < depCount; ++i)
    {
        ShaderSourceDependency dep{};
        if (!readString(bytes, offset, dep.virtualPath))
        {
            return false;
        }
        for (gp::USize w = 0u; w < 4u; ++w)
        {
            if (!readUInt64(bytes, offset, dep.contentHash.words[w]))
            {
                return false;
            }
        }
        if (!readUInt64(bytes, offset, dep.lastWriteTimestampNs))
        {
            return false;
        }
        outEntry.dependencies.pushBack(std::move(dep));
    }

    return offset == bytes.size();
}

}   // namespace gp::shaderc
