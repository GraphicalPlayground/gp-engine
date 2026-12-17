// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GeometryPool.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/ClusterDag.hpp"
#include "geometry/ClusterPage.hpp"
#include "geometry/Meshlet.hpp"
#include "memory/Memory.hpp"
#include "Renderer.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/RDGReservedBuffer.hpp"
#include "sync/SyncEnums.hpp"

namespace gp::renderer
{

namespace
{

/// @brief How a pool buffer is created.
enum class ArenaKind : UInt8
{
    ByteAddress,   //<! Read with vertex pulling (`ByteAddressBuffer`).
    Index,         //<! Bound as the index buffer.
    Structured     //<! Read as a `StructuredBuffer<T>`.
};

/// @brief Static description of one arena.
struct ArenaInfo
{
    const char* debugName;
    UInt32 stride;
    ArenaKind kind;
};

/// @brief Per-arena buffer layout, indexed by `GeometryArena`.
constexpr ArenaInfo kArenaInfos[kGeometryArenaCount]{
    {           "GeometryPool.Position",            12u,ArenaKind::ByteAddress                                                                                                },
    {       "GeometryPool.TangentFrame",                                                     8u, ArenaKind::ByteAddress },
    {                "GeometryPool.UV0",                                                     4u, ArenaKind::ByteAddress },
    {                "GeometryPool.UV1",                                                     4u, ArenaKind::ByteAddress },
    {              "GeometryPool.Color",                                                     4u, ArenaKind::ByteAddress },
    {               "GeometryPool.Skin",                                                    16u, ArenaKind::ByteAddress },
    {            "GeometryPool.Index16",                                                     2u,       ArenaKind::Index },
    {            "GeometryPool.Index32",                                                     4u,       ArenaKind::Index },
    {            "GeometryPool.Meshlet",       static_cast<UInt32>(sizeof(rendercore::Meshlet)),  ArenaKind::Structured },
    {      "GeometryPool.MeshletBounds", static_cast<UInt32>(sizeof(rendercore::MeshletBounds)),  ArenaKind::Structured },
    {      "GeometryPool.MeshletVertex",                                                     4u, ArenaKind::ByteAddress },
    {    "GeometryPool.MeshletTriangle",                  rendercore::kMeshletTriangleAlignment, ArenaKind::ByteAddress },
    {        "GeometryPool.ClusterNode",
     static_cast<UInt32>(sizeof(rendercore::ClusterHierarchyNode)),
     ArenaKind::Structured                                                                                             },
    {       "GeometryPool.ClusterGroup",  static_cast<UInt32>(sizeof(rendercore::ClusterGroup)),  ArenaKind::Structured },
    { "GeometryPool.ClusterSourceGroup",                    static_cast<UInt32>(sizeof(UInt32)),  ArenaKind::Structured },
    {   "GeometryPool.ClusterPageFixup",
     static_cast<UInt32>(sizeof(rendercore::ClusterPageFixupEntry)),
     ArenaKind::Structured                                                                                             },
};

static_assert(kArenaInfos[0].stride == rendercore::getVertexStreamStride(rendercore::VertexStream::Position));
static_assert(kArenaInfos[1].stride == rendercore::getVertexStreamStride(rendercore::VertexStream::TangentFrame));
static_assert(kArenaInfos[3].stride == rendercore::getVertexStreamStride(rendercore::VertexStream::UV1));
static_assert(kArenaInfos[5].stride == rendercore::getVertexStreamStride(rendercore::VertexStream::Skin));
static_assert(static_cast<UInt32>(GeometryArena::Skin) + 1u == rendercore::kVertexStreamCount);

/// @brief Creates the GPU buffer of one arena.
/// @param[in] info Arena layout.
/// @param[in] sizeInBytes Buffer size.
/// @return The buffer, or an invalid reference on failure.
/// @brief Returns the state an arena's buffer rests in between frames (its creation state).
/// @param[in] info Arena description.
/// @return `VertexOrIndexBuffer` for index arenas, `SRVGraphicsNonPixel` otherwise.
[[nodiscard]] rhi::sync::ResourceAccess getRestAccess(const ArenaInfo& info) noexcept
{
    return info.kind == ArenaKind::Index ? rhi::sync::ResourceAccess::VertexOrIndexBuffer
                                         : rhi::sync::ResourceAccess::SRVGraphicsNonPixel;
}

/// @brief Creates an arena buffer: reserved (sparse, committed on demand) when `rdg::isReservedBufferSupported()`.
[[nodiscard]] rhi::resource::BufferRef createArenaBuffer(const ArenaInfo& info, const UInt32 sizeInBytes) noexcept
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rhi::resource::BufferUsageFlags bdaFlag = rhi::getRHIGlobals().supportsBufferDeviceAddress
                                                        ? rhi::resource::BufferUsageFlags::ShaderDeviceAddress
                                                        : rhi::resource::BufferUsageFlags::None;
    const rhi::resource::BufferUsageFlags reservedFlag = rdg::isReservedBufferSupported()
                                                             ? rhi::resource::BufferUsageFlags::ReservedResource
                                                             : rhi::resource::BufferUsageFlags::None;
    const rhi::resource::BufferUsageFlags commonFlags =
        rhi::resource::BufferUsageFlags::Static | bdaFlag | reservedFlag;
    if (info.kind == ArenaKind::Index)
    {
        // 32-bit indices are also a raw UAV: `ClusterStreamOut.hlsl` writes ray tracing cut indices into the arena.
        const rhi::resource::BufferUsageFlags writable = (info.stride == 4u)
                                                             ? (rhi::resource::BufferUsageFlags::UnorderedAccess |
                                                                rhi::resource::BufferUsageFlags::ByteAddressBuffer)
                                                             : rhi::resource::BufferUsageFlags::None;
        return cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::createIndex(info.debugName, sizeInBytes, info.stride)
                .addUsage(commonFlags | writable)
                .setInitialState(getRestAccess(info))
        );
    }

