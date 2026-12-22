// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "hlsl/MaterialHlslEmitter.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include <bit>
#include <charconv>
#include <cmath>

namespace gp::materialc
{

namespace
{

/// @brief Swizzle letters by component.
constexpr char kComponentNames[4]{ 'x', 'y', 'z', 'w' };

/// @brief Appends an unsigned integer in decimal.
/// @param[in,out] out Destination.
/// @param[in] value Value.
void appendUInt(gp::String& out, const UInt32 value) noexcept
{
    char buffer[16]{};
    const std::to_chars_result result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    out.append(buffer, static_cast<gp::USize>(result.ptr - buffer));
}

/// @brief Appends a float literal that reads back to the same bits.
/// @details `std::to_chars` gives the shortest round-trip spelling, independent of locale, so equal IR always gives
///          equal bytes. Infinities and NaNs have no literal: they are spelled as their bit pattern.
/// @param[in,out] out Destination.
/// @param[in] value Value.
void appendFloat(gp::String& out, const Float32 value) noexcept
{
    if (!std::isfinite(value))
    {
        char buffer[16]{};
        const std::to_chars_result result =
            std::to_chars(buffer, buffer + sizeof(buffer), std::bit_cast<UInt32>(value), 16);
        out.append("asfloat(0x");
        out.append(buffer, static_cast<gp::USize>(result.ptr - buffer));
        out.append("u)");
        return;
    }

    char buffer[32]{};
    const std::to_chars_result result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    const gp::USize length = static_cast<gp::USize>(result.ptr - buffer);
    out.append(buffer, length);
    bool hasPointOrExponent = false;
    for (gp::USize i = 0u; i < length; ++i)
    {
        hasPointOrExponent = hasPointOrExponent || buffer[i] == '.' || buffer[i] == 'e';
    }
    out.append(hasPointOrExponent ? "f" : ".0f");
}

/// @brief Appends the HLSL type of a `width`-component float.
/// @param[in,out] out Destination.
/// @param[in] width Components in `[1, 4]`.
void appendFloatType(gp::String& out, const UInt32 width) noexcept
{
    out.append("float");
    if (width > 1u)
    {
        out += static_cast<char>('0' + width);
    }
}

/// @brief Appends `.x`, `.xy` or `.xyz` (nothing for `width == 4`).
/// @param[in,out] out Destination.
/// @param[in] width Components to keep.
void appendPrefixMask(gp::String& out, const UInt32 width) noexcept
{
    if (width < 4u)
    {
        out += '.';
        for (UInt32 i = 0u; i < width; ++i)
        {
            out += kComponentNames[i];
        }
    }
}

/// @brief HLSL name of an `IrInput`.
/// @param[in] input Input index.
/// @return Field name in the template's parameter structs.
const char* getInputField(const UInt32 input) noexcept
{
    switch (static_cast<IrInput>(input))
    {
    case IrInput::TexCoord:
        return "texCoord";
    case IrInput::WorldPosition:
        return "worldPosition";
    case IrInput::VertexColor:
        return "vertexColor";
    default:
        return "time";
    }
}

/// @brief HLSL name of a template output field.
/// @param[in] output Output.
/// @return Field name.
const char* getOutputField(const MaterialOutput output) noexcept
{
    switch (output)
    {
    case MaterialOutput::BaseColor:
        return "baseColor";
    case MaterialOutput::Metallic:
        return "metallic";
    case MaterialOutput::Roughness:
        return "roughness";
    case MaterialOutput::Normal:
        return "normal";
    case MaterialOutput::Emissive:
        return "emissive";
    case MaterialOutput::Opacity:
        return "opacity";
    case MaterialOutput::AmbientOcclusion:
        return "ambientOcclusion";
    case MaterialOutput::WorldPositionOffset:
        return "worldPositionOffset";
    default:
        return "interpolators";
    }
}

/// @brief Plain HLSL spelling of an operation that maps to one intrinsic or operator.
/// @param[in] op Operation.
/// @return Intrinsic name, operator (`"+"`), or null for operations spelled another way.
const char* getPlainSpelling(const IrOp op) noexcept
{
    switch (op)
    {
    case IrOp::Add:
        return "+";
    case IrOp::Subtract:
        return "-";
    case IrOp::Multiply:
        return "*";
    case IrOp::Divide:
        return "/";
    case IrOp::Min:
        return "min";
    case IrOp::Max:
        return "max";
    case IrOp::Dot:
        return "dot";
    case IrOp::Power:
        return "pow";
    case IrOp::Lerp:
        return "lerp";
    case IrOp::Saturate:
        return "saturate";
    case IrOp::Sin:
        return "sin";
    case IrOp::Cos:
        return "cos";
    case IrOp::Abs:
        return "abs";
    case IrOp::Floor:
        return "floor";
    case IrOp::Frac:
        return "frac";
    case IrOp::Sqrt:
        return "sqrt";
    case IrOp::Normalize:
        return "normalize";
    default:
        return nullptr;
    }
}

/// @brief `DualNumber.hlsli` function of an operation.
/// @param[in] op Operation.
/// @return Function name, or null for operations with no derivative rule (they cut the dual chain).
const char* getDualFunction(const IrOp op) noexcept
{
    switch (op)
    {
    case IrOp::Add:
        return "dualAdd";
    case IrOp::Subtract:
        return "dualSubtract";
    case IrOp::Multiply:
        return "dualMultiply";
    case IrOp::Divide:
        return "dualDivide";
    case IrOp::Min:
        return "dualMin";
    case IrOp::Max:
        return "dualMax";
    case IrOp::Dot:
        return "dualDot";
    case IrOp::Power:
        return "dualPower";
    case IrOp::Lerp:
        return "dualLerp";
    case IrOp::Saturate:
        return "dualSaturate";
    case IrOp::Sin:
        return "dualSin";
    case IrOp::Cos:
        return "dualCos";
    case IrOp::Abs:
        return "dualAbs";
    case IrOp::Floor:
        return "dualFloor";
    case IrOp::Frac:
        return "dualFrac";
    case IrOp::Sqrt:
        return "dualSqrt";
    case IrOp::Normalize:
        return "dualNormalize";
    default:
        return nullptr;
    }
}

/// @brief Tells whether a dual operand can flow through an operation (it has a derivative rule).
/// @param[in] op Operation.
/// @return True for arithmetic, `Swizzle` and `Append`.
bool carriesDerivatives(const IrOp op) noexcept
{
    return getDualFunction(op) != nullptr || op == IrOp::Swizzle || op == IrOp::Append;
}

/// @brief Emits one stage function.
class FunctionEmitter final
{
public:
    /// @brief Binds a function and classifies its values.
    /// @param[in] function Optimized function.
    /// @param[in] isPixelStage True for the pixel stage (the only one with derivatives).
    /// @param[in,out] out Destination.
    FunctionEmitter(const IrFunction& function, const bool isPixelStage, gp::String& out) noexcept
        : m_function(function)
        , m_isPixelStage(isPixelStage)
        , m_out(out)
    {
        classifyDualValues();
    }

