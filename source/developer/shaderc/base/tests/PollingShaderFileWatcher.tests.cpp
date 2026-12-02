// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "hotreload/PollingShaderFileWatcher.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "platforms/base/system/Paths.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

namespace
{

/// @brief RAII temporary directory scoped to a single `PollingShaderFileWatcher` test case.
class ScopedWatchTempDir final
{
public:
    /// @brief Creates an empty temporary directory under the OS temp folder.
    /// @param[in] suffix Unique folder name suffix.
    explicit ScopedWatchTempDir(const gp::StringView suffix) noexcept
    {
        m_path = gp::String(gp::platform::Paths::tempDir());
        if (!m_path.isEmpty() && m_path[m_path.size() - 1u] != '/')
        {
            m_path.pushBack('/');
        }
        m_path.append("gp_shaderc_watch_test_");
        m_path.append(suffix);
        (void)gp::platform::FileSystem::removeDirectoryTree(m_path);
        (void)gp::platform::FileSystem::createDirectoryTree(m_path);
    }

    /// @brief Removes the temporary directory and all files inside it.
    ~ScopedWatchTempDir() noexcept
    {
        (void)gp::platform::FileSystem::removeDirectoryTree(m_path);
    }

    /// @brief Returns the physical path to the temporary directory.
    /// @return Directory path.
    [[nodiscard]] const gp::String& getPath() const noexcept
    {
        return m_path;
    }

private:
    gp::String m_path{};
};

}   // namespace

TEST(PollingShaderFileWatcherTests, RejectsInvalidOrDuplicateRoots)
{
    ScopedWatchTempDir tempDir("roots");
    PollingShaderFileWatcher watcher{};

    EXPECT_FALSE(watcher.addWatchRoot("", tempDir.getPath()));
    EXPECT_FALSE(watcher.addWatchRoot("/Engine/Shaders", ""));
    EXPECT_FALSE(watcher.addWatchRoot("/Engine/Shaders", "Z:/definitely/does/not/exist/gp_shaders"));

    EXPECT_TRUE(watcher.addWatchRoot("/Engine/Shaders", tempDir.getPath()));
    EXPECT_EQ(watcher.getWatchRootCount(), 1u);
    EXPECT_FALSE(watcher.addWatchRoot("/Engine/Shaders/", tempDir.getPath()));

    EXPECT_TRUE(watcher.removeWatchRoot("/Engine/Shaders"));
    EXPECT_EQ(watcher.getWatchRootCount(), 0u);
    EXPECT_FALSE(watcher.removeWatchRoot("/Engine/Shaders"));
}

TEST(PollingShaderFileWatcherTests, DetectsCreatedModifiedAndDeletedFilesRecursively)
{
    ScopedWatchTempDir tempDir("events");

    gp::String subDir = tempDir.getPath();
    subDir.append("/private");
    ASSERT_TRUE(gp::platform::FileSystem::createDirectoryTree(subDir).hasValue());

    gp::String existingFile = subDir;
    existingFile.append("/Cube.hlsl");
    ASSERT_TRUE(
        gp::platform::FileSystem::writeAllText(existingFile, "float4 mainPS() : SV_Target0 { return 1; }").hasValue()
    );

    PollingShaderFileWatcher watcher{};
    watcher.setPollIntervalNs(0ULL);
    ASSERT_TRUE(watcher.addWatchRoot("/Engine/Shaders", tempDir.getPath()));

    // Baseline snapshot must not emit spurious events for pre-existing files.
    gp::Vector<ShaderFileEvent> events{};
    watcher.pollEvents(events);
    EXPECT_TRUE(events.isEmpty());

    // Modify existing file (different byte size guarantees immediate detection even within coarse FS timestamp ticks).
    ASSERT_TRUE(
        gp::platform::FileSystem::writeAllText(existingFile, "float4 mainPS() : SV_Target0 { return float4(1,0,0,1); }")
            .hasValue()
    );
    events.clear();
    watcher.pollEvents(events);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0u].kind, ShaderFileEventKind::Modified);
    EXPECT_EQ(events[0u].virtualPath, gp::String("/Engine/Shaders/private/Cube.hlsl"));

    // Create new file.
    gp::String createdFile = subDir;
    createdFile.append("/Common.hlsli");
    ASSERT_TRUE(gp::platform::FileSystem::writeAllText(createdFile, "static const float kPi = 3.14159f;").hasValue());
    events.clear();
    watcher.pollEvents(events);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0u].kind, ShaderFileEventKind::Created);
    EXPECT_EQ(events[0u].virtualPath, gp::String("/Engine/Shaders/private/Common.hlsli"));

    // Delete file.
    ASSERT_TRUE(gp::platform::FileSystem::removeFile(createdFile).hasValue());
    events.clear();
    watcher.pollEvents(events);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0u].kind, ShaderFileEventKind::Deleted);
    EXPECT_EQ(events[0u].virtualPath, gp::String("/Engine/Shaders/private/Common.hlsli"));
}

}   // namespace gp::shaderc::tests
