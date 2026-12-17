// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ir/MaterialIROptimizer.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "hashing/XxHash.hpp"
#include "ir/MaterialIREvaluator.hpp"
#include "memory/Memory.hpp"
#include <utility>

namespace gp::materialc
{

namespace
{

/// @brief Tells whether every used lane of a constant equals `x`.
/// @param[in] instruction Instruction to test.
/// @param[in] x Expected lane value.
/// @return False when the instruction is not a constant.
bool isConstantSplat(const IrInstruction& instruction, const Float32 x) noexcept
{
    if (instruction.op != IrOp::Constant)
    {
        return false;
    }
    for (UInt32 i = 0u; i < instruction.width; ++i)
    {
        if (instruction.constant[i] != x)
        {
            return false;
        }
    }
    return true;
}

/// @brief Value-numbering state of pass 1.
class ValueNumbering final
{
public:
    /// @brief Runs pass 1 over `source`.
    /// @param[in] source Function in any valid SSA order.
    /// @param[out] stats Receives fold, simplify and merge counts.
    ValueNumbering(const IrFunction& source, IrOptimizeStats& stats) noexcept
        : m_stats(stats)
    {
        const UInt32 count = static_cast<UInt32>(source.instructions.size());
        m_remap.resize(count, kInvalidIrValue);
        for (UInt32 index = 0u; index < count; ++index)
        {
            m_remap[index] = numberInstruction(source.instructions[index]);
        }
    }

    /// @brief Returns the numbered instructions.
    /// @return Instructions after folding, simplification and CSE (dead code still present).
    [[nodiscard]] const gp::Vector<IrInstruction>& getInstructions() const noexcept
    {
        return m_instructions;
    }

    /// @brief Maps a source value to its numbered value.
    /// @param[in] value Source value id.
    /// @return Numbered value id.
    [[nodiscard]] IrValueId remap(const IrValueId value) const noexcept
    {
        return m_remap[value];
    }

private:
    /// @brief Numbers one instruction whose operands are source ids.
    /// @param[in] source Source instruction.
    /// @return Numbered value id it maps to.
    IrValueId numberInstruction(const IrInstruction& source) noexcept
    {
        IrInstruction instruction = source;
        const UInt32 operandCount = getIrOperandCount(instruction.op);
        bool isAllConstant = operandCount > 0u;
        for (UInt32 i = 0u; i < operandCount; ++i)
        {
            instruction.operands[i] = m_remap[instruction.operands[i]];
            isAllConstant = isAllConstant && m_instructions[instruction.operands[i]].op == IrOp::Constant;
        }

        if (isAllConstant && isIrOpFoldable(instruction.op))
        {
            IrDualValue values[3]{};
            const IrDualValue* operands[3]{ nullptr, nullptr, nullptr };
            for (UInt32 i = 0u; i < operandCount; ++i)
            {
                const IrInstruction& constant = m_instructions[instruction.operands[i]];
                for (UInt32 lane = 0u; lane < 4u; ++lane)
                {
                    values[i].value[lane] = constant.constant[lane];
                }
                operands[i] = &values[i];
            }
            IrDualValue result{};
            if (evaluateIrInstruction(instruction, operands, result))
            {
                IrInstruction folded{};
                folded.op = IrOp::Constant;
                folded.width = instruction.width;
                for (UInt32 lane = 0u; lane < instruction.width; ++lane)
                {
                    folded.constant[lane] = result.value[lane];
                }
                ++m_stats.foldedCount;
                return intern(folded);
            }
        }

        const IrValueId simplified = simplify(instruction);
        if (simplified != kInvalidIrValue)
        {
            ++m_stats.simplifiedCount;
            return simplified;
        }

        if (isIrOpCommutative(instruction.op) && m_hashes[instruction.operands[1]] < m_hashes[instruction.operands[0]])
        {
            const IrValueId first = instruction.operands[0];
            instruction.operands[0] = instruction.operands[1];
            instruction.operands[1] = first;
        }
        return intern(instruction);
    }

    /// @brief Applies algebraic identities.
    /// @param[in,out] instruction Instruction with numbered operands; a swizzle of a swizzle is composed in place.
    /// @return The operand the instruction reduces to, or `kInvalidIrValue`.
    IrValueId simplify(IrInstruction& instruction) const noexcept
    {
        const IrValueId a = instruction.operands[0];
        const IrValueId b = instruction.operands[1];
        switch (instruction.op)
        {
        case IrOp::Add:
            if (isConstantSplat(m_instructions[b], 0.0f))
            {
                return a;
            }
            return isConstantSplat(m_instructions[a], 0.0f) ? b : kInvalidIrValue;
        case IrOp::Subtract:
            return isConstantSplat(m_instructions[b], 0.0f) ? a : kInvalidIrValue;
        case IrOp::Multiply:
            if (isConstantSplat(m_instructions[b], 1.0f))
            {
                return a;
            }
            return isConstantSplat(m_instructions[a], 1.0f) ? b : kInvalidIrValue;
        case IrOp::Divide:
            return isConstantSplat(m_instructions[b], 1.0f) ? a : kInvalidIrValue;
        case IrOp::Saturate:
            return (m_instructions[a].op == IrOp::Saturate) ? a : kInvalidIrValue;
        case IrOp::Swizzle:
        {
            const IrInstruction& source = m_instructions[a];
            if (source.op == IrOp::Swizzle)
            {
                // `v.zyx.x` reads `v.z`: compose into one swizzle of the inner operand, then keep simplifying.
                UInt8 components[4]{ 0u, 0u, 0u, 0u };
                for (UInt32 i = 0u; i < instruction.width; ++i)
                {
                    components[i] = static_cast<UInt8>(
                        getIrSwizzleComponent(source.aux, getIrSwizzleComponent(instruction.aux, i))
                    );
                }
                instruction.aux = packIrSwizzle(components, instruction.width);
                instruction.operands[0] = source.operands[0];
                return simplify(instruction);
            }
            if (instruction.width != source.width)
            {
                return kInvalidIrValue;
            }
            for (UInt32 i = 0u; i < instruction.width; ++i)
            {
                if (getIrSwizzleComponent(instruction.aux, i) != i)
                {
                    return kInvalidIrValue;
                }
            }
            return a;
        }
        default:
            return kInvalidIrValue;
        }
    }

