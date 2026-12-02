// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "hotreload/IShaderFileWatcher.hpp"
#include "ShaderC.hpp"
#include "threading/sync/Mutex.hpp"

namespace gp::shaderc
{

/// @brief Portable polling implementation of `IShaderFileWatcher` built on Layer 0 `gp::platform::FileSystem`.
/// @details Recursively snapshots file modification timestamps and logical byte sizes under each watched physical
///          root directory and emits `Created`, `Modified`, and `Deleted` `ShaderFileEvent` notifications mapped onto
///          each root's virtual mount prefix. Rate-limited by `pollIntervalNs` (default `150 ms`) so per-frame
///          `pollEvents()` calls incur near-zero overhead between scans.
class GP_SHADERC_API PollingShaderFileWatcher final : public IShaderFileWatcher
{
public:
    /// @brief Default minimum interval between recursive directory scans (`150 ms` in nanoseconds).
    static constexpr gp::UInt64 kDefaultPollIntervalNs = 150'000'000ULL;

    /// @brief Constructs a polling shader file watcher with `kDefaultPollIntervalNs`.
    PollingShaderFileWatcher() noexcept = default;

    /// @brief Destroys the polling shader file watcher.
    virtual ~PollingShaderFileWatcher() noexcept override = default;

    PollingShaderFileWatcher(const PollingShaderFileWatcher&) = delete;
    PollingShaderFileWatcher& operator=(const PollingShaderFileWatcher&) = delete;
    PollingShaderFileWatcher(PollingShaderFileWatcher&&) = delete;
    PollingShaderFileWatcher& operator=(PollingShaderFileWatcher&&) = delete;

public:
    /// @brief Configures the minimum monotonic interval between filesystem scans (`0` polls on every call).
    /// @param[in] pollIntervalNs Minimum interval in nanoseconds.
    void setPollIntervalNs(gp::UInt64 pollIntervalNs) noexcept;

    /// @brief Returns the currently configured minimum poll interval in nanoseconds.
    /// @return Poll interval in nanoseconds.
    [[nodiscard]] gp::UInt64 getPollIntervalNs() const noexcept;

    /// @brief Returns the number of actively watched root directories.
    /// @return Active watch root count.
    [[nodiscard]] gp::USize getWatchRootCount() const noexcept;

    /// @copydoc IShaderFileWatcher::addWatchRoot()
    [[nodiscard]] virtual bool
        addWatchRoot(gp::StringView virtualMountPrefix, gp::StringView physicalDirectory) noexcept override;

    /// @copydoc IShaderFileWatcher::removeWatchRoot()
    virtual bool removeWatchRoot(gp::StringView virtualMountPrefix) noexcept override;

    /// @copydoc IShaderFileWatcher::pollEvents()
    virtual void pollEvents(gp::Vector<ShaderFileEvent>& outEvents) noexcept override;

private:
    /// @brief Cached metadata snapshot for a single watched file on disk.
    struct FileSnapshot
    {
        gp::String virtualPath{};
        gp::UInt64 lastWriteTimeNs{ 0ULL };
        gp::UInt64 fileSize{ 0ULL };
        bool seenInCurrentScan{ false };
    };

    /// @brief Registered watch root mapping a virtual mount prefix to a physical directory tree.
    struct WatchRoot
    {
        gp::String virtualMountPrefix{};
        gp::String physicalDirectory{};
        gp::Vector<FileSnapshot> files{};
    };

private:
    /// @brief Normalizes a virtual mount prefix to leading `'/'`, forward slashes, and no trailing `'/'`.
    /// @param[in] rawPrefix Input mount prefix.
    /// @return Normalized virtual prefix (empty on invalid input).
    [[nodiscard]] static gp::String normalizeVirtualPrefix(gp::StringView rawPrefix) noexcept;

    /// @brief Normalizes a physical directory path to forward slashes without a trailing separator.
    /// @param[in] rawDir Input physical directory path.
    /// @return Normalized directory path.
    [[nodiscard]] static gp::String normalizePhysicalDirectory(gp::StringView rawDir) noexcept;

    /// @brief Maps a physical file path inside `root.physicalDirectory` onto `root.virtualMountPrefix`.
    /// @param[in] root Watch root descriptor.
    /// @param[in] physicalFilePath Normalized physical file path from `FileSystem::iterateDirectoryRecursive()`.
    /// @return Canonical virtual path (e.g., `"/Engine/Shaders/private/Cube.hlsl"`).
    [[nodiscard]] static gp::String
        mapPhysicalToVirtual(const WatchRoot& root, gp::StringView physicalFilePath) noexcept;

    /// @brief Scans `root.physicalDirectory` recursively and diffs against `root.files`.
    /// @param[in,out] root Watch root to scan and update.
    /// @param[in] nowNs Monotonic timestamp stamped onto emitted events.
    /// @param[in] emitEvents True to append diff events to `outEvents`; false for initial baseline snapshot.
    /// @param[out] outEvents Event output list (ignored when `emitEvents == false`).
    static void scanWatchRoot(
        WatchRoot& root, gp::UInt64 nowNs, bool emitEvents, gp::Vector<ShaderFileEvent>& outEvents
    ) noexcept;

private:
    gp::Vector<WatchRoot> m_watchRoots{};
    gp::UInt64 m_pollIntervalNs{ kDefaultPollIntervalNs };
    gp::UInt64 m_lastPollTimestampNs{ 0ULL };
    mutable gp::thread::Mutex m_mutex{};
};

}   // namespace gp::shaderc