    const rhi::resource::BufferUsageFlags shaderRead = rhi::resource::BufferUsageFlags::ShaderResource | commonFlags;
    if (info.kind == ArenaKind::Structured)
    {
        return cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::createStructured(info.debugName, sizeInBytes, info.stride)
                .addUsage(shaderRead)
                .setInitialState(getRestAccess(info))
        );
    }
    // Positions and tangent frames are also a raw UAV: `SkinVertices.hlsl` writes each skinned instance's posed copy.
    const bool isSkinnedStream = (&info == &kArenaInfos[static_cast<UInt32>(GeometryArena::Position)]) ||
                                 (&info == &kArenaInfos[static_cast<UInt32>(GeometryArena::TangentFrame)]);
    const rhi::resource::BufferUsageFlags skinWritable =
        isSkinnedStream ? rhi::resource::BufferUsageFlags::UnorderedAccess : rhi::resource::BufferUsageFlags::None;
    return cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::createByteAddress(info.debugName, sizeInBytes, info.stride)
            .addUsage(shaderRead | skinWritable)
            .setInitialState(getRestAccess(info))
    );
}

/// @brief Returns true if `buffer` was created with `BufferUsageFlags::ReservedResource`.
[[nodiscard]] bool isReservedBuffer(const rhi::resource::Buffer& buffer) noexcept
{
    return (buffer.getUsage() & rhi::resource::BufferUsageFlags::ReservedResource) !=
           rhi::resource::BufferUsageFlags::None;
}

/// @brief Returns true if `arena` shares its capacity and allocator with `GeometryArena::Meshlet`.
/// @param[in] arena Arena to inspect.
/// @return True for `MeshletBounds`, `ClusterSourceGroup`, and `ClusterPageFixup`.
[[nodiscard]] constexpr bool sharesMeshletAllocator(const GeometryArena arena) noexcept
{
    return arena == GeometryArena::MeshletBounds || arena == GeometryArena::ClusterSourceGroup ||
           arena == GeometryArena::ClusterPageFixup;
}

