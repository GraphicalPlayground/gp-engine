// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/Name.hpp"
#include "core/ResourceEnums.hpp"
#include "core/ResourceForward.hpp"
#include "core/ViewableResource.hpp"
#include "CoreMinimal.hpp"
#include "RHIBase.hpp"
#include "RHIPixelFormat.hpp"
#include "sync/SyncEnums.hpp"
#include "templates/Enums.hpp"
#include "validation/ValidationResource.hpp"
#include "views/DescriptorHandle.hpp"

namespace gp::rhi::resource
{

/// @brief Build preference and capability flags for hardware ray-tracing acceleration structures (BLAS / TLAS).
enum class RayTracingBuildFlags : gp::UInt32
{
    None = 0u,
    /// @brief Enables subsequent in-place refits (`RayTracingBuildMode::Update`).
    AllowUpdate = 1u << 0,
    /// @brief Enables post-build compacted size query and `compactAccelerationStructure()` copy.
    AllowCompaction = 1u << 1,
    /// @brief Prioritizes ray traversal performance over build speed (preferred for static world BLAS).
    FastTrace = 1u << 2,
    /// @brief Prioritizes build speed over traversal speed (preferred for per-frame TLAS or skinned BLAS).
    FastBuild = 1u << 3,
    /// @brief Minimizes GPU memory footprint during build and storage.
    LowMemory = 1u << 4
};

/// @brief Selects whether an acceleration structure command performs a full build or an in-place refit.
enum class RayTracingBuildMode : gp::UInt8
{
    /// @brief Full rebuild from scratch.
    Build = 0u,
    /// @brief In-place refit of an existing acceleration structure created with `RayTracingBuildFlags::AllowUpdate`.
    Update = 1u
};

/// @brief Per-segment geometry flags controlling any-hit shader invocation behavior.
enum class RayTracingGeometryFlags : gp::UInt32
{
    None = 0u,
    /// @brief Geometry is opaque; traversal skips any-hit shaders.
    Opaque = 1u << 0,
    /// @brief Guarantees at most one any-hit invocation per primitive per ray.
    NoDuplicateAnyHitInvocation = 1u << 1
};

/// @brief Per-instance flags stored in the top 8 bits of `RayTracingInstanceDesc::sbtOffsetAndFlags`.
enum class RayTracingInstanceFlags : gp::UInt8
{
    None = 0u,
    /// @brief Disables backface culling for this instance.
    TriangleCullDisable = 1u << 0,
    /// @brief Flips front-facing winding order for this instance.
    TriangleFlipFacing = 1u << 1,
    /// @brief Forces all geometry in this instance to behave as opaque.
    ForceOpaque = 1u << 2,
    /// @brief Forces all geometry in this instance to behave as non-opaque.
    ForceNoOpaque = 1u << 3
};

/// @brief Backend-queried byte sizes required to allocate and build/update an acceleration structure.
struct RayTracingAccelerationStructureSizeInfo
{
    /// @brief Backing storage buffer size in bytes for the acceleration structure itself.
    gp::UInt64 resultSize{ 0u };
    /// @brief Scratch buffer size in bytes required for a full `RayTracingBuildMode::Build`.
    gp::UInt64 buildScratchSize{ 0u };
    /// @brief Scratch buffer size in bytes required for an in-place `RayTracingBuildMode::Update`.
    gp::UInt64 updateScratchSize{ 0u };
};

/// @brief Describes one indexed or non-indexed triangle geometry segment feeding a BLAS (`RayTracingGeometry`).
struct RayTracingGeometrySegment
{
    /// @brief Vertex position buffer (must be readable via BDA / AS build input).
    Buffer* vertexBuffer{ nullptr };
    /// @brief Byte offset of the first vertex in `vertexBuffer`.
    gp::UInt64 vertexBufferOffset{ 0u };
    /// @brief Byte stride between consecutive vertices (typically `12` for `Float32x3`).
    gp::UInt32 vertexStride{ 12u };
    /// @brief Total vertex count addressable by indices (or raw vertex count when non-indexed).
    gp::UInt32 vertexCount{ 0u };
    /// @brief Vertex position format (defaults to 3×32-bit float `RGB32_Float` / `Float32x3`).
    PixelFormat vertexFormat{ PixelFormat::R32G32B32_Float };
    /// @brief Optional index buffer (`nullptr` for non-indexed triangle list).
    Buffer* indexBuffer{ nullptr };
    /// @brief Byte offset of the first index in `indexBuffer`.
    gp::UInt64 indexBufferOffset{ 0u };
    /// @brief Index stride in bytes (`0` = non-indexed, `2` = `UInt16`, `4` = `UInt32`).
    gp::UInt32 indexStride{ 4u };
    /// @brief Number of triangles in this segment.
    gp::UInt32 primitiveCount{ 0u };
    /// @brief Opaque / any-hit flags for this segment.
    RayTracingGeometryFlags flags{ RayTracingGeometryFlags::Opaque };
};

/// @brief Creation descriptor for a bottom-level acceleration structure (`RayTracingGeometry` / BLAS).
struct RayTracingGeometryInitializer
{
    /// @brief Debug name for diagnostics and GPU markers.
    gp::Name debugName{};
    /// @brief Build capability and optimization flags.
    RayTracingBuildFlags buildFlags{ RayTracingBuildFlags::FastTrace };
    /// @brief Triangle geometry segments composing this BLAS.
    gp::Vector<RayTracingGeometrySegment> segments{};
};

/// @brief 64-byte hardware TLAS instance record matching `VkAccelerationStructureInstanceKHR` binary layout.
/// @details Row-major 3×4 affine transform matches `GpuScene`'s `PackedTransform3x4` so scene transforms copy directly
///          without transposition. `instanceCustomIndex` carries the 24-bit `GpuScene` instance ID.
struct alignas(8) RayTracingInstanceDesc
{
    /// @brief Row-major 3×4 object-to-world affine transform matrix.
    gp::Float32 transform[3][4]{
        { 1.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f, 0.0f }
    };
    /// @brief Lower 24 bits: `instanceCustomIndex` (`GpuScene` instance ID); upper 8 bits: visibility mask.
    gp::UInt32 instanceCustomIndexAndMask{ 0xFF000000u };
    /// @brief Lower 24 bits: SBT record offset; upper 8 bits: `RayTracingInstanceFlags`.
    gp::UInt32 sbtOffsetAndFlags{ 0u };
    /// @brief 64-bit GPU device address of the referenced BLAS (`RayTracingGeometry::getDeviceAddress()`).
    gp::UInt64 accelerationStructureReference{ 0u };

