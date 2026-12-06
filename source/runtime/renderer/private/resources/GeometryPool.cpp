// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GeometryPool.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/RHIGlobals.hpp"
#include "geometry/Meshlet.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "sync/SyncEnums.hpp"
#include <cstring>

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
    {        "GeometryPool.Position",                                                    12u, ArenaKind::ByteAddress },
    {    "GeometryPool.TangentFrame",                                                     8u, ArenaKind::ByteAddress },
    {             "GeometryPool.UV0",                                                     4u, ArenaKind::ByteAddress },
    {             "GeometryPool.UV1",                                                     4u, ArenaKind::ByteAddress },
    {           "GeometryPool.Color",                                                     4u, ArenaKind::ByteAddress },
    {            "GeometryPool.Skin",                                                    16u, ArenaKind::ByteAddress },
    {         "GeometryPool.Index16",                                                     2u,       ArenaKind::Index },
    {         "GeometryPool.Index32",                                                     4u,       ArenaKind::Index },
    {         "GeometryPool.Meshlet",       static_cast<UInt32>(sizeof(rendercore::Meshlet)),  ArenaKind::Structured },
    {   "GeometryPool.MeshletBounds", static_cast<UInt32>(sizeof(rendercore::MeshletBounds)),  ArenaKind::Structured },
    {   "GeometryPool.MeshletVertex",                                                     4u, ArenaKind::ByteAddress },
    { "GeometryPool.MeshletTriangle",                  rendercore::kMeshletTriangleAlignment, ArenaKind::ByteAddress },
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
[[nodiscard]] rhi::resource::BufferRef createArenaBuffer(const ArenaInfo& info, const UInt32 sizeInBytes) noexcept
{
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    const rhi::resource::BufferUsageFlags bdaFlag = rhi::getRHIGlobals().supportsBufferDeviceAddress
                                                        ? rhi::resource::BufferUsageFlags::ShaderDeviceAddress
                                                        : rhi::resource::BufferUsageFlags::None;
    if (info.kind == ArenaKind::Index)
    {
        return cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::createIndex(info.debugName, sizeInBytes, info.stride)
                .addUsage(rhi::resource::BufferUsageFlags::Static | bdaFlag)
                .setInitialState(rhi::sync::ResourceAccess::VertexOrIndexBuffer)
        );
    }

    const rhi::resource::BufferUsageFlags shaderRead =
        rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::Static | bdaFlag;
    if (info.kind == ArenaKind::Structured)
    {
        return cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::createStructured(info.debugName, sizeInBytes, info.stride)
                .addUsage(shaderRead)
                .setInitialState(rhi::sync::ResourceAccess::SRVGraphicsNonPixel)
        );
    }
    return cmdList.createBuffer(
        rhi::resource::BufferCreateDesc::createByteAddress(info.debugName, sizeInBytes, info.stride)
            .addUsage(shaderRead)
            .setInitialState(rhi::sync::ResourceAccess::SRVGraphicsNonPixel)
    );
}

/// @brief Elements a mesh needs in one arena (0: nothing to allocate).
/// @param[in] layout Mesh counts.
/// @param[in] arena Arena to size.
/// @return Element count, in the arena's units.
[[nodiscard]] UInt32 getRequiredElements(const rendercore::MeshLayoutHeader& layout, const GeometryArena arena) noexcept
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
        return layout.meshletCount;
    case GeometryArena::MeshletVertex:
        return layout.meshletVertexCount;
    case GeometryArena::MeshletTriangle:
        // 4-byte units keep every mesh's first triangle byte aligned for `ByteAddressBuffer.Load`.
        return (layout.meshletTriangleByteCount / rendercore::kMeshletTriangleAlignment) +
               ((layout.meshletTriangleByteCount % rendercore::kMeshletTriangleAlignment) != 0u ? 1u : 0u);
    case GeometryArena::MeshletBounds:   // Shares the `Meshlet` range.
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
            desc.capacities[arena == GeometryArena::MeshletBounds ? static_cast<UInt32>(GeometryArena::Meshlet) : i];
        const UInt64 sizeInBytes = static_cast<UInt64>(capacity) * kArenaInfos[i].stride;
        if (capacity == 0u || sizeInBytes > 0xFFFFFFFFull)
        {
            continue;
        }

        m_arenas[i].buffer = createArenaBuffer(kArenaInfos[i], static_cast<UInt32>(sizeInBytes));
        if (m_arenas[i].buffer.isValid() && arena != GeometryArena::MeshletBounds)
        {
            m_arenas[i].allocator = gp::makeUnique<memory::OffsetAllocator>(capacity, desc.maxAllocations);
        }
    }
}

GeometryPool::~GeometryPool() noexcept = default;

bool GeometryPool::allocate(const rendercore::MeshLayoutHeader& layout, GeometryAllocation& outAllocation) noexcept
{
    outAllocation = GeometryAllocation{};
    if (layout.vertexCount == 0u ||
        (layout.streams & rendercore::VertexStreamMask::Position) == rendercore::VertexStreamMask::None)
    {
        return false;
    }

    UInt32 offsets[kGeometryArenaCount]{};
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
    {
        offsets[i] = rendercore::kInvalidStreamOffset;
        const UInt32 count = getRequiredElements(layout, static_cast<GeometryArena>(i));
        if (count == 0u)
        {
            continue;
        }

        memory::OffsetAllocator* const allocator = m_arenas[i].allocator.get();
        const memory::OffsetAllocation range =
            allocator != nullptr ? allocator->allocate(count) : memory::OffsetAllocation{};
        if (!range.isValid())
        {
            free(outAllocation);   // All or nothing.
            return false;
        }
        outAllocation.ranges[i] = range;
        offsets[i] = range.offset;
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
    std::memcpy(mapped, bytes.data(), bytes.size());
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
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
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

memory::OffsetAllocator* GeometryPool::getAllocator(const GeometryArena arena) const noexcept
{
    if (arena >= GeometryArena::Count)
    {
        return nullptr;
    }
    const GeometryArena owner = arena == GeometryArena::MeshletBounds ? GeometryArena::Meshlet : arena;
    return m_arenas[static_cast<UInt32>(owner)].allocator.get();
}

}   // namespace gp::renderer