/// @brief Rounds a byte count up to 4-byte triangle alignment units (`kMeshletTriangleAlignment`).
/// @param[in] byteCount Raw triangle byte count.
/// @return Count in 4-byte units.
[[nodiscard]] constexpr UInt32 toTriangleUnits(const UInt32 byteCount) noexcept
{
    return (byteCount / rendercore::kMeshletTriangleAlignment) +
           ((byteCount % rendercore::kMeshletTriangleAlignment) != 0u ? 1u : 0u);
}

/// @brief Elements a mesh needs in one arena (0: nothing to allocate).
/// @param[in] layout Mesh counts.
/// @param[in] arena Arena to size.
/// @param[in] dagDesc Optional Cluster DAG counts co-allocated with the mesh.
/// @return Element count, in the arena's units.
[[nodiscard]] UInt32 getRequiredElements(
    const rendercore::MeshLayoutHeader& layout, const GeometryArena arena, const ClusterDagAllocationDesc* const dagDesc
) noexcept
{
    const UInt32 index = static_cast<UInt32>(arena);
    if (index < rendercore::kVertexStreamCount)
    {
        const rendercore::VertexStreamMask bit =
            rendercore::toVertexStreamMask(static_cast<rendercore::VertexStream>(index));
        return (layout.streams & bit) != rendercore::VertexStreamMask::None ? layout.vertexCount : 0u;
    }
    switch (arena)
    {
    case GeometryArena::Index16:
        return layout.indexFormat == rendercore::IndexFormat::UInt16 ? layout.indexCount : 0u;
    case GeometryArena::Index32:
        return layout.indexFormat == rendercore::IndexFormat::UInt32 ? layout.indexCount : 0u;
    case GeometryArena::Meshlet:
        return layout.meshletCount + (dagDesc != nullptr ? dagDesc->clusterCount : 0u);
    case GeometryArena::MeshletVertex:
        return layout.meshletVertexCount + (dagDesc != nullptr ? dagDesc->clusterVertexCount : 0u);
    case GeometryArena::MeshletTriangle:
        // 4-byte units keep every mesh's discrete and DAG triangle slices aligned for `ByteAddressBuffer.Load`.
        return toTriangleUnits(layout.meshletTriangleByteCount) +
               (dagDesc != nullptr ? toTriangleUnits(dagDesc->clusterTriangleByteCount) : 0u);
    case GeometryArena::ClusterNode:
        return dagDesc != nullptr ? dagDesc->nodeCount : 0u;
    case GeometryArena::ClusterGroup:
        return dagDesc != nullptr ? dagDesc->groupCount : 0u;
    case GeometryArena::MeshletBounds:        // Shares the `Meshlet` range.
    case GeometryArena::ClusterSourceGroup:   // Shares the `Meshlet` range.
    default:
        return 0u;
    }
}

}   // namespace

GeometryPool::GeometryPool(const GeometryPoolDesc& desc) noexcept
{
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
    {
        const GeometryArena arena = static_cast<GeometryArena>(i);
        const UInt32 capacity =
            desc.capacities[sharesMeshletAllocator(arena) ? static_cast<UInt32>(GeometryArena::Meshlet) : i];
        const UInt64 sizeInBytes = static_cast<UInt64>(capacity) * kArenaInfos[i].stride;
        if (capacity == 0u || sizeInBytes > 0xFFFFFFFFull)
        {
            continue;
        }

        m_arenas[i].buffer = createArenaBuffer(kArenaInfos[i], static_cast<UInt32>(sizeInBytes));
        if (m_arenas[i].buffer.isValid() && !isReservedBuffer(*m_arenas[i].buffer))
        {
            m_arenas[i].committedBytes = sizeInBytes;
        }
        if (m_arenas[i].buffer.isValid() && !sharesMeshletAllocator(arena))
        {
            m_arenas[i].allocator = gp::makeUnique<memory::OffsetAllocator>(capacity, desc.maxAllocations);
        }
    }
}

GeometryPool::~GeometryPool() noexcept = default;

