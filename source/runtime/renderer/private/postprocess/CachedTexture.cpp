// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "postprocess/CachedTexture.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"

namespace gp::renderer
{

gp::rdg::RDGTextureHandle CachedTexture::import(
    gp::rdg::RDGBuilder& builder,
    const rhi::resource::TextureCreateDesc& desc,
    const gp::UInt64 inputHash,
    bool& outNeedsFill
) noexcept
{
    outNeedsFill = false;
    if (!rhi::hasValidDynamicRHI())
    {
        return gp::rdg::RDGTextureHandle{};
    }
    const bool fits = m_texture.isValid() && m_texture->getDesc().extent == desc.extent;
    if (!fits)
    {
        rhi::resource::TextureCreateDesc persistentDesc = desc;
        persistentDesc.setInitialState(rhi::sync::ResourceAccess::SRVCompute);
        m_texture = rhi::command::getImmediateCommandList().createTexture(persistentDesc);
        if (!m_texture.isValid())
        {
            return gp::rdg::RDGTextureHandle{};
        }
    }
    outNeedsFill = !fits || m_inputHash != inputHash;
    m_inputHash = inputHash;
    return builder.importExternalTexture(
        desc.debugName, m_texture.get(), rhi::sync::ResourceAccess::SRVCompute, rhi::sync::ResourceAccess::SRVCompute
    );
}

void CachedTexture::release() noexcept
{
    m_texture = rhi::resource::TextureRef{};
    m_inputHash = 0u;
}

gp::UInt64 CachedTexture::hashInputs(const void* const data, const gp::USize size) noexcept
{
    const gp::UInt8* const bytes = static_cast<const gp::UInt8*>(data);
    gp::UInt64 hash = 14695981039346656037ull;
    for (gp::USize i = 0u; i < size; ++i)
    {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    return hash;
}

}   // namespace gp::renderer
