// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

/// @file SceneUploadPasses.cpp
/// @brief Scene data entering the frame's graph: the GPU Scene imports, `SceneUpload` (dirty data + per-frame counter
///        reset), `SceneScatterUpload` (records into every GPU Scene buffer) and the `GeometryPool` imports.

#include "culling/SceneUploadPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "memory/Memory.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "transfer/RDGCopyPasses.hpp"

namespace gp::renderer::deferred
{

namespace
{

/// @brief Per-frame copy budget of the GPU Scene instance payload defrag, in KiB (`r.GpuScene.PayloadDefragBudgetKB`).
gp::console::AutoConsoleVariable<gp::Int32> g_cvarPayloadDefragBudgetKB(
    "r.GpuScene.PayloadDefragBudgetKB",
    256,
    "KiB of instance payload the GPU TLSF defrag may slide left per frame before SceneUpload (0 = off)."
);

/// @brief Threads per `SceneScatterUpload.hlsl` workgroup: one upload record each.
constexpr gp::UInt32 kSceneScatterGroupSize = 64u;

/// @brief `$Globals` of `SceneScatterUpload.hlsl`.
struct SceneScatterUploadGlobals
{
    gp::UInt32 scatterParams[4];   ///< x: record count, y: instance payload capacity in `float4`s.
};

/// @brief Shader parameters of `SceneScatterUpload.hlsl`; the slot targets follow `GpuSceneBuffer` order.
GP_BEGIN_SHADER_PARAMS(SceneScatterUploadParams)
GP_CONSTANTS(SceneScatterUploadGlobals, globals)
GP_SRV_BUFFER(gUploadRecords)
GP_SRV_BUFFER(gPayloadUpload)
GP_UAV_BUFFER(gInstanceBounds)
GP_UAV_BUFFER(gWorldFromLocal)
GP_UAV_BUFFER(gInstanceData)
GP_UAV_BUFFER(gInstancePayload)
GP_END_SHADER_PARAMS()

/// @brief Pass data of the GPU Scene + material table upload and per-frame counter reset.
struct SceneUploadPassData
{
    GpuScene* scene{ nullptr };
    GpuSceneUploadBuffers upload{};
    RDGBufferHandle materialTable{};
    RDGBufferHandle materialParameters{};
    RDGBufferHandle dagInstances{};
    RDGBufferHandle indirectCounts{};
    RDGBufferHandle pass1OccludedCount{};
    RDGBufferHandle hzbSpdCounter{};
    RDGBufferHandle clusterIndirectCounts{};
    RDGBufferHandle pass1OccludedClusterCount{};
    RDGBufferHandle clusterStats{};
    RDGBufferHandle swIndirectArgs{};
    SceneUploadCounts counts{};
    bool completesGrowCopy{ false };   ///< The frame's graph copies the pre-growth GPU Scene buffers.
};

/// @brief Maps the first `byteCount` bytes of a graph buffer write-only for the current pass.
/// @param[in] ctx Pass execution context.
/// @param[in] handle Buffer to map.
/// @param[in] byteCount Bytes to map.
/// @param[out] outBuffer Receives the resolved buffer (null when it does not exist).
/// @return The mapped pointer, or null when the buffer is missing or cannot be mapped.
[[nodiscard]] void* lockForWrite(
    const RDGPassExecutionContext& ctx,
    const RDGBufferHandle handle,
    const gp::UInt32 byteCount,
    gp::rhi::resource::Buffer*& outBuffer
) noexcept
{
    outBuffer = ctx.resources.getBuffer(handle);
    if (outBuffer == nullptr)
    {
        return nullptr;
    }
    return ctx.cmdList.lockBuffer(outBuffer, 0u, byteCount, gp::rhi::resource::ResourceLockMode::WriteOnly);
}

/// @brief Writes `byteCount` bytes from `source` (or zeros when null) at the start of a graph buffer.
/// @param[in] ctx Pass execution context.
/// @param[in] handle Buffer to write; a missing buffer is skipped.
/// @param[in] source Bytes to copy, or null to zero.
/// @param[in] byteCount Bytes to write.
void writeBufferPrefix(
    const RDGPassExecutionContext& ctx,
    const RDGBufferHandle handle,
    const void* const source,
    const gp::UInt32 byteCount
) noexcept
{
    gp::rhi::resource::Buffer* buffer = nullptr;
    void* const mapped = lockForWrite(ctx, handle, byteCount, buffer);
    if (mapped == nullptr)
    {
        return;
    }
    if (source != nullptr)
    {
        gp::memory::copyMemory(mapped, source, byteCount);
    }
    else
    {
        gp::memory::setMemory(mapped, 0, byteCount);
    }
    ctx.cmdList.unlockBuffer(buffer);
}

/// @brief Execute body of `SceneUpload`: counter resets first, then the dirty GPU Scene data.
/// @param[in] ctx Pass execution context.
/// @param[in] passData Buffers and counts recorded by the setup.
void executeSceneUpload(const RDGPassExecutionContext& ctx, const SceneUploadPassData& passData) noexcept
{
    constexpr gp::UInt32 kUIntBytes = static_cast<gp::UInt32>(sizeof(gp::UInt32));
    // Two VkDrawMeshTasksIndirectCommandEXT triples: `{ 0, 1, 1, 0, 1, 1 }`.
    constexpr gp::UInt32 kClusterCountsReset[kClusterCullCountSlotCount] = { 0u, 1u, 1u, 0u, 1u, 1u };

    writeBufferPrefix(ctx, passData.indirectCounts, nullptr, kIndirectCountSlotCount * kUIntBytes);
    writeBufferPrefix(ctx, passData.pass1OccludedCount, nullptr, kUIntBytes);
    writeBufferPrefix(ctx, passData.hzbSpdCounter, nullptr, kUIntBytes);
    writeBufferPrefix(ctx, passData.clusterIndirectCounts, kClusterCountsReset, sizeof(kClusterCountsReset));
    writeBufferPrefix(ctx, passData.pass1OccludedClusterCount, nullptr, kUIntBytes);
    writeBufferPrefix(ctx, passData.clusterStats, nullptr, kClusterCullStatsCounterCount * kUIntBytes);
    writeBufferPrefix(ctx, passData.swIndirectArgs, kSwClusterIndirectArgsReset, sizeof(kSwClusterIndirectArgsReset));

    gp::rhi::resource::Buffer* buffer = nullptr;
    if (passData.counts.recordCount > 0u)
    {
        void* const records = lockForWrite(
            ctx,
            passData.upload.records,
            passData.counts.recordCount * static_cast<gp::UInt32>(sizeof(GpuSceneUploadRecord)),
            buffer
        );
        gp::rhi::resource::Buffer* payloadBuffer = nullptr;
        void* const payload =
            (passData.counts.payloadSize > 0u)
                ? lockForWrite(
                      ctx,
                      passData.upload.payload,
                      passData.counts.payloadSize * static_cast<gp::UInt32>(sizeof(GpuSceneInstancePayloadElement)),
                      payloadBuffer
                  )
                : nullptr;
        if (records != nullptr)
        {
            passData.scene->writeUploadRecords(
                static_cast<GpuSceneUploadRecord*>(records), static_cast<GpuSceneInstancePayloadElement*>(payload)
            );
            ctx.cmdList.unlockBuffer(buffer);
        }
        if (payload != nullptr)
        {
            ctx.cmdList.unlockBuffer(payloadBuffer);
        }
    }
    if (passData.counts.materialCount > 0u && passData.scene->getMaterialParameterByteCount() > 0u)
    {
        void* const parameters =
            lockForWrite(ctx, passData.materialParameters, passData.scene->getMaterialParameterByteCount(), buffer);
        if (parameters != nullptr)
        {
            passData.scene->writeMaterialParameters(parameters);
            ctx.cmdList.unlockBuffer(buffer);
        }
    }
    if (passData.counts.materialCount > 0u)
    {
        void* const materials = lockForWrite(
            ctx,
            passData.materialTable,
            passData.counts.materialCount * static_cast<gp::UInt32>(sizeof(GpuMaterial)),
            buffer
        );
        if (materials != nullptr)
        {
            passData.scene->writeMaterialTable(static_cast<GpuMaterial*>(materials));
            ctx.cmdList.unlockBuffer(buffer);
        }
    }
    if (passData.counts.dagInstanceCount > 0u)
    {
        void* const dagRecords = lockForWrite(
            ctx,
            passData.dagInstances,
            passData.counts.dagInstanceCount * static_cast<gp::UInt32>(sizeof(rendercore::ClusterDagInstanceRecord)),
            buffer
        );
        if (dagRecords != nullptr)
        {
            passData.scene->writeDagInstances(static_cast<rendercore::ClusterDagInstanceRecord*>(dagRecords));
            ctx.cmdList.unlockBuffer(buffer);
        }
    }
    if (passData.completesGrowCopy)
    {
        passData.scene->completeGrowCopy();
    }
}

}   // namespace

GpuSceneUploadBuffers importGpuScene(gp::rdg::RDGBuilder& builder, GpuScene& gpuScene, CullingData& outCulling) noexcept
{
    const bool isNew = gpuScene.consumeIsNew();
    const bool isMaterialTableNew = gpuScene.consumeIsMaterialTableNew();
    const bool isMaterialParameterBufferNew = gpuScene.consumeIsMaterialParameterBufferNew();
    const bool isDagInstancesNew = gpuScene.consumeIsDagInstanceBufferNew();
    for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(GpuSceneBuffer::Count); ++i)
    {
        const GpuSceneBuffer buffer = static_cast<GpuSceneBuffer>(i);
        // Rest state = the state of the buffer's last reader: culling (compute) or the scene vertex stages.
        const ResourceAccess restAccess =
            (buffer == GpuSceneBuffer::Bounds) ? ResourceAccess::SRVCompute : ResourceAccess::SRVGraphicsNonPixel;
        outCulling.gpuScene[i] = builder.importExternalBuffer(
            GpuScene::getName(buffer),
            gpuScene.getBuffer(buffer),
            isNew ? ResourceAccess::Discard : restAccess,
            restAccess
        );
    }
    // Grow by copy: the live slots move from the pre-growth buffers on the GPU, ahead of this frame's scatter (the
    // copies are declared first, so the scatter's writes order after them).
    constexpr const char* kGrowSourceNames[static_cast<gp::UInt32>(GpuSceneBuffer::Count)] = {
        "GpuSceneGrowSource.Bounds",
        "GpuSceneGrowSource.WorldFromLocal",
        "GpuSceneGrowSource.InstanceData",
    };
    const gp::UInt32 growCopySlotCount = gpuScene.getPendingGrowCopySlotCount();
    for (gp::UInt32 i = 0u; growCopySlotCount > 0u && i < static_cast<gp::UInt32>(GpuSceneBuffer::Count); ++i)
    {
        const GpuSceneBuffer buffer = static_cast<GpuSceneBuffer>(i);
        const ResourceAccess restAccess =
            (buffer == GpuSceneBuffer::Bounds) ? ResourceAccess::SRVCompute : ResourceAccess::SRVGraphicsNonPixel;
        const RDGBufferHandle source = builder.importExternalBuffer(
            kGrowSourceNames[i], gpuScene.getGrowCopySource(buffer), restAccess, restAccess
        );
        const gp::UInt64 byteCount =
            static_cast<gp::UInt64>(growCopySlotCount) * static_cast<gp::UInt64>(GpuScene::getStride(buffer));
        static_cast<void>(gp::rdg::addCopyBufferPass(builder, source, 0u, outCulling.gpuScene[i], 0u, byteCount));
    }
    outCulling.materialTable = builder.importExternalBuffer(
        "GpuMaterialTable",
        gpuScene.getMaterialTableBuffer(),
        isMaterialTableNew ? ResourceAccess::Discard : ResourceAccess::SRVGraphicsPixel,
        ResourceAccess::SRVGraphicsPixel
    );
    outCulling.materialParameters = builder.importExternalBuffer(
        "GpuMaterialParameters",
        gpuScene.getMaterialParameterBuffer(),
        isMaterialParameterBufferNew ? ResourceAccess::Discard : ResourceAccess::SRVCompute,
        ResourceAccess::SRVCompute
    );
    outCulling.dagInstances = builder.importExternalBuffer(
        "GpuSceneDagInstances",
        gpuScene.getDagInstanceBuffer(),
        isDagInstancesNew ? ResourceAccess::Discard : ResourceAccess::SRVCompute,
        ResourceAccess::SRVCompute
    );
    // Read by the scene vertex stages (velocity) and the VisBuffer shading compute passes. Sparse backing commits the
    // used extent here; grow-by-copy backing adds its copy here, ahead of every reader and writer of this frame.
    outCulling.instancePayload = gpuScene.registerPayloadBuffer(builder);
    outCulling.instancePayloadCapacity = gpuScene.getPayloadCapacity();
    outCulling.gpuSceneFrame = gpuScene.getFrameIndex();

