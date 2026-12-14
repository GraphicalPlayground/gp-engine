// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "transfer/RDGClearPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "core/ResourceTypes.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "RHIPixelFormat.hpp"
#include "views/ViewDesc.hpp"
#include <type_traits>

namespace gp::rdg
{

namespace
{

using rhi::sync::ResourceAccess;

/// @brief Pass data of a buffer clear.
struct ClearBufferPassData
{
    RDGUAVHandle uav{};
    gp::UInt32 value{ 0u };
};

/// @brief Pass data of a texture clear (`InValue` is `UIntVector4` or `Vector4<Float32>`).
template <typename InValue>
struct ClearTexturePassData
{
    RDGUAVHandle uav{};
    InValue value{};
};

/// @brief Builds a UAV descriptor covering the whole buffer, with the view type its usage flags allow.
/// @param[in] desc Descriptor of the buffer to clear.
/// @return Structured view (buffer stride), raw view, or typed `R32_UInt` view.
[[nodiscard]] rhi::view::ViewDesc makeWholeBufferUavDesc(const rhi::resource::BufferDesc& desc) noexcept
{
    using rhi::resource::BufferUsageFlags;
    if ((desc.usage & BufferUsageFlags::StructuredBuffer) != BufferUsageFlags::None)
    {
        return rhi::view::ViewDesc::createBufferUAV()
            .setType(rhi::view::BufferViewType::Structured)
            .setStride(desc.stride)
            .asViewDesc();
    }
    if ((desc.usage & BufferUsageFlags::ByteAddressBuffer) != BufferUsageFlags::None)
    {
        return rhi::view::ViewDesc::createBufferUAV().setType(rhi::view::BufferViewType::Raw).asViewDesc();
    }
    return rhi::view::ViewDesc::createBufferUAV()
        .setType(rhi::view::BufferViewType::Typed)
        .setFormat(rhi::PixelFormat::R32_UInt)
        .asViewDesc();
}

/// @brief Records `clearUAVUint` or `clearUAVFloat` for a texture clear, picked by the value type.
/// @param[in] ctx Execution context of the clear pass.
/// @param[in] passData Pass data holding the UAV and the value.
template <typename InValue>
void recordTextureClear(const RDGPassExecutionContext& ctx, const ClearTexturePassData<InValue>& passData) noexcept
{
    rhi::view::UnorderedAccessView* const uav = ctx.resources.getUAV(passData.uav);
    if constexpr (std::is_same_v<InValue, rhi::resource::UIntVector4>)
    {
        ctx.cmdList.clearUAVUint(uav, passData.value);
    }
    else
    {
        ctx.cmdList.clearUAVFloat(uav, passData.value);
    }
}

/// @brief Shared implementation of both texture overloads of `addClearUavPass`.
/// @param[in,out] builder Graph builder with an active graph.
/// @param[in] texture Texture to clear.
/// @param[in] value Clear value.
/// @param[in] mipIndex Mip level to clear.
/// @param[in] extraFlags Flags added to `Compute`.
/// @return Handle of the clear pass, or invalid on failure.
template <typename InValue>
[[nodiscard]] RDGPassHandle addClearTexturePass(
    RDGBuilder& builder,
    const RDGTextureHandle texture,
    const InValue& value,
    const gp::UInt32 mipIndex,
    const RDGPassFlags extraFlags
) noexcept
{
    const RDGTextureNode* const node = builder.getTextureNode(texture);
    if (node == nullptr || mipIndex >= node->desc.numMips)
    {
        return RDGPassHandle::invalid();
    }
    const RDGUAVHandle uav = builder.createUAV(
        texture,
        rhi::view::ViewDesc::createTextureUAV()
            .setDimension(node->desc.dimension)
            .setMipLevel(static_cast<gp::UInt8>(mipIndex))
            .asViewDesc()
    );
    if (!uav.isValid())
    {
        return RDGPassHandle::invalid();
    }

    return builder.addPass<ClearTexturePassData<InValue>>(
        "ClearTextureUAV",
        RDGPassFlags::Compute | extraFlags,
        [texture, uav, value, mipIndex](RDGPassBuilder& passBuilder, ClearTexturePassData<InValue>& passData) -> void
    {
        const rhi::sync::SubresourceRange mipRange(
            mipIndex, rhi::sync::SubresourceRange::kAllSubresources, rhi::sync::SubresourceRange::kAllSubresources
        );
        static_cast<void>(passBuilder.writeTexture(texture, ResourceAccess::UAVCompute, mipRange));
        passData.uav = uav;
        passData.value = value;
    },
        [](const RDGPassExecutionContext& ctx, const ClearTexturePassData<InValue>& passData) -> void
    {
        recordTextureClear(ctx, passData);
    }
    );
}

}   // namespace

RDGPassHandle addClearUavPass(
    RDGBuilder& builder, const RDGBufferHandle buffer, const gp::UInt32 value, const RDGPassFlags extraFlags
) noexcept
{
    const RDGBufferNode* const node = builder.getBufferNode(buffer);
    if (node == nullptr)
    {
        return RDGPassHandle::invalid();
    }
    const RDGUAVHandle uav = builder.createUAV(buffer, makeWholeBufferUavDesc(node->desc));
    if (!uav.isValid())
    {
        return RDGPassHandle::invalid();
    }

    return builder.addPass<ClearBufferPassData>(
        "ClearBufferUAV",
        RDGPassFlags::Compute | extraFlags,
        [buffer, uav, value](RDGPassBuilder& passBuilder, ClearBufferPassData& passData) -> void
    {
        static_cast<void>(passBuilder.writeBuffer(buffer, ResourceAccess::UAVCompute));
        passData.uav = uav;
        passData.value = value;
    },
        [](const RDGPassExecutionContext& ctx, const ClearBufferPassData& passData) -> void
    {
        ctx.cmdList.clearUAVUint(ctx.resources.getUAV(passData.uav), rhi::resource::UIntVector4(passData.value));
    }
    );
}

RDGPassHandle addClearUavPass(
    RDGBuilder& builder,
    const RDGTextureHandle texture,
    const rhi::resource::UIntVector4& value,
    const gp::UInt32 mipIndex,
    const RDGPassFlags extraFlags
) noexcept
{
    return addClearTexturePass(builder, texture, value, mipIndex, extraFlags);
}

RDGPassHandle addClearUavPass(
    RDGBuilder& builder,
    const RDGTextureHandle texture,
    const gp::math::Vector4<gp::Float32>& value,
    const gp::UInt32 mipIndex,
    const RDGPassFlags extraFlags
) noexcept
{
    return addClearTexturePass(builder, texture, value, mipIndex, extraFlags);
}

}   // namespace gp::rdg
