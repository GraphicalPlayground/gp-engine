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

}   // namespace gp::rdg
