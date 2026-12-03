// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "VulkanBlobSerializer.hpp"
#include "memory/Memory.hpp"

namespace gp::shaderc::vulkan
{

namespace
{

void writeU8(gp::Vector<gp::UInt8>& out, const gp::UInt8 v) noexcept
{
    out.pushBack(v);
}

void writeU32(gp::Vector<gp::UInt8>& out, const gp::UInt32 v) noexcept
{
    out.pushBack(static_cast<gp::UInt8>(v & 0xFFu));
    out.pushBack(static_cast<gp::UInt8>((v >> 8u) & 0xFFu));
    out.pushBack(static_cast<gp::UInt8>((v >> 16u) & 0xFFu));
    out.pushBack(static_cast<gp::UInt8>((v >> 24u) & 0xFFu));
}

void writeU64(gp::Vector<gp::UInt8>& out, const gp::UInt64 v) noexcept
{
    writeU32(out, static_cast<gp::UInt32>(v & 0xFFFFFFFFULL));
    writeU32(out, static_cast<gp::UInt32>((v >> 32u) & 0xFFFFFFFFULL));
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

void writeU32Array(gp::Vector<gp::UInt8>& out, const gp::Vector<gp::UInt32>& values) noexcept
{
    writeU32(out, static_cast<gp::UInt32>(values.size()));
    for (const gp::UInt32 value: values)
    {
        writeU32(out, value);
    }
}

void writeSpirvModule(gp::Vector<gp::UInt8>& out, const gp::Vector<gp::UInt32>& words) noexcept
{
    const gp::UInt32 byteSize = static_cast<gp::UInt32>(words.size() * sizeof(gp::UInt32));
    writeU32(out, byteSize);
    for (const gp::UInt32 word: words)
    {
        writeU32(out, word);
    }
}

}   // namespace

gp::Vector<gp::UInt8> VulkanBlobSerializer::serialize(const GpvsShaderBlob& blob) noexcept
{
    gp::Vector<gp::UInt8> out{};
    out.reserve(256u + (blob.spirv.size() * sizeof(gp::UInt32)));

    // 1. Magic + version matching `rhi/vulkan::parseVulkanShaderCode()`.
    writeU32(out, kGpvsBlobMagic);
    writeU32(out, kGpvsBlobVersion);

    // 2. `VulkanShaderHeader` wire layout (exact field order from `VulkanShaderSerialization.cpp`).
    const GpvsShaderHeader& h = blob.header;

    writeU32(out, static_cast<gp::UInt32>(h.bindings.size()));
    for (const GpvsBindingInfo& b: h.bindings)
    {
        writeU32(out, b.descriptorType);
        writeString(out, b.debugName.view());
    }

    writeU32(out, static_cast<gp::UInt32>(h.uniformBufferInfos.size()));
    for (const GpvsUniformBufferInfo& ub: h.uniformBufferInfos)
    {
        writeU32(out, ub.layoutHash);
        writeU8(out, ub.staticSlot);
        writeU8(out, ub.hasResources);
        writeU8(out, ub.bindlessCBIndex);
    }

    writeU32(out, static_cast<gp::UInt32>(h.inputAttachmentInfos.size()));
    for (const GpvsInputAttachmentInfo& att: h.inputAttachmentInfos)
    {
        writeU8(out, att.bindingIndex);
        writeU8(out, att.attachmentType);
    }

    writeU32(out, static_cast<gp::UInt32>(h.globalSamplerInfos.size()));
    for (const GpvsGlobalSamplerInfo& gs: h.globalSamplerInfos)
    {
        writeU8(out, gs.bindingIndex);
        writeU8(out, gs.samplerType);
    }

    writeU32(out, h.numBoundUniformBuffers);
    writeU32(out, h.packedGlobalsSize);
    writeU32(out, h.inputAttachmentsMask);
    writeU32(out, h.inOutMask);
    writeU32(out, h.rayTracingPayloadType);
    writeU32(out, h.rayTracingPayloadSize);

    writeU32(out, static_cast<gp::UInt32>(h.specializationValues.size()));
    for (const GpvsSpecializationConstant& sc: h.specializationValues)
    {
        writeU32(out, sc.constantId);
        writeU32(out, sc.defaultValue);
    }

    writeU32(out, static_cast<gp::UInt32>(h.specializationExclusions.size()));
    for (const rhi::shader::ShaderSpecializationExclusion& ex: h.specializationExclusions)
    {
        writeU32(out, ex.bindPoint);
        writeU32Array(out, ex.specializationHashes);
    }

    writeU64(out, h.codeHash.low);
    writeU64(out, h.codeHash.high);
    writeU32(out, h.spirvCRC);
    writeU8(out, h.waveSize);
    writeU8(out, h.usageFlags);
    writeU8(out, h.rayGroupAnyHit);
    writeU8(out, h.rayGroupIntersection);
    writeString(out, h.debugName.view());

    // 3. `rhi::shader::ShaderResourceTable`.
    const rhi::shader::ShaderResourceTable& srt = blob.resourceTable;
    writeU32(out, srt.resourceTableBits);
    writeU32Array(out, srt.shaderResourceViewMap);
    writeU32Array(out, srt.samplerMap);
    writeU32Array(out, srt.unorderedAccessViewMap);
    writeU32Array(out, srt.resourceTableLayoutHashes);
    writeU32Array(out, srt.textureMap);
    writeU32Array(out, srt.resourceCollectionMap);
    writeU32Array(out, srt.descriptorRangeMap);
    writeU32Array(out, srt.uniformBlockMap);

    // 4. Main SPIR-V module.
    writeSpirvModule(out, blob.spirv);

    return out;
}

}   // namespace gp::shaderc::vulkan
