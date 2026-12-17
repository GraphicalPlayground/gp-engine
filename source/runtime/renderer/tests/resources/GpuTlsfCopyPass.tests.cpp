// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GpuTlsfCopyPass.hpp"
#include "../support/ComputeTestBuffers.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/TestShaderCompiler.hpp"
#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "containers/arrays/Vector.hpp"
#include "execution/RDGHost.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Fills `words` with a value unique to each word index.
void fillPattern(gp::Vector<UInt32>& words, const UInt32 count)
{
    words.resize(count);
    for (UInt32 i = 0u; i < count; ++i)
    {
        words[i] = i * 2654435761u + 0x1234u;
    }
}

/// @brief Applies `moves` to a word image the way the shader's sequential mode does (in order, forward per move).
void replayMoves(gp::Vector<UInt32>& words, const gp::Vector<GpuTlsfMove>& moves)
{
    for (const GpuTlsfMove& move: moves)
    {
        for (UInt32 i = 0u; i < move.size / 4u; ++i)
        {
            words[move.dstOffset / 4u + i] = words[move.srcOffset / 4u + i];
        }
    }
}

/// @brief Runs `moves` through `buildGpuTlsfCopyPlan` + `addGpuTlsfCopyPass` on a Vulkan buffer holding `words`.
/// @param[in,out] words Initial contents; receives the GPU result.
/// @param[in] moves Moves to replay.
/// @param[out] outPlan Receives the plan the pass ran.
/// @return True when the frame ran and the buffer was read back.
[[nodiscard]] bool
    runCopyPass(gp::Vector<UInt32>& words, const gp::Vector<GpuTlsfMove>& moves, GpuTlsfCopyPlan& outPlan)
{
    gp::shaderc::ShaderCompileResult compileResult{};
    if (!compileTestShaderResult(
            "transfer/GpuTlsfCopy.hlsl",
            "mainCS",
            gp::rhi::shader::ShaderFrequency::Compute,
            gp::shaderc::ShaderModel::SM_6_0,
            gp::StringView{},
            compileResult
        ))
    {
        return false;
    }
    const UInt32 byteSize = static_cast<UInt32>(words.size()) * 4u;
    gp::rhi::resource::BufferRef buffer =
        createComputeTestBuffer("Test.TlsfTarget", byteSize, 16u, words.data(), gp::rhi::sync::ResourceAccess::CopySrc);
    if (!buffer.isValid())
    {
        return false;
    }

    gp::rdg::RDGHost host{};
    gp::rdg::RDGHostDesc hostDesc{};
    hostDesc.width = 32u;
    hostDesc.height = 32u;
    hostDesc.backBufferFormat = gp::rhi::PixelFormat::R8G8B8A8_UNorm;
    hostDesc.createViewport = false;
    if (!host.initialize(hostDesc))
    {
        return false;
    }
    gp::rdg::RDGShaderBindingTable bindingTable{};
    gp::shaderc::ShaderReflectionBridge::buildBindingTable(compileResult.reflection, bindingTable);
    const gp::rdg::ShaderAssetHandle shaderHandle = host.getShaderRegistry().registerShader(
        gp::rhi::shader::ShaderFrequency::Compute,
        gp::ConstVectorView<gp::UInt8>(compileResult.bytecode.data(), compileResult.bytecode.size()),
        compileResult.codeHash,
        bindingTable
    );
    const gp::rdg::PipelineHandle pipeHandle = host.getPSOCache().registerComputePipeline(shaderHandle);
    if (!shaderHandle.isValid() || !pipeHandle.isValid())
    {
        return false;
    }

    buildGpuTlsfCopyPlan(gp::ConstVectorView<GpuTlsfMove>(moves.data(), moves.size()), outPlan);
    gp::rdg::RDGBuilder& builder = host.beginFrame();
    const gp::rdg::RDGBufferHandle target = builder.importExternalBuffer(
        "TlsfTarget", buffer.get(), gp::rhi::sync::ResourceAccess::CopySrc, gp::rhi::sync::ResourceAccess::CopySrc
    );
    const gp::rdg::RDGComputeShader shader{ &host.getShaderRegistry(), &host.getPSOCache(), shaderHandle, pipeHandle };
    addGpuTlsfCopyPass(builder, shader, target, byteSize, outPlan);
    if (!host.endFrame(nullptr, false))
    {
        return false;
    }
    gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
    return readComputeTestBuffer(buffer.get(), words.data(), byteSize);
}

}   // namespace

TEST(GpuTlsfCopyPlanTest, EmptyMovesDispatchNothing)
{
    GpuTlsfCopyPlan plan{};
    buildGpuTlsfCopyPlan(gp::ConstVectorView<GpuTlsfMove>(), plan);
    EXPECT_TRUE(plan.ops.isEmpty());
    EXPECT_EQ(plan.groupCount, 0u);
}

