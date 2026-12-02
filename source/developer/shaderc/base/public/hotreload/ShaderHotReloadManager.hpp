// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "hashing/HashingTypes.hpp"
#include "hotreload/IShaderFileWatcher.hpp"
#include "hotreload/ShaderHotReloadTypes.hpp"
#include "ShaderC.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep
#include "threading/sync/Mutex.hpp"

namespace gp::shaderc
{

class ShaderCompilerManager;

/// @brief Incremental, debounce-coalesced, generation-tracked shader hot-reload coordinator.
/// @details Connects `IShaderFileWatcher` (future OS `FileWatcher` or mock watcher), `ShaderDependencyGraph`,
///          `IShaderIncludeResolver`, and `ShaderCompilerManager`:
///          1. Absorbs rapid editor save storms over a configurable `debounceWindowNs`.
///          2. Filters timestamp-only no-op saves via SHA-256 content-hash comparison.
///          3. Fans out transitive `#include` invalidation via `ShaderDependencyGraph::collectAffectedShaders()`.
///          4. Recompiles affected shaders via `ShaderCompilerManager::compileBatch()`.
///          5. Queues atomic frame-boundary `ShaderHotReloadEvent`s on success, or preserves the last-known-good
///             shader and emits `ShaderHotReloadErrorEvent` diagnostics on syntax error.
class GP_SHADERC_API ShaderHotReloadManager
{
public:
    /// @brief Constructs an uninitialized hot-reload manager.
    ShaderHotReloadManager() noexcept = default;

    /// @brief Destroys the hot-reload manager.
    ~ShaderHotReloadManager() noexcept = default;

    ShaderHotReloadManager(const ShaderHotReloadManager&) = delete;
    ShaderHotReloadManager& operator=(const ShaderHotReloadManager&) = delete;
    ShaderHotReloadManager(ShaderHotReloadManager&&) = delete;
    ShaderHotReloadManager& operator=(ShaderHotReloadManager&&) = delete;

public:
    /// @brief Binds the hot-reload manager to its compiler, dependency graph, include resolver, and optional file
    ///        watcher.
    /// @param[in] compiler Non-owning compiler manager used to execute incremental batch recompiles.
    /// @param[in] dependencyGraph Non-owning `#include` dependency graph for reverse transitive invalidation.
    /// @param[in] includeResolver Optional virtual include resolver used for content-hash change filtering.
    /// @param[in] fileWatcher Optional OS or mock `IShaderFileWatcher` polled during `tick()`.
    /// @param[in] config Debounce window and hash-filtering configuration.
    void initialize(
        ShaderCompilerManager& compiler,
        ShaderDependencyGraph& dependencyGraph,
        const IShaderIncludeResolver* includeResolver = nullptr,
        IShaderFileWatcher* fileWatcher = nullptr,
        const ShaderHotReloadConfig& config = ShaderHotReloadConfig{}
    ) noexcept;

    /// @brief Registers a compiled shader for hot-reload tracking and records its initial dependencies.
    /// @param[in] request Original compilation request reused when recompiling on file modification.
    /// @param[in] initialResult Initial valid compilation result retained as the last-known-good fallback.
    /// @param[in] shaderKey Unique logical shader key registered in `ShaderDependencyGraph`.
    /// @return Non-zero `ShaderHandleId` on success, or `kInvalidShaderHandleId` on invalid input.
    [[nodiscard]] ShaderHandleId registerTrackedShader(
        const ShaderCompileRequest& request, const ShaderCompileResult& initialResult, gp::StringView shaderKey
    ) noexcept;

    /// @brief Stops tracking `handleId` and removes its shader entry from `ShaderDependencyGraph`.
    /// @param[in] handleId Handle previously returned by `registerTrackedShader()`.
    /// @return True if found and unregistered; false otherwise.
    bool unregisterTrackedShader(ShaderHandleId handleId) noexcept;

    /// @brief Manually injects a file modification event into the debounce queue.
    /// @details Useful both for explicit editor reload commands and for event-driven OS watchers that push callbacks.
    /// @param[in] virtualPath Canonical virtual path of the modified shader or header file.
    /// @param[in] eventTimestampNs Monotonic timestamp in nanoseconds when the modification occurred.
    void notifyFileChanged(gp::StringView virtualPath, gp::UInt64 eventTimestampNs) noexcept;