    /// @brief Packs `customIndex` (24-bit) and visibility `mask` (8-bit) into `instanceCustomIndexAndMask`.
    /// @param[in] customIndex 24-bit user instance index visible as `InstanceID()` in shaders.
    /// @param[in] mask 8-bit ray visibility mask (default `0xFF`).
    constexpr void setCustomIndexAndMask(const gp::UInt32 customIndex, const gp::UInt8 mask = 0xFFu) noexcept
    {
        instanceCustomIndexAndMask = (customIndex & 0x00FFFFFFu) | (static_cast<gp::UInt32>(mask) << 24u);
    }

    /// @brief Packs `sbtRecordOffset` (24-bit) and `flags` (8-bit) into `sbtOffsetAndFlags`.
    /// @param[in] sbtRecordOffset 24-bit hit-group SBT offset.
    /// @param[in] flags Instance traversal flags.
    constexpr void setSbtOffsetAndFlags(
        const gp::UInt32 sbtRecordOffset, const RayTracingInstanceFlags flags = RayTracingInstanceFlags::None
    ) noexcept
    {
        sbtOffsetAndFlags = (sbtRecordOffset & 0x00FFFFFFu) | (static_cast<gp::UInt32>(flags) << 24u);
    }

    /// @brief Extracts the 24-bit `instanceCustomIndex`.
    /// @return 24-bit custom index.
    [[nodiscard]] constexpr gp::UInt32 getCustomIndex() const noexcept
    {
        return instanceCustomIndexAndMask & 0x00FFFFFFu;
    }

