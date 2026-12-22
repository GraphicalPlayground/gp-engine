// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ir/MaterialIRLowering.hpp"
#include "containers/strings/FixedString.hpp"
#include "logging/LogFormatter.hpp"
#include <utility>

namespace gp::materialc
{

namespace
{

/// @brief Formats `"node <id>: <reason>"` into `outError`.
/// @param[in] node Offending node.
/// @param[in] reason Short reason.
/// @param[out] outError Receives the message.
/// @return Always false, so callers can `return fail(...)`.
bool fail(const MaterialNodeId node, const char* const reason, gp::String& outError) noexcept
{
    gp::FixedString<192> message{};
    outError = gp::String(gp::log::formatTo(message, "node {}: {}", node, reason));
    return false;
}

/// @brief Maps a graph operation to its IR operation.
/// @param[in] kind Arithmetic node kind.
/// @return The IR operation (`IrOp::Constant` for a non-arithmetic kind).
IrOp toIrOp(const MaterialNodeKind kind) noexcept
{
    switch (kind)
    {
    case MaterialNodeKind::Add:
        return IrOp::Add;
    case MaterialNodeKind::Subtract:
        return IrOp::Subtract;
    case MaterialNodeKind::Multiply:
        return IrOp::Multiply;
    case MaterialNodeKind::Divide:
        return IrOp::Divide;
    case MaterialNodeKind::Min:
        return IrOp::Min;
    case MaterialNodeKind::Max:
        return IrOp::Max;
    case MaterialNodeKind::Dot:
        return IrOp::Dot;
    case MaterialNodeKind::Power:
        return IrOp::Power;
    case MaterialNodeKind::Lerp:
        return IrOp::Lerp;
    case MaterialNodeKind::Saturate:
        return IrOp::Saturate;
    case MaterialNodeKind::Sin:
        return IrOp::Sin;
    case MaterialNodeKind::Cos:
        return IrOp::Cos;
    case MaterialNodeKind::Abs:
        return IrOp::Abs;
    case MaterialNodeKind::Floor:
        return IrOp::Floor;
    case MaterialNodeKind::Frac:
        return IrOp::Frac;
    case MaterialNodeKind::Sqrt:
        return IrOp::Sqrt;
    case MaterialNodeKind::Normalize:
        return IrOp::Normalize;
    case MaterialNodeKind::Append:
        return IrOp::Append;
    case MaterialNodeKind::NormalMapUnpack:
        return IrOp::NormalMapUnpack;
    default:
        return IrOp::Constant;
    }
}

/// @brief Lowers the nodes one stage reaches into one `IrFunction`.
class StageLowerer final
{
public:
    /// @brief Binds the graph, the parameter numbering and the function to fill.
    /// @param[in] graph Source graph.
    /// @param[in] parameterIndices Per node, its parameter or texture index (`kInvalidIrValue` otherwise).
    /// @param[in] interpolatorWidths Width of each custom interpolator's vertex value (pixel stage reads).
    /// @param[in] isVertexStage True for the vertex stage.
    /// @param[out] function Function to fill.
    /// @param[out] error Receives the failure message.
    StageLowerer(
        const MaterialGraph& graph,
        const gp::Vector<UInt32>& parameterIndices,
        const UInt32 (&interpolatorWidths)[rendercore::kMaxMaterialCustomInterpolators],
        const bool isVertexStage,
        IrFunction& function,
        gp::String& error
    ) noexcept
        : m_graph(graph)
        , m_parameterIndices(parameterIndices)
        , m_interpolatorWidths(interpolatorWidths)
        , m_isVertexStage(isVertexStage)
        , m_function(function)
        , m_error(error)
    {}

