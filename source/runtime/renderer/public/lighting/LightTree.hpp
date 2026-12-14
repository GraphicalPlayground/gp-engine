// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "../Renderer.hpp"
#include "../scene/GpuLight.hpp"
#include "containers/arrays/Vector.hpp"        // IWYU pragma: keep
#include "containers/views/VectorView.hpp"     // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"
#include <cstddef>                             // IWYU pragma: keep
#include <type_traits>

namespace gp::rhi::command
{
class CommandListImmediate;
}   // namespace gp::rhi::command

namespace gp::renderer
{

class RenderScene;

/// @brief Bit 31 of `LightAliasEntry::lightKindAndIndex`: `0` = analytic `GpuLight`, `1` = `EmissiveTriangle`.
inline constexpr UInt32 kLightEmitterEmissiveBit = 0x80000000u;

/// @brief Mask extracting the 31-bit emitter index from `LightAliasEntry::lightKindAndIndex`.
inline constexpr UInt32 kLightEmitterIndexMask = 0x7FFFFFFFu;

/// @brief One emissive mesh triangle stored in the GPU Emissive Geometry Table (64 bytes, 1 cache line).
/// @details Mirrors `EmissiveTriangle` in `LightTree.hlsli` byte for byte (std430).
struct alignas(16) EmissiveTriangle
{
    Float32 v0[3]{ 0.0f, 0.0f, 0.0f };         ///< World-space vertex 0.
    Float32 area{ 0.0f };                      ///< Triangle surface area (`0.5 * |cross(v1-v0, v2-v0)|`).
    Float32 v1[3]{ 0.0f, 0.0f, 0.0f };         ///< World-space vertex 1.
    UInt32 instanceId{ 0u };                   ///< Owning `GpuScene` draw/instance ID.
    Float32 v2[3]{ 0.0f, 0.0f, 0.0f };         ///< World-space vertex 2.
    UInt32 primitiveId{ 0u };                  ///< Mesh-local triangle primitive index.
    Float32 radiance[3]{ 0.0f, 0.0f, 0.0f };   ///< Linear emissive radiance (W / sr / m^2).
    Float32 power{ 0.0f };                     ///< Radiant flux `pi * area * luminance(radiance)`.
};

static_assert(sizeof(EmissiveTriangle) == 64u, "EmissiveTriangle must be 64 bytes (1 cache line).");
static_assert(std::is_trivially_copyable_v<EmissiveTriangle>);

/// @brief One entry in Vose's O(1) Alias Table over all scene emitters (16 bytes).
/// @details Mirrors `LightAliasEntry` in `LightTree.hlsli` byte for byte (std430).
struct alignas(16) LightAliasEntry
{
    Float32 threshold{ 1.0f };        ///< Acceptance probability in `[0, 1]` for slot `i`.
    UInt32 aliasIndex{ 0u };          ///< Fallback slot index when uniform sample `u >= threshold`.
    Float32 pdf{ 0.0f };              ///< Exact discrete PMF `power_i / totalPower` of slot `i`.
    UInt32 lightKindAndIndex{ 0u };   ///< Bit 31: `0` analytic / `1` emissive; bits 0..30: index.
};

static_assert(sizeof(LightAliasEntry) == 16u, "LightAliasEntry must be 16 bytes.");
static_assert(std::is_trivially_copyable_v<LightAliasEntry>);

/// @brief One node in the binary Light Tree BVH for spatially-aware importance sampling (64 bytes, 1 cache line).
/// @details Mirrors `LightTreeNode` in `LightTree.hlsli` byte for byte (std430).
struct alignas(16) LightTreeNode
{
    Float32 boundsMin[3]{ 0.0f, 0.0f, 0.0f };   ///< World AABB minimum enclosing all descendant emitters.
    Float32 totalPower{ 0.0f };                 ///< Sum of radiant flux of all descendant emitters.
    Float32 boundsMax[3]{ 0.0f, 0.0f, 0.0f };   ///< World AABB maximum enclosing all descendant emitters.
    UInt32 leftOrFirstEmitter{ 0u };            ///< Left child node index (interior) or emitter index (leaf).
    Float32 coneAxis[3]{ 0.0f, 1.0f, 0.0f };    ///< Representative emission axis.
    Float32 coneCosThetaO{ -1.0f };             ///< Cosine of orientation cone half-angle (`-1` = omnidirectional).
    UInt32 rightOrEmitterCount{ 0u };           ///< Right child node index (interior) or emitter count (leaf).
    UInt32 isLeaf{ 0u };                        ///< `1` for leaf node, `0` for interior node.
    Float32 coneCosThetaE{ 0.0f };              ///< Cosine of emission spread half-angle.
    UInt32 pad{ 0u };                           ///< Padding to 64 bytes.
};

static_assert(sizeof(LightTreeNode) == 64u, "LightTreeNode must be 64 bytes (1 cache line).");
static_assert(std::is_trivially_copyable_v<LightTreeNode>);

/// @brief Header metadata for the active Light Tree, Alias Table, and Emissive Geometry Table (32 bytes).
/// @details Mirrors `LightTableHeader` in `LightTree.hlsli` byte for byte (std430).
struct alignas(16) LightTableHeader
{
    UInt32 analyticLightCount{ 0u };      ///< Number of analytic `GpuLight` entries.
    UInt32 emissiveTriangleCount{ 0u };   ///< Number of `EmissiveTriangle` entries.
    UInt32 totalEmitterCount{ 0u };       ///< `analyticLightCount + emissiveTriangleCount`.
    UInt32 lightTreeNodeCount{ 0u };      ///< Number of `LightTreeNode` entries in the binary BVH.
    Float32 totalAnalyticPower{ 0.0f };   ///< Sum of radiant flux across all analytic lights.
    Float32 totalEmissivePower{ 0.0f };   ///< Sum of radiant flux across all emissive triangles.
    Float32 totalPower{ 0.0f };           ///< `totalAnalyticPower + totalEmissivePower`.
    Float32 invTotalPower{ 0.0f };        ///< `totalPower > 0 ? 1 / totalPower : 0`.
};

static_assert(sizeof(LightTableHeader) == 32u, "LightTableHeader must be 32 bytes.");
static_assert(std::is_trivially_copyable_v<LightTableHeader>);

/// @brief Result of sampling an emitter from the Alias Table or Light Tree.
struct LightSampleResult
{
    /// @brief True if the sampled emitter is an `EmissiveTriangle`; false if an analytic `GpuLight`.
    bool isEmissive{ false };
    /// @brief Zero-based index into `getAnalyticLights()` or `getEmissiveTriangles()`.
    UInt32 emitterIndex{ 0u };
    /// @brief Combined global emitter index in `[0, totalEmitterCount)`.
    UInt32 globalIndex{ 0u };
    /// @brief Exact discrete selection probability `P(emitter)`.
    Float32 pdf{ 0.0f };
};

/// @brief Computes perceptual luminance `dot(rgb, (0.2126, 0.7152, 0.0722))` for importance weighting.
/// @param[in] rgb Linear RGB color or radiance.
/// @return Non-negative scalar luminance.
[[nodiscard]] GP_RENDERER_API Float32 computeLightLuminance(const Float32 rgb[3]) noexcept;

/// @brief Computes importance-sampling radiant flux (power) for one analytic `GpuLight`.
/// @param[in] light Analytic light (directional, point, spot, or area).
/// @return Non-negative radiant flux weight.
[[nodiscard]] GP_RENDERER_API Float32 computeAnalyticLightPower(const GpuLight& light) noexcept;

/// @brief Builds an `EmissiveTriangle` from world-space vertices and linear radiance, computing area and power.
/// @param[in] v0 World-space vertex 0.
/// @param[in] v1 World-space vertex 1.
/// @param[in] v2 World-space vertex 2.
/// @param[in] radiance Linear emissive radiance RGB.
/// @param[in] instanceId Owning `GpuScene` instance ID.
/// @param[in] primitiveId Triangle primitive index.
/// @return Populated `EmissiveTriangle`.
[[nodiscard]] GP_RENDERER_API EmissiveTriangle makeEmissiveTriangle(
    const Float32 v0[3],
    const Float32 v1[3],
    const Float32 v2[3],
    const Float32 radiance[3],
    UInt32 instanceId = 0u,
    UInt32 primitiveId = 0u
) noexcept;

/// @brief Scalable GPU Light Tree, Vose Alias Table, and Emissive Geometry Table manager (`RND-1401`).
/// @details Removes any fixed light cap (supports 1,000–100,000+ analytic lights + emissive triangles), builds an O(1)
///          Vose Alias Table, a normalized importance-sampling CDF, and a spatially-partitioned binary Light Tree BVH,
///          and uploads all tables to structured GPU buffers for path tracing and ReSTIR DI.
class GP_RENDERER_API LightTreeManager final
{
public:
    /// @brief Constructs an empty light tree manager.
    LightTreeManager() noexcept = default;