    /// @brief Polls the attached `IShaderFileWatcher`, flushes matured debounce entries, and recompiles affected
    ///        shaders.
    /// @param[in] currentTimestampNs Current monotonic clock timestamp in nanoseconds.
    /// @return Number of shaders recompiled during this tick (succeeded + failed).
    gp::USize tick(gp::UInt64 currentTimestampNs) noexcept;

    /// @brief Drains all completed successful hot-reload events ready for frame-boundary RHI swaps.
    /// @param[out] outEvents Cleared and populated with pending `ShaderHotReloadEvent` records.
    void pollReloadEvents(gp::Vector<ShaderHotReloadEvent>& outEvents) noexcept;

    /// @brief Drains all hot-reload error notifications emitted since the last poll.
    /// @param[out] outErrors Cleared and populated with pending `ShaderHotReloadErrorEvent` records.
    void pollErrorEvents(gp::Vector<ShaderHotReloadErrorEvent>& outErrors) noexcept;

    /// @brief Returns the current generation counter for `handleId` (`0` if unregistered).
    /// @param[in] handleId Tracked shader handle.
    /// @return Generation counter (`1` initially, incremented on every successful hot reload).
    [[nodiscard]] gp::UInt32 getShaderGeneration(ShaderHandleId handleId) const noexcept;

    /// @brief Copies the current last-known-good `ShaderCompileResult` for `handleId`.
    /// @param[in] handleId Tracked shader handle.
    /// @param[out] outResult Receives the last-known-good compile result on success.
    /// @return True if `handleId` is registered; false otherwise.
    [[nodiscard]] bool getLastKnownGoodResult(ShaderHandleId handleId, ShaderCompileResult& outResult) const noexcept;

    /// @brief Returns the number of currently tracked shaders.
    /// @return Tracked shader count.
    [[nodiscard]] gp::USize getTrackedShaderCount() const noexcept;

    /// @brief Returns a snapshot of cumulative hot-reload telemetry counters.
    /// @return Current `ShaderHotReloadStats`.
    [[nodiscard]] ShaderHotReloadStats getStats() const noexcept;

private:
    /// @brief Internal state for one tracked shader.
    struct TrackedShader
    {
        ShaderHandleId handleId{ kInvalidShaderHandleId };
        gp::String shaderKey{};
        ShaderCompileRequest request{};
        ShaderCompileResult lastKnownGood{};
        gp::UInt32 generation{ 1u };
    };

    /// @brief Pending debounced file-change entry.
    struct PendingFileChange
    {
        gp::String virtualPath{};
        gp::UInt64 lastEventTimestampNs{ 0ULL };
    };

    /// @brief Cached last-seen SHA-256 content hash for a watched virtual file.
    struct FileHashRecord
    {
        gp::String virtualPath{};
        gp::hashing::Hash256 contentHash{};
    };

    /// @brief Records or updates a virtual file's last-seen SHA-256 content hash while holding `m_mutex`.
    void updateKnownFileHashLocked(gp::StringView virtualPath, const gp::hashing::Hash256& hash) noexcept;

    /// @brief Checks whether `virtualPath`'s current hash matches the last-seen hash while holding `m_mutex`.
    [[nodiscard]] bool
        isContentUnchangedLocked(gp::StringView virtualPath, const gp::hashing::Hash256& newHash) const noexcept;

    /// @brief Queues or coalesces a file change into `m_pendingChanges` while holding `m_mutex`.
    void enqueueFileChangeLocked(gp::StringView virtualPath, gp::UInt64 eventTimestampNs) noexcept;

private:
    ShaderCompilerManager* m_compiler{ nullptr };
    ShaderDependencyGraph* m_dependencyGraph{ nullptr };
    const IShaderIncludeResolver* m_includeResolver{ nullptr };
    IShaderFileWatcher* m_fileWatcher{ nullptr };
    ShaderHotReloadConfig m_config{};

    gp::Vector<TrackedShader> m_trackedShaders{};
    gp::Vector<PendingFileChange> m_pendingChanges{};
    gp::Vector<FileHashRecord> m_knownFileHashes{};
    gp::Vector<ShaderHotReloadEvent> m_completedReloads{};
    gp::Vector<ShaderHotReloadErrorEvent> m_reloadErrors{};

    ShaderHandleId m_nextHandleId{ 1ULL };
    ShaderHotReloadStats m_stats{};
    mutable gp::thread::Mutex m_mutex{};
};

}   // namespace gp::shaderc
