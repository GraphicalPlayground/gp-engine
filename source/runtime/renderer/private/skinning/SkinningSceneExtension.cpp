// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "skinning/SkinningSceneExtension.hpp"
#include "builder/RDGBuilder.hpp"
#include "builder/RDGPassBuilder.hpp"
#include "commands/CommandList.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "device/DynamicRHI.hpp"
#include "device/RHIGlobals.hpp"
#include "dispatch/RDGComputePass.hpp"
#include "memory/Memory.hpp"
#include "RDGBase.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GeometryPool.hpp"
#include "resources/GpuResourceManager.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "scene/GpuMatrixPacking.hpp"
#include "scene/RenderScene.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "views/ViewDesc.hpp"

namespace gp::renderer
{

namespace
{

/// @brief `r.Skinning.Enable`: skin `Skinned` instances on the GPU.
gp::console::AutoConsoleVariable<gp::Int32> g_cvarSkinningEnable(
    "r.Skinning.Enable", 1, "Skin animated meshes on the GPU (0 = draw every skinned mesh in its bind pose)."
);

/// @brief `r.Skinning.AnimationMinScreenSize`: screen size under which a skinned mesh keeps its bind pose.
gp::console::AutoConsoleVariable<gp::Float32> g_cvarSkinningMinScreenSize(
    "r.Skinning.AnimationMinScreenSize",
    0.0f,
    "Bounds radius over view half-height below which a skinned mesh draws its bind pose (0 = always animate)."
);

/// @brief `$Globals` of `SkinVertices.hlsl`.
struct SkinVerticesGlobals
{
    UInt32 skinningParams[4];   ///< x: job count.
};

/// @brief Shader parameters of `SkinVertices.hlsl`.
GP_BEGIN_SHADER_PARAMS(SkinVerticesParams)
GP_CONSTANTS(SkinVerticesGlobals, globals)
GP_SRV_BUFFER(gJobs)
GP_SRV_BUFFER(gBones)
GP_SRV_BUFFER(gSkin)
GP_UAV_BUFFER(gPositions)
GP_UAV_BUFFER(gTangentFrames)
GP_END_SHADER_PARAMS()

/// @brief Pass data of the job and bone upload.
struct SkinningUploadPassData
{
    rdg::RDGBufferHandle jobs{};                                                ///< Transient job buffer.
    rdg::RDGBufferHandle bones{};                                               ///< Transient bone buffer.
    const gp::Vector<rendercore::SkinningJobGpu>* jobRecords{ nullptr };        ///< Owner-held jobs.
    const gp::Vector<rendercore::PackedTransform3x4>* boneRecords{ nullptr };   ///< Owner-held bones.
};

/// @brief Pass data of the skinned BLAS builds.
struct SkinningBlasPassData
{
    rdg::RDGBufferHandle scratch{};                                                      ///< Imported scratch.
    const gp::Vector<rhi::resource::RayTracingGeometryBuildParams>* builds{ nullptr };   ///< Owner-held builds.
};

/// @brief Most jobs one dispatch may launch (one dispatch row per instance).
constexpr UInt32 kMaxJobsPerFrame = 65535u;

/// @brief Byte alignment kept between two builds in the shared scratch buffer.
constexpr UInt64 kScratchAlignment = 256u;

/// @brief Rounds `value` up to `kScratchAlignment`.
[[nodiscard]] constexpr UInt64 alignScratch(const UInt64 value) noexcept
{
    return (value + kScratchAlignment - 1u) & ~(kScratchAlignment - 1u);
}

/// @brief Writes `bytes` of `records` into a transient buffer through a CPU lock.
template <typename InRecordType>
void copyRecords(
    const rdg::RDGPassExecutionContext& ctx, const rdg::RDGBufferHandle handle, const gp::Vector<InRecordType>& records
) noexcept
{
    rhi::resource::Buffer* const buffer = ctx.resources.getBuffer(handle);
    const UInt32 byteCount = static_cast<UInt32>(records.size() * sizeof(InRecordType));
    void* const mapped = (buffer != nullptr && byteCount != 0u)
                             ? ctx.cmdList.lockBuffer(buffer, 0u, byteCount, rhi::resource::ResourceLockMode::WriteOnly)
                             : nullptr;
    if (mapped != nullptr)
    {
        gp::memory::copyMemory(mapped, records.data(), byteCount);
        ctx.cmdList.unlockBuffer(buffer);
    }
}

/// @brief Returns true when every stream skinning reads or writes is resident for a mesh.
[[nodiscard]] bool isSkinnable(const GpuMesh& mesh) noexcept
{
    const rendercore::MeshStreamTable& streams = mesh.geometry.streamTable;
    return mesh.ready && mesh.geometry.isValid() && !mesh.lods.isEmpty() && mesh.layout.vertexCount > 0u &&
           streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)] !=
               rendercore::kInvalidStreamOffset &&
           streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] !=
               rendercore::kInvalidStreamOffset &&
           streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Skin)] !=
               rendercore::kInvalidStreamOffset;
}

}   // namespace