    /// @brief Lowers every node the stage's outputs reach, then binds the outputs.
    /// @return False on the first error.
    [[nodiscard]] bool run() noexcept
    {
        const gp::Vector<MaterialNode>& nodes = m_graph.getNodes();
        const UInt32 nodeCount = static_cast<UInt32>(nodes.size());
        gp::Vector<UInt8> isReached{};
        isReached.resize(nodeCount, 0u);
        m_nodeValues.resize(nodeCount, kInvalidIrValue);

        for (UInt32 slot = 0u; slot < kMaterialOutputCount; ++slot)
        {
            const MaterialNodeId root = m_graph.getOutput(static_cast<MaterialOutput>(slot));
            if (root == kInvalidMaterialNode ||
                isVertexMaterialOutput(static_cast<MaterialOutput>(slot)) != m_isVertexStage)
            {
                continue;
            }
            if (root >= nodeCount)
            {
                return fail(root, "output names a missing node", m_error);
            }
            isReached[root] = 1u;
        }

        // Inputs always precede their users, so one descending sweep marks everything an output reaches.
        for (UInt32 id = nodeCount; id-- > 0u;)
        {
            if (isReached[id] == 0u)
            {
                continue;
            }
            const MaterialNode& node = nodes[id];
            if (node.kind == MaterialNodeKind::CustomInterpolator)
            {
                if (m_isVertexStage)
                {
                    return fail(id, "a custom interpolator is read by the vertex stage", m_error);
                }
                continue;   // Its input belongs to the vertex stage.
            }
            for (const MaterialNodeId input: node.inputs)
            {
                if (input == kInvalidMaterialNode)
                {
                    continue;
                }
                if (input >= id)
                {
                    return fail(id, "an input names a later or missing node", m_error);
                }
                isReached[input] = 1u;
            }
        }

        for (UInt32 id = 0u; id < nodeCount; ++id)
        {
            if (isReached[id] != 0u && !lowerNode(id, nodes[id]))
            {
                return false;
            }
        }
        return bindOutputs();
    }

private:
    /// @brief Appends an instruction.
    /// @param[in] instruction Instruction to append.
    /// @return Its value id.
    IrValueId push(const IrInstruction& instruction) noexcept
    {
        m_function.instructions.pushBack(instruction);
        return static_cast<IrValueId>(m_function.instructions.size() - 1u);
    }

    /// @brief Returns the width of a value.
    /// @param[in] value Value id.
    /// @return Components in `[1, 4]`.
    [[nodiscard]] UInt32 widthOf(const IrValueId value) const noexcept
    {
        return m_function.instructions[value].width;
    }

    /// @brief Appends `value.<components>`.
    /// @param[in] value Source value.
    /// @param[in] components Source component of each result component.
    /// @param[in] width Result width.
    /// @return The swizzle's value id.
    IrValueId pushSwizzle(const IrValueId value, const UInt8 (&components)[4], const UInt32 width) noexcept
    {
        IrInstruction instruction{};
        instruction.op = IrOp::Swizzle;
        instruction.width = static_cast<UInt8>(width);
        instruction.aux = packIrSwizzle(components, width);
        instruction.operands[0] = value;
        return push(instruction);
    }

    /// @brief Fits a value to `width`: unchanged when equal, broadcast when scalar, truncated when allowed.
    /// @param[in] node Node reported on failure.
    /// @param[in] value Value to fit.
    /// @param[in] width Target width.
    /// @param[in] canTruncate True to keep the first `width` components of a wider value.
    /// @param[out] outValue Receives the fitted value.
    /// @return False when the widths cannot be reconciled.
    bool
        fit(const MaterialNodeId node,
            const IrValueId value,
            const UInt32 width,
            const bool canTruncate,
            IrValueId& outValue) noexcept
    {
        const UInt32 sourceWidth = widthOf(value);
        if (sourceWidth == width)
        {
            outValue = value;
            return true;
        }
        if (sourceWidth == 1u)
        {
            outValue = pushSwizzle(value, { 0u, 0u, 0u, 0u }, width);
            return true;
        }
        if (canTruncate && sourceWidth > width)
        {
            outValue = pushSwizzle(value, { 0u, 1u, 2u, 3u }, width);
            return true;
        }
        return fail(node, "operand widths do not match", m_error);
    }

    /// @brief Reads the lowered value of input `slot` of `node`.
    /// @param[in] id Node id.
    /// @param[in] node Node.
    /// @param[in] slot Input slot.
    /// @param[out] outValue Receives the value id.
    /// @return False when the input is missing or is a texture parameter.
    bool readInput(const MaterialNodeId id, const MaterialNode& node, const UInt32 slot, IrValueId& outValue) noexcept
    {
        const MaterialNodeId input = node.inputs[slot];
        if (input == kInvalidMaterialNode || m_nodeValues[input] == kInvalidIrValue)
        {
            return fail(id, "an operand is missing or is not a value", m_error);
        }
        outValue = m_nodeValues[input];
        return true;
    }

