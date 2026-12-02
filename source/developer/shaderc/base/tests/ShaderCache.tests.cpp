// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderCache.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "platforms/base/system/Paths.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

namespace
{

/// @brief Constructs a unique `ShaderCacheKey` from a label string.
/// @param[in] label Seed label.
/// @return Valid 256-bit `ShaderCacheKey`.
[[nodiscard]] ShaderCacheKey makeKey(const gp::StringView label) noexcept
{
    ShaderCacheKeyBuilder builder{};
    builder.appendString(label);
    return builder.finalize();
}

/// @brief Constructs a valid `ShaderCacheEntry` with `byteCount` synthetic bytecode bytes.
/// @param[in] byteCount Size of bytecode payload.
/// @param[in] fillByte Byte fill pattern.
/// @return Populated `ShaderCacheEntry`.
[[nodiscard]] ShaderCacheEntry makeEntry(const gp::USize byteCount, const gp::UInt8 fillByte = 0xABu) noexcept
{
    ShaderCacheEntry entry{};
    entry.targetFormat = ShaderTargetFormat::VulkanSM6;
    entry.frequency = rhi::shader::ShaderFrequency::Pixel;
    entry.codeHash = rhi::shader::ShaderHash(0x1122334455667788ULL, 0x99AABBCCDDEEFF00ULL);
    entry.bytecode.resize(byteCount, fillByte);
    entry.reflection.frequency = rhi::shader::ShaderFrequency::Pixel;
    entry.reflection.entryPointName = gp::String("mainPS");
    entry.reflection.debugName = gp::String("TestPS");

    ShaderSourceDependency dep{};
    dep.virtualPath = gp::String("/Engine/Shaders/Test.hlsl");
    dep.contentHash = gp::hashing::Hash256(1ULL, 2ULL, 3ULL, 4ULL);
    dep.lastWriteTimestampNs = 123456ULL;
    entry.dependencies.pushBack(dep);
    return entry;
}

/// @brief Builds a unique temporary directory for L2 disk cache tests.
/// @param[in] suffix Test-specific suffix.
/// @return Physical directory path.
[[nodiscard]] gp::String makeTempCacheDir(const gp::StringView suffix) noexcept
{
    gp::String dir(gp::platform::Paths::tempDir());
    if (!dir.isEmpty() && (dir[dir.size() - 1u] != '/') && (dir[dir.size() - 1u] != '\\'))
    {
        dir.pushBack('/');
    }
    dir.append(gp::StringView("gp_shaderc_ddc_test_"));
    dir.append(suffix);
    return dir;
}

}   // namespace

TEST(ShaderCacheTest, MemoryTierHitMissAndLruEviction)
{
    ShaderCache cache{};
    ShaderCacheConfig cfg{};
    cfg.enableMemoryCache = true;
    cfg.enableDiskCache = false;
    cfg.maxMemoryEntries = 2u;
    cfg.maxMemoryBytes = 1024u;
    ASSERT_TRUE(cache.initialize(cfg));

    const ShaderCacheKey keyA = makeKey(gp::StringView("ShaderA"));
    const ShaderCacheKey keyB = makeKey(gp::StringView("ShaderB"));
    const ShaderCacheKey keyC = makeKey(gp::StringView("ShaderC"));

    ShaderCacheEntry out{};
    EXPECT_FALSE(cache.tryGet(keyA, out));

    ASSERT_TRUE(cache.put(keyA, makeEntry(16u, 0x11u)));
    ASSERT_TRUE(cache.put(keyB, makeEntry(16u, 0x22u)));

    // Touch keyA so keyB becomes least-recently-used
    ASSERT_TRUE(cache.tryGet(keyA, out));
    EXPECT_EQ(out.bytecode[0u], 0x11u);

    // Inserting keyC must evict keyB, keeping keyA and keyC
    ASSERT_TRUE(cache.put(keyC, makeEntry(16u, 0x33u)));
    EXPECT_TRUE(cache.tryGet(keyA, out));
    EXPECT_TRUE(cache.tryGet(keyC, out));
    EXPECT_FALSE(cache.tryGet(keyB, out));

    const ShaderCacheStats stats = cache.getStats();
    EXPECT_EQ(stats.memoryHits, 3ULL);
    EXPECT_EQ(stats.misses, 2ULL);
    EXPECT_EQ(stats.evictions, 1ULL);
    EXPECT_EQ(stats.currentMemoryEntries, 2u);
    EXPECT_EQ(stats.currentMemoryBytes, 32u);
}

