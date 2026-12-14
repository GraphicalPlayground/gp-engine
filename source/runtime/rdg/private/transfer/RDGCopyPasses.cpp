// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "transfer/RDGCopyPasses.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandList.hpp"
#include "maths/base/Arithmetic.hpp"
#include "resources/RDGResourceResolver.hpp"

namespace gp::rdg
{

namespace
{

using rhi::sync::ResourceAccess;

/// @brief Pass data of a buffer region copy.
struct CopyBufferPassData
{
    RDGBufferHandle source{};
    RDGBufferHandle dest{};
    gp::UInt64 sourceOffset{ 0u };
    gp::UInt64 destOffset{ 0u };
    gp::UInt64 numBytes{ 0u };
};

/// @brief Pass data of a texture copy.
struct CopyTexturePassData
{
    RDGTextureHandle source{};
    RDGTextureHandle dest{};
    rhi::command::CopyTextureInfo copyInfo{};
};

/// @brief Pass data of a buffer-to-texture copy.
struct CopyBufferToTexturePassData
{
    RDGBufferHandle source{};
    RDGTextureHandle dest{};
    gp::UInt64 sourceOffset{ 0u };
    rhi::command::CopyTextureInfo copyInfo{};
};

/// @brief Checks that `[offset, offset + numBytes)` lies inside a buffer of `bufferSize` bytes.
/// @param[in] offset First byte of the range.
/// @param[in] numBytes Range length.
/// @param[in] bufferSize Buffer size in bytes.
/// @return True when the range fits (overflow-safe).
[[nodiscard]] bool
    isRangeInside(const gp::UInt64 offset, const gp::UInt64 numBytes, const gp::UInt64 bufferSize) noexcept
{
    return offset <= bufferSize && numBytes <= bufferSize - offset;
}

}   // namespace

RDGPassHandle addCopyBufferPass(
    RDGBuilder& builder,
    const RDGBufferHandle source,
    const gp::UInt64 sourceOffset,
    const RDGBufferHandle dest,
    const gp::UInt64 destOffset,
    const gp::UInt64 numBytes
) noexcept
{
    const RDGBufferNode* const sourceNode = builder.getBufferNode(source);
    const RDGBufferNode* const destNode = builder.getBufferNode(dest);
    if (sourceNode == nullptr || destNode == nullptr || numBytes == 0u ||
        !isRangeInside(sourceOffset, numBytes, sourceNode->desc.size) ||
        !isRangeInside(destOffset, numBytes, destNode->desc.size))
    {
        return RDGPassHandle::invalid();
    }

    return builder.addPass<CopyBufferPassData>(
        "CopyBuffer",
        RDGPassFlags::Copy,
        [source, sourceOffset, dest, destOffset, numBytes](RDGPassBuilder& passBuilder, CopyBufferPassData& passData)
            -> void
    {
        static_cast<void>(passBuilder.readBuffer(source, ResourceAccess::CopySrc));
        static_cast<void>(passBuilder.writeBuffer(dest, ResourceAccess::CopyDest));
        passData.source = source;
        passData.dest = dest;
        passData.sourceOffset = sourceOffset;
        passData.destOffset = destOffset;
        passData.numBytes = numBytes;
    },
        [](const RDGPassExecutionContext& ctx, const CopyBufferPassData& passData) -> void
    {
        ctx.cmdList.copyBufferRegion(
            ctx.resources.getBuffer(passData.dest),
            passData.destOffset,
            ctx.resources.getBuffer(passData.source),
            passData.sourceOffset,
            passData.numBytes
        );
    }
    );
}

RDGPassHandle addCopyBufferPass(RDGBuilder& builder, const RDGBufferHandle source, const RDGBufferHandle dest) noexcept
{
    const RDGBufferNode* const sourceNode = builder.getBufferNode(source);
    const RDGBufferNode* const destNode = builder.getBufferNode(dest);
    if (sourceNode == nullptr || destNode == nullptr)
    {
        return RDGPassHandle::invalid();
    }
    const gp::UInt64 numBytes = gp::math::min<gp::UInt64>(sourceNode->desc.size, destNode->desc.size);
    return addCopyBufferPass(builder, source, 0u, dest, 0u, numBytes);
}

RDGPassHandle addCopyTexturePass(
    RDGBuilder& builder,
    const RDGTextureHandle source,
    const RDGTextureHandle dest,
    const rhi::command::CopyTextureInfo& copyInfo
) noexcept
{
    if (builder.getTextureNode(source) == nullptr || builder.getTextureNode(dest) == nullptr)
    {
        return RDGPassHandle::invalid();
    }

    return builder.addPass<CopyTexturePassData>(
        "CopyTexture",
        RDGPassFlags::Copy,
        [source, dest, copyInfo](RDGPassBuilder& passBuilder, CopyTexturePassData& passData) -> void
    {
        static_cast<void>(passBuilder.readTexture(source, ResourceAccess::CopySrc));
        static_cast<void>(passBuilder.writeTexture(dest, ResourceAccess::CopyDest));
        passData.source = source;
        passData.dest = dest;
        passData.copyInfo = copyInfo;
    },
        [](const RDGPassExecutionContext& ctx, const CopyTexturePassData& passData) -> void
    {
        ctx.cmdList.copyTexture(
            ctx.resources.getTexture(passData.source), ctx.resources.getTexture(passData.dest), passData.copyInfo
        );
    }
    );
}

RDGPassHandle addCopyBufferToTexturePass(
    RDGBuilder& builder,
    const RDGBufferHandle source,
    const RDGTextureHandle dest,
    const gp::UInt64 sourceOffset,
    const rhi::command::CopyTextureInfo& copyInfo
) noexcept
{
    const RDGBufferNode* const sourceNode = builder.getBufferNode(source);
    if (sourceNode == nullptr || builder.getTextureNode(dest) == nullptr || sourceOffset > sourceNode->desc.size)
    {
        return RDGPassHandle::invalid();
    }

    return builder.addPass<CopyBufferToTexturePassData>(
        "CopyBufferToTexture",
        RDGPassFlags::Copy,
        [source, dest, sourceOffset, copyInfo](RDGPassBuilder& passBuilder, CopyBufferToTexturePassData& passData)
            -> void
    {
        static_cast<void>(passBuilder.readBuffer(source, ResourceAccess::CopySrc));
        static_cast<void>(passBuilder.writeTexture(dest, ResourceAccess::CopyDest));
        passData.source = source;
        passData.dest = dest;
        passData.sourceOffset = sourceOffset;
        passData.copyInfo = copyInfo;
    },
        [](const RDGPassExecutionContext& ctx, const CopyBufferToTexturePassData& passData) -> void
    {
        ctx.cmdList.copyBufferToTexture(
            ctx.resources.getBuffer(passData.source),
            passData.sourceOffset,
            ctx.resources.getTexture(passData.dest),
            passData.copyInfo
        );
    }
    );
}

}   // namespace gp::rdg
