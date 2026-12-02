// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ShaderCompilerManager.hpp"
#include "FileSystemIncludeResolver.hpp"
#include "IShaderFormat.hpp"
#include "ShaderCache.hpp"
#include "ShaderDependencyGraph.hpp"
#include "ShaderFormatRegistry.hpp"
#include "threading/atomics/Atomic.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

namespace
{

/// @brief Deterministic mock `IShaderFormat` counting backend invocations for cache and batch tests.
class CountingMockFormat final : public IShaderFormat
{
public:
    mutable gp::thread::Atomic<gp::UInt32> compileCount{ 0u };

    /// @copydoc IShaderFormat::getTargetFormat()
    [[nodiscard]] virtual ShaderTargetFormat getTargetFormat() const noexcept override
    {
        return ShaderTargetFormat::VulkanSM6;
    }

    /// @copydoc IShaderFormat::getFormatName()
    [[nodiscard]] virtual gp::StringView getFormatName() const noexcept override
    {
        return gp::StringView("Vulkan_SM6_Mock");
    }

    /// @copydoc IShaderFormat::getFormatVersion()
    [[nodiscard]] virtual gp::UInt32 getFormatVersion() const noexcept override
    {
        return 1u;
    }

    /// @copydoc IShaderFormat::supportsFrequency()
    [[nodiscard]] virtual bool
        supportsFrequency(const rhi::shader::ShaderFrequency /*frequency*/) const noexcept override
    {
        return true;
    }

    /// @copydoc IShaderFormat::compile()
    [[nodiscard]] virtual bool compile(
        const ShaderCompileRequest& request,
        const IShaderIncludeResolver* const includeResolver,
        ShaderCompileResult& outResult
    ) const noexcept override
    {
        const gp::UInt32 invocation = compileCount.fetchAdd(1u, gp::MemoryOrder::Relaxed);

        outResult = ShaderCompileResult{};
        outResult.targetFormat = ShaderTargetFormat::VulkanSM6;
        outResult.frequency = request.frequency;

        gp::String src = request.sourceOverride;
        if (src.isEmpty() && (includeResolver != nullptr))
        {
            ShaderIncludeFile file{};
            if (!includeResolver->resolveInclude(request.virtualPath.view(), gp::StringView{}, file))
            {
                outResult.diagnostics.addError(gp::StringView("Source not found"));
                return false;
            }
            src = file.sourceText;
            ShaderSourceDependency dep{};
            dep.virtualPath = file.virtualPath;
            dep.contentHash = file.contentHash;
            outResult.dependencies.pushBack(dep);

            if (src.view().find(gp::StringView("Common.hlsli")) != gp::StringView::npos)
            {
                ShaderIncludeFile incFile{};
                if (includeResolver->resolveInclude(
                        gp::StringView("/Engine/Shaders/Common.hlsli"), file.virtualPath.view(), incFile
                    ))
                {
                    ShaderSourceDependency incDep{};
                    incDep.virtualPath = incFile.virtualPath;
                    incDep.contentHash = incFile.contentHash;
                    outResult.dependencies.pushBack(incDep);
                }
            }
        }

        outResult.reflection.frequency = request.frequency;
        outResult.reflection.entryPointName = request.entryPoint;
        outResult.reflection.debugName = request.debugName;
        outResult.bytecode.pushBack(static_cast<gp::UInt8>(invocation + 1u));
        outResult.bytecode.pushBack(0x47u);
        outResult.bytecode.pushBack(0x50u);
        outResult.bytecode.pushBack(0x56u);
        outResult.codeHash = rhi::shader::ShaderHash(static_cast<gp::UInt64>(invocation + 1u), 0xABCDULL);
        outResult.succeeded = true;
        return true;
    }
};

}   // namespace