    /// @brief Lowers one reached node.
    /// @param[in] id Node id.
    /// @param[in] node Node.
    /// @return False on a type error.
    bool lowerNode(const MaterialNodeId id, const MaterialNode& node) noexcept
    {
        IrInstruction instruction{};
        switch (node.kind)
        {
        case MaterialNodeKind::Constant:
            if (node.componentCount < 1u || node.componentCount > 4u)
            {
                return fail(id, "constant width is outside [1, 4]", m_error);
            }
            instruction.op = IrOp::Constant;
            instruction.width = node.componentCount;
            for (UInt32 i = 0u; i < node.componentCount; ++i)
            {
                instruction.constant[i] = node.value[i];
            }
            break;
        case MaterialNodeKind::ScalarParameter:
        case MaterialNodeKind::VectorParameter:
            instruction.op = IrOp::Parameter;
            instruction.width = (node.kind == MaterialNodeKind::ScalarParameter) ? 1u : 4u;
            instruction.immediate = m_parameterIndices[id];
            break;
        case MaterialNodeKind::TextureParameter:
            return true;   // Not a value: `TextureSample` reads its index.
        case MaterialNodeKind::CollectionParameter:
            if (node.interpolatorIndex >= rendercore::kMaterialCollectionVectorCount)
            {
                return fail(id, "a collection parameter slot is out of range", m_error);
            }
            instruction.op = IrOp::Collection;
            instruction.width = 4u;
            instruction.immediate = node.interpolatorIndex;
            break;
        case MaterialNodeKind::TextureSample:
        {
            const MaterialNodeId texture = node.inputs[0];
            if (texture == kInvalidMaterialNode ||
                m_graph.getNodes()[texture].kind != MaterialNodeKind::TextureParameter)
            {
                return fail(id, "a texture sample needs a texture parameter", m_error);
            }
            IrValueId uv = kInvalidIrValue;
            if (!readInput(id, node, 1u, uv))
            {
                return false;
            }
            if (widthOf(uv) != 2u)
            {
                return fail(id, "a texture sample needs a float2 UV", m_error);
            }
            instruction.op = IrOp::TextureSample;
            instruction.width = 4u;
            instruction.aux = static_cast<UInt8>(node.sampleMode);
            instruction.immediate = m_parameterIndices[texture];
            instruction.operands[0] = uv;
            break;
        }
        case MaterialNodeKind::TexCoord:
        case MaterialNodeKind::WorldPosition:
        case MaterialNodeKind::VertexColor:
        case MaterialNodeKind::Time:
        {
            constexpr UInt8 kWidths[4]{ 2u, 3u, 4u, 1u };
            const UInt32 input = static_cast<UInt32>(node.kind) - static_cast<UInt32>(MaterialNodeKind::TexCoord);
            instruction.op = IrOp::Input;
            instruction.width = kWidths[input];
            instruction.immediate = input;
            break;
        }
        case MaterialNodeKind::CustomInterpolator:
        {
            const UInt32 width = m_interpolatorWidths[node.interpolatorIndex];
            if (width == 0u)
            {
                return fail(id, "a custom interpolator has no vertex value", m_error);
            }
            instruction.op = IrOp::Interpolator;
            instruction.width = 4u;
            instruction.immediate = node.interpolatorIndex;
            const IrValueId full = push(instruction);
            m_nodeValues[id] = (width == 4u) ? full : pushSwizzle(full, { 0u, 1u, 2u, 3u }, width);
            return true;
        }
        case MaterialNodeKind::Swizzle:
        {
            IrValueId a = kInvalidIrValue;
            if (!readInput(id, node, 0u, a))
            {
                return false;
            }
            for (UInt32 i = 0u; i < node.componentCount; ++i)
            {
                if (node.swizzle[i] >= widthOf(a))
                {
                    return fail(id, "a swizzle reads past its operand's width", m_error);
                }
            }
            m_nodeValues[id] = pushSwizzle(a, node.swizzle, node.componentCount);
            return true;
        }
        case MaterialNodeKind::Lerp:
        {
            IrValueId a = kInvalidIrValue;
            IrValueId b = kInvalidIrValue;
            IrValueId t = kInvalidIrValue;
            if (!readInput(id, node, 0u, a) || !readInput(id, node, 1u, b) || !readInput(id, node, 2u, t))
            {
                return false;
            }
            const UInt32 width = (widthOf(a) > widthOf(b)) ? widthOf(a) : widthOf(b);
            if (!fit(id, a, width, false, a) || !fit(id, b, width, false, b) || !fit(id, t, width, false, t))
            {
                return false;
            }
            instruction.op = IrOp::Lerp;
            instruction.width = static_cast<UInt8>(width);
            instruction.operands[0] = a;
            instruction.operands[1] = b;
            instruction.operands[2] = t;
            break;
        }
        case MaterialNodeKind::Append:
        {
            IrValueId a = kInvalidIrValue;
            IrValueId b = kInvalidIrValue;
            if (!readInput(id, node, 0u, a) || !readInput(id, node, 1u, b))
            {
                return false;
            }
            const UInt32 width = widthOf(a) + widthOf(b);
            if (width > 4u)
            {
                return fail(id, "an append is wider than float4", m_error);
            }
            instruction.op = IrOp::Append;
            instruction.width = static_cast<UInt8>(width);
            instruction.aux = static_cast<UInt8>(widthOf(a));
            instruction.operands[0] = a;
            instruction.operands[1] = b;
            break;
        }
        case MaterialNodeKind::NormalMapUnpack:
        {
            IrValueId a = kInvalidIrValue;
            if (!readInput(id, node, 0u, a))
            {
                return false;
            }
            if (widthOf(a) < 2u)
            {
                return fail(id, "a normal map unpack needs at least two components", m_error);
            }
            instruction.op = IrOp::NormalMapUnpack;
            instruction.width = 3u;
            instruction.operands[0] = (widthOf(a) == 2u) ? a : pushSwizzle(a, { 0u, 1u, 2u, 3u }, 2u);
            break;
        }
        default:
        {
            instruction.op = toIrOp(node.kind);
            if (instruction.op == IrOp::Constant)
            {
                return fail(id, "unknown node kind", m_error);
            }
            IrValueId a = kInvalidIrValue;
            if (!readInput(id, node, 0u, a))
            {
                return false;
            }
            instruction.width = static_cast<UInt8>(widthOf(a));
            instruction.operands[0] = a;
            if (getIrOperandCount(instruction.op) == 2u)
            {
                IrValueId b = kInvalidIrValue;
                if (!readInput(id, node, 1u, b))
                {
                    return false;
                }
                const UInt32 width = (widthOf(a) > widthOf(b)) ? widthOf(a) : widthOf(b);
                if (!fit(id, a, width, false, a) || !fit(id, b, width, false, b))
                {
                    return false;
                }
                instruction.width = (instruction.op == IrOp::Dot) ? 1u : static_cast<UInt8>(width);
                instruction.operands[0] = a;
                instruction.operands[1] = b;
            }
            break;
        }
        }

        m_nodeValues[id] = push(instruction);
        return true;
    }

