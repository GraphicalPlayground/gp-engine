// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "geometry/SkinningLayouts.hpp"
#include "maths/vector/Vector3.hpp"
#include "memory/allocators/OffsetAllocator.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "RDGForward.hpp"
#include "Renderer.hpp"
#include "resources/Buffer.hpp"   // IWYU pragma: keep
#include "resources/RayTracingAccelerationStructure.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "scene/PackedTransform.hpp"

namespace gp::rdg
{
struct RDGComputeShader;
}   // namespace gp::rdg

namespace gp::renderer
{

class GeometryPool;
class GpuResourceManager;
class RenderScene;
struct GpuMesh;

/// @brief What the GPU Scene and the ray tracing scene read of one posed skinned instance this frame.
struct SkinnedInstance
{
    UInt32 positionBase{ 0u };              ///< `Position` element of the skinned vertex 0 (current pose).
    UInt32 tangentFrameBase{ 0u };          ///< `TangentFrame` element of the skinned vertex 0.
    UInt32 previousPoseOffset{ 0u };        ///< Elements from a current position to its previous one (vertex count).
    math::Vector3<Float32> localCenter{};   ///< Center of a box holding the mesh under every bone (instance space).
    math::Vector3<Float32> localExtent{};   ///< Half-size of that box.
    UInt64 blasAddress{ 0u };               ///< Skinned BLAS, or 0 until its first build has run (trace the mesh's).
    UInt32 blasLodIndex{ 0u };              ///< LOD the skinned BLAS covers (`selectRayTracingProxyLod`).
};

/// @brief Camera the ref-pose fallback measures screen size from.
struct SkinningView
{
    Float32 cameraPosition[3]{};   ///< World-space camera position.
    Float32 tanHalfFov{ 0.0f };    ///< `tan(fovY / 2)`; 0 disables the screen-size fallback.
};

/// @brief Tuning read from the `r.Skinning.*` cvars.
struct SkinningSettings
{
    bool isEnabled{ true };          ///< False draws every skinned mesh in its bind pose.
    Float32 minScreenSize{ 0.0f };   ///< Bounds radius over view half-height below which the bind pose is drawn.
    bool wantsRayTracing{ false };   ///< True keeps a refitted skinned BLAS per posed instance.
};

/// @brief Counters of the last `update` and `addPasses`.
struct SkinningStats
{
    UInt32 posedInstances{ 0u };     ///< Instances skinned this frame.
    UInt32 refPoseInstances{ 0u };   ///< Skinned instances drawn in their bind pose (small, disabled or no memory).
    UInt32 skinnedVertices{ 0u };    ///< Vertices skinned this frame.
    UInt32 bones{ 0u };              ///< Bones uploaded this frame.
    UInt32 blasBuilds{ 0u };         ///< Skinned BLAS built from scratch by the last `addPasses`.
    UInt32 blasRefits{ 0u };         ///< Skinned BLAS refitted by the last `addPasses`.
    UInt64 skinnedBytes{ 0u };       ///< Geometry pool bytes held by skinned copies.
};

/// @brief Reads `r.Skinning.Enable` and `r.Skinning.AnimationMinScreenSize`.
/// @return Settings with `wantsRayTracing` false: the caller knows whether a ray tracing scene is live.
[[nodiscard]] GP_RENDERER_API SkinningSettings readSkinningSettings() noexcept;

/// @brief Returns the LOD the ray tracing BLAS of a mesh covers: the cooked fallback LOD when it is drawable, else 0.
/// @param[in] mesh Resident mesh with at least one LOD.
/// @return LOD index.
[[nodiscard]] GP_RENDERER_API UInt32 selectRayTracingProxyLod(const GpuMesh& mesh) noexcept;

/// @brief Returns a box holding the box `(center, extent)` under every bone of a palette.
/// @details Each bone maps the box to the box of its 8 corners: `center' = M * center`, `extent'_i = sum |M_ij| e_j`.
///          The union is conservative for any blend of those bones, so culling never drops a deformed limb.
/// @param[in] bones Bone palette (bind space to instance space); an empty palette returns the input box.
/// @param[in] center Bind-pose box center.
/// @param[in] extent Bind-pose box half-size.
/// @param[out] outCenter Receives the posed box center.
/// @param[out] outExtent Receives the posed box half-size.
GP_RENDERER_API void computeSkinnedBounds(
    gp::ConstVectorView<rendercore::PackedTransform3x4> bones,
    const math::Vector3<Float32>& center,
    const math::Vector3<Float32>& extent,
    math::Vector3<Float32>& outCenter,
    math::Vector3<Float32>& outExtent
) noexcept;

/// @brief GPU skinning of every `RenderInstanceFlags::Skinned` instance into its own copy of the vertex streams.
/// @details Each frame, in order:
///          1. `update()` (before `GpuScene::sync`): for each posed instance, keeps `2 * vertexCount` positions and
///             `vertexCount` tangent frames in the geometry pool, gathers its bone palette, and computes the
///             conservative skinned bounds. `findInstance()` then lets the GPU Scene point the draws at the copy and
///             write the `HasLocalBounds` / `HasSkinningOffset` payload blocks.
///          2. `addPasses()` (after the pool is imported): uploads bones and jobs, runs `SkinVertices.hlsl`, then
///             builds or refits each instance's skinned BLAS (`AllowUpdate`).
///          Every raster path, the visibility buffer, velocity and the ray tracing hit shaders then read the copy
///          through `vertexOffsets` like a rigid mesh: skinning costs one compute pass, not a permutation per pass.
///          Copies of removed instances are retired for `rdg::kMaxFramesInFlight` frames before the pool reuses them.
/// @note Not an `ISceneExtension`: its first hook runs before the GPU Scene sync the registry hooks follow.
class GP_RENDERER_API SkinningSceneExtension final
{
public:
    /// @brief Constructs an empty extension with no pool.
    SkinningSceneExtension() noexcept;