    /// @brief Releases GPU buffers and CPU mirrors.
    ~LightTreeManager() noexcept;

    LightTreeManager(const LightTreeManager&) = delete;
    LightTreeManager& operator=(const LightTreeManager&) = delete;
    LightTreeManager(LightTreeManager&&) = delete;
    LightTreeManager& operator=(LightTreeManager&&) = delete;

    /// @brief Clears all collected lights, emissive triangles, and built acceleration tables.
    void clear() noexcept;

    /// @brief Appends all analytic lights from `scene` (directional, point, spot, area — no 32-light cap).
    /// @param[in] scene Source `RenderScene`.
    void addAnalyticLightsFromScene(const RenderScene& scene) noexcept;

    /// @brief Appends a single analytic `GpuLight` directly.
    /// @param[in] light Analytic light to register.
    void addAnalyticLight(const GpuLight& light) noexcept;

    /// @brief Appends one emissive mesh triangle to the Emissive Geometry Table.
    /// @param[in] tri World-space `EmissiveTriangle` (zero-power triangles are skipped).
    void addEmissiveTriangle(const EmissiveTriangle& tri) noexcept;

    /// @brief Builds the Alias Table, normalized importance-sampling CDF, and binary Light Tree BVH over all emitters.
    /// @return True when built cleanly (including the empty-scene case).
    [[nodiscard]] bool build() noexcept;

