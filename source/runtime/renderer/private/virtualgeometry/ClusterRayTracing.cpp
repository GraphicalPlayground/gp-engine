// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "virtualgeometry/ClusterRayTracing.hpp"
#include "builder/RDGBuilder.hpp"
#include "builder/RDGPassBuilder.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "memory/Memory.hpp"
#include "RDGBase.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/RDGReservedBuffer.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"
#include <cmath>

namespace gp::renderer
{

namespace
{

/// @brief `$Globals` of `ClusterStreamOut.hlsl`.
struct ClusterStreamOutGlobals
{
    UInt32 streamOutParams[4];   ///< x: job count, y: 1 = write CLAS records.
    UInt32 clasAddresses[4];     ///< xy: `MeshletTriangle` arena address, zw: work buffer address (lo, hi).
    UInt32 clasLayout[4];        ///< x: first CLAS record byte, y: first gathered position byte.
};

/// @brief Shader parameters of `ClusterStreamOut.hlsl`.
GP_BEGIN_SHADER_PARAMS(ClusterStreamOutParams)
GP_CONSTANTS(ClusterStreamOutGlobals, globals)
GP_SRV_BUFFER(gJobs)
GP_SRV_BUFFER(gMeshlets)
GP_SRV_BUFFER(gMeshletVertices)
GP_SRV_BUFFER(gMeshletTriangles)
GP_UAV_BUFFER(gOutIndices)
GP_UAV_BUFFER(gOutAux)
GP_SRV_BUFFER(gPositions)
GP_UAV_BUFFER(gWork)
GP_END_SHADER_PARAMS()

/// @brief Pass data of the job-record upload.
struct ClusterStreamOutUploadPassData
{
    rdg::RDGBufferHandle jobs{};                                                ///< Transient job buffer.
    const gp::Vector<rendercore::ClusterStreamOutJobGpu>* records{ nullptr };   ///< Owner-held records.
    rdg::RDGBufferHandle work{};                       ///< Cluster path: the work buffer (else invalid).
    const gp::Vector<UInt8>* workRecords{ nullptr };   ///< Cluster path: CPU head of the work buffer.
};

/// @brief Pass data of the cluster-path builds.
struct ClusterOpBuildPassData
{
    const gp::Vector<rhi::resource::RayTracingClusterOperationParams>* ops{ nullptr };   ///< Owner-held operations.
};

/// @brief Pass data of the BLAS build.
struct ClusterBlasBuildPassData
{
    rdg::RDGBufferHandle scratch{};                                                      ///< Imported scratch.
    const gp::Vector<rhi::resource::RayTracingGeometryBuildParams>* builds{ nullptr };   ///< Owner-held builds.
};

/// @brief Most workgroups one stream-out dispatch may launch (one per cluster).
constexpr UInt32 kMaxJobsPerFrame = 65535u;

/// @brief Frames a cut stays resident without an instance asking for it.
constexpr UInt32 kEvictAfterFrames = 120u;

/// @brief Byte alignment kept between two builds in the shared scratch buffer.
constexpr UInt64 kScratchAlignment = 256u;

/// @brief Byte alignment of the regions of the cluster work buffer.
constexpr UInt64 kWorkRegionAlignment = 256u;

/// @brief Rest state of the auxiliary table between frames.
constexpr rhi::sync::ResourceAccess kAuxRestAccess = rhi::sync::ResourceAccess::SRVCompute;

/// @brief Same key as `RayTracingSceneManager` (generation in the high half).
[[nodiscard]] UInt64 meshHandleKey(const MeshHandle handle) noexcept
{
    return (static_cast<UInt64>(handle.generation) << 32u) | static_cast<UInt64>(handle.index);
}

/// @brief Rounds `value` up to `kScratchAlignment`.
[[nodiscard]] constexpr UInt64 alignScratch(const UInt64 value) noexcept
{
    return (value + kScratchAlignment - 1u) & ~(kScratchAlignment - 1u);
}

/// @brief Rounds `value` up to `alignment` (a power of two).
[[nodiscard]] constexpr UInt64 alignUp(const UInt64 value, const UInt64 alignment) noexcept
{
    return (value + alignment - 1u) & ~(alignment - 1u);
}

/// @brief True when the cuts of this frame build through hardware cluster operations.
[[nodiscard]] bool isClusterOpsActive(const ClusterRayTracingSettings& settings) noexcept
{
    const rhi::RayTracingCapabilities& caps = rhi::getRHIGlobals().rayTracing;
    return settings.useClusterOps && caps.supportsClusterOps &&
           caps.maxClusterTriangleCount >= rendercore::kMaxMeshletTriangles &&
           caps.maxClusterVertexCount >= rendercore::kMaxMeshletVertices;
}

/// @brief Creates one persistent acceleration structure storage buffer.
[[nodiscard]] rhi::resource::BufferRef createClusterStorageBuffer(const char* const name, const UInt64 bytes) noexcept
{
    rhi::resource::BufferCreateDesc desc = rhi::resource::BufferCreateDesc::create(
        name,
        static_cast<UInt32>(bytes),
        0u,
        rhi::resource::BufferUsageFlags::AccelerationStructure | rhi::resource::BufferUsageFlags::ShaderDeviceAddress
    );
    desc.initialState = rhi::sync::ResourceAccess::BVHWrite;
    return rhi::command::getImmediateCommandList().createBuffer(desc);
}

/// @brief Largest axis scale of a transform.
[[nodiscard]] Float32 getMaxScale(const math::Matrix3x4F& world) noexcept
{
    const math::Vector3<Float32> scale = world.getScale();
    return gp::math::max(scale.x, gp::math::max(scale.y, scale.z));
}

}   // namespace

Float32 computeClusterRayTracingError(
    const ClusterRayTracingView& view, const Float32 lodBias, const Float32 distance, const Float32 maxScale
) noexcept
{
    if (view.projScale <= 0.0f || maxScale <= 0.0f)
    {
        return 0.0f;
    }
    const Float32 clampedDistance = gp::math::max(distance, 0.05f);
    return view.pixelThreshold * std::exp2(lodBias) * clampedDistance / (view.projScale * maxScale);
}

bool needsClusterRayTracingRebuild(
    const Float32 builtError, const Float32 desiredError, const Float32 relativeTolerance
) noexcept
{
    if (builtError < 0.0f)
    {
        return true;
    }
    const Float32 drift = (desiredError > builtError) ? (desiredError - builtError) : (builtError - desiredError);
    return drift > relativeTolerance * builtError;
}

void selectClusterRayTracingCut(
    const gp::ConstVectorView<GpuMeshDagCluster> clusters,
    const Float32 error,
    const UInt32 sectionCount,
    ClusterRayTracingCut& outCut
) noexcept
{
    outCut.clusters.clear();
    outCut.sectionFirstTriangle.clear();
    outCut.sectionFirstTriangle.resize(sectionCount, 0u);
    outCut.sectionTriangleCount.clear();
    outCut.sectionTriangleCount.resize(sectionCount, 0u);
    outCut.triangleCount = 0u;

    const auto isInCut = [error, sectionCount](const GpuMeshDagCluster& cluster) -> bool
    {
        return cluster.triangleCount != 0u && cluster.lod0Section < sectionCount && cluster.selfError <= error &&
               error < cluster.parentError;
    };
    for (UInt32 s = 0u; s < sectionCount; ++s)
    {
        outCut.sectionFirstTriangle[s] = outCut.triangleCount;
        for (UInt32 c = 0u; c < clusters.size(); ++c)
        {
            if (clusters[c].lod0Section == s && isInCut(clusters[c]))
            {
                outCut.clusters.pushBack(c);
                outCut.sectionTriangleCount[s] += clusters[c].triangleCount;
            }
        }
        outCut.triangleCount += outCut.sectionTriangleCount[s];
    }
}

ClusterRayTracing::~ClusterRayTracing() noexcept
{
    release();
}

void ClusterRayTracing::setGeometryPool(GeometryPool* const pool) noexcept
{
    if (pool != m_pool)
    {
        release();
        m_pool = pool;
    }
}

void ClusterRayTracing::beginFrame() noexcept
{
    ++m_frameIndex;

    m_stats.builtMeshesLastFrame = static_cast<UInt32>(m_built.size());
    m_stats.builtPrimitivesLastFrame = 0u;
    for (PendingBuild& build: m_built)
    {
        m_stats.builtPrimitivesLastFrame += build.entry.triangleCount;
        build.entry.lastUsedFrame = m_frameIndex;
        if (ClusterRayTracingMeshBlas* const old = m_ready.findPtr(build.key))
        {
            retire(std::move(*old));
            *old = std::move(build.entry);
        }
        else
        {
            m_ready.emplace(build.key, std::move(build.entry));
        }
    }
    m_built.clear();

    // Rebuilds whose passes were never added: the GPU never touched them.
    for (PendingBuild& build: m_queued)
    {
        freeNow(build.entry);
    }
    m_queued.clear();
    m_jobs.clear();

    gp::Vector<UInt64> stale{};
    for (auto it = m_ready.begin(); it != m_ready.end(); ++it)
    {
        if (m_frameIndex - it->second.lastUsedFrame > kEvictAfterFrames)
        {
            stale.pushBack(it->first);
        }
    }
    for (const UInt64 key: stale)
    {
        if (ClusterRayTracingMeshBlas* const entry = m_ready.findPtr(key))
        {
            retire(std::move(*entry));
        }
        m_ready.erase(key);
    }

    UInt32 kept = 0u;
    for (UInt32 i = 0u; i < m_retired.size(); ++i)
    {
        if (m_retired[i].freeFrame <= m_frameIndex)
        {
            freeNow(m_retired[i].entry);
        }
        else
        {
            m_retired[kept++] = std::move(m_retired[i]);
        }
    }
    m_retired.resize(kept);
}

const ClusterRayTracingMeshBlas*
    ClusterRayTracing::findMeshBlas(const MeshHandle mesh, const UInt32 dagClusterOffset) const noexcept
{
    if (!mesh.isValid())
    {
        return nullptr;
    }
    const ClusterRayTracingMeshBlas* const entry = m_ready.findPtr(meshHandleKey(mesh));
    return (entry != nullptr && entry->dagClusterOffset == dagClusterOffset) ? entry : nullptr;
}

UInt32 ClusterRayTracing::updateCuts(
    const RenderScene& scene,
    const GpuResourceManager& resources,
    const ClusterRayTracingView& view,
    const ClusterRayTracingSettings& settings
) noexcept
{
    m_stats.deferredMeshesLastFrame = 0u;
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    if (!settings.isEnabled || m_pool == nullptr || &resources.getGeometryPool() != m_pool || rhi == nullptr ||
        !rhi::getRHIGlobals().rayTracing.supported || m_pool->getBuffer(GeometryArena::Index32) == nullptr ||
        m_pool->getBuffer(GeometryArena::Position) == nullptr)
    {
        return 0u;
    }
    const bool useClusterOps = isClusterOpsActive(settings);

    // The closest instance of each mesh sets its error: one BLAS serves every instance.
    struct MeshRequest
    {
        MeshHandle mesh{};
        Float32 error{ 0.0f };
    };

    gp::Map<UInt64, MeshRequest> requests{};
    const gp::ConstVectorView<RenderInstanceData> instances = scene.getInstanceData();
    const gp::ConstVectorView<math::Matrix3x4F> worlds = scene.getWorldFromLocal();
    for (UInt32 i = 0u; i < scene.getInstanceCount(); ++i)
    {
        const MeshHandle handle = instances[i].mesh;
        const GpuMesh& mesh = resources.getMesh(handle);
        if (!mesh.ready || !mesh.hasClusterDag() || mesh.dagClusters.size() != mesh.dagClusterCount ||
            mesh.lods.isEmpty())
        {
            continue;
        }
        const math::Matrix3x4F& world = worlds[i];
        const Float32 maxScale = getMaxScale(world);
        const math::Vector3<Float32> center = world.transformPoint(mesh.layout.bounds.center);
        const Float32 dx = center.x - view.cameraPosition[0];
        const Float32 dy = center.y - view.cameraPosition[1];
        const Float32 dz = center.z - view.cameraPosition[2];
        const Float32 distance =
            gp::math::sqrt(dx * dx + dy * dy + dz * dz) - mesh.layout.bounds.sphereRadius * maxScale;
        const Float32 error = computeClusterRayTracingError(view, settings.lodBias, distance, maxScale);

        const UInt64 key = meshHandleKey(handle);
        if (MeshRequest* const request = requests.findPtr(key))
        {
            request->error = gp::math::min(request->error, error);
        }
        else
        {
            requests.emplace(key, MeshRequest{ handle, error });
        }
        if (ClusterRayTracingMeshBlas* const ready = m_ready.findPtr(key))
        {
            ready->lastUsedFrame = m_frameIndex;
        }
    }

    UInt32 budgetUsed = 0u;
    for (auto it = requests.begin(); it != requests.end(); ++it)
    {
        const UInt64 key = it->first;
        const GpuMesh& mesh = resources.getMesh(it->second.mesh);
        bool isInFlight = false;
        for (const PendingBuild& build: m_built)
        {
            isInFlight = isInFlight || build.key == key;
        }
        const ClusterRayTracingMeshBlas* const ready = findMeshBlas(it->second.mesh, mesh.dagClusterOffset);
        const Float32 builtError = (ready != nullptr) ? ready->error : -1.0f;
        if (isInFlight || !needsClusterRayTracingRebuild(builtError, it->second.error, settings.relativeErrorTolerance))
        {
            continue;
        }

        const rendercore::MeshLod& lod0 = mesh.lods[0];
        selectClusterRayTracingCut(
            gp::ConstVectorView<GpuMeshDagCluster>(mesh.dagClusters.data(), mesh.dagClusters.size()),
            it->second.error,
            lod0.sectionCount,
            m_cutScratch
        );
        const ClusterRayTracingCut& cut = m_cutScratch;
        if (cut.triangleCount == 0u)
        {
            continue;
        }
        const bool isOverBudget =
            budgetUsed != 0u && budgetUsed + cut.triangleCount > settings.maxBuiltPrimitivesPerFrame;
        if (isOverBudget || m_jobs.size() + cut.clusters.size() > kMaxJobsPerFrame ||
            mesh.dagClusterOffset + mesh.dagClusterCount > rendercore::kClusterRayTracingAuxMaxCluster)
        {
            ++m_stats.deferredMeshesLastFrame;
            continue;
        }

        PendingBuild build{};
        build.key = key;
        build.entry.indexRange = m_pool->allocateRange(GeometryArena::Index32, cut.triangleCount * 3u);
        if (!build.entry.indexRange.isValid())
        {
            ++m_stats.deferredMeshesLastFrame;
            continue;
        }
        build.entry.error = it->second.error;
        build.entry.triangleCount = cut.triangleCount;
        build.entry.dagClusterOffset = mesh.dagClusterOffset;
        build.entry.sectionFirstTriangle = cut.sectionFirstTriangle;
        build.entry.sectionTriangleCount = cut.sectionTriangleCount;

        // One segment per LOD 0 section over the LOD 0 vertex streams, so `CommittedGeometryIndex()` picks the
        // section's hit record and the cut indices (mesh-local vertex ids) need no rebasing.
        const UInt32 indexBase = build.entry.indexRange.offset;
        const UInt32 positionBase =
            mesh.geometry.streamTable.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)] +
            lod0.firstVertex;
        if (useClusterOps)
        {
            if (!createClusterStorage(*rhi, cut, build))
            {
                freeNow(build.entry);
                continue;
            }
        }
        else
        {
            rhi::resource::RayTracingGeometryInitializer blasInit{};
            blasInit.debugName = gp::Name("ClusterRayTracing.CutBLAS");
            blasInit.buildFlags = rhi::resource::RayTracingBuildFlags::FastBuild;
            for (UInt32 s = 0u; s < lod0.sectionCount; ++s)
            {
                rhi::resource::RayTracingGeometrySegment segment{};
                segment.vertexBuffer = m_pool->getBuffer(GeometryArena::Position);
                segment.vertexBufferOffset = static_cast<UInt64>(positionBase) * 12u;
                segment.vertexStride = 12u;
                segment.vertexCount = lod0.vertexCount;
                segment.vertexFormat = rhi::PixelFormat::R32G32B32_Float;
                segment.indexBuffer = m_pool->getBuffer(GeometryArena::Index32);
                segment.indexBufferOffset = static_cast<UInt64>(indexBase + cut.sectionFirstTriangle[s] * 3u) * 4u;
                segment.indexStride = 4u;
                segment.primitiveCount = cut.sectionTriangleCount[s];
                segment.flags = rhi::resource::RayTracingGeometryFlags::Opaque;
                blasInit.segments.pushBack(segment);
            }
            build.entry.blas = rhi->createRayTracingGeometry(blasInit);
            if (!build.entry.blas.isValid())
            {
                freeNow(build.entry);
                continue;
            }
            build.entry.deviceAddress = build.entry.blas->getDeviceAddress();
        }

