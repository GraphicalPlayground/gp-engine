// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/handles/SlotMap.hpp"
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "pipeline/ComputePipelineState.hpp"
#include "pipeline/GraphicsPipelineState.hpp"
#include "pipeline/GraphicsPipelineStateDesc.hpp"
#include "RDGBase.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "shaders/ShaderTypes.hpp"
#include "threading/sync/Mutex.hpp"

namespace gp::rdg
{

/// @brief Persistent cache of RHI pipeline state objects built from `RuntimeShaderRegistry` shaders.
/// @details Each entry remembers the shader generations it was built against. `resolve*()` compares them with the
///          registry's current generations; any difference (a hot-reloaded shader) rebuilds the pipeline on the spot,
///          so a shader swap costs nothing until a pass actually uses a dependent pipeline. If a rebuild fails, the
///          previous pipeline is kept (last-known-good) and the new generations are recorded so the failure is not
///          retried every frame.
/// @note `resolve*()` is thread-safe (recording workers); registration and removal are render-thread only, between
///       frames. Fixed-function state objects and the vertex declaration referenced by a graphics initializer are not
///       retained: the caller keeps them alive for the entry's lifetime.
class GP_RDG_API RuntimePSOCache final
{
public:
    /// @brief Binds the cache to the registry its shader handles refer to.
    /// @param[in] shaderRegistry Registry outliving the cache.
    explicit RuntimePSOCache(const RuntimeShaderRegistry& shaderRegistry) noexcept;

    ~RuntimePSOCache() noexcept = default;

    RuntimePSOCache(const RuntimePSOCache&) = delete;
    RuntimePSOCache& operator=(const RuntimePSOCache&) = delete;

    /// @brief Registers a graphics pipeline; it is built on the first resolve.
    /// @param[in] initializer Fixed-function state; its bound shader stages are overwritten at build time.
    /// @param[in] vertexShader Vertex shader handle.
    /// @param[in] pixelShader Pixel shader handle (invalid for depth-only pipelines).
    /// @return Handle of the new entry.
    [[nodiscard]] PipelineHandle registerGraphicsPipeline(
        const rhi::pipeline::GraphicsPipelineStateInitializer& initializer,
        ShaderAssetHandle vertexShader,
        ShaderAssetHandle pixelShader
    ) noexcept;

    /// @brief Registers a mesh-shader graphics pipeline (`MeshShader` + optional `PixelShader`); built on first
    /// resolve.
    /// @param[in] initializer Fixed-function state; its bound shader stages are overwritten at build time.
    /// @param[in] meshShader Mesh shader handle.
    /// @param[in] pixelShader Pixel shader handle (invalid for depth-only pipelines).
    /// @return Handle of the new entry.
    [[nodiscard]] PipelineHandle registerMeshGraphicsPipeline(
        const rhi::pipeline::GraphicsPipelineStateInitializer& initializer,
        ShaderAssetHandle meshShader,
        ShaderAssetHandle pixelShader
    ) noexcept;

    /// @brief Registers a compute pipeline; it is built on the first resolve.
    /// @param[in] computeShader Compute shader handle.
    /// @param[in] specializationConstants Optional ordered specialization constants matching `[[vk::constant_id(i)]]`.
    /// @return Handle of the new entry.
    [[nodiscard]] PipelineHandle registerComputePipeline(
        ShaderAssetHandle computeShader, rhi::shader::SpecializationView specializationConstants = {}
    ) noexcept;

    /// @brief Removes an entry; its pipeline reference goes to the deletion queue.
    /// @param[in] handle Pipeline handle.
    /// @return True if the entry was live.
    bool unregisterPipeline(PipelineHandle handle) noexcept;

    /// @brief Removes every entry and releases storage.
    void reset() noexcept;

    /// @brief Returns the graphics pipeline behind `handle`, rebuilding it first if a shader changed.
    /// @param[in] handle Graphics pipeline handle.
    /// @return Pipeline, or `nullptr` if `handle` is stale, names a compute entry, or was never built successfully.
    [[nodiscard]] rhi::pipeline::GraphicsPipelineState* resolveGraphicsPipeline(PipelineHandle handle) noexcept;

    /// @brief Returns the compute pipeline behind `handle`, rebuilding it first if its shader changed.
    /// @param[in] handle Compute pipeline handle.
    /// @return Pipeline, or `nullptr` if `handle` is stale, names a graphics entry, or was never built successfully.
    [[nodiscard]] rhi::pipeline::ComputePipelineState* resolveComputePipeline(PipelineHandle handle) noexcept;

    /// @brief Returns true when the next resolve of `handle` would rebuild.
    /// @param[in] handle Pipeline handle.
    /// @return Staleness of a live entry; false for stale handles.
    [[nodiscard]] bool isStale(PipelineHandle handle) const noexcept;

    /// @brief Returns the number of pipeline builds attempted since construction (telemetry and tests).
    /// @return Build count.
    [[nodiscard]] gp::UInt64 getBuildCount() const noexcept;

    /// @brief Returns the number of live entries.
    /// @return Entry count.
    [[nodiscard]] gp::USize getPipelineCount() const noexcept;

private:
    /// @brief Number of shader stages an entry tracks (vertex + pixel, or compute in slot 0).
    static constexpr gp::UInt32 kMaxTrackedShaders = 2u;

    /// @brief One cached pipeline.
    struct PipelineEntry
    {
        /// @brief Graphics fixed-function state (unused by compute entries).
        rhi::pipeline::GraphicsPipelineStateInitializer graphicsInitializer{};

        /// @brief Last successfully built graphics pipeline.
        rhi::pipeline::GraphicsPipelineStateRef graphicsPipeline{};

        /// @brief Last successfully built compute pipeline.
        rhi::pipeline::ComputePipelineStateRef computePipeline{};

        /// @brief Ordered 32-bit specialization constants applied to compute entries (`[[vk::constant_id(0..N-1)]]`).
        rhi::shader::SpecializationContainer computeSpecializationConstants{};

        /// @brief Shader handles: `{ vertex, pixel }` or `{ compute, invalid }`.
        ShaderAssetHandle shaders[kMaxTrackedShaders]{};

        /// @brief Registry generations the last build attempt used (`0` before the first build).
        gp::UInt32 builtGenerations[kMaxTrackedShaders]{};

        /// @brief True for a compute entry.
        bool isCompute{ false };

        /// @brief True for a mesh-shader graphics entry (`shaders[0]` is `MeshShader` instead of `VertexShader`).
        bool isMeshPipeline{ false };
    };

    /// @brief Returns true when any tracked shader generation differs from the registry's.
    /// @param[in] entry Entry to test.
    /// @return Staleness.
    [[nodiscard]] bool isEntryStale(const PipelineEntry& entry) const noexcept;

    /// @brief Rebuilds `entry` from the registry's current shaders, keeping the old pipeline on failure.
    /// @param[in,out] entry Entry to rebuild.
    void rebuild(PipelineEntry& entry) noexcept;

    /// @brief Returns `handle`'s entry, rebuilding it if stale. Requires `m_mutex`.
    /// @param[in] handle Pipeline handle.
    /// @return Entry, or `nullptr` if `handle` is stale.
    [[nodiscard]] PipelineEntry* resolveEntryLocked(PipelineHandle handle) noexcept;

    const RuntimeShaderRegistry* m_shaderRegistry{ nullptr };
    gp::SlotMap<PipelineEntry, PipelineTag> m_pipelines{};
    mutable gp::thread::Mutex m_mutex{};
    gp::UInt64 m_buildCount{ 0ULL };
};

}   // namespace gp::rdg
