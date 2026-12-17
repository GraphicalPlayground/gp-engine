// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ir/MaterialIR.hpp"

namespace gp::materialc
{

UInt32 getIrOperandCount(const IrOp op) noexcept
{
    switch (op)
    {
    case IrOp::Constant:
    case IrOp::Parameter:
    case IrOp::Input:
    case IrOp::Interpolator:
    case IrOp::Collection:
        return 0u;
    case IrOp::Add:
    case IrOp::Subtract:
    case IrOp::Multiply:
    case IrOp::Divide:
    case IrOp::Min:
    case IrOp::Max:
    case IrOp::Dot:
    case IrOp::Power:
    case IrOp::Append:
        return 2u;
    case IrOp::Lerp:
        return 3u;
    default:
        return 1u;
    }
}

bool isIrOpCommutative(const IrOp op) noexcept
{
    switch (op)
    {
    case IrOp::Add:
    case IrOp::Multiply:
    case IrOp::Min:
    case IrOp::Max:
    case IrOp::Dot:
        return true;
    default:
        return false;
    }
}

bool isIrOpFoldable(const IrOp op) noexcept
{
    switch (op)
    {
    case IrOp::Constant:
    case IrOp::Parameter:
    case IrOp::Input:
    case IrOp::Interpolator:
    case IrOp::TextureSample:
    case IrOp::Collection:
        return false;
    default:
        return true;
    }
}

}   // namespace gp::materialc
