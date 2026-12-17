// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Array.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include "pipeline/ComputePipelineState.hpp"
#include "platforms/base/system/ScopedThread.hpp"
#include "Renderer.hpp"
#include "shaders/ComputeShader.hpp"
#include "threading/atomics/Atomic.hpp"
#include "threading/sync/Mutex.hpp"
#include "visbuffer/shading/ShadingBins.hpp"

namespace gp::renderer
{

/// @brief Telemetry snapshot of `ShadingBinPipelineCache` background compilation and fallback usage.
struct ShadingBinPipelineStats
{
public:
    UInt32 readyPipelineCount{ 0u };    ///< Specialized pipelines currently ready (including pre-warmed sky/fallback).
    UInt32 pendingCompileCount{ 0u };   ///< Permutations currently queued or compiling on the background thread.
    UInt64 backgroundCompileCount{ 0u };   ///< Cumulative pipelines compiled on the background OS thread.
    UInt64 fallbackDispatchCount{ 0u };    ///< Cumulative bin dispatches served by the pre-warmed fallback pipeline.
};

/// @brief Lock-free-lookup background PSO precompiler for `VisBufferShadeBin.hlsl` with a pre-warmed fallback material.
/// @details Synchronously pre-warms only the sky and fallback material pipelines at initialization so first-frame
///          shading never stalls on driver compilation. When a material requests a specialized feature permutation
///          whose pipeline is not yet compiled, `resolvePipeline()` enqueues compilation on a dedicated background OS
///          thread (full OS stack, safe for Vulkan driver PSO compilation) and immediately returns the pre-warmed
///          fallback pipeline. Once the background build finishes, subsequent frames switch to the specialized PSO
///          with zero render-thread hitch.
/// @note `initialize()` and `shutdown()` must be called on the render thread outside active command recording.
///       `resolvePipeline()` and `requestPrecompile()` are thread-safe.
class GP_RENDERER_API ShadingBinPipelineCache final
{
public:
    ShadingBinPipelineCache() noexcept = default;
    ~ShadingBinPipelineCache() noexcept;

    ShadingBinPipelineCache(const ShadingBinPipelineCache&) = delete;
    ShadingBinPipelineCache& operator=(const ShadingBinPipelineCache&) = delete;

    /// @brief Binds `shadeShader`, synchronously pre-warms sky + fallback PSOs, and starts the background compiler.
    /// @param[in] shadeShader Live `VisBufferShadeBin.hlsl` compute shader.
    /// @return True when sky and fallback pipelines were created; false if `shadeShader` or RHI is invalid.
    [[nodiscard]] bool initialize(rhi::shader::ComputeShader* shadeShader) noexcept;

    /// @brief Stops the background thread and releases all cached pipelines and the shader reference.
    void shutdown() noexcept;

    /// @brief Reports whether the cache is initialized with valid sky and fallback pipelines.
    /// @return True when ready to serve `resolvePipeline()` calls.
    [[nodiscard]] bool isInitialized() const noexcept
    {
        return m_isInitialized;
    }

    /// @brief Returns the `ComputeShader` this cache was initialized against (for hot-reload detection).
    /// @return Non-owning shader pointer, or `nullptr` when uninitialized.
    [[nodiscard]] rhi::shader::ComputeShader* getShader() const noexcept
    {
        return m_shader.get();
    }

    /// @brief Proactively queues background compilation of `domain` if not already compiled or queued.
    /// @param[in] domain Target feature specialization domain.
    void requestPrecompile(const ShadingBinFeatureDomain& domain) noexcept;

    /// @brief Resolves the specialized pipeline for `domain`, falling back immediately if still compiling offline.
    /// @details Uses an acquire-load fast path so already-compiled permutations take zero locks.
    /// @param[in] domain Target feature specialization domain.
    /// @param[out] outUsedFallback Set to true if the fallback pipeline was returned while compiling in the background.
    /// @return Specialized pipeline when ready, or the pre-warmed fallback/sky pipeline otherwise (`nullptr` if
    ///         uninitialized).
    [[nodiscard]] rhi::pipeline::ComputePipelineState*
        resolvePipeline(const ShadingBinFeatureDomain& domain, bool& outUsedFallback) noexcept;