bool GeometryPool::allocate(
    const rendercore::MeshLayoutHeader& layout,
    GeometryAllocation& outAllocation,
    const ClusterDagAllocationDesc* const dagDesc
) noexcept
{
    outAllocation = GeometryAllocation{};
    if (layout.vertexCount == 0u ||
        (layout.streams & rendercore::VertexStreamMask::Position) == rendercore::VertexStreamMask::None)
    {
        return false;
    }

    UInt32 offsets[kGeometryArenaCount]{};
    UInt32 ends[kGeometryArenaCount]{};
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
    {
        offsets[i] = rendercore::kInvalidStreamOffset;
        const UInt32 count = getRequiredElements(layout, static_cast<GeometryArena>(i), dagDesc);
        if (count == 0u)
        {
            continue;
        }

        memory::OffsetAllocator* const allocator = m_arenas[i].allocator.get();
        const memory::OffsetAllocation range =
            allocator != nullptr ? allocator->allocate(count) : memory::OffsetAllocation{};
        if (!range.isValid())
        {
            const memory::OffsetAllocatorStorageReport report =
                allocator != nullptr ? allocator->storageReport() : memory::OffsetAllocatorStorageReport{};
            GP_LOG_ERROR(
                LogRenderer,
                "{} is full: {} elements requested, {} free ({} in the largest region).",
                kArenaInfos[i].debugName,
                count,
                report.totalFreeSpace,
                report.largestFreeRegion
            );
            free(outAllocation);   // All or nothing.
            return false;
        }
        outAllocation.ranges[i] = range;
        offsets[i] = range.offset;
        ends[i] = range.offset + count;
    }

    // Back every touched range before the caller writes it (`write` and `GpuUploader` record after this commit).
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
    {
        const UInt32 owner =
            sharesMeshletAllocator(static_cast<GeometryArena>(i)) ? static_cast<UInt32>(GeometryArena::Meshlet) : i;
        commitArena(i, ends[owner]);
    }

    rendercore::MeshStreamTable& table = outAllocation.streamTable;
    for (UInt32 s = 0u; s < rendercore::kVertexStreamCount; ++s)
    {
        table.vertexOffsets[s] = offsets[s];
    }
    table.indexFormat = layout.indexFormat;
    table.indexOffset = offsets[static_cast<UInt32>(
        layout.indexFormat == rendercore::IndexFormat::UInt16 ? GeometryArena::Index16 : GeometryArena::Index32
    )];
    table.meshletOffset = offsets[static_cast<UInt32>(GeometryArena::Meshlet)];
    table.meshletVertexOffset = offsets[static_cast<UInt32>(GeometryArena::MeshletVertex)];
    const UInt32 triangleUnit = offsets[static_cast<UInt32>(GeometryArena::MeshletTriangle)];
    table.meshletTriangleOffset = triangleUnit == rendercore::kInvalidStreamOffset
                                      ? rendercore::kInvalidStreamOffset
                                      : triangleUnit * rendercore::kMeshletTriangleAlignment;
    return true;
}

void GeometryPool::free(GeometryAllocation& allocation) noexcept
{
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
    {
        if (allocation.ranges[i].isValid() && m_arenas[i].allocator != nullptr)
        {
            m_arenas[i].allocator->free(allocation.ranges[i]);
        }
    }
    allocation = GeometryAllocation{};
}

memory::OffsetAllocation GeometryPool::allocateRange(const GeometryArena arena, const UInt32 count) noexcept
{
    memory::OffsetAllocator* const allocator =
        (count != 0u && !sharesMeshletAllocator(arena)) ? getAllocator(arena) : nullptr;
    const memory::OffsetAllocation range =
        (allocator != nullptr) ? allocator->allocate(count) : memory::OffsetAllocation{};
    if (range.isValid())
    {
        const UInt32 index = static_cast<UInt32>(arena);
        commitArena(index, range.offset + count);
    }
    return range;
}

