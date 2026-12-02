// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "hotreload/ShaderHotReloadManager.hpp"
#include "FileSystemIncludeResolver.hpp"
#include "IShaderFormat.hpp"
#include "ShaderCompilerManager.hpp"
#include "ShaderDependencyGraph.hpp"
#include "ShaderFormatRegistry.hpp"
#include <gtest/gtest.h>

namespace gp::shaderc::tests
{

namespace
{

/// @brief Deterministic mock `IShaderFileWatcher` for unit-testing hot-reload flows without OS I/O latency.
class MockShaderFileWatcher final : public IShaderFileWatcher
{
public:
    /// @brief Queues a synthetic file-change event to be returned on the next `pollEvents()` call.
    /// @param[in] virtualPath Modified virtual file path.
    /// @param[in] timestampNs Event timestamp in nanoseconds.
    void pushEvent(const gp::StringView virtualPath, const gp::UInt64 timestampNs) noexcept
    {
        ShaderFileEvent ev{};
        ev.kind = ShaderFileEventKind::Modified;
        ev.virtualPath = gp::String(virtualPath);
        ev.timestampNs = timestampNs;
        m_pending.pushBack(ev);
    }

    /// @copydoc IShaderFileWatcher::addWatchRoot()
    [[nodiscard]] virtual bool addWatchRoot(
        const gp::StringView /*virtualMountPrefix*/, const gp::StringView /*physicalDirectory*/
    ) noexcept override
    {
        return true;
    }

    /// @copydoc IShaderFileWatcher::removeWatchRoot()
    virtual bool removeWatchRoot(const gp::StringView /*virtualMountPrefix*/) noexcept override
    {
        return true;
    }

    /// @copydoc IShaderFileWatcher::pollEvents()
    virtual void pollEvents(gp::Vector<ShaderFileEvent>& outEvents) noexcept override
    {
        for (const ShaderFileEvent& ev: m_pending)
        {
            outEvents.pushBack(ev);
        }
        m_pending.clear();
    }

private:
    gp::Vector<ShaderFileEvent> m_pending{};
};

/// @brief Mock `IShaderFormat` that fails compilation whenever source contains `"ERROR_TOKEN"`.
class HotReloadMockFormat final : public IShaderFormat
{
public:
    /// @copydoc IShaderFormat::getTargetFormat()
    [[nodiscard]] virtual ShaderTargetFormat getTargetFormat() const noexcept override
    {
        return ShaderTargetFormat::VulkanSM6;
    }

