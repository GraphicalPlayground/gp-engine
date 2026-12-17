// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ir/MaterialIREvaluator.hpp"
#include "maths/base/Arithmetic.hpp"
#include <cmath>

namespace gp::materialc
{

namespace
{

/// @brief One lane of a dual number: value and both derivatives.
struct DualLane
{
    Float32 value;
    Float32 dx;
    Float32 dy;
};

/// @brief Reads lane `i` of a dual value.
/// @param[in] v Dual value.
/// @param[in] i Lane.
/// @return The lane.
DualLane getLane(const IrDualValue& v, const UInt32 i) noexcept
{
    return DualLane{ v.value[i], v.dx[i], v.dy[i] };
}

/// @brief Writes lane `i` of a dual value.
/// @param[in,out] v Dual value.
/// @param[in] i Lane.
/// @param[in] lane Lane to store.
void setLane(IrDualValue& v, const UInt32 i, const DualLane lane) noexcept
{
    v.value[i] = lane.value;
    v.dx[i] = lane.dx;
    v.dy[i] = lane.dy;
}

/// @brief HLSL `step(edge, x)`: `1` when `x >= edge`.
/// @param[in] edge Edge.
/// @param[in] x Value.
/// @return `0` or `1`.
Float32 step(const Float32 edge, const Float32 x) noexcept
{
    return (x >= edge) ? 1.0f : 0.0f;
}

/// @brief HLSL `sign`.
/// @param[in] x Value.
/// @return `-1`, `0` or `1`.
Float32 sign(const Float32 x) noexcept
{
    return (x > 0.0f) ? 1.0f : ((x < 0.0f) ? -1.0f : 0.0f);
}

/// @brief Applies a one-operand rule lane by lane (mirrors the matching `dual*` function of `DualNumber.hlsli`).
/// @param[in] op Operation.
/// @param[in] a Operand lane.
/// @return Result lane.
DualLane evaluateUnaryLane(const IrOp op, const DualLane a) noexcept
{
    switch (op)
    {
    case IrOp::Saturate:
    {
        const Float32 inside = step(0.0f, a.value) * step(a.value, 1.0f);
        return DualLane{ gp::math::clamp(a.value, 0.0f, 1.0f), a.dx * inside, a.dy * inside };
    }
    case IrOp::Sin:
    {
        const Float32 slope = std::cos(a.value);
        return DualLane{ std::sin(a.value), a.dx * slope, a.dy * slope };
    }
    case IrOp::Cos:
    {
        const Float32 slope = -std::sin(a.value);
        return DualLane{ std::cos(a.value), a.dx * slope, a.dy * slope };
    }
    case IrOp::Abs:
    {
        const Float32 slope = sign(a.value);
        return DualLane{ std::fabs(a.value), a.dx * slope, a.dy * slope };
    }
    case IrOp::Floor:
        return DualLane{ std::floor(a.value), 0.0f, 0.0f };
    case IrOp::Frac:
        return DualLane{ a.value - std::floor(a.value), a.dx, a.dy };
    case IrOp::Sqrt:
    {
        const Float32 root = std::sqrt(a.value);
        const Float32 slope = 0.5f / gp::math::max(root, 1e-8f);
        return DualLane{ root, a.dx * slope, a.dy * slope };
    }
    default:
        return a;
    }
}

/// @brief Applies a two-operand rule lane by lane.
/// @param[in] op Operation.
/// @param[in] a First operand lane.
/// @param[in] b Second operand lane.
/// @return Result lane.
DualLane evaluateBinaryLane(const IrOp op, const DualLane a, const DualLane b) noexcept
{
    switch (op)
    {
    case IrOp::Add:
        return DualLane{ a.value + b.value, a.dx + b.dx, a.dy + b.dy };
    case IrOp::Subtract:
        return DualLane{ a.value - b.value, a.dx - b.dx, a.dy - b.dy };
    case IrOp::Multiply:
        return DualLane{ a.value * b.value, a.dx * b.value + a.value * b.dx, a.dy * b.value + a.value * b.dy };
    case IrOp::Divide:
    {
        const Float32 inverseSquare = 1.0f / (b.value * b.value);
        return DualLane{ a.value / b.value,
                         (a.dx * b.value - a.value * b.dx) * inverseSquare,
                         (a.dy * b.value - a.value * b.dy) * inverseSquare };
    }
    case IrOp::Min:
    {
        const Float32 pickA = step(a.value, b.value);
        return DualLane{ gp::math::min(a.value, b.value), b.dx + (a.dx - b.dx) * pickA, b.dy + (a.dy - b.dy) * pickA };
    }
    case IrOp::Max:
    {
        const Float32 pickA = step(b.value, a.value);
        return DualLane{ gp::math::max(a.value, b.value), b.dx + (a.dx - b.dx) * pickA, b.dy + (a.dy - b.dy) * pickA };
    }
    case IrOp::Power:
    {
        const Float32 result = std::pow(a.value, b.value);
        const Float32 safeA = gp::math::max(a.value, 1e-8f);
        const Float32 slopeA = result * b.value / safeA;
        const Float32 slopeB = result * std::log(safeA);
        return DualLane{ result, a.dx * slopeA + b.dx * slopeB, a.dy * slopeA + b.dy * slopeB };
    }
    default:
        return a;
    }
}

}   // namespace

bool evaluateIrInstruction(
    const IrInstruction& instruction, const IrDualValue* const (&operands)[3], IrDualValue& outResult
) noexcept
{
    if (!isIrOpFoldable(instruction.op))
    {
        return false;
    }
    const UInt32 operandCount = getIrOperandCount(instruction.op);
    for (UInt32 i = 0u; i < operandCount; ++i)
    {
        if (operands[i] == nullptr)
        {
            return false;
        }
    }

    outResult = IrDualValue{};
    const UInt32 width = instruction.width;
    switch (instruction.op)
    {
    case IrOp::Add:
    case IrOp::Subtract:
    case IrOp::Multiply:
    case IrOp::Divide:
    case IrOp::Min:
    case IrOp::Max:
    case IrOp::Power:
        for (UInt32 i = 0u; i < width; ++i)
        {
            setLane(
                outResult, i, evaluateBinaryLane(instruction.op, getLane(*operands[0], i), getLane(*operands[1], i))
            );
        }
        return true;
    case IrOp::Dot:
        // Unused lanes are 0, so a four-lane dot equals the operand-width dot.
        for (UInt32 i = 0u; i < 4u; ++i)
        {
            const DualLane a = getLane(*operands[0], i);
            const DualLane b = getLane(*operands[1], i);
            outResult.value[0] += a.value * b.value;
            outResult.dx[0] += a.dx * b.value + a.value * b.dx;
            outResult.dy[0] += a.dy * b.value + a.value * b.dy;
        }
        return true;
    case IrOp::Lerp:
        for (UInt32 i = 0u; i < width; ++i)
        {
            const DualLane a = getLane(*operands[0], i);
            const DualLane b = getLane(*operands[1], i);
            const DualLane t = getLane(*operands[2], i);
            const Float32 delta = b.value - a.value;
            setLane(
                outResult,
                i,
                DualLane{ a.value + delta * t.value,
                          a.dx + (b.dx - a.dx) * t.value + delta * t.dx,
                          a.dy + (b.dy - a.dy) * t.value + delta * t.dy }
            );
        }
        return true;
    case IrOp::Normalize:
    {
        Float32 lengthSquared = 0.0f;
        for (UInt32 i = 0u; i < 4u; ++i)
        {
            lengthSquared += operands[0]->value[i] * operands[0]->value[i];
        }
        const Float32 inverseLength = 1.0f / std::sqrt(gp::math::max(lengthSquared, 1e-16f));
        Float32 nDotDx = 0.0f;
        Float32 nDotDy = 0.0f;
        for (UInt32 i = 0u; i < 4u; ++i)
        {
            const Float32 n = operands[0]->value[i] * inverseLength;
            nDotDx += n * operands[0]->dx[i];
            nDotDy += n * operands[0]->dy[i];
        }
        for (UInt32 i = 0u; i < width; ++i)
        {
            const Float32 n = operands[0]->value[i] * inverseLength;
            setLane(
                outResult,
                i,
                DualLane{ n,
                          (operands[0]->dx[i] - n * nDotDx) * inverseLength,
                          (operands[0]->dy[i] - n * nDotDy) * inverseLength }
            );
        }
        return true;
    }
    case IrOp::Swizzle:
        for (UInt32 i = 0u; i < width; ++i)
        {
            setLane(outResult, i, getLane(*operands[0], getIrSwizzleComponent(instruction.aux, i)));
        }
        return true;
    case IrOp::Append:
        // `aux` is the width of operand 0.
        for (UInt32 i = 0u; i < width; ++i)
        {
            const bool isFirst = i < instruction.aux;
            setLane(outResult, i, getLane(isFirst ? *operands[0] : *operands[1], isFirst ? i : i - instruction.aux));
        }
        return true;
    case IrOp::NormalMapUnpack:
    {
        // A texture-derived value: no derivative rule, as in the generated HLSL.
        const Float32 x = operands[0]->value[0] * (255.0f / 127.0f) - (128.0f / 127.0f);
        const Float32 y = operands[0]->value[1] * (255.0f / 127.0f) - (128.0f / 127.0f);
        outResult.value[0] = x;
        outResult.value[1] = y;
        outResult.value[2] = std::sqrt(gp::math::clamp(1.0f - (x * x + y * y), 0.0f, 1.0f));
        return true;
    }
    default:
        for (UInt32 i = 0u; i < width; ++i)
        {
            setLane(outResult, i, evaluateUnaryLane(instruction.op, getLane(*operands[0], i)));
        }
        return true;
    }
}

bool evaluateIrFunction(
    const IrFunction& function, const IrEvaluationInputs& inputs, gp::Vector<IrDualValue>& outValues
) noexcept
{
    const UInt32 count = static_cast<UInt32>(function.instructions.size());
    outValues.clear();
    outValues.resize(count);
    for (UInt32 index = 0u; index < count; ++index)
    {
        const IrInstruction& instruction = function.instructions[index];
        IrDualValue& result = outValues[index];
        result = IrDualValue{};
        switch (instruction.op)
        {
        case IrOp::Constant:
            for (UInt32 i = 0u; i < instruction.width; ++i)
            {
                result.value[i] = instruction.constant[i];
            }
            break;
        case IrOp::Parameter:
            if (instruction.immediate >= inputs.parameterVectorCount || inputs.parameterVectors == nullptr)
            {
                return false;
            }
            for (UInt32 i = 0u; i < instruction.width; ++i)
            {
                result.value[i] = inputs.parameterVectors[instruction.immediate * 4u + i];
            }
            break;
        case IrOp::Collection:
            for (UInt32 i = 0u; i < 4u && inputs.collectionVectors != nullptr; ++i)
            {
                result.value[i] = inputs.collectionVectors[instruction.immediate * 4u + i];
            }
            break;
        case IrOp::Input:
        case IrOp::Interpolator:
        {
            if (instruction.immediate >= 4u)
            {
                return false;
            }
            const IrDualValue& source = (instruction.op == IrOp::Input) ? inputs.inputs[instruction.immediate]
                                                                        : inputs.interpolators[instruction.immediate];
            for (UInt32 i = 0u; i < instruction.width; ++i)
            {
                setLane(result, i, getLane(source, i));
            }
            break;
        }
        case IrOp::TextureSample:
            for (UInt32 i = 0u; i < 4u; ++i)
            {
                result.value[i] = inputs.textureSample[i];
            }
            if (instruction.aux == static_cast<UInt8>(MaterialTextureSampleMode::Color))
            {
                for (UInt32 i = 0u; i < 3u; ++i)
                {
                    const Float32 c = inputs.textureSample[i];
                    result.value[i] = (c <= 0.04045f) ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
                }
            }
            break;
        default:
        {
            const IrDualValue* operands[3]{ nullptr, nullptr, nullptr };
            for (UInt32 i = 0u; i < getIrOperandCount(instruction.op); ++i)
            {
                if (instruction.operands[i] >= index)
                {
                    return false;
                }
                operands[i] = &outValues[instruction.operands[i]];
            }
            if (!evaluateIrInstruction(instruction, operands, result))
            {
                return false;
            }
            break;
        }
        }
    }
    return true;
}

}   // namespace gp::materialc
