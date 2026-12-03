// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderPermutation.hpp"
#include "ShaderMacroDefinition.hpp"
#include "templates/NumericLimits.hpp"
#include <utility>

namespace gp::shaderc
{

ShaderPermutationDimension ShaderPermutationDimension::makeBoolean(const gp::StringView macroName) noexcept
{
    if (macroName.isEmpty())
    {
        return ShaderPermutationDimension{};
    }

    ShaderPermutationDimension dim{};
    dim.m_macroName = gp::String(macroName);
    dim.m_kind = ShaderPermutationDimensionKind::Boolean;
    dim.m_minValue = 0;
    dim.m_valueCount = 2u;
    return dim;
}

ShaderPermutationDimension ShaderPermutationDimension::makeIntegerRange(
    const gp::StringView macroName, const gp::Int32 minValue, const gp::Int32 maxValue
) noexcept
{
    if (macroName.isEmpty() || (maxValue < minValue))
    {
        return ShaderPermutationDimension{};
    }

    const gp::Int64 span = static_cast<gp::Int64>(maxValue) - static_cast<gp::Int64>(minValue) + 1LL;
    if ((span <= 0LL) || (span > static_cast<gp::Int64>(gp::NumericLimits<gp::UInt32>::max())))
    {
        return ShaderPermutationDimension{};
    }

    ShaderPermutationDimension dim{};
    dim.m_macroName = gp::String(macroName);
    dim.m_kind = ShaderPermutationDimensionKind::IntegerRange;
    dim.m_minValue = minValue;
    dim.m_valueCount = static_cast<gp::UInt32>(span);
    return dim;
}

ShaderPermutationDimension ShaderPermutationDimension::makeSparseValues(
    const gp::StringView macroName, const gp::ConstVectorView<gp::Int32> values
) noexcept
{
    if (macroName.isEmpty() || values.isEmpty() ||
        (values.size() > static_cast<gp::USize>(gp::NumericLimits<gp::UInt32>::max())))
    {
        return ShaderPermutationDimension{};
    }

    // Reject duplicate sparse values to preserve bijective encode/decode semantics.
    for (gp::USize i = 0u; i < values.size(); ++i)
    {
        for (gp::USize j = i + 1u; j < values.size(); ++j)
        {
            if (values[i] == values[j])
            {
                return ShaderPermutationDimension{};
            }
        }
    }

    ShaderPermutationDimension dim{};
    dim.m_macroName = gp::String(macroName);
    dim.m_kind = ShaderPermutationDimensionKind::SparseValues;
    dim.m_minValue = values[0u];
    dim.m_valueCount = static_cast<gp::UInt32>(values.size());
    dim.m_sparseValues.reserve(values.size());
    for (const gp::Int32 value: values)
    {
        dim.m_sparseValues.pushBack(value);
    }
    return dim;
}

bool ShaderPermutationDimension::decodeValue(const gp::UInt32 valueIndex, gp::Int32& outValue) const noexcept
{
    if (!isValid() || (valueIndex >= m_valueCount))
    {
        return false;
    }

    switch (m_kind)
    {
    case ShaderPermutationDimensionKind::Boolean:
        outValue = static_cast<gp::Int32>(valueIndex);
        return true;

    case ShaderPermutationDimensionKind::IntegerRange:
        outValue = static_cast<gp::Int32>(static_cast<gp::Int64>(m_minValue) + static_cast<gp::Int64>(valueIndex));
        return true;

    case ShaderPermutationDimensionKind::SparseValues:
        outValue = m_sparseValues[static_cast<gp::USize>(valueIndex)];
        return true;

    default:
        break;
    }

    return false;
}

bool ShaderPermutationDimension::encodeValue(const gp::Int32 value, gp::UInt32& outValueIndex) const noexcept
{
    if (!isValid())
    {
        return false;
    }

    switch (m_kind)
    {
    case ShaderPermutationDimensionKind::Boolean:
        if ((value == 0) || (value == 1))
        {
            outValueIndex = static_cast<gp::UInt32>(value);
            return true;
        }
        return false;

    case ShaderPermutationDimensionKind::IntegerRange:
    {
        const gp::Int64 delta = static_cast<gp::Int64>(value) - static_cast<gp::Int64>(m_minValue);
        if ((delta >= 0LL) && (delta < static_cast<gp::Int64>(m_valueCount)))
        {
            outValueIndex = static_cast<gp::UInt32>(delta);
            return true;
        }
        return false;
    }

    case ShaderPermutationDimensionKind::SparseValues:
        for (gp::USize i = 0u; i < m_sparseValues.size(); ++i)
        {
            if (m_sparseValues[i] == value)
            {
                outValueIndex = static_cast<gp::UInt32>(i);
                return true;
            }
        }
        return false;

    default:
        break;
    }

    return false;
}

bool ShaderPermutationDimension::applyToMacroSet(const gp::UInt32 valueIndex, ShaderMacroSet& outMacros) const noexcept
{
    gp::Int32 value = 0;
    if (!decodeValue(valueIndex, value))
    {
        return false;
    }
    outMacros.defineInt(m_macroName.view(), value);
    return true;
}

bool ShaderPermutationSpace::addDimension(ShaderPermutationDimension dimension) noexcept
{
    if (!dimension.isValid())
    {
        return false;
    }

    for (const ShaderPermutationDimension& existing: m_dimensions)
    {
        if (existing.getMacroName() == dimension.getMacroName())
        {
            return false;
        }
    }

    const gp::UInt64 nextTotal =
        static_cast<gp::UInt64>(m_totalCount) * static_cast<gp::UInt64>(dimension.getValueCount());
    if (nextTotal > static_cast<gp::UInt64>(gp::NumericLimits<gp::UInt32>::max()))
    {
        return false;
    }

    m_dimensions.pushBack(std::move(dimension));
    m_totalCount = static_cast<gp::UInt32>(nextTotal);
    return true;
}

void ShaderPermutationSpace::clear() noexcept
{
    m_dimensions.clear();
    m_totalCount = 1u;
}

bool ShaderPermutationSpace::encode(
    const gp::ConstVectorView<gp::Int32> values, gp::UInt32& outPermutationId
) const noexcept
{
    if (values.size() != m_dimensions.size())
    {
        return false;
    }

    gp::UInt32 packedId = 0u;
    gp::UInt32 stride = 1u;

    for (gp::USize i = 0u; i < m_dimensions.size(); ++i)
    {
        gp::UInt32 slotIndex = 0u;
        if (!m_dimensions[i].encodeValue(values[i], slotIndex))
        {
            return false;
        }
        packedId += slotIndex * stride;
        stride *= m_dimensions[i].getValueCount();
    }

    outPermutationId = packedId;
    return true;
}

bool ShaderPermutationSpace::decode(const gp::UInt32 permutationId, gp::Vector<gp::Int32>& outValues) const noexcept
{
    if (permutationId >= m_totalCount)
    {
        return false;
    }

    outValues.clear();
    outValues.reserve(m_dimensions.size());

    gp::UInt32 remainder = permutationId;
    for (const ShaderPermutationDimension& dimension: m_dimensions)
    {
        const gp::UInt32 valueCount = dimension.getValueCount();
        const gp::UInt32 slotIndex = remainder % valueCount;
        remainder /= valueCount;

        gp::Int32 concreteValue = 0;
        if (!dimension.decodeValue(slotIndex, concreteValue))
        {
            outValues.clear();
            return false;
        }
        outValues.pushBack(concreteValue);
    }

    return true;
}

bool ShaderPermutationSpace::applyToMacroSet(const gp::UInt32 permutationId, ShaderMacroSet& outMacros) const noexcept
{
    if (permutationId >= m_totalCount)
    {
        return false;
    }

    gp::UInt32 remainder = permutationId;
    for (const ShaderPermutationDimension& dimension: m_dimensions)
    {
        const gp::UInt32 valueCount = dimension.getValueCount();
        const gp::UInt32 slotIndex = remainder % valueCount;
        remainder /= valueCount;

        if (!dimension.applyToMacroSet(slotIndex, outMacros))
        {
            return false;
        }
    }

    return true;
}

}   // namespace gp::shaderc