        build.firstJob = static_cast<UInt32>(m_jobs.size());
        build.jobCount = static_cast<UInt32>(cut.clusters.size());
        UInt32 outIndex = indexBase;
        for (const UInt32 local: cut.clusters)
        {
            rendercore::ClusterStreamOutJobGpu job{};
            job.clusterIndex = mesh.dagClusterOffset + local;
            job.outIndexOffset = outIndex;
            job.meshletVertexBase = mesh.geometry.streamTable.meshletVertexOffset;
            job.meshletTriangleByteBase = mesh.geometry.streamTable.meshletTriangleOffset;
            job.positionBase = positionBase;
            job.geometryIndex = mesh.dagClusters[local].lod0Section;
            job.clusterId = (outIndex - indexBase) / 3u - cut.sectionFirstTriangle[job.geometryIndex];
            m_jobs.pushBack(job);
            outIndex += mesh.dagClusters[local].triangleCount * 3u;
        }
        budgetUsed += cut.triangleCount;
        m_queued.pushBack(std::move(build));
    }
    return static_cast<UInt32>(m_queued.size());
}

bool ClusterRayTracing::addPasses(
    rdg::RDGBuilder& builder, const rdg::RDGComputeShader& streamOut, const ClusterRayTracingPassInputs& inputs
) noexcept
{
    if (m_queued.isEmpty())
    {
        return false;
    }

    // Every rebuild of a frame takes the same path (`updateCuts` picks it once per frame).
    const bool useClusterOps = m_queued[0].entry.blasData.isValid();
    UInt64 scratchBytes = 0u;
    UInt32 auxEnd = 0u;
    for (const PendingBuild& build: m_queued)
    {
        // Cluster operations run one after another behind barriers, so they share one scratch range.
        scratchBytes = useClusterOps ? gp::math::max(scratchBytes, build.scratchBytes)
                                     : scratchBytes + alignScratch(build.entry.blas->getSizeInfo().buildScratchSize);
        auxEnd = gp::math::max(auxEnd, build.entry.indexRange.offset + build.entry.triangleCount * 3u);
    }

    // Cluster work buffer: a CPU-written head (per-mesh counts, BLAS records, BLAS addresses), then the GPU-written
    // CLAS records, CLAS addresses and gathered positions.
    const UInt64 meshCount = m_queued.size();
    const UInt64 jobTotal = m_jobs.size();
    const UInt64 blasRecordOffset = alignUp(meshCount * 8u, 16u);
    const UInt64 blasAddressOffset = blasRecordOffset + meshCount * sizeof(rhi::resource::RayTracingClusterBlasDesc);
    const UInt64 workHeadBytes = blasAddressOffset + meshCount * 8u;
    const UInt64 clasRecordOffset = alignUp(workHeadBytes, kWorkRegionAlignment);
    const UInt64 clasAddressOffset = alignUp(
        clasRecordOffset + jobTotal * sizeof(rhi::resource::RayTracingClusterTriangleDesc), kWorkRegionAlignment
    );
    const UInt64 positionOffset = alignUp(clasAddressOffset + jobTotal * 8u, kWorkRegionAlignment);
    const UInt64 workBytes =
        useClusterOps ? positionOffset + jobTotal * rendercore::kClusterStreamOutClasPositionBytes : 0u;
    rhi::resource::Buffer* const indices = (m_pool != nullptr) ? m_pool->getBuffer(GeometryArena::Index32) : nullptr;
    const bool hasInputs = streamOut.shader.isValid() && inputs.meshlets.isValid() &&
                           inputs.meshletVertices.isValid() && inputs.meshletTriangles.isValid() &&
                           inputs.positions.isValid() && indices != nullptr;
    // Slack for the backend rounding the scratch start up to the device's alignment.
    const UInt64 scratchSlack =
        gp::math::max<UInt64>(kScratchAlignment, rhi::getRHIGlobals().rayTracing.clusterDataAlignment);
    if (!hasInputs || !ensureBuffers(scratchBytes + scratchSlack, workBytes))
    {
        for (PendingBuild& build: m_queued)
        {
            freeNow(build.entry);
        }
        m_queued.clear();
        m_jobs.clear();
        return false;
    }
    if ((m_auxBuffer->getUsage() & rhi::resource::BufferUsageFlags::ReservedResource) !=
        rhi::resource::BufferUsageFlags::None)
    {
        static_cast<void>(rdg::commitReservedBufferImmediate(
            *m_auxBuffer,
            kAuxRestAccess,
            static_cast<UInt64>(rendercore::getClusterRayTracingAuxSlot(auxEnd) + 1u) * 4u,
            m_auxCommittedBytes
        ));
    }

    constexpr UInt32 kJobStride = static_cast<UInt32>(sizeof(rendercore::ClusterStreamOutJobGpu));
    const UInt32 jobCount = static_cast<UInt32>(m_jobs.size());
    const rdg::RDGBufferHandle jobs = builder.createBuffer(
        "ClusterStreamOut.Jobs",
        rhi::resource::BufferCreateDesc::create(
            "ClusterStreamOut.Jobs",
            jobCount * kJobStride,
            kJobStride,
            rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::ShaderResource |
                rhi::resource::BufferUsageFlags::StructuredBuffer
        )
    );
    rdg::RDGBufferHandle work{};
    m_clusterOps.clear();
    if (useClusterOps)
    {
        work = builder.importExternalBuffer(
            "ClusterRayTracing.Work",
            m_workBuffer.get(),
            rhi::sync::ResourceAccess::UAVCompute,
            rhi::sync::ResourceAccess::UAVCompute
        );
        const UInt64 workAddress = m_workBuffer->getDeviceAddress();
        m_workRecords.clear();
        m_workRecords.resize(static_cast<UInt32>(workHeadBytes), 0u);
        for (UInt32 i = 0u; i < m_queued.size(); ++i)
        {
            const PendingBuild& build = m_queued[i];
            const UInt32 counts[2] = { build.jobCount, 1u };
            gp::memory::copyMemory(m_workRecords.data() + i * 8u, counts, sizeof(counts));
            rhi::resource::RayTracingClusterBlasDesc blasRecord{};
            blasRecord.clusterReferencesCount = build.jobCount;
            blasRecord.clusterReferencesStride = 8u;
            blasRecord.clusterReferences = workAddress + clasAddressOffset + build.firstJob * 8u;
            gp::memory::copyMemory(
                m_workRecords.data() + blasRecordOffset + i * sizeof(blasRecord), &blasRecord, sizeof(blasRecord)
            );
            gp::memory::copyMemory(
                m_workRecords.data() + blasAddressOffset + i * 8u, &build.entry.deviceAddress, sizeof(UInt64)
            );

            rhi::resource::RayTracingClusterOperationParams clasOp{};
            clasOp.initializer = build.clasInit;
            clasOp.inputCount = m_workBuffer.get();
            clasOp.inputCountOffset = i * 8u;
            clasOp.inputs = m_workBuffer.get();
            clasOp.inputsOffset =
                clasRecordOffset + build.firstJob * sizeof(rhi::resource::RayTracingClusterTriangleDesc);
            clasOp.scratch = m_scratchBuffer.get();
            clasOp.resultData = build.entry.clasData.get();
            clasOp.resultAddresses = m_workBuffer.get();
            clasOp.resultAddressesOffset = clasAddressOffset + build.firstJob * 8u;
            m_clusterOps.pushBack(clasOp);

            rhi::resource::RayTracingClusterOperationParams blasOp{};
            blasOp.initializer = build.blasInit;
            blasOp.inputCount = m_workBuffer.get();
            blasOp.inputCountOffset = i * 8u + 4u;
            blasOp.inputs = m_workBuffer.get();
            blasOp.inputsOffset = blasRecordOffset + i * sizeof(rhi::resource::RayTracingClusterBlasDesc);
            blasOp.scratch = m_scratchBuffer.get();
            blasOp.resultAddresses = m_workBuffer.get();
            blasOp.resultAddressesOffset = blasAddressOffset + i * 8u;
            m_clusterOps.pushBack(blasOp);
        }
    }

    const gp::Vector<rendercore::ClusterStreamOutJobGpu>* const records = &m_jobs;
    const gp::Vector<UInt8>* const workRecords = &m_workRecords;
    static_cast<void>(builder.addPass<ClusterStreamOutUploadPassData>(
        "ClusterStreamOut.Upload",
        rdg::RDGPassFlags::Copy,
        [jobs, records, work, workRecords](rdg::RDGPassBuilder& passBuilder, ClusterStreamOutUploadPassData& passData)
            -> void
    {
        static_cast<void>(passBuilder.writeBuffer(jobs, rhi::sync::ResourceAccess::CopyDest));
        if (work.isValid())
        {
            static_cast<void>(passBuilder.writeBuffer(work, rhi::sync::ResourceAccess::CopyDest));
        }
        passData.jobs = jobs;
        passData.records = records;
        passData.work = work;
        passData.workRecords = workRecords;
    },
        [](const rdg::RDGPassExecutionContext& ctx, const ClusterStreamOutUploadPassData& passData) -> void
    {
        rhi::resource::Buffer* const jobBuffer = ctx.resources.getBuffer(passData.jobs);
        const UInt32 byteCount =
            static_cast<UInt32>(passData.records->size() * sizeof(rendercore::ClusterStreamOutJobGpu));
        void* const mapped =
            (jobBuffer != nullptr)
                ? ctx.cmdList.lockBuffer(jobBuffer, 0u, byteCount, rhi::resource::ResourceLockMode::WriteOnly)
                : nullptr;
        if (mapped != nullptr)
        {
            gp::memory::copyMemory(mapped, passData.records->data(), byteCount);
            ctx.cmdList.unlockBuffer(jobBuffer);
        }
        rhi::resource::Buffer* const workBuffer =
            passData.work.isValid() ? ctx.resources.getBuffer(passData.work) : nullptr;
        const UInt32 workByteCount = static_cast<UInt32>(passData.workRecords->size());
        void* const workMapped =
            (workBuffer != nullptr)
                ? ctx.cmdList.lockBuffer(workBuffer, 0u, workByteCount, rhi::resource::ResourceLockMode::WriteOnly)
                : nullptr;
        if (workMapped != nullptr)
        {
            gp::memory::copyMemory(workMapped, passData.workRecords->data(), workByteCount);
            ctx.cmdList.unlockBuffer(workBuffer);
        }
    }
    ));

    constexpr rhi::sync::ResourceAccess kIndexRestAccess = rhi::sync::ResourceAccess::VertexOrIndexBuffer;
    const rdg::RDGBufferHandle indexArena =
        builder.importExternalBuffer("GeometryPool.Index32", indices, kIndexRestAccess, kIndexRestAccess);
    const rdg::RDGBufferHandle aux =
        builder.importExternalBuffer("ClusterRayTracing.Aux", m_auxBuffer.get(), kAuxRestAccess, kAuxRestAccess);
    const rhi::view::ViewDesc rawSrv =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    const rhi::view::ViewDesc rawUav =
        rhi::view::ViewDesc::createBufferUAV().setType(rhi::view::BufferViewType::Raw).asViewDesc();

    ClusterStreamOutParams params{};
    params.globals.streamOutParams[0] = jobCount;
    params.gJobs = builder.createSRV(jobs, deferred::makeStructuredBufferSRVDesc(kJobStride, jobCount));
    params.gMeshlets = builder.createSRV(
        inputs.meshlets,
        deferred::makeStructuredBufferSRVDesc(static_cast<UInt32>(sizeof(rendercore::Meshlet)), inputs.meshletCapacity)
    );
    params.gMeshletVertices = builder.createSRV(inputs.meshletVertices, rawSrv);
    params.gMeshletTriangles = builder.createSRV(inputs.meshletTriangles, rawSrv);
    params.gOutIndices = builder.createUAV(indexArena, rawUav);
    params.gOutAux = builder.createUAV(aux, rawUav);
    params.gPositions = builder.createSRV(inputs.positions, rawSrv);
    if (useClusterOps)
    {
        const UInt64 triangleAddress = m_pool->getBuffer(GeometryArena::MeshletTriangle)->getDeviceAddress();
        const UInt64 workAddress = m_workBuffer->getDeviceAddress();
        params.globals.streamOutParams[1] = 1u;
        params.globals.clasAddresses[0] = static_cast<UInt32>(triangleAddress);
        params.globals.clasAddresses[1] = static_cast<UInt32>(triangleAddress >> 32u);
        params.globals.clasAddresses[2] = static_cast<UInt32>(workAddress);
        params.globals.clasAddresses[3] = static_cast<UInt32>(workAddress >> 32u);
        params.globals.clasLayout[0] = static_cast<UInt32>(clasRecordOffset);
        params.globals.clasLayout[1] = static_cast<UInt32>(positionOffset);
        params.gWork = builder.createUAV(work, rawUav);
    }
    else
    {
        // The shader never touches `gWork` on this path; bind a placeholder so the layout stays complete.
        const rdg::RDGBufferHandle noWork = builder.createBuffer(
            "ClusterStreamOut.NoWork",
            rhi::resource::BufferCreateDesc::createByteAddress("ClusterStreamOut.NoWork", 16u, 4u)
                .addUsage(rhi::resource::BufferUsageFlags::UnorderedAccess)
        );
        params.gWork = builder.createUAV(noWork, rawUav);
    }
    static_cast<void>(rdg::addComputePass(
        builder,
        "ClusterStreamOut",
        params,
        streamOut,
        rdg::RDGGroupCount{ jobCount, 1u, 1u },
        rdg::RDGPassFlags::NeverCull
    ));

    if (useClusterOps)
    {
        // The work buffer holds every input record; the operations synchronize their own reads and writes.
        const rdg::RDGBufferHandle scratch = builder.importExternalBuffer(
            "ClusterRayTracing.Scratch",
            m_scratchBuffer.get(),
            rhi::sync::ResourceAccess::UAVCompute,
            rhi::sync::ResourceAccess::UAVCompute
        );
        const rdg::RDGBufferHandle triangles = inputs.meshletTriangles;
        const gp::Vector<rhi::resource::RayTracingClusterOperationParams>* const ops = &m_clusterOps;
        static_cast<void>(builder.addPass<ClusterOpBuildPassData>(
            "ClusterRayTracing.BuildClusters",
            rdg::RDGPassFlags::RayTracing | rdg::RDGPassFlags::NeverCull,
            [work, triangles, scratch, ops](rdg::RDGPassBuilder& passBuilder, ClusterOpBuildPassData& passData) -> void
        {
            static_cast<void>(passBuilder.readBuffer(
                triangles, rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::BVHRead
            ));
            static_cast<void>(passBuilder.writeBuffer(work, rhi::sync::ResourceAccess::BVHWrite));
            static_cast<void>(passBuilder.writeBuffer(scratch, rhi::sync::ResourceAccess::BVHWrite));
            passData.ops = ops;
        },
            [](const rdg::RDGPassExecutionContext& ctx, const ClusterOpBuildPassData& passData) -> void
        {
            for (const rhi::resource::RayTracingClusterOperationParams& op: *passData.ops)
            {
                ctx.cmdList.executeMultiIndirectClusterOperation(op);
            }
        }
        ));
        for (PendingBuild& build: m_queued)
        {
            m_built.pushBack(std::move(build));
        }
        m_queued.clear();
        return true;
    }

    m_buildParams.clear();
    gp::Vector<rdg::RDGAccelStructHandle> blasHandles{};
    for (PendingBuild& build: m_queued)
    {
        m_buildParams.pushBack(
            rhi::resource::RayTracingGeometryBuildParams{
              build.entry.blas.get(), rhi::resource::RayTracingBuildMode::Build, nullptr }
        );
        blasHandles.pushBack(builder.importExternalAccelStruct(
            "ClusterRayTracing.CutBLAS",
            build.entry.blas.get(),
            rhi::sync::ResourceAccess::BVHWrite,   // A new BLAS starts writable.
            rhi::sync::ResourceAccess::BVHRead
        ));
    }
    const rdg::RDGBufferHandle scratch = builder.importExternalBuffer(
        "ClusterRayTracing.Scratch",
        m_scratchBuffer.get(),
        rhi::sync::ResourceAccess::UAVCompute,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const rdg::RDGBufferHandle positions = inputs.positions;
    const gp::Vector<rhi::resource::RayTracingGeometryBuildParams>* const builds = &m_buildParams;
    constexpr rhi::sync::ResourceAccess kBuildInput =
        rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::BVHRead;
    static_cast<void>(builder.addPass<ClusterBlasBuildPassData>(
        "ClusterRayTracing.BuildBLAS",
        rdg::RDGPassFlags::RayTracing | rdg::RDGPassFlags::NeverCull,
        [positions, indexArena, scratch, blasHandles, builds](
            rdg::RDGPassBuilder& passBuilder, ClusterBlasBuildPassData& passData
        ) -> void
    {
        static_cast<void>(passBuilder.readBuffer(positions, kBuildInput));
        static_cast<void>(passBuilder.readBuffer(indexArena, kBuildInput));
        static_cast<void>(passBuilder.writeBuffer(scratch, rhi::sync::ResourceAccess::BVHWrite));
        for (const rdg::RDGAccelStructHandle blas: blasHandles)
        {
            static_cast<void>(passBuilder.writeAccelerationStructure(blas));
        }
        passData.scratch = scratch;
        passData.builds = builds;
    },
        [](const rdg::RDGPassExecutionContext& ctx, const ClusterBlasBuildPassData& passData) -> void
    {
        rhi::resource::Buffer* const scratchBuffer = ctx.resources.getBuffer(passData.scratch);
        if (scratchBuffer != nullptr)
        {
            ctx.cmdList.buildAccelerationStructures(
                gp::ConstVectorView<rhi::resource::RayTracingGeometryBuildParams>(
                    passData.builds->data(), passData.builds->size()
                ),
                scratchBuffer,
                0u
            );
        }
    }
    ));

    for (PendingBuild& build: m_queued)
    {
        m_built.pushBack(std::move(build));
    }
    m_queued.clear();
    return true;
}

void ClusterRayTracing::release() noexcept
{
    for (auto it = m_ready.begin(); it != m_ready.end(); ++it)
    {
        freeNow(it->second);
    }
    m_ready.clear();
    for (PendingBuild& build: m_queued)
    {
        freeNow(build.entry);
    }
    for (PendingBuild& build: m_built)
    {
        freeNow(build.entry);
    }
    for (RetiredBlas& retired: m_retired)
    {
        freeNow(retired.entry);
    }
    m_queued.clear();
    m_built.clear();
    m_retired.clear();
    m_jobs.clear();
    m_buildParams.clear();
    m_clusterOps.clear();
    m_workRecords.clear();
    m_workBuffer.reset();
    m_scratchBuffer.reset();
    m_auxBuffer.reset();
    m_auxCommittedBytes = 0u;
    m_stats = ClusterRayTracingStats{};
}

ClusterRayTracingStats ClusterRayTracing::getStats() const noexcept
{
    ClusterRayTracingStats stats = m_stats;
    stats.readyMeshCount = static_cast<UInt32>(m_ready.size());
    stats.residentPrimitives = 0u;
    stats.blasBytes = 0u;
    for (auto it = m_ready.begin(); it != m_ready.end(); ++it)
    {
        stats.residentPrimitives += it->second.triangleCount;
        stats.blasBytes += it->second.blas.isValid() ? it->second.blas->getSizeInBytes() : 0u;
        if (it->second.blasData.isValid())
        {
            stats.blasBytes += it->second.blasData->getSize() + it->second.clasData->getSize();
            ++stats.clusterOpsMeshCount;
        }
    }
    return stats;
}

void ClusterRayTracing::retire(ClusterRayTracingMeshBlas&& entry) noexcept
{
    RetiredBlas retired{};
    retired.entry = std::move(entry);
    retired.freeFrame = m_frameIndex + rdg::kMaxFramesInFlight + 1u;
    m_retired.pushBack(std::move(retired));
}

void ClusterRayTracing::freeNow(ClusterRayTracingMeshBlas& entry) noexcept
{
    if (m_pool != nullptr)
    {
        m_pool->freeRange(GeometryArena::Index32, entry.indexRange);
    }
    entry.indexRange = memory::OffsetAllocation{};
    entry.blas.reset();
    entry.clasData.reset();
    entry.blasData.reset();
    entry.deviceAddress = 0u;
}

bool ClusterRayTracing::createClusterStorage(
    rhi::DynamicRHI& rhi, const ClusterRayTracingCut& cut, PendingBuild& build
) noexcept
{
    const UInt32 clusterCount = static_cast<UInt32>(cut.clusters.size());
    const UInt32 sectionCount = static_cast<UInt32>(cut.sectionTriangleCount.size());
    if (clusterCount == 0u || sectionCount == 0u)
    {
        return false;
    }

    // One implicit-placement operation packs the mesh's CLAS into `clasData`.
    rhi::resource::RayTracingClusterOperationInitializer& clasInit = build.clasInit;
    clasInit.type = rhi::resource::RayTracingClusterOperationType::BuildTriangleClusters;
    clasInit.mode = rhi::resource::RayTracingClusterOperationMode::ImplicitDestinations;
    clasInit.buildFlags = rhi::resource::RayTracingBuildFlags::FastBuild;
    clasInit.maxResultCount = clusterCount;
    clasInit.maxGeometryIndex = sectionCount - 1u;
    clasInit.maxTrianglesPerCluster = rendercore::kMaxMeshletTriangles;
    clasInit.maxVerticesPerCluster = rendercore::kMaxMeshletVertices;
    clasInit.maxTotalTriangleCount = cut.triangleCount;
    clasInit.maxTotalVertexCount = clusterCount * rendercore::kMaxMeshletVertices;

    // One explicit-placement operation builds the BLAS where the CPU wants it, so the TLAS knows its address now.
    rhi::resource::RayTracingClusterOperationInitializer& blasInit = build.blasInit;
    blasInit.type = rhi::resource::RayTracingClusterOperationType::BuildClustersBottomLevel;
    blasInit.mode = rhi::resource::RayTracingClusterOperationMode::ExplicitDestinations;
    blasInit.buildFlags = rhi::resource::RayTracingBuildFlags::FastBuild;
    blasInit.maxResultCount = 1u;
    blasInit.maxClustersPerBlas = clusterCount;
    blasInit.maxTotalClusterCount = clusterCount;

    const rhi::resource::RayTracingClusterOperationSize clasSize = rhi.calcRayTracingClusterOperationSize(clasInit);
    const rhi::resource::RayTracingClusterOperationSize blasSize = rhi.calcRayTracingClusterOperationSize(blasInit);
    if (clasSize.resultMaxSizeInBytes == 0u || blasSize.resultMaxSizeInBytes == 0u)
    {
        return false;
    }
    build.entry.clasData = createClusterStorageBuffer("ClusterRayTracing.CLAS", clasSize.resultMaxSizeInBytes);
    build.entry.blasData = createClusterStorageBuffer("ClusterRayTracing.ClusterBLAS", blasSize.resultMaxSizeInBytes);
    if (!build.entry.clasData.isValid() || !build.entry.blasData.isValid())
    {
        return false;
    }
    const UInt64 address = build.entry.blasData->getDeviceAddress();
    const UInt64 clasAddress = build.entry.clasData->getDeviceAddress();
    const UInt64 alignment = rhi::getRHIGlobals().rayTracing.clusterDataAlignment;
    if (address == 0u || clasAddress == 0u ||
        (alignment != 0u && (address % alignment != 0u || clasAddress % alignment != 0u)))
    {
        return false;
    }
    build.entry.deviceAddress = address;
    build.scratchBytes = gp::math::max(clasSize.scratchSizeInBytes, blasSize.scratchSizeInBytes);
    return true;
}

bool ClusterRayTracing::ensureBuffers(const UInt64 scratchBytes, const UInt64 workBytes) noexcept
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    if (workBytes != 0u && (!m_workBuffer.isValid() || m_workBuffer->getSize() < workBytes))
    {
        const UInt64 size =
            gp::math::max<UInt64>(workBytes, m_workBuffer.isValid() ? m_workBuffer->getSize() * 2u : 0u);
        m_workBuffer = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::createByteAddress("ClusterRayTracing.Work", static_cast<UInt32>(size), 4u)
                .addUsage(
                    rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::UnorderedAccess |
                    rhi::resource::BufferUsageFlags::ShaderDeviceAddress
                )
                .setInitialState(rhi::sync::ResourceAccess::UAVCompute)
        );
        if (!m_workBuffer.isValid())
        {
            return false;
        }
    }
    if (!m_scratchBuffer.isValid() || m_scratchBuffer->getSize() < scratchBytes)
    {
        const UInt64 size =
            gp::math::max<UInt64>(scratchBytes, m_scratchBuffer.isValid() ? m_scratchBuffer->getSize() * 2u : 0u);
        rhi::resource::BufferCreateDesc desc = rhi::resource::BufferCreateDesc::create(
            "ClusterRayTracing.Scratch",
            static_cast<UInt32>(size),
            0u,
            rhi::resource::BufferUsageFlags::RayTracingScratch | rhi::resource::BufferUsageFlags::ShaderDeviceAddress
        );
        desc.initialState = rhi::sync::ResourceAccess::UAVCompute;
        m_scratchBuffer = cmdList.createBuffer(desc);
    }
    if (!m_auxBuffer.isValid() && m_pool != nullptr)
    {
        const rhi::resource::Buffer* const indices = m_pool->getBuffer(GeometryArena::Index32);
        const UInt64 indexCount = (indices != nullptr) ? indices->getSize() / 4u : 0u;
        const UInt32 auxBytes =
            static_cast<UInt32>((rendercore::getClusterRayTracingAuxSlot(static_cast<UInt32>(indexCount)) + 1u) * 4u);
        const rhi::resource::BufferUsageFlags reserved = rdg::isReservedBufferSupported()
                                                             ? rhi::resource::BufferUsageFlags::ReservedResource
                                                             : rhi::resource::BufferUsageFlags::None;
        m_auxBuffer = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::createByteAddress("ClusterRayTracing.Aux", auxBytes, 4u)
                .addUsage(
                    rhi::resource::BufferUsageFlags::Static | rhi::resource::BufferUsageFlags::ShaderResource |
                    rhi::resource::BufferUsageFlags::UnorderedAccess | reserved
                )
                .setInitialState(kAuxRestAccess)
        );
        m_auxCommittedBytes = (reserved == rhi::resource::BufferUsageFlags::None) ? auxBytes : 0u;
    }
    return m_scratchBuffer.isValid() && m_auxBuffer.isValid();
}

}   // namespace gp::renderer