    /// @brief Extracts the 8-bit visibility mask.
    /// @return 8-bit mask.
    [[nodiscard]] constexpr gp::UInt8 getMask() const noexcept
    {
        return static_cast<gp::UInt8>(instanceCustomIndexAndMask >> 24u);
    }
};

static_assert(
    sizeof(RayTracingInstanceDesc) == 64u,
    "RayTracingInstanceDesc must match VkAccelerationStructureInstanceKHR (64 B)."
);

/// @brief Creation descriptor for a top-level acceleration structure (`RayTracingScene` / TLAS).
struct RayTracingSceneInitializer
{
    /// @brief Debug name for diagnostics and GPU markers.
    gp::Name debugName{};
    /// @brief Build flags (defaults to `FastTrace | AllowUpdate`).
    RayTracingBuildFlags buildFlags{ RayTracingBuildFlags::FastTrace };
    /// @brief Maximum number of instances this TLAS backing allocation can hold.
    gp::UInt32 maxInstances{ 0u };
};

/// @brief Shared base class for hardware ray-tracing acceleration structures (BLAS and TLAS).
/// @details Inherits `ViewableResource` so `sync::TransitionInfo(bvh, ...)` and `ValidationRHI` track `BVHWrite` and
///          `BVHRead` barriers identically to buffers and textures.
class GP_RHI_API RayTracingAccelerationStructure : public ViewableResource
{
public:
    /// @brief Returns the 64-bit GPU device address of this acceleration structure (0 when unavailable).
    /// @return GPU device address.
    [[nodiscard]] virtual gp::UInt64 getDeviceAddress() const noexcept
    {
        return 0u;
    }

    /// @brief Returns the backing storage size in bytes.
    /// @return Size in bytes.
    [[nodiscard]] virtual gp::UInt64 getSizeInBytes() const noexcept
    {
        return 0u;
    }

    /// @brief Returns the backend-queried build/update size requirements.
    /// @return `RayTracingAccelerationStructureSizeInfo`.
    [[nodiscard]] virtual RayTracingAccelerationStructureSizeInfo getSizeInfo() const noexcept
    {
        return {};
    }

    /// @brief Returns the underlying GPU buffer storing this acceleration structure, if exposed.
    /// @return Pointer to backing `Buffer`, or `nullptr`.
    [[nodiscard]] virtual Buffer* getBackingBuffer() const noexcept
    {
        return nullptr;
    }

    /// @brief Returns the bindless descriptor handle for TLAS shader binding (invalid for BLAS or non-bindless).
    /// @return Bindless `DescriptorHandle`.
    [[nodiscard]] virtual view::DescriptorHandle getBindlessHandle() const noexcept
    {
        return {};
    }

    /// @brief Reads back the compacted size in bytes after a build with `AllowCompaction` has completed on the GPU.
    /// @return Compacted size in bytes, or `0` if compaction was not requested or results are unavailable.
    [[nodiscard]] virtual gp::UInt64 queryCompactedSize() const noexcept
    {
        return 0u;
    }

#if GP_ENABLE_RHI_VALIDATION
    /// @copydoc ViewableResource::getValidationTrackerResource()
    [[nodiscard]] virtual validation::Resource* getValidationTrackerResource() noexcept override
    {
        return &m_validationResource;
    }
#endif

protected:
    /// @brief Constructs an acceleration structure starting in `ResourceAccess::BVHWrite`.
    /// @param[in] resourceType `ResourceType::RayTracingGeometry` or `ResourceType::RayTracingScene`.
    /// @param[in] debugName Optional debug label.
    RayTracingAccelerationStructure(const ResourceType resourceType, const gp::StringView debugName = {}) noexcept
        : ViewableResource(resourceType, sync::ResourceAccess::BVHWrite, debugName)
    {
#if GP_ENABLE_RHI_VALIDATION
        m_validationResource.initBarrierTracking(1u, 1u, 1u, sync::ResourceAccess::BVHWrite, debugName, false);
#endif
    }

