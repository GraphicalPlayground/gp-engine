// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ir/MaterialIROptimizer.hpp"
#include "ir/MaterialIRLowering.hpp"
#include "memory/Memory.hpp"
#include <gtest/gtest.h>

namespace gp::materialc::tests
{

namespace
{

/// @brief Lowers `graph` and optimizes its pixel stage.
/// @param[in] graph Graph to lower.
/// @param[out] outStats Receives the optimizer counts.
/// @return The optimized pixel function (empty on a lowering failure, which also fails the test).
IrFunction lowerAndOptimizePixel(const MaterialGraph& graph, IrOptimizeStats& outStats)
{
    MaterialLoweringResult lowered{};
    gp::String error{};
    EXPECT_TRUE(lowerMaterialGraph(graph, lowered, error)) << error.cString();
    optimizeIrFunction(lowered.pixelFunction, outStats);
    return std::move(lowered.pixelFunction);
}

/// @brief Counts instructions of one operation.
/// @param[in] function Function to scan.
/// @param[in] op Operation.
/// @return Number of matching instructions.
UInt32 countOp(const IrFunction& function, const IrOp op)
{
    UInt32 count = 0u;
    for (const IrInstruction& instruction: function.instructions)
    {
        count += (instruction.op == op) ? 1u : 0u;
    }
    return count;
}

/// @brief Returns the instruction driving `output`.
/// @param[in] function Function.
/// @param[in] output Output to find.
/// @return The instruction (fails the test and returns the first one when unbound).
const IrInstruction& getOutputInstruction(const IrFunction& function, const MaterialOutput output)
{
    for (const IrOutputBinding& binding: function.outputs)
    {
        if (binding.output == output)
        {
            return function.instructions[binding.value];
        }
    }
    ADD_FAILURE() << "output not bound";
    return function.instructions[0];
}

}   // namespace

TEST(MaterialIROptimizerTest, ConstantFoldingCollapsesAnAllConstantChain)
{
    MaterialGraph graph{};
    const MaterialNodeId product =
        graph.addBinary(MaterialNodeKind::Multiply, graph.addConstant(2.0f), graph.addConstant(3.0f));
    const MaterialNodeId sum = graph.addBinary(MaterialNodeKind::Add, product, graph.addConstant(1.0f));
    const MaterialNodeId wave = graph.addUnary(MaterialNodeKind::Sin, graph.addConstant(0.0f));
    graph.setOutput(MaterialOutput::Roughness, graph.addBinary(MaterialNodeKind::Add, sum, wave));

    IrOptimizeStats stats{};
    const IrFunction function = lowerAndOptimizePixel(graph, stats);

    ASSERT_EQ(function.instructions.size(), 1u);
    const IrInstruction& result = getOutputInstruction(function, MaterialOutput::Roughness);
    EXPECT_EQ(result.op, IrOp::Constant);
    EXPECT_FLOAT_EQ(result.constant[0], 7.0f);
    EXPECT_EQ(stats.foldedCount, 4u);
}

TEST(MaterialIROptimizerTest, ConstantFoldingBroadcastsScalarsIntoVectorConstants)
{
    MaterialGraph graph{};
    const Float32 color[4]{ 0.25f, 0.5f, 1.0f, 0.0f };
    const MaterialNodeId scaled =
        graph.addBinary(MaterialNodeKind::Multiply, graph.addConstant(color, 3u), graph.addConstant(2.0f));
    graph.setOutput(MaterialOutput::BaseColor, scaled);

    IrOptimizeStats stats{};
    const IrFunction function = lowerAndOptimizePixel(graph, stats);

    ASSERT_EQ(function.instructions.size(), 1u);
    const IrInstruction& result = getOutputInstruction(function, MaterialOutput::BaseColor);
    EXPECT_EQ(result.op, IrOp::Constant);
    EXPECT_EQ(result.width, 3u);
    EXPECT_FLOAT_EQ(result.constant[0], 0.5f);
    EXPECT_FLOAT_EQ(result.constant[1], 1.0f);
    EXPECT_FLOAT_EQ(result.constant[2], 2.0f);
    EXPECT_FLOAT_EQ(result.constant[3], 0.0f);   // Unused lanes stay 0.
}

TEST(MaterialIROptimizerTest, AlgebraicIdentitiesReduceToTheirOperand)
{
    MaterialGraph graph{};
    const MaterialNodeId u = graph.addSwizzle(graph.addInput(MaterialNodeKind::TexCoord), "x");
    const MaterialNodeId timesOne = graph.addBinary(MaterialNodeKind::Multiply, u, graph.addConstant(1.0f));
    const MaterialNodeId plusZero = graph.addBinary(MaterialNodeKind::Add, graph.addConstant(0.0f), timesOne);
    const MaterialNodeId overOne = graph.addBinary(MaterialNodeKind::Divide, plusZero, graph.addConstant(1.0f));
    const MaterialNodeId clamped =
        graph.addUnary(MaterialNodeKind::Saturate, graph.addUnary(MaterialNodeKind::Saturate, overOne));
    graph.setOutput(MaterialOutput::Roughness, clamped);

    IrOptimizeStats stats{};
    const IrFunction function = lowerAndOptimizePixel(graph, stats);

    // TexCoord, .x, one saturate.
    EXPECT_EQ(function.instructions.size(), 3u);
    EXPECT_EQ(countOp(function, IrOp::Saturate), 1u);
    EXPECT_EQ(countOp(function, IrOp::Multiply), 0u);
    EXPECT_EQ(countOp(function, IrOp::Add), 0u);
    EXPECT_EQ(countOp(function, IrOp::Divide), 0u);
    EXPECT_GE(stats.simplifiedCount, 4u);
}

TEST(MaterialIROptimizerTest, NestedSwizzlesComposeIntoOne)
{
    MaterialGraph graph{};
    const MaterialNodeId color = graph.addInput(MaterialNodeKind::VertexColor);
    const MaterialNodeId reversed = graph.addSwizzle(color, "wzyx");
    graph.setOutput(MaterialOutput::Roughness, graph.addSwizzle(reversed, "y"));   // `color.wzyx.y` reads `color.z`.

    IrOptimizeStats stats{};
    const IrFunction function = lowerAndOptimizePixel(graph, stats);

    ASSERT_EQ(function.instructions.size(), 2u);
    const IrInstruction& result = getOutputInstruction(function, MaterialOutput::Roughness);
    EXPECT_EQ(result.op, IrOp::Swizzle);
    EXPECT_EQ(function.instructions[result.operands[0]].op, IrOp::Input);
    EXPECT_EQ(getIrSwizzleComponent(result.aux, 0u), 2u);
}

TEST(MaterialIROptimizerTest, CommonSubexpressionsMergeIncludingCommutedOperands)
{
    MaterialGraph graph{};
    const MaterialNodeId uv = graph.addInput(MaterialNodeKind::TexCoord);
    const MaterialNodeId u = graph.addSwizzle(uv, "x");
    const MaterialNodeId v = graph.addSwizzle(uv, "y");
    const MaterialNodeId uv1 = graph.addBinary(MaterialNodeKind::Multiply, u, v);
    const MaterialNodeId uv2 = graph.addBinary(MaterialNodeKind::Multiply, v, u);   // Same value, operands swapped.
    const MaterialNodeId sin1 = graph.addUnary(MaterialNodeKind::Sin, uv1);
    const MaterialNodeId sin2 = graph.addUnary(MaterialNodeKind::Sin, uv2);
    graph.setOutput(MaterialOutput::Roughness, graph.addBinary(MaterialNodeKind::Subtract, sin1, sin2));

    IrOptimizeStats stats{};
    const IrFunction function = lowerAndOptimizePixel(graph, stats);

    EXPECT_EQ(countOp(function, IrOp::Multiply), 1u);
    EXPECT_EQ(countOp(function, IrOp::Sin), 1u);
    EXPECT_GE(stats.mergedCount, 2u);
    const IrInstruction& result = getOutputInstruction(function, MaterialOutput::Roughness);
    EXPECT_EQ(result.operands[0], result.operands[1]);
}

TEST(MaterialIROptimizerTest, DeadNodesAreRemoved)
{
    MaterialGraph graph{};
    const MaterialNodeId uv = graph.addInput(MaterialNodeKind::TexCoord);
    const MaterialNodeId used = graph.addUnary(MaterialNodeKind::Frac, graph.addSwizzle(uv, "x"));
    const MaterialNodeId dead = graph.addUnary(MaterialNodeKind::Cos, graph.addSwizzle(uv, "y"));
    graph.setOutput(MaterialOutput::Metallic, dead);
    graph.setOutput(MaterialOutput::Metallic, used);   // Replaces `dead`: nothing reaches it any more.

    MaterialLoweringResult lowered{};
    gp::String error{};
    ASSERT_TRUE(lowerMaterialGraph(graph, lowered, error)) << error.cString();
    EXPECT_EQ(countOp(lowered.pixelFunction, IrOp::Cos), 0u);   // Lowering already skips unreached nodes.

    // A value that is lowered but becomes unreachable after simplification is removed by the optimizer.
    MaterialGraph shadowed{};
    const MaterialNodeId x = shadowed.addSwizzle(shadowed.addInput(MaterialNodeKind::TexCoord), "x");
    const MaterialNodeId scaled = shadowed.addBinary(MaterialNodeKind::Multiply, x, shadowed.addConstant(1.0f));
    shadowed.setOutput(MaterialOutput::Metallic, scaled);

    IrOptimizeStats stats{};
    const IrFunction function = lowerAndOptimizePixel(shadowed, stats);
    EXPECT_EQ(function.instructions.size(), 2u);
    EXPECT_EQ(countOp(function, IrOp::Constant), 0u);   // The `1.0` constant died with the multiply.
    EXPECT_GE(stats.removedCount, 1u);
}

TEST(MaterialIROptimizerTest, CanonicalOutputDoesNotDependOnNodeInsertionOrder)
{
    // Same material, nodes added in two different orders, with an unconnected node in only one of them.
    MaterialGraph first{};
    {
        const MaterialNodeId uv = first.addInput(MaterialNodeKind::TexCoord);
        const MaterialNodeId scale = first.addScalarParameter("Scale", 4.0f);
        const MaterialNodeId tiled = first.addBinary(MaterialNodeKind::Multiply, uv, scale);
        const MaterialNodeId wave = first.addUnary(MaterialNodeKind::Sin, first.addSwizzle(tiled, "x"));
        first.setOutput(
            MaterialOutput::Roughness, first.addBinary(MaterialNodeKind::Add, wave, first.addConstant(0.5f))
        );
    }
    MaterialGraph second{};
    {
        const MaterialNodeId half = second.addConstant(0.5f);
        static_cast<void>(second.addUnary(MaterialNodeKind::Cos, half));   // Dead.
        const MaterialNodeId scale = second.addScalarParameter("Scale", 4.0f);
        const MaterialNodeId uv = second.addInput(MaterialNodeKind::TexCoord);
        const MaterialNodeId tiled = second.addBinary(MaterialNodeKind::Multiply, scale, uv);
        const MaterialNodeId wave = second.addUnary(MaterialNodeKind::Sin, second.addSwizzle(tiled, "x"));
        second.setOutput(MaterialOutput::Roughness, second.addBinary(MaterialNodeKind::Add, half, wave));
    }

    IrOptimizeStats stats{};
    const IrFunction a = lowerAndOptimizePixel(first, stats);
    const IrFunction b = lowerAndOptimizePixel(second, stats);

    ASSERT_EQ(a.instructions.size(), b.instructions.size());
    EXPECT_EQ(
        gp::memory::compareMemory(
            a.instructions.data(), b.instructions.data(), a.instructions.size() * sizeof(IrInstruction)
        ),
        0
    );
    ASSERT_EQ(a.outputs.size(), 1u);
    ASSERT_EQ(b.outputs.size(), 1u);
    EXPECT_EQ(a.outputs[0].value, b.outputs[0].value);
}

TEST(MaterialIROptimizerTest, OperandsAlwaysPrecedeTheirUsers)
{
    MaterialGraph graph{};
    const MaterialNodeId uv = graph.addInput(MaterialNodeKind::TexCoord);
    const MaterialNodeId position = graph.addInput(MaterialNodeKind::WorldPosition);
    const MaterialNodeId mixed =
        graph.addLerp(graph.addSwizzle(position, "xy"), uv, graph.addInput(MaterialNodeKind::Time));
    graph.setOutput(
        MaterialOutput::BaseColor, graph.addBinary(MaterialNodeKind::Append, mixed, graph.addConstant(1.0f))
    );

    IrOptimizeStats stats{};
    const IrFunction function = lowerAndOptimizePixel(graph, stats);

    for (UInt32 index = 0u; index < function.instructions.size(); ++index)
    {
        const IrInstruction& instruction = function.instructions[index];
        for (UInt32 i = 0u; i < getIrOperandCount(instruction.op); ++i)
        {
            EXPECT_LT(instruction.operands[i], index);
        }
    }
}

}   // namespace gp::materialc::tests
