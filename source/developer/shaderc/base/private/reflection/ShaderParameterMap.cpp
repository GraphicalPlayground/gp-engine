// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "reflection/ShaderParameterMap.hpp"
#include "algorithms/BinarySearch.hpp"
#include "hashing/Fnv1a.hpp"
#include "reflection/ShaderReflectionData.hpp"
#include "shaders/ShaderParameters.hpp"
#include <utility>

namespace gp::shaderc
{

namespace
{

/// @brief Computes a 64-bit FNV-1a hash over a parameter name string view.
/// @param[in] name Parameter identifier view.
/// @return 64-bit hash key.
[[nodiscard]] gp::UInt64 hashParameterName(const gp::StringView name) noexcept
{
    return gp::hashing::Fnv1a64::hash(name.data(), name.size());
}

}   // namespace

void ShaderParameterMap::buildFromReflection(const ShaderReflectionData& reflection) noexcept
{
    m_entries.clear();
    m_entries.reserve(reflection.bindings.size() + reflection.uniformBuffers.size());

    // Index all resource bindings (textures, samplers, buffers, UBs, input attachments, AS).
    for (const ReflectedResourceBinding& res: reflection.bindings)
    {
        if (res.name.isEmpty())
        {
            continue;
        }
        ShaderParameterBinding entry{};
        entry.nameHash = hashParameterName(res.name.view());
        entry.name = res.name;
        entry.bindingClass = res.bindingClass;
        entry.set = res.set;
        entry.binding = res.binding;
        entry.isConstantMember = false;
        m_entries.pushBack(std::move(entry));
    }

    // Index `$Globals` loose constant members and any named UBs not already present in `bindings`.
    for (const ReflectedUniformBuffer& ub: reflection.uniformBuffers)
    {
        if (ub.isPackedGlobals)
        {
            for (const ReflectedUniformBufferMember& member: ub.members)
            {
                if (member.name.isEmpty())
                {
                    continue;
                }
                ShaderParameterBinding entry{};
                entry.nameHash = hashParameterName(member.name.view());
                entry.name = member.name;
                entry.bindingClass = ReflectedBindingClass::UniformBuffer;
                entry.set = ub.set;
                entry.binding = ub.binding;
                entry.byteOffset = member.byteOffset;
                entry.byteSize = member.byteSize;
                entry.isConstantMember = true;
                m_entries.pushBack(std::move(entry));
            }
        }
        else if (!ub.name.isEmpty())
        {
            bool exists = false;
            for (const ShaderParameterBinding& existing: m_entries)
            {
                if (existing.name == ub.name)
                {
                    exists = true;
                    break;
                }
            }
            if (!exists)
            {
                ShaderParameterBinding entry{};
                entry.nameHash = hashParameterName(ub.name.view());
                entry.name = ub.name;
                entry.bindingClass = ReflectedBindingClass::UniformBuffer;
                entry.set = ub.set;
                entry.binding = ub.binding;
                entry.byteOffset = 0u;
                entry.byteSize = ub.byteSize;
                entry.isConstantMember = false;
                m_entries.pushBack(std::move(entry));
            }
        }
    }

    // Sort by ascending 64-bit name hash for O(log N) cache-friendly binary search at draw time.
    m_entries.stableSort(
        [](const ShaderParameterBinding& lhs, const ShaderParameterBinding& rhs) noexcept -> bool
    {
        return lhs.nameHash < rhs.nameHash;
    }
    );
}

const ShaderParameterBinding* ShaderParameterMap::find(const gp::StringView name) const noexcept
{
    if (name.isEmpty() || m_entries.isEmpty())
    {
        return nullptr;
    }

    const gp::UInt64 targetHash = hashParameterName(name);
    const gp::USize index = gp::algorithm::lowerBound(
        m_entries.data(),
        m_entries.size(),
        targetHash,
        [](const ShaderParameterBinding& entry, const gp::UInt64 hashVal) noexcept -> bool
    {
        return entry.nameHash < hashVal;
    }
    );
    const ShaderParameterBinding* const it = m_entries.begin() + index;

    for (const ShaderParameterBinding* cursor = it; (cursor != m_entries.end()) && (cursor->nameHash == targetHash);
         ++cursor)
    {
        if (cursor->name.view() == name)
        {
            return cursor;
        }
    }
    return nullptr;
}

const ShaderParameterBinding* ShaderParameterMap::findByHash(const gp::UInt64 nameHash) const noexcept
{
    if (m_entries.isEmpty())
    {
        return nullptr;
    }

    const gp::USize index = gp::algorithm::lowerBound(
        m_entries.data(),
        m_entries.size(),
        nameHash,
        [](const ShaderParameterBinding& entry, const gp::UInt64 hashVal) noexcept -> bool
    {
        return entry.nameHash < hashVal;
    }
    );
    const ShaderParameterBinding* const it = m_entries.begin() + index;

    if ((it != m_entries.end()) && (it->nameHash == nameHash))
    {
        return it;
    }
    return nullptr;
}

bool ShaderParameterMap::bindConstant(
    const gp::StringView name,
    const void* const data,
    const gp::UInt32 sizeInBytes,
    rhi::shader::BatchedShaderParameters& outBatchedParams
) const noexcept
{
    if ((data == nullptr) || (sizeInBytes == 0u))
    {
        return false;
    }

    const ShaderParameterBinding* const entry = find(name);
    if ((entry == nullptr) || !entry->isConstantMember || (sizeInBytes > entry->byteSize))
    {
        return false;
    }

    outBatchedParams.setShaderParameter(entry->binding, entry->byteOffset, sizeInBytes, data);
    return true;
}

void ShaderParameterMap::clear() noexcept
{
    m_entries.clear();
}

}   // namespace gp::shaderc