SkinningSettings readSkinningSettings() noexcept
{
    SkinningSettings settings{};
    settings.isEnabled = g_cvarSkinningEnable.getValueOnAnyThread() != 0;
    settings.minScreenSize = gp::math::max(g_cvarSkinningMinScreenSize.getValueOnAnyThread(), 0.0f);
    return settings;
}

UInt32 selectRayTracingProxyLod(const GpuMesh& mesh) noexcept
{
    const UInt32 fallback = mesh.layout.rtFallbackLodIndex;
    const bool isDrawable =
        fallback < mesh.lods.size() && mesh.lods[fallback].indexCount >= 3u && mesh.lods[fallback].vertexCount > 0u;
    return isDrawable ? fallback : 0u;
}

void computeSkinnedBounds(
    const gp::ConstVectorView<rendercore::PackedTransform3x4> bones,
    const math::Vector3<Float32>& center,
    const math::Vector3<Float32>& extent,
    math::Vector3<Float32>& outCenter,
    math::Vector3<Float32>& outExtent
) noexcept
{
    if (bones.size() == 0u)
    {
        outCenter = center;
        outExtent = extent;
        return;
    }
    const Float32 c[3] = { center.x, center.y, center.z };
    const Float32 e[3] = { extent.x, extent.y, extent.z };
    Float32 lo[3] = { gp::NumericLimits<Float32>::max(),
                      gp::NumericLimits<Float32>::max(),
                      gp::NumericLimits<Float32>::max() };
    Float32 hi[3] = { -lo[0], -lo[1], -lo[2] };
    for (const rendercore::PackedTransform3x4& bone: bones)
    {
        for (UInt32 row = 0u; row < 3u; ++row)
        {
            const Float32* const m = bone.rows[row];
            const Float32 posed = m[0] * c[0] + m[1] * c[1] + m[2] * c[2] + m[3];
            const Float32 radius = gp::math::abs(m[0]) * e[0] + gp::math::abs(m[1]) * e[1] + gp::math::abs(m[2]) * e[2];
            lo[row] = gp::math::min(lo[row], posed - radius);
            hi[row] = gp::math::max(hi[row], posed + radius);
        }
    }
    outCenter = math::Vector3<Float32>{ 0.5f * (lo[0] + hi[0]), 0.5f * (lo[1] + hi[1]), 0.5f * (lo[2] + hi[2]) };
    outExtent = math::Vector3<Float32>{ 0.5f * (hi[0] - lo[0]), 0.5f * (hi[1] - lo[1]), 0.5f * (hi[2] - lo[2]) };
}

SkinningSceneExtension::SkinningSceneExtension() noexcept = default;

SkinningSceneExtension::~SkinningSceneExtension() noexcept
{
    release();
}

void SkinningSceneExtension::setGeometryPool(GeometryPool* const pool) noexcept
{
    if (pool != m_pool)
    {
        release();
        m_pool = pool;
    }
}

