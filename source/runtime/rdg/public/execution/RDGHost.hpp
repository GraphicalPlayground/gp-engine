// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBuilder.hpp"
#include "commands/CommandForward.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "debug/RDGGraphSnapshot.hpp"
#include "hotreload/IShaderReloadBridge.hpp"
#include "hotreload/RDGPassRegistry.hpp"
#include "memory/allocators/PagedLinearAllocator.hpp"
#include "memory/allocators/PagePool.hpp"
#include "modules/ModuleForward.hpp"
#include "presentation/Viewport.hpp"
#include "RDGBase.hpp"
#include "resources/RDGResourcePool.hpp"
#include "resources/Texture.hpp"   // IWYU pragma: keep
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "sync/GPUFence.hpp"   // IWYU pragma: keep
#include "sync/RenderQuery.hpp"
#include "threading/jobs/JobSystemForward.hpp"

namespace gp::rdg
{

/// @brief Creation parameters of an `RDGHost`.
struct RDGHostDesc
{
    /// @brief Native window the swapchain presents to (`nullptr` is accepted by headless backends).
    void* windowHandle{ nullptr };

    /// @brief Initial backbuffer width in pixels.
    gp::UInt32 width{ 1u };

    /// @brief Initial backbuffer height in pixels.
    gp::UInt32 height{ 1u };

    /// @brief True to start in fullscreen mode.
    bool isFullscreen{ false };

    /// @brief False runs headless: no viewport, no backbuffer import, no present.
    bool createViewport{ true };

    /// @brief Preferred backbuffer format (`Unknown` lets the backend choose).
    rhi::PixelFormat backBufferFormat{ rhi::PixelFormat::Unknown };

    /// @brief Pages in the `PagePool` shared by the frame arenas (`64 KiB` each); arenas spill to the heap past it.
    gp::UInt32 arenaPageCount{ 256u };
};

/// @brief Persistent owner of everything a frame of RDG needs outside the graph itself.
/// @details Owns the presentation viewport, the cross-frame `RDGResourcePool`, the `RDGBuilder`, and
///          `kMaxFramesInFlight` paged frame arenas sharing one `PagePool`. A frame is:
///
///          1. `beginFrame()`: RHI `beginFrame` + `beginDrawingViewport`, reset arena `frameIndex % 3`, open the graph,
///             import the swapchain backbuffer (`Present` in and out).
///          2. The caller adds passes to the returned builder.
///          3. `endFrame()`: compile, execute (parallel when given a job system), `endDrawingViewport` (present), RHI
///             `endFrame`, then close the graph and the pool's frame.
///
///          The arena a frame used is reset three frames later, never sooner, so nothing built in frame `N` can be
///          overwritten while frame `N + 1` or `N + 2` is still being recorded or replayed.
///
///          `endFrame()` also paces the CPU against the GPU: while frame `N` is recorded, the GPU has finished every
///          frame up to `N - kMaxFramesInFlight`. Everything retired "`kMaxFramesInFlight` frames later" relies on it.
/// @note Render-thread only; not thread-safe.
class GP_RDG_API RDGHost final
{
public:
    /// @brief Page size of the arena `PagePool`.
    static constexpr gp::USize kArenaPageSize = 64u * 1024u;

    RDGHost() noexcept = default;

    /// @brief Calls `shutdown()`.
    ~RDGHost() noexcept;

    RDGHost(const RDGHost&) = delete;
    RDGHost& operator=(const RDGHost&) = delete;

    /// @brief Creates the page pool, arenas and (optionally) the viewport.
    /// @param[in] desc Creation parameters.
    /// @return True on success; false if already initialized, no RHI is active, or the viewport failed.
    [[nodiscard]] bool initialize(const RDGHostDesc& desc) noexcept;

    /// @brief Waits for the GPU, then releases the graph, pooled resources, viewport and arena pages. Idempotent.
    void shutdown() noexcept;

    /// @brief Returns true between `initialize()` and `shutdown()`.
    /// @return Initialization state.
    [[nodiscard]] bool isInitialized() const noexcept
    {
        return m_isInitialized;
    }

