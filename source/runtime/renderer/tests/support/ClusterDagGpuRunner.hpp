// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"
#include "CoreMinimal.hpp"                     // IWYU pragma: keep
#include "maths/vector/Vector3.hpp"
#include "pipeline/ComputePipelineState.hpp"   // IWYU pragma: keep
#include "pipeline/SamplerState.hpp"           // IWYU pragma: keep
#include "resources/Buffer.hpp"
#include "resources/Texture.hpp"
#include "shaders/ComputeShader.hpp"       // IWYU pragma: keep
#include "sync/SyncEnums.hpp"
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "virtualgeometry/ClusterCulling.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"

namespace gp::renderer::tests
{

struct ProceduralCubeSphereDag;

/// @brief Page streaming inputs of one traversal run (`ClusterCullFlags::PageStreaming`).
struct ClusterDagPageStreamingBindings
{
public:
    rhi::resource::Buffer* pageFixups{ nullptr };       ///< `ClusterPageFixupEntry` per cluster (virtual page ids).
    rhi::resource::Buffer* residencyTable{ nullptr };   ///< `GeometryPagePool::getResidencyBuffer()` (SRV state).
    gp::UInt32 residencyCapacity{ 0u };                 ///< Pool `maxVirtualPages`.
    rhi::resource::Buffer* feedbackRing{ nullptr };     ///< Active ring slot (UAV state).
};

/// @brief Inputs of one traversal run.
struct ClusterDagGpuRunDesc
{
public:
    gp::math::Vector3<gp::Float32> eye{ 0.0f };    ///< Camera position; it always looks at the origin.
    gp::UInt32 cullFlags{ 0u };                    ///< `ClusterCullFlags` mask.
    gp::Float32 pixelThreshold{ 1.0f };            ///< LOD error threshold in pixels.
    rhi::resource::Texture* hzb{ nullptr };        ///< Single-mip HZB (see `createSolidHzbTexture`).
    bool isPass2FromOccluded{ false };             ///< Re-traverse the nodes pass 1 recorded as occluded.
    ClusterDagPageStreamingBindings streaming{};   ///< Bound only when `cullFlags` has `PageStreaming`.
};

/// @brief Read-back results of one traversal run.
struct ClusterDagGpuRunResult
{
public:
    gp::Vector<VisibleCluster> visible{};   ///< Emitted clusters.
    ClusterDagTraverseStats stats{};        ///< Traversal counters.
    gp::UInt32 occludedNodes{ 0u };         ///< Nodes queued for pass 2.
    gp::UInt32 hwCount{ 0u };               ///< Clusters routed to the hardware rasterizer.
    gp::UInt32 swCount{ 0u };               ///< Clusters routed to the software rasterizer.
};

/// @brief Creates a GPU buffer filled with `data` (or zeros) and transitions it to `finalAccess`.
/// @param[in] name Debug name.
/// @param[in] byteSize Size in bytes.
/// @param[in] stride Element stride in bytes.
/// @param[in] data Initial bytes, or nullptr for zeros.
/// @param[in] usage Buffer usage flags.
/// @param[in] finalAccess State the buffer is left in.
/// @return The buffer (invalid on failure).
[[nodiscard]] rhi::resource::BufferRef createDagBuffer(
    const char* name,
    gp::UInt32 byteSize,
    gp::UInt32 stride,
    const void* data,
    rhi::resource::BufferUsageFlags usage,
    rhi::sync::ResourceAccess finalAccess
);

/// @brief Creates an 8x8 single-mip R32 HZB texture filled with `depthValue`, in SRV state.
/// @param[in] name Debug name.
/// @param[in] depthValue Reverse-Z depth stored in every texel (0 = nothing occludes).
/// @return The texture (invalid on failure).
[[nodiscard]] rhi::resource::TextureRef createSolidHzbTexture(const char* name, gp::Float32 depthValue);

/// @brief Runs the live `ClusterDagTraverse.hlsl` (seed + 4 ping-pong BFS levels) over a `ProceduralCubeSphereDag`
///        on the active RHI and reads the results back.
/// @details Owns the shaders, the DAG buffers and the queue / output buffers, and tracks every buffer state so
///          `ValidationRHI` sees no mismatch across runs. One instance per test.
/// @note Blocks until the GPU is idle at the end of every `run`.
class ClusterDagGpuRunner
{
public:
    /// @brief Compiles the traversal shaders and uploads `dag`.
    /// @param[in] dag DAG to traverse; must outlive the runner.
    explicit ClusterDagGpuRunner(const ProceduralCubeSphereDag& dag);

    /// @brief Returns true when every shader, pipeline and buffer was created.
    /// @return Validity.
    [[nodiscard]] bool isValid() const noexcept;

    /// @brief Traverses the DAG with one camera and reads back the cut.
    /// @param[in] desc Camera, flags and optional page streaming bindings.
    /// @param[out] outResult Emitted clusters and counters.
    void run(const ClusterDagGpuRunDesc& desc, ClusterDagGpuRunResult& outResult);

private:
    /// @brief Moves `buf` from `curState` to `dstState` and records the new state.
    void
        transition(rhi::resource::Buffer* buf, rhi::sync::ResourceAccess& curState, rhi::sync::ResourceAccess dstState);