    /// @brief Writes the function body statements and output stores.
    void emitBody() noexcept
    {
        for (UInt32 index = 0u; index < m_function.instructions.size(); ++index)
        {
            emitInstruction(index);
        }
        for (const IrOutputBinding& binding: m_function.outputs)
        {
            m_out.append("    outputs.");
            m_out.append(getOutputField(binding.output));
            if (binding.output >= MaterialOutput::CustomInterpolator0)
            {
                m_out += '[';
                appendUInt(
                    m_out,
                    static_cast<UInt32>(binding.output) - static_cast<UInt32>(MaterialOutput::CustomInterpolator0)
                );
                m_out += ']';
                appendPrefixMask(m_out, m_function.instructions[binding.value].width);
            }
            m_out.append(" = ");
            appendRef(binding.value, false);
            m_out.append(";\n");
        }
    }

private:
    /// @brief Marks a value dual when it varies over the screen and a texture UV depends on it.
    void classifyDualValues() noexcept
    {
        const UInt32 count = static_cast<UInt32>(m_function.instructions.size());
        m_isDual.resize(count, 0u);
        if (!m_isPixelStage)
        {
            return;
        }

        gp::Vector<UInt8> varies{};
        varies.resize(count, 0u);
        for (UInt32 index = 0u; index < count; ++index)
        {
            const IrInstruction& instruction = m_function.instructions[index];
            if (instruction.op == IrOp::Input)
            {
                varies[index] = (instruction.immediate != static_cast<UInt32>(IrInput::Time)) ? 1u : 0u;
            }
            else if (instruction.op == IrOp::Interpolator)
            {
                varies[index] = 1u;
            }
            else if (carriesDerivatives(instruction.op))
            {
                for (UInt32 i = 0u; i < getIrOperandCount(instruction.op); ++i)
                {
                    varies[index] = varies[index] | varies[instruction.operands[i]];
                }
            }
        }

        gp::Vector<UInt8> feedsUv{};
        feedsUv.resize(count, 0u);
        for (UInt32 index = count; index-- > 0u;)
        {
            const IrInstruction& instruction = m_function.instructions[index];
            if (instruction.op == IrOp::TextureSample)
            {
                feedsUv[instruction.operands[0]] = 1u;
            }
            else if (feedsUv[index] != 0u && carriesDerivatives(instruction.op))
            {
                for (UInt32 i = 0u; i < getIrOperandCount(instruction.op); ++i)
                {
                    feedsUv[instruction.operands[i]] = 1u;
                }
            }
            m_isDual[index] = varies[index] & feedsUv[index];
        }
    }

