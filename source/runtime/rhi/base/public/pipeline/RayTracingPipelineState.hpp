// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/strings/Name.hpp"
#include "core/Resource.hpp"
#include "core/ResourceEnums.hpp"
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"
#include "RHIBase.hpp"
#include "shaders/ShaderForward.hpp"

namespace gp::rhi::pipeline
{

/// @brief Creation descriptor for a hardware ray-tracing pipeline (`VK_KHR_ray_tracing_pipeline`).
struct RayTracingPipelineStateDesc
{
    /// @brief Debug name for diagnostics.
    gp::Name debugName{};
    /// @brief Entry ray-generation shader (required).
    shader::RayGenShader* rayGenShader{ nullptr };
    /// @brief Miss shaders indexed by `TraceRay` miss shader index.
    gp::Vector<shader::RayMissShader*> missShaders{};
    /// @brief Hit-group shaders (closest-hit / any-hit / intersection).
    gp::Vector<shader::RayHitGroupShader*> hitGroupShaders{};
    /// @brief Optional callable shaders.
    gp::Vector<shader::RayCallableShader*> callableShaders{};
    /// @brief Maximum nested `TraceRay` recursion depth (typically 1 for wavefront / hybrid path tracing).
    gp::UInt32 maxRayRecursionDepth{ 1u };
};

/// @brief GPU device-address region describing one table (raygen, miss, hit, or callable) inside an SBT.
struct ShaderBindingTableRegion
{
    /// @brief 64-bit GPU device address of the region start (aligned to `shaderGroupBaseAlignment`).
    gp::UInt64 deviceAddress{ 0u };
    /// @brief Byte stride between consecutive shader records (aligned to `shaderGroupHandleAlignment`).
    gp::UInt64 stride{ 0u };
    /// @brief Total byte size of the region.
    gp::UInt64 size{ 0u };
};

/// @brief Hardware ray-tracing pipeline state object (`VK_KHR_ray_tracing_pipeline`).
class GP_RHI_API RayTracingPipelineState : public resource::Resource
{
public:
    /// @brief Returns the backend shader group handle size in bytes.
    /// @return Handle size in bytes.
    [[nodiscard]] virtual gp::UInt32 getShaderGroupHandleSize() const noexcept
    {
        return 0u;
    }

    /// @brief Returns the required base alignment for SBT regions in bytes.
    /// @return Alignment in bytes.
    [[nodiscard]] virtual gp::UInt32 getShaderGroupBaseAlignment() const noexcept
    {
        return 0u;
    }

    /// @brief Returns the total number of shader groups in this pipeline.
    /// @return Total shader group count.
    [[nodiscard]] virtual gp::UInt32 getShaderGroupCount() const noexcept
    {
        return 0u;
    }

protected:
    /// @brief Constructs a ray-tracing pipeline resource.
    RayTracingPipelineState() noexcept
        : Resource(resource::ResourceType::RayTracingPipelineState)
    {}

    /// @copydoc resource::Resource::~Resource()
    virtual ~RayTracingPipelineState() noexcept override = default;
};

/// @brief GPU Shader Binding Table (SBT) storing aligned shader group handles for `traceRays()`.
class GP_RHI_API ShaderBindingTable : public resource::Resource
{
public:
    /// @brief Returns the ray-generation SBT region.
    /// @return `ShaderBindingTableRegion`.
    [[nodiscard]] virtual ShaderBindingTableRegion getRayGenRegion() const noexcept
    {
        return {};
    }

    /// @brief Returns the miss shader SBT region.
    /// @return `ShaderBindingTableRegion`.
    [[nodiscard]] virtual ShaderBindingTableRegion getMissRegion() const noexcept
    {
        return {};
    }

    /// @brief Returns the hit-group SBT region.
    /// @return `ShaderBindingTableRegion`.
    [[nodiscard]] virtual ShaderBindingTableRegion getHitGroupRegion() const noexcept
    {
        return {};
    }

    /// @brief Returns the callable shader SBT region.
    /// @return `ShaderBindingTableRegion`.
    [[nodiscard]] virtual ShaderBindingTableRegion getCallableRegion() const noexcept
    {
        return {};
    }

protected:
    /// @brief Constructs an SBT resource.
    ShaderBindingTable() noexcept
        : Resource(resource::ResourceType::RayTracingShaderBindingTable)
    {}

    /// @copydoc resource::Resource::~Resource()
    virtual ~ShaderBindingTable() noexcept override = default;
};

/// @brief Intrusive ref-counted handle to a `ShaderBindingTable`.
using ShaderBindingTableRef = gp::RefCountedPtr<ShaderBindingTable, gp::DefaultRefCountPolicy<ShaderBindingTable>>;

}   // namespace gp::rhi::pipeline
