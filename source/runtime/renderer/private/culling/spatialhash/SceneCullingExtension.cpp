// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "culling/spatialhash/SceneCullingExtension.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "console/ConsoleManager.hpp"   // IWYU pragma: keep
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Bitwise.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferDesc.hpp"   // IWYU pragma: keep
#include "resources/RDGResourceResolver.hpp"
#include "scene/GpuScene.hpp"
#include "scene/RenderScene.hpp"
#include "scene/RenderView.hpp"
#include "sync/SyncEnums.hpp"

namespace gp::renderer
{

namespace
{

/// @brief Enables or disables hierarchical spatial-hash scene culling (`r.Culling.SpatialHash`).
gp::console::AutoConsoleVariable<bool> g_cvarSpatialHashCulling(
    "r.Culling.SpatialHash",
    true,
    "Enable hierarchical spatial-hash culling for instances, cluster DAG, and VSM page queries (0 = off, 1 = on)."
);

constexpr gp::rhi::resource::BufferUsageFlags kSpatialHashBufferUsage =
    gp::rhi::resource::BufferUsageFlags::Static | gp::rhi::resource::BufferUsageFlags::ShaderResource |
    gp::rhi::resource::BufferUsageFlags::StructuredBuffer;

constexpr gp::rhi::resource::BufferUsageFlags kCandidateBufferUsage =
    gp::rhi::resource::BufferUsageFlags::ShaderResource | gp::rhi::resource::BufferUsageFlags::UnorderedAccess |
    gp::rhi::resource::BufferUsageFlags::StructuredBuffer;

/// @brief Pass data for uploading dirty spatial-hash buffers to the GPU.
struct SpatialHashUploadPassData
{
    const SpatialHashGpuSnapshot* snapshot{ nullptr };
    gp::rdg::RDGBufferHandle cellBlockBuffer{};
    gp::rdg::RDGBufferHandle cellHeaderBuffer{};
    gp::rdg::RDGBufferHandle cellItemChunkBuffer{};
    gp::rdg::RDGBufferHandle instanceIdListBuffer{};
    gp::rdg::RDGBufferHandle unhashedInstanceBuffer{};
};

/// @brief Copies `byteCount` bytes from `source` into `handle` via host-visible buffer lock.
void uploadStructuredBuffer(
    const gp::rdg::RDGPassExecutionContext& ctx,
    const gp::rdg::RDGBufferHandle handle,
    const void* const source,
    const UInt32 byteCount
) noexcept
{
    if (!handle.isValid() || source == nullptr || byteCount == 0u)
    {
        return;
    }
    gp::rhi::resource::Buffer* const buffer = ctx.resources.getBuffer(handle);
    if (buffer == nullptr)
    {
        return;
    }
    void* const mapped = ctx.cmdList.lockBuffer(buffer, 0u, byteCount, gp::rhi::resource::ResourceLockMode::WriteOnly);
    if (mapped == nullptr)
    {
        return;
    }
    gp::memory::copyMemory(mapped, source, byteCount);
    ctx.cmdList.unlockBuffer(buffer);
}

}   // namespace

bool isSpatialHashCullingEnabled() noexcept
{
    return g_cvarSpatialHashCulling.getValueOnRenderThread();
}

void setSpatialHashCullingEnabled(const bool enabled) noexcept
{
    static_cast<void>(g_cvarSpatialHashCulling.set(enabled, gp::console::ConsoleVarSetBy::Console));
    gp::console::ConsoleManager::get().syncRenderThreadValues();
}

SceneCullingExtension::SceneCullingExtension(const SpatialHashGridDesc& desc) noexcept
    : m_grid(desc)
{}

SceneCullingExtension::~SceneCullingExtension() noexcept
{
    release();
}

void SceneCullingExtension::setEnabled(const bool enabled) noexcept
{
    if (m_isEnabled == enabled)
    {
        return;
    }
    m_isEnabled = enabled;
    if (!m_isEnabled)
    {
        m_pendingGpuUpload = false;
    }
    else
    {
        m_hasInitialSync = false;
    }
    refreshStats();
}

bool SceneCullingExtension::isEnabled() const noexcept
{
    return m_isEnabled;
}

const SpatialHashGrid& SceneCullingExtension::getGrid() const noexcept
{
    return m_grid;
}

const SpatialHashStats& SceneCullingExtension::getStats() const noexcept
{
    return m_stats;
}

void SceneCullingExtension::recordQueryStats(
    const UInt32 blocksTested, const UInt32 blocksCulled, const UInt32 vsmPagesSkipped
) noexcept
{
    m_frameBlocksTested += blocksTested;
    m_frameBlocksCulled += blocksCulled;
    m_frameVsmPagesSkipped += vsmPagesSkipped;
}

void SceneCullingExtension::onSceneUpdate(
    const RenderScene& scene, [[maybe_unused]] const GpuResourceManager& resources, const GpuScene& gpuScene
) noexcept
{
    m_frameBlocksTested = 0u;
    m_frameBlocksCulled = 0u;
    m_frameVsmPagesSkipped = 0u;

    if (!m_isEnabled)
    {
        m_lastIncrementalUpdates = 0u;
        refreshStats();
        return;
    }

    const UInt32 drawCount = gpuScene.getInstanceCount();
    const bool needsFullRebuild = !m_hasInitialSync || (m_lastSyncedScene != &scene) || (drawCount < m_lastDrawCount);

    if (needsFullRebuild)
    {
        rebuildFromGpuScene(gpuScene);
        m_lastSyncedScene = &scene;
        m_lastDrawCount = drawCount;
        m_hasInitialSync = true;
        m_lastIncrementalUpdates = drawCount;
        ++m_fullRebuildCount;
    }
    else
    {
        const gp::ConstVectorView<GpuSceneDirtyBoundsRecord> dirtyRecords = gpuScene.getDirtyBoundsRecords();
        m_lastIncrementalUpdates = static_cast<UInt32>(dirtyRecords.size());
        for (const GpuSceneDirtyBoundsRecord& rec: dirtyRecords)
        {
            // Only a slot past the draw range is gone: a live slot whose radius drops to 0 must reach the unhashed
            // fallback (InstanceCull never frustum-culls `radius <= 0`), or the spatial hash would drop it.
            if (rec.drawSlot >= drawCount)
            {
                m_grid.removeInstance(rec.drawSlot);
            }
            else
            {
                const bool isDynamic = (rec.flags & static_cast<UInt32>(RenderInstanceFlags::Dynamic)) != 0u;
                const math::Vector3F center{ rec.currBounds[0], rec.currBounds[1], rec.currBounds[2] };
                m_grid.upsertInstance(
                    rec.drawSlot,
                    center,
                    rec.currBounds[3],
                    isDynamic ? SpatialHashChunkKind::Dynamic : SpatialHashChunkKind::Static
                );
            }
        }
        // Catch any trailing newly appended slots if `dirtyRecords` did not cover them.
        if (drawCount > m_lastDrawCount)
        {
            for (UInt32 slot = m_lastDrawCount; slot < drawCount; ++slot)
            {
                const GpuSceneInstance& inst = gpuScene.getInstance(slot);
                const bool isDynamic =
                    (inst.instanceData.flags & static_cast<UInt32>(RenderInstanceFlags::Dynamic)) != 0u;
                const math::Vector3F center{ inst.bounds[0], inst.bounds[1], inst.bounds[2] };
                m_grid.upsertInstance(
                    slot,
                    center,
                    inst.bounds[3],
                    isDynamic ? SpatialHashChunkKind::Dynamic : SpatialHashChunkKind::Static
                );
            }
        }
        m_lastDrawCount = drawCount;
    }

    if (m_grid.isDirty())
    {
        m_grid.buildGpuSnapshot(m_gpuSnapshot);
        m_grid.clearDirty();
        m_pendingGpuUpload = true;
    }

    refreshStats();
}

void SceneCullingExtension::preRender(
    gp::rdg::RDGBuilder& builder, [[maybe_unused]] gp::ConstVectorView<RenderView> views
) noexcept
{
    SpatialHashFrameData& frameData = builder.getBlackboard().create<SpatialHashFrameData>();
    if (!m_isEnabled)
    {
        frameData.isEnabled = false;
        frameData.grid = nullptr;
        return;
    }

    const UInt32 blockCount = static_cast<UInt32>(m_gpuSnapshot.blocks.size());
    const UInt32 cellHeaderCount = static_cast<UInt32>(m_gpuSnapshot.cellHeaders.size());
    const UInt32 itemChunkCount = static_cast<UInt32>(m_gpuSnapshot.itemChunks.size());
    const UInt32 instanceIdCount = static_cast<UInt32>(m_gpuSnapshot.instanceIds.size());
    const UInt32 unhashedCount = static_cast<UInt32>(m_gpuSnapshot.unhashedInstances.size());

    const bool buffersReady = ensureStructuredBuffer(
                                  m_cellBlockBuffer,
                                  m_cellBlockCapacity,
                                  m_cellBlockIsNew,
                                  "SpatialHash.CellBlocks",
                                  static_cast<UInt32>(sizeof(rendercore::SpatialHashCellBlockGpu)),
                                  gp::math::max(blockCount, 1u)
                              ) &&
                              ensureStructuredBuffer(
                                  m_cellHeaderBuffer,
                                  m_cellHeaderCapacity,
                                  m_cellHeaderIsNew,
                                  "SpatialHash.CellHeaders",
                                  static_cast<UInt32>(sizeof(rendercore::SpatialHashCellHeaderGpu)),
                                  gp::math::max(cellHeaderCount, 1u)
                              ) &&
                              ensureStructuredBuffer(
                                  m_cellItemChunkBuffer,
                                  m_cellItemChunkCapacity,
                                  m_cellItemChunkIsNew,
                                  "SpatialHash.CellItemChunks",
                                  static_cast<UInt32>(sizeof(rendercore::SpatialHashItemChunkGpu)),
                                  gp::math::max(itemChunkCount, 1u)
                              ) &&
                              ensureStructuredBuffer(
                                  m_instanceIdListBuffer,
                                  m_instanceIdCapacity,
                                  m_instanceIdIsNew,
                                  "SpatialHash.InstanceIdList",
                                  static_cast<UInt32>(sizeof(UInt32)),
                                  gp::math::max(instanceIdCount, 1u)
                              ) &&
                              ensureStructuredBuffer(
                                  m_unhashedInstanceBuffer,
                                  m_unhashedCapacity,
                                  m_unhashedIsNew,
                                  "SpatialHash.UnhashedInstances",
                                  static_cast<UInt32>(sizeof(UInt32)),
                                  gp::math::max(unhashedCount, 1u)
                              );

    if (!buffersReady)
    {
        frameData.isEnabled = false;
        frameData.grid = &m_grid;
        return;
    }

    const gp::rhi::sync::ResourceAccess blockInitial =
        m_cellBlockIsNew ? gp::rhi::sync::ResourceAccess::Discard : gp::rhi::sync::ResourceAccess::SRVCompute;
    const gp::rhi::sync::ResourceAccess headerInitial =
        m_cellHeaderIsNew ? gp::rhi::sync::ResourceAccess::Discard : gp::rhi::sync::ResourceAccess::SRVCompute;
    const gp::rhi::sync::ResourceAccess chunkInitial =
        m_cellItemChunkIsNew ? gp::rhi::sync::ResourceAccess::Discard : gp::rhi::sync::ResourceAccess::SRVCompute;
    const gp::rhi::sync::ResourceAccess idInitial =
        m_instanceIdIsNew ? gp::rhi::sync::ResourceAccess::Discard : gp::rhi::sync::ResourceAccess::SRVCompute;
    const gp::rhi::sync::ResourceAccess unhashedInitial =
        m_unhashedIsNew ? gp::rhi::sync::ResourceAccess::Discard : gp::rhi::sync::ResourceAccess::SRVCompute;

    const bool forceUpload = m_pendingGpuUpload || m_cellBlockIsNew || m_cellHeaderIsNew || m_cellItemChunkIsNew ||
                             m_instanceIdIsNew || m_unhashedIsNew;

    m_cellBlockIsNew = false;
    m_cellHeaderIsNew = false;
    m_cellItemChunkIsNew = false;
    m_instanceIdIsNew = false;
    m_unhashedIsNew = false;

    frameData.cellBlockBuffer = builder.importExternalBuffer(
        "SpatialHash.CellBlocks", m_cellBlockBuffer.get(), blockInitial, gp::rhi::sync::ResourceAccess::SRVCompute
    );
    frameData.cellHeaderBuffer = builder.importExternalBuffer(
        "SpatialHash.CellHeaders", m_cellHeaderBuffer.get(), headerInitial, gp::rhi::sync::ResourceAccess::SRVCompute
    );
    frameData.cellItemChunkBuffer = builder.importExternalBuffer(
        "SpatialHash.CellItemChunks",
        m_cellItemChunkBuffer.get(),
        chunkInitial,
        gp::rhi::sync::ResourceAccess::SRVCompute
    );
    frameData.instanceIdListBuffer = builder.importExternalBuffer(
        "SpatialHash.InstanceIdList", m_instanceIdListBuffer.get(), idInitial, gp::rhi::sync::ResourceAccess::SRVCompute
    );
    frameData.unhashedInstanceBuffer = builder.importExternalBuffer(
        "SpatialHash.UnhashedInstances",
        m_unhashedInstanceBuffer.get(),
        unhashedInitial,
        gp::rhi::sync::ResourceAccess::SRVCompute
    );

    const UInt32 candidateCap = gp::math::max(instanceIdCount + unhashedCount, 1u);
    frameData.candidateInstances = builder.createBuffer(
        "SpatialHash.CandidateInstances",
        gp::rhi::resource::BufferCreateDesc::create(
            "SpatialHash.CandidateInstances",
            candidateCap * static_cast<UInt32>(sizeof(UInt32)),
            static_cast<UInt32>(sizeof(UInt32)),
            kCandidateBufferUsage
        )
    );
    frameData.candidateCount = builder.createBuffer(
        "SpatialHash.CandidateCount",
        gp::rhi::resource::BufferCreateDesc::create(
            "SpatialHash.CandidateCount",
            static_cast<UInt32>(sizeof(UInt32)),
            static_cast<UInt32>(sizeof(UInt32)),
            kCandidateBufferUsage
        )
    );

    const UInt32 candidateMaskWords = gp::math::max((m_lastDrawCount + 31u) / 32u, 1u);
    frameData.candidateMask = builder.createBuffer(
        "SpatialHash.CandidateMask",
        gp::rhi::resource::BufferCreateDesc::create(
            "SpatialHash.CandidateMask",
            candidateMaskWords * static_cast<UInt32>(sizeof(UInt32)),
            static_cast<UInt32>(sizeof(UInt32)),
            kCandidateBufferUsage
        )
    );

    frameData.blockCount = blockCount;
    frameData.cellHeaderCount = cellHeaderCount;
    frameData.itemChunkCount = itemChunkCount;
    frameData.instanceIdCount = instanceIdCount;
    frameData.unhashedInstanceCount = unhashedCount;
    frameData.candidateCapacity = candidateCap;
    frameData.candidateMaskWordCount = candidateMaskWords;
    frameData.isEnabled = true;
    frameData.grid = &m_grid;

    if (forceUpload)
    {
        const SpatialHashGpuSnapshot* const snapshotPtr = &m_gpuSnapshot;
        static_cast<void>(builder.addPass<SpatialHashUploadPassData>(
            "SpatialHashUpload",
            // Persistent buffers outlive the frame: a frame without a hash reader (cluster DAG path) would otherwise
            // cull the upload after `m_pendingGpuUpload` is cleared, leaving the GPU grid stale forever.
            gp::rdg::RDGPassFlags::Copy | gp::rdg::RDGPassFlags::NeverCull,
            [&frameData, snapshotPtr](gp::rdg::RDGPassBuilder& passBuilder, SpatialHashUploadPassData& passData) -> void
        {
            passData.snapshot = snapshotPtr;
            passData.cellBlockBuffer = frameData.cellBlockBuffer;
            passData.cellHeaderBuffer = frameData.cellHeaderBuffer;
            passData.cellItemChunkBuffer = frameData.cellItemChunkBuffer;
            passData.instanceIdListBuffer = frameData.instanceIdListBuffer;
            passData.unhashedInstanceBuffer = frameData.unhashedInstanceBuffer;

            static_cast<void>(
                passBuilder.writeBuffer(frameData.cellBlockBuffer, gp::rhi::sync::ResourceAccess::CopyDest)
            );
            static_cast<void>(
                passBuilder.writeBuffer(frameData.cellHeaderBuffer, gp::rhi::sync::ResourceAccess::CopyDest)
            );
            static_cast<void>(
                passBuilder.writeBuffer(frameData.cellItemChunkBuffer, gp::rhi::sync::ResourceAccess::CopyDest)
            );
            static_cast<void>(
                passBuilder.writeBuffer(frameData.instanceIdListBuffer, gp::rhi::sync::ResourceAccess::CopyDest)
            );
            static_cast<void>(
                passBuilder.writeBuffer(frameData.unhashedInstanceBuffer, gp::rhi::sync::ResourceAccess::CopyDest)
            );
        },
            [](const gp::rdg::RDGPassExecutionContext& ctx, const SpatialHashUploadPassData& passData) -> void
        {
            const SpatialHashGpuSnapshot& snap = *passData.snapshot;
            uploadStructuredBuffer(
                ctx,
                passData.cellBlockBuffer,
                snap.blocks.data(),
                static_cast<UInt32>(snap.blocks.size() * sizeof(rendercore::SpatialHashCellBlockGpu))
            );
            uploadStructuredBuffer(
                ctx,
                passData.cellHeaderBuffer,
                snap.cellHeaders.data(),
                static_cast<UInt32>(snap.cellHeaders.size() * sizeof(rendercore::SpatialHashCellHeaderGpu))
            );
            uploadStructuredBuffer(
                ctx,
                passData.cellItemChunkBuffer,
                snap.itemChunks.data(),
                static_cast<UInt32>(snap.itemChunks.size() * sizeof(rendercore::SpatialHashItemChunkGpu))
            );
            uploadStructuredBuffer(
                ctx,
                passData.instanceIdListBuffer,
                snap.instanceIds.data(),
                static_cast<UInt32>(snap.instanceIds.size() * sizeof(UInt32))
            );
            uploadStructuredBuffer(
                ctx,
                passData.unhashedInstanceBuffer,
                snap.unhashedInstances.data(),
                static_cast<UInt32>(snap.unhashedInstances.size() * sizeof(UInt32))
            );
        }
        ));
        m_pendingGpuUpload = false;
    }
}

void SceneCullingExtension::postRender([[maybe_unused]] gp::rdg::RDGBuilder& builder) noexcept
{
    refreshStats();
}

void SceneCullingExtension::release() noexcept
{
    m_cellBlockBuffer.reset();
    m_cellHeaderBuffer.reset();
    m_cellItemChunkBuffer.reset();
    m_instanceIdListBuffer.reset();
    m_unhashedInstanceBuffer.reset();
    m_cellBlockCapacity = 0u;
    m_cellHeaderCapacity = 0u;
    m_cellItemChunkCapacity = 0u;
    m_instanceIdCapacity = 0u;
    m_unhashedCapacity = 0u;
    m_cellBlockIsNew = false;
    m_cellHeaderIsNew = false;
    m_cellItemChunkIsNew = false;
    m_instanceIdIsNew = false;
    m_unhashedIsNew = false;

    m_grid.clear();
    m_gpuSnapshot = SpatialHashGpuSnapshot{};
    m_lastSyncedScene = nullptr;
    m_lastDrawCount = 0u;
    m_hasInitialSync = false;
    m_pendingGpuUpload = false;
    refreshStats();
}

void SceneCullingExtension::rebuildFromGpuScene(const GpuScene& gpuScene) noexcept
{
    m_grid.clear();
    const UInt32 drawCount = gpuScene.getInstanceCount();
    for (UInt32 slot = 0u; slot < drawCount; ++slot)
    {
        const GpuSceneInstance& inst = gpuScene.getInstance(slot);
        const bool isDynamic = (inst.instanceData.flags & static_cast<UInt32>(RenderInstanceFlags::Dynamic)) != 0u;
        const math::Vector3F center{ inst.bounds[0], inst.bounds[1], inst.bounds[2] };
        m_grid.upsertInstance(
            slot, center, inst.bounds[3], isDynamic ? SpatialHashChunkKind::Dynamic : SpatialHashChunkKind::Static
        );
    }
}

bool SceneCullingExtension::ensureStructuredBuffer(
    gp::rhi::resource::BufferRef& buffer,
    UInt32& capacity,
    bool& isNew,
    const char* const debugName,
    const UInt32 stride,
    const UInt32 requiredCount
) noexcept
{
    if (buffer.isValid() && capacity >= requiredCount)
    {
        return true;
    }

    const UInt32 nextCapacity = gp::math::max(gp::math::nextPowerOfTwo(requiredCount), 16u);
    const gp::rhi::resource::BufferCreateDesc desc =
        gp::rhi::resource::BufferCreateDesc::create(debugName, nextCapacity * stride, stride, kSpatialHashBufferUsage);
    gp::rhi::resource::BufferRef created = gp::rhi::command::getImmediateCommandList().createBuffer(desc);
    if (!created.isValid())
    {
        return false;
    }

    buffer = std::move(created);
    capacity = nextCapacity;
    isNew = true;
    return true;
}

void SceneCullingExtension::refreshStats() noexcept
{
    m_stats = m_grid.getStats();
    m_stats.isEnabled = m_isEnabled;
    m_stats.lastIncrementalUpdates = m_lastIncrementalUpdates;
    m_stats.lastFullRebuilds = m_fullRebuildCount;
    m_stats.lastQueryBlocksTested = m_frameBlocksTested;
    m_stats.lastQueryBlocksCulled = m_frameBlocksCulled;
    m_stats.lastQueryVsmPagesSkipped = m_frameVsmPagesSkipped;
}

}   // namespace gp::renderer
