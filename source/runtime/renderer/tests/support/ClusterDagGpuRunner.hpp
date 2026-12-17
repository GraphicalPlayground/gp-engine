// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Array.hpp"         // IWYU pragma: keep
#include "containers/arrays/Vector.hpp"        // IWYU pragma: keep
#include "CoreMinimal.hpp"                     // IWYU pragma: keep
#include "debug/GpuMessageProtocol.hpp"        // IWYU pragma: keep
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
#include "virtualgeometry/ClusterDagDispatchSchedule.hpp"
#include "virtualgeometry/ClusterDagPermutations.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include "virtualgeometry/ClusterDagViews.hpp"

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
/// @details With `views` null the run has one view, built by `makeClusterDagTestView(eye, cullFlags, pixelThreshold)`.
///          Otherwise it traverses `viewCount` views in one seed and one set of dispatches, and `eye`, `cullFlags` and
///          `pixelThreshold` are ignored.
struct ClusterDagGpuRunDesc
{
public:
    gp::math::Vector3<gp::Float32> eye{ 0.0f };       ///< Camera position; it always looks at the origin.
    gp::UInt32 cullFlags{ 0u };                       ///< `ClusterCullFlags` mask.
    gp::Float32 pixelThreshold{ 1.0f };               ///< LOD error threshold in pixels.
    const rendercore::PackedView* views{ nullptr };   ///< Explicit views, or null for the single camera view.
    gp::UInt32 viewCount{ 0u };                       ///< Entries of `views`, at most the runner's `viewCapacity`.
    rhi::resource::Texture* hzb{ nullptr };           ///< Single-mip HZB (see `createSolidHzbTexture`).
    bool isPass2FromOccluded{ false };                ///< Re-traverse the nodes pass 1 recorded as occluded.
    ClusterDagPageStreamingBindings streaming{};      ///< Bound only when `cullFlags` has `PageStreaming`.
};

/// @brief Read-back results of one traversal run.
struct ClusterDagGpuRunResult
{
public:
    gp::Vector<rendercore::VisibleCluster> visible{};   ///< Emitted clusters.
    ClusterDagTraverseStats stats{};                    ///< Traversal counters.
    gp::UInt32 occludedNodes{ 0u };                     ///< Nodes queued for pass 2.
    gp::UInt32 occludedClusters{ 0u };                  ///< Clusters queued for pass 2 (`writeTotal`).
    gp::UInt32 hwCount{ 0u };                           ///< View 0's clusters routed to the hardware rasterizer.
    gp::UInt32 hwCounts[kClusterDagMaxViews]{};         ///< Hardware-raster clusters of each view.
    gp::UInt32 swCount{ 0u };                           ///< Clusters routed to the software rasterizer.
    gp::Vector<gp::UInt32> messages{};                  ///< GPU message ring words (`GpuMessageProtocol.hpp`).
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

/// @brief Creates an 8x8 single-mip R32 HZB texture whose left 4 columns hold `leftDepth` and right 4 columns hold
///        `rightDepth`, in SRV state.
/// @param[in] name Debug name.
/// @param[in] leftDepth Reverse-Z depth stored in columns `[0, 4)`.
/// @param[in] rightDepth Reverse-Z depth stored in columns `[4, 8)`.
/// @return The texture (invalid on failure).
[[nodiscard]] rhi::resource::TextureRef
    createSplitHzbTexture(const char* name, gp::Float32 leftDepth, gp::Float32 rightDepth);

/// @brief Builds the test camera view: 1080x1080, 60 degree vertical FOV, looking at the origin from `eye`, with an 8x8
///        single-mip Hi-Z and software-raster routing on.
/// @param[in] eye Camera position.
/// @param[in] cullFlags `ClusterCullFlags` mask.
/// @param[in] pixelThreshold LOD error threshold in pixels.
/// @return The view.
[[nodiscard]] rendercore::PackedView
    makeClusterDagTestView(const gp::math::Vector3<gp::Float32>& eye, gp::UInt32 cullFlags, gp::Float32 pixelThreshold);

/// @brief Sizes and instancing of one `ClusterDagGpuRunner`.
struct ClusterDagGpuRunnerConfig
{
public:
    gp::UInt32 queueCapacity{ 256u };           ///< Items per node queue (`maxQueueItems`).
    gp::UInt32 visibleCapacity{ 256u };         ///< `VisibleCluster` slots of one view (`maxVisibleClusters`).
    gp::UInt32 occludedClusterCapacity{ 0u };   ///< Pass-1 occluded-cluster capacity (0 defaults to `visibleCapacity`).
    gp::UInt32 viewCapacity{ 1u };              ///< Views one run may traverse; sizes the shared visible list and args.
    gp::UInt32 instanceCount{ 1u };   ///< DAG instances, each with an identity transform and its own draw slot.
    gp::UInt32 rootNodeIndex{ 0u };   ///< BVH root every instance starts from.
    bool hasLocalBounds{ false };   ///< Every instance carries `HasLocalBounds` payload bounds (a deforming instance).
    gp::math::Vector3<gp::Float32> localBoundsCenter{ 0.0f };   ///< Payload local bounds center (`hasLocalBounds`).
    gp::math::Vector3<gp::Float32> localBoundsExtent{ 0.0f };   ///< Payload local bounds half extent.
};

/// @brief Runs the live `ClusterDagTraverse.hlsl` (seed + `kClusterDagTraverseDispatchCount` level-batched dispatches)
///        over a `ProceduralCubeSphereDag` on the active RHI and reads the results back.
/// @details Owns the shaders, the DAG buffers and the queue / output buffers, and tracks every buffer state so
///          `ValidationRHI` sees no mismatch across runs. Bindings follow `planClusterDagDispatch`, like the renderer.
///          One instance per test.
/// @note Blocks until the GPU is idle at the end of every `run`.
class ClusterDagGpuRunner
{
public:
    /// @brief Compiles the traversal shaders and uploads `dag`.
    /// @param[in] dag DAG to traverse; must outlive the runner.
    /// @param[in] config Queue / visible capacities and instancing.
    explicit ClusterDagGpuRunner(const ProceduralCubeSphereDag& dag, const ClusterDagGpuRunnerConfig& config = {});

