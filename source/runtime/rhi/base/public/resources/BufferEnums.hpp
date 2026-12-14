// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "templates/Enums.hpp"

namespace gp::rhi::resource
{

/// @brief Usage, lifetime, and binding flags for GPU buffers.
enum class BufferUsageFlags : gp::UInt32
{
    None = 0u,
    /// @brief Written once at or shortly after creation.
    Static = 1u << 0,
    /// @brief Updated occasionally by the CPU; data lasts until the next update or destruction.
    Dynamic = 1u << 1,
    /// @brief Valid for a single frame; must be rewritten or recreated every frame.
    Volatile = 1u << 2,
    UnorderedAccess = 1u << 3,
    ByteAddressBuffer = 1u << 4,
    SourceCopy = 1u << 5,
    /// @brief Allocated from a transient aliasing heap with explicit acquire/discard lifetime.
    Transient = 1u << 6,
    DrawIndirect = 1u << 7,
    ShaderResource = 1u << 8,
    KeepCPUAccessible = 1u << 9,
    FastVRAM = 1u << 10,
    /// @brief Hint for neural network / compute acceleration single-device heap placement.
    NNE = 1u << 11,
    Shared = 1u << 12,
    /// @brief Holds opaque ray tracing acceleration data; cannot bind directly to standard shader stages.
    AccelerationStructure = 1u << 13,
    VertexBuffer = 1u << 14,
    IndexBuffer = 1u << 15,
    StructuredBuffer = 1u << 16,
    MultiGPUAllocate = 1u << 17,
    MultiGPUGraphIgnore = 1u << 18,
    /// @brief Scratch buffer for acceleration structure builds; implies UnorderedAccess.
    RayTracingScratch = (1u << 19) | (1u << 3),
    /// @brief Placeholder without backing GPU memory for streaming.
    NullResource = 1u << 20,
    UniformBuffer = 1u << 21,
    /// @brief Tiled or sparse resource allocated without initial physical memory backing.
    ReservedResource = 1u << 22,
    /// @brief Exposes a 64-bit GPU virtual address (`Buffer::getDeviceAddress()`) for shader Buffer Device Address.
    ShaderDeviceAddress = 1u << 23,
    /// @brief Shader Binding Table storage (`VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR`).
    ShaderBindingTable = 1u << 24,

    AnyDynamic = (1u << 1) | (1u << 2)
};

/// @brief Selects how a newly created GPU buffer initializes its backing memory.
enum class BufferInitAction : gp::UInt8
{
    /// @brief Leave initial contents undefined (backend default).
    Default = 0,
    /// @brief Zero-initialize the entire buffer allocation.
    Zeroed,
    /// @brief Upload initial bytes from `BufferCreateDesc::initialData` and invoke `discard()`.
    ResourceArray,
    /// @brief Caller populates initial bytes through a buffer initializer handle.
    Initializer
};

}   // namespace gp::rhi::resource

GP_ENABLE_ENUM_BITWISE_OPERATIONS(gp::rhi::resource::BufferUsageFlags);