TEST(ShaderCacheTest, DiskTierRoundTripPromotionAndCorruptionRejection)
{
    const gp::String cacheDir = makeTempCacheDir(gp::StringView("roundtrip"));
    static_cast<void>(gp::platform::FileSystem::removeDirectoryTree(cacheDir.view()));

    ShaderCache cache{};
    ShaderCacheConfig cfg{};
    cfg.diskCacheDirectory = cacheDir;
    cfg.enableMemoryCache = true;
    cfg.enableDiskCache = true;
    ASSERT_TRUE(cache.initialize(cfg));

    const ShaderCacheKey key = makeKey(gp::StringView("DiskShaderPS"));
    const ShaderCacheEntry original = makeEntry(64u, 0x5Au);

    ASSERT_TRUE(cache.put(key, original));

    // Verify sharded path `<root>/<hh>/<64-hex>.gpshc` exists on disk
    gp::String diskPath{};
    ASSERT_TRUE(cache.buildDiskEntryPath(key, diskPath));
    EXPECT_TRUE(gp::platform::FileSystem::isFile(diskPath.view()));

    // Clear L1 memory so next tryGet() must serve from L2 disk and promote back to L1
    cache.clearMemory();
    EXPECT_EQ(cache.getStats().currentMemoryEntries, 0u);

    ShaderCacheEntry loaded{};
    ASSERT_TRUE(cache.tryGet(key, loaded));
    EXPECT_EQ(loaded.targetFormat, original.targetFormat);
    EXPECT_EQ(loaded.frequency, original.frequency);
    EXPECT_EQ(loaded.codeHash, original.codeHash);
    EXPECT_EQ(loaded.bytecode, original.bytecode);
    EXPECT_EQ(loaded.reflection, original.reflection);
    ASSERT_EQ(loaded.dependencies.size(), 1u);
    EXPECT_EQ(loaded.dependencies[0u], original.dependencies[0u]);

    ShaderCacheStats stats = cache.getStats();
    EXPECT_EQ(stats.diskHits, 1ULL);
    EXPECT_EQ(stats.currentMemoryEntries, 1u);

    // Corrupt a payload byte on disk, clear L1, and verify CRC rejection + cleanup
    cache.clearMemory();
    gp::Vector<gp::UInt8> rawDiskBytes{};
    ASSERT_TRUE(gp::platform::FileSystem::readAllBytes(diskPath.view(), rawDiskBytes).hasValue());
    ASSERT_GT(rawDiskBytes.size(), 16u);
    rawDiskBytes[rawDiskBytes.size() - 1u] ^= 0xFFu;
    ASSERT_TRUE(
        gp::platform::FileSystem::writeAllBytes(diskPath.view(), rawDiskBytes.data(), rawDiskBytes.size()).hasValue()
    );

    EXPECT_FALSE(cache.tryGet(key, loaded));
    stats = cache.getStats();
    EXPECT_EQ(stats.corruptedDiskEntries, 1ULL);
    EXPECT_FALSE(gp::platform::FileSystem::exists(diskPath.view()));

    ASSERT_TRUE(cache.clearDisk());
    static_cast<void>(gp::platform::FileSystem::removeDirectoryTree(cacheDir.view()));
}

TEST(ShaderCacheTest, InvalidateAndInvalidInputsAreHandledCleanly)
{
    ShaderCache cache{};
    ShaderCacheConfig cfg{};
    cfg.enableMemoryCache = true;
    cfg.enableDiskCache = false;
    ASSERT_TRUE(cache.initialize(cfg));

    const ShaderCacheKey invalidKey{};
    const ShaderCacheEntry invalidEntry{};
    const ShaderCacheKey validKey = makeKey(gp::StringView("ValidShader"));
    const ShaderCacheEntry validEntry = makeEntry(8u);

    EXPECT_FALSE(cache.put(invalidKey, validEntry));
    EXPECT_FALSE(cache.put(validKey, invalidEntry));
    EXPECT_FALSE(cache.invalidate(invalidKey));

    ASSERT_TRUE(cache.put(validKey, validEntry));
    EXPECT_TRUE(cache.invalidate(validKey));
    EXPECT_FALSE(cache.invalidate(validKey));

    ShaderCacheEntry out{};
    EXPECT_FALSE(cache.tryGet(validKey, out));
}

}   // namespace gp::shaderc::tests