TEST(ShaderCompilerManagerTest, CompileSyncCachesResultsHonorsBypassAndRecordsDependencies)
{
    ShaderFormatRegistry registry{};
    CountingMockFormat mockFormat{};
    ASSERT_TRUE(registry.registerFormat(&mockFormat));

    FileSystemIncludeResolver resolver{};
    ASSERT_TRUE(resolver.addVirtualFile(
        gp::StringView("/Engine/Shaders/Lit.hlsl"), gp::StringView("float4 mainPS() : SV_Target0 { return 1; }")
    ));

    ShaderCache cache{};
    ShaderCacheConfig cacheCfg{};
    cacheCfg.enableMemoryCache = true;
    cacheCfg.enableDiskCache = false;
    ASSERT_TRUE(cache.initialize(cacheCfg));

    ShaderDependencyGraph depGraph{};

    ShaderCompilerManager manager{};
    ShaderCompilerManagerConfig mgrCfg{};
    mgrCfg.formatRegistry = &registry;
    mgrCfg.includeResolver = &resolver;
    mgrCfg.shaderCache = &cache;
    mgrCfg.dependencyGraph = &depGraph;
    manager.initialize(mgrCfg);

    ShaderCompileRequest req{};
    req.virtualPath = gp::String("/Engine/Shaders/Lit.hlsl");
    req.entryPoint = gp::String("mainPS");
    req.debugName = gp::String("LitPS");
    req.frequency = rhi::shader::ShaderFrequency::Pixel;
    req.targetFormat = ShaderTargetFormat::VulkanSM6;

    // 1. Cold compile -> cache miss -> backend invoked once
    ShaderCompileResult res1{};
    ASSERT_TRUE(manager.compileSync(req, res1));
    EXPECT_TRUE(res1.isValid());
    EXPECT_FALSE(res1.stats.wasCacheHit);
    EXPECT_EQ(mockFormat.compileCount.load(gp::MemoryOrder::Acquire), 1u);
    EXPECT_EQ(depGraph.getTrackedShaderCount(), 1u);

    // 2. Warm compile -> cache hit -> backend NOT invoked again
    ShaderCompileResult res2{};
    ASSERT_TRUE(manager.compileSync(req, res2));
    EXPECT_TRUE(res2.isValid());
    EXPECT_TRUE(res2.stats.wasCacheHit);
    EXPECT_EQ(res2.bytecode, res1.bytecode);
    EXPECT_EQ(mockFormat.compileCount.load(gp::MemoryOrder::Acquire), 1u);

    // 3. BypassCache -> forces backend recompile
    req.flags = ShaderCompileFlags::BypassCache;
    ShaderCompileResult res3{};
    ASSERT_TRUE(manager.compileSync(req, res3));
    EXPECT_TRUE(res3.isValid());
    EXPECT_FALSE(res3.stats.wasCacheHit);
    EXPECT_EQ(mockFormat.compileCount.load(gp::MemoryOrder::Acquire), 2u);

    const ShaderCompilerManagerStats stats = manager.getStats();
    EXPECT_EQ(stats.totalRequests, 3ULL);
    EXPECT_EQ(stats.cacheHits, 1ULL);
    EXPECT_EQ(stats.cacheMisses, 2ULL);
    EXPECT_EQ(stats.succeededCompiles, 3ULL);
    EXPECT_EQ(stats.failedCompiles, 0ULL);
}

