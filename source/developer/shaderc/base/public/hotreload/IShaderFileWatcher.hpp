// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "ShaderC.hpp"

namespace gp::shaderc
{

/// @brief Filesystem modification kind reported by an `IShaderFileWatcher` implementation.
enum class ShaderFileEventKind : gp::UInt8
{
    Modified = 0u,
    Created = 1u,
    Deleted = 2u,
    Renamed = 3u
};

/// @brief Single file change notification emitted by an `IShaderFileWatcher`.
struct ShaderFileEvent
{
    /// @brief Kind of filesystem change observed.
    ShaderFileEventKind kind{ ShaderFileEventKind::Modified };

    /// @brief Canonical virtual path of the modified shader or header (e.g., `"/Engine/Shaders/BRDF.hlsli"`).
    gp::String virtualPath{};

    /// @brief Monotonic timestamp in nanoseconds when the event was observed.
    gp::UInt64 timestampNs{ 0ULL };

    /// @brief Memberwise equality comparison.
    /// @param[in] rhs Event to compare against.
    /// @return True when kind, path, and timestamp match.
    [[nodiscard]] bool operator==(const ShaderFileEvent& rhs) const noexcept
    {
        return (kind == rhs.kind) && (virtualPath == rhs.virtualPath) && (timestampNs == rhs.timestampNs);
    }
};

/// @brief Abstract OS-independent file-watching seam for shader hot reload.
/// @details Decouples `ShaderHotReloadManager` from platform-specific kernel watchers (`ReadDirectoryChangesW` on
///          Windows, `inotify` on Linux, `FSEvents` on macOS). A future engine `FileWatcher` class plugs in directly
///          through a thin adapter implementing this interface, while unit tests supply deterministic mock watchers.
class GP_SHADERC_API IShaderFileWatcher
{
public:
    /// @brief Default constructor.
    IShaderFileWatcher() noexcept = default;

    /// @brief Virtual destructor.
    virtual ~IShaderFileWatcher() noexcept = default;

    IShaderFileWatcher(const IShaderFileWatcher&) = delete;
    IShaderFileWatcher& operator=(const IShaderFileWatcher&) = delete;
    IShaderFileWatcher(IShaderFileWatcher&&) = delete;
    IShaderFileWatcher& operator=(IShaderFileWatcher&&) = delete;

public:
    /// @brief Begins watching `physicalDirectory` recursively and maps detected changes under `virtualMountPrefix`.
    /// @param[in] virtualMountPrefix Leading-slash virtual mount prefix (e.g., `"/Engine/Shaders"`).
    /// @param[in] physicalDirectory Physical OS directory path to watch.
    /// @return True if the watch root was registered; false on invalid arguments or OS watch failure.
    [[nodiscard]] virtual bool
        addWatchRoot(gp::StringView virtualMountPrefix, gp::StringView physicalDirectory) noexcept = 0;

    /// @brief Stops watching the specified virtual mount prefix.
    /// @param[in] virtualMountPrefix Virtual mount prefix to remove.
    /// @return True if an existing watch root was removed; false otherwise.
    virtual bool removeWatchRoot(gp::StringView virtualMountPrefix) noexcept = 0;

    /// @brief Drains all pending filesystem change events accumulated since the last poll.
    /// @note Non-blocking; safe to invoke once per frame from `ShaderHotReloadManager::tick()`.
    /// @param[out] outEvents Appended with newly observed `ShaderFileEvent` records.
    virtual void pollEvents(gp::Vector<ShaderFileEvent>& outEvents) noexcept = 0;
};

}   // namespace gp::shaderc
