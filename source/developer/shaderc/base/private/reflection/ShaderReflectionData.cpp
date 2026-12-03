// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "reflection/ShaderReflectionData.hpp"
#include "hashing/Crc32.hpp"
#include "memory/Memory.hpp"
#include <utility>

namespace gp::shaderc
{

namespace
{

/// @brief Fixed size of the `'GPRF'` binary envelope header (`magic`, `version`, `payloadCrc32`).
inline constexpr gp::USize kReflectionHeaderBytes = 12u;

void writeU8(gp::Vector<gp::UInt8>& out, const gp::UInt8 v) noexcept
{
    out.pushBack(v);
}

void writeU16(gp::Vector<gp::UInt8>& out, const gp::UInt16 v) noexcept
{
    out.pushBack(static_cast<gp::UInt8>(v & 0xFFu));
    out.pushBack(static_cast<gp::UInt8>((v >> 8u) & 0xFFu));
}

void writeU32(gp::Vector<gp::UInt8>& out, const gp::UInt32 v) noexcept
{
    out.pushBack(static_cast<gp::UInt8>(v & 0xFFu));
    out.pushBack(static_cast<gp::UInt8>((v >> 8u) & 0xFFu));
    out.pushBack(static_cast<gp::UInt8>((v >> 16u) & 0xFFu));
    out.pushBack(static_cast<gp::UInt8>((v >> 24u) & 0xFFu));
}

void writeString(gp::Vector<gp::UInt8>& out, const gp::StringView text) noexcept
{
    writeU32(out, static_cast<gp::UInt32>(text.size()));
    if (!text.isEmpty())
    {
        const gp::USize oldSize = out.size();
        out.resizeUninitialized(oldSize + text.size());
        gp::memory::copyMemory(out.data() + oldSize, text.data(), text.size());
    }
}

void writeMember(gp::Vector<gp::UInt8>& out, const ReflectedUniformBufferMember& m) noexcept
{
    writeString(out, m.name.view());
    writeU32(out, m.byteOffset);
    writeU32(out, m.byteSize);
    writeU8(out, static_cast<gp::UInt8>(m.scalarType));
    writeU8(out, m.vectorSize);
    writeU8(out, m.matrixRows);
    writeU8(out, m.matrixColumns);
    writeU32(out, m.arrayCount);
}

[[nodiscard]] bool readU8(const gp::ConstVectorView<gp::UInt8> bytes, gp::USize& off, gp::UInt8& out) noexcept
{
    if (off >= bytes.size())
    {
        return false;
    }
    out = bytes[off++];
    return true;
}

[[nodiscard]] bool readU16(const gp::ConstVectorView<gp::UInt8> bytes, gp::USize& off, gp::UInt16& out) noexcept
{
    if ((off + 2u) > bytes.size())
    {
        return false;
    }
    out = static_cast<gp::UInt16>(bytes[off]) | static_cast<gp::UInt16>(static_cast<gp::UInt32>(bytes[off + 1u]) << 8u);
    off += 2u;
    return true;
}

[[nodiscard]] bool readU32(const gp::ConstVectorView<gp::UInt8> bytes, gp::USize& off, gp::UInt32& out) noexcept
{
    if ((off + 4u) > bytes.size())
    {
        return false;
    }
    out = static_cast<gp::UInt32>(bytes[off]) | (static_cast<gp::UInt32>(bytes[off + 1u]) << 8u) |
          (static_cast<gp::UInt32>(bytes[off + 2u]) << 16u) | (static_cast<gp::UInt32>(bytes[off + 3u]) << 24u);
    off += 4u;
    return true;
}

[[nodiscard]] bool readString(const gp::ConstVectorView<gp::UInt8> bytes, gp::USize& off, gp::String& out) noexcept
{
    gp::UInt32 len = 0u;
    if (!readU32(bytes, off, len) || (static_cast<gp::USize>(len) > (bytes.size() - off)))
    {
        return false;
    }
    out = gp::String(gp::StringView(reinterpret_cast<const char*>(bytes.data() + off), static_cast<gp::USize>(len)));
    off += static_cast<gp::USize>(len);
    return true;
}

[[nodiscard]] bool
    readMember(const gp::ConstVectorView<gp::UInt8> bytes, gp::USize& off, ReflectedUniformBufferMember& out) noexcept
{
    gp::UInt8 scalarRaw = 0u;
    if (!readString(bytes, off, out.name) || !readU32(bytes, off, out.byteOffset) ||
        !readU32(bytes, off, out.byteSize) || !readU8(bytes, off, scalarRaw) || !readU8(bytes, off, out.vectorSize) ||
        !readU8(bytes, off, out.matrixRows) || !readU8(bytes, off, out.matrixColumns) ||
        !readU32(bytes, off, out.arrayCount))
    {
        return false;
    }
    out.scalarType = static_cast<ReflectedScalarType>(scalarRaw);
    return true;
}

void writeStageVar(gp::Vector<gp::UInt8>& out, const ReflectedStageVariable& v) noexcept
{
    writeString(out, v.name.view());
    writeString(out, v.semanticName.view());
    writeU32(out, v.semanticIndex);
    writeU32(out, v.location);
    writeU8(out, static_cast<gp::UInt8>(v.scalarType));
    writeU8(out, v.vectorSize);
}

[[nodiscard]] bool
    readStageVar(const gp::ConstVectorView<gp::UInt8> bytes, gp::USize& off, ReflectedStageVariable& out) noexcept
{
    gp::UInt8 scalarRaw = 0u;
    if (!readString(bytes, off, out.name) || !readString(bytes, off, out.semanticName) ||
        !readU32(bytes, off, out.semanticIndex) || !readU32(bytes, off, out.location) ||
        !readU8(bytes, off, scalarRaw) || !readU8(bytes, off, out.vectorSize))
    {
        return false;
    }
    out.scalarType = static_cast<ReflectedScalarType>(scalarRaw);
    return true;
}

[[nodiscard]] gp::UInt32 computeCrc32(const void* const data, const gp::USize size) noexcept
{
    gp::hashing::Crc32 hasher{};
    if ((data != nullptr) && (size > 0u))
    {
        hasher.update(data, size);
    }
    return hasher.finalize();
}

}   // namespace

const ReflectedResourceBinding* ShaderReflectionData::findBinding(const gp::StringView name) const noexcept
{
    for (const ReflectedResourceBinding& entry: bindings)
    {
        if (entry.name.view() == name)
        {
            return &entry;
        }
    }
    return nullptr;
}

const ReflectedUniformBuffer* ShaderReflectionData::findUniformBuffer(const gp::StringView name) const noexcept
{
    for (const ReflectedUniformBuffer& entry: uniformBuffers)
    {
        if (entry.name.view() == name)
        {
            return &entry;
        }
    }
    return nullptr;
}

const ReflectedUniformBuffer* ShaderReflectionData::findPackedGlobals() const noexcept
{
    for (const ReflectedUniformBuffer& entry: uniformBuffers)
    {
        if (entry.isPackedGlobals)
        {
            return &entry;
        }
    }
    return nullptr;
}

const ReflectedStageVariable* ShaderReflectionData::findStageInput(const gp::UInt32 location) const noexcept
{
    for (const ReflectedStageVariable& entry: stageInputs)
    {
        if (entry.location == location)
        {
            return &entry;
        }
    }
    return nullptr;
}

gp::UInt32 ShaderReflectionData::computeInputLocationMask() const noexcept
{
    gp::UInt32 mask = 0u;
    for (const ReflectedStageVariable& input: stageInputs)
    {
        if (input.location < 32u)
        {
            mask |= (1u << input.location);
        }
    }
    return mask;
}

gp::UInt32 ShaderReflectionData::computeInOutLocationMask() const noexcept
{
    if (frequency != rhi::shader::ShaderFrequency::Pixel)
    {
        return computeInputLocationMask();
    }

    gp::UInt32 mask = 0u;
    for (const ReflectedStageVariable& output: stageOutputs)
    {
        if (output.location < 32u)
        {
            mask |= (1u << output.location);
        }
    }
    return mask;
}

gp::Vector<gp::UInt8> ShaderReflectionData::serialize() const noexcept
{
    gp::Vector<gp::UInt8> payload{};
    payload.reserve(256u);

    writeU8(payload, static_cast<gp::UInt8>(frequency));
    writeString(payload, entryPointName.view());
    writeString(payload, debugName.view());
    writeU32(payload, threadGroupSize[0u]);
    writeU32(payload, threadGroupSize[1u]);
    writeU32(payload, threadGroupSize[2u]);
    writeU8(payload, waveSize);

    writeU32(payload, static_cast<gp::UInt32>(bindings.size()));
    for (const ReflectedResourceBinding& b: bindings)
    {
        writeString(payload, b.name.view());
        writeU8(payload, static_cast<gp::UInt8>(b.bindingClass));
        writeU8(payload, static_cast<gp::UInt8>(b.rhiBindingType));
        writeU32(payload, b.set);
        writeU32(payload, b.binding);
        writeU32(payload, b.arrayCount);
        writeU32(payload, b.elementStride);
        writeU8(payload, b.isBindless ? 1u : 0u);
    }

    writeU32(payload, static_cast<gp::UInt32>(uniformBuffers.size()));
    for (const ReflectedUniformBuffer& ub: uniformBuffers)
    {
        writeString(payload, ub.name.view());
        writeU32(payload, ub.set);
        writeU32(payload, ub.binding);
        writeU32(payload, ub.byteSize);
        writeU32(payload, ub.layoutHash);
        writeU8(payload, ub.staticSlot);
        writeU8(payload, ub.isPackedGlobals ? 1u : 0u);
        writeU8(payload, ub.hasResources ? 1u : 0u);
        writeU32(payload, static_cast<gp::UInt32>(ub.members.size()));
        for (const ReflectedUniformBufferMember& m: ub.members)
        {
            writeMember(payload, m);
        }
    }

    writeU32(payload, static_cast<gp::UInt32>(pushConstants.size()));
    for (const ReflectedPushConstantRange& pc: pushConstants)
    {
        writeString(payload, pc.name.view());
        writeU32(payload, pc.byteOffset);
        writeU32(payload, pc.byteSize);
        writeU32(payload, static_cast<gp::UInt32>(pc.members.size()));
        for (const ReflectedUniformBufferMember& m: pc.members)
        {
            writeMember(payload, m);
        }
    }

    writeU32(payload, static_cast<gp::UInt32>(stageInputs.size()));
    for (const ReflectedStageVariable& v: stageInputs)
    {
        writeStageVar(payload, v);
    }

    writeU32(payload, static_cast<gp::UInt32>(stageOutputs.size()));
    for (const ReflectedStageVariable& v: stageOutputs)
    {
        writeStageVar(payload, v);
    }

    writeU32(payload, static_cast<gp::UInt32>(specializationConstants.size()));
    for (const ReflectedSpecializationConstant& sc: specializationConstants)
    {
        writeString(payload, sc.name.view());
        writeU32(payload, sc.constantId);
        writeU8(payload, static_cast<gp::UInt8>(sc.scalarType));
        writeU32(payload, sc.defaultValueBits);
    }

    writeU32(payload, static_cast<gp::UInt32>(validationStrides.size()));
    for (const rhi::shader::ShaderCodeValidationStride& s: validationStrides)
    {
        writeU16(payload, s.bindPoint);
        writeU16(payload, s.stride);
    }

    writeU32(payload, static_cast<gp::UInt32>(validationSRVTypes.size()));
    for (const rhi::shader::ShaderCodeValidationType& t: validationSRVTypes)
    {
        writeU16(payload, t.bindPoint);
        writeU8(payload, static_cast<gp::UInt8>(t.bindingType));
    }

    writeU32(payload, static_cast<gp::UInt32>(validationUAVTypes.size()));
    for (const rhi::shader::ShaderCodeValidationType& t: validationUAVTypes)
    {
        writeU16(payload, t.bindPoint);
        writeU8(payload, static_cast<gp::UInt8>(t.bindingType));
    }

    writeU32(payload, static_cast<gp::UInt32>(validationUBSizes.size()));
    for (const rhi::shader::ShaderCodeValidationUBSize& u: validationUBSizes)
    {
        writeU16(payload, u.bindPoint);
        writeU32(payload, u.size);
    }

    const gp::UInt32 crc = computeCrc32(payload.data(), payload.size());
    gp::Vector<gp::UInt8> envelope{};
    envelope.reserve(kReflectionHeaderBytes + payload.size());
    writeU32(envelope, kBinaryMagic);
    writeU32(envelope, kBinaryVersion);
    writeU32(envelope, crc);

    const gp::USize offset = envelope.size();
    envelope.resizeUninitialized(offset + payload.size());
    gp::memory::copyMemory(envelope.data() + offset, payload.data(), payload.size());
    return envelope;
}

bool ShaderReflectionData::deserialize(
    const gp::ConstVectorView<gp::UInt8> bytes, ShaderReflectionData& outData
) noexcept
{
    outData = ShaderReflectionData{};
    if (bytes.size() < kReflectionHeaderBytes)
    {
        return false;
    }

    gp::USize off = 0u;
    gp::UInt32 magic = 0u;
    gp::UInt32 version = 0u;
    gp::UInt32 storedCrc = 0u;
    if (!readU32(bytes, off, magic) || !readU32(bytes, off, version) || !readU32(bytes, off, storedCrc))
    {
        return false;
    }
    if ((magic != kBinaryMagic) || (version != kBinaryVersion))
    {
        return false;
    }
    if (computeCrc32(bytes.data() + kReflectionHeaderBytes, bytes.size() - kReflectionHeaderBytes) != storedCrc)
    {
        return false;
    }

    gp::UInt8 rawFreq = 0u;
    if (!readU8(bytes, off, rawFreq) || (rawFreq >= rhi::shader::kShaderFrequencyCount) ||
        !readString(bytes, off, outData.entryPointName) || !readString(bytes, off, outData.debugName) ||
        !readU32(bytes, off, outData.threadGroupSize[0u]) || !readU32(bytes, off, outData.threadGroupSize[1u]) ||
        !readU32(bytes, off, outData.threadGroupSize[2u]) || !readU8(bytes, off, outData.waveSize))
    {
        return false;
    }
    outData.frequency = static_cast<rhi::shader::ShaderFrequency>(rawFreq);

    gp::UInt32 count = 0u;
    if (!readU32(bytes, off, count))
    {
        return false;
    }
    outData.bindings.reserve(count);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        ReflectedResourceBinding b{};
        gp::UInt8 cls = 0u;
        gp::UInt8 rhiType = 0u;
        gp::UInt8 bindless = 0u;
        if (!readString(bytes, off, b.name) || !readU8(bytes, off, cls) || !readU8(bytes, off, rhiType) ||
            !readU32(bytes, off, b.set) || !readU32(bytes, off, b.binding) || !readU32(bytes, off, b.arrayCount) ||
            !readU32(bytes, off, b.elementStride) || !readU8(bytes, off, bindless))
        {
            return false;
        }
        b.bindingClass = static_cast<ReflectedBindingClass>(cls);
        b.rhiBindingType = static_cast<rhi::shader::ShaderCodeResourceBindingType>(rhiType);
        b.isBindless = (bindless != 0u);
        outData.bindings.pushBack(std::move(b));
    }