void SkinningSceneExtension::update(
    const RenderScene& scene,
    const GpuResourceManager& resources,
    const SkinningView& view,
    const SkinningSettings& settings
) noexcept
{
    ++m_frameIndex;
    m_wantsRayTracing = settings.wantsRayTracing;
    m_posed.clear();
    m_posedKeys.clear();
    m_jobs.clear();
    m_bones.clear();
    m_maxVertexCount = 0u;
    const UInt64 skinnedBytes = m_stats.skinnedBytes;
    m_stats = SkinningStats{};
    m_stats.skinnedBytes = skinnedBytes;

    const bool canSkin = m_pool != nullptr && &resources.getGeometryPool() == m_pool &&
                         m_pool->getBuffer(GeometryArena::Skin) != nullptr;
    const gp::ConstVectorView<RenderInstanceData> instances = scene.getInstanceData();
    const gp::ConstVectorView<RenderInstanceHandle> handles = scene.getInstanceHandles();
    const gp::ConstVectorView<math::Matrix3x4F> worlds = scene.getWorldFromLocal();
    // shortcut: scans every instance's flags each frame; keep a skinned index list in `RenderScene` past ~100k
    // instances.
    for (UInt32 i = 0u; i < scene.getInstanceCount(); ++i)
    {
        if ((instances[i].flags & RenderInstanceFlags::Skinned) == RenderInstanceFlags::None)
        {
            continue;
        }
        const gp::ConstVectorView<math::Matrix3x4F> palette = scene.getInstanceBones(i);
        const GpuMesh& mesh = resources.getMesh(instances[i].mesh);
        if (!canSkin || !settings.isEnabled || palette.size() == 0u || !isSkinnable(mesh) ||
            m_jobs.size() >= kMaxJobsPerFrame)
        {
            ++m_stats.refPoseInstances;
            continue;
        }

        const UInt32 firstBone = static_cast<UInt32>(m_bones.size());
        for (const math::Matrix3x4F& bone: palette)
        {
            m_bones.pushBack(rendercore::toPackedTransform(bone));
        }
        const gp::ConstVectorView<rendercore::PackedTransform3x4> packedPalette(
            m_bones.data() + firstBone, palette.size()
        );
        SkinnedInstance posed{};
        computeSkinnedBounds(
            packedPalette, mesh.layout.bounds.center, mesh.layout.bounds.extent, posed.localCenter, posed.localExtent
        );

        // A mesh too small on screen keeps its bind pose: the drawn bounds stay the mesh's, so nothing goes missing.
        if (settings.minScreenSize > 0.0f && view.tanHalfFov > 0.0f)
        {
            const math::Matrix3x4F& world = worlds[i];
            const math::Vector3<Float32> center = world.transformPoint(posed.localCenter);
            const math::Vector3<Float32> scale = world.getScale();
            const Float32 radius =
                gp::math::sqrt(
                    posed.localExtent.x * posed.localExtent.x + posed.localExtent.y * posed.localExtent.y +
                    posed.localExtent.z * posed.localExtent.z
                ) *
                gp::math::max(scale.x, gp::math::max(scale.y, scale.z));
            const Float32 dx = center.x - view.cameraPosition[0];
            const Float32 dy = center.y - view.cameraPosition[1];
            const Float32 dz = center.z - view.cameraPosition[2];
            const Float32 distance = gp::math::sqrt(dx * dx + dy * dy + dz * dz);
            if (distance > radius && radius < settings.minScreenSize * distance * view.tanHalfFov)
            {
                m_bones.resize(firstBone);
                ++m_stats.refPoseInstances;
                continue;
            }
        }

        const UInt64 key = handles[i].pack();
        Entry* const entry = acquireEntry(key, instances[i].mesh, mesh);
        if (entry == nullptr)
        {
            m_bones.resize(firstBone);
            ++m_stats.refPoseInstances;
            continue;
        }
        if (settings.wantsRayTracing && !entry->blas.isValid())
        {
            createBlas(*entry, mesh);
        }

        const rendercore::MeshStreamTable& streams = mesh.geometry.streamTable;
        rendercore::SkinningJobGpu job{};
        job.sourcePosition = streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)];
        job.sourceTangentFrame = streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)];
        job.sourceSkin = streams.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Skin)];
        job.targetPosition = entry->positions.offset;
        job.targetTangentFrame = entry->tangentFrames.offset;
        job.vertexCount = entry->vertexCount;
        job.firstBone = firstBone;
        job.flags = entry->wasPosedLastFrame ? 0u : rendercore::kSkinningJobFlagFirstFrame;
        m_jobs.pushBack(job);
        m_posedKeys.pushBack(key);
        entry->wasPosedLastFrame = true;
        entry->lastSeenFrame = m_frameIndex;

        posed.positionBase = entry->positions.offset;
        posed.tangentFrameBase = entry->tangentFrames.offset;
        posed.previousPoseOffset = entry->vertexCount;
        posed.blasAddress = (settings.wantsRayTracing && entry->isBlasBuilt) ? entry->blas->getDeviceAddress() : 0u;
        posed.blasLodIndex = entry->blasLodIndex;
        m_posed.emplace(i, posed);

        m_maxVertexCount = gp::math::max(m_maxVertexCount, entry->vertexCount);
        ++m_stats.posedInstances;
        m_stats.skinnedVertices += entry->vertexCount;
    }
    m_stats.bones = static_cast<UInt32>(m_bones.size());

    // An instance skinned again after a gap has a stale previous pose; one gone for good frees its copy.
    gp::Vector<UInt64> stale{};
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it)
    {
        if (it->second.lastSeenFrame != m_frameIndex)
        {
            it->second.wasPosedLastFrame = false;
            if (m_frameIndex - it->second.lastSeenFrame > rdg::kMaxFramesInFlight)
            {
                stale.pushBack(it->first);
            }
        }
    }
    for (const UInt64 key: stale)
    {
        if (Entry* const entry = m_entries.findPtr(key))
        {
            retire(std::move(*entry));
        }
        m_entries.erase(key);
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

const SkinnedInstance* SkinningSceneExtension::findInstance(const UInt32 instanceIndex) const noexcept
{
    return m_posed.isEmpty() ? nullptr : m_posed.findPtr(instanceIndex);
}

bool SkinningSceneExtension::hasPosedInstances() const noexcept
{
    return !m_posed.isEmpty();
}

bool SkinningSceneExtension::addPasses(
    rdg::RDGBuilder& builder,
    const rdg::RDGComputeShader& skinVertices,
    const rdg::RDGBufferHandle positions,
    const rdg::RDGBufferHandle tangentFrames
) noexcept
{
    rhi::resource::Buffer* const skin = (m_pool != nullptr) ? m_pool->getBuffer(GeometryArena::Skin) : nullptr;
    if (m_jobs.isEmpty() || !skinVertices.shader.isValid() || !positions.isValid() || !tangentFrames.isValid() ||
        skin == nullptr)
    {
        return false;
    }

    constexpr UInt32 kJobStride = static_cast<UInt32>(sizeof(rendercore::SkinningJobGpu));
    constexpr UInt32 kRowStride = 16u;
    const UInt32 jobCount = static_cast<UInt32>(m_jobs.size());
    const UInt32 rowCount = static_cast<UInt32>(m_bones.size()) * rendercore::kSkinningBoneRows;
    const rhi::resource::BufferUsageFlags structured = rhi::resource::BufferUsageFlags::Static |
                                                       rhi::resource::BufferUsageFlags::ShaderResource |
                                                       rhi::resource::BufferUsageFlags::StructuredBuffer;
    const rdg::RDGBufferHandle jobs = builder.createBuffer(
        "Skinning.Jobs",
        rhi::resource::BufferCreateDesc::create("Skinning.Jobs", jobCount * kJobStride, kJobStride, structured)
    );
    const rdg::RDGBufferHandle bones = builder.createBuffer(
        "Skinning.Bones",
        rhi::resource::BufferCreateDesc::create("Skinning.Bones", rowCount * kRowStride, kRowStride, structured)
    );
    const gp::Vector<rendercore::SkinningJobGpu>* const jobRecords = &m_jobs;
    const gp::Vector<rendercore::PackedTransform3x4>* const boneRecords = &m_bones;
    static_cast<void>(builder.addPass<SkinningUploadPassData>(
        "Skinning.Upload",
        rdg::RDGPassFlags::Copy,
        [jobs, bones, jobRecords, boneRecords](rdg::RDGPassBuilder& passBuilder, SkinningUploadPassData& passData)
            -> void
    {
        static_cast<void>(passBuilder.writeBuffer(jobs, rhi::sync::ResourceAccess::CopyDest));
        static_cast<void>(passBuilder.writeBuffer(bones, rhi::sync::ResourceAccess::CopyDest));
        passData.jobs = jobs;
        passData.bones = bones;
        passData.jobRecords = jobRecords;
        passData.boneRecords = boneRecords;
    },
        [](const rdg::RDGPassExecutionContext& ctx, const SkinningUploadPassData& passData) -> void
    {
        copyRecords(ctx, passData.jobs, *passData.jobRecords);
        copyRecords(ctx, passData.bones, *passData.boneRecords);
    }
    ));

    constexpr rhi::sync::ResourceAccess kSkinRestAccess = rhi::sync::ResourceAccess::SRVGraphicsNonPixel;
    const rdg::RDGBufferHandle skinArena =
        builder.importExternalBuffer("GeometryPool.Skin", skin, kSkinRestAccess, kSkinRestAccess);
    const rhi::view::ViewDesc rawSrv =
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    const rhi::view::ViewDesc rawUav =
        rhi::view::ViewDesc::createBufferUAV().setType(rhi::view::BufferViewType::Raw).asViewDesc();

    SkinVerticesParams params{};
    params.globals.skinningParams[0] = jobCount;
    params.gJobs = builder.createSRV(jobs, deferred::makeStructuredBufferSRVDesc(kJobStride, jobCount));
    params.gBones = builder.createSRV(bones, deferred::makeStructuredBufferSRVDesc(kRowStride, rowCount));
    params.gSkin = builder.createSRV(skinArena, rawSrv);
    params.gPositions = builder.createUAV(positions, rawUav);
    params.gTangentFrames = builder.createUAV(tangentFrames, rawUav);
    const UInt32 groupsX = (m_maxVertexCount + rendercore::kSkinningGroupSize - 1u) / rendercore::kSkinningGroupSize;
    static_cast<void>(rdg::addComputePass(
        builder,
        "SkinVertices",
        params,
        skinVertices,
        rdg::RDGGroupCount{ groupsX, jobCount, 1u },
        rdg::RDGPassFlags::NeverCull
    ));

    // Refit every posed BLAS over the copy just written; a new one builds from scratch first.
    m_blasBuilds.clear();
    gp::Vector<rdg::RDGAccelStructHandle> blasHandles{};
    UInt64 scratchBytes = 0u;
    for (const UInt64 key: m_posedKeys)
    {
        Entry* const entry = m_entries.findPtr(key);
        if (!m_wantsRayTracing || entry == nullptr || !entry->blas.isValid())
        {
            continue;
        }
        const bool isRefit = entry->isBlasBuilt;
        const rhi::resource::RayTracingAccelerationStructureSizeInfo sizes = entry->blas->getSizeInfo();
        scratchBytes += alignScratch(isRefit ? sizes.updateScratchSize : sizes.buildScratchSize);
        m_blasBuilds.pushBack(
            rhi::resource::RayTracingGeometryBuildParams{ entry->blas.get(),
                                                          isRefit ? rhi::resource::RayTracingBuildMode::Update
                                                                  : rhi::resource::RayTracingBuildMode::Build,
                                                          nullptr }
        );
        blasHandles.pushBack(builder.importExternalAccelStruct(
            "Skinning.BLAS",
            entry->blas.get(),
            isRefit ? rhi::sync::ResourceAccess::BVHRead : rhi::sync::ResourceAccess::BVHWrite,
            rhi::sync::ResourceAccess::BVHRead
        ));
        m_stats.blasBuilds += isRefit ? 0u : 1u;
        m_stats.blasRefits += isRefit ? 1u : 0u;
        entry->isBlasBuilt = true;
    }
    if (m_blasBuilds.isEmpty())
    {
        return true;
    }

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    scratchBytes += kScratchAlignment;
    if (!m_scratchBuffer.isValid() || m_scratchBuffer->getSize() < scratchBytes)
    {
        rhi::resource::BufferCreateDesc desc = rhi::resource::BufferCreateDesc::create(
            "Skinning.Scratch",
            static_cast<UInt32>(
                gp::math::max<UInt64>(scratchBytes, m_scratchBuffer.isValid() ? m_scratchBuffer->getSize() * 2u : 0u)
            ),
            0u,
            rhi::resource::BufferUsageFlags::RayTracingScratch | rhi::resource::BufferUsageFlags::ShaderDeviceAddress
        );
        desc.initialState = rhi::sync::ResourceAccess::UAVCompute;
        m_scratchBuffer = cmdList.createBuffer(desc);
    }
    const rdg::RDGBufferHandle scratch = builder.importExternalBuffer(
        "Skinning.Scratch",
        m_scratchBuffer.get(),
        rhi::sync::ResourceAccess::UAVCompute,
        rhi::sync::ResourceAccess::UAVCompute
    );
    const gp::Vector<rhi::resource::RayTracingGeometryBuildParams>* const builds = &m_blasBuilds;
    constexpr rhi::sync::ResourceAccess kBuildInput =
        rhi::sync::ResourceAccess::SRVCompute | rhi::sync::ResourceAccess::BVHRead;
    static_cast<void>(builder.addPass<SkinningBlasPassData>(
        "Skinning.BLAS",
        rdg::RDGPassFlags::RayTracing | rdg::RDGPassFlags::NeverCull,
        [positions, scratch, blasHandles, builds](rdg::RDGPassBuilder& passBuilder, SkinningBlasPassData& passData)
            -> void
    {
        static_cast<void>(passBuilder.readBuffer(positions, kBuildInput));
        static_cast<void>(passBuilder.writeBuffer(scratch, rhi::sync::ResourceAccess::BVHWrite));
        for (const rdg::RDGAccelStructHandle blas: blasHandles)
        {
            static_cast<void>(passBuilder.writeAccelerationStructure(blas));
        }
        passData.scratch = scratch;
        passData.builds = builds;
    },
        [](const rdg::RDGPassExecutionContext& ctx, const SkinningBlasPassData& passData) -> void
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
    return true;
}

gp::ConstVectorView<rendercore::SkinningJobGpu> SkinningSceneExtension::getJobs() const noexcept
{
    return gp::ConstVectorView<rendercore::SkinningJobGpu>(m_jobs.data(), m_jobs.size());
}

gp::ConstVectorView<rendercore::PackedTransform3x4> SkinningSceneExtension::getBones() const noexcept
{
    return gp::ConstVectorView<rendercore::PackedTransform3x4>(m_bones.data(), m_bones.size());
}

const SkinningStats& SkinningSceneExtension::getStats() const noexcept
{
    return m_stats;
}

void SkinningSceneExtension::release() noexcept
{
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it)
    {
        freeNow(it->second);
    }
    for (RetiredEntry& retired: m_retired)
    {
        freeNow(retired.entry);
    }
    m_entries.clear();
    m_retired.clear();
    m_posed.clear();
    m_posedKeys.clear();
    m_jobs.clear();
    m_bones.clear();
    m_blasBuilds.clear();
    m_scratchBuffer.reset();
    m_stats = SkinningStats{};
}

SkinningSceneExtension::Entry*
    SkinningSceneExtension::acquireEntry(const UInt64 key, const MeshHandle meshHandle, const GpuMesh& mesh) noexcept
{
    Entry* const existing = m_entries.findPtr(key);
    if (existing != nullptr && existing->mesh == meshHandle && existing->vertexCount == mesh.layout.vertexCount)
    {
        return existing;
    }
    if (existing != nullptr)
    {
        retire(std::move(*existing));
        m_entries.erase(key);
    }

    Entry entry{};
    entry.mesh = meshHandle;
    entry.vertexCount = mesh.layout.vertexCount;
    entry.positions = m_pool->allocateRange(GeometryArena::Position, 2u * entry.vertexCount);
    entry.tangentFrames = m_pool->allocateRange(GeometryArena::TangentFrame, entry.vertexCount);
    if (!entry.positions.isValid() || !entry.tangentFrames.isValid())
    {
        freeNow(entry);
        return nullptr;
    }
    m_stats.skinnedBytes += static_cast<UInt64>(entry.vertexCount) *
                            (2u * sizeof(rendercore::VertexPosition) + sizeof(rendercore::VertexTangentFrame));
    m_entries.emplace(key, std::move(entry));
    return m_entries.findPtr(key);
}

void SkinningSceneExtension::createBlas(Entry& entry, const GpuMesh& mesh) noexcept
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    const bool useIndex16 = mesh.layout.indexFormat == rendercore::IndexFormat::UInt16;
    rhi::resource::Buffer* const indexBuffer =
        m_pool->getBuffer(useIndex16 ? GeometryArena::Index16 : GeometryArena::Index32);
    if (rhi == nullptr || !rhi::getRHIGlobals().rayTracing.supported || indexBuffer == nullptr)
    {
        return;
    }

    // Same segments as the mesh's proxy BLAS (`RayTracingSceneManager::ensureMeshBlas`) over the posed copy, so the hit
    // records the GPU Scene packs for the proxy LOD read the matching vertices.
    const UInt32 lodIndex = selectRayTracingProxyLod(mesh);
    const rendercore::MeshLod& lod = mesh.lods[lodIndex];
    const UInt32 indexStride = useIndex16 ? 2u : 4u;
    rhi::resource::RayTracingGeometryInitializer init{};
    init.debugName = gp::Name("Skinning.BLAS");
    init.buildFlags = rhi::resource::RayTracingBuildFlags::FastBuild | rhi::resource::RayTracingBuildFlags::AllowUpdate;
    for (UInt32 s = 0u; s < lod.sectionCount; ++s)
    {
        const rendercore::MeshSection& section = mesh.sections[lod.firstSection + s];
        rhi::resource::RayTracingGeometrySegment segment{};
        segment.vertexBuffer = m_pool->getBuffer(GeometryArena::Position);
        segment.vertexBufferOffset = static_cast<UInt64>(entry.positions.offset + lod.firstVertex) * 12u;
        segment.vertexStride = 12u;
        segment.vertexCount = lod.vertexCount;
        segment.vertexFormat = rhi::PixelFormat::R32G32B32_Float;
        segment.indexBuffer = indexBuffer;
        segment.indexBufferOffset =
            static_cast<UInt64>(mesh.geometry.streamTable.indexOffset + section.firstIndex) * indexStride;
        segment.indexStride = indexStride;
        segment.primitiveCount = section.indexCount / 3u;
        segment.flags = rhi::resource::RayTracingGeometryFlags::Opaque;
        init.segments.pushBack(segment);
    }
    if (lod.indexCount < 3u || init.segments.isEmpty())
    {
        return;
    }
    entry.blas = rhi->createRayTracingGeometry(init);
    entry.blasLodIndex = lodIndex;
    entry.isBlasBuilt = false;
}

void SkinningSceneExtension::retire(Entry&& entry) noexcept
{
    RetiredEntry retired{};
    retired.entry = std::move(entry);
    retired.freeFrame = m_frameIndex + rdg::kMaxFramesInFlight + 1u;
    m_retired.pushBack(std::move(retired));
}

void SkinningSceneExtension::freeNow(Entry& entry) noexcept
{
    if (m_pool != nullptr && entry.positions.isValid())
    {
        const UInt64 bytes = static_cast<UInt64>(entry.vertexCount) *
                             (2u * sizeof(rendercore::VertexPosition) + sizeof(rendercore::VertexTangentFrame));
        m_stats.skinnedBytes = (m_stats.skinnedBytes > bytes) ? (m_stats.skinnedBytes - bytes) : 0u;
    }
    if (m_pool != nullptr)
    {
        m_pool->freeRange(GeometryArena::Position, entry.positions);
        m_pool->freeRange(GeometryArena::TangentFrame, entry.tangentFrames);
    }
    entry.positions = memory::OffsetAllocation{};
    entry.tangentFrames = memory::OffsetAllocation{};
    entry.blas.reset();
    entry.isBlasBuilt = false;
}

}   // namespace gp::renderer
