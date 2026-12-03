// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

namespace gp::shaderc
{

/// @brief Scalar numeric primitive type extracted from reflected shader variables and constant buffer members.
enum class ReflectedScalarType : gp::UInt8
{
    Unknown = 0u,
    Bool = 1u,
    Int16 = 2u,
    UInt16 = 3u,
    Int32 = 4u,
    UInt32 = 5u,
    Int64 = 6u,
    UInt64 = 7u,
    Float16 = 8u,
    Float32 = 9u,
    Float64 = 10u
};

/// @brief High-level descriptor binding class independent of any specific graphics API.
enum class ReflectedBindingClass : gp::UInt8
{
    Unknown = 0u,
    UniformBuffer = 1u,
    Sampler = 2u,
    SampledTexture = 3u,
    StorageTexture = 4u,
    ReadOnlyBuffer = 5u,
    StorageBuffer = 6u,
    InputAttachment = 7u,
    AccelerationStructure = 8u
};

/// @brief Returns the byte size of one scalar component of `type`, or `0` for `Unknown`.
/// @param[in] type Reflected scalar type.
/// @return Size in bytes (`2`, `4`, `8`, or `0`).
[[nodiscard]] inline constexpr gp::UInt16 getReflectedScalarByteSize(const ReflectedScalarType type) noexcept
{
    switch (type)
    {
    case ReflectedScalarType::Int16:
    case ReflectedScalarType::UInt16:
    case ReflectedScalarType::Float16:
        return 2u;

    case ReflectedScalarType::Bool:
    case ReflectedScalarType::Int32:
    case ReflectedScalarType::UInt32:
    case ReflectedScalarType::Float32:
        return 4u;

    case ReflectedScalarType::Int64:
    case ReflectedScalarType::UInt64:
    case ReflectedScalarType::Float64:
        return 8u;

    case ReflectedScalarType::Unknown:
    default:
        break;
    }

    return 0u;
}

}   // namespace gp::shaderc
