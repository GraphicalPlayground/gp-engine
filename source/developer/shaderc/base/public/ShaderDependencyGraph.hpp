// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "ShaderC.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep
#include "threading/sync/SharedMutex.hpp"

namespace gp::shaderc
{

/// @brief Thread-safe bidirectional `#include` dependency graph powering incremental hot-reload and cache invalidation.
/// @details Tracks two classes of directed edges:
///          - **Shader-to-File dependencies:** Each registered compiled shader (identified by a logical `shaderKey`)
///            depends on its root source file and any `#include` files it consumed.
///          - **File-to-File include edges:** A header `A.hlsli` including `B.hlsli` allows transitive reverse lookups
///            (`collectAffectedShaders({ "B.hlsli" })` discovers every shader that directly or indirectly includes
///            `B.hlsli`), even across arbitrarily deep include chains.
/// @note Reverse traversal uses an explicit visited set so malformed cyclic `#include` graphs terminate safely.
class GP_SHADERC_API ShaderDependencyGraph
{
public:
    /// @brief Constructs an empty dependency graph.
    ShaderDependencyGraph() noexcept = default;

    /// @brief Destroys the dependency graph.
    ~ShaderDependencyGraph() noexcept = default;

    ShaderDependencyGraph(const ShaderDependencyGraph&) = delete;
    ShaderDependencyGraph& operator=(const ShaderDependencyGraph&) = delete;
    ShaderDependencyGraph(ShaderDependencyGraph&&) = delete;
    ShaderDependencyGraph& operator=(ShaderDependencyGraph&&) = delete;

public:
    /// @brief Registers or atomically replaces the full dependency set for `shaderKey`.
    /// @details Removes any stale reverse edges from a previous compilation of `shaderKey` before inserting the new
    ///          dependencies, ensuring removed `#include` directives stop triggering false hot reloads.
    /// @param[in] shaderKey Unique identifier of the compiled shader/permutation (e.g., `"GBufferVS#perm3"`).
    /// @param[in] dependentVirtualPaths Canonical virtual paths of all source/header files consumed by `shaderKey`.
    void registerShaderDependencies(
        gp::StringView shaderKey, gp::ConstVectorView<gp::String> dependentVirtualPaths
    ) noexcept;

    /// @brief Records a directed `#include` edge from `parentVirtualPath` to `childVirtualPath`.
    /// @details Enables transitive invalidation: modifying `childVirtualPath` propagates upward to `parentVirtualPath`
    ///          and then to all shaders depending on `parentVirtualPath`. Duplicate edges are ignored.
    /// @param[in] parentVirtualPath File containing the `#include` directive.
    /// @param[in] childVirtualPath Included header file path.
    void registerIncludeEdge(gp::StringView parentVirtualPath, gp::StringView childVirtualPath) noexcept;

    /// @brief Removes `shaderKey` and all of its reverse edges from the graph.
    /// @param[in] shaderKey Shader identifier to remove.
    /// @return True if `shaderKey` existed and was removed; false otherwise.
    bool unregisterShader(gp::StringView shaderKey) noexcept;

    /// @brief Retrieves the direct file dependencies registered for `shaderKey`.
    /// @param[in] shaderKey Shader identifier to query.
    /// @param[out] outPaths Cleared and populated with the shader's direct file dependencies.
    /// @return True if `shaderKey` is registered; false otherwise.
    [[nodiscard]] bool getDirectDependencies(gp::StringView shaderKey, gp::Vector<gp::String>& outPaths) const noexcept;

    /// @brief Computes the deduplicated transitive set of shaders affected by modifications to `changedVirtualPaths`.
    /// @details Walks reverse file-to-file include edges via breadth-first search (cycle-safe) and collects every
    ///          registered shader depending on any reached file.
    /// @param[in] changedVirtualPaths Virtual file paths modified on disk or in memory.
    /// @param[out] outAffectedShaders Cleared and populated with unique affected shader keys.
    void collectAffectedShaders(
        gp::ConstVectorView<gp::String> changedVirtualPaths, gp::Vector<gp::String>& outAffectedShaders
    ) const noexcept;

    /// @brief Checks whether a directed `#include` cycle is reachable starting from `startVirtualPath`.
    /// @param[in] startVirtualPath Starting virtual file path.
    /// @return True if a cycle exists along outgoing include edges from `startVirtualPath`; false otherwise.
    [[nodiscard]] bool hasIncludeCycle(gp::StringView startVirtualPath) const noexcept;

    /// @brief Returns the number of currently tracked shader keys.
    /// @return Shader count.
    [[nodiscard]] gp::USize getTrackedShaderCount() const noexcept;

    /// @brief Returns the number of distinct virtual file nodes currently present in the graph.
    /// @return File node count.
    [[nodiscard]] gp::USize getTrackedFileCount() const noexcept;

    /// @brief Removes all shaders, files, and edges from the graph.
    void clear() noexcept;

private:
    /// @brief Forward record mapping one shader key to its direct file dependencies.
    struct ShaderNode
    {
        gp::String shaderKey{};
        gp::Vector<gp::String> directFiles{};
    };

    /// @brief File node storing outgoing `#include` edges, incoming parent edges, and directly dependent shaders.
    struct FileNode
    {
        gp::String virtualPath{};
        gp::Vector<gp::String> includes{};
        gp::Vector<gp::String> includedBy{};
        gp::Vector<gp::String> dependentShaders{};
    };

    /// @brief Locates a file node index by virtual path while holding `m_mutex`, or `npos` if absent.
    [[nodiscard]] gp::USize findFileNodeLocked(gp::StringView virtualPath) const noexcept;

    /// @brief Locates or creates a file node by virtual path while holding exclusive `m_mutex`.
    [[nodiscard]] gp::USize findOrAddFileNodeLocked(gp::StringView virtualPath) noexcept;

    /// @brief Locates a shader node index by key while holding `m_mutex`, or `npos` if absent.
    [[nodiscard]] gp::USize findShaderNodeLocked(gp::StringView shaderKey) const noexcept;

private:
    gp::Vector<ShaderNode> m_shaders{};
    gp::Vector<FileNode> m_files{};
    mutable gp::thread::SharedMutex m_mutex{};
};

}   // namespace gp::shaderc