TEST(ShaderCompilerManagerTest, CompileBatchCoalescesDuplicateRequests)
{
    ShaderFormatRegistry registry{};
    CountingMockFormat mockFormat{};
    ASSERT_TRUE(registry.registerFormat(&mockFormat));

    ShaderCompilerManager manager{};
    ShaderCompilerManagerConfig mgrCfg{};
    mgrCfg.formatRegistry = &registry;
    manager.initialize(mgrCfg);

    gp::Vector<ShaderCompileRequest> batch{};
    for (gp::UInt32 i = 0u; i < 6u; ++i)
    {
        ShaderCompileRequest req{};
        req.virtualPath = gp::String("/Engine/Shaders/Batch.hlsl");
        req.entryPoint = gp::String("mainCS");
        req.frequency = rhi::shader::ShaderFrequency::Compute;
        req.targetFormat = ShaderTargetFormat::VulkanSM6;
        req.sourceOverride = gp::String("[numthreads(1,1,1)] void mainCS() {}");
        // Only 3 distinct macro variants across 6 requests: 0, 1, 2, 0, 1, 2
        req.macros.defineInt(gp::StringView("VARIANT"), static_cast<gp::Int32>(i % 3u));
        batch.pushBack(req);
    }

    gp::Vector<ShaderCompileResult> results{};
    const gp::USize succeeded = manager.compileBatch(gp::ConstVectorView<ShaderCompileRequest>(batch), results);
    EXPECT_EQ(succeeded, 6u);
    ASSERT_EQ(results.size(), 6u);

    // Backend must have compiled only the 3 unique variants
    EXPECT_EQ(mockFormat.compileCount.load(gp::MemoryOrder::Acquire), 3u);
    EXPECT_EQ(manager.getStats().batchDeduplicated, 3ULL);
    EXPECT_EQ(results[0u].bytecode, results[3u].bytecode);
    EXPECT_EQ(results[1u].bytecode, results[4u].bytecode);
    EXPECT_EQ(results[2u].bytecode, results[5u].bytecode);
}

TEST(ShaderCompilerManagerTest, CacheHitPreservesReflectionAndInvalidatesOnEditedInclude)
{
    ShaderFormatRegistry registry{};
    CountingMockFormat mockFormat{};
    ASSERT_TRUE(registry.registerFormat(&mockFormat));

    FileSystemIncludeResolver resolver{};
    ASSERT_TRUE(resolver.addVirtualFile(gp::StringView("/Engine/Shaders/Common.hlsli"), gp::StringView("// v1")));
    ASSERT_TRUE(resolver.addVirtualFile(
        gp::StringView("/Engine/Shaders/LitInc.hlsl"), gp::StringView("#include \"Common.hlsli\"\nfloat4 mainPS(){}")
    ));

    ShaderCache cache{};
    ShaderCacheConfig cacheCfg{};
    cacheCfg.enableMemoryCache = true;
    cacheCfg.enableDiskCache = false;
    ASSERT_TRUE(cache.initialize(cacheCfg));

    ShaderCompilerManager manager{};
    ShaderCompilerManagerConfig mgrCfg{};
    mgrCfg.formatRegistry = &registry;
    mgrCfg.includeResolver = &resolver;
    mgrCfg.shaderCache = &cache;
    manager.initialize(mgrCfg);

    ShaderCompileRequest req{};
    req.virtualPath = gp::String("/Engine/Shaders/LitInc.hlsl");
    req.entryPoint = gp::String("mainPS");
    req.debugName = gp::String("LitIncPS");
    req.frequency = rhi::shader::ShaderFrequency::Pixel;
    req.targetFormat = ShaderTargetFormat::VulkanSM6;

    // 1. Cold compile populates cache with reflection + dependencies
    ShaderCompileResult res1{};
    ASSERT_TRUE(manager.compileSync(req, res1));
    EXPECT_FALSE(res1.stats.wasCacheHit);
    EXPECT_EQ(res1.reflection.debugName.view(), gp::StringView("LitIncPS"));

    // 2. Warm hit must preserve reflection data intact
    ShaderCompileResult res2{};
    ASSERT_TRUE(manager.compileSync(req, res2));
    EXPECT_TRUE(res2.stats.wasCacheHit);
    EXPECT_EQ(res2.reflection, res1.reflection);
    EXPECT_EQ(mockFormat.compileCount.load(gp::MemoryOrder::Acquire), 1u);

    // 3. Editing `#include`d Common.hlsli must invalidate stale cache entry and trigger recompile
    ASSERT_TRUE(
        resolver.addVirtualFile(gp::StringView("/Engine/Shaders/Common.hlsli"), gp::StringView("// v2 edited"))
    );
    ShaderCompileResult res3{};
    ASSERT_TRUE(manager.compileSync(req, res3));
    EXPECT_FALSE(res3.stats.wasCacheHit);
    EXPECT_EQ(mockFormat.compileCount.load(gp::MemoryOrder::Acquire), 2u);
}

}   // namespace gp::shaderc::tests
