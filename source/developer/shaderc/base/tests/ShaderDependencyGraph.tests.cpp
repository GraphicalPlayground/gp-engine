// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderDependencyGraph.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

namespace
{

/// @brief Checks whether `list` contains `target`.
/// @param[in] list Vector of strings to inspect.
/// @param[in] target String view to locate.
/// @return True if present.
[[nodiscard]] bool hasEntry(const gp::Vector<gp::String>& list, const gp::StringView target) noexcept
{
    for (const gp::String& item: list)
    {
        if (item.view() == target)
        {
            return true;
        }
    }
    return false;
}

}   // namespace

TEST(ShaderDependencyGraphTest, RegisterReplaceAndUnregisterUpdateReverseEdges)
{
    ShaderDependencyGraph graph{};
    EXPECT_EQ(graph.getTrackedShaderCount(), 0u);
    EXPECT_EQ(graph.getTrackedFileCount(), 0u);

    gp::Vector<gp::String> depsV1{};
    depsV1.emplaceBack("/Engine/Shaders/GBuffer.hlsl");
    depsV1.emplaceBack("/Engine/Shaders/Common.hlsli");
    graph.registerShaderDependencies(gp::StringView("GBufferPS#0"), gp::ConstVectorView<gp::String>(depsV1));

    EXPECT_EQ(graph.getTrackedShaderCount(), 1u);
    EXPECT_EQ(graph.getTrackedFileCount(), 2u);

    gp::Vector<gp::String> direct{};
    ASSERT_TRUE(graph.getDirectDependencies(gp::StringView("GBufferPS#0"), direct));
    EXPECT_EQ(direct.size(), 2u);

    // Replace dependencies: remove Common.hlsli, add Lighting.hlsli
    gp::Vector<gp::String> depsV2{};
    depsV2.emplaceBack("/Engine/Shaders/GBuffer.hlsl");
    depsV2.emplaceBack("/Engine/Shaders/Lighting.hlsli");
    graph.registerShaderDependencies(gp::StringView("GBufferPS#0"), gp::ConstVectorView<gp::String>(depsV2));

    gp::Vector<gp::String> changedOld{};
    changedOld.emplaceBack("/Engine/Shaders/Common.hlsli");
    gp::Vector<gp::String> affected{};
    graph.collectAffectedShaders(gp::ConstVectorView<gp::String>(changedOld), affected);
    EXPECT_TRUE(affected.isEmpty());

    gp::Vector<gp::String> changedNew{};
    changedNew.emplaceBack("/Engine/Shaders/Lighting.hlsli");
    graph.collectAffectedShaders(gp::ConstVectorView<gp::String>(changedNew), affected);
    ASSERT_EQ(affected.size(), 1u);
    EXPECT_EQ(affected[0u].view(), gp::StringView("GBufferPS#0"));

    EXPECT_TRUE(graph.unregisterShader(gp::StringView("GBufferPS#0")));
    EXPECT_FALSE(graph.unregisterShader(gp::StringView("GBufferPS#0")));
    EXPECT_EQ(graph.getTrackedShaderCount(), 0u);
}