    /// @copydoc IShaderFormat::getFormatName()
    [[nodiscard]] virtual gp::StringView getFormatName() const noexcept override
    {
        return gp::StringView("HotReloadMock");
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
        outResult = ShaderCompileResult{};
        outResult.targetFormat = ShaderTargetFormat::VulkanSM6;
        outResult.frequency = request.frequency;

        if (includeResolver == nullptr)
        {
            return false;
        }

        ShaderIncludeFile rootFile{};
        if (!includeResolver->resolveInclude(request.virtualPath.view(), gp::StringView{}, rootFile))
        {
            outResult.diagnostics.addError(gp::StringView("Missing root file"), request.virtualPath.view());
            return false;
        }

        ShaderSourceDependency rootDep{};
        rootDep.virtualPath = rootFile.virtualPath;
        rootDep.contentHash = rootFile.contentHash;
        outResult.dependencies.pushBack(rootDep);

        // Simulate `#include "/Engine/Shaders/Common.hlsli"` when source references Common.hlsli
        if (rootFile.sourceText.view().find(gp::StringView("Common.hlsli")) != gp::StringView::npos)
        {
            ShaderIncludeFile commonFile{};
            if (includeResolver->resolveInclude(
                    gp::StringView("/Engine/Shaders/Common.hlsli"), rootFile.virtualPath.view(), commonFile
                ))
            {
                ShaderSourceDependency incDep{};
                incDep.virtualPath = commonFile.virtualPath;
                incDep.contentHash = commonFile.contentHash;
                outResult.dependencies.pushBack(incDep);

                if (commonFile.sourceText.view().find(gp::StringView("ERROR_TOKEN")) != gp::StringView::npos)
                {
                    outResult.diagnostics.addError(
                        gp::StringView("Syntax error in Common.hlsli"), commonFile.virtualPath.view(), 1u, 1u
                    );
                    return false;
                }
            }
        }

        if (rootFile.sourceText.view().find(gp::StringView("ERROR_TOKEN")) != gp::StringView::npos)
        {
            outResult.diagnostics.addError(
                gp::StringView("Syntax error in shader"), rootFile.virtualPath.view(), 1u, 1u
            );
            return false;
        }

        // Encode source length into bytecode so hot-reloaded revisions are visibly distinct.
        outResult.bytecode.pushBack(static_cast<gp::UInt8>(rootFile.sourceText.size() & 0xFFu));
        outResult.bytecode.pushBack(0x47u);
        outResult.bytecode.pushBack(0x50u);
        outResult.bytecode.pushBack(0x56u);
        outResult.succeeded = true;
        return true;
    }
};

}   // namespace

TEST(ShaderHotReloadManagerTest, DebounceContentHashFilterTransitiveReloadAndErrorRecovery)
{
    ShaderFormatRegistry registry{};
    HotReloadMockFormat mockFormat{};
    ASSERT_TRUE(registry.registerFormat(&mockFormat));

    FileSystemIncludeResolver resolver{};
    ASSERT_TRUE(
        resolver.addVirtualFile(gp::StringView("/Engine/Shaders/Common.hlsli"), gp::StringView("// v1 common"))
    );
    ASSERT_TRUE(resolver.addVirtualFile(
        gp::StringView("/Engine/Shaders/PassA.hlsl"), gp::StringView("#include \"Common.hlsli\"\n// passA v1")
    ));
    ASSERT_TRUE(resolver.addVirtualFile(
        gp::StringView("/Engine/Shaders/PassB.hlsl"), gp::StringView("#include \"Common.hlsli\"\n// passB v1")
    ));

    ShaderDependencyGraph depGraph{};
    ShaderCompilerManager compiler{};
    ShaderCompilerManagerConfig compCfg{};
    compCfg.formatRegistry = &registry;
    compCfg.includeResolver = &resolver;
    compCfg.dependencyGraph = &depGraph;
    compiler.initialize(compCfg);

    MockShaderFileWatcher watcher{};
    ShaderHotReloadManager hotReload{};
    ShaderHotReloadConfig hrCfg{};
    hrCfg.debounceWindowNs = 100'000'000ULL;   // 100 ms
    hrCfg.enableContentHashFilter = true;
    hotReload.initialize(compiler, depGraph, &resolver, &watcher, hrCfg);

    // Initial compile and registration of PassA and PassB
    ShaderCompileRequest reqA{};
    reqA.virtualPath = gp::String("/Engine/Shaders/PassA.hlsl");
    reqA.entryPoint = gp::String("mainPS");
    reqA.frequency = rhi::shader::ShaderFrequency::Pixel;
    reqA.targetFormat = ShaderTargetFormat::VulkanSM6;

    ShaderCompileRequest reqB = reqA;
    reqB.virtualPath = gp::String("/Engine/Shaders/PassB.hlsl");

    ShaderCompileResult initA{};
    ShaderCompileResult initB{};
    ASSERT_TRUE(compiler.compileSync(reqA, initA));
    ASSERT_TRUE(compiler.compileSync(reqB, initB));

    const ShaderHandleId handleA = hotReload.registerTrackedShader(reqA, initA, gp::StringView("PassA_PS"));
    const ShaderHandleId handleB = hotReload.registerTrackedShader(reqB, initB, gp::StringView("PassB_PS"));
    ASSERT_NE(handleA, kInvalidShaderHandleId);
    ASSERT_NE(handleB, kInvalidShaderHandleId);
    EXPECT_EQ(hotReload.getTrackedShaderCount(), 2u);
    EXPECT_EQ(hotReload.getShaderGeneration(handleA), 1u);

    // 1. No-op touch with identical content -> skipped by content-hash filter
    watcher.pushEvent(gp::StringView("/Engine/Shaders/PassA.hlsl"), 1'000'000'000ULL);
    EXPECT_EQ(hotReload.tick(1'200'000'000ULL), 0u);
    EXPECT_EQ(hotReload.getStats().unchangedHashSkips, 1ULL);

    // 2. Rapid save storm on shared header Common.hlsli (3 events within 50 ms) -> debounced into 1 fan-out
    ASSERT_TRUE(resolver.addVirtualFile(
        gp::StringView("/Engine/Shaders/Common.hlsli"), gp::StringView("// v2 common header updated")
    ));
    watcher.pushEvent(gp::StringView("/Engine/Shaders/Common.hlsli"), 2'000'000'000ULL);
    watcher.pushEvent(gp::StringView("/Engine/Shaders/Common.hlsli"), 2'020'000'000ULL);
    watcher.pushEvent(gp::StringView("/Engine/Shaders/Common.hlsli"), 2'040'000'000ULL);

    // Before debounce window elapses (at 2.08s), nothing compiles yet
    EXPECT_EQ(hotReload.tick(2'080'000'000ULL), 0u);
    EXPECT_EQ(hotReload.getStats().debouncedEvents, 2ULL);

    // After debounce window elapses (at 2.20s), BOTH PassA and PassB recompile!
    EXPECT_EQ(hotReload.tick(2'200'000'000ULL), 2u);
    EXPECT_EQ(hotReload.getShaderGeneration(handleA), 2u);
    EXPECT_EQ(hotReload.getShaderGeneration(handleB), 2u);

    gp::Vector<ShaderHotReloadEvent> reloadEvents{};
    hotReload.pollReloadEvents(reloadEvents);
    EXPECT_EQ(reloadEvents.size(), 2u);

    // 3. Syntax error in PassA -> emits error event, preserves last-known-good generation 2
    ASSERT_TRUE(
        resolver.addVirtualFile(gp::StringView("/Engine/Shaders/PassA.hlsl"), gp::StringView("ERROR_TOKEN broken code"))
    );
    hotReload.notifyFileChanged(gp::StringView("/Engine/Shaders/PassA.hlsl"), 3'000'000'000ULL);
    EXPECT_EQ(hotReload.tick(3'200'000'000ULL), 1u);
    EXPECT_EQ(hotReload.getShaderGeneration(handleA), 2u);

    gp::Vector<ShaderHotReloadErrorEvent> errors{};
    hotReload.pollErrorEvents(errors);
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_EQ(errors[0u].handleId, handleA);
    EXPECT_EQ(errors[0u].preservedGeneration, 2u);
    EXPECT_TRUE(errors[0u].diagnostics.hasErrors());

    ShaderCompileResult lastGood{};
    ASSERT_TRUE(hotReload.getLastKnownGoodResult(handleA, lastGood));
    EXPECT_TRUE(lastGood.isValid());

    // 4. Fix syntax error in PassA -> recovery reload bumps generation to 3
    ASSERT_TRUE(resolver.addVirtualFile(
        gp::StringView("/Engine/Shaders/PassA.hlsl"), gp::StringView("#include \"Common.hlsli\"\n// passA v3 fixed!")
    ));
    hotReload.notifyFileChanged(gp::StringView("/Engine/Shaders/PassA.hlsl"), 4'000'000'000ULL);
    EXPECT_EQ(hotReload.tick(4'200'000'000ULL), 1u);
    EXPECT_EQ(hotReload.getShaderGeneration(handleA), 3u);

    hotReload.pollReloadEvents(reloadEvents);
    ASSERT_EQ(reloadEvents.size(), 1u);
    EXPECT_EQ(reloadEvents[0u].handleId, handleA);
    EXPECT_EQ(reloadEvents[0u].generation, 3u);

    EXPECT_TRUE(hotReload.unregisterTrackedShader(handleA));
    EXPECT_EQ(hotReload.getTrackedShaderCount(), 1u);
}

}   // namespace gp::shaderc::tests