    /// @brief Opens a frame and returns the builder with an active graph.
    /// @note Must be paired with `endFrame()`.
    /// @return Builder to add passes to.
    [[nodiscard]] RDGBuilder& beginFrame() noexcept;

    /// @brief Compiles, executes and submits the frame's graph, presents, and closes the frame.
    /// @param[in] jobSystem Job system for parallel recording (`nullptr`: serial).
    /// @param[in] present True to present the backbuffer.
    /// @param[in] lockToVsync True to present on vertical blank.
    /// @return True if the graph executed or was empty; false if compile failed. The frame is closed either way.
    bool endFrame(gp::thread::JobSystem* jobSystem, bool present = true, bool lockToVsync = false) noexcept;

    /// @brief Runs one whole frame: `beginFrame()`, `build`, `endFrame()`.
    /// @details Integration point for `Application::onBuildRenderGraph()` (called from the render thread with
    ///          `&frameContext.jobSystem`), keeping `rdg` independent of the application module.
    /// @param[in] jobSystem Job system for parallel recording (`nullptr`: serial).
    /// @param[in] build Callback adding the frame's passes.
    /// @param[in] userData Opaque pointer forwarded to `build`.
    /// @param[in] present True to present the backbuffer.
    /// @param[in] lockToVsync True to present on vertical blank.
    /// @return Result of `endFrame()`.
    bool renderFrame(
        gp::thread::JobSystem* jobSystem,
        RDGBuildFunction build,
        void* userData,
        bool present = true,
        bool lockToVsync = false
    ) noexcept;

    /// @brief Installs the shader hot-reload source drained by `tickHotReload()` (`nullptr` disables it).
    /// @param[in] bridge Bridge outliving its installation; not owned.
    void setShaderReloadBridge(IShaderReloadBridge* bridge) noexcept
    {
        m_shaderReloadBridge = bridge;
    }

    /// @brief Drains the shader reload bridge and hot-swaps the recompiled shaders; call before `beginFrame()`.
    /// @details Each event replaces its registry entry, bumping the shader generation so dependent pipelines rebuild
    ///          on their next resolve. Errors, and events whose shader cannot be created, are logged and leave the
    ///          last-known-good shader active.
    /// @param[in] timestampNs Monotonic time in nanoseconds forwarded to the bridge.
    /// @return Number of shaders swapped.
    gp::UInt32 tickHotReload(gp::UInt64 timestampNs) noexcept;

    /// @brief Returns the stable feature identity of a module name (FNV-1a of its canonical name).
    /// @param[in] moduleName Module name in any spelling `ModuleManager` accepts.
    /// @return Feature identity.
    [[nodiscard]] static RDGFeatureId makeFeatureId(gp::StringView moduleName) noexcept;

    /// @brief Loads a render feature module and lets it register its passes.
    /// @details Settings saved by an earlier `removeFeatureModule()` with the same version are restored.
    /// @param[in,out] moduleManager Manager owning the module.
    /// @param[in] moduleName Module name.
    /// @return Feature module, or `nullptr` if loading failed or the module is not an `IRenderFeatureModule`.
    IRenderFeatureModule*
        addFeatureModule(gp::modules::ModuleManager& moduleManager, gp::StringView moduleName) noexcept;

    /// @brief Saves a feature's settings and removes its passes; the module itself stays loaded.
    /// @param[in,out] moduleManager Manager owning the module.
    /// @param[in] moduleName Module name.
    /// @return True if a loaded feature module was removed.
    bool removeFeatureModule(gp::modules::ModuleManager& moduleManager, gp::StringView moduleName) noexcept;

    /// @brief Hot-reloads a render feature module between frames.
    /// @details Quiesce protocol:
    ///          1. Runs between frames only, so no graph (and no parallel recording job) is in flight.
    ///          2. Waits for the GPU, so no command still references code or data of the outgoing module.
    ///          3. Saves the feature's POD settings, calls `unregisterPasses()`, and drops its pass callbacks.
    ///          4. `ModuleManager::reloadModule()` swaps the module.
    ///          5. The new instance registers its passes and gets the settings back (same version only).
    ///
    ///          Persistent state (pools, extracted resources, shader and pipeline tables) lives in this host and is
    ///          untouched. If the reload fails, the feature simply has no passes until it is added again.
    /// @param[in,out] moduleManager Manager owning the module.
    /// @param[in] moduleName Module name.
    /// @return New feature module, or `nullptr` if the module was not a loaded feature or the reload failed.
    IRenderFeatureModule*
        reloadFeatureModule(gp::modules::ModuleManager& moduleManager, gp::StringView moduleName) noexcept;

