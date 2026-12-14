// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "gi/sdf/MeshSdfAtlas.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "geometry/MeshSdfLayout.hpp"
#include "maths/base/Arithmetic.hpp"
#include "memory/Memory.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "sync/TransitionDesc.hpp"

namespace gp::renderer
{

MeshSdfAtlas::MeshSdfAtlas(const UInt32 atlasEdgeBricks) noexcept
    : m_atlasEdgeBricks(gp::math::clamp(atlasEdgeBricks, 2u, 32u))
    , m_maxBrickCount(m_atlasEdgeBricks * m_atlasEdgeBricks * m_atlasEdgeBricks)
{
    m_freeBrickSlots.reserve(m_maxBrickCount);
    for (UInt32 i = m_maxBrickCount; i > 0u; --i)
    {
        m_freeBrickSlots.pushBack(i - 1u);
    }
}

MeshSdfAtlas::~MeshSdfAtlas() noexcept
{
    release();
}

bool MeshSdfAtlas::initialize() noexcept
{
    if (m_brickAtlasTexture.isValid())
    {
        return true;
    }
    if (!rhi::hasValidDynamicRHI())
    {
        return false;
    }

    const Int32 texelEdge = static_cast<Int32>(m_atlasEdgeBricks * rendercore::kMeshSdfBrickDim);
    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    m_brickAtlasTexture = cmdList.createTexture(
        rhi::resource::TextureCreateDesc::create3D(
            "MeshSdfBrickAtlas", texelEdge, texelEdge, texelEdge, rhi::PixelFormat::R8_UNorm
        )
            .setFlags(rhi::resource::TextureCreateFlags::ShaderResource)
            .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
    );
    return m_brickAtlasTexture.isValid();
}

bool MeshSdfAtlas::registerMeshSdf(
    const UInt32 meshKey, const gp::ConstVectorView<UInt8> chunkBytes, UInt32& outMeshSdfIndex
) noexcept
{
    outMeshSdfIndex = kInvalidMeshSdfIndex;
    if (!rendercore::isValidMeshSdfChunk(chunkBytes))
    {
        return false;
    }

    // Replace existing registration if present.
    if (m_allocations.contains(meshKey))
    {
        unregisterMeshSdf(meshKey);
    }

    rendercore::MeshSdfHeader header{};
    gp::memory::copyMemory(&header, chunkBytes.data(), sizeof(header));

    rendercore::MeshSdfMipHeader mip0{};
    gp::memory::copyMemory(&mip0, chunkBytes.data() + sizeof(header), sizeof(mip0));

    if (mip0.residentBrickCount > m_freeBrickSlots.size())
    {
        return false;
    }

    if (!initialize())
    {
        return false;
    }

    const USize mipTableBytes = static_cast<USize>(header.mipCount) * sizeof(rendercore::MeshSdfMipHeader);
    const UInt8* const indirectionBytes = chunkBytes.data() + sizeof(header) + mipTableBytes;
    const UInt8* const brickPayload =
        indirectionBytes + static_cast<USize>(header.totalIndirectionCount) * sizeof(UInt32);

    // Allocate atlas brick slots for mip 0's resident bricks and upload each 8^3 brick into the 3D atlas.
    MeshAllocation allocation{};
    allocation.allocatedBricks.reserve(mip0.residentBrickCount);

    gp::Vector<UInt32> localToAtlasBrick{};
    localToAtlasBrick.resize(mip0.residentBrickCount, rendercore::kMeshSdfInvalidBrick);

    rhi::command::CommandListImmediate& cmdList = rhi::command::getImmediateCommandList();
    if (mip0.residentBrickCount > 0u)
    {
        const rhi::sync::TransitionInfo toCopyDst(
            m_brickAtlasTexture.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::CopyDest
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toCopyDst, 1u));

        for (UInt32 b = 0u; b < mip0.residentBrickCount; ++b)
        {
            const UInt32 atlasSlot = m_freeBrickSlots.back();
            m_freeBrickSlots.popBack();
            allocation.allocatedBricks.pushBack(atlasSlot);
            localToAtlasBrick[b] = atlasSlot;

            const UInt32 bx = atlasSlot % m_atlasEdgeBricks;
            const UInt32 by = (atlasSlot / m_atlasEdgeBricks) % m_atlasEdgeBricks;
            const UInt32 bz = atlasSlot / (m_atlasEdgeBricks * m_atlasEdgeBricks);

            rhi::resource::UpdateTextureRegion3D region{};
            region.destX = bx * rendercore::kMeshSdfBrickDim;
            region.destY = by * rendercore::kMeshSdfBrickDim;
            region.destZ = bz * rendercore::kMeshSdfBrickDim;
            region.width = rendercore::kMeshSdfBrickDim;
            region.height = rendercore::kMeshSdfBrickDim;
            region.depth = rendercore::kMeshSdfBrickDim;

            const USize srcBrickOffset =
                static_cast<USize>(mip0.firstBrickIndex + b) * rendercore::kMeshSdfBrickVoxelCount;
            cmdList.updateTexture3D(
                m_brickAtlasTexture.get(),
                0u,
                region,
                rendercore::kMeshSdfBrickDim,
                rendercore::kMeshSdfBrickDim * rendercore::kMeshSdfBrickDim,
                brickPayload + srcBrickOffset
            );
        }

        const rhi::sync::TransitionInfo toSrv(
            m_brickAtlasTexture.get(), rhi::sync::ResourceAccess::CopyDest, rhi::sync::ResourceAccess::SRVCompute
        );
        cmdList.transition(gp::ConstVectorView<rhi::sync::TransitionInfo>(&toSrv, 1u));
    }

