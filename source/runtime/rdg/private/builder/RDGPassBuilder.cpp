// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGPassBuilder.hpp"
#include "builder/RDGBuilder.hpp"
#include "builder/RDGPass.hpp"
#include "core/RDGTypes.hpp"
#include "diagnostics/Assert.hpp"   // IWYU pragma: keep
#include "resources/RDGResources.hpp"
#include "RHIPixelFormat.hpp"
#include "shaders/RDGShaderBindingTable.hpp"

namespace gp::rdg
{

namespace
{

using rhi::sync::ResourceAccess;
using rhi::sync::SubresourceRange;

/// @brief Checks whether two range components address at least one common index (`kAllSubresources` matches all).
[[nodiscard]] constexpr bool isComponentOverlapping(const gp::UInt16 lhs, const gp::UInt16 rhs) noexcept
{
    return lhs == rhs || lhs == SubresourceRange::kAllSubresources || rhs == SubresourceRange::kAllSubresources;
}

/// @brief Checks whether two subresource ranges share at least one (mip, slice, plane) subresource.
[[nodiscard]] constexpr bool isRangeOverlapping(const SubresourceRange& lhs, const SubresourceRange& rhs) noexcept
{
    return isComponentOverlapping(lhs.mipIndex, rhs.mipIndex) &&
           isComponentOverlapping(lhs.arraySlice, rhs.arraySlice) &&
           isComponentOverlapping(lhs.planeSlice, rhs.planeSlice);
}

/// @brief Checks whether two subresource ranges are component-wise identical.
[[nodiscard]] constexpr bool isRangeEqual(const SubresourceRange& lhs, const SubresourceRange& rhs) noexcept
{
    return lhs.mipIndex == rhs.mipIndex && lhs.arraySlice == rhs.arraySlice && lhs.planeSlice == rhs.planeSlice;
}

/// @brief Checks whether `access` is a non-empty subset of the read-only states.
[[nodiscard]] constexpr bool isReadAccess(const ResourceAccess access) noexcept
{
    return access != ResourceAccess::Unknown && (access & ~ResourceAccess::ReadOnlyMask) == ResourceAccess::None;
}

/// @brief Checks whether `access` contains a writable state and nothing outside the known access bits.
[[nodiscard]] constexpr bool isWriteAccess(const ResourceAccess access) noexcept
{
    return (access & ResourceAccess::WritableMask) != ResourceAccess::None &&
           (access & ~ResourceAccess::Mask) == ResourceAccess::None;
}

/// @brief Builds a whole-resource edge for `kind` / `index`.
[[nodiscard]] constexpr RDGResourceAccessEdge makeEdge(
    const RDGResourceKind kind,
    const gp::UInt32 index,
    const ResourceAccess access,
    const RDGEdgeFlags flags = RDGEdgeFlags::None,
    const SubresourceRange range = {}
) noexcept
{
    RDGResourceAccessEdge edge{};
    edge.resourceIndex = index;
    edge.resourceKind = kind;
    edge.flags = flags;
    edge.subresource = range;
    edge.access = access;
    return edge;
}

/// @brief Builds the edge a view declares on its parent resource.
/// @details Buffers are always declared whole. Textures narrow to one mip and one slice when the view covers exactly
///          one; a wider range widens to the whole axis, the only multi-index range `SubresourceRange` expresses.
/// @param[in] view View node of the active graph.
/// @param[in] access Access to declare.
/// @return Edge on the view's parent resource.
[[nodiscard]] RDGResourceAccessEdge makeViewEdge(const RDGViewNode& view, const ResourceAccess access) noexcept
{
    if (view.parentKind != RDGResourceKind::Texture)
    {
        return makeEdge(view.parentKind, view.parentIndex, access);
    }
    const rhi::view::ViewDesc::Texture& texture =
        view.desc.isSRV() ? static_cast<const rhi::view::ViewDesc::Texture&>(view.desc.texture.srv)
                          : static_cast<const rhi::view::ViewDesc::Texture&>(view.desc.texture.uav);
    const gp::UInt32 mip = (texture.mipRange.num == 1u) ? texture.mipRange.first : SubresourceRange::kAllSubresources;
    const gp::UInt32 slice =
        (texture.arrayRange.num == 1u) ? texture.arrayRange.first : SubresourceRange::kAllSubresources;
    return makeEdge(
        RDGResourceKind::Texture,
        view.parentIndex,
        access,
        RDGEdgeFlags::None,
        SubresourceRange(mip, slice, SubresourceRange::kAllSubresources)
    );
}

}   // namespace

RDGTextureHandle RDGPassBuilder::createTexture(const gp::Name name, const rhi::resource::TextureDesc& desc) noexcept
{
    return m_builder.createTexture(name, desc);
}

RDGBufferHandle RDGPassBuilder::createBuffer(const gp::Name name, const rhi::resource::BufferDesc& desc) noexcept
{
    return m_builder.createBuffer(name, desc);
}

RDGSRVHandle RDGPassBuilder::createSRV(const RDGTextureHandle texture, const rhi::view::ViewDesc& desc) noexcept
{
    return m_builder.createSRV(texture, desc);
}

RDGSRVHandle RDGPassBuilder::createSRV(const RDGBufferHandle buffer, const rhi::view::ViewDesc& desc) noexcept
{
    return m_builder.createSRV(buffer, desc);
}

RDGUAVHandle RDGPassBuilder::createUAV(const RDGTextureHandle texture, const rhi::view::ViewDesc& desc) noexcept
{
    return m_builder.createUAV(texture, desc);
}

RDGUAVHandle RDGPassBuilder::createUAV(const RDGBufferHandle buffer, const rhi::view::ViewDesc& desc) noexcept
{
    return m_builder.createUAV(buffer, desc);
}

bool RDGPassBuilder::readTexture(
    const RDGTextureHandle texture, const ResourceAccess access, const SubresourceRange range
) noexcept
{
    if (m_builder.getTextureNode(texture) == nullptr)
    {
        return reject();
    }
    return addEdge(makeEdge(RDGResourceKind::Texture, texture.getIndex(), access, RDGEdgeFlags::None, range), false);
}

bool RDGPassBuilder::writeTexture(
    const RDGTextureHandle texture, const ResourceAccess access, const SubresourceRange range
) noexcept
{
    if (m_builder.getTextureNode(texture) == nullptr)
    {
        return reject();
    }
    return addEdge(makeEdge(RDGResourceKind::Texture, texture.getIndex(), access, RDGEdgeFlags::None, range), true);
}

bool RDGPassBuilder::writeRenderTarget(
    const gp::UInt32 slotIndex,
    const RDGTextureHandle texture,
    const rhi::command::RenderTargetLoadAction loadAction,
    const rhi::command::RenderTargetStoreAction storeAction,
    const gp::UInt32 mipIndex,
    const gp::UInt32 arraySlice,
    const RDGTextureHandle resolveTarget
) noexcept
{
    const bool isRaster = (m_pass.flags & RDGPassFlags::Raster) != RDGPassFlags::None;
    const bool isSlotInRange = slotIndex < rhi::kMaxSimultaneousRenderTargets;
    GP_CHECKF(isRaster, "RDGPassBuilder::writeRenderTarget() requires RDGPassFlags::Raster.");
    GP_CHECKF(isSlotInRange, "RDGPassBuilder::writeRenderTarget() slot=%u out of range.", slotIndex);
    if (!isRaster || !isSlotInRange)
    {
        return reject();
    }

    const bool isSlotFree = !m_pass.colorTargets[slotIndex].isValid();
    GP_CHECKF(isSlotFree, "RDGPassBuilder::writeRenderTarget() slot=%u bound twice.", slotIndex);
    const bool isMipInRange = mipIndex <= 0xFFu;
    GP_CHECKF(isMipInRange, "RDGPassBuilder::writeRenderTarget() mip=%u exceeds RenderPassInfo range.", mipIndex);
    if (!isSlotFree || !isMipInRange || m_builder.getTextureNode(texture) == nullptr)
    {
        return reject();
    }

    const bool isAllSlices = arraySlice == 0xFFFFFFFFu;
    const SubresourceRange range(
        mipIndex, isAllSlices ? SubresourceRange::kAllSubresources : arraySlice, SubresourceRange::kAllSubresources
    );
    if (!addEdge(
            makeEdge(
                RDGResourceKind::Texture, texture.getIndex(), ResourceAccess::RTV, RDGEdgeFlags::RenderTarget, range
            ),
            true
        ))
    {
        return false;
    }

    if (resolveTarget.isValid())
    {
        if (m_builder.getTextureNode(resolveTarget) == nullptr)
        {
            return reject();
        }
        const RDGResourceAccessEdge resolveEdge = makeEdge(
            RDGResourceKind::Texture, resolveTarget.getIndex(), ResourceAccess::ResolveDst, RDGEdgeFlags::RenderTarget
        );
        if (!addEdge(resolveEdge, true))
        {
            return false;
        }
    }

    rhi::command::RenderPassInfo::ColorEntry& entry = m_pass.renderPassInfo.colorRenderTargets[slotIndex];
    entry.action = rhi::command::makeRenderTargetActions(loadAction, storeAction);
    entry.mipIndex = static_cast<gp::UInt8>(mipIndex);
    entry.arraySlice = isAllSlices ? -1 : static_cast<gp::Int32>(arraySlice);
    m_pass.colorTargets[slotIndex] = texture;
    m_pass.colorResolveTargets[slotIndex] = resolveTarget;
    return true;
}

bool RDGPassBuilder::writeDepthStencil(
    const RDGTextureHandle depthTexture,
    const rhi::command::RenderTargetLoadAction depthLoad,
    const rhi::command::RenderTargetStoreAction depthStore,
    const rhi::command::RenderTargetLoadAction stencilLoad,
    const rhi::command::RenderTargetStoreAction stencilStore,
    const rhi::resource::ExclusiveDepthStencil access
) noexcept
{
    const bool isRaster = (m_pass.flags & RDGPassFlags::Raster) != RDGPassFlags::None;
    const bool isUnbound = !m_pass.depthStencilTarget.isValid();
    const bool isUsingAnyPlane = access.isUsingDepthStencil();
    GP_CHECKF(isRaster, "RDGPassBuilder::writeDepthStencil() requires RDGPassFlags::Raster.");
    GP_CHECKF(isUnbound, "RDGPassBuilder::writeDepthStencil() depth-stencil attachment bound twice.");
    GP_CHECKF(isUsingAnyPlane, "RDGPassBuilder::writeDepthStencil() access uses neither depth nor stencil.");
    if (!isRaster || !isUnbound || !isUsingAnyPlane)
    {
        return reject();
    }

    const RDGTextureNode* const node = m_builder.getTextureNode(depthTexture);
    if (node == nullptr)
    {
        return reject();
    }

    const bool hasStencil = rhi::isStencilFormat(node->desc.format);
    bool isRecorded = true;
    access.enumerateSubresources(
        [this, depthTexture, hasStencil, &isRecorded](const ResourceAccess planeAccess, const gp::UInt16 plane) -> void
    {
        if (!isRecorded || (plane == SubresourceRange::kStencilPlaneSlice && !hasStencil))
        {
            return;
        }
        const bool isWrite = (planeAccess & ResourceAccess::DSVWrite) != ResourceAccess::None;
        const SubresourceRange range(SubresourceRange::kAllSubresources, SubresourceRange::kAllSubresources, plane);
        isRecorded = addEdge(
            makeEdge(RDGResourceKind::Texture, depthTexture.getIndex(), planeAccess, RDGEdgeFlags::DepthStencil, range),
            isWrite
        );
    }
    );
    if (!isRecorded)
    {
        return false;
    }

    rhi::command::RenderPassInfo::DepthStencilEntry& entry = m_pass.renderPassInfo.depthStencilRenderTarget;
    entry.action = rhi::command::makeDepthStencilTargetActions(
        rhi::command::makeRenderTargetActions(depthLoad, depthStore),
        rhi::command::makeRenderTargetActions(stencilLoad, stencilStore)
    );
    entry.exclusiveDepthStencil = access;
    m_pass.depthStencilTarget = depthTexture;
    return true;
}

bool RDGPassBuilder::readBuffer(const RDGBufferHandle buffer, const ResourceAccess access) noexcept
{
    if (m_builder.getBufferNode(buffer) == nullptr)
    {
        return reject();
    }
    return addEdge(makeEdge(RDGResourceKind::Buffer, buffer.getIndex(), access), false);
}

bool RDGPassBuilder::writeBuffer(const RDGBufferHandle buffer, const ResourceAccess access) noexcept
{
    if (m_builder.getBufferNode(buffer) == nullptr)
    {
        return reject();
    }
    return addEdge(makeEdge(RDGResourceKind::Buffer, buffer.getIndex(), access), true);
}

bool RDGPassBuilder::useIndirectArgsBuffer(const RDGBufferHandle buffer) noexcept
{
    if (m_builder.getBufferNode(buffer) == nullptr)
    {
        return reject();
    }
    return addEdge(
        makeEdge(RDGResourceKind::Buffer, buffer.getIndex(), ResourceAccess::IndirectArgs, RDGEdgeFlags::IndirectArgs),
        false
    );
}

bool RDGPassBuilder::readSRV(const RDGSRVHandle srv, const ResourceAccess access) noexcept
{
    const RDGViewNode* const view = srv.isValid() ? m_builder.getViewNode(srv) : nullptr;
    if (view == nullptr)
    {
        return reject();
    }
    return addEdge(makeViewEdge(*view, access), false);
}

bool RDGPassBuilder::writeUAV(const RDGUAVHandle uav, const ResourceAccess access) noexcept
{
    const RDGViewNode* const view = uav.isValid() ? m_builder.getViewNode(uav) : nullptr;
    if (view == nullptr)
    {
        return reject();
    }
    return addEdge(makeViewEdge(*view, access), true);
}

bool RDGPassBuilder::declareShaderParameterTable(
    const RDGShaderParameterTable table,
    const void* const params,
    const RDGShaderBindingTable* const shaderBindings,
    const RDGNullParameterPolicy nullPolicy
) noexcept
{
    const bool isCompute = (m_pass.flags & (RDGPassFlags::Compute | RDGPassFlags::AsyncCompute)) != RDGPassFlags::None;
    const ResourceAccess srvAccess = isCompute ? ResourceAccess::SRVCompute : ResourceAccess::SRVGraphics;
    const ResourceAccess uavAccess = isCompute ? ResourceAccess::UAVCompute : ResourceAccess::UAVGraphics;
    const gp::UInt8* const bytes = static_cast<const gp::UInt8*>(params);

    bool isValid = true;
    for (const RDGShaderParameterMember& member: table)
    {
        if (member.kind == RDGShaderParameterKind::Constants ||
            (shaderBindings != nullptr && shaderBindings->findByHash(member.nameHash) == nullptr))
        {
            continue;
        }

        RDGSRVHandle srv{};
        RDGUAVHandle uav{};
        RDGTextureHandle texture{};
        rhi::pipeline::SamplerState* sampler = nullptr;
        bool isRecorded = false;
        bool isNull = false;
        switch (member.kind)
        {
        case RDGShaderParameterKind::BufferSRV:
        case RDGShaderParameterKind::TextureSRV:
        {
            gp::memory::copyMemory(&srv, bytes + member.offset, sizeof(srv));
            isNull = !srv.isValid();
            const RDGViewNode* const view = srv.isValid() ? m_builder.getViewNode(srv) : nullptr;
            const RDGResourceKind expected =
                (member.kind == RDGShaderParameterKind::BufferSRV) ? RDGResourceKind::Buffer : RDGResourceKind::Texture;
            isRecorded = view != nullptr && view->parentKind == expected && readSRV(srv, srvAccess);
            break;
        }
        case RDGShaderParameterKind::BufferUAV:
        case RDGShaderParameterKind::TextureUAV:
        {
            gp::memory::copyMemory(&uav, bytes + member.offset, sizeof(uav));
            isNull = !uav.isValid();
            const RDGViewNode* const view = uav.isValid() ? m_builder.getViewNode(uav) : nullptr;
            const RDGResourceKind expected =
                (member.kind == RDGShaderParameterKind::BufferUAV) ? RDGResourceKind::Buffer : RDGResourceKind::Texture;
            isRecorded = view != nullptr && view->parentKind == expected && writeUAV(uav, uavAccess);
            break;
        }
        case RDGShaderParameterKind::Texture:
            gp::memory::copyMemory(&texture, bytes + member.offset, sizeof(texture));
            isNull = !texture.isValid();
            isRecorded = texture.isValid() && readTexture(texture, srvAccess);
            break;
        case RDGShaderParameterKind::Sampler:
            gp::memory::copyMemory(&sampler, bytes + member.offset, sizeof(rhi::pipeline::SamplerState*));
            isNull = sampler == nullptr;
            isRecorded = !isNull;
            break;
        default:
            break;
        }

        if (isNull && nullPolicy == RDGNullParameterPolicy::Skip)
        {
            continue;
        }
        // A null member is reported once here by name; the handle lookups above are skipped for it.
        GP_CHECKF(
            isRecorded, "Shader parameter '%s' is used by the shader but null or of the wrong kind.", member.name
        );
        if (!isRecorded)
        {
            isValid = reject();
        }
    }
    return isValid;
}

RDGPassFlags RDGPassBuilder::getPassFlags() const noexcept
{
    return m_pass.flags;
}

bool RDGPassBuilder::readAccelerationStructure(const RDGAccelStructHandle bvh) noexcept
{
    if (m_builder.getAccelStructNode(bvh) == nullptr)
    {
        return reject();
    }
    return addEdge(makeEdge(RDGResourceKind::AccelStruct, bvh.getIndex(), ResourceAccess::BVHRead), false);
}

bool RDGPassBuilder::writeAccelerationStructure(const RDGAccelStructHandle bvh) noexcept
{
    if (m_builder.getAccelStructNode(bvh) == nullptr)
    {
        return reject();
    }
    return addEdge(makeEdge(RDGResourceKind::AccelStruct, bvh.getIndex(), ResourceAccess::BVHWrite), true);
}

bool RDGPassBuilder::addEdge(const RDGResourceAccessEdge& edge, const bool isWrite) noexcept
{
    const bool isAccessValid = isWrite ? isWriteAccess(edge.access) : isReadAccess(edge.access);
    GP_CHECKF(
        isAccessValid,
        "RDG pass access=0x%x is not a valid %s access.",
        static_cast<gp::UInt32>(edge.access),
        isWrite ? "write" : "read"
    );
    if (!isAccessValid)
    {
        return reject();
    }

    // Linear scan: a pass declares a handful of edges, so this beats any hashed lookup.
    for (gp::UInt32 list = 0u; list < 2u; ++list)
    {
        const bool isWriteList = list == 1u;
        RDGBuilder::NodeTable<RDGResourceAccessEdge>& pending =
            isWriteList ? m_builder.m_pendingWrites : m_builder.m_pendingReads;
        for (gp::UInt32 i = 0u; i < pending.count; ++i)
        {
            RDGResourceAccessEdge& existing = pending.data[i];
            if (existing.resourceKind != edge.resourceKind || existing.resourceIndex != edge.resourceIndex ||
                !isRangeOverlapping(existing.subresource, edge.subresource))
            {
                continue;
            }

            const bool isSameRange = isRangeEqual(existing.subresource, edge.subresource);
            if (!isWrite && !isWriteList && isSameRange)
            {
                existing.access = existing.access | edge.access;
                existing.flags = existing.flags | edge.flags;
                return true;
            }
            if (isWrite && isWriteList && isSameRange && existing.access == edge.access)
            {
                existing.flags = existing.flags | edge.flags;
                return true;
            }
            if (!isWrite && !isWriteList)
            {
                // Partially overlapping reads are compatible; keep scanning for a conflicting write.
                continue;
            }

            GP_CHECKF(
                false,
                "RDG pass declares conflicting accesses (0x%x vs 0x%x) on %s index=%u.",
                static_cast<gp::UInt32>(existing.access),
                static_cast<gp::UInt32>(edge.access),
                toStringView(edge.resourceKind).data(),
                edge.resourceIndex
            );
            return reject();
        }
    }

    RDGResourceAccessEdge* const slot = m_builder.appendPendingEdge(isWrite);
    if (slot == nullptr)
    {
        return reject();
    }
    *slot = edge;
    return true;
}

bool RDGPassBuilder::reject() noexcept
{
    m_pass.hasValidationError = true;
    return false;
}

}   // namespace gp::rdg
