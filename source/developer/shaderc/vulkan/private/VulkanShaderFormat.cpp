// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "VulkanShaderFormat.hpp"
#include "DxcCompiler.hpp"
#include "hashing/Sha256.hpp"
#include "memory/Memory.hpp"
#include "platforms/base/system/Time.hpp"
#include "ShaderCompileDesc.hpp"
#include "SpirvEntryPointPatcher.hpp"
#include "SpirvReflector.hpp"
#include "VulkanBlobSerializer.hpp"
#include "VulkanBlobTypes.hpp"
#include <utility>

namespace gp::shaderc::vulkan
{

gp::UInt32 VulkanShaderFormat::getDescriptorSetForFrequency(const rhi::shader::ShaderFrequency frequency) noexcept
{
    // Mirrors `gp::rhi::vulkan::shader_stage::getStageForFrequency()` so each stage owns one descriptor set.
    switch (frequency)
    {
    case rhi::shader::ShaderFrequency::Vertex:
        return 0u;
    case rhi::shader::ShaderFrequency::Pixel:
        return 1u;
    case rhi::shader::ShaderFrequency::Geometry:
        return 2u;
    case rhi::shader::ShaderFrequency::Mesh:
        return 3u;
    case rhi::shader::ShaderFrequency::Amplification:
        return 4u;
    case rhi::shader::ShaderFrequency::Compute:
        return 0u;
    case rhi::shader::ShaderFrequency::RayGen:
        return 0u;
    case rhi::shader::ShaderFrequency::RayMiss:
        return 1u;
    case rhi::shader::ShaderFrequency::RayHitGroup:
        return 2u;
    case rhi::shader::ShaderFrequency::RayCallable:
        return 3u;
    default:
        break;
    }
    return 0u;
}

ShaderTargetFormat VulkanShaderFormat::getTargetFormat() const noexcept
{
    return ShaderTargetFormat::VulkanSM6;
}

gp::StringView VulkanShaderFormat::getFormatName() const noexcept
{
    return gp::StringView(getShaderTargetFormatName(ShaderTargetFormat::VulkanSM6));
}

gp::UInt32 VulkanShaderFormat::getFormatVersion() const noexcept
{
    return kFormatVersion;
}

bool VulkanShaderFormat::supportsFrequency(const rhi::shader::ShaderFrequency frequency) const noexcept
{
    switch (frequency)
    {
    case rhi::shader::ShaderFrequency::Vertex:
    case rhi::shader::ShaderFrequency::Pixel:
    case rhi::shader::ShaderFrequency::Geometry:
    case rhi::shader::ShaderFrequency::Compute:
    case rhi::shader::ShaderFrequency::Mesh:
    case rhi::shader::ShaderFrequency::Amplification:
    case rhi::shader::ShaderFrequency::RayGen:
    case rhi::shader::ShaderFrequency::RayMiss:
    case rhi::shader::ShaderFrequency::RayHitGroup:
    case rhi::shader::ShaderFrequency::RayCallable:
        return true;
    default:
        break;
    }
    return false;
}

bool VulkanShaderFormat::compile(
    const ShaderCompileRequest& request,
    const IShaderIncludeResolver* const includeResolver,
    ShaderCompileResult& outResult
) const noexcept
{
    const gp::UInt64 startNs = gp::platform::Time::nowNanoseconds();

    outResult = ShaderCompileResult{};
    outResult.targetFormat = ShaderTargetFormat::VulkanSM6;
    outResult.frequency = request.frequency;

    if (!request.isValid())
    {
        outResult.diagnostics.addError(gp::StringView("VulkanShaderFormat received an invalid ShaderCompileRequest."));
        return false;
    }

    if (!supportsFrequency(request.frequency))
    {
        outResult.diagnostics.addError(
            gp::StringView("VulkanShaderFormat does not support the requested ShaderFrequency.")
        );
        return false;
    }

    // 1. Compile HLSL -> raw SPIR-V via DXC with per-stage descriptor set assignment.
    dxc::DxcCompileOptions dxcOptions{};
    dxcOptions.targetIR = dxc::DxcTargetIR::Spirv;
    // Matches the RHI's Vulkan 1.2+ instance baseline (`kVulkanApiVersion`), enabling SPIR-V 1.5 (1.4+),
    // descriptor indexing, Buffer Device Address (`PhysicalStorageBuffer`), and 64-bit atomics.
    dxcOptions.vulkan.targetEnv = gp::String("vulkan1.2");
    dxcOptions.vulkan.descriptorSetIndex = getDescriptorSetForFrequency(request.frequency);
    dxcOptions.vulkan.useDxLayout = true;
    dxcOptions.vulkan.autoShiftBindings = true;

    dxc::DxcCompileOutput dxcOutput{};
    const bool dxcOk = dxc::DxcCompiler::compile(request, dxcOptions, includeResolver, dxcOutput);
    outResult.diagnostics.merge(dxcOutput.diagnostics);
    outResult.dependencies = std::move(dxcOutput.dependencies);

    if (!dxcOk || !dxcOutput.isValid() || ((dxcOutput.bytecode.size() % sizeof(gp::UInt32)) != 0u))
    {
        outResult.stats.compileTimeNs = gp::platform::Time::nowNanoseconds() - startNs;
        outResult.stats.diagnosticCount = static_cast<gp::UInt32>(outResult.diagnostics.getTotalCount());
        return false;
    }

    // Convert raw bytes into 4-byte-aligned SPIR-V words and assign the stage's Vulkan descriptor set.
    const gp::USize rawWordCount = dxcOutput.bytecode.size() / sizeof(gp::UInt32);
    gp::Vector<gp::UInt32> rawSpirvWords{};
    rawSpirvWords.resizeUninitialized(rawWordCount);
    gp::memory::copyMemory(rawSpirvWords.data(), dxcOutput.bytecode.data(), dxcOutput.bytecode.size());
    SpirvEntryPointPatcher::patchDescriptorSet(rawSpirvWords, dxcOptions.vulkan.descriptorSetIndex);

    // 2. Reflect SPIR-V and compact bindings into canonical UB-first `[0..N-1]` slots.
    GpvsShaderBlob gpvsBlob{};
    if (!SpirvReflector::reflect(
            rawSpirvWords,
            request.frequency,
            request.entryPoint.view(),
            request.debugName.view(),
            request.flags,
            outResult.reflection,
            gpvsBlob.header
        ))
    {
        outResult.diagnostics.addError(gp::StringView("SPIRV-Reflect failed to inspect compiled SPIR-V module."));
        outResult.stats.compileTimeNs = gp::platform::Time::nowNanoseconds() - startNs;
        outResult.stats.diagnosticCount = static_cast<gp::UInt32>(outResult.diagnostics.getTotalCount());
        return false;
    }

    // 3. Patch `OpEntryPoint` to `main_<sizeHex8>_<crcHex8>` matching `rhi/vulkan::VulkanShader`.
    gp::UInt32 spirvCrc = 0u;
    gp::String mangledEntryPoint{};
    if (!SpirvEntryPointPatcher::patchEntryPoint(
            gp::ConstVectorView<gp::UInt32>(rawSpirvWords),
            request.entryPoint.view(),
            gpvsBlob.spirv,
            spirvCrc,
            mangledEntryPoint
        ))
    {
        outResult.diagnostics.addError(
            gp::StringView("Failed to patch SPIR-V OpEntryPoint name for VulkanShader contract.")
        );
        outResult.stats.compileTimeNs = gp::platform::Time::nowNanoseconds() - startNs;
        outResult.stats.diagnosticCount = static_cast<gp::UInt32>(outResult.diagnostics.getTotalCount());
        return false;
    }

    // 4. Compute 128-bit bytecode content hash & finalize header.
    gp::hashing::Sha256 codeHasher{};
    codeHasher.update(gpvsBlob.spirv.data(), gpvsBlob.spirv.size() * sizeof(gp::UInt32));
    const rhi::shader::ShaderHash codeHash = codeHasher.finalize().foldTo128();

    gpvsBlob.header.codeHash = codeHash;
    gpvsBlob.header.spirvCRC = spirvCrc;

    // 5. Serialize into the exact `GPVS` v1 binary envelope consumed by `rhi/vulkan`.
    outResult.codeHash = codeHash;
    outResult.bytecode = VulkanBlobSerializer::serialize(gpvsBlob);
    outResult.succeeded = !outResult.bytecode.isEmpty();

    outResult.stats.compileTimeNs = gp::platform::Time::nowNanoseconds() - startNs;
    outResult.stats.bytecodeSizeBytes = static_cast<gp::UInt64>(outResult.bytecode.size());
    outResult.stats.diagnosticCount = static_cast<gp::UInt32>(outResult.diagnostics.getTotalCount());
    return outResult.succeeded;
}

}   // namespace gp::shaderc::vulkan