    /// @brief Releases every skinned copy.
    ~SkinningSceneExtension() noexcept;

    SkinningSceneExtension(const SkinningSceneExtension&) = delete;
    SkinningSceneExtension& operator=(const SkinningSceneExtension&) = delete;

    /// @brief Sets the pool the skinned copies live in; a new pool releases every copy of the old one.
    /// @param[in] pool `GpuResourceManager::getGeometryPool()`, or null before that manager is destroyed.
    void setGeometryPool(GeometryPool* const pool) noexcept;

    /// @brief Poses every skinned instance of the frame (step 1 of the class details).
    /// @param[in] scene Scene holding the instances and their bone palettes.
    /// @param[in] resources Resolves each instance's mesh; must own the pool given to `setGeometryPool`.
    /// @param[in] view Camera of the ref-pose fallback.
    /// @param[in] settings Cvar tuning.
    void update(
        const RenderScene& scene,
        const GpuResourceManager& resources,
        const SkinningView& view,
        const SkinningSettings& settings
    ) noexcept;

    /// @brief Returns the skinned copy of an instance for this frame.
    /// @param[in] instanceIndex Dense `RenderScene` instance index.
    /// @return The copy, or null for a rigid instance or one drawn in its bind pose.
    [[nodiscard]] const SkinnedInstance* findInstance(const UInt32 instanceIndex) const noexcept;

    /// @brief Returns true when at least one instance is posed this frame.
    /// @return True if `findInstance` can return a copy.
    [[nodiscard]] bool hasPosedInstances() const noexcept;

    /// @brief Adds the skinning and BLAS passes of the frame (step 2 of the class details).
    /// @param[in,out] builder Frame graph.
    /// @param[in] skinVertices `SkinVertices.hlsl`.
    /// @param[in] positions Imported `GeometryArena::Position`.
    /// @param[in] tangentFrames Imported `GeometryArena::TangentFrame`.
    /// @return True if passes were added.
    bool addPasses(
        rdg::RDGBuilder& builder,
        const rdg::RDGComputeShader& skinVertices,
        const rdg::RDGBufferHandle positions,
        const rdg::RDGBufferHandle tangentFrames
    ) noexcept;

