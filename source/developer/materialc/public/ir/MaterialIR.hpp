// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "graph/MaterialGraph.hpp"

namespace gp::materialc
{

/// @brief Index of an instruction in its `IrFunction`; in SSA form it also names the instruction's value.
using IrValueId = UInt32;

/// @brief Sentinel for "no operand".
inline constexpr IrValueId kInvalidIrValue = 0xFFFFFFFFu;

/// @brief Operation of one IR instruction.
/// @details Every arithmetic operation takes operands of its own width: lowering inserts an explicit `Swizzle`
///          (broadcast `.xxx`) wherever the graph mixes a scalar with a vector, so the IR carries no implicit
///          conversions. `Dot` is the only operation whose result is narrower than its operands.
enum class IrOp : UInt8
{
    Constant = 0,      //<! `constant[0..width)`.
    Parameter,         //<! Parameter vector `immediate`, first `width` components.
    Input,             //<! Geometry or frame input `immediate` (`IrInput`).
    Interpolator,      //<! Custom interpolator `immediate`, pixel stage only (`float4`).
    TextureSample,     //<! Texture parameter `immediate` at UV operand 0 (`float4`); `aux` is the sample mode.
    Add,               //<! `a + b`.
    Subtract,          //<! `a - b`.
    Multiply,          //<! `a * b`.
    Divide,            //<! `a / b`.
    Min,               //<! `min(a, b)`.
    Max,               //<! `max(a, b)`.
    Dot,               //<! `dot(a, b)`, `float`.
    Power,             //<! `pow(a, b)`.
    Lerp,              //<! `lerp(a, b, t)`.
    Saturate,          //<! `saturate(a)`.
    Sin,               //<! `sin(a)`.
    Cos,               //<! `cos(a)`.
    Abs,               //<! `abs(a)`.
    Floor,             //<! `floor(a)`.
    Frac,              //<! `frac(a)`.
    Sqrt,              //<! `sqrt(a)`.
    Normalize,         //<! `normalize(a)`.
    Swizzle,           //<! Component `i` is operand component `(aux >> 2i) & 3`.
    Append,            //<! Operand 0's components, then operand 1's.
    NormalMapUnpack,   //<! `float2` normal map texels to a unit `float3`.
    Collection         //<! Parameter collection vector `immediate` (`float4`), shared by every material.
};

/// @brief Geometry or frame input an `IrOp::Input` reads.
enum class IrInput : UInt8
{
    TexCoord = 0,    //<! `float2`, varies per pixel.
    WorldPosition,   //<! `float3`, varies per pixel.
    VertexColor,     //<! `float4`, varies per pixel.
    Time             //<! `float`, constant over a frame.
};

/// @brief One SSA instruction (36 bytes): an operation, its width, operands and literal payload.
struct IrInstruction
{
    IrOp op{ IrOp::Constant };   ///< Operation.
    UInt8 width{ 1u };           ///< Result components in `[1, 4]`.
    UInt8 aux{ 0u };             ///< `Swizzle` packed components or `TextureSample` mode.
    UInt8 reserved{ 0u };        ///< Always 0, so instructions compare and hash as bytes.
    IrValueId operands[3]{ kInvalidIrValue, kInvalidIrValue, kInvalidIrValue };   ///< Earlier instructions.
    UInt32 immediate{ 0u };                          ///< Parameter, input, interpolator or texture index.
    Float32 constant[4]{ 0.0f, 0.0f, 0.0f, 0.0f };   ///< `Constant` payload; unused lanes are 0.
};

static_assert(sizeof(IrInstruction) == 36u, "IrInstruction must stay tightly packed.");

/// @brief Binds an output of the template to the value that drives it.
struct IrOutputBinding
{
    MaterialOutput output{ MaterialOutput::BaseColor };   ///< Template field.
    IrValueId value{ kInvalidIrValue };                   ///< Instruction computing it (same width as the field).
};

/// @brief One stage of a compiled material in SSA form.
/// @details Instructions are in evaluation order: every operand names an earlier instruction. After
///          `optimizeIrFunction` the order is canonical (a post-order walk from the outputs), so equal graphs give
///          equal instruction arrays.
struct IrFunction
{
    gp::Vector<IrInstruction> instructions{};   ///< SSA instructions.
    gp::Vector<IrOutputBinding> outputs{};      ///< Connected outputs, in `MaterialOutput` order.
};

/// @brief Number of operands an operation reads.
/// @param[in] op Operation.
/// @return `0` to `3`.
[[nodiscard]] GP_MATERIALC_API UInt32 getIrOperandCount(IrOp op) noexcept;

/// @brief Tells whether swapping the two operands leaves the result unchanged.
/// @param[in] op Operation.
/// @return True for `Add`, `Multiply`, `Min`, `Max`, `Dot`.
[[nodiscard]] GP_MATERIALC_API bool isIrOpCommutative(IrOp op) noexcept;

/// @brief Tells whether an operation is pure arithmetic, so it folds when every operand is a constant.
/// @param[in] op Operation.
/// @return False for `Constant`, `Parameter`, `Input`, `Interpolator`, `TextureSample`.
[[nodiscard]] GP_MATERIALC_API bool isIrOpFoldable(IrOp op) noexcept;

/// @brief Packs a swizzle into `IrInstruction::aux`.
/// @param[in] components Source component of each result component.
/// @param[in] width Result components in `[1, 4]`.
/// @return Packed swizzle (2 bits per component).
[[nodiscard]] constexpr UInt8 packIrSwizzle(const UInt8 (&components)[4], const UInt32 width) noexcept
{
    UInt32 packed = 0u;
    for (UInt32 i = 0u; i < width; ++i)
    {
        packed |= static_cast<UInt32>(components[i] & 3u) << (i * 2u);
    }
    return static_cast<UInt8>(packed);
}

/// @brief Reads one component of a packed swizzle.
/// @param[in] aux Packed swizzle.
/// @param[in] index Result component.
/// @return Source component in `[0, 3]`.
[[nodiscard]] constexpr UInt32 getIrSwizzleComponent(const UInt8 aux, const UInt32 index) noexcept
{
    return (static_cast<UInt32>(aux) >> (index * 2u)) & 3u;
}

static_assert(getIrSwizzleComponent(packIrSwizzle({ 2u, 1u, 0u, 3u }, 3u), 0u) == 2u);
static_assert(getIrSwizzleComponent(packIrSwizzle({ 2u, 1u, 0u, 3u }, 3u), 2u) == 0u);

}   // namespace gp::materialc