    /// @brief Returns true when every shader, pipeline and buffer was created.
    /// @return Validity.
    [[nodiscard]] bool isValid() const noexcept;

    /// @brief Traverses the DAG with one camera, or several views at once, and reads back the cut.
    /// @param[in] desc Camera (or views), flags and optional page streaming bindings.
    /// @param[out] outResult Emitted clusters (at most `visibleCapacity * viewCapacity`) and counters.
    void run(const ClusterDagGpuRunDesc& desc, ClusterDagGpuRunResult& outResult);

private:
    /// @brief One read-write buffer with its views and tracked state.
    struct RwBuffer
    {
        rhi::resource::BufferRef buffer{};
        rhi::view::ShaderResourceViewRef srv{};
        rhi::view::UnorderedAccessViewRef uav{};
        rhi::sync::ResourceAccess state{ rhi::sync::ResourceAccess::UAVCompute };
    };

    /// @brief Creates a zeroed read-write buffer of `count` elements and its structured views.
    void createRwBuffer(const char* name, gp::UInt32 stride, gp::UInt32 count, RwBuffer& outBuffer);

    /// @brief Moves `buffer` to `dstState` and records the new state.
    void transition(RwBuffer& buffer, rhi::sync::ResourceAccess dstState);

    /// @brief Returns the item buffer of `list` (`QueueA`, `QueueB` or `OccludedNodes`).
    [[nodiscard]] RwBuffer& getNodeList(ClusterDagNodeList list) noexcept;

    /// @brief Locks `buf` and copies its first `byteSize` bytes into `outData`.
    void readBack(rhi::resource::Buffer* buf, void* outData, gp::UInt32 byteSize);

    /// @brief Returns the specialized compute pipeline for `domain`, creating and caching it on first use.
    [[nodiscard]] rhi::pipeline::ComputePipelineState* getOrCreateSpecializedPipeline(
        rhi::shader::ComputeShader* shader,
        const ClusterDagTraverseDomain& domain,
        gp::Array<rhi::pipeline::ComputePipelineStateRef, ClusterDagTraverseDomain::kSpecializationVariantCount>& cache
    );

    ClusterDagGpuRunnerConfig m_config{};

    rhi::shader::ComputeShaderRef m_seedCS{};
    rhi::shader::ComputeShaderRef m_traverseCS{};
    rhi::shader::ComputeShaderRef m_retestClustersCS{};
    rhi::pipeline::ComputePipelineStateRef m_seedPipe{};
    gp::Array<rhi::pipeline::ComputePipelineStateRef, ClusterDagTraverseDomain::kSpecializationVariantCount>
        m_traversePipes{};
    gp::Array<rhi::pipeline::ComputePipelineStateRef, ClusterDagTraverseDomain::kSpecializationVariantCount>
        m_retestClustersPipes{};
    rhi::pipeline::SamplerStateRef m_pointSampler{};

    rhi::resource::BufferRef m_instBuf{};
    rhi::resource::BufferRef m_xformBuf{};
    rhi::resource::BufferRef m_nodeBuf{};
    rhi::resource::BufferRef m_groupBuf{};
    rhi::resource::BufferRef m_meshletBuf{};
    rhi::resource::BufferRef m_boundsBuf{};
    rhi::resource::BufferRef m_srcGrpBuf{};
    rhi::resource::BufferRef m_instDataBuf{};
    rhi::resource::BufferRef m_payloadBuf{};

    rhi::view::ShaderResourceViewRef m_instSrv{};
    rhi::view::ShaderResourceViewRef m_xformSrv{};
    rhi::view::ShaderResourceViewRef m_nodeSrv{};
    rhi::view::ShaderResourceViewRef m_groupSrv{};
    rhi::view::ShaderResourceViewRef m_meshletSrv{};
    rhi::view::ShaderResourceViewRef m_boundsSrv{};
    rhi::view::ShaderResourceViewRef m_srcGrpSrv{};
    rhi::view::ShaderResourceViewRef m_instDataSrv{};
    rhi::view::ShaderResourceViewRef m_payloadSrv{};

    RwBuffer m_queueA{};
    RwBuffer m_queueB{};
    RwBuffer m_occNodes{};
    RwBuffer m_instArgs{};
    RwBuffer m_occArgs{};
    RwBuffer m_occClusters{};
    RwBuffer m_occClusterArgs{};
    RwBuffer m_levelArgs[kClusterDagTraverseDispatchCount]{};
    RwBuffer m_visClusters{};
    RwBuffer m_visDrawArgs{};
    RwBuffer m_disoccDrawArgs{};
    RwBuffer m_visCounts{};
    RwBuffer m_stats{};
    RwBuffer m_swIdx{};
    RwBuffer m_disoccSwIdx{};
    RwBuffer m_swArgs{};
    RwBuffer m_messages{};
};

}   // namespace gp::renderer::tests
