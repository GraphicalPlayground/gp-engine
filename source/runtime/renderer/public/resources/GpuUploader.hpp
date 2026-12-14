// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"        // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/VectorView.hpp"     // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "RDGBase.hpp"
#include "Renderer.hpp"
#include "resources/Buffer.hpp"
#include "resources/RenderResourceHandles.hpp"
#include "resources/TextureUploadDesc.hpp"
#include "sync/SyncEnums.hpp"

namespace gp::renderer
{

class GpuResourceManager;

/// @brief Monotonic ticket identifying one enqueued GPU upload (buffer or texture mip batch).
using UploadTicket = UInt64;

/// @brief Sentinel ticket returned when an upload request is rejected.
inline constexpr UploadTicket kInvalidUploadTicket = 0ull;

/// @brief Completion callback fired on `GpuUploader::advanceFrame()` when a ticket's upload frame retires.
/// @param[in] ticket Ticket that just retired.
/// @param[in] userData Opaque caller context pointer.
using UploadCompleteFn = void (*)(UploadTicket ticket, void* userData);

/// @brief One destination buffer slice inside a batched `GpuUploader::enqueueBufferBatch` call.
struct BufferUploadSlice
{
public:
    rhi::resource::Buffer* dstBuffer{ nullptr };
    UInt64 dstOffset{ 0u };
    gp::ConstVectorView<UInt8> bytes{};
    rhi::sync::ResourceAccess dstStateBefore{ rhi::sync::ResourceAccess::SRVGraphicsNonPixel };
    rhi::sync::ResourceAccess dstStateAfter{ rhi::sync::ResourceAccess::SRVGraphicsNonPixel };
};

/// @brief Configuration for `GpuUploader`.
struct GpuUploaderDesc
{
public:
    /// @brief Optional resource manager used to resolve texture handles and update `minResidentMip` on retirement.
    GpuResourceManager* resources{ nullptr };

    /// @brief Initial byte capacity of each per-frame staging buffer in the ring (`0` uses default 16 MiB, or
    ///        `budgetBytesOverride` when non-zero).
    UInt64 stagingCapacityPerFrameBytes{ 0u };

    /// @brief Optional per-frame upload budget override in bytes (`0` reads the `r.Upload.BudgetMB` cvar each frame).
    UInt64 budgetBytesOverride{ 0u };
};

/// @brief Budgeted asynchronous GPU uploader backed by a `rdg::kMaxFramesInFlight` staging ring.
/// @details Enqueues CPU-side buffer and texture-mip payloads, dispatches them across frames within the per-frame
///          byte budget (`r.Upload.BudgetMB` cvar or explicit override), always schedules texture mips tail-first
///          (`mipCount - 1` down to `0`), updates `GpuTexture::minResidentMip` as each mip's upload frame retires,
///          and marks each `UploadTicket` ready (invoking its completion callback in retirement order) once its final
///          upload frame retires after `rdg::kMaxFramesInFlight` frames.
/// @note Not thread-safe: owned and driven by the render thread. Needs an initialized RHI for its lifetime.
class GP_RENDERER_API GpuUploader final
{
private:
    /// @brief Kind of queued upload work item.
    enum class UploadKind : UInt8
    {
        Buffer = 0u,
        TextureMip
    };

    /// @brief One per-frame staging buffer slot in the `kMaxFramesInFlight` ring.
    struct StagingSlot
    {
        rhi::resource::BufferRef buffer{};
        UInt64 capacity{ 0u };
        UInt64 writeCursor{ 0u };
    };

    /// @brief One budgeted sub-upload waiting to be dispatched on `flushFrame()`.
    struct PendingUpload
    {
        UploadTicket ticket{ kInvalidUploadTicket };
        UploadKind kind{ UploadKind::Buffer };
        rhi::resource::Buffer* dstBuffer{ nullptr };
        UInt64 dstOffset{ 0u };
        rhi::sync::ResourceAccess dstStateBefore{ rhi::sync::ResourceAccess::SRVGraphicsNonPixel };
        rhi::sync::ResourceAccess dstStateAfter{ rhi::sync::ResourceAccess::SRVGraphicsNonPixel };
        TextureHandle textureHandle{};
        UInt32 mipIndex{ 0u };
        gp::Vector<UInt8> bytes{};
    };

    /// @brief One dispatched sub-upload awaiting GPU retirement after `rdg::kMaxFramesInFlight` frames.
    struct InFlightUpload
    {
        UploadTicket ticket{ kInvalidUploadTicket };
        UploadKind kind{ UploadKind::Buffer };
        TextureHandle textureHandle{};
        UInt32 mipIndex{ 0u };
        UInt64 retireFrame{ 0u };
    };