    // Append remapped mip-0 indirection table entries.
    const UInt32 firstIndirection = static_cast<UInt32>(m_indirectionTable.size());
    const UInt64 cellCount = mip0.getIndirectionCellCount();
    m_indirectionTable.reserve(m_indirectionTable.size() + static_cast<USize>(cellCount));
    for (UInt64 c = 0ULL; c < cellCount; ++c)
    {
        UInt32 localBrick = rendercore::kMeshSdfInvalidBrick;
        gp::memory::copyMemory(
            &localBrick,
            indirectionBytes +
                (static_cast<USize>(mip0.firstIndirectionOffset) + static_cast<USize>(c)) * sizeof(UInt32),
            sizeof(UInt32)
        );
        if (localBrick == rendercore::kMeshSdfInvalidBrick || localBrick == rendercore::kMeshSdfSolidInsideBrick)
        {
            m_indirectionTable.pushBack(localBrick);
        }
        else
        {
            const UInt32 relBrick = localBrick - mip0.firstBrickIndex;
            m_indirectionTable.pushBack(
                (relBrick < localToAtlasBrick.size()) ? localToAtlasBrick[relBrick] : rendercore::kMeshSdfInvalidBrick
            );
        }
    }

    MeshSdfGpuHeader gpuHeader{};
    gpuHeader.localBoundsMinAndBand[0] = header.localBoundsMin[0];
    gpuHeader.localBoundsMinAndBand[1] = header.localBoundsMin[1];
    gpuHeader.localBoundsMinAndBand[2] = header.localBoundsMin[2];
    gpuHeader.localBoundsMinAndBand[3] = header.narrowBandHalfWidth;
    gpuHeader.localBoundsMaxAndVoxel[0] = header.localBoundsMax[0];
    gpuHeader.localBoundsMaxAndVoxel[1] = header.localBoundsMax[1];
    gpuHeader.localBoundsMaxAndVoxel[2] = header.localBoundsMax[2];
    gpuHeader.localBoundsMaxAndVoxel[3] = mip0.voxelSize;
    gpuHeader.brickCountAndIndirection[0] = mip0.brickCount[0];
    gpuHeader.brickCountAndIndirection[1] = mip0.brickCount[1];
    gpuHeader.brickCountAndIndirection[2] = mip0.brickCount[2];
    gpuHeader.brickCountAndIndirection[3] = firstIndirection;

    const UInt32 headerIndex = static_cast<UInt32>(m_meshHeaders.size());
    m_meshHeaders.pushBack(gpuHeader);
    allocation.headerIndex = headerIndex;
    m_allocations.insertOrAssign(meshKey, std::move(allocation));
    m_isMetadataDirty = true;

    outMeshSdfIndex = headerIndex;
    return true;
}

void MeshSdfAtlas::unregisterMeshSdf(const UInt32 meshKey) noexcept
{
    MeshAllocation* const alloc = m_allocations.findPtr(meshKey);
    if (alloc == nullptr)
    {
        return;
    }

    for (const UInt32 slot: alloc->allocatedBricks)
    {
        m_freeBrickSlots.pushBack(slot);
    }
    if (alloc->headerIndex < m_meshHeaders.size())
    {
        m_meshHeaders[alloc->headerIndex] = MeshSdfGpuHeader{};
        m_isMetadataDirty = true;
    }
    static_cast<void>(m_allocations.erase(meshKey));
}