    /// @copydoc ViewableResource::~ViewableResource()
    virtual ~RayTracingAccelerationStructure() noexcept override = default;

private:
#if GP_ENABLE_RHI_VALIDATION
    validation::BufferResource m_validationResource{};
#endif
};

/// @brief Bottom-level acceleration structure (BLAS) holding triangle geometry for one mesh or LOD proxy.
class GP_RHI_API RayTracingGeometry : public RayTracingAccelerationStructure
{
public:
    /// @brief Returns the initializer used to construct this BLAS.
    /// @return Const reference to `RayTracingGeometryInitializer`.
    [[nodiscard]] const RayTracingGeometryInitializer& getInitializer() const noexcept
    {
        return m_initializer;
    }

protected:
    /// @brief Constructs a BLAS with a copy of `initializer`.
    /// @param[in] initializer BLAS creation descriptor.
    explicit RayTracingGeometry(RayTracingGeometryInitializer initializer) noexcept
        : RayTracingAccelerationStructure(ResourceType::RayTracingGeometry, initializer.debugName.toString().view())
        , m_initializer(std::move(initializer))
    {}

    /// @copydoc RayTracingAccelerationStructure::~RayTracingAccelerationStructure()
    virtual ~RayTracingGeometry() noexcept override = default;

    RayTracingGeometryInitializer m_initializer{};
};

/// @brief Top-level acceleration structure (TLAS) referencing instanced BLASes for scene ray traversal.
class GP_RHI_API RayTracingScene : public RayTracingAccelerationStructure
{
public:
    /// @brief Returns the initializer used to construct this TLAS.
    /// @return Const reference to `RayTracingSceneInitializer`.
    [[nodiscard]] const RayTracingSceneInitializer& getInitializer() const noexcept
    {
        return m_initializer;
    }

protected:
    /// @brief Constructs a TLAS with `initializer`.
    /// @param[in] initializer TLAS creation descriptor.
    explicit RayTracingScene(RayTracingSceneInitializer initializer) noexcept
        : RayTracingAccelerationStructure(ResourceType::RayTracingScene, initializer.debugName.toString().view())
        , m_initializer(std::move(initializer))
    {}

    /// @copydoc RayTracingAccelerationStructure::~RayTracingAccelerationStructure()
    virtual ~RayTracingScene() noexcept override = default;

