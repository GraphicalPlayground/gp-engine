// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "validation/RDGValidation.hpp"
#include "builder/RDGBuilder.hpp"
#include "builder/RDGPass.hpp"
#include "diagnostics/AssertionMacros.hpp"

namespace gp::rdg
{

namespace
{

/// @brief Checks whether any edge of `edges` addresses the resource.
/// @param[in] edges Frozen read or write slice of a pass.
/// @param[in] resourceKind Category of the resource.
/// @param[in] resourceIndex Frame-local node index of the resource.
/// @return True on the first matching edge.
[[nodiscard]] bool containsResource(
    const gp::ConstVectorView<RDGResourceAccessEdge> edges,
    const RDGResourceKind resourceKind,
    const gp::UInt32 resourceIndex
) noexcept
{
    for (const RDGResourceAccessEdge& edge: edges)
    {
        if (edge.resourceKind == resourceKind && edge.resourceIndex == resourceIndex)
        {
            return true;
        }
    }
    return false;
}

/// @brief Returns the diagnostic name of a resource node, for check messages.
/// @param[in] builder Builder owning the node tables.
/// @param[in] resourceKind Category of the resource.
/// @param[in] resourceIndex Frame-local node index of the resource.
/// @return The interned name's C string, or `"<unknown>"` if the node does not exist.
[[nodiscard, maybe_unused]] const char* getResourceName(
    const RDGBuilder& builder, const RDGResourceKind resourceKind, const gp::UInt32 resourceIndex
) noexcept
{
    const gp::UInt16 epoch = builder.getGraphEpoch();
    switch (resourceKind)
    {
    case RDGResourceKind::Texture:
        if (const RDGTextureNode* const node = builder.getTextureNode(RDGTextureHandle::make(resourceIndex, epoch)))
        {
            return node->name.baseCString();
        }
        break;
    case RDGResourceKind::Buffer:
        if (const RDGBufferNode* const node = builder.getBufferNode(RDGBufferHandle::make(resourceIndex, epoch)))
        {
            return node->name.baseCString();
        }
        break;
    case RDGResourceKind::AccelStruct:
        if (const RDGAccelStructNode* const node =
                builder.getAccelStructNode(RDGAccelStructHandle::make(resourceIndex, epoch)))
        {
            return node->name.baseCString();
        }
        break;
    default:
        break;
    }
    return "<unknown>";
}

}   // namespace

bool isResourceDeclaredByPass(
    const RDGPassNode& pass, const RDGResourceKind resourceKind, const gp::UInt32 resourceIndex
) noexcept
{
    return containsResource(pass.reads, resourceKind, resourceIndex) ||
           containsResource(pass.writes, resourceKind, resourceIndex);
}

bool checkResourceDeclaredByPass(
    const RDGBuilder& builder,
    const RDGPassNode& pass,
    const RDGResourceKind resourceKind,
    const gp::UInt32 resourceIndex
) noexcept
{
    const bool isDeclared = isResourceDeclaredByPass(pass, resourceKind, resourceIndex);
    GP_CHECKF(
        isDeclared,
        "RDG pass '%s' resolved resource '%s' (kind %u, index %u) it never declared in its setup callback.",
        pass.name.baseCString(),
        getResourceName(builder, resourceKind, resourceIndex),
        static_cast<gp::UInt32>(resourceKind),
        resourceIndex
    );
    return isDeclared;
}

}   // namespace gp::rdg