    /// @brief Returns this frame's jobs, one per posed instance.
    /// @return Job records.
    [[nodiscard]] gp::ConstVectorView<rendercore::SkinningJobGpu> getJobs() const noexcept;

    /// @brief Returns this frame's bone buffer, every posed palette back to back.
    /// @return Bones.
    [[nodiscard]] gp::ConstVectorView<rendercore::PackedTransform3x4> getBones() const noexcept;

    /// @brief Returns the counters of the last frame.
    /// @return Stats.
    [[nodiscard]] const SkinningStats& getStats() const noexcept;

    /// @brief Frees every skinned copy and BLAS now.
    /// @note Only call once the GPU no longer reads them (shutdown, or a pool swap after a device idle).
    void release() noexcept;

private:
    /// @brief The persistent skinned copy of one instance.
    struct Entry
    {
        MeshHandle mesh{};                             ///< Mesh the copy was sized for.
        UInt32 vertexCount{ 0u };                      ///< Vertices of the mesh, every LOD.
        memory::OffsetAllocation positions{};          ///< `2 * vertexCount` in `GeometryArena::Position`.
        memory::OffsetAllocation tangentFrames{};      ///< `vertexCount` in `GeometryArena::TangentFrame`.
        rhi::resource::RayTracingGeometryRef blas{};   ///< Skinned BLAS, `AllowUpdate`.
        UInt32 blasLodIndex{ 0u };                     ///< LOD the BLAS covers.
        bool isBlasBuilt{ false };                     ///< True once a build pass was added.
        bool wasPosedLastFrame{ false };               ///< False makes the next job write both poses.
        UInt32 lastSeenFrame{ 0u };                    ///< Last frame the instance was skinned.
    };

    /// @brief A copy freed once no frame in flight reads it.
    struct RetiredEntry
    {
        Entry entry{};
        UInt32 freeFrame{ 0u };
    };

    /// @brief Returns the copy of an instance, allocating it on first use or when its mesh changed.
    [[nodiscard]] Entry* acquireEntry(const UInt64 key, const MeshHandle meshHandle, const GpuMesh& mesh) noexcept;

    /// @brief Creates the skinned BLAS of an entry over its posed copy.
    void createBlas(Entry& entry, const GpuMesh& mesh) noexcept;

    /// @brief Schedules an entry's ranges and BLAS for release after the frames in flight.
    void retire(Entry&& entry) noexcept;

    /// @brief Gives an entry's ranges back to the pool and drops its BLAS.
    void freeNow(Entry& entry) noexcept;

private:
    GeometryPool* m_pool{ nullptr };
    gp::Map<UInt64, Entry> m_entries{};           ///< Keyed by `RenderInstanceHandle::pack()`.
    gp::Map<UInt32, SkinnedInstance> m_posed{};   ///< This frame's copies, keyed by dense index.
    gp::Vector<UInt64> m_posedKeys{};             ///< Entry key of each job, in job order.
    gp::Vector<RetiredEntry> m_retired{};
    gp::Vector<rendercore::SkinningJobGpu> m_jobs{};
    gp::Vector<rendercore::PackedTransform3x4> m_bones{};
    gp::Vector<rhi::resource::RayTracingGeometryBuildParams> m_blasBuilds{};
    rhi::resource::BufferRef m_scratchBuffer{};
    UInt32 m_maxVertexCount{ 0u };     ///< Largest job this frame (dispatch width).
    UInt32 m_frameIndex{ 0u };
    bool m_wantsRayTracing{ false };   ///< Last `SkinningSettings::wantsRayTracing`: gates the BLAS refits.
    SkinningStats m_stats{};
};

}   // namespace gp::renderer
