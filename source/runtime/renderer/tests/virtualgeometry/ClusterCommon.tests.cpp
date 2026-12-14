// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "geometry/VisibleCluster.hpp"
#include "memory/Memory.hpp"
#include <gtest/gtest.h>

// Tests of `/Engine/RenderCore/geometry/ClusterCommon.hlsli`, the visible-cluster record helpers every cluster pass
// shares. The shipped HLSL runs through `ClusterCommonProbe.hlsl`.

namespace gp::renderer::tests
{

/// @brief The LOD level decodes from the bits `rendercore::kVisibleClusterLod*` define without disturbing the meshlet
///        or routing bits, and every byte of an unaligned triangle stream reads back exactly.
TEST(ClusterCommonTest, LodLevelAndTriangleBytesDecodeOnVulkan)
{
    ValidationRHIScope rhiScope{};
    if (!rhiScope.initialize(rhi::kVulkanRHIModuleName))
    {
        GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
    }

    // Case i: flags carry LOD (i % 16) over every other bit set; byteOffset walks the 4 bytes of each word.
    constexpr gp::UInt32 kCaseCount = 32u;
    gp::Vector<gp::UInt32> words{};
    for (gp::UInt32 i = 0u; i < kCaseCount; ++i)
    {
        const gp::UInt32 lodBits = rendercore::kVisibleClusterLodMask << rendercore::kVisibleClusterLodShift;
        const gp::UInt32 flags = (~lodBits) | ((i % 16u) << rendercore::kVisibleClusterLodShift);
        words.pushBack(flags);
        words.pushBack(i * 5u + 3u);   // Lands on every byte lane of the first 160 bytes.
        words.pushBack(0x0A0B0C0Du * (i + 1u));
        words.pushBack(0xF1E2D3C4u ^ i);
    }
    gp::Vector<gp::Float32> inputs{};
    inputs.resize(words.size());
    gp::memory::copyMemory(inputs.data(), words.data(), words.size() * sizeof(gp::UInt32));

    ShaderProbeDesc desc{};
    desc.path = "/Engine/RendererTests/virtualgeometry/ClusterCommonProbe.hlsl";
    desc.caseCount = kCaseCount;
    desc.inputsPerCase = 1u;
    desc.resultsPerCase = 1u;
    gp::Vector<gp::Float32> results{};
    ASSERT_TRUE(runShaderProbe(desc, inputs, results));

    const gp::UInt8* const bytes = reinterpret_cast<const gp::UInt8*>(words.data());
    for (gp::UInt32 i = 0u; i < kCaseCount; ++i)
    {
        EXPECT_EQ(static_cast<gp::UInt32>(results[i * 4u]), i % 16u) << "getVisibleClusterLodLevel, case " << i;
        const gp::UInt32 byteOffset = words[i * 4u + 1u];
        EXPECT_EQ(static_cast<gp::UInt32>(results[i * 4u + 1u]), bytes[byteOffset])
            << "loadMeshletTriangleByte at byte " << byteOffset;
    }
}

}   // namespace gp::renderer::tests