bool MeshSdfAtlas::syncToGpu(rhi::command::CommandListImmediate& cmdList) noexcept
{
    if (!m_isMetadataDirty && m_meshHeadersBuffer.isValid() && m_indirectionBuffer.isValid())
    {
        return true;
    }

    using rhi::resource::BufferUsageFlags;
    constexpr BufferUsageFlags kSrvUsage =
        BufferUsageFlags::Static | BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource;

    const UInt32 headerCount = gp::math::max(1u, static_cast<UInt32>(m_meshHeaders.size()));
    if (!m_meshHeadersBuffer.isValid() || headerCount > m_meshHeadersCapacity)
    {
        UInt32 nextCap = (m_meshHeadersCapacity > 0u) ? m_meshHeadersCapacity : 64u;
        while (nextCap < headerCount)
        {
            nextCap *= 2u;
        }
        m_meshHeadersBuffer = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::create(
                "MeshSdfHeaders", nextCap * sizeof(MeshSdfGpuHeader), sizeof(MeshSdfGpuHeader), kSrvUsage
            )
                .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
        );
        if (!m_meshHeadersBuffer.isValid())
        {
            return false;
        }
        m_meshHeadersCapacity = nextCap;
    }

    if (!m_meshHeaders.isEmpty())
    {
        const USize byteSize = m_meshHeaders.size() * sizeof(MeshSdfGpuHeader);
        void* const dst = cmdList.lockBuffer(
            m_meshHeadersBuffer.get(), 0u, static_cast<UInt32>(byteSize), rhi::resource::ResourceLockMode::WriteOnly
        );
        if (dst == nullptr)
        {
            return false;
        }
        gp::memory::copyMemory(dst, m_meshHeaders.data(), byteSize);
        cmdList.unlockBuffer(m_meshHeadersBuffer.get());
    }

    const UInt32 indirectionCount = gp::math::max(1u, static_cast<UInt32>(m_indirectionTable.size()));
    if (!m_indirectionBuffer.isValid() || indirectionCount > m_indirectionCapacity)
    {
        UInt32 nextCap = (m_indirectionCapacity > 0u) ? m_indirectionCapacity : 256u;
        while (nextCap < indirectionCount)
        {
            nextCap *= 2u;
        }
        m_indirectionBuffer = cmdList.createBuffer(
            rhi::resource::BufferCreateDesc::create(
                "MeshSdfIndirection", nextCap * sizeof(UInt32), sizeof(UInt32), kSrvUsage
            )
                .setInitialState(rhi::sync::ResourceAccess::SRVCompute)
        );
        if (!m_indirectionBuffer.isValid())
        {
            return false;
        }
        m_indirectionCapacity = nextCap;
    }

    if (!m_indirectionTable.isEmpty())
    {
        const USize byteSize = m_indirectionTable.size() * sizeof(UInt32);
        void* const dst = cmdList.lockBuffer(
            m_indirectionBuffer.get(), 0u, static_cast<UInt32>(byteSize), rhi::resource::ResourceLockMode::WriteOnly
        );
        if (dst == nullptr)
        {
            return false;
        }
        gp::memory::copyMemory(dst, m_indirectionTable.data(), byteSize);
        cmdList.unlockBuffer(m_indirectionBuffer.get());
    }

    m_isMetadataDirty = false;
    return true;
}

void MeshSdfAtlas::release() noexcept
{
    m_brickAtlasTexture.reset();
    m_meshHeadersBuffer.reset();
    m_indirectionBuffer.reset();
    m_meshHeadersCapacity = 0u;
    m_indirectionCapacity = 0u;
    m_meshHeaders.clear();
    m_indirectionTable.clear();
    m_allocations.clear();
    m_freeBrickSlots.clear();
    m_freeBrickSlots.reserve(m_maxBrickCount);
    for (UInt32 i = m_maxBrickCount; i > 0u; --i)
    {
        m_freeBrickSlots.pushBack(i - 1u);
    }
    m_isMetadataDirty = false;
}

UInt32 MeshSdfAtlas::findMeshSdfIndex(const UInt32 meshKey) const noexcept
{
    const MeshAllocation* const alloc = m_allocations.findPtr(meshKey);
    return (alloc != nullptr) ? alloc->headerIndex : kInvalidMeshSdfIndex;
}

rhi::resource::Texture* MeshSdfAtlas::getBrickAtlasTexture() const noexcept
{
    return m_brickAtlasTexture.get();
}

rhi::resource::Buffer* MeshSdfAtlas::getMeshHeadersBuffer() const noexcept
{
    return m_meshHeadersBuffer.get();
}

rhi::resource::Buffer* MeshSdfAtlas::getIndirectionBuffer() const noexcept
{
    return m_indirectionBuffer.get();
}

UInt32 MeshSdfAtlas::getMeshHeaderCount() const noexcept
{
    return static_cast<UInt32>(m_meshHeaders.size());
}

UInt32 MeshSdfAtlas::getIndirectionCount() const noexcept
{
    return static_cast<UInt32>(m_indirectionTable.size());
}

UInt32 MeshSdfAtlas::getAtlasEdgeBricks() const noexcept
{
    return m_atlasEdgeBricks;
}

MeshSdfAtlasStats MeshSdfAtlas::getStats() const noexcept
{
    MeshSdfAtlasStats stats{};
    stats.registeredMeshCount = static_cast<UInt32>(m_allocations.size());
    stats.maxBrickCount = m_maxBrickCount;
    stats.allocatedBrickCount = m_maxBrickCount - static_cast<UInt32>(m_freeBrickSlots.size());
    stats.atlasEdgeBricks = m_atlasEdgeBricks;
    return stats;
}

}   // namespace gp::renderer
