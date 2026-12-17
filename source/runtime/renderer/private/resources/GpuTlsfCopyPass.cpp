// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GpuTlsfCopyPass.hpp"
#include "builder/RDGBuilder.hpp"
#include "builder/RDGPassBuilder.hpp"
#include "commands/CommandList.hpp"
#include "deferred/DeferredRendererInternal.hpp"
#include "memory/Memory.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"

namespace gp::renderer
{

namespace
{

/// @brief `$Globals` of `GpuTlsfCopy.hlsl`.
struct GpuTlsfCopyGlobals
{
    UInt32 copyParams[4];   ///< x: op count, y: mode.
};

/// @brief Shader parameters of `GpuTlsfCopy.hlsl`.
GP_BEGIN_SHADER_PARAMS(GpuTlsfCopyParams)
GP_CONSTANTS(GpuTlsfCopyGlobals, globals)
GP_SRV_BUFFER(gCopyOps)
GP_UAV_BUFFER(gTarget)
GP_END_SHADER_PARAMS()

/// @brief Pass data of the op-record upload.
struct GpuTlsfCopyUploadPassData
{
    gp::rdg::RDGBufferHandle ops{};           ///< Transient op buffer.
    const GpuTlsfCopyPlan* plan{ nullptr };   ///< Caller-owned plan, alive until execution.
};

}   // namespace

void buildGpuTlsfCopyPlan(const gp::ConstVectorView<GpuTlsfMove> moves, GpuTlsfCopyPlan& outPlan) noexcept
{
    outPlan.ops.clear();
    outPlan.groupCount = 0u;
    UInt64 lowestSource = ~0ull;
    UInt64 highestDestEnd = 0u;
    for (const GpuTlsfMove& move: moves)
    {
        if (move.size == 0u)
        {
            continue;
        }
        lowestSource = (move.srcOffset < lowestSource) ? move.srcOffset : lowestSource;
        const UInt64 destEnd = static_cast<UInt64>(move.dstOffset) + move.size;
        highestDestEnd = (destEnd > highestDestEnd) ? destEnd : highestDestEnd;
    }

    outPlan.mode = (highestDestEnd <= lowestSource) ? rendercore::kGpuTlsfCopyModeParallel
                                                    : rendercore::kGpuTlsfCopyModeSequential;
    for (const GpuTlsfMove& move: moves)
    {
        GP_ASSERT(
            ((move.srcOffset | move.dstOffset | move.size) % rendercore::kGpuTlsfCopyAlignment) == 0u,
            "GpuTlsfCopy moves must be 4-byte aligned."
        );
        const UInt32 chunk =
            (outPlan.mode == rendercore::kGpuTlsfCopyModeParallel) ? rendercore::kGpuTlsfCopyChunkSize : move.size;
        for (UInt32 offset = 0u; offset < move.size; offset += chunk)
        {
            const UInt32 remaining = move.size - offset;
            outPlan.ops.pushBack(
                rendercore::GpuTlsfCopyOpGpu{
                  move.srcOffset + offset, move.dstOffset + offset, (remaining < chunk) ? remaining : chunk, 0u }
            );
        }
    }
    if (!outPlan.ops.isEmpty())
    {
        outPlan.groupCount =
            (outPlan.mode == rendercore::kGpuTlsfCopyModeParallel) ? static_cast<UInt32>(outPlan.ops.size()) : 1u;
    }
}

void addGpuTlsfCopyPass(
    gp::rdg::RDGBuilder& builder,
    const gp::rdg::RDGComputeShader& shader,
    const gp::rdg::RDGBufferHandle buffer,
    const UInt32 bufferSizeInBytes,
    const GpuTlsfCopyPlan& plan
) noexcept
{
    if (plan.groupCount == 0u || !buffer.isValid())
    {
        return;
    }
    constexpr UInt32 kOpStride = static_cast<UInt32>(sizeof(rendercore::GpuTlsfCopyOpGpu));
    const UInt32 opCount = static_cast<UInt32>(plan.ops.size());
    const gp::rdg::RDGBufferHandle ops = builder.createBuffer(
        "GpuTlsfCopy.Ops",
        gp::rhi::resource::BufferCreateDesc::create(
            "GpuTlsfCopy.Ops",
            opCount * kOpStride,
            kOpStride,
            gp::rhi::resource::BufferUsageFlags::Static | gp::rhi::resource::BufferUsageFlags::ShaderResource |
                gp::rhi::resource::BufferUsageFlags::StructuredBuffer
        )
    );
    const GpuTlsfCopyPlan* const planPtr = &plan;
    static_cast<void>(builder.addPass<GpuTlsfCopyUploadPassData>(
        "GpuTlsfCopy.Upload",
        gp::rdg::RDGPassFlags::Copy,
        [ops, planPtr](gp::rdg::RDGPassBuilder& passBuilder, GpuTlsfCopyUploadPassData& passData) -> void
    {
        static_cast<void>(passBuilder.writeBuffer(ops, gp::rhi::sync::ResourceAccess::CopyDest));
        passData.ops = ops;
        passData.plan = planPtr;
    },
        [](const gp::rdg::RDGPassExecutionContext& ctx, const GpuTlsfCopyUploadPassData& passData) -> void
    {
        gp::rhi::resource::Buffer* const opBuffer = ctx.resources.getBuffer(passData.ops);
        if (opBuffer == nullptr)
        {
            return;
        }
        const UInt32 byteCount = static_cast<UInt32>(passData.plan->ops.size()) * kOpStride;
        void* const mapped =
            ctx.cmdList.lockBuffer(opBuffer, 0u, byteCount, gp::rhi::resource::ResourceLockMode::WriteOnly);
        if (mapped != nullptr)
        {
            gp::memory::copyMemory(mapped, passData.plan->ops.data(), byteCount);
            ctx.cmdList.unlockBuffer(opBuffer);
        }
    }
    ));

    GpuTlsfCopyParams params{};
    params.globals.copyParams[0] = opCount;
    params.globals.copyParams[1] = plan.mode;
    params.gCopyOps = builder.createSRV(ops, deferred::makeStructuredBufferSRVDesc(kOpStride, opCount));
    params.gTarget = builder.createUAV(
        buffer, deferred::makeStructuredBufferUAVDesc(static_cast<UInt32>(sizeof(UInt32)), bufferSizeInBytes / 4u)
    );
    static_cast<void>(gp::rdg::addComputePass(
        builder, "GpuTlsfCopy", params, shader, gp::rdg::RDGGroupCount{ plan.groupCount, 1u, 1u }
    ));
}

}   // namespace gp::renderer