    /// @brief Appends a reference to `value`, converted to dual or plain as the consumer needs.
    /// @param[in] value Value id.
    /// @param[in] wantDual True when the consumer is a dual operation.
    void appendRef(const IrValueId value, const bool wantDual) noexcept
    {
        const bool isDual = m_isDual[value] != 0u;
        if (wantDual && !isDual)
        {
            m_out.append("dualConstant(v");
            appendUInt(m_out, value);
            m_out += ')';
            return;
        }
        m_out += 'v';
        appendUInt(m_out, value);
        if (!wantDual && isDual)
        {
            m_out.append(".value");
        }
    }

    /// @brief Appends `component` of a reference: `v3.dx` style access to a dual's member.
    /// @param[in] value Dual value id.
    /// @param[in] member `"value"`, `"dx"` or `"dy"`.
    void appendMember(const IrValueId value, const char* const member) noexcept
    {
        if (m_isDual[value] == 0u)
        {
            // A plain operand of a dual `Append`: its value, or a zero derivative of the same type.
            const bool isValue = member[0] == 'v';
            m_out.append(isValue ? "v" : "(v");
            appendUInt(m_out, value);
            m_out.append(isValue ? "" : " * 0.0f)");
            return;
        }
        appendRef(value, true);
        m_out += '.';
        m_out.append(member);
    }

    /// @brief Appends `swizzle` letters of a `Swizzle` instruction.
    /// @param[in] instruction Swizzle instruction.
    void appendSwizzleMask(const IrInstruction& instruction) noexcept
    {
        m_out += '.';
        for (UInt32 i = 0u; i < instruction.width; ++i)
        {
            m_out += kComponentNames[getIrSwizzleComponent(instruction.aux, i)];
        }
    }

    /// @brief Writes `const <type> v<index> = <expression>;`.
    /// @param[in] index Instruction index.
    void emitInstruction(const UInt32 index) noexcept
    {
        const IrInstruction& instruction = m_function.instructions[index];
        const bool isDual = m_isDual[index] != 0u;

        m_out.append("    const ");
        if (isDual)
        {
            m_out.append("Dual<");
            appendFloatType(m_out, instruction.width);
            m_out += '>';
        }
        else
        {
            appendFloatType(m_out, instruction.width);
        }
        m_out.append(" v");
        appendUInt(m_out, index);
        m_out.append(" = ");
        emitExpression(instruction, isDual);
        m_out.append(";\n");
    }