void GeometryPool::freeRange(const GeometryArena arena, memory::OffsetAllocation& range) noexcept
{
    memory::OffsetAllocator* const allocator = sharesMeshletAllocator(arena) ? nullptr : getAllocator(arena);
    if (range.isValid() && allocator != nullptr)
    {
        allocator->free(range);
    }
    range = memory::OffsetAllocation{};
}

bool GeometryPool::write(
    const GeometryArena arena, const UInt32 elementOffset, const gp::ConstVectorView<UInt8> bytes
) noexcept
{
    if (bytes.size() == 0u)
    {
        return true;
    }
    rhi::resource::Buffer* const buffer = getBuffer(arena);
    if (buffer == nullptr)
    {
        return false;
    }

    const UInt64 byteOffset = static_cast<UInt64>(elementOffset) * kArenaInfos[static_cast<UInt32>(arena)].stride;
    if (byteOffset + bytes.size() > buffer->getSize())
    {
        return false;
    }

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    void* const mapped = cmdList.lockBuffer(
        buffer,
        static_cast<UInt32>(byteOffset),
        static_cast<UInt32>(bytes.size()),
        rhi::resource::ResourceLockMode::WriteOnly
    );
    if (mapped == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(mapped, bytes.data(), bytes.size());
    cmdList.unlockBuffer(buffer);
    return true;
}

rhi::resource::Buffer* GeometryPool::getBuffer(const GeometryArena arena) const noexcept
{
    return arena < GeometryArena::Count ? m_arenas[static_cast<UInt32>(arena)].buffer.get() : nullptr;
}

UInt64 GeometryPool::getBufferDeviceAddress(const GeometryArena arena) const noexcept
{
    const rhi::resource::Buffer* const buffer = getBuffer(arena);
    return (buffer != nullptr) ? buffer->getDeviceAddress() : 0ull;
}

GeometryPoolAddresses GeometryPool::getBufferDeviceAddresses() const noexcept
{
    GeometryPoolAddresses addresses{};
    for (UInt32 i = 0u; i < kGeometryPoolBdaArenaCount; ++i)
    {
        const rhi::resource::Buffer* const buffer = m_arenas[i].buffer.get();
        addresses.arenas[i] = (buffer != nullptr) ? buffer->getDeviceAddress() : 0ull;
    }
    return addresses;
}

UInt32 GeometryPool::getArenaStride(const GeometryArena arena) noexcept
{
    return arena < GeometryArena::Count ? kArenaInfos[static_cast<UInt32>(arena)].stride : 0u;
}

memory::OffsetAllocatorStorageReport GeometryPool::getStorageReport(const GeometryArena arena) const noexcept
{
    const memory::OffsetAllocator* const allocator = getAllocator(arena);
    return allocator != nullptr ? allocator->storageReport() : memory::OffsetAllocatorStorageReport{};
}

UInt64 GeometryPool::getCommittedBytes(const GeometryArena arena) const noexcept
{
    return arena < GeometryArena::Count ? m_arenas[static_cast<UInt32>(arena)].committedBytes : 0u;
}

void GeometryPool::commitArena(const UInt32 arena, const UInt32 endElement) noexcept
{
    // shortcut: grow-only, freed tails stay committed; decommit on compaction when arenas get a defrag pass.
    Arena& target = m_arenas[arena];
    if (target.buffer.isValid() && endElement != 0u && isReservedBuffer(*target.buffer))
    {
        static_cast<void>(rdg::commitReservedBufferImmediate(
            *target.buffer,
            getRestAccess(kArenaInfos[arena]),
            static_cast<UInt64>(endElement) * kArenaInfos[arena].stride,
            target.committedBytes
        ));
    }
}

memory::OffsetAllocator* GeometryPool::getAllocator(const GeometryArena arena) const noexcept
{
    if (arena >= GeometryArena::Count)
    {
        return nullptr;
    }
    const GeometryArena owner = sharesMeshletAllocator(arena) ? GeometryArena::Meshlet : arena;
    return m_arenas[static_cast<UInt32>(owner)].allocator.get();
}

}   // namespace gp::renderer