TEST(GpuTlsfCopyPlanTest, OverlappingMovesRunInOneSequentialGroup)
{
    const GpuTlsfMove moves[2] = {
        GpuTlsfMove{ 64u,  0u,          32u },
        GpuTlsfMove{ 96u, 32u, 200u * 1024u }
    };
    GpuTlsfCopyPlan plan{};
    buildGpuTlsfCopyPlan(gp::ConstVectorView<GpuTlsfMove>(moves, 2u), plan);
    EXPECT_EQ(plan.mode, rendercore::kGpuTlsfCopyModeSequential);
    EXPECT_EQ(plan.groupCount, 1u);
    ASSERT_EQ(plan.ops.size(), 2u);   // Sequential ops are never split.
    EXPECT_EQ(plan.ops[1].srcOffset, 96u);
    EXPECT_EQ(plan.ops[1].dstOffset, 32u);
    EXPECT_EQ(plan.ops[1].size, 200u * 1024u);
}

TEST(GpuTlsfCopyPlanTest, DisjointMovesSplitIntoParallelChunks)
{
    constexpr UInt32 kSize = 2u * rendercore::kGpuTlsfCopyChunkSize + 12u;
    const GpuTlsfMove moves[2] = {
        GpuTlsfMove{ 1024u * 1024u,    0u, kSize },
        GpuTlsfMove{ 2048u * 1024u, kSize,    8u }
    };
    GpuTlsfCopyPlan plan{};
    buildGpuTlsfCopyPlan(gp::ConstVectorView<GpuTlsfMove>(moves, 2u), plan);
    EXPECT_EQ(plan.mode, rendercore::kGpuTlsfCopyModeParallel);
    ASSERT_EQ(plan.ops.size(), 4u);
    EXPECT_EQ(plan.groupCount, 4u);
    EXPECT_EQ(plan.ops[1].srcOffset, 1024u * 1024u + rendercore::kGpuTlsfCopyChunkSize);
    EXPECT_EQ(plan.ops[1].dstOffset, rendercore::kGpuTlsfCopyChunkSize);
    EXPECT_EQ(plan.ops[2].size, 12u);
    EXPECT_EQ(plan.ops[3].size, 8u);
}

TEST(GpuTlsfCopyPassTest, OverlappingCompactionPreservesEveryRangeOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    // Small holes in front of large ranges force moves that overlap their own source by more than one step.
    constexpr UInt32 kCapacity = 512u * 1024u;
    GpuTlsfAllocator allocator(kCapacity, 16u);
    gp::Vector<GpuTlsfHandle> handles{};
    const UInt32 sizes[8] = { 48u, 96u * 1024u, 16u, 70u * 1024u + 48u, 32u, 4096u, 64u, 130u * 1024u };
    for (const UInt32 size: sizes)
    {
        handles.pushBack(allocator.allocate(size));
        ASSERT_NE(handles.back(), kInvalidGpuTlsfHandle);
    }
    allocator.free(handles[0]);
    allocator.free(handles[2]);
    allocator.free(handles[4]);
    allocator.free(handles[6]);

    gp::Vector<UInt32> words{};
    fillPattern(words, kCapacity / 4u);
    gp::Vector<UInt32> expected = words;
    gp::Vector<GpuTlsfMove> moves{};
    ASSERT_GT(allocator.compact(kCapacity, moves), 0u);
    replayMoves(expected, moves);

    GpuTlsfCopyPlan plan{};
    ASSERT_TRUE(runCopyPass(words, moves, plan));
    EXPECT_EQ(plan.mode, rendercore::kGpuTlsfCopyModeSequential);
    for (const GpuTlsfHandle handle: { handles[1], handles[3], handles[5], handles[7] })
    {
        const UInt32 first = allocator.getOffset(handle) / 4u;
        for (UInt32 i = 0u; i < allocator.getSize(handle) / 4u; ++i)
        {
            ASSERT_EQ(words[first + i], expected[first + i]) << "handle " << handle << " word " << i;
        }
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(GpuTlsfCopyPassTest, DisjointChunksAndWordTailsCopyInParallelOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    constexpr UInt32 kCapacity = 512u * 1024u;
    constexpr UInt32 kLarge = 2u * rendercore::kGpuTlsfCopyChunkSize + 1028u;   // Two full chunks + a 4-byte tail.
    gp::Vector<GpuTlsfMove> moves{};
    moves.pushBack(GpuTlsfMove{ 256u * 1024u, 0u, kLarge });
    moves.pushBack(GpuTlsfMove{ 400u * 1024u + 4u, kLarge + 64u, 12u });

    gp::Vector<UInt32> words{};
    fillPattern(words, kCapacity / 4u);
    gp::Vector<UInt32> expected = words;
    replayMoves(expected, moves);

    GpuTlsfCopyPlan plan{};
    ASSERT_TRUE(runCopyPass(words, moves, plan));
    EXPECT_EQ(plan.mode, rendercore::kGpuTlsfCopyModeParallel);
    EXPECT_EQ(plan.groupCount, 4u);
    for (UInt32 i = 0u; i < kCapacity / 4u; ++i)
    {
        ASSERT_EQ(words[i], expected[i]) << "word " << i;
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