    /// @brief Returns an equal earlier instruction, or appends this one.
    /// @param[in] instruction Instruction with numbered operands.
    /// @return Its value id.
    IrValueId intern(const IrInstruction& instruction) noexcept
    {
        // Structural (Merkle) hash: the instruction's own fields plus its operands' hashes, so it identifies the
        // whole expression tree and does not depend on value ids.
        gp::hashing::XxHash64 hasher{};
        const UInt8 header[4]{ static_cast<UInt8>(instruction.op), instruction.width, instruction.aux, 0u };
        hasher.update(header, sizeof(header));
        hasher.update(static_cast<const void*>(&instruction.immediate), sizeof(instruction.immediate));
        hasher.update(static_cast<const void*>(instruction.constant), sizeof(instruction.constant));
        for (UInt32 i = 0u; i < getIrOperandCount(instruction.op); ++i)
        {
            hasher.update(static_cast<const void*>(&m_hashes[instruction.operands[i]]), sizeof(UInt64));
        }
        const UInt64 hash = hasher.finalize();

        const IrValueId* const existing = m_byHash.findPtr(hash);
        if (existing != nullptr &&
            gp::memory::compareMemory(&m_instructions[*existing], &instruction, sizeof(IrInstruction)) == 0)
        {
            ++m_stats.mergedCount;
            return *existing;
        }

        const IrValueId value = static_cast<IrValueId>(m_instructions.size());
        m_instructions.pushBack(instruction);
        m_hashes.pushBack(hash);
        if (existing == nullptr)
        {
            m_byHash.insert(hash, value);
        }
        return value;
    }

    IrOptimizeStats& m_stats;
    gp::Vector<IrInstruction> m_instructions{};
    gp::Vector<UInt64> m_hashes{};
    gp::Vector<IrValueId> m_remap{};
    gp::Map<UInt64, IrValueId> m_byHash{};
};

}   // namespace

void optimizeIrFunction(IrFunction& inOutFunction, IrOptimizeStats& outStats) noexcept
{
    outStats = IrOptimizeStats{};
    const ValueNumbering numbering(inOutFunction, outStats);
    const gp::Vector<IrInstruction>& numbered = numbering.getInstructions();

    // Pass 2: iterative post-order walk from the outputs (no recursion: a long chain must not exhaust the stack).
    IrFunction canonical{};
    gp::Vector<IrValueId> newIds{};
    newIds.resize(numbered.size(), kInvalidIrValue);

    struct Frame
    {
        IrValueId value;
        UInt32 nextOperand;
    };

    gp::Vector<Frame> stack{};

    for (const IrOutputBinding& binding: inOutFunction.outputs)
    {
        const IrValueId root = numbering.remap(binding.value);
        if (newIds[root] == kInvalidIrValue)
        {
            stack.pushBack(Frame{ root, 0u });
        }
        while (!stack.isEmpty())
        {
            Frame& frame = stack.back();
            const IrInstruction& instruction = numbered[frame.value];
            if (frame.nextOperand < getIrOperandCount(instruction.op))
            {
                const IrValueId operand = instruction.operands[frame.nextOperand++];
                if (newIds[operand] == kInvalidIrValue)
                {
                    stack.pushBack(Frame{ operand, 0u });
                }
                continue;
            }
            if (newIds[frame.value] == kInvalidIrValue)
            {
                IrInstruction rebuilt = instruction;
                for (UInt32 i = 0u; i < getIrOperandCount(rebuilt.op); ++i)
                {
                    rebuilt.operands[i] = newIds[rebuilt.operands[i]];
                }
                newIds[frame.value] = static_cast<IrValueId>(canonical.instructions.size());
                canonical.instructions.pushBack(rebuilt);
            }
            stack.popBack();
        }
        canonical.outputs.pushBack(IrOutputBinding{ binding.output, newIds[root] });
    }

    outStats.removedCount = static_cast<UInt32>(numbered.size() - canonical.instructions.size());
    inOutFunction = std::move(canonical);
}

}   // namespace gp::materialc
