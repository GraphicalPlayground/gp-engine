// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGBuilder.hpp"
#include "compiler/RDGBarrierSolver.hpp"
#include "compiler/RDGCompiler.hpp"
#include "concepts/Memory.hpp"
#include "diagnostics/Assert.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"        // IWYU pragma: keep
#include "resources/Buffer.hpp"
#include "resources/Texture.hpp"
#include "validation/RDGClobber.hpp"
#include <new>   // IWYU pragma: keep

namespace gp::rdg
{

namespace
{

/// @brief Initial node capacity allocated on the first registration of each resource kind.
constexpr gp::UInt32 kInitialNodeCapacity = 32u;

}   // namespace

RDGBuilder::~RDGBuilder() noexcept
{
    endGraph();
}

void RDGBuilder::beginGraph(gp::memory::IAllocator& frameArena, const gp::UInt64 frameIndex) noexcept
{
    GP_CHECKF(!isGraphActive(), "RDGBuilder::beginGraph() called without endGraph() for the previous graph.");
    endGraph();

    m_frameArena = &frameArena;
    m_frameIndex = frameIndex;
    m_graphEpoch = advanceRDGGraphEpoch(m_graphEpoch);
    m_blackboard.initialize(frameArena);
    // Scopes outlive `endGraph()`: execution breadcrumbs and snapshots read them until the next graph starts.
    m_eventScopes.reset();
}

void RDGBuilder::endGraph() noexcept
{
    if (!isGraphActive())
    {
        return;
    }

    GP_CHECKF(m_recordingPass == nullptr, "RDGBuilder::endGraph() called from inside a pass setup callback.");
    const RDGStageBInput stageBInput = makeStageBInput();
    releaseCompiledTransitions(stageBInput, m_compiledGraph);
    releasePhysicalViews(stageBInput);
    for (gp::UInt32 i = 0u; i < m_passes.count; ++i)
    {
        RDGPassNode& pass = m_passes.data[i];
        if (pass.destroyPayloadFn != nullptr)
        {
            pass.destroyPayloadFn(pass.payload);
            pass.destroyPayloadFn = nullptr;
        }
    }
    destroyNodes(m_passes);
    destroyNodes(m_pendingReads);
    destroyNodes(m_pendingWrites);
    m_recordingPass = nullptr;
    m_compiledGraph = {};
    m_executablePool = nullptr;
    destroyNodes(m_textures);
    destroyNodes(m_buffers);
    destroyNodes(m_accelStructs);
    destroyNodes(m_views);
    m_blackboard.reset();
    m_passObserver = nullptr;
    m_passObserverUserData = nullptr;
    m_frameArena = nullptr;
}

RDGTextureHandle RDGBuilder::createTexture(const gp::Name name, const rhi::resource::TextureDesc& desc) noexcept
{
    RDGTextureNode* const node = appendNode(m_textures);
    if (node == nullptr)
    {
        return RDGTextureHandle::invalid();
    }

    node->name = name;
    node->desc = desc;
    node->handle = RDGTextureHandle::make(m_textures.count - 1u, m_graphEpoch);
    node->lifetime = RDGResourceLifetime::Transient;
    const RDGTextureHandle handle = node->handle;
#if GP_ENABLE_RDG_VALIDATION
    // Inside a setup callback no pass can be added; those transients stay unclobbered.
    if (m_recordingPass == nullptr && isClobberResourcesEnabled())
    {
        static_cast<void>(addClobberPasses(*this, handle));
    }
#endif
    return handle;
}

RDGBufferHandle RDGBuilder::createBuffer(const gp::Name name, const rhi::resource::BufferDesc& desc) noexcept
{
    RDGBufferNode* const node = appendNode(m_buffers);
    if (node == nullptr)
    {
        return RDGBufferHandle::invalid();
    }

    node->name = name;
    node->desc = desc;
    node->handle = RDGBufferHandle::make(m_buffers.count - 1u, m_graphEpoch);
    node->lifetime = RDGResourceLifetime::Transient;
    const RDGBufferHandle handle = node->handle;
#if GP_ENABLE_RDG_VALIDATION
    if (m_recordingPass == nullptr && isClobberResourcesEnabled())
    {
        static_cast<void>(addClobberPasses(*this, handle));
    }
#endif
    return handle;
}

RDGTextureHandle RDGBuilder::importExternalTexture(
    const gp::Name name,
    rhi::resource::Texture* const texture,
    const rhi::sync::ResourceAccess initialAccess,
    const rhi::sync::ResourceAccess finalAccess
) noexcept
{
    GP_CHECKF(texture != nullptr, "RDGBuilder::importExternalTexture() received a null texture.");
    if (texture == nullptr)
    {
        return RDGTextureHandle::invalid();
    }

    RDGTextureNode* const node = appendNode(m_textures);
    if (node == nullptr)
    {
        return RDGTextureHandle::invalid();
    }

    node->name = name;
    node->desc = texture->getDesc();
    node->handle = RDGTextureHandle::make(m_textures.count - 1u, m_graphEpoch);
    node->lifetime = RDGResourceLifetime::External;
    node->physicalTexture = texture;
    node->initialAccess = initialAccess;
    node->finalAccess = finalAccess;
    return node->handle;
}

RDGBufferHandle RDGBuilder::importExternalBuffer(
    const gp::Name name,
    rhi::resource::Buffer* const buffer,
    const rhi::sync::ResourceAccess initialAccess,
    const rhi::sync::ResourceAccess finalAccess
) noexcept
{
    GP_CHECKF(buffer != nullptr, "RDGBuilder::importExternalBuffer() received a null buffer.");
    if (buffer == nullptr)
    {
        return RDGBufferHandle::invalid();
    }

    RDGBufferNode* const node = appendNode(m_buffers);
    if (node == nullptr)
    {
        return RDGBufferHandle::invalid();
    }

    node->name = name;
    node->desc = buffer->getDesc();
    node->handle = RDGBufferHandle::make(m_buffers.count - 1u, m_graphEpoch);
    node->lifetime = RDGResourceLifetime::External;
    node->physicalBuffer = buffer;
    node->initialAccess = initialAccess;
    node->finalAccess = finalAccess;
    return node->handle;
}

RDGAccelStructHandle RDGBuilder::importExternalAccelStruct(
    const gp::Name name,
    rhi::resource::RayTracingAccelerationStructure* const accelStruct,
    const rhi::sync::ResourceAccess initialAccess,
    const rhi::sync::ResourceAccess finalAccess
) noexcept
{
    GP_CHECKF(accelStruct != nullptr, "RDGBuilder::importExternalAccelStruct() received a null structure.");
    if (accelStruct == nullptr)
    {
        return RDGAccelStructHandle::invalid();
    }

    RDGAccelStructNode* const node = appendNode(m_accelStructs);
    if (node == nullptr)
    {
        return RDGAccelStructHandle::invalid();
    }

    node->name = name;
    node->handle = RDGAccelStructHandle::make(m_accelStructs.count - 1u, m_graphEpoch);
    node->lifetime = RDGResourceLifetime::External;
    node->physicalAccelStruct = accelStruct;
    node->initialAccess = initialAccess;
    node->finalAccess = finalAccess;
    return node->handle;
}

void RDGBuilder::queueTextureExtraction(
    const RDGTextureHandle texture,
    RDGPooledTextureHandle* const outPooledHandle,
    const rhi::sync::ResourceAccess finalAccess
) noexcept
{
    GP_CHECKF(outPooledHandle != nullptr, "RDGBuilder::queueTextureExtraction() received a null output handle.");
    if (outPooledHandle == nullptr || !isLiveHandle(texture, m_textures.count))
    {
        return;
    }

    RDGTextureNode& node = m_textures.data[texture.getIndex()];
    GP_CHECKF(
        node.lifetime != RDGResourceLifetime::External,
        "RDGBuilder::queueTextureExtraction() cannot extract external texture index=%u.",
        texture.getIndex()
    );
    if (node.lifetime == RDGResourceLifetime::External)
    {
        return;
    }

    node.lifetime = RDGResourceLifetime::Extracted;
    node.extractionTarget = outPooledHandle;
    node.finalAccess = finalAccess;
}

void RDGBuilder::queueBufferExtraction(
    const RDGBufferHandle buffer,
    RDGPooledBufferHandle* const outPooledHandle,
    const rhi::sync::ResourceAccess finalAccess
) noexcept
{
    GP_CHECKF(outPooledHandle != nullptr, "RDGBuilder::queueBufferExtraction() received a null output handle.");
    if (outPooledHandle == nullptr || !isLiveHandle(buffer, m_buffers.count))
    {
        return;
    }

    RDGBufferNode& node = m_buffers.data[buffer.getIndex()];
    GP_CHECKF(
        node.lifetime != RDGResourceLifetime::External,
        "RDGBuilder::queueBufferExtraction() cannot extract external buffer index=%u.",
        buffer.getIndex()
    );
    if (node.lifetime == RDGResourceLifetime::External)
    {
        return;
    }

    node.lifetime = RDGResourceLifetime::Extracted;
    node.extractionTarget = outPooledHandle;
    node.finalAccess = finalAccess;
}

RDGBufferNode* RDGBuilder::findReservedBufferNode(const RDGBufferHandle buffer) noexcept
{
    if (!isLiveHandle(buffer, m_buffers.count))
    {
        return nullptr;
    }
    RDGBufferNode& node = m_buffers.data[buffer.getIndex()];
    const bool isReserved =
        (node.desc.usage & rhi::resource::BufferUsageFlags::ReservedResource) != rhi::resource::BufferUsageFlags::None;
    GP_CHECKF(
        node.lifetime == RDGResourceLifetime::External && isReserved,
        "RDGBuilder::queueCommitReservedBuffer() needs an imported ReservedResource buffer (index=%u).",
        buffer.getIndex()
    );
    return (node.lifetime == RDGResourceLifetime::External && isReserved) ? &node : nullptr;
}

void RDGBuilder::queueCommitReservedBuffer(const RDGBufferHandle buffer, const gp::UInt64 commitSizeInBytes) noexcept
{
    RDGBufferNode* const node = findReservedBufferNode(buffer);
    if (node == nullptr)
    {
        return;
    }
    node->reservedCommitSize = commitSizeInBytes;
    node->reservedCommitFn = nullptr;
    node->reservedCommitUserData = nullptr;
    node->hasReservedCommit = true;
}

void RDGBuilder::queueCommitReservedBuffer(
    const RDGBufferHandle buffer, const RDGReservedCommitSizeFn sizeFn, void* const userData
) noexcept
{
    GP_CHECKF(sizeFn != nullptr, "RDGBuilder::queueCommitReservedBuffer() received a null size callback.");
    RDGBufferNode* const node = findReservedBufferNode(buffer);
    if (node == nullptr || sizeFn == nullptr)
    {
        return;
    }
    node->reservedCommitSize = 0u;
    node->reservedCommitFn = sizeFn;
    node->reservedCommitUserData = userData;
    node->hasReservedCommit = true;
}

RDGSRVHandle RDGBuilder::createSRV(const RDGTextureHandle texture, const rhi::view::ViewDesc& desc) noexcept
{
    if (!isLiveHandle(texture, m_textures.count))
    {
        return RDGSRVHandle::invalid();
    }
    const gp::UInt32 index = addView(RDGResourceKind::Texture, texture.getIndex(), desc, false);
    return index == RDGSRVHandle::kInvalidRaw ? RDGSRVHandle::invalid() : RDGSRVHandle::make(index, m_graphEpoch);
}

RDGSRVHandle RDGBuilder::createSRV(const RDGBufferHandle buffer, const rhi::view::ViewDesc& desc) noexcept
{
    if (!isLiveHandle(buffer, m_buffers.count))
    {
        return RDGSRVHandle::invalid();
    }
    const gp::UInt32 index = addView(RDGResourceKind::Buffer, buffer.getIndex(), desc, false);
    return index == RDGSRVHandle::kInvalidRaw ? RDGSRVHandle::invalid() : RDGSRVHandle::make(index, m_graphEpoch);
}

RDGUAVHandle RDGBuilder::createUAV(const RDGTextureHandle texture, const rhi::view::ViewDesc& desc) noexcept
{
    if (!isLiveHandle(texture, m_textures.count))
    {
        return RDGUAVHandle::invalid();
    }
    const gp::UInt32 index = addView(RDGResourceKind::Texture, texture.getIndex(), desc, true);
    return index == RDGUAVHandle::kInvalidRaw ? RDGUAVHandle::invalid() : RDGUAVHandle::make(index, m_graphEpoch);
}

RDGUAVHandle RDGBuilder::createUAV(const RDGBufferHandle buffer, const rhi::view::ViewDesc& desc) noexcept
{
    if (!isLiveHandle(buffer, m_buffers.count))
    {
        return RDGUAVHandle::invalid();
    }
    const gp::UInt32 index = addView(RDGResourceKind::Buffer, buffer.getIndex(), desc, true);
    return index == RDGUAVHandle::kInvalidRaw ? RDGUAVHandle::invalid() : RDGUAVHandle::make(index, m_graphEpoch);
}

const RDGTextureNode* RDGBuilder::getTextureNode(const RDGTextureHandle texture) const noexcept
{
    return isLiveHandle(texture, m_textures.count) ? &m_textures.data[texture.getIndex()] : nullptr;
}

RDGTextureHandle RDGBuilder::findTextureByName(const gp::Name name) const noexcept
{
    if (!isGraphActive() || name.isNone())
    {
        return RDGTextureHandle::invalid();
    }
    for (gp::UInt32 i = m_textures.count; i > 0u; --i)
    {
        const RDGTextureNode& node = m_textures.data[i - 1u];
        if (node.name == name)
        {
            return node.handle;
        }
    }
    return RDGTextureHandle::invalid();
}

const RDGBufferNode* RDGBuilder::getBufferNode(const RDGBufferHandle buffer) const noexcept
{
    return isLiveHandle(buffer, m_buffers.count) ? &m_buffers.data[buffer.getIndex()] : nullptr;
}

const RDGAccelStructNode* RDGBuilder::getAccelStructNode(const RDGAccelStructHandle accelStruct) const noexcept
{
    return isLiveHandle(accelStruct, m_accelStructs.count) ? &m_accelStructs.data[accelStruct.getIndex()] : nullptr;
}

const RDGViewNode* RDGBuilder::getViewNode(const RDGSRVHandle srv) const noexcept
{
    return isLiveHandle(srv, m_views.count) ? findViewNode(srv.getIndex(), false) : nullptr;
}

const RDGViewNode* RDGBuilder::getViewNode(const RDGUAVHandle uav) const noexcept
{
    return isLiveHandle(uav, m_views.count) ? findViewNode(uav.getIndex(), true) : nullptr;
}

const RDGPassNode* RDGBuilder::getPassNode(const RDGPassHandle pass) const noexcept
{
    return isLiveHandle(pass, m_passes.count) ? &m_passes.data[pass.getIndex()] : nullptr;
}

RDGCompileResult RDGBuilder::compile() noexcept
{
    RDGCompileResult result{};
    result.totalPassCount = m_passes.count;
    GP_CHECKF(isGraphActive(), "RDGBuilder::compile() called before beginGraph().");
    GP_CHECKF(m_recordingPass == nullptr, "RDGBuilder::compile() called from inside a pass setup callback.");
    if (!isGraphActive() || m_recordingPass != nullptr)
    {
        result.status = RDGCompileStatus::ValidationFailed;
        return result;
    }

    // Stage A overwrites the compiled graph, so transitions from a previous compile are retired before they leak.
    releaseCompiledTransitions(makeStageBInput(), m_compiledGraph);
    m_executablePool = nullptr;

    const RDGCompileInput input{ .passes = m_passes.data,
                                 .passCount = m_passes.count,
                                 .textures = m_textures.data,
                                 .textureCount = m_textures.count,
                                 .buffers = m_buffers.data,
                                 .bufferCount = m_buffers.count,
                                 .accelStructCount = m_accelStructs.count };
    result.status = compileGraphStageA(input, *m_frameArena, m_compiledGraph);
    GP_CHECKF(m_eventScopes.getOpenCount() == 0u, "RDGBuilder::compile() called with an event scope still open.");
    const gp::ConstVectorView<RDGEventScope> eventScopes = m_eventScopes.getScopes();
    m_compiledGraph.eventScopes = eventScopes.data();
    m_compiledGraph.eventScopeCount = static_cast<gp::UInt32>(eventScopes.size());
    if (result.isSuccess())
    {
        result.livePassCount = m_compiledGraph.livePassCount;
        result.culledPassCount = m_passes.count - m_compiledGraph.livePassCount;
        result.waveCount = m_compiledGraph.waveCount;
    }
    return result;
}

RDGCompileResult RDGBuilder::compile(RDGResourcePool& pool, rhi::command::CommandListBase& cmdList) noexcept
{
    RDGCompileResult result = compile();
    if (result.status != RDGCompileStatus::Success)
    {
        return result;
    }

    result.status =
        compileGraphStageB(makeStageBInput(), m_compiledGraph, pool, cmdList, *m_frameArena, result.transitionCount);
    if (result.status == RDGCompileStatus::Success)
    {
        result.mergedPassCount = m_compiledGraph.mergedPassCount;
        result.asyncComputePassCount = m_compiledGraph.asyncComputePassCount;
        result.transientRequestedBytes = m_compiledGraph.transientRequestedBytes;
        result.transientAliasedBytes = m_compiledGraph.transientAliasedBytes;
        m_executablePool = &pool;
    }
    return result;
}

RDGStageBInput RDGBuilder::makeStageBInput() noexcept
{
    return RDGStageBInput{ .passes = m_passes.data,
                           .passCount = m_passes.count,
                           .textures = m_textures.data,
                           .textureCount = m_textures.count,
                           .buffers = m_buffers.data,
                           .bufferCount = m_buffers.count,
                           .accelStructs = m_accelStructs.data,
                           .accelStructCount = m_accelStructs.count,
                           .views = m_views.data,
                           .viewCount = m_views.count };
}

gp::ConstVectorView<gp::UInt32> RDGBuilder::getPassDependents(const RDGPassHandle pass) const noexcept
{
    const RDGPassNode* const node = getPassNode(pass);
    if (node == nullptr || !node->isLive() || m_compiledGraph.dependents == nullptr)
    {
        return {};
    }
    return gp::ConstVectorView<gp::UInt32>(m_compiledGraph.dependents + node->csrEdgeOffset, node->csrEdgeCount);
}

RDGPassNode* RDGBuilder::beginPass(
    const gp::Name name, const RDGPassFlags flags, const gp::USize payloadSize, const gp::USize payloadAlignment
) noexcept
{
    GP_CHECKF(isGraphActive(), "RDGBuilder::addPass() called before beginGraph().");
    GP_CHECKF(m_recordingPass == nullptr, "RDGBuilder::addPass() called from inside another pass setup callback.");
    if (!isGraphActive() || m_recordingPass != nullptr)
    {
        return nullptr;
    }

    // Payload first: if the node append then fails, the payload block is simply reclaimed with the arena.
    const gp::UInt32 alignment = static_cast<gp::UInt32>(
        payloadAlignment > gp::memory::kMinimumAlignment ? payloadAlignment : gp::memory::kMinimumAlignment
    );
    void* const payload = m_frameArena->allocate(payloadSize, alignment);
    GP_CHECKF(payload != nullptr, "RDGBuilder frame arena exhausted while allocating a pass payload.");
    if (payload == nullptr)
    {
        return nullptr;
    }

    RDGPassNode* const pass = appendNode(m_passes);
    if (pass == nullptr)
    {
        return nullptr;
    }

    pass->name = name;
    pass->flags = flags;
    pass->handle = RDGPassHandle::make(m_passes.count - 1u, m_graphEpoch);
    pass->payload = payload;
    pass->eventScope = m_eventScopes.getCurrent();

    m_pendingReads.count = 0u;
    m_pendingWrites.count = 0u;
    m_recordingPass = pass;
    return pass;
}

RDGPassHandle RDGBuilder::endPass(RDGPassNode& pass) noexcept
{
    m_recordingPass = nullptr;

    // Freeze the pending edges into exactly-sized slices; the scratch tables are reused by the next pass.
    const auto freezeEdges =
        [this, &pass](const NodeTable<RDGResourceAccessEdge>& pending) -> gp::ConstVectorView<RDGResourceAccessEdge>
    {
        if (pending.count == 0u)
        {
            return {};
        }

        RDGResourceAccessEdge* const edges = static_cast<RDGResourceAccessEdge*>(m_frameArena->allocate(
            static_cast<gp::USize>(pending.count) * sizeof(RDGResourceAccessEdge), gp::memory::kMinimumAlignment
        ));
        GP_CHECKF(edges != nullptr, "RDGBuilder frame arena exhausted while freezing pass edges.");
        if (edges == nullptr)
        {
            pass.hasValidationError = true;
            return {};
        }

        for (gp::UInt32 i = 0u; i < pending.count; ++i)
        {
            edges[i] = pending.data[i];
        }
        return gp::ConstVectorView<RDGResourceAccessEdge>(edges, pending.count);
    };

    pass.reads = freezeEdges(m_pendingReads);
    pass.writes = freezeEdges(m_pendingWrites);

    // `pass` may move if the observer adds passes, so keep its handle first.
    const RDGPassHandle handle = pass.handle;
    if (m_passObserver != nullptr && !m_isNotifyingPassObserver)
    {
        m_isNotifyingPassObserver = true;
        m_passObserver(*this, handle, m_passObserverUserData);
        m_isNotifyingPassObserver = false;
    }
    return handle;
}

void RDGBuilder::setPassObserver(const RDGPassObserverFn observer, void* const userData) noexcept
{
    m_passObserver = observer;
    m_passObserverUserData = userData;
}

void RDGBuilder::pushEventScope(const gp::Name name) noexcept
{
    GP_CHECKF(isGraphActive(), "RDGBuilder::pushEventScope() called before beginGraph().");
    GP_CHECKF(m_recordingPass == nullptr, "RDGBuilder::pushEventScope() called from inside a pass setup callback.");
    static_cast<void>(m_eventScopes.push(name));
}

void RDGBuilder::popEventScope() noexcept
{
    m_eventScopes.pop();
}

RDGResourceAccessEdge* RDGBuilder::appendPendingEdge(const bool isWrite) noexcept
{
    return appendNode(isWrite ? m_pendingWrites : m_pendingReads);
}

template <typename InNodeType>
void RDGBuilder::destroyNodes(NodeTable<InNodeType>& table) noexcept
{
    if constexpr (!gp::concepts::IsTriviallyDestructible<InNodeType>)
    {
        for (gp::UInt32 i = 0u; i < table.count; ++i)
        {
            table.data[i].~InNodeType();
        }
    }
    table = {};
}

template <typename InNodeType>
InNodeType* RDGBuilder::appendNode(NodeTable<InNodeType>& table) noexcept
{
    GP_CHECKF(m_frameArena != nullptr, "RDGBuilder resource registered before beginGraph().");
    if (m_frameArena == nullptr)
    {
        return nullptr;
    }

    if (table.count > RDGTextureHandle::kMaxIndex)
    {
        GP_CHECKF(false, "RDGBuilder node table exceeded the 20-bit handle index range.");
        return nullptr;
    }

    if (table.count == table.capacity)
    {
        const gp::UInt32 newCapacity = (table.capacity == 0u) ? kInitialNodeCapacity : (table.capacity * 2u);
        const gp::UInt32 alignment = static_cast<gp::UInt32>(
            alignof(InNodeType) > gp::memory::kMinimumAlignment ? alignof(InNodeType) : gp::memory::kMinimumAlignment
        );
        InNodeType* const newData = static_cast<InNodeType*>(
            m_frameArena->allocate(static_cast<gp::USize>(newCapacity) * sizeof(InNodeType), alignment)
        );
        GP_CHECKF(newData != nullptr, "RDGBuilder frame arena exhausted while growing a node table.");
        if (newData == nullptr)
        {
            return nullptr;
        }

        const gp::UInt32 liveCount = table.count;
        for (gp::UInt32 i = 0u; i < liveCount; ++i)
        {
            ::new (&newData[i]) InNodeType(static_cast<InNodeType&&>(table.data[i]));
        }
        destroyNodes(table);
        table.count = liveCount;
        table.data = newData;
        table.capacity = newCapacity;
    }

    return ::new (&table.data[table.count++]) InNodeType();
}

template <typename InTag>
bool RDGBuilder::isLiveHandle(const RDGHandle<InTag> handle, const gp::UInt32 count) const noexcept
{
    if (!validateRDGHandleEpoch(handle, m_graphEpoch))
    {
        return false;
    }

    const bool isInRange = handle.getIndex() < count;
    GP_CHECKF(isInRange, "RDGHandle index=%u out of range (count=%u).", handle.getIndex(), count);
    return isInRange;
}

gp::UInt32 RDGBuilder::addView(
    const RDGResourceKind parentKind,
    const gp::UInt32 parentIndex,
    const rhi::view::ViewDesc& desc,
    const bool expectUAV
) noexcept
{
    const bool isKindMatching = (parentKind == RDGResourceKind::Texture) ? desc.isTexture() : desc.isBuffer();
    const bool isAccessMatching = expectUAV ? desc.isUAV() : desc.isSRV();
    GP_CHECKF(
        isKindMatching && isAccessMatching,
        "RDGBuilder view descriptor does not match the requested %s %s view.",
        parentKind == RDGResourceKind::Texture ? "texture" : "buffer",
        expectUAV ? "UAV" : "SRV"
    );
    if (!isKindMatching || !isAccessMatching)
    {
        return RDGSRVHandle::kInvalidRaw;
    }

    RDGViewNode* const node = appendNode(m_views);
    if (node == nullptr)
    {
        return RDGSRVHandle::kInvalidRaw;
    }

    node->desc = desc;
    node->parentKind = parentKind;
    node->parentIndex = parentIndex;
    return m_views.count - 1u;
}

const RDGViewNode* RDGBuilder::findViewNode(const gp::UInt32 index, const bool expectUAV) const noexcept
{
    const RDGViewNode& node = m_views.data[index];
    const bool isMatching = expectUAV ? node.desc.isUAV() : node.desc.isSRV();
    GP_CHECKF(isMatching, "RDG view index=%u resolved through the wrong SRV/UAV handle type.", index);
    return isMatching ? &node : nullptr;
}

}   // namespace gp::rdg