    GpuSceneUploadBuffers upload{};
    upload.records = builder.importExternalBuffer(
        "GpuSceneUpload",
        gpuScene.getUploadBuffer(),
        isNew ? ResourceAccess::Discard : ResourceAccess::SRVCompute,
        ResourceAccess::SRVCompute
    );
    // Rewritten whole by `SceneUpload` every frame, so the previous contents never matter.
    upload.payload = builder.importExternalBuffer(
        "GpuSceneInstancePayloadUpload",
        gpuScene.getPayloadUploadBuffer(),
        ResourceAccess::Discard,
        ResourceAccess::SRVCompute
    );
    upload.payloadCapacity = gpuScene.getPayloadUploadCapacity();
    return upload;
}

void addSceneUploadPass(
    gp::rdg::RDGBuilder& builder,
    GpuScene& gpuScene,
    const GpuSceneUploadBuffers& upload,
    const CullingData& culling,
    const SceneUploadCounts& counts
) noexcept
{
    SceneUploadPassData uploadData{};
    uploadData.scene = &gpuScene;
    uploadData.upload = upload;
    uploadData.materialTable = culling.materialTable;
    uploadData.materialParameters = culling.materialParameters;
    uploadData.dagInstances = culling.dagInstances;
    uploadData.indirectCounts = culling.indirectDrawCounts;
    uploadData.pass1OccludedCount = culling.pass1OccludedCount;
    uploadData.hzbSpdCounter = culling.hzbSpdCounter;
    uploadData.clusterIndirectCounts = culling.clusterIndirectCounts;
    uploadData.pass1OccludedClusterCount = culling.pass1OccludedClusterCount;
    uploadData.clusterStats = culling.clusterStats;
    uploadData.swIndirectArgs = culling.swIndirectArgs;
    uploadData.counts = counts;
    uploadData.completesGrowCopy = gpuScene.getPendingGrowCopySlotCount() > 0u;

    static_cast<void>(builder.addPass<SceneUploadPassData>(
        "SceneUpload",
        RDGPassFlags::Copy,
        [uploadData](RDGPassBuilder& passBuilder, SceneUploadPassData& passData) -> void
    {
        static_cast<void>(passBuilder.writeBuffer(uploadData.upload.records, ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(uploadData.upload.payload, ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(uploadData.materialTable, ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(uploadData.materialParameters, ResourceAccess::CopyDest));
        if (uploadData.dagInstances.isValid() && uploadData.counts.dagInstanceCount > 0u)
        {
            static_cast<void>(passBuilder.writeBuffer(uploadData.dagInstances, ResourceAccess::CopyDest));
        }
        static_cast<void>(passBuilder.writeBuffer(uploadData.indirectCounts, ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(uploadData.pass1OccludedCount, ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(uploadData.hzbSpdCounter, ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(uploadData.clusterIndirectCounts, ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(uploadData.pass1OccludedClusterCount, ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(uploadData.clusterStats, ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(uploadData.swIndirectArgs, ResourceAccess::CopyDest));
        passData = uploadData;
    },
        [](const RDGPassExecutionContext& ctx, const SceneUploadPassData& passData) -> void
    {
        executeSceneUpload(ctx, passData);
    }
    ));
}

void addSceneScatterUploadPass(
    gp::rdg::RDGBuilder& builder,
    const gp::rdg::RDGComputeShader& shader,
    const GpuSceneUploadBuffers& upload,
    const gp::UInt32 recordCount,
    const CullingData& culling
) noexcept
{
    constexpr gp::UInt32 kPayloadStride = static_cast<gp::UInt32>(sizeof(GpuSceneInstancePayloadElement));
    SceneScatterUploadParams scatter{};
    scatter.globals.scatterParams[0] = recordCount;
    scatter.globals.scatterParams[1] = culling.instancePayloadCapacity;
    scatter.gUploadRecords = builder.createSRV(
        upload.records,
        makeStructuredBufferSRVDesc(static_cast<gp::UInt32>(sizeof(GpuSceneUploadRecord)), culling.gpuSceneCapacity)
    );
    scatter.gPayloadUpload =
        builder.createSRV(upload.payload, makeStructuredBufferSRVDesc(kPayloadStride, upload.payloadCapacity));
    scatter.gInstancePayload = builder.createUAV(
        culling.instancePayload, makeStructuredBufferUAVDesc(kPayloadStride, culling.instancePayloadCapacity)
    );
    gp::rdg::RDGUAVHandle* const targets[] = { &scatter.gInstanceBounds,
                                               &scatter.gWorldFromLocal,
                                               &scatter.gInstanceData };
    static_assert(sizeof(targets) / sizeof(targets[0]) == static_cast<gp::UInt32>(GpuSceneBuffer::Count));
    for (gp::UInt32 i = 0u; i < static_cast<gp::UInt32>(GpuSceneBuffer::Count); ++i)
    {
        *targets[i] = builder.createUAV(
            culling.gpuScene[i],
            makeStructuredBufferUAVDesc(GpuScene::getStride(static_cast<GpuSceneBuffer>(i)), culling.gpuSceneCapacity)
        );
    }
    const gp::rdg::RDGGroupCount groups{ (recordCount > 0u) ? getGroupCount(recordCount, kSceneScatterGroupSize) : 0u,
                                         1u,
                                         1u };
    static_cast<void>(gp::rdg::addComputePass(builder, "SceneScatterUpload", scatter, shader, groups));
}

gp::UInt32 getPayloadDefragBudget() noexcept
{
    const gp::Int32 budgetKB = g_cvarPayloadDefragBudgetKB.getValueOnAnyThread();
    return (budgetKB > 0) ? static_cast<gp::UInt32>(budgetKB) * 1024u : 0u;
}

void importGeometryPool(gp::rdg::RDGBuilder& builder, const GeometryPool& pool, CullingData& outCulling) noexcept
{
    constexpr ResourceAccess kPoolRestAccess = ResourceAccess::SRVGraphicsNonPixel;
    const auto importArena =
        [&builder](const char* const name, gp::rhi::resource::Buffer* const buffer) -> RDGBufferHandle
    {
        return builder.importExternalBuffer(name, buffer, kPoolRestAccess, kPoolRestAccess);
    };

    gp::rhi::resource::Buffer* const positions = pool.getBuffer(GeometryArena::Position);
    gp::rhi::resource::Buffer* const tangentFrames = pool.getBuffer(GeometryArena::TangentFrame);
    gp::rhi::resource::Buffer* const uv0 = pool.getBuffer(GeometryArena::UV0);
    if (positions != nullptr && tangentFrames != nullptr && uv0 != nullptr)
    {
        outCulling.positions = importArena("GeometryPool.Position", positions);
        outCulling.tangentFrames = importArena("GeometryPool.TangentFrame", tangentFrames);
        outCulling.uv0 = importArena("GeometryPool.UV0", uv0);
    }

    gp::rhi::resource::Buffer* const meshlets = pool.getBuffer(GeometryArena::Meshlet);
    gp::rhi::resource::Buffer* const meshletBounds = pool.getBuffer(GeometryArena::MeshletBounds);
    gp::rhi::resource::Buffer* const meshletVertices = pool.getBuffer(GeometryArena::MeshletVertex);
    gp::rhi::resource::Buffer* const meshletTriangles = pool.getBuffer(GeometryArena::MeshletTriangle);
    if (meshlets != nullptr && meshletBounds != nullptr)
    {
        outCulling.meshlets = importArena("GeometryPool.Meshlet", meshlets);
        outCulling.meshletBounds = importArena("GeometryPool.MeshletBounds", meshletBounds);
        outCulling.meshletCapacity =
            static_cast<gp::UInt32>(meshlets->getSize() / GeometryPool::getArenaStride(GeometryArena::Meshlet));
    }
    if (meshletVertices != nullptr && meshletTriangles != nullptr)
    {
        outCulling.meshletVertices = importArena("GeometryPool.MeshletVertex", meshletVertices);
        outCulling.meshletTriangles = importArena("GeometryPool.MeshletTriangle", meshletTriangles);
    }

    gp::rhi::resource::Buffer* const clusterNodes = pool.getBuffer(GeometryArena::ClusterNode);
    gp::rhi::resource::Buffer* const clusterGroups = pool.getBuffer(GeometryArena::ClusterGroup);
    gp::rhi::resource::Buffer* const clusterSourceGroups = pool.getBuffer(GeometryArena::ClusterSourceGroup);
    gp::rhi::resource::Buffer* const clusterPageFixups = pool.getBuffer(GeometryArena::ClusterPageFixup);
    if (clusterNodes != nullptr && clusterGroups != nullptr && clusterSourceGroups != nullptr)
    {
        outCulling.clusterNodes = importArena("GeometryPool.ClusterNode", clusterNodes);
        outCulling.clusterGroups = importArena("GeometryPool.ClusterGroup", clusterGroups);
        outCulling.clusterSourceGroups = importArena("GeometryPool.ClusterSourceGroup", clusterSourceGroups);
        if (clusterPageFixups != nullptr)
        {
            outCulling.clusterPageFixups = importArena("GeometryPool.ClusterPageFixup", clusterPageFixups);
            outCulling.clusterPageFixupCapacity = outCulling.meshletCapacity;
        }
        outCulling.clusterNodeCapacity =
            static_cast<gp::UInt32>(clusterNodes->getSize() / GeometryPool::getArenaStride(GeometryArena::ClusterNode));
        outCulling.clusterGroupCapacity = static_cast<gp::UInt32>(
            clusterGroups->getSize() / GeometryPool::getArenaStride(GeometryArena::ClusterGroup)
        );
    }
}

}   // namespace gp::renderer::deferred