    /// @brief Writes the right-hand side of one instruction.
    /// @param[in] instruction Instruction.
    /// @param[in] isDual True when the result is a `Dual<floatN>`.
    void emitExpression(const IrInstruction& instruction, const bool isDual) noexcept
    {
        const UInt32 operandCount = getIrOperandCount(instruction.op);
        switch (instruction.op)
        {
        case IrOp::Constant:
            if (instruction.width > 1u)
            {
                appendFloatType(m_out, instruction.width);
                m_out += '(';
            }
            for (UInt32 i = 0u; i < instruction.width; ++i)
            {
                m_out.append((i > 0u) ? ", " : "");
                appendFloat(m_out, instruction.constant[i]);
            }
            m_out.append((instruction.width > 1u) ? ")" : "");
            return;
        case IrOp::Parameter:
            m_out.append("loadMaterialVector(parameters.parameterOffset, ");
            appendUInt(m_out, instruction.immediate);
            m_out.append("u)");
            appendPrefixMask(m_out, instruction.width);
            return;
        case IrOp::Collection:
            m_out.append("loadMaterialCollectionVector(");
            appendUInt(m_out, instruction.immediate);
            m_out.append("u)");
            return;
        case IrOp::Input:
            m_out.append("parameters.");
            m_out.append(getInputField(instruction.immediate));
            m_out.append(
                (m_isPixelStage && !isDual && instruction.immediate != static_cast<UInt32>(IrInput::Time)) ? ".value"
                                                                                                           : ""
            );
            return;
        case IrOp::Interpolator:
            m_out.append("parameters.interpolators[");
            appendUInt(m_out, instruction.immediate);
            m_out.append(isDual ? "]" : "].value");
            return;
        case IrOp::TextureSample:
            emitTextureSample(instruction);
            return;
        case IrOp::Swizzle:
            if (isDual)
            {
                m_out.append("makeDual(");
                const char* const members[3]{ "value", "dx", "dy" };
                for (UInt32 m = 0u; m < 3u; ++m)
                {
                    m_out.append((m > 0u) ? ", " : "");
                    appendMember(instruction.operands[0], members[m]);
                    appendSwizzleMask(instruction);
                }
                m_out += ')';
                return;
            }
            appendRef(instruction.operands[0], false);
            appendSwizzleMask(instruction);
            return;
        case IrOp::Append:
            if (isDual)
            {
                m_out.append("makeDual(");
                const char* const members[3]{ "value", "dx", "dy" };
                for (UInt32 m = 0u; m < 3u; ++m)
                {
                    m_out.append((m > 0u) ? ", " : "");
                    appendFloatType(m_out, instruction.width);
                    m_out += '(';
                    appendMember(instruction.operands[0], members[m]);
                    m_out.append(", ");
                    appendMember(instruction.operands[1], members[m]);
                    m_out += ')';
                }
                m_out += ')';
                return;
            }
            appendFloatType(m_out, instruction.width);
            m_out += '(';
            appendRef(instruction.operands[0], false);
            m_out.append(", ");
            appendRef(instruction.operands[1], false);
            m_out += ')';
            return;
        case IrOp::NormalMapUnpack:
            m_out.append("unpackMaterialNormalMap(");
            appendRef(instruction.operands[0], false);
            m_out += ')';
            return;
        default:
            break;
        }

        // Arithmetic: a `dual*` call, an infix operator, or an intrinsic call.
        const char* const plain = getPlainSpelling(instruction.op);
        const bool isOperator = plain[1] == '\0' && !(plain[0] >= 'a' && plain[0] <= 'z');
        if (!isDual && isOperator)
        {
            m_out += '(';
            appendRef(instruction.operands[0], false);
            m_out += ' ';
            m_out.append(plain);
            m_out += ' ';
            appendRef(instruction.operands[1], false);
            m_out += ')';
            return;
        }
        m_out.append(isDual ? getDualFunction(instruction.op) : plain);
        m_out += '(';
        for (UInt32 i = 0u; i < operandCount; ++i)
        {
            m_out.append((i > 0u) ? ", " : "");
            appendRef(instruction.operands[i], isDual);
        }
        m_out += ')';
    }