    /// @brief Returns the registry of per-frame feature callbacks, run by `beginFrame()` after the backbuffer import.
    /// @return Pass registry.
    [[nodiscard]] RDGPassRegistry& getPassRegistry() noexcept
    {
        return m_passRegistry;
    }

    /// @brief Resizes the swapchain; call between frames.
    /// @param[in] width New width in pixels.
    /// @param[in] height New height in pixels.
    /// @param[in] isFullscreen True for fullscreen mode.
    void resizeViewport(gp::UInt32 width, gp::UInt32 height, bool isFullscreen) noexcept;

    /// @brief Returns the imported backbuffer of the open frame (invalid outside a frame or headless).
    /// @return Graph handle of the backbuffer.
    [[nodiscard]] RDGTextureHandle getBackBuffer() const noexcept
    {
        return m_backBufferHandle;
    }

    /// @brief Returns the presentation viewport (`nullptr` headless).
    /// @return Viewport pointer.
    [[nodiscard]] rhi::presentation::Viewport* getViewport() const noexcept;

    /// @brief Returns the cross-frame resource pool.
    /// @return Resource pool.
    [[nodiscard]] RDGResourcePool& getResourcePool() noexcept
    {
        return m_resourcePool;
    }

    /// @brief Returns the persistent shader registry (handles survive feature-module reloads).
    /// @return Shader registry.
    [[nodiscard]] RuntimeShaderRegistry& getShaderRegistry() noexcept
    {
        return m_shaderRegistry;
    }

    /// @brief Returns the persistent pipeline cache built from `getShaderRegistry()` shaders.
    /// @return Pipeline cache.
    [[nodiscard]] RuntimePSOCache& getPSOCache() noexcept
    {
        return m_psoCache;
    }

    /// @brief Returns the index of the open frame, or of the next one between frames.
    /// @return Monotonic frame index.
    [[nodiscard]] gp::UInt64 getFrameIndex() const noexcept
    {
        return m_frameIndex;
    }

    /// @brief Turns the per-frame copy of the compiled graph on or off (off by default: it costs a walk of the graph).
    /// @details While on, and when the RHI supports timestamp queries, each live pass is also timed on the GPU and
    ///          the snapshot carries the durations (`RDGSnapshotPass::gpuMilliseconds`).
    /// @param[in] isEnabled True to capture every successfully compiled frame into `getGraphSnapshot()`.
    void setGraphSnapshotEnabled(const bool isEnabled) noexcept
    {
        m_isGraphSnapshotEnabled = isEnabled;
    }

    /// @brief Returns the last captured graph (empty until a frame compiles with capture enabled).
    /// @return Snapshot of the most recent captured frame.
    [[nodiscard]] const RDGGraphSnapshot& getGraphSnapshot() const noexcept
    {
        return m_graphSnapshot;
    }

    /// @brief Returns frame arena `slot` (`frameIndex % kMaxFramesInFlight`).
    /// @param[in] slot Arena slot in `[0, kMaxFramesInFlight)`.
    /// @return Frame arena.
    [[nodiscard]] const gp::memory::PagedLinearAllocator& getFrameArena(gp::UInt32 slot) const noexcept;

    /// @brief Returns the pages the arenas currently lease from the page pool.
    /// @return Leased page count (zero after `shutdown()`).
    [[nodiscard]] gp::UInt32 getLeasedArenaPageCount() const noexcept;

private:
    /// @brief Frame fences: one more than the frames in flight, so a fence is never reset while the RHI thread may
    /// still
    ///        be waiting on it.
    static constexpr gp::UInt32 kFrameFenceCount = kMaxFramesInFlight + 1u;