TEST(ShaderDependencyGraphTest, TransitiveIncludeChainInvalidatesAllDependentShadersOnce)
{
    ShaderDependencyGraph graph{};

    // Chain: GBuffer.hlsl -> Lighting.hlsli -> BRDF.hlsli -> Math.hlsli
    //        Shadow.hlsl  -> Math.hlsli
    graph.registerIncludeEdge(
        gp::StringView("/Engine/Shaders/GBuffer.hlsl"), gp::StringView("/Engine/Shaders/Lighting.hlsli")
    );
    graph.registerIncludeEdge(
        gp::StringView("/Engine/Shaders/Lighting.hlsli"), gp::StringView("/Engine/Shaders/BRDF.hlsli")
    );
    graph.registerIncludeEdge(
        gp::StringView("/Engine/Shaders/BRDF.hlsli"), gp::StringView("/Engine/Shaders/Math.hlsli")
    );
    graph.registerIncludeEdge(
        gp::StringView("/Engine/Shaders/Shadow.hlsl"), gp::StringView("/Engine/Shaders/Math.hlsli")
    );

    gp::Vector<gp::String> gbufferRoot{};
    gbufferRoot.emplaceBack("/Engine/Shaders/GBuffer.hlsl");
    graph.registerShaderDependencies(gp::StringView("GBufferPS#0"), gp::ConstVectorView<gp::String>(gbufferRoot));
    graph.registerShaderDependencies(gp::StringView("GBufferPS#1"), gp::ConstVectorView<gp::String>(gbufferRoot));

    gp::Vector<gp::String> shadowRoot{};
    shadowRoot.emplaceBack("/Engine/Shaders/Shadow.hlsl");
    graph.registerShaderDependencies(gp::StringView("ShadowVS#0"), gp::ConstVectorView<gp::String>(shadowRoot));

    // Modifying Math.hlsli affects all 3 shaders transitively
    gp::Vector<gp::String> changed{};
    changed.emplaceBack("/Engine/Shaders/Math.hlsli");
    gp::Vector<gp::String> affected{};
    graph.collectAffectedShaders(gp::ConstVectorView<gp::String>(changed), affected);

    ASSERT_EQ(affected.size(), 3u);
    EXPECT_TRUE(hasEntry(affected, gp::StringView("GBufferPS#0")));
    EXPECT_TRUE(hasEntry(affected, gp::StringView("GBufferPS#1")));
    EXPECT_TRUE(hasEntry(affected, gp::StringView("ShadowVS#0")));

    // Modifying BRDF.hlsli affects only GBuffer shaders, not ShadowVS
    changed.clear();
    changed.emplaceBack("/Engine/Shaders/BRDF.hlsli");
    graph.collectAffectedShaders(gp::ConstVectorView<gp::String>(changed), affected);
    ASSERT_EQ(affected.size(), 2u);
    EXPECT_TRUE(hasEntry(affected, gp::StringView("GBufferPS#0")));
    EXPECT_TRUE(hasEntry(affected, gp::StringView("GBufferPS#1")));
    EXPECT_FALSE(hasEntry(affected, gp::StringView("ShadowVS#0")));
}

TEST(ShaderDependencyGraphTest, CycleDetectionAndCycleSafeReverseTraversal)
{
    ShaderDependencyGraph graph{};
    graph.registerIncludeEdge(gp::StringView("/A.hlsli"), gp::StringView("/B.hlsli"));
    graph.registerIncludeEdge(gp::StringView("/B.hlsli"), gp::StringView("/C.hlsli"));
    EXPECT_FALSE(graph.hasIncludeCycle(gp::StringView("/A.hlsli")));

    // Close cycle: C -> A
    graph.registerIncludeEdge(gp::StringView("/C.hlsli"), gp::StringView("/A.hlsli"));
    EXPECT_TRUE(graph.hasIncludeCycle(gp::StringView("/A.hlsli")));

    gp::Vector<gp::String> roots{};
    roots.emplaceBack("/A.hlsli");
    graph.registerShaderDependencies(gp::StringView("CyclicShader"), gp::ConstVectorView<gp::String>(roots));

    // Reverse traversal must terminate cleanly without infinite loop
    gp::Vector<gp::String> changed{};
    changed.emplaceBack("/C.hlsli");
    gp::Vector<gp::String> affected{};
    graph.collectAffectedShaders(gp::ConstVectorView<gp::String>(changed), affected);
    ASSERT_EQ(affected.size(), 1u);
    EXPECT_EQ(affected[0u].view(), gp::StringView("CyclicShader"));

    graph.clear();
    EXPECT_EQ(graph.getTrackedShaderCount(), 0u);
    EXPECT_EQ(graph.getTrackedFileCount(), 0u);
}

}   // namespace gp::shaderc::tests
