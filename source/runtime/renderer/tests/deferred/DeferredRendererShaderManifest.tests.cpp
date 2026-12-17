// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "deferred/DeferredRendererShaderManifest.hpp"
#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "device/RHIGlobals.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief Number of `ShaderAssetHandle` slots in `DeferredRendererShaders`.
constexpr gp::USize kShaderSlotCount = sizeof(DeferredRendererShaders) / sizeof(gp::rdg::ShaderAssetHandle);

}   // namespace

static_assert(
    sizeof(DeferredRendererShaders) == kShaderSlotCount * sizeof(gp::rdg::ShaderAssetHandle),
    "DeferredRendererShaders holds only shader handles."
);

TEST(DeferredRendererShaderManifestTest, FillsEverySlotExactlyOnce)
{
    const gp::ConstVectorView<DeferredRendererShaderEntry> manifest = getDeferredRendererShaderManifest();
    ASSERT_EQ(manifest.size(), kShaderSlotCount);

    // Writing a distinct value through each entry's slot must touch every handle once: a duplicate slot leaves
    // another one untouched.
    DeferredRendererShaders shaders{};
    for (gp::USize i = 0u; i < manifest.size(); ++i)
    {
        ASSERT_NE(manifest[i].slot, nullptr);
        EXPECT_FALSE((shaders.*manifest[i].slot).isValid()) << manifest[i].path << ":" << manifest[i].entryPoint;
        shaders.*manifest[i].slot = gp::rdg::ShaderAssetHandle{ static_cast<gp::UInt32>(i), 1u };
    }
    EXPECT_TRUE(shaders.isComplete());
}

TEST(DeferredRendererShaderManifestTest, EveryEntryNamesASourceAndAnEntryPoint)
{
    for (const DeferredRendererShaderEntry& entry: getDeferredRendererShaderManifest())
    {
        ASSERT_NE(entry.path, nullptr);
        ASSERT_NE(entry.entryPoint, nullptr);
        EXPECT_TRUE(gp::StringView(entry.path).endsWith(".hlsl")) << entry.path;
        EXPECT_FALSE(gp::StringView(entry.entryPoint).isEmpty()) << entry.path;
        if (entry.frequency == gp::rhi::shader::ShaderFrequency::Mesh)
        {
            EXPECT_TRUE(entry.requiresShaderModel66) << entry.path << ":" << entry.entryPoint;
            EXPECT_EQ(entry.requirement, DeferredShaderRequirement::MeshShaders) << entry.entryPoint;
        }
    }
}

TEST(DeferredRendererShaderManifestTest, RequiredShadersNeedNoCapability)
{
    // The set `isComplete()` checks must build on any device: none of its entries may carry a requirement.
    DeferredRendererShaders shaders{};
    gp::UInt32 nextId = 0u;
    for (const DeferredRendererShaderEntry& entry: getDeferredRendererShaderManifest())
    {
        if (entry.requirement == DeferredShaderRequirement::None)
        {
            shaders.*entry.slot = gp::rdg::ShaderAssetHandle{ nextId++, 1u };
        }
    }
    EXPECT_TRUE(shaders.isComplete());
}

TEST(DeferredRendererShaderManifestTest, NoRequirementIsAlwaysMet)
{
    EXPECT_TRUE(isShaderRequirementMet(DeferredShaderRequirement::None));
}

TEST(DeferredRendererShaderManifestTest, DeviceDefineFollowsClusterOperationSupport)
{
    rhi::RayTracingCapabilities& caps = rhi::getRHIGlobals().rayTracing;
    const bool wasSupported = caps.supportsClusterOps;

    caps.supportsClusterOps = false;
    EXPECT_EQ(getDeviceShaderDefine(), nullptr);

    caps.supportsClusterOps = true;
    const char* const define = getDeviceShaderDefine();
    ASSERT_NE(define, nullptr);
    EXPECT_EQ(gp::StringView(define), gp::StringView("GP_RT_CLUSTER_OPS"));

    caps.supportsClusterOps = wasSupported;
}

}   // namespace gp::renderer::tests