    /// @brief Signals the open frame's fence behind all of its GPU work; call before the RHI frame ends.
    /// @param[in,out] cmdList Immediate command list.
    void signalFrameFence(rhi::command::CommandListImmediate& cmdList) noexcept;

    /// @brief Makes the RHI thread wait for the previous frame's fence before it translates the next frame.
    /// @details Call after the open frame was submitted: the GPU then still has that frame to run during the wait. The
    ///          render thread is held one frame ahead of the RHI thread, which gives the pacing documented on the
    ///          class.
    /// @param[in,out] cmdList Immediate command list.
    void waitForPreviousFrameFence(rhi::command::CommandListImmediate& cmdList) noexcept;

    /// @brief Timestamp queries of one frame's live passes, waiting for the GPU to finish that frame.
    struct PassTimingFrame
    {
        /// @brief Owned queries, two per live pass (before, after); grows to the largest graph seen.
        gp::Vector<rhi::sync::RenderQueryRef> queries{};

        /// @brief Raw view of `queries` handed to `RDGBuilder::setPassTimestampQueries()`.
        gp::Vector<rhi::sync::RenderQuery*> queryPointers{};

        /// @brief Live pass names in execution order.
        gp::Vector<gp::Name> passNames{};

        /// @brief True from submission until the results were read.
        bool isPending{ false };
    };

    /// @brief Reads every finished frame's timestamps, then arms this frame's queries on the builder.
    /// @details Runs after compile and snapshot capture. Frames are read oldest first without waiting, so the GPU
    ///          is never stalled; a frame still in flight keeps its queries and the current frame goes untimed.
    /// @return The frame slot whose queries were armed, or `nullptr` when this frame is not timed.
    [[nodiscard]] PassTimingFrame* armPassTimings() noexcept;

    /// @brief Settings blob kept for a feature across its reload.
    struct FeatureSettings
    {
        RDGFeatureId feature{ 0ULL };
        gp::UInt32 version{ 0u };
        gp::Vector<gp::UInt8> bytes{};
    };

    /// @brief Saves `module`'s settings, lets it release its objects, and removes its callbacks.
    /// @param[in,out] module Outgoing feature module.
    /// @param[in] feature Feature identity.
    void detachFeature(IRenderFeatureModule& module, RDGFeatureId feature) noexcept;

    /// @brief Lets `module` register its callbacks and restores its saved settings when the version matches.
    /// @param[in,out] module Incoming feature module.
    /// @param[in] feature Feature identity.
    void attachFeature(IRenderFeatureModule& module, RDGFeatureId feature) noexcept;

    gp::memory::PagePool m_pagePool{};
    gp::memory::PagedLinearAllocator m_frameArenas[kMaxFramesInFlight]{};
    RDGResourcePool m_resourcePool{};
    RuntimeShaderRegistry m_shaderRegistry{};
    RuntimePSOCache m_psoCache{ m_shaderRegistry };
    IShaderReloadBridge* m_shaderReloadBridge{ nullptr };
    gp::Vector<ShaderReloadEvent> m_reloadEvents{};
    gp::Vector<ShaderReloadError> m_reloadErrors{};
    RDGPassRegistry m_passRegistry{};
    gp::Vector<FeatureSettings> m_featureSettings{};
    RDGBuilder m_builder{};
    rhi::presentation::ViewportRef m_viewport{};
    rhi::resource::TextureRef m_backBuffer{};
    RDGTextureHandle m_backBufferHandle{};
    RDGGraphSnapshot m_graphSnapshot{};
    PassTimingFrame m_passTimingFrames[kMaxFramesInFlight]{};
    gp::Vector<RDGPassTiming> m_passTimings{};
    rhi::sync::GPUFenceRef m_frameFences[kFrameFenceCount]{};
    gp::Float32 m_gpuFrameSpanMs{ -1.0f };
    gp::UInt64 m_frameIndex{ 0ULL };
    bool m_isGraphSnapshotEnabled{ false };
    bool m_isInitialized{ false };
    bool m_isInFrame{ false };
};

}   // namespace gp::rdg