    /// @brief Per-ticket readiness and completion state.
    struct TicketState
    {
        UInt32 remainingSubUploads{ 0u };
        bool ready{ false };
        UploadCompleteFn onComplete{ nullptr };
        void* userData{ nullptr };
    };

public:
    /// @brief Constructs the uploader and allocates the `kMaxFramesInFlight` staging ring.
    /// @param[in] desc Uploader configuration.
    explicit GpuUploader(const GpuUploaderDesc& desc = GpuUploaderDesc{}) noexcept;

    /// @brief Destructor. Releases all staging ring buffers and queued payloads.
    ~GpuUploader() noexcept;

    GpuUploader(const GpuUploader&) = delete;
    GpuUploader& operator=(const GpuUploader&) = delete;
    GpuUploader(GpuUploader&&) = delete;
    GpuUploader& operator=(GpuUploader&&) = delete;

public:
    /// @brief Enqueues a raw byte-range upload into `dstBuffer` at `dstOffset`.
    /// @param[in] dstBuffer Destination GPU buffer (non-null).
    /// @param[in] dstOffset Byte offset inside `dstBuffer`.
    /// @param[in] bytes Source bytes to copy (copied internally so caller storage may be freed immediately).
    /// @param[in] dstStateBefore Current `ResourceAccess` state of `dstBuffer` before the copy.
    /// @param[in] dstStateAfter Desired `ResourceAccess` state of `dstBuffer` after the copy.
    /// @param[in] onComplete Optional callback invoked when the upload frame retires.
    /// @param[in] userData Opaque context pointer passed to `onComplete`.
    /// @return Monotonic `UploadTicket`, or `kInvalidUploadTicket` if `dstBuffer == nullptr` or `bytes.isEmpty()`.
    [[nodiscard]] UploadTicket enqueueBuffer(
        rhi::resource::Buffer* dstBuffer,
        UInt64 dstOffset,
        gp::ConstVectorView<UInt8> bytes,
        rhi::sync::ResourceAccess dstStateBefore = rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        rhi::sync::ResourceAccess dstStateAfter = rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        UploadCompleteFn onComplete = nullptr,
        void* userData = nullptr
    ) noexcept;

    /// @brief Enqueues multiple buffer slices under one `UploadTicket` that retires once the last slice retires.
    /// @param[in] slices Non-empty buffer upload slices (empty slices are skipped).
    /// @param[in] onComplete Optional callback invoked when the final slice's upload frame retires.
    /// @param[in] userData Opaque context pointer passed to `onComplete`.
    /// @return Monotonic `UploadTicket`, or `kInvalidUploadTicket` if no valid non-empty slices exist.
    [[nodiscard]] UploadTicket enqueueBufferBatch(
        gp::ConstVectorView<BufferUploadSlice> slices, UploadCompleteFn onComplete = nullptr, void* userData = nullptr
    ) noexcept;

    /// @brief Enqueues a single texture mip upload for `textureHandle`.
    /// @param[in] textureHandle Live texture handle in `GpuResourceManager`.
    /// @param[in] mipIndex Target mip index (`< layout.mipCount`).
    /// @param[in] bytes Tightly packed mip bytes matching `computeMipByteSize(layout, mipIndex)`.
    /// @param[in] onComplete Optional callback invoked when this mip's upload frame retires.
    /// @param[in] userData Opaque context pointer passed to `onComplete`.
    /// @return Monotonic `UploadTicket`, or `kInvalidUploadTicket` if invalid or mismatched size.
    [[nodiscard]] UploadTicket enqueueTextureMip(
        TextureHandle textureHandle,
        UInt32 mipIndex,
        gp::ConstVectorView<UInt8> bytes,
        UploadCompleteFn onComplete = nullptr,
        void* userData = nullptr
    ) noexcept;

    /// @brief Enqueues all non-empty mips in `desc` tail-first (`mipCount - 1` down to `0`).
    /// @details Each mip is budgeted independently so large textures stream smoothly across multiple frames.
    ///          `GpuTexture::minResidentMip` updates as each mip's upload frame retires, and the returned ticket
    ///          becomes ready once the finest enqueued mip retires.
    /// @param[in] textureHandle Live texture handle in `GpuResourceManager`.
    /// @param[in] desc Texture layout and per-mip byte views.
    /// @param[in] onComplete Optional callback invoked when the last (finest) mip retires.
    /// @param[in] userData Opaque context pointer passed to `onComplete`.
    /// @return Monotonic `UploadTicket`, or `kInvalidUploadTicket` if invalid or no non-empty mips are present.
    [[nodiscard]] UploadTicket enqueueTextureMips(
        TextureHandle textureHandle,
        const TextureUploadDesc& desc,
        UploadCompleteFn onComplete = nullptr,
        void* userData = nullptr
    ) noexcept;