    /// @brief Locks `buf` and copies its first `byteSize` bytes into `outData`.
    void readBack(rhi::resource::Buffer* buf, void* outData, gp::UInt32 byteSize);

    static constexpr gp::UInt32 kMaxQueue = 256u;
    static constexpr gp::UInt32 kMaxVisible = 256u;

    rhi::shader::ComputeShaderRef m_clearCS{};
    rhi::shader::ComputeShaderRef m_seedCS{};
    rhi::shader::ComputeShaderRef m_traverseCS{};
    rhi::pipeline::ComputePipelineStateRef m_clearPipe{};
    rhi::pipeline::ComputePipelineStateRef m_seedPipe{};
    rhi::pipeline::ComputePipelineStateRef m_traversePipe{};
    rhi::pipeline::SamplerStateRef m_pointSampler{};

    rhi::resource::BufferRef m_instBuf{};
    rhi::resource::BufferRef m_xformBuf{};
    rhi::resource::BufferRef m_nodeBuf{};
    rhi::resource::BufferRef m_groupBuf{};
    rhi::resource::BufferRef m_meshletBuf{};
    rhi::resource::BufferRef m_boundsBuf{};
    rhi::resource::BufferRef m_srcGrpBuf{};
    rhi::resource::BufferRef m_queueA{};
    rhi::resource::BufferRef m_queueB{};
    rhi::resource::BufferRef m_argsA{};
    rhi::resource::BufferRef m_argsB{};
    rhi::resource::BufferRef m_occNodes{};
    rhi::resource::BufferRef m_occArgs{};
    rhi::resource::BufferRef m_visClusters{};
    rhi::resource::BufferRef m_visDrawArgs{};
    rhi::resource::BufferRef m_visCounts{};
    rhi::resource::BufferRef m_stats{};
    rhi::resource::BufferRef m_swIdx{};
    rhi::resource::BufferRef m_swArgs{};

    rhi::view::ShaderResourceViewRef m_instSrv{};
    rhi::view::ShaderResourceViewRef m_xformSrv{};
    rhi::view::ShaderResourceViewRef m_nodeSrv{};
    rhi::view::ShaderResourceViewRef m_groupSrv{};
    rhi::view::ShaderResourceViewRef m_meshletSrv{};
    rhi::view::ShaderResourceViewRef m_boundsSrv{};
    rhi::view::ShaderResourceViewRef m_srcGrpSrv{};
    rhi::view::ShaderResourceViewRef m_queueASrv{};
    rhi::view::ShaderResourceViewRef m_queueBSrv{};
    rhi::view::ShaderResourceViewRef m_argsASrv{};
    rhi::view::ShaderResourceViewRef m_argsBSrv{};
    rhi::view::ShaderResourceViewRef m_occNodesSrv{};
    rhi::view::ShaderResourceViewRef m_occArgsSrv{};
    rhi::view::UnorderedAccessViewRef m_queueAUav{};
    rhi::view::UnorderedAccessViewRef m_queueBUav{};
    rhi::view::UnorderedAccessViewRef m_argsAUav{};
    rhi::view::UnorderedAccessViewRef m_argsBUav{};
    rhi::view::UnorderedAccessViewRef m_occNodesUav{};
    rhi::view::UnorderedAccessViewRef m_occArgsUav{};
    rhi::view::UnorderedAccessViewRef m_visClustersUav{};
    rhi::view::UnorderedAccessViewRef m_visDrawArgsUav{};
    rhi::view::UnorderedAccessViewRef m_visCountsUav{};
    rhi::view::UnorderedAccessViewRef m_statsUav{};
    rhi::view::UnorderedAccessViewRef m_swIdxUav{};
    rhi::view::UnorderedAccessViewRef m_swArgsUav{};

    rhi::sync::ResourceAccess m_stateQueueA{ rhi::sync::ResourceAccess::UAVCompute };
    rhi::sync::ResourceAccess m_stateQueueB{ rhi::sync::ResourceAccess::UAVCompute };
    rhi::sync::ResourceAccess m_stateArgsA{ rhi::sync::ResourceAccess::UAVCompute };
    rhi::sync::ResourceAccess m_stateArgsB{ rhi::sync::ResourceAccess::UAVCompute };
    rhi::sync::ResourceAccess m_stateOccNodes{ rhi::sync::ResourceAccess::UAVCompute };
    rhi::sync::ResourceAccess m_stateOccArgs{ rhi::sync::ResourceAccess::UAVCompute };
    rhi::sync::ResourceAccess m_stateVisClusters{ rhi::sync::ResourceAccess::UAVCompute };
    rhi::sync::ResourceAccess m_stateVisCounts{ rhi::sync::ResourceAccess::UAVCompute };
    rhi::sync::ResourceAccess m_stateStats{ rhi::sync::ResourceAccess::UAVCompute };
    rhi::sync::ResourceAccess m_stateSwIdx{ rhi::sync::ResourceAccess::UAVCompute };
    rhi::sync::ResourceAccess m_stateSwArgs{ rhi::sync::ResourceAccess::UAVCompute };
};

}   // namespace gp::renderer::tests
