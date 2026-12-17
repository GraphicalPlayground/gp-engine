// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "memory/allocators/OffsetAllocator.hpp"
#include "maths/base/Bitwise.hpp"

namespace gp::memory
{

namespace
{

constexpr UInt32 kMantissaBits = 3u;
constexpr UInt32 kMantissaValue = 1u << kMantissaBits;
constexpr UInt32 kMantissaMask = kMantissaValue - 1u;
constexpr UInt32 kNotFound = 0xFFFFFFFFu;

/// @brief Encodes a size as an 8-bit float (5-bit exponent, 3-bit mantissa), rounding up.
/// @details Sizes below 8 are stored exactly (denormals). Above, the 3 bits under the leading one become the mantissa,
///          and any discarded low bit bumps it by one; a mantissa overflow carries into the exponent for free because
///          the two fields are added, not OR-ed.
/// @param[in] size Size to encode.
/// @return Bin index whose smallest size is `>= size`.
[[nodiscard]] UInt32 sizeToBinRoundUp(const UInt32 size) noexcept
{
    if (size < kMantissaValue)
    {
        return size;
    }

    const UInt32 mantissaStartBit = math::floorLog2(size) - kMantissaBits;
    const UInt32 exponent = mantissaStartBit + 1u;
    UInt32 mantissa = (size >> mantissaStartBit) & kMantissaMask;
    const UInt32 lowBitsMask = (1u << mantissaStartBit) - 1u;
    if ((size & lowBitsMask) != 0u)
    {
        ++mantissa;
    }
    return (exponent << kMantissaBits) + mantissa;
}

/// @brief Encodes a size as an 8-bit float, rounding down.
/// @param[in] size Size to encode.
/// @return Bin index whose smallest size is `<= size`.
[[nodiscard]] UInt32 sizeToBinRoundDown(const UInt32 size) noexcept
{
    if (size < kMantissaValue)
    {
        return size;
    }

    const UInt32 mantissaStartBit = math::floorLog2(size) - kMantissaBits;
    const UInt32 exponent = mantissaStartBit + 1u;
    const UInt32 mantissa = (size >> mantissaStartBit) & kMantissaMask;
    return (exponent << kMantissaBits) | mantissa;
}

/// @brief Decodes a bin index back to the smallest size it holds.
/// @param[in] bin Bin index.
/// @return Smallest size stored in `bin`.
[[nodiscard]] UInt32 binToSize(const UInt32 bin) noexcept
{
    const UInt32 exponent = bin >> kMantissaBits;
    const UInt32 mantissa = bin & kMantissaMask;
    if (exponent == 0u)
    {
        return mantissa;
    }
    return (mantissa | kMantissaValue) << (exponent - 1u);
}

/// @brief Finds the lowest set bit at or above `startBit`.
/// @param[in] mask Bit mask to search.
/// @param[in] startBit First bit index allowed.
/// @return Index of the bit, or `kNotFound`.
[[nodiscard]] UInt32 findLowestSetBitAfter(const UInt32 mask, const UInt32 startBit) noexcept
{
    if (startBit >= 32u)
    {
        return kNotFound;
    }

    const UInt32 maskAfterStart = mask & ~((1u << startBit) - 1u);
    return maskAfterStart == 0u ? kNotFound : math::countTrailingZeros(maskAfterStart);
}

}   // namespace

OffsetAllocator::OffsetAllocator(const UInt32 size, const UInt32 maxAllocations) noexcept
    : m_size(size)
    , m_maxAllocations(maxAllocations)
{
    GP_ASSERT(maxAllocations > 0u, "OffsetAllocator needs at least one node for its initial free region.");

    m_nodes.resize(m_maxAllocations);
    m_freeNodes.resize(m_maxAllocations);
    reset();
}

OffsetAllocation OffsetAllocator::allocate(const UInt32 size) noexcept
{
    // A split may need one node for the remainder, so keep at least one in reserve.
    if (size == 0u || m_freeNodeCount == 0u)
    {
        return OffsetAllocation{};
    }

    const UInt32 minBinIndex = sizeToBinRoundUp(size);
    const UInt32 minTopBinIndex = minBinIndex >> kMantissaBits;
    const UInt32 minLeafBinIndex = minBinIndex & kMantissaMask;

    // First look for a large enough bin in the request's own group, then in any larger group.
    UInt32 topBinIndex = minTopBinIndex;
    UInt32 leafBinIndex = kNotFound;
    if ((m_usedBinsTop & (1u << topBinIndex)) != 0u)
    {
        leafBinIndex = findLowestSetBitAfter(m_usedBins[topBinIndex], minLeafBinIndex);
    }
    if (leafBinIndex == kNotFound)
    {
        topBinIndex = findLowestSetBitAfter(m_usedBinsTop, minTopBinIndex + 1u);
        if (topBinIndex == kNotFound)
        {
            return OffsetAllocation{};
        }
        leafBinIndex = math::countTrailingZeros(static_cast<UInt32>(m_usedBins[topBinIndex]));
    }

    const UInt32 binIndex = (topBinIndex << kMantissaBits) | leafBinIndex;
    const UInt32 nodeIndex = m_binIndices[binIndex];
    Node& node = m_nodes[nodeIndex];
    const UInt32 nodeTotalSize = node.dataSize;
    node.dataSize = size;
    node.isUsed = true;

    // Pop the node from the head of its bin.
    m_binIndices[binIndex] = node.binListNext;
    if (node.binListNext != kUnused)
    {
        m_nodes[node.binListNext].binListPrev = kUnused;
    }
    m_freeStorage -= nodeTotalSize;
    if (m_binIndices[binIndex] == kUnused)
    {
        m_usedBins[topBinIndex] &= static_cast<UInt8>(~(1u << leafBinIndex));
        if (m_usedBins[topBinIndex] == 0u)
        {
            m_usedBinsTop &= ~(1u << topBinIndex);
        }
    }

    // Return the unused tail as a new free region, linked right after the allocation.
    const UInt32 remainderSize = nodeTotalSize - size;
    if (remainderSize > 0u)
    {
        const UInt32 newNodeIndex = insertNodeIntoBin(remainderSize, node.dataOffset + size);
        Node& allocatedNode = m_nodes[nodeIndex];
        if (allocatedNode.neighborNext != kUnused)
        {
            m_nodes[allocatedNode.neighborNext].neighborPrev = newNodeIndex;
        }
        m_nodes[newNodeIndex].neighborPrev = nodeIndex;
        m_nodes[newNodeIndex].neighborNext = allocatedNode.neighborNext;
        allocatedNode.neighborNext = newNodeIndex;
    }

    return OffsetAllocation{ m_nodes[nodeIndex].dataOffset, nodeIndex };
}

OffsetAllocation OffsetAllocator::allocateAt(const UInt32 offset, const UInt32 size) noexcept
{
    if (size == 0u || offset > m_size || size > m_size - offset)
    {
        return OffsetAllocation{};
    }

    // Every free region sits in exactly one bin list: walking the bins finds the one holding the range.
    UInt32 regionIndex = kUnused;
    for (UInt32 binIndex = 0u; binIndex < kLeafBinCount && regionIndex == kUnused; ++binIndex)
    {
        for (UInt32 nodeIndex = m_binIndices[binIndex]; nodeIndex != kUnused;
             nodeIndex = m_nodes[nodeIndex].binListNext)
        {
            const Node& node = m_nodes[nodeIndex];
            if (node.dataOffset <= offset && offset + size <= node.dataOffset + node.dataSize)
            {
                regionIndex = nodeIndex;
                break;
            }
        }
    }
    if (regionIndex == kUnused)
    {
        return OffsetAllocation{};
    }

    const Node region = m_nodes[regionIndex];
    const UInt32 headSize = offset - region.dataOffset;
    const UInt32 tailSize = region.dataOffset + region.dataSize - (offset + size);
    // The region's own node is recycled, so the split needs one extra node per non-empty piece beyond the first.
    const UInt32 requiredNodes = 1u + ((headSize > 0u) ? 1u : 0u) + ((tailSize > 0u) ? 1u : 0u);
    if (m_freeNodeCount + 1u < requiredNodes)
    {
        return OffsetAllocation{};
    }
    removeNodeFromBin(regionIndex);

    const UInt32 headIndex = (headSize > 0u) ? insertNodeIntoBin(headSize, region.dataOffset) : kUnused;
    const UInt32 usedIndex = m_freeNodes[--m_freeNodeCount];
    m_nodes[usedIndex] = Node{ offset, size, kUnused, kUnused, kUnused, kUnused, true };
    const UInt32 tailIndex = (tailSize > 0u) ? insertNodeIntoBin(tailSize, offset + size) : kUnused;

    // Relink the address-order chain: prev <-> head <-> used <-> tail <-> next (new nodes start unlinked).
    const UInt32 chain[5] = { region.neighborPrev, headIndex, usedIndex, tailIndex, region.neighborNext };
    UInt32 previous = kUnused;
    for (const UInt32 link: chain)
    {
        if (link == kUnused)
        {
            continue;
        }
        if (previous != kUnused)
        {
            m_nodes[previous].neighborNext = link;
            m_nodes[link].neighborPrev = previous;
        }
        previous = link;
    }
    return OffsetAllocation{ offset, usedIndex };
}

void OffsetAllocator::free(const OffsetAllocation allocation) noexcept
{
    if (!allocation.isValid())
    {
        return;
    }

    const UInt32 nodeIndex = allocation.metadata;
    GP_ASSERT(nodeIndex < m_maxAllocations, "OffsetAllocator::free received a foreign allocation.");
    GP_ASSERT(m_nodes[nodeIndex].isUsed, "OffsetAllocator::free received an allocation that is already free.");

    const Node node = m_nodes[nodeIndex];
    UInt32 offset = node.dataOffset;
    UInt32 size = node.dataSize;
    UInt32 neighborPrev = node.neighborPrev;
    UInt32 neighborNext = node.neighborNext;

    // Absorb free neighbors; their nodes go back to the free-node stack.
    if (neighborPrev != kUnused && !m_nodes[neighborPrev].isUsed)
    {
        const Node prevNode = m_nodes[neighborPrev];
        offset = prevNode.dataOffset;
        size += prevNode.dataSize;
        removeNodeFromBin(neighborPrev);
        neighborPrev = prevNode.neighborPrev;
    }
    if (neighborNext != kUnused && !m_nodes[neighborNext].isUsed)
    {
        const Node nextNode = m_nodes[neighborNext];
        size += nextNode.dataSize;
        removeNodeFromBin(neighborNext);
        neighborNext = nextNode.neighborNext;
    }

    m_nodes[nodeIndex].isUsed = false;
    m_freeNodes[m_freeNodeCount++] = nodeIndex;

    const UInt32 combinedNodeIndex = insertNodeIntoBin(size, offset);
    if (neighborNext != kUnused)
    {
        m_nodes[combinedNodeIndex].neighborNext = neighborNext;
        m_nodes[neighborNext].neighborPrev = combinedNodeIndex;
    }
    if (neighborPrev != kUnused)
    {
        m_nodes[combinedNodeIndex].neighborPrev = neighborPrev;
        m_nodes[neighborPrev].neighborNext = combinedNodeIndex;
    }
}

void OffsetAllocator::reset() noexcept
{
    m_freeStorage = 0u;
    m_usedBinsTop = 0u;
    for (UInt8& usedBins: m_usedBins)
    {
        usedBins = 0u;
    }
    for (UInt32& binIndex: m_binIndices)
    {
        binIndex = kUnused;
    }

    // Stack the node indices so that node 0 is popped first.
    m_freeNodeCount = m_maxAllocations;
    for (UInt32 index = 0u; index < m_maxAllocations; ++index)
    {
        m_freeNodes[index] = m_maxAllocations - index - 1u;
    }

    if (m_size > 0u && m_maxAllocations > 0u)
    {
        insertNodeIntoBin(m_size, 0u);
    }
}

OffsetAllocatorStorageReport OffsetAllocator::storageReport() const noexcept
{
    UInt32 largestFreeRegion = 0u;
    if (m_freeNodeCount > 0u && m_usedBinsTop != 0u)
    {
        const UInt32 topBinIndex = math::floorLog2(m_usedBinsTop);
        const UInt32 leafBinIndex = math::floorLog2(static_cast<UInt32>(m_usedBins[topBinIndex]));
        largestFreeRegion = binToSize((topBinIndex << kMantissaBits) | leafBinIndex);
    }

    return OffsetAllocatorStorageReport{ m_freeStorage, largestFreeRegion };
}

UInt32 OffsetAllocator::insertNodeIntoBin(const UInt32 size, const UInt32 dataOffset) noexcept
{
    const UInt32 binIndex = sizeToBinRoundDown(size);
    const UInt32 topBinIndex = binIndex >> kMantissaBits;
    const UInt32 leafBinIndex = binIndex & kMantissaMask;
    if (m_binIndices[binIndex] == kUnused)
    {
        m_usedBins[topBinIndex] |= static_cast<UInt8>(1u << leafBinIndex);
        m_usedBinsTop |= 1u << topBinIndex;
    }

    const UInt32 headNodeIndex = m_binIndices[binIndex];
    const UInt32 nodeIndex = m_freeNodes[--m_freeNodeCount];
    m_nodes[nodeIndex] = Node{ dataOffset, size, kUnused, headNodeIndex, kUnused, kUnused, false };
    if (headNodeIndex != kUnused)
    {
        m_nodes[headNodeIndex].binListPrev = nodeIndex;
    }
    m_binIndices[binIndex] = nodeIndex;

    m_freeStorage += size;
    return nodeIndex;
}

void OffsetAllocator::removeNodeFromBin(const UInt32 nodeIndex) noexcept
{
    const Node& node = m_nodes[nodeIndex];
    if (node.binListPrev != kUnused)
    {
        // Middle or tail of the list: plain unlink.
        m_nodes[node.binListPrev].binListNext = node.binListNext;
        if (node.binListNext != kUnused)
        {
            m_nodes[node.binListNext].binListPrev = node.binListPrev;
        }
    }
    else
    {
        // Head of the list: advance the bin, and clear its bits if it became empty.
        const UInt32 binIndex = sizeToBinRoundDown(node.dataSize);
        const UInt32 topBinIndex = binIndex >> kMantissaBits;
        const UInt32 leafBinIndex = binIndex & kMantissaMask;
        m_binIndices[binIndex] = node.binListNext;
        if (node.binListNext != kUnused)
        {
            m_nodes[node.binListNext].binListPrev = kUnused;
        }
        if (m_binIndices[binIndex] == kUnused)
        {
            m_usedBins[topBinIndex] &= static_cast<UInt8>(~(1u << leafBinIndex));
            if (m_usedBins[topBinIndex] == 0u)
            {
                m_usedBinsTop &= ~(1u << topBinIndex);
            }
        }
    }

    m_freeStorage -= node.dataSize;
    m_freeNodes[m_freeNodeCount++] = nodeIndex;
}

}   // namespace gp::memory
