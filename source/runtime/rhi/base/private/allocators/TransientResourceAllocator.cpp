// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "allocators/TransientResourceAllocator.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"

namespace gp::rhi::allocator
{

TransientAllocationRequirements IRHITransientResourceAllocator::getBufferRequirements(
    [[maybe_unused]] const resource::BufferCreateDesc& createDesc
) noexcept
{
    return TransientAllocationRequirements{};
}

resource::BufferRef IRHITransientResourceAllocator::createBuffer(
    [[maybe_unused]] const resource::BufferCreateDesc& createDesc,
    [[maybe_unused]] const gp::UInt32 heapIndex,
    [[maybe_unused]] const gp::UInt64 offset
) noexcept
{
    return resource::BufferRef{};
}

}   // namespace gp::rhi::allocator