    if (!readU32(bytes, off, count))
    {
        return false;
    }
    outData.uniformBuffers.reserve(count);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        ReflectedUniformBuffer ub{};
        gp::UInt8 isGlobals = 0u;
        gp::UInt8 hasRes = 0u;
        gp::UInt32 memberCount = 0u;
        if (!readString(bytes, off, ub.name) || !readU32(bytes, off, ub.set) || !readU32(bytes, off, ub.binding) ||
            !readU32(bytes, off, ub.byteSize) || !readU32(bytes, off, ub.layoutHash) ||
            !readU8(bytes, off, ub.staticSlot) || !readU8(bytes, off, isGlobals) || !readU8(bytes, off, hasRes) ||
            !readU32(bytes, off, memberCount))
        {
            return false;
        }
        ub.isPackedGlobals = (isGlobals != 0u);
        ub.hasResources = (hasRes != 0u);
        ub.members.reserve(memberCount);
        for (gp::UInt32 m = 0u; m < memberCount; ++m)
        {
            ReflectedUniformBufferMember mem{};
            if (!readMember(bytes, off, mem))
            {
                return false;
            }
            ub.members.pushBack(std::move(mem));
        }
        outData.uniformBuffers.pushBack(std::move(ub));
    }

    if (!readU32(bytes, off, count))
    {
        return false;
    }
    outData.pushConstants.reserve(count);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        ReflectedPushConstantRange pc{};
        gp::UInt32 memberCount = 0u;
        if (!readString(bytes, off, pc.name) || !readU32(bytes, off, pc.byteOffset) ||
            !readU32(bytes, off, pc.byteSize) || !readU32(bytes, off, memberCount))
        {
            return false;
        }
        pc.members.reserve(memberCount);
        for (gp::UInt32 m = 0u; m < memberCount; ++m)
        {
            ReflectedUniformBufferMember mem{};
            if (!readMember(bytes, off, mem))
            {
                return false;
            }
            pc.members.pushBack(std::move(mem));
        }
        outData.pushConstants.pushBack(std::move(pc));
    }

    if (!readU32(bytes, off, count))
    {
        return false;
    }
    outData.stageInputs.reserve(count);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        ReflectedStageVariable v{};
        if (!readStageVar(bytes, off, v))
        {
            return false;
        }
        outData.stageInputs.pushBack(std::move(v));
    }

    if (!readU32(bytes, off, count))
    {
        return false;
    }
    outData.stageOutputs.reserve(count);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        ReflectedStageVariable v{};
        if (!readStageVar(bytes, off, v))
        {
            return false;
        }
        outData.stageOutputs.pushBack(std::move(v));
    }

    if (!readU32(bytes, off, count))
    {
        return false;
    }
    outData.specializationConstants.reserve(count);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        ReflectedSpecializationConstant sc{};
        gp::UInt8 scalarRaw = 0u;
        if (!readString(bytes, off, sc.name) || !readU32(bytes, off, sc.constantId) || !readU8(bytes, off, scalarRaw) ||
            !readU32(bytes, off, sc.defaultValueBits))
        {
            return false;
        }
        sc.scalarType = static_cast<ReflectedScalarType>(scalarRaw);
        outData.specializationConstants.pushBack(std::move(sc));
    }

    if (!readU32(bytes, off, count))
    {
        return false;
    }
    outData.validationStrides.reserve(count);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        rhi::shader::ShaderCodeValidationStride s{};
        if (!readU16(bytes, off, s.bindPoint) || !readU16(bytes, off, s.stride))
        {
            return false;
        }
        outData.validationStrides.pushBack(s);
    }

    if (!readU32(bytes, off, count))
    {
        return false;
    }
    outData.validationSRVTypes.reserve(count);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        rhi::shader::ShaderCodeValidationType t{};
        gp::UInt8 rawType = 0u;
        if (!readU16(bytes, off, t.bindPoint) || !readU8(bytes, off, rawType))
        {
            return false;
        }
        t.bindingType = static_cast<rhi::shader::ShaderCodeResourceBindingType>(rawType);
        outData.validationSRVTypes.pushBack(t);
    }

    if (!readU32(bytes, off, count))
    {
        return false;
    }
    outData.validationUAVTypes.reserve(count);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        rhi::shader::ShaderCodeValidationType t{};
        gp::UInt8 rawType = 0u;
        if (!readU16(bytes, off, t.bindPoint) || !readU8(bytes, off, rawType))
        {
            return false;
        }
        t.bindingType = static_cast<rhi::shader::ShaderCodeResourceBindingType>(rawType);
        outData.validationUAVTypes.pushBack(t);
    }

    if (!readU32(bytes, off, count))
    {
        return false;
    }
    outData.validationUBSizes.reserve(count);
    for (gp::UInt32 i = 0u; i < count; ++i)
    {
        rhi::shader::ShaderCodeValidationUBSize u{};
        if (!readU16(bytes, off, u.bindPoint) || !readU32(bytes, off, u.size))
        {
            return false;
        }
        outData.validationUBSizes.pushBack(u);
    }

    return off == bytes.size();
}

bool ShaderReflectionData::operator==(const ShaderReflectionData& rhs) const noexcept
{
    return (frequency == rhs.frequency) && (entryPointName == rhs.entryPointName) && (debugName == rhs.debugName) &&
           (threadGroupSize[0u] == rhs.threadGroupSize[0u]) && (threadGroupSize[1u] == rhs.threadGroupSize[1u]) &&
           (threadGroupSize[2u] == rhs.threadGroupSize[2u]) && (waveSize == rhs.waveSize) &&
           (bindings == rhs.bindings) && (uniformBuffers == rhs.uniformBuffers) &&
           (pushConstants == rhs.pushConstants) && (stageInputs == rhs.stageInputs) &&
           (stageOutputs == rhs.stageOutputs) && (specializationConstants == rhs.specializationConstants) &&
           (validationStrides == rhs.validationStrides) && (validationSRVTypes == rhs.validationSRVTypes) &&
           (validationUAVTypes == rhs.validationUAVTypes) && (validationUBSizes == rhs.validationUBSizes);
}

}   // namespace gp::shaderc
