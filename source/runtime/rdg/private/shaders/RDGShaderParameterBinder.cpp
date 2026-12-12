// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shaders/RDGShaderParameterBinder.hpp"
#include "core/RDGHandle.hpp"
#include "diagnostics/Assert.hpp"   // IWYU pragma: keep
#include "resources/RDGResourceResolver.hpp"
#include "shaders/ShaderParameters.hpp"

namespace gp::rdg
{

namespace
{

/// @brief Reads the member at `member.offset` of `params` as `InFieldType`.
/// @tparam InFieldType Field type the member kind stores.
/// @param[in] params Struct instance.
/// @param[in] member Member description.
/// @return Copy of the field.
template <typename InFieldType>
[[nodiscard]] InFieldType readField(const void* const params, const RDGShaderParameterMember& member) noexcept
{
    InFieldType value{};
    gp::memory::copyMemory(&value, static_cast<const gp::UInt8*>(params) + member.offset, sizeof(InFieldType));
    return value;
}

/// @brief Records one member at `slot`.
/// @param[in] resolver Resolver of the executing pass.
/// @param[in] params Struct instance.
/// @param[in] member Member description.
/// @param[in] slot Binding slot the shader assigned to the member.
/// @param[in,out] outParams Batched parameter stream.
/// @return True if the member resolved to a non-null RHI object (constants always do).
[[nodiscard]] bool bindMember(
    const RDGResourceResolver& resolver,
    const void* const params,
    const RDGShaderParameterMember& member,
    const gp::UInt32 slot,
    rhi::shader::BatchedShaderParameters& outParams
) noexcept
{
    switch (member.kind)
    {
    case RDGShaderParameterKind::Constants:
        outParams.setShaderParameter(slot, 0u, member.size, static_cast<const gp::UInt8*>(params) + member.offset);
        return true;
    case RDGShaderParameterKind::BufferSRV:
    case RDGShaderParameterKind::TextureSRV:
    {
        rhi::view::ShaderResourceView* const srv = resolver.getSRV(readField<RDGSRVHandle>(params, member));
        if (srv != nullptr)
        {
            outParams.setShaderResourceViewParameter(slot, srv);
        }
        return srv != nullptr;
    }
    case RDGShaderParameterKind::BufferUAV:
    case RDGShaderParameterKind::TextureUAV:
    {
        rhi::view::UnorderedAccessView* const uav = resolver.getUAV(readField<RDGUAVHandle>(params, member));
        if (uav != nullptr)
        {
            outParams.setUAVParameter(slot, uav);
        }
        return uav != nullptr;
    }
    case RDGShaderParameterKind::Texture:
    {
        rhi::resource::Texture* const texture = resolver.getTexture(readField<RDGTextureHandle>(params, member));
        if (texture != nullptr)
        {
            outParams.setShaderTexture(slot, texture);
        }
        return texture != nullptr;
    }
    case RDGShaderParameterKind::Sampler:
    {
        rhi::pipeline::SamplerState* const sampler = readField<rhi::pipeline::SamplerState*>(params, member);
        if (sampler != nullptr)
        {
            outParams.setShaderSampler(slot, sampler);
        }
        return sampler != nullptr;
    }
    default:
        break;
    }
    return false;
}

}   // namespace

bool isShaderParameterCompatible(const RDGShaderParameterKind kind, const RDGShaderBindingType type) noexcept
{
    if (type == RDGShaderBindingType::Unknown)
    {
        return true;
    }
    const bool isBuffer = type == RDGShaderBindingType::ReadOnlyBuffer || type == RDGShaderBindingType::StorageBuffer;
    switch (kind)
    {
    case RDGShaderParameterKind::Constants:
        return type == RDGShaderBindingType::UniformBuffer;
    case RDGShaderParameterKind::BufferSRV:
    case RDGShaderParameterKind::BufferUAV:
        return isBuffer;
    case RDGShaderParameterKind::TextureSRV:
    case RDGShaderParameterKind::Texture:
        return type == RDGShaderBindingType::SampledTexture;
    case RDGShaderParameterKind::TextureUAV:
        return type == RDGShaderBindingType::StorageTexture;
    case RDGShaderParameterKind::Sampler:
        return type == RDGShaderBindingType::Sampler;
    default:
        break;
    }
    return false;
}

bool bindShaderParameters(
    const RDGResourceResolver& resolver,
    const RDGShaderBindingTable& bindings,
    const RDGShaderParameterTable table,
    const void* const params,
    rhi::shader::BatchedShaderParameters& outParams
) noexcept
{
    bool isComplete = true;
    for (const RDGShaderParameterMember& member: table)
    {
        const RDGShaderBinding* const binding = bindings.findByHash(member.nameHash);
        if (binding == nullptr)
        {
            continue;   // Stripped by the compiler: nothing to bind, and no other slot moves.
        }
        const bool isCompatible = isShaderParameterCompatible(member.kind, binding->type);
        GP_CHECKF(isCompatible, "Shader parameter '%s' does not match its reflected binding class.", member.name);
        const bool isBound = isCompatible && bindMember(resolver, params, member, binding->binding, outParams);
        GP_CHECKF(!isCompatible || isBound, "Shader parameter '%s' resolved to no RHI object.", member.name);
        isComplete = isComplete && isBound;
    }
    return isComplete;
}

}   // namespace gp::rdg