    /// @brief Writes a texture sample: `SampleGrad` when its UV is dual, the top mip otherwise.
    /// @param[in] instruction `TextureSample` instruction.
    void emitTextureSample(const IrInstruction& instruction) noexcept
    {
        const bool isColor = instruction.aux == static_cast<UInt8>(MaterialTextureSampleMode::Color);
        const IrValueId uv = instruction.operands[0];
        m_out.append(isColor ? "decodeMaterialSrgb(" : "");
        if (m_isDual[uv] != 0u)
        {
            m_out.append(
                "sampleMaterialTextureGrad(loadMaterialTexture(parameters.parameterOffset, " "GP_MATERIAL_PARAMETER_VECTORS, "
            );
            appendUInt(m_out, instruction.immediate);
            m_out.append("u), ");
            appendMember(uv, "value");
            m_out.append(", ");
            appendMember(uv, "dx");
            m_out.append(", ");
            appendMember(uv, "dy");
            m_out.append(", parameters.textureMipBias)");
        }
        else
        {
            m_out.append(
                "sampleMaterialTextureLevel(loadMaterialTexture(parameters.parameterOffset, " "GP_MATERIAL_PARAMETER_VECTORS, "
            );
            appendUInt(m_out, instruction.immediate);
            m_out.append("u), ");
            appendRef(uv, false);
            m_out += ')';
        }
        m_out.append(isColor ? ")" : "");
    }

    const IrFunction& m_function;
    const bool m_isPixelStage;
    gp::String& m_out;
    gp::Vector<UInt8> m_isDual{};
};

/// @brief Appends `#define <name> <value>\n`.
/// @param[in,out] out Destination.
/// @param[in] name Macro name.
/// @param[in] value Macro value.
void appendDefine(gp::String& out, const char* const name, const UInt32 value) noexcept
{
    out.append("#define ");
    out.append(name);
    out += ' ';
    appendUInt(out, value);
    out += '\n';
}

}   // namespace

void emitMaterialHlsl(
    const IrFunction& vertexFunction, const IrFunction& pixelFunction, const MaterialHlslDesc& desc, gp::String& outHlsl
) noexcept
{
    using rendercore::MaterialPermutationFlags;
    const auto hasFlag = [&desc](const MaterialPermutationFlags flag) -> UInt32
    {
        return ((desc.flags & flag) != MaterialPermutationFlags::None) ? 1u : 0u;
    };

    outHlsl.clear();
    outHlsl.append("// Generated by materialc from a material graph. Do not edit: change the graph and recompile.\n\n");
    outHlsl.append("#pragma once\n\n");
    appendDefine(outHlsl, "GP_MATERIAL_SHADING_MODEL", static_cast<UInt32>(desc.shadingModel));
    appendDefine(outHlsl, "GP_MATERIAL_MASKED", hasFlag(MaterialPermutationFlags::Masked));
    appendDefine(outHlsl, "GP_MATERIAL_WPO", hasFlag(MaterialPermutationFlags::WorldPositionOffset));
    appendDefine(outHlsl, "GP_MATERIAL_TWO_SIDED", hasFlag(MaterialPermutationFlags::TwoSided));
    appendDefine(outHlsl, "GP_MATERIAL_INTERPOLATOR_COUNT", desc.interpolatorCount);
    appendDefine(outHlsl, "GP_MATERIAL_PARAMETER_VECTORS", desc.parameterVectorCount);
    appendDefine(outHlsl, "GP_MATERIAL_TEXTURE_PARAMETERS", desc.textureParameterCount);
    outHlsl.append("\n#include \"");
    outHlsl.append(kMaterialTemplateVirtualPath);
    outHlsl.append("\"\n\n");

    outHlsl.append(
        "void GP_MATERIAL_SYMBOL(evaluateMaterialVertex)(MaterialVertexParameters parameters, " "inout MaterialVertexOutputs outputs)\n{\n"
    );
    FunctionEmitter vertexEmitter(vertexFunction, false, outHlsl);
    vertexEmitter.emitBody();
    outHlsl.append("}\n\n");

    outHlsl.append(
        "void GP_MATERIAL_SYMBOL(evaluateMaterialPixel)(MaterialPixelParameters parameters, " "inout MaterialPixelOutputs outputs)\n{\n"
    );
    FunctionEmitter pixelEmitter(pixelFunction, true, outHlsl);
    pixelEmitter.emitBody();
    outHlsl.append("}\n");
}

}   // namespace gp::materialc
