// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "ShaderC.hpp"
#include "ShaderCacheKey.hpp"
#include "ShaderCForward.hpp"   // IWYU pragma: keep
#include "ShaderCompileDesc.hpp"
#include "threading/atomics/Atomic.hpp"

namespace gp::thread
{
class JobSystem;
}   // namespace gp::thread

namespace gp::shaderc
{

/// @brief Dependency-injected configuration binding `ShaderCompilerManager` to format plugins, caching, and job fibers.
struct ShaderCompilerManagerConfig
{
    /// @brief Format backend registry (defaults to `ShaderFormatRegistry::get()` when null).
    const ShaderFormatRegistry* formatRegistry{ nullptr };

    /// @brief Optional virtual `#include` resolver for loading shader files and computing content-addressed cache keys.
    const IShaderIncludeResolver* includeResolver{ nullptr };

    /// @brief Optional two-tier L1/L2 Derived Data Cache (`nullptr` disables caching).
    ShaderCache* shaderCache{ nullptr };

    /// @brief Optional bidirectional `#include` dependency graph automatically updated on every successful compile.
    ShaderDependencyGraph* dependencyGraph{ nullptr };

    /// @brief Optional M:N fiber `JobSystem` for parallel batch compilation (`nullptr` runs batches inline).
    gp::thread::JobSystem* jobSystem{ nullptr };
};

/// @brief Lock-free cumulative compilation telemetry reported by `ShaderCompilerManager`.
struct ShaderCompilerManagerStats
{
    /// @brief Total number of compilation requests processed.
    gp::UInt64 totalRequests{ 0ULL };

    /// @brief Requests satisfied from `ShaderCache` without invoking an `IShaderFormat` backend.
    gp::UInt64 cacheHits{ 0ULL };

    /// @brief Requests that missed the cache and invoked an `IShaderFormat` backend.
    gp::UInt64 cacheMisses{ 0ULL };

    /// @brief Duplicate requests coalesced within `compileBatch()` without redundant backend compiles.
    gp::UInt64 batchDeduplicated{ 0ULL };

    /// @brief Requests that completed with valid bytecode.
    gp::UInt64 succeededCompiles{ 0ULL };

    /// @brief Requests that failed validation or backend compilation.
    gp::UInt64 failedCompiles{ 0ULL };
};

/// @brief Central orchestrator for synchronous and parallel batch shader compilation, DDC lookup, and dependency
///        tracking.
/// @details Coordinates `ShaderFormatRegistry`, `IShaderIncludeResolver`, `ShaderCache`, `ShaderDependencyGraph`, and
///          `gp::thread::JobSystem`. Batch compilation deduplicates identical `ShaderCacheKey` requests before fanning
///          out unique compilation jobs across `FiberStackTier::Large512KiB` fibers (required for compiler frontends).
class GP_SHADERC_API ShaderCompilerManager
{
public:
    /// @brief Constructs an uninitialized compiler manager.
    ShaderCompilerManager() noexcept = default;

    /// @brief Destroys the compiler manager.
    ~ShaderCompilerManager() noexcept = default;

    ShaderCompilerManager(const ShaderCompilerManager&) = delete;
    ShaderCompilerManager& operator=(const ShaderCompilerManager&) = delete;
    ShaderCompilerManager(ShaderCompilerManager&&) = delete;
    ShaderCompilerManager& operator=(ShaderCompilerManager&&) = delete;

public:
    /// @brief Configures the manager with its format registry, include resolver, cache, dependency graph, and job
    ///        system.
    /// @param[in] config Non-owning dependency configuration.
    void initialize(const ShaderCompilerManagerConfig& config) noexcept;

    /// @brief Computes a deterministic 256-bit `ShaderCacheKey` for `request` and `formatVersion`.
    /// @details Hashes root source bytes (inline override or resolved via `includeResolver`), entry point, frequency,
    ///          target format, format version, shader model, optimization level, matrix packing, compile flags, and
    ///          order-independent macros.
    /// @param[in] request Compilation request to hash.
    /// @param[in] formatVersion Backend schema version from `IShaderFormat::getFormatVersion()`.
    /// @param[out] outKey Receives the computed 256-bit cache key on success.
    /// @return True on success; false if `request` is invalid or its root source cannot be resolved.
    [[nodiscard]] bool computeCacheKey(
        const ShaderCompileRequest& request, gp::UInt32 formatVersion, ShaderCacheKey& outKey
    ) const noexcept;

    /// @brief Compiles a single shader synchronously (checking L1/L2 DDC unless `BypassCache` is set).
    /// @param[in] request Compilation specification.
    /// @param[out] outResult Receives bytecode, reflection, dependencies, diagnostics, and telemetry.
    /// @return True when compilation or cache lookup produced valid bytecode; false otherwise.
    [[nodiscard]] bool compileSync(const ShaderCompileRequest& request, ShaderCompileResult& outResult) noexcept;

    /// @brief Compiles a batch of shader requests with automatic duplicate coalescing and optional parallel execution
    ///        on `gp::thread::JobSystem`.
    /// @param[in] requests Contiguous list of compilation requests.
    /// @param[out] outResults Resized to `requests.size()` and populated 1:1 with each request's `ShaderCompileResult`.
    /// @return Number of requests in the batch that succeeded (`outResults[i].isValid()`).
    [[nodiscard]] gp::USize compileBatch(
        gp::ConstVectorView<ShaderCompileRequest> requests, gp::Vector<ShaderCompileResult>& outResults
    ) noexcept;

    /// @brief Returns an atomic snapshot of cumulative compilation statistics.
    /// @return Current `ShaderCompilerManagerStats`.
    [[nodiscard]] ShaderCompilerManagerStats getStats() const noexcept;

    /// @brief Resets all cumulative telemetry counters to zero.
    void resetStats() noexcept;

private:
    /// @brief Registers a compiled result's dependencies into `m_config.dependencyGraph` when configured.
    void recordDependencies(const ShaderCompileRequest& request, const ShaderCompileResult& result) noexcept;

private:
    ShaderCompilerManagerConfig m_config{};
    gp::thread::Atomic<gp::UInt64> m_totalRequests{ 0ULL };
    gp::thread::Atomic<gp::UInt64> m_cacheHits{ 0ULL };
    gp::thread::Atomic<gp::UInt64> m_cacheMisses{ 0ULL };
    gp::thread::Atomic<gp::UInt64> m_batchDeduplicated{ 0ULL };
    gp::thread::Atomic<gp::UInt64> m_succeededCompiles{ 0ULL };
    gp::thread::Atomic<gp::UInt64> m_failedCompiles{ 0ULL };
};

}   // namespace gp::shaderc