    RayTracingSceneInitializer m_initializer{};
};

/// @brief Parameters for one BLAS build or refit operation submitted to `buildAccelerationStructures()`.
struct RayTracingGeometryBuildParams
{
    /// @brief Destination BLAS to build or update.
    RayTracingGeometry* geometry{ nullptr };
    /// @brief Full build or in-place update.
    RayTracingBuildMode buildMode{ RayTracingBuildMode::Build };
    /// @brief Source BLAS when `buildMode == RayTracingBuildMode::Update` (defaults to `geometry` if null).
    RayTracingGeometry* srcGeometry{ nullptr };
};

/// @brief Parameters for a TLAS build or refit operation submitted to `buildRayTracingScene()`.
struct RayTracingSceneBuildParams
{
    /// @brief Destination TLAS to build or update.
    RayTracingScene* scene{ nullptr };
    /// @brief GPU buffer containing `instanceCount` packed `RayTracingInstanceDesc` records.
    Buffer* instanceBuffer{ nullptr };
    /// @brief Byte offset into `instanceBuffer`.
    gp::UInt64 instanceBufferOffset{ 0u };
    /// @brief Number of instances to build into the TLAS.
    gp::UInt32 instanceCount{ 0u };
    /// @brief Full build or in-place update.
    RayTracingBuildMode buildMode{ RayTracingBuildMode::Build };
};

/// @brief What a cluster operation builds (`RHIGlobals::rayTracing.supportsClusterOps`).
/// @details A cluster acceleration structure (CLAS) is a tiny BLAS-like block over one cluster of at most
///          `maxClusterTriangleCount` triangles. A clustered BLAS is then assembled from a list of CLAS addresses
///          instead of from triangles, so rebuilding it when the cluster set changes costs a reference copy, not a
///          triangle build. Neither has an API object: both are byte ranges of `AccelerationStructure` buffers,
///          addressed by GPU virtual address (a clustered BLAS address goes straight into `RayTracingInstanceDesc`).
enum class RayTracingClusterOperationType : gp::UInt8
{
    BuildTriangleClusters,     ///< Builds CLAS from triangle clusters (`RayTracingClusterTriangleDesc` inputs).
    BuildClustersBottomLevel   ///< Builds clustered BLAS from CLAS addresses (`RayTracingClusterBlasDesc` inputs).
};

/// @brief Where a cluster operation places its results.
enum class RayTracingClusterOperationMode : gp::UInt8
{
    /// @brief The driver packs every result into `resultData` and writes each result's address to `resultAddresses`.
    ImplicitDestinations,
    /// @brief `resultAddresses` holds one caller-chosen destination address per result (known on the CPU).
    ExplicitDestinations
};

/// @brief Upper bounds of one cluster operation, used both to size it and to execute it.
/// @details The triangle-cluster bounds apply to `BuildTriangleClusters`, the bottom-level bounds to
///          `BuildClustersBottomLevel`. Execution must not exceed the bounds the sizes were queried with.
struct RayTracingClusterOperationInitializer
{
    RayTracingClusterOperationType type{ RayTracingClusterOperationType::BuildTriangleClusters };   ///< Operation.
    RayTracingClusterOperationMode mode{ RayTracingClusterOperationMode::ImplicitDestinations };    ///< Placement.
    RayTracingBuildFlags buildFlags{ RayTracingBuildFlags::FastTrace };   ///< `FastTrace` / `FastBuild` only.
    gp::UInt32 maxResultCount{ 0u };                                      ///< CLAS or BLAS the operation may build.
    gp::UInt32 maxGeometryIndex{ 0u };         ///< Largest geometry index a CLAS triangle carries.
    gp::UInt32 maxTrianglesPerCluster{ 0u };   ///< Largest triangle count of one CLAS.
    gp::UInt32 maxVerticesPerCluster{ 0u };    ///< Largest vertex count of one CLAS.
    gp::UInt32 maxTotalTriangleCount{ 0u };    ///< Triangles over every CLAS of the operation.
    gp::UInt32 maxTotalVertexCount{ 0u };      ///< Vertices over every CLAS of the operation.
    gp::UInt32 maxClustersPerBlas{ 0u };       ///< Largest CLAS reference count of one BLAS.
    gp::UInt32 maxTotalClusterCount{ 0u };     ///< CLAS references over every BLAS of the operation.
};

/// @brief Backend-queried byte sizes of a cluster operation.
struct RayTracingClusterOperationSize
{
    /// @brief Implicit mode: bytes of `resultData` for every result. Explicit mode: bytes of the largest result.
    gp::UInt64 resultMaxSizeInBytes{ 0u };
    /// @brief Scratch bytes of one execution.
    gp::UInt64 scratchSizeInBytes{ 0u };
};

/// @brief GPU input record of one CLAS build (64 bytes, written by shaders or the CPU).
/// @details Matches the hardware layout of a triangle cluster build input byte for byte (the Vulkan backend
///          `static_assert`s it). `packedCounts` holds `triangleCount` (bits 0-8), `vertexCount` (9-17),
///          `positionTruncateBitCount` (18-23), `indexType` (24-27: 1 = 8-bit, 2 = 16-bit, 4 = 32-bit) and an unused
///          opacity-micromap index type (28-31). `geometryIndexAndFlags` holds the geometry index of every triangle
///          (bits 0-23) and its geometry flags (29-31: 4 = opaque). A hit on the CLAS reports `clusterId` and the
///          triangle's index inside the cluster.
struct RayTracingClusterTriangleDesc
{
    gp::UInt32 clusterId{ 0u };                           ///< User id a hit reports (`ClusterID`).
    gp::UInt32 clusterFlags{ 0u };                        ///< Reserved (0).
    gp::UInt32 packedCounts{ 0u };                        ///< Counts and index type, see details.
    gp::UInt32 geometryIndexAndFlags{ 0u };               ///< Geometry index and flags, see details.
    gp::UInt16 indexBufferStride{ 0u };                   ///< Bytes between two indices (0: index size).
    gp::UInt16 vertexBufferStride{ 0u };                  ///< Bytes between two `Float32x3` positions (0: 12).
    gp::UInt16 geometryIndexAndFlagsBufferStride{ 0u };   ///< Unused (no per-triangle geometry indices).
    gp::UInt16 opacityMicromapIndexBufferStride{ 0u };    ///< Unused.
    gp::UInt64 indexBuffer{ 0u };                         ///< Address of the cluster's first index.
    gp::UInt64 vertexBuffer{ 0u };                        ///< Address of the cluster's first `Float32x3` position.
    gp::UInt64 geometryIndexAndFlagsBuffer{ 0u };         ///< Unused (0).
    gp::UInt64 opacityMicromapArray{ 0u };                ///< Unused (0).
    gp::UInt64 opacityMicromapIndexBuffer{ 0u };          ///< Unused (0).
};

/// @brief GPU input record of one clustered BLAS build (16 bytes).
struct RayTracingClusterBlasDesc
{
    gp::UInt32 clusterReferencesCount{ 0u };    ///< CLAS addresses the BLAS references.
    gp::UInt32 clusterReferencesStride{ 0u };   ///< Bytes between two addresses (8 for a packed array).
    gp::UInt64 clusterReferences{ 0u };         ///< Address of the first CLAS address.
};

static_assert(sizeof(RayTracingClusterTriangleDesc) == 64u, "RayTracingClusterTriangleDesc must stay 64 bytes.");
static_assert(sizeof(RayTracingClusterBlasDesc) == 16u, "RayTracingClusterBlasDesc must stay 16 bytes.");

/// @brief GPU buffers of one `executeMultiIndirectClusterOperation()`; every offset is in bytes.
/// @details The input count lives on the GPU (`inputCount`), so a shader may decide how many records to build.
///          `resultSizes` is optional. The backend synchronizes the operation with the work before and after it
///          (memory barriers around the build), so a compute shader may write the inputs right before it and a later
///          operation or ray query may read its results.
struct RayTracingClusterOperationParams
{
    RayTracingClusterOperationInitializer initializer{};   ///< Bounds the sizes were queried with.
    Buffer* inputCount{ nullptr };                         ///< One `UInt32`: records to process.
    gp::UInt64 inputCountOffset{ 0u };                     ///< Offset of the count.
    Buffer* inputs{ nullptr };                             ///< Packed `RayTracingCluster*Desc` records.
    gp::UInt64 inputsOffset{ 0u };                         ///< Offset of the first record.
    Buffer* scratch{ nullptr };                            ///< `RayTracingScratch` buffer.
    gp::UInt64 scratchOffset{ 0u };                        ///< Offset of the scratch range.
    Buffer* resultData{ nullptr };                         ///< Implicit mode: `AccelerationStructure` storage.
    gp::UInt64 resultDataOffset{ 0u };                     ///< Offset of the storage range.
    Buffer* resultAddresses{ nullptr };                    ///< One `UInt64` address per record (out or in, see mode).
    gp::UInt64 resultAddressesOffset{ 0u };                ///< Offset of the first address.
    Buffer* resultSizes{ nullptr };                        ///< Optional: one `UInt32` result size per record.
    gp::UInt64 resultSizesOffset{ 0u };                    ///< Offset of the first size.
};

/// @brief Intrusive ref-counted handle to a `RayTracingAccelerationStructure`.
using RayTracingAccelerationStructureRef =
    gp::RefCountedPtr<RayTracingAccelerationStructure, gp::DefaultRefCountPolicy<RayTracingAccelerationStructure>>;

/// @brief Intrusive ref-counted handle to a `RayTracingGeometry` (BLAS).
using RayTracingGeometryRef = gp::RefCountedPtr<RayTracingGeometry, gp::DefaultRefCountPolicy<RayTracingGeometry>>;

/// @brief Intrusive ref-counted handle to a `RayTracingScene` (TLAS).
using RayTracingSceneRef = gp::RefCountedPtr<RayTracingScene, gp::DefaultRefCountPolicy<RayTracingScene>>;

}   // namespace gp::rhi::resource

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rhi::resource::RayTracingBuildFlags);
GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rhi::resource::RayTracingGeometryFlags);
GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rhi::resource::RayTracingInstanceFlags);