    /// @brief Returns the pipeline of a compiled material shader (P8.1) for `domain`, creating it on first use.
    /// @details Compiled materials are separate `VisBufferShadeBin.hlsl` builds, one per material shader; each
    ///          specializes like the uber shader. They are cached here so a hot reload or a shutdown drops them with
    ///          the uber pipelines.
    /// @note Thread-safe. shortcut: the first use of a (shader, domain) pair creates the PSO on the calling thread
    ///       (a one-time hitch per material shape); route it through the background worker once scenes stream
    ///       material shapes in mid-play.
    /// @param[in] shader Live compiled-material compute shader.
    /// @param[in] domain Target feature specialization domain.
    /// @return The pipeline, or `nullptr` if creation failed (the caller falls back to the uber pipeline).
    [[nodiscard]] rhi::pipeline::ComputePipelineState*
        resolveCompiledPipeline(rhi::shader::ComputeShader* shader, const ShadingBinFeatureDomain& domain) noexcept;

    /// @brief Blocks until all currently queued background compilations have finished (for deterministic tests).
    void waitUntilIdle() noexcept;

    /// @brief Returns current telemetry counters.
    /// @return Snapshot of ready/pending counts, background builds, and fallback dispatches.
    [[nodiscard]] ShadingBinPipelineStats getStats() const noexcept;

private:
    /// @brief Per-slot compilation lifecycle state.
    enum class SlotState : UInt32
    {
        Empty = 0u,
        Queued = 1u,
        Ready = 2u,
        Failed = 3u
    };

    static constexpr UInt32 kVariantCount = ShadingBinFeatureDomain::kSpecializationVariantCount;

    /// @brief Compiles one specialized pipeline synchronously on the calling thread.
    /// @param[in] domain Feature domain to specialize.
    /// @return Compiled pipeline reference (invalid on failure).
    [[nodiscard]] rhi::pipeline::ComputePipelineStateRef
        compileSpecializedPipeline(const ShadingBinFeatureDomain& domain) const noexcept;

    /// @brief Creates one specialized pipeline of `shader` synchronously on the calling thread.
    /// @param[in] shader Compute shader to specialize.
    /// @param[in] domain Feature domain to specialize.
    /// @return Pipeline reference (invalid on failure).
    [[nodiscard]] static rhi::pipeline::ComputePipelineStateRef
        createSpecializedPipeline(rhi::shader::ComputeShader* shader, const ShadingBinFeatureDomain& domain) noexcept;

    /// @brief One compiled-material pipeline.
    struct CompiledPipeline
    {
        rhi::shader::ComputeShaderRef shader{};              ///< Keeps the key's address alive.
        UInt32 specializationId{ 0u };                       ///< `ShadingBinFeatureDomain::toSpecializationId()`.
        rhi::pipeline::ComputePipelineStateRef pipeline{};   ///< Null if creation failed (not retried).
    };

    /// @brief Dedicated OS worker loop draining `m_pendingQueue`.
    void workerLoop() noexcept;

    rhi::shader::ComputeShaderRef m_shader{};
    rhi::pipeline::ComputePipelineStateRef m_skyPipeline{};
    rhi::pipeline::ComputePipelineStateRef m_fallbackPipeline{};

    gp::Array<rhi::pipeline::ComputePipelineStateRef, kVariantCount> m_slotPipelines{};
    gp::Array<gp::thread::Atomic<UInt32>, kVariantCount> m_slotStates{};

    mutable gp::thread::Mutex m_queueMutex{};
    gp::Vector<ShadingBinFeatureDomain> m_pendingQueue{};

    gp::thread::Atomic<UInt32> m_wakeEpoch{ 0u };
    gp::thread::Atomic<UInt32> m_pendingCount{ 0u };
    gp::thread::Atomic<UInt32> m_readyCount{ 0u };
    gp::thread::Atomic<UInt64> m_backgroundCompileCount{ 0u };
    gp::thread::Atomic<UInt64> m_fallbackDispatchCount{ 0u };
    gp::thread::Atomic<bool> m_shutdownRequested{ false };

    gp::thread::Mutex m_compiledMutex{};
    gp::Vector<CompiledPipeline> m_compiledPipelines{};

    gp::UniquePtr<gp::platform::ScopedThread> m_worker{};
    bool m_isInitialized{ false };
};

}   // namespace gp::renderer
