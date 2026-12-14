// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shaders/RuntimeShaderRegistry.hpp"
#include "device/DynamicRHI.hpp"

namespace gp::rdg
{

namespace
{

/// @brief Creates an RHI shader of `frequency` from `bytecode`.
/// @param[in] frequency Pipeline stage.
/// @param[in] bytecode Compiled bytecode.
/// @param[in] hash 128-bit bytecode hash.
/// @return New shader, or null when no RHI is active, the stage is unsupported, or creation failed.
[[nodiscard]] rhi::shader::ShaderRef createShader(
    const rhi::shader::ShaderFrequency frequency,
    const gp::ConstVectorView<gp::UInt8> bytecode,
    const rhi::shader::ShaderHash& hash
) noexcept
{
    rhi::DynamicRHI* const rhi = rhi::getDynamicRHI();
    if (rhi == nullptr)
    {
        return {};
    }
    switch (frequency)
    {
    case rhi::shader::ShaderFrequency::Vertex:
        return rhi->createVertexShader(bytecode, hash);
    case rhi::shader::ShaderFrequency::Pixel:
        return rhi->createPixelShader(bytecode, hash);
    case rhi::shader::ShaderFrequency::Geometry:
        return rhi->createGeometryShader(bytecode, hash);
    case rhi::shader::ShaderFrequency::Compute:
        return rhi->createComputeShader(bytecode, hash);
    case rhi::shader::ShaderFrequency::Mesh:
        return rhi->createMeshShader(bytecode, hash);
    case rhi::shader::ShaderFrequency::Amplification:
        return rhi->createAmplificationShader(bytecode, hash);
    default:
        break;
    }
    return {};
}

}   // namespace

ShaderAssetHandle RuntimeShaderRegistry::registerShader(
    const rhi::shader::ShaderFrequency frequency,
    const gp::ConstVectorView<gp::UInt8> bytecode,
    const rhi::shader::ShaderHash& hash,
    const RDGShaderBindingTable& bindings
) noexcept
{
    rhi::shader::ShaderRef shader = createShader(frequency, bytecode, hash);
    if (!shader.isValid())
    {
        return ShaderAssetHandle::invalid();
    }
    return m_shaders.emplace(ShaderSlot{ std::move(shader), bindings, 1u });
}

bool RuntimeShaderRegistry::replaceShader(
    const ShaderAssetHandle handle,
    const gp::ConstVectorView<gp::UInt8> bytecode,
    const rhi::shader::ShaderHash& hash,
    const RDGShaderBindingTable& bindings
) noexcept
{
    ShaderSlot* const slot = m_shaders.get(handle);
    if (slot == nullptr)
    {
        return false;
    }
    rhi::shader::ShaderRef replacement = createShader(slot->shader->getFrequency(), bytecode, hash);
    if (!replacement.isValid())
    {
        return false;
    }
    // Dropping the old reference queues the shader for deferred deletion; frames in flight keep using it safely.
    slot->shader = std::move(replacement);
    slot->bindings = bindings;
    ++slot->generation;
    return true;
}

bool RuntimeShaderRegistry::unregisterShader(const ShaderAssetHandle handle) noexcept
{
    return m_shaders.erase(handle);
}

void RuntimeShaderRegistry::reset() noexcept
{
    m_permutationSets.reset();
    m_shaders.reset();
}

rhi::shader::Shader* RuntimeShaderRegistry::getShader(const ShaderAssetHandle handle) const noexcept
{
    const ShaderSlot* const slot = m_shaders.get(handle);
    return slot != nullptr ? slot->shader.get() : nullptr;
}

const RDGShaderBindingTable* RuntimeShaderRegistry::getBindingTable(const ShaderAssetHandle handle) const noexcept
{
    const ShaderSlot* const slot = m_shaders.get(handle);
    return slot != nullptr ? &slot->bindings : nullptr;
}

gp::UInt32 RuntimeShaderRegistry::getGeneration(const ShaderAssetHandle handle) const noexcept
{
    const ShaderSlot* const slot = m_shaders.get(handle);
    return slot != nullptr ? slot->generation : 0u;
}

ShaderPermutationSetHandle RuntimeShaderRegistry::registerPermutationSet(
    const gp::StringView debugName, const gp::UInt32 permutationCount
) noexcept
{
    if (permutationCount == 0u || permutationCount > kMaxShaderPermutationsPerSet)
    {
        return ShaderPermutationSetHandle::invalid();
    }
    PermutationSetSlot slot{};
    slot.debugName = gp::String(debugName);
    slot.shaders.resize(permutationCount);
    return m_permutationSets.emplace(std::move(slot));
}

bool RuntimeShaderRegistry::setPermutationShader(
    const ShaderPermutationSetHandle set, const gp::UInt32 permutationId, const ShaderAssetHandle shader
) noexcept
{
    PermutationSetSlot* const slot = m_permutationSets.get(set);
    if (slot == nullptr || permutationId >= static_cast<gp::UInt32>(slot->shaders.size()))
    {
        return false;
    }
    if (shader.isValid() && m_shaders.get(shader) == nullptr)
    {
        return false;
    }
    const bool wasValid = slot->shaders[permutationId].isValid();
    const bool isNowValid = shader.isValid();
    slot->shaders[permutationId] = shader;
    if (!wasValid && isNowValid)
    {
        ++slot->populatedCount;
    }
    else if (wasValid && !isNowValid)
    {
        --slot->populatedCount;
    }
    return true;
}

ShaderAssetHandle RuntimeShaderRegistry::getPermutationShader(
    const ShaderPermutationSetHandle set, const gp::UInt32 permutationId
) const noexcept
{
    const PermutationSetSlot* const slot = m_permutationSets.get(set);
    if (slot == nullptr || permutationId >= static_cast<gp::UInt32>(slot->shaders.size()))
    {
        return ShaderAssetHandle::invalid();
    }
    return slot->shaders[permutationId];
}

bool RuntimeShaderRegistry::unregisterPermutationSet(const ShaderPermutationSetHandle set) noexcept
{
    return m_permutationSets.erase(set);
}

bool RuntimeShaderRegistry::getPermutationSetInfo(
    const ShaderPermutationSetHandle set, ShaderPermutationSetInfo& outInfo
) const noexcept
{
    const PermutationSetSlot* const slot = m_permutationSets.get(set);
    if (slot == nullptr)
    {
        return false;
    }
    outInfo.handle = set;
    outInfo.debugName = slot->debugName.view();
    outInfo.totalPermutations = static_cast<gp::UInt32>(slot->shaders.size());
    outInfo.populatedPermutations = slot->populatedCount;
    return true;
}

void RuntimeShaderRegistry::listPermutationSets(gp::Vector<ShaderPermutationSetInfo>& outSets) const noexcept
{
    m_permutationSets.forEach(
        [&outSets](const ShaderPermutationSetHandle handle, const PermutationSetSlot& slot) noexcept -> void
    {
        ShaderPermutationSetInfo info{};
        info.handle = handle;
        info.debugName = slot.debugName.view();
        info.totalPermutations = static_cast<gp::UInt32>(slot.shaders.size());
        info.populatedPermutations = slot.populatedCount;
        outSets.pushBack(info);
    }
    );
}

}   // namespace gp::rdg