    /// @brief Uploads analytic lights, emissive triangles, raw weights, alias table, CDF, and BVH nodes to GPU buffers.
    /// @param[in,out] cmdList Immediate command list used to allocate and populate structured GPU buffers.
    /// @return True when GPU buffers are ready.
    [[nodiscard]] bool syncToGpu(rhi::command::CommandListImmediate& cmdList) noexcept;

    /// @brief Releases all GPU buffers.
    void releaseGpuBuffers() noexcept;

    /// @brief Draws one unbiased emitter sample in O(1) using Vose's Alias Table.
    /// @param[in] u Uniform random number in `[0, 1)`.
    /// @return Sampled emitter index and exact discrete `pdf`.
    [[nodiscard]] LightSampleResult sampleAliasTable(Float32 u) const noexcept;

    /// @brief Draws one spatially importance-sampled emitter by traversing the binary Light Tree BVH.
    /// @param[in] shadingPos World-space shading point.
    /// @param[in] u Uniform random number in `[0, 1)`.
    /// @return Sampled emitter index and exact traversal `pdf`.
    [[nodiscard]] LightSampleResult sampleLightTree(const Float32 shadingPos[3], Float32 u) const noexcept;

    [[nodiscard]] const LightTableHeader& getHeader() const noexcept
    {
        return m_header;
    }

    [[nodiscard]] gp::ConstVectorView<GpuLight> getAnalyticLights() const noexcept
    {
        return gp::ConstVectorView<GpuLight>(m_analyticLights.data(), m_analyticLights.size());
    }

    [[nodiscard]] gp::ConstVectorView<EmissiveTriangle> getEmissiveTriangles() const noexcept
    {
        return gp::ConstVectorView<EmissiveTriangle>(m_emissiveTriangles.data(), m_emissiveTriangles.size());
    }

    [[nodiscard]] gp::ConstVectorView<Float32> getEmitterWeights() const noexcept
    {
        return gp::ConstVectorView<Float32>(m_weights.data(), m_weights.size());
    }

    [[nodiscard]] gp::ConstVectorView<LightAliasEntry> getAliasTable() const noexcept
    {
        return gp::ConstVectorView<LightAliasEntry>(m_aliasTable.data(), m_aliasTable.size());
    }

    [[nodiscard]] gp::ConstVectorView<Float32> getCdf() const noexcept
    {
        return gp::ConstVectorView<Float32>(m_cdf.data(), m_cdf.size());
    }

    [[nodiscard]] gp::ConstVectorView<LightTreeNode> getTreeNodes() const noexcept
    {
        return gp::ConstVectorView<LightTreeNode>(m_treeNodes.data(), m_treeNodes.size());
    }

    [[nodiscard]] rhi::resource::Buffer* getAnalyticLightsBuffer() const noexcept
    {
        return m_analyticLightsBuf.get();
    }

    [[nodiscard]] rhi::resource::Buffer* getEmissiveTrianglesBuffer() const noexcept
    {
        return m_emissiveTrianglesBuf.get();
    }

    [[nodiscard]] rhi::resource::Buffer* getWeightsBuffer() const noexcept
    {
        return m_weightsBuf.get();
    }

    [[nodiscard]] rhi::resource::Buffer* getAliasTableBuffer() const noexcept
    {
        return m_aliasTableBuf.get();
    }

    [[nodiscard]] rhi::resource::Buffer* getCdfBuffer() const noexcept
    {
        return m_cdfBuf.get();
    }

    [[nodiscard]] rhi::resource::Buffer* getTreeNodesBuffer() const noexcept
    {
        return m_treeNodesBuf.get();
    }

private:
    struct BuildEmitter
    {
        Float32 boundsMin[3]{};
        Float32 boundsMax[3]{};
        Float32 centroid[3]{};
        Float32 power{ 0.0f };
        UInt32 globalIndex{ 0u };
    };

    void buildAliasTableAndCdf() noexcept;
    void buildTreeRecursive(gp::Vector<BuildEmitter>& emitters, UInt32 start, UInt32 end, UInt32 nodeIdx) noexcept;

    LightTableHeader m_header{};
    gp::Vector<GpuLight> m_analyticLights{};
    gp::Vector<EmissiveTriangle> m_emissiveTriangles{};
    gp::Vector<Float32> m_weights{};
    gp::Vector<LightAliasEntry> m_aliasTable{};
    gp::Vector<Float32> m_cdf{};
    gp::Vector<LightTreeNode> m_treeNodes{};

    rhi::resource::BufferRef m_analyticLightsBuf{};
    rhi::resource::BufferRef m_emissiveTrianglesBuf{};
    rhi::resource::BufferRef m_weightsBuf{};
    rhi::resource::BufferRef m_aliasTableBuf{};
    rhi::resource::BufferRef m_cdfBuf{};
    rhi::resource::BufferRef m_treeNodesBuf{};
};

}   // namespace gp::renderer
