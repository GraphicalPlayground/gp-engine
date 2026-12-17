// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "graph/MaterialGraph.hpp"
#include <utility>

namespace gp::materialc
{

namespace
{

/// @brief Maps one swizzle mask character to its component index.
/// @param[in] c `x`, `y`, `z`, `w` or `r`, `g`, `b`, `a`.
/// @param[out] outComponent Component index in `[0, 3]`.
/// @return False for any other character.
bool parseSwizzleComponent(const char c, UInt8& outComponent) noexcept
{
    switch (c)
    {
    case 'x':
    case 'r':
        outComponent = 0u;
        return true;
    case 'y':
    case 'g':
        outComponent = 1u;
        return true;
    case 'z':
    case 'b':
        outComponent = 2u;
        return true;
    case 'w':
    case 'a':
        outComponent = 3u;
        return true;
    default:
        return false;
    }
}

}   // namespace

MaterialNodeId MaterialGraph::addConstant(const Float32 x) noexcept
{
    const Float32 value[4]{ x, 0.0f, 0.0f, 0.0f };
    return addConstant(value, 1u);
}

MaterialNodeId MaterialGraph::addConstant(const Float32 (&value)[4], const UInt32 componentCount) noexcept
{
    MaterialNode node{};
    node.kind = MaterialNodeKind::Constant;
    node.componentCount = static_cast<UInt8>(componentCount);
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        node.value[i] = (i < componentCount) ? value[i] : 0.0f;
    }
    return pushNode(std::move(node));
}

MaterialNodeId MaterialGraph::addScalarParameter(const gp::StringView name, const Float32 defaultValue) noexcept
{
    MaterialNode node{};
    node.kind = MaterialNodeKind::ScalarParameter;
    node.value[0] = defaultValue;
    node.name = gp::String(name);
    return pushNode(std::move(node));
}

MaterialNodeId MaterialGraph::addVectorParameter(const gp::StringView name, const Float32 (&defaultValue)[4]) noexcept
{
    MaterialNode node{};
    node.kind = MaterialNodeKind::VectorParameter;
    node.componentCount = 4u;
    for (UInt32 i = 0u; i < 4u; ++i)
    {
        node.value[i] = defaultValue[i];
    }
    node.name = gp::String(name);
    return pushNode(std::move(node));
}

MaterialNodeId MaterialGraph::addTextureParameter(const gp::StringView name) noexcept
{
    MaterialNode node{};
    node.kind = MaterialNodeKind::TextureParameter;
    node.name = gp::String(name);
    return pushNode(std::move(node));
}

MaterialNodeId MaterialGraph::addCollectionParameter(const UInt32 slot) noexcept
{
    MaterialNode node{};
    node.kind = MaterialNodeKind::CollectionParameter;
    node.componentCount = 4u;
    node.interpolatorIndex = slot;
    return pushNode(std::move(node));
}

MaterialNodeId MaterialGraph::addTextureSample(
    const MaterialNodeId texture, const MaterialNodeId uv, const MaterialTextureSampleMode mode
) noexcept
{
    MaterialNode node{};
    node.kind = MaterialNodeKind::TextureSample;
    node.sampleMode = mode;
    node.inputs[0] = texture;
    node.inputs[1] = uv;
    return pushNode(std::move(node));
}

MaterialNodeId MaterialGraph::addInput(const MaterialNodeKind kind) noexcept
{
    MaterialNode node{};
    node.kind = kind;
    return pushNode(std::move(node));
}

MaterialNodeId MaterialGraph::addCustomInterpolator(const MaterialNodeId vertexValue) noexcept
{
    if (m_interpolatorCount >= rendercore::kMaxMaterialCustomInterpolators)
    {
        return kInvalidMaterialNode;
    }

    MaterialNode node{};
    node.kind = MaterialNodeKind::CustomInterpolator;
    node.inputs[0] = vertexValue;
    node.interpolatorIndex = m_interpolatorCount;
    const MaterialNodeId id = pushNode(std::move(node));
    m_outputs[static_cast<UInt32>(MaterialOutput::CustomInterpolator0) + m_interpolatorCount] = vertexValue;
    ++m_interpolatorCount;
    return id;
}

MaterialNodeId MaterialGraph::addUnary(const MaterialNodeKind kind, const MaterialNodeId a) noexcept
{
    MaterialNode node{};
    node.kind = kind;
    node.inputs[0] = a;
    return pushNode(std::move(node));
}

MaterialNodeId
    MaterialGraph::addBinary(const MaterialNodeKind kind, const MaterialNodeId a, const MaterialNodeId b) noexcept
{
    MaterialNode node{};
    node.kind = kind;
    node.inputs[0] = a;
    node.inputs[1] = b;
    return pushNode(std::move(node));
}

MaterialNodeId MaterialGraph::addLerp(const MaterialNodeId a, const MaterialNodeId b, const MaterialNodeId t) noexcept
{
    MaterialNode node{};
    node.kind = MaterialNodeKind::Lerp;
    node.inputs[0] = a;
    node.inputs[1] = b;
    node.inputs[2] = t;
    return pushNode(std::move(node));
}

MaterialNodeId MaterialGraph::addSwizzle(const MaterialNodeId a, const gp::StringView mask) noexcept
{
    if (mask.isEmpty() || mask.size() > 4u)
    {
        return kInvalidMaterialNode;
    }

    MaterialNode node{};
    node.kind = MaterialNodeKind::Swizzle;
    node.inputs[0] = a;
    node.componentCount = static_cast<UInt8>(mask.size());
    for (gp::USize i = 0u; i < mask.size(); ++i)
    {
        if (!parseSwizzleComponent(mask[i], node.swizzle[i]))
        {
            return kInvalidMaterialNode;
        }
    }
    return pushNode(std::move(node));
}

void MaterialGraph::setOutput(const MaterialOutput output, const MaterialNodeId value) noexcept
{
    if (output < MaterialOutput::CustomInterpolator0)
    {
        m_outputs[static_cast<UInt32>(output)] = value;
    }
}

MaterialNodeId MaterialGraph::pushNode(MaterialNode&& node) noexcept
{
    const MaterialNodeId id = static_cast<MaterialNodeId>(m_nodes.size());
    m_nodes.pushBack(std::move(node));
    return id;
}

}   // namespace gp::materialc