    /// @brief Binds this stage's connected outputs, fitting each to its template field.
    /// @return False when an output is narrower than its field (and not a scalar).
    bool bindOutputs() noexcept
    {
        for (UInt32 slot = 0u; slot < kMaterialOutputCount; ++slot)
        {
            const MaterialOutput output = static_cast<MaterialOutput>(slot);
            const MaterialNodeId root = m_graph.getOutput(output);
            if (root == kInvalidMaterialNode || isVertexMaterialOutput(output) != m_isVertexStage)
            {
                continue;
            }
            IrValueId value = m_nodeValues[root];
            if (value == kInvalidIrValue)
            {
                return fail(root, "an output is not a value", m_error);
            }
            // Custom interpolators keep their own width (up to the `float4` field).
            if (output < MaterialOutput::CustomInterpolator0 &&
                !fit(root, value, getMaterialOutputWidth(output), true, value))
            {
                return false;
            }
            m_function.outputs.pushBack(IrOutputBinding{ output, value });
        }
        return true;
    }

    const MaterialGraph& m_graph;
    const gp::Vector<UInt32>& m_parameterIndices;
    const UInt32 (&m_interpolatorWidths)[rendercore::kMaxMaterialCustomInterpolators];
    const bool m_isVertexStage;
    IrFunction& m_function;
    gp::String& m_error;
    gp::Vector<IrValueId> m_nodeValues{};
};

/// @brief Collects every parameter, numbers each kind in name order and maps nodes to their index.
/// @param[in] graph Source graph.
/// @param[out] outResult Receives the parameter and texture tables.
/// @param[out] outIndices Receives, per node, its parameter or texture index.
/// @param[out] outError Receives the failure message.
/// @return False when two parameters share a name but differ in kind.
bool numberParameters(
    const MaterialGraph& graph, MaterialLoweringResult& outResult, gp::Vector<UInt32>& outIndices, gp::String& outError
) noexcept
{
    const gp::Vector<MaterialNode>& nodes = graph.getNodes();
    outIndices.resize(nodes.size(), kInvalidIrValue);

    for (UInt32 id = 0u; id < nodes.size(); ++id)
    {
        const MaterialNode& node = nodes[id];
        const bool isTexture = node.kind == MaterialNodeKind::TextureParameter;
        if (!isTexture && node.kind != MaterialNodeKind::ScalarParameter &&
            node.kind != MaterialNodeKind::VectorParameter)
        {
            continue;
        }
        gp::Vector<MaterialParameterInfo>& table = isTexture ? outResult.textures : outResult.parameters;
        // Instances set parameters by name, so one name must not reach both tables.
        for (const MaterialParameterInfo& info: isTexture ? outResult.parameters : outResult.textures)
        {
            if (info.name == node.name)
            {
                return fail(id, "a parameter name is used with two kinds", outError);
            }
        }
        bool isKnown = false;
        for (const MaterialParameterInfo& info: table)
        {
            if (info.name == node.name)
            {
                if (info.kind != node.kind)
                {
                    return fail(id, "a parameter name is used with two kinds", outError);
                }
                isKnown = true;
            }
        }
        if (!isKnown)
        {
            MaterialParameterInfo info{};
            info.name = node.name;
            info.kind = node.kind;
            for (UInt32 i = 0u; i < 4u; ++i)
            {
                info.defaultValue[i] = node.value[i];
            }
            table.pushBack(std::move(info));
        }
    }

    const auto byName = [](const MaterialParameterInfo& a, const MaterialParameterInfo& b) -> bool
    {
        return a.name < b.name;
    };
    outResult.parameters.sort(byName);
    outResult.textures.sort(byName);

    for (UInt32 id = 0u; id < nodes.size(); ++id)
    {
        const MaterialNode& node = nodes[id];
        const bool isTexture = node.kind == MaterialNodeKind::TextureParameter;
        if (!isTexture && node.kind != MaterialNodeKind::ScalarParameter &&
            node.kind != MaterialNodeKind::VectorParameter)
        {
            continue;
        }
        const gp::Vector<MaterialParameterInfo>& table = isTexture ? outResult.textures : outResult.parameters;
        for (UInt32 index = 0u; index < table.size(); ++index)
        {
            if (table[index].name == node.name)
            {
                outIndices[id] = index;
            }
        }
    }
    return true;
}

}   // namespace

bool lowerMaterialGraph(const MaterialGraph& graph, MaterialLoweringResult& outResult, gp::String& outError) noexcept
{
    outResult = MaterialLoweringResult{};
    outError.clear();

    gp::Vector<UInt32> parameterIndices{};
    if (!numberParameters(graph, outResult, parameterIndices, outError))
    {
        return false;
    }

    UInt32 interpolatorWidths[rendercore::kMaxMaterialCustomInterpolators]{};
    StageLowerer vertexStage(graph, parameterIndices, interpolatorWidths, true, outResult.vertexFunction, outError);
    if (!vertexStage.run())
    {
        return false;
    }
    for (const IrOutputBinding& binding: outResult.vertexFunction.outputs)
    {
        if (binding.output >= MaterialOutput::CustomInterpolator0)
        {
            const UInt32 index =
                static_cast<UInt32>(binding.output) - static_cast<UInt32>(MaterialOutput::CustomInterpolator0);
            interpolatorWidths[index] = outResult.vertexFunction.instructions[binding.value].width;
        }
    }

    StageLowerer pixelStage(graph, parameterIndices, interpolatorWidths, false, outResult.pixelFunction, outError);
    return pixelStage.run();
}

}   // namespace gp::materialc
