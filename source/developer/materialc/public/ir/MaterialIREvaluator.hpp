// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "ir/MaterialIR.hpp"

namespace gp::materialc
{

/// @brief A value and its screen-space partial derivatives: the CPU twin of `Dual<float4>` (`DualNumber.hlsli`).
/// @details Lanes at and above the producing instruction's width are always 0.
struct IrDualValue
{
    Float32 value[4]{ 0.0f, 0.0f, 0.0f, 0.0f };   ///< Value.
    Float32 dx[4]{ 0.0f, 0.0f, 0.0f, 0.0f };      ///< `d/dx` in pixels.
    Float32 dy[4]{ 0.0f, 0.0f, 0.0f, 0.0f };      ///< `d/dy` in pixels.
};

/// @brief Everything an `IrFunction` reads, for `evaluateIrFunction`.
struct IrEvaluationInputs
{
    IrDualValue inputs[4]{};                       ///< Indexed by `IrInput`; seed the derivatives of the varying ones.
    IrDualValue interpolators[4]{};                ///< Custom interpolators (pixel stage).
    const Float32* parameterVectors{ nullptr };    ///< `4 * parameterVectorCount` floats.
    UInt32 parameterVectorCount{ 0u };             ///< Parameter vectors available.
    const Float32* collectionVectors{ nullptr };   ///< `4 * kMaterialCollectionVectorCount` floats, or null (zeros).
    Float32 textureSample[4]{ 0.0f, 0.0f, 0.0f, 0.0f };   ///< Texel every `TextureSample` returns (before decoding).
};

/// @brief Evaluates one arithmetic instruction with forward-mode derivatives.
/// @details The same derivative rules as `DualNumber.hlsli`, lane for lane. Constant folding calls it with zero
///          operand derivatives; the unit tests call it to check the rules against finite differences.
/// @param[in] instruction An instruction for which `isIrOpFoldable` holds.
/// @param[in] operands One value per operand (`getIrOperandCount`); the rest may be null.
/// @param[out] outResult Receives the value and derivatives.
/// @return False when the operation is not foldable or an operand is missing.
[[nodiscard]] GP_MATERIALC_API bool evaluateIrInstruction(
    const IrInstruction& instruction, const IrDualValue* const (&operands)[3], IrDualValue& outResult
) noexcept;

/// @brief Evaluates every instruction of a function, in order.
/// @param[in] function Function to run.
/// @param[in] inputs Inputs, parameters and the texel textures return.
/// @param[out] outValues Receives one value per instruction.
/// @return False when an instruction reads a parameter outside `inputs` or an operand is invalid.
[[nodiscard]] GP_MATERIALC_API bool evaluateIrFunction(
    const IrFunction& function, const IrEvaluationInputs& inputs, gp::Vector<IrDualValue>& outValues
) noexcept;

}   // namespace gp::materialc
