// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "validation/RDGClobber.hpp"
#include "builder/RDGBuilder.hpp"
#include "console/AutoConsoleVariable.hpp"
#include "core/ResourceTypes.hpp"
#include "RHIPixelFormat.hpp"
#include "templates/NumericLimits.hpp"
#include "transfer/RDGClearPasses.hpp"

namespace gp::rdg
{

namespace
{

gp::console::AutoConsoleVariable<gp::Int32> g_cvarRDGClobberResources(
    "r.RDG.ClobberResources",
    0,
    "0: leave new transient RDG resources uninitialized; 1: fill each new UAV-capable transient with 0xDEADBEEF " "(integer formats, buffers) or NaN (other formats) so reads before the first write show up.",
    gp::console::ConsoleVarFlags::RenderThreadSafe
);

}   // namespace

bool isClobberResourcesEnabled() noexcept
{
    return g_cvarRDGClobberResources.getValueOnAnyThread() != 0;
}

gp::math::Vector4<gp::Float32> getClobberFloatValue() noexcept
{
    return gp::math::Vector4<gp::Float32>(gp::NumericLimits<gp::Float32>::quietNaN());
}

gp::UInt32 addClobberPasses(RDGBuilder& builder, const RDGTextureHandle texture) noexcept
{
    const RDGTextureNode* const node = builder.getTextureNode(texture);
    if (node == nullptr)
    {
        return 0u;
    }
    const rhi::resource::TextureDesc& desc = node->desc;
    const bool isUavCapable =
        (desc.flags & rhi::resource::TextureCreateFlags::UAV) != rhi::resource::TextureCreateFlags::None;
    if (!isUavCapable || desc.numSamples > 1u)
    {
        return 0u;
    }

    const rhi::PixelFormat viewFormat = (desc.uavFormat != rhi::PixelFormat::Unknown) ? desc.uavFormat : desc.format;
    const bool isInteger = rhi::isIntegerFormat(viewFormat);
    const gp::UInt32 mipCount = desc.numMips;
    gp::UInt32 addedCount = 0u;
    for (gp::UInt32 mip = 0u; mip < mipCount; ++mip)
    {
        const RDGPassHandle pass =
            isInteger ? addClearUavPass(builder, texture, rhi::resource::UIntVector4(kClobberUIntValue), mip)
                      : addClearUavPass(builder, texture, getClobberFloatValue(), mip);
        addedCount += pass.isValid() ? 1u : 0u;
    }
    return addedCount;
}

gp::UInt32 addClobberPasses(RDGBuilder& builder, const RDGBufferHandle buffer) noexcept
{
    const RDGBufferNode* const node = builder.getBufferNode(buffer);
    if (node == nullptr ||
        (node->desc.usage & rhi::resource::BufferUsageFlags::UnorderedAccess) == rhi::resource::BufferUsageFlags::None)
    {
        return 0u;
    }
    return addClearUavPass(builder, buffer, kClobberUIntValue).isValid() ? 1u : 0u;
}

}   // namespace gp::rdg