    /// @brief Dispatches queued uploads for the current frame up to `getEffectiveBudgetBytes()`.
    /// @details Always allows at least one pending item to proceed when nothing has been uploaded yet this frame
    ///          so oversized mips or buffers cannot starve. Records copies into the current staging ring slot and
    ///          tags each dispatched upload to retire at `m_frameIndex + rdg::kMaxFramesInFlight`.
    /// @return Total payload bytes dispatched during this frame.
    UInt64 flushFrame() noexcept;

    /// @brief Advances the uploader frame counter, retires uploads whose frame has completed, updates
    ///        `minResidentMip`, fires completion callbacks in FIFO retirement order, and resets the retired ring slot.
    /// @return Number of `UploadTicket`s that became ready during this call.
    UInt32 advanceFrame() noexcept;

    /// @brief Checks whether all sub-uploads belonging to `ticket` have retired on the GPU.
    /// @param[in] ticket Ticket returned by an `enqueue*` call.
    /// @return True if retired and ready, false if still pending, in flight, or unknown.
    [[nodiscard]] bool isReady(UploadTicket ticket) const noexcept;

    /// @brief Returns the number of sub-uploads still queued waiting for future frames' budgets.
    /// @return Pending sub-upload count.
    [[nodiscard]] UInt32 getPendingUploadCount() const noexcept;

    /// @brief Returns the number of sub-uploads already dispatched to the GPU and awaiting retirement.
    /// @return In-flight sub-upload count.
    [[nodiscard]] UInt32 getInFlightUploadCount() const noexcept;

    /// @brief Returns the active per-frame upload budget in bytes (from `budgetBytesOverride` or `r.Upload.BudgetMB`).
    /// @return Effective budget in bytes.
    [[nodiscard]] UInt64 getEffectiveBudgetBytes() const noexcept;

    /// @brief Sets or clears the per-frame byte budget override (`0` restores reading `r.Upload.BudgetMB`).
    /// @param[in] budgetBytes Explicit budget in bytes, or `0` to use the cvar.
    void setBudgetBytesOverride(UInt64 budgetBytes) noexcept;

    /// @brief Returns the current monotonically increasing frame index tracked by the uploader.
    /// @return Frame index.
    [[nodiscard]] UInt64 getFrameIndex() const noexcept;

private:
    /// @brief Ensures staging ring slot `slotIndex` has at least `requiredBytes` capacity.
    /// @param[in] slotIndex Ring slot in `[0, rdg::kMaxFramesInFlight - 1]`.
    /// @param[in] requiredBytes Minimum required staging buffer size.
    /// @return True if the slot buffer is valid and large enough, false on RHI allocation failure.
    [[nodiscard]] bool ensureStagingSlotCapacity(UInt32 slotIndex, UInt64 requiredBytes) noexcept;

    /// @brief Dispatches one buffer upload through staging ring slot `slotIndex`.
    /// @param[in] slotIndex Active ring slot.
    /// @param[in] upload Pending buffer upload item.
    /// @return True if recorded successfully.
    [[nodiscard]] bool dispatchBufferUpload(UInt32 slotIndex, const PendingUpload& upload) noexcept;

    /// @brief Dispatches one texture mip upload, every layer or slice, via `recordTextureMipUpload`.
    /// @param[in] upload Pending texture mip upload item.
    /// @return True if recorded successfully.
    [[nodiscard]] bool dispatchTextureMipUpload(const PendingUpload& upload) noexcept;

private:
    GpuResourceManager* m_resources{ nullptr };
    StagingSlot m_ring[rdg::kMaxFramesInFlight]{};
    gp::Vector<PendingUpload> m_pendingUploads{};
    gp::Vector<InFlightUpload> m_inFlightUploads{};
    gp::Map<UploadTicket, TicketState> m_tickets{};
    UInt64 m_budgetBytesOverride{ 0u };
    UInt64 m_frameIndex{ 0u };
    UploadTicket m_nextTicket{ 1ull };
};

}   // namespace gp::renderer
