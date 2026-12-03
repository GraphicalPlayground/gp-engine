// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "FileSystemIncludeResolver.hpp"
#include "platforms/base/system/FileSystem.hpp"
#include "platforms/base/system/Paths.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

namespace
{

/// @brief Builds a unique temporary test root directory under the OS temp folder.
/// @param[in] suffix Test-specific directory name suffix.
/// @return Physical directory path.
[[nodiscard]] gp::String makeTempTestDir(const gp::StringView suffix) noexcept
{
    gp::String dir(gp::platform::Paths::tempDir());
    if (!dir.isEmpty() && (dir[dir.size() - 1u] != '/') && (dir[dir.size() - 1u] != '\\'))
    {
        dir.pushBack('/');
    }
    dir.append(gp::StringView("gp_shaderc_include_test_"));
    dir.append(suffix);
    return dir;
}

}   // namespace

TEST(FileSystemIncludeResolverTest, CanonicalizePathNormalizesRelativeAndRejectsRootEscape)
{
    FileSystemIncludeResolver resolver{};
    gp::String canonical{};

    ASSERT_TRUE(resolver.canonicalizePath(
        gp::StringView("..\\Shared\\./Common.hlsli"), gp::StringView("/Engine/Shaders/Lighting/PBR.hlsl"), canonical
    ));
    EXPECT_EQ(canonical.view(), gp::StringView("/Engine/Shaders/Shared/Common.hlsli"));

    ASSERT_TRUE(
        resolver.canonicalizePath(gp::StringView("/Engine/Shaders//Core/../Math.hlsli"), gp::StringView{}, canonical)
    );
    EXPECT_EQ(canonical.view(), gp::StringView("/Engine/Shaders/Math.hlsli"));

    // Reject traversal escaping above root and empty paths
    EXPECT_FALSE(
        resolver.canonicalizePath(gp::StringView("../../../escape.hlsl"), gp::StringView("/Engine/A.hlsl"), canonical)
    );
    EXPECT_FALSE(resolver.canonicalizePath(gp::StringView{}, gp::StringView("/Engine/A.hlsl"), canonical));
}

TEST(FileSystemIncludeResolverTest, VirtualFileOverlayResolvesAndComputesDeterministicHash)
{
    FileSystemIncludeResolver resolver{};
    ASSERT_TRUE(resolver.addVirtualFile(
        gp::StringView("/Generated/Material.hlsli"), gp::StringView("float3 getAlbedo() { return float3(1, 0, 0); }")
    ));

    EXPECT_TRUE(resolver.exists(gp::StringView("/Generated/Material.hlsli")));
    EXPECT_FALSE(resolver.exists(gp::StringView("/Generated/Missing.hlsli")));

    ShaderIncludeFile fileA{};
    ASSERT_TRUE(
        resolver.resolveInclude(gp::StringView("Material.hlsli"), gp::StringView("/Generated/Surface.hlsl"), fileA)
    );
    EXPECT_TRUE(fileA.isValid());
    EXPECT_EQ(fileA.virtualPath.view(), gp::StringView("/Generated/Material.hlsli"));
    EXPECT_EQ(fileA.sourceText.view(), gp::StringView("float3 getAlbedo() { return float3(1, 0, 0); }"));

    // Updating the virtual file updates its content hash
    ASSERT_TRUE(resolver.addVirtualFile(
        gp::StringView("/Generated/Material.hlsli"), gp::StringView("float3 getAlbedo() { return float3(0, 1, 0); }")
    ));
    ShaderIncludeFile fileB{};
    ASSERT_TRUE(resolver.resolveInclude(gp::StringView("/Generated/Material.hlsli"), gp::StringView{}, fileB));
    EXPECT_NE(fileA.contentHash, fileB.contentHash);

    EXPECT_TRUE(resolver.removeVirtualFile(gp::StringView("/Generated/Material.hlsli")));
    EXPECT_FALSE(resolver.exists(gp::StringView("/Generated/Material.hlsli")));
}

TEST(FileSystemIncludeResolverTest, DiskMountsSupportLongestPrefixAndVirtualOverlayPrecedence)
{
    const gp::String rootDir = makeTempTestDir(gp::StringView("mounts"));
    gp::String engineDir = rootDir;
    engineDir.append(gp::StringView("/engine"));
    gp::String overrideDir = rootDir;
    overrideDir.append(gp::StringView("/override"));

    ASSERT_TRUE(gp::platform::FileSystem::createDirectoryTree(engineDir.view()).hasValue());
    ASSERT_TRUE(gp::platform::FileSystem::createDirectoryTree(overrideDir.view()).hasValue());

    gp::String commonPath = engineDir;
    commonPath.append(gp::StringView("/Common.hlsli"));
    ASSERT_TRUE(
        gp::platform::FileSystem::writeAllText(commonPath.view(), gp::StringView("// engine common")).hasValue()
    );

    gp::String customPath = overrideDir;
    customPath.append(gp::StringView("/BRDF.hlsli"));
    ASSERT_TRUE(gp::platform::FileSystem::writeAllText(customPath.view(), gp::StringView("// custom brdf")).hasValue());

    FileSystemIncludeResolver resolver{};
    ASSERT_TRUE(resolver.mountDirectory(gp::StringView("/Engine/Shaders"), engineDir.view()));
    ASSERT_TRUE(resolver.mountDirectory(gp::StringView("/Engine/Shaders/Custom"), overrideDir.view()));

    // Longest-prefix mount resolves `/Engine/Shaders/Custom/BRDF.hlsli` to `overrideDir`
    ShaderIncludeFile brdfFile{};
    ASSERT_TRUE(
        resolver.resolveInclude(gp::StringView("/Engine/Shaders/Custom/BRDF.hlsli"), gp::StringView{}, brdfFile)
    );
    EXPECT_EQ(brdfFile.sourceText.view(), gp::StringView("// custom brdf"));
    EXPECT_GT(brdfFile.lastWriteTimestampNs, 0ULL);

    // Relative include from `/Engine/Shaders/Custom/BRDF.hlsli` to `../Common.hlsli` resolves to `engineDir`
    ShaderIncludeFile commonFile{};
    ASSERT_TRUE(resolver.resolveInclude(
        gp::StringView("../Common.hlsli"), gp::StringView("/Engine/Shaders/Custom/BRDF.hlsli"), commonFile
    ));
    EXPECT_EQ(commonFile.virtualPath.view(), gp::StringView("/Engine/Shaders/Common.hlsli"));
    EXPECT_EQ(commonFile.sourceText.view(), gp::StringView("// engine common"));

    // Virtual file overlay overrides disk file of the same virtual path
    ASSERT_TRUE(resolver.addVirtualFile(gp::StringView("/Engine/Shaders/Common.hlsli"), gp::StringView("// virtual")));
    ShaderIncludeFile overridden{};
    ASSERT_TRUE(resolver.resolveInclude(gp::StringView("/Engine/Shaders/Common.hlsli"), gp::StringView{}, overridden));
    EXPECT_EQ(overridden.sourceText.view(), gp::StringView("// virtual"));

    EXPECT_TRUE(resolver.unmountDirectory(gp::StringView("/Engine/Shaders/Custom")));
    EXPECT_FALSE(resolver.exists(gp::StringView("/Engine/Shaders/Custom/BRDF.hlsli")));

    static_cast<void>(gp::platform::FileSystem::removeDirectoryTree(rootDir.view()));
}

}   // namespace gp::shaderc::tests
