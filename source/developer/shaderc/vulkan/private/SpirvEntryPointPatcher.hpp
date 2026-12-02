// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/strings/String.hpp"     // IWYU pragma: keep
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"

namespace gp::shaderc::vulkan
{

/// @brief Patches a SPIR-V module's `OpEntryPoint` name to the engine's collision-free `main_<sizeHex8>_<crcHex8>`
///        format expected by `rhi/vulkan::VulkanShader`.
/// @details `rhi/vulkan::VulkanShader` derives its runtime entry-point string from `m_spirv.size() * 4` and
///          `m_codeHeader.spirvCRC`. Patching `OpEntryPoint` to the fixed 22-character mangled name guarantees that
///          `VkPipelineCache` never aliases two distinct SPIR-V modules that share an identical pipeline layout.
class SpirvEntryPointPatcher final
{
public:
    SpirvEntryPointPatcher() = delete;
    ~SpirvEntryPointPatcher() = delete;

    /// @brief Rewrites the `OpEntryPoint` matching `originalEntryPoint` to `main_<finalSizeHex8>_<spirvCrcHex8>`.
    /// @param[in] inputWords Valid SPIR-V word stream (must start with `0x07230203`).
    /// @param[in] originalEntryPoint Entry-point name emitted by DXC (e.g., `"mainVS"`).
    /// @param[out] outPatchedWords Receives the patched SPIR-V word stream.
    /// @param[out] outSpirvCrc Receives the deterministic CRC-32 stored into `VulkanShaderHeader::spirvCRC`.
    /// @param[out] outMangledName Receives the exact 22-character mangled entry-point name written into SPIR-V.
    /// @return True if `OpEntryPoint` was located and patched cleanly; false if the module is malformed or the entry
    ///         point was not found.
    [[nodiscard]] static bool patchEntryPoint(
        gp::ConstVectorView<gp::UInt32> inputWords,
        gp::StringView originalEntryPoint,
        gp::Vector<gp::UInt32>& outPatchedWords,
        gp::UInt32& outSpirvCrc,
        gp::String& outMangledName
    ) noexcept;

    /// @brief Rewrites every `OpDecorate <id> DescriptorSet 0` decoration in `ioWords` to `targetSet`.
    /// @details Aligns DXC's default register space 0 bindings with `rhi/vulkan`'s one-descriptor-set-per-stage model
    ///          (Vertex=0, Pixel=1, Geometry=2, Mesh=3, Task=4). No-op when `targetSet == 0`.
    /// @param[in,out] ioWords Valid SPIR-V word stream modified in place.
    /// @param[in] targetSet Destination Vulkan descriptor set index for this shader stage.
    static void patchDescriptorSet(gp::Vector<gp::UInt32>& ioWords, gp::UInt32 targetSet) noexcept;

    /// @brief Remaps `OpDecorate <spirvId> Binding <old>` decorations in `ioWords` to canonical compact slots.
    /// @details Ensures `$Globals` sits at binding `0`, all uniform buffers occupy `[0 .. numBoundUniformBuffers - 1]`,
    ///          and non-UB descriptors follow contiguously, matching `rhi/vulkan::VulkanDescriptorSetsLayoutInfo`.
    /// @param[in,out] ioWords Valid SPIR-V word stream modified in place.
    /// @param[in] spirvIds SPIR-V variable `<id>`s to remap.
    /// @param[in] newBindings Target compact binding index for each corresponding `<id>`.
    static void patchBindings(
        gp::Vector<gp::UInt32>& ioWords,
        gp::ConstVectorView<gp::UInt32> spirvIds,
        gp::ConstVectorView<gp::UInt32> newBindings
    ) noexcept;
};

}   // namespace gp::shaderc::vulkan
