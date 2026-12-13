// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GpuUploader.hpp"
#include "../support/RendererTestRHI.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "RDGBase.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/GpuResourceManager.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

struct RetireLog
{
    gp::Vector<UploadTicket> retiredTickets{};

    static void onComplete(const UploadTicket ticket, void* const userData) noexcept
    {
        RetireLog* const log = static_cast<RetireLog*>(userData);
        log->retiredTickets.pushBack(ticket);
    }
};

[[nodiscard]] GeometryPoolDesc makeSmallPoolDesc() noexcept
{
    GeometryPoolDesc desc{};
    const UInt32 capacities[kGeometryArenaCount]{ 64u, 64u, 64u, 0u, 0u, 0u, 128u, 128u, 8u, 0u, 64u, 64u };
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
    {
        desc.capacities[i] = capacities[i];
    }
    desc.maxAllocations = 16u;
    return desc;
}

}   // namespace

TEST(GpuUploaderTest, BudgetSplitsBufferUploadsAcrossFrames)
{
    ValidationRHIScope rhi{};
    ASSERT_TRUE(rhi.initialize(rhi::kNullRHIModuleName));

    rhi::resource::BufferRef dstBuffer = rhi::command::getImmediateCommandList().createBuffer(
        rhi::resource::BufferCreateDesc::createByteAddress("TestDstBuffer", 4096u, 4u)
            .addUsage(rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::Static)
            .setInitialState(rhi::sync::ResourceAccess::SRVGraphicsNonPixel)
    );
    ASSERT_TRUE(dstBuffer.isValid());

    GpuUploaderDesc desc{};
    desc.budgetBytesOverride = 256u;
    desc.stagingCapacityPerFrameBytes = 1024u;
    GpuUploader uploader(desc);

    gp::Vector<UInt8> chunk200{};
    chunk200.resize(200u, 0xABu);
    gp::Vector<UInt8> chunk512{};
    chunk512.resize(512u, 0xCDu);

    const UploadTicket t1 = uploader.enqueueBuffer(dstBuffer.get(), 0u, chunk200);
    const UploadTicket t2 = uploader.enqueueBuffer(dstBuffer.get(), 200u, chunk200);
    const UploadTicket t3 = uploader.enqueueBuffer(dstBuffer.get(), 400u, chunk512);
    ASSERT_NE(t1, kInvalidUploadTicket);
    ASSERT_NE(t2, kInvalidUploadTicket);
    ASSERT_NE(t3, kInvalidUploadTicket);
    EXPECT_EQ(uploader.getPendingUploadCount(), 3u);

    // Frame 0: t1 fits (200 <= 256); t2 would exceed 256 -> deferred.
    EXPECT_EQ(uploader.flushFrame(), 200u);
    EXPECT_EQ(uploader.getPendingUploadCount(), 2u);
    EXPECT_EQ(uploader.getInFlightUploadCount(), 1u);
    EXPECT_FALSE(uploader.isReady(t1));
    EXPECT_EQ(uploader.advanceFrame(), 0u);

    // Frame 1: t2 fits (200 <= 256); t3 deferred.
    EXPECT_EQ(uploader.flushFrame(), 200u);
    EXPECT_EQ(uploader.getPendingUploadCount(), 1u);
    EXPECT_EQ(uploader.advanceFrame(), 0u);

    // Frame 2: t3 exceeds 256 B budget, but is first item of frame -> allowed (no starvation).
    EXPECT_EQ(uploader.flushFrame(), 512u);
    EXPECT_EQ(uploader.getPendingUploadCount(), 0u);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(GpuUploaderTest, MultiFrameTextureStreamsMipTailFirstAndUpdatesMinResidentMip)
{
    ValidationRHIScope rhi{};
    ASSERT_TRUE(rhi.initialize(rhi::kNullRHIModuleName));
    GpuResourceManager resources(makeSmallPoolDesc());

    // 8x8 RGBA8 has 4 mips: mip 0 = 256 B, mip 1 = 64 B, mip 2 = 16 B, mip 3 = 4 B.
    TextureUploadDesc createDesc{};
    createDesc.debugName = "StreamedTex";
    createDesc.layout.width = 8u;
    createDesc.layout.height = 8u;
    createDesc.layout.mipCount = 4u;
    createDesc.layout.format = math::PixelFormat::R8G8B8A8_UNorm;
    createDesc.layout.usage = rendercore::TextureUsage::BaseColor;

    gp::ConstVectorView<UInt8> emptyMips[4]{};
    createDesc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(emptyMips, 4u);

    const TextureHandle texHandle = resources.createTexture(createDesc);
    ASSERT_TRUE(texHandle.isValid());
    EXPECT_EQ(resources.getTextureMinResidentMip(texHandle), kInvalidMipIndex);

    gp::Vector<UInt8> mip0{};
    gp::Vector<UInt8> mip1{};
    gp::Vector<UInt8> mip2{};
    gp::Vector<UInt8> mip3{};
    mip0.resize(256u, 0x10u);
    mip1.resize(64u, 0x20u);
    mip2.resize(16u, 0x30u);
    mip3.resize(4u, 0x40u);

    gp::ConstVectorView<UInt8> filledMips[4]{ gp::ConstVectorView<UInt8>(mip0.data(), mip0.size()),
                                              gp::ConstVectorView<UInt8>(mip1.data(), mip1.size()),
                                              gp::ConstVectorView<UInt8>(mip2.data(), mip2.size()),
                                              gp::ConstVectorView<UInt8>(mip3.data(), mip3.size()) };
    TextureUploadDesc streamDesc = createDesc;
    streamDesc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(filledMips, 4u);

    GpuUploaderDesc uploaderDesc{};
    uploaderDesc.resources = &resources;
    uploaderDesc.budgetBytesOverride = 32u;
    uploaderDesc.stagingCapacityPerFrameBytes = 512u;
    GpuUploader uploader(uploaderDesc);

    RetireLog retireLog{};
    const UploadTicket ticket = uploader.enqueueTextureMips(texHandle, streamDesc, &RetireLog::onComplete, &retireLog);
    ASSERT_NE(ticket, kInvalidUploadTicket);
    EXPECT_EQ(uploader.getPendingUploadCount(), 4u);

    // Frame 0: mip 3 (4 B) + mip 2 (16 B) = 20 B <= 32 B. Mip 1 (64 B) deferred.
    EXPECT_EQ(uploader.flushFrame(), 20u);
    EXPECT_EQ(uploader.getPendingUploadCount(), 2u);
    EXPECT_EQ(resources.getTextureMinResidentMip(texHandle), kInvalidMipIndex);
    EXPECT_EQ(uploader.advanceFrame(), 0u);   // frameIndex = 1

    // Frame 1: mip 1 (64 B) dispatched as first item of frame. Mip 0 deferred.
    EXPECT_EQ(uploader.flushFrame(), 64u);
    EXPECT_EQ(uploader.getPendingUploadCount(), 1u);
    EXPECT_EQ(resources.getTextureMinResidentMip(texHandle), kInvalidMipIndex);
    EXPECT_EQ(uploader.advanceFrame(), 0u);   // frameIndex = 2

    // Frame 2: mip 0 (256 B) dispatched as first item of frame.
    EXPECT_EQ(uploader.flushFrame(), 256u);
    EXPECT_EQ(uploader.getPendingUploadCount(), 0u);

    // Advance to frameIndex == kMaxFramesInFlight (3): frame 0 retires -> mips 3 and 2 resident!
    static_assert(rdg::kMaxFramesInFlight == 3u, "Update frame assertions if kMaxFramesInFlight changes.");
    EXPECT_EQ(uploader.advanceFrame(), 0u);   // frameIndex = 3
    EXPECT_EQ(resources.getTextureMinResidentMip(texHandle), 2u);
    EXPECT_FALSE(uploader.isReady(ticket));

    // frameIndex = 4: frame 1 retires -> mip 1 resident!
    EXPECT_EQ(uploader.advanceFrame(), 0u);
    EXPECT_EQ(resources.getTextureMinResidentMip(texHandle), 1u);
    EXPECT_FALSE(uploader.isReady(ticket));

    // frameIndex = 5: frame 2 retires -> mip 0 resident, whole texture ticket ready!
    EXPECT_EQ(uploader.advanceFrame(), 1u);
    EXPECT_EQ(resources.getTextureMinResidentMip(texHandle), 0u);
    EXPECT_TRUE(uploader.isReady(ticket));
    ASSERT_EQ(retireLog.retiredTickets.size(), 1u);
    EXPECT_EQ(retireLog.retiredTickets[0u], ticket);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(GpuUploaderTest, PopulateTextureStreamsEveryFaceOfACube)
{
    ValidationRHIScope rhi{};
    ASSERT_TRUE(rhi.initialize(rhi::kNullRHIModuleName));
    {
        GpuResourceManager resources(makeSmallPoolDesc());

        // 4x4 RGBA8 cube with 3 mips: 6 faces of 64 B, 16 B and 4 B.
        TextureUploadDesc desc{};
        desc.debugName = "StreamedCube";
        desc.layout.dimension = rendercore::TextureDimension::TextureCube;
        desc.layout.width = 4u;
        desc.layout.height = 4u;
        desc.layout.depthOrArraySize = 6u;
        desc.layout.mipCount = 3u;
        desc.layout.format = math::PixelFormat::R8G8B8A8_UNorm;
        desc.layout.usage = rendercore::TextureUsage::HDR;

        gp::Vector<UInt8> mip0{};
        gp::Vector<UInt8> mip1{};
        gp::Vector<UInt8> mip2{};
        mip0.resize(6u * 64u, 0x10u);
        mip1.resize(6u * 16u, 0x20u);
        mip2.resize(6u * 4u, 0x30u);
        const gp::ConstVectorView<UInt8> mips[3]{ gp::ConstVectorView<UInt8>(mip0.data(), mip0.size()),
                                                  gp::ConstVectorView<UInt8>(mip1.data(), mip1.size()),
                                                  gp::ConstVectorView<UInt8>(mip2.data(), mip2.size()) };
        desc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(mips, 3u);

        GpuUploaderDesc uploaderDesc{};
        uploaderDesc.resources = &resources;
        uploaderDesc.budgetBytesOverride = 1024u;
        uploaderDesc.stagingCapacityPerFrameBytes = 1024u;
        GpuUploader uploader(uploaderDesc);

        const TextureHandle handle = resources.createPlaceholderTexture();
        const UploadTicket ticket = resources.populateTexture(handle, desc, uploader);
        ASSERT_NE(ticket, kInvalidUploadTicket);
        const GpuTexture* const record = resources.getTextureRecord(handle);
        ASSERT_NE(record, nullptr);
        EXPECT_EQ(record->texture->getDesc().dimension, rhi::resource::TextureDimension::TextureCube);

        EXPECT_EQ(uploader.flushFrame(), 6u * (64u + 16u + 4u));   // Every face of every mip in one frame.
        for (UInt32 frame = 0u; frame < rdg::kMaxFramesInFlight; ++frame)
        {
            static_cast<void>(uploader.advanceFrame());
        }
        EXPECT_TRUE(uploader.isReady(ticket));
        EXPECT_EQ(resources.getTextureMinResidentMip(handle), 0u);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(GpuUploaderTest, TicketsRetireInStrictUploadFrameOrder)
{
    ValidationRHIScope rhi{};
    ASSERT_TRUE(rhi.initialize(rhi::kNullRHIModuleName));

    rhi::resource::BufferRef dstBuffer = rhi::command::getImmediateCommandList().createBuffer(
        rhi::resource::BufferCreateDesc::createByteAddress("RetireOrderDst", 1024u, 4u)
            .addUsage(rhi::resource::BufferUsageFlags::ShaderResource | rhi::resource::BufferUsageFlags::Static)
            .setInitialState(rhi::sync::ResourceAccess::SRVGraphicsNonPixel)
    );
    ASSERT_TRUE(dstBuffer.isValid());

    GpuUploaderDesc desc{};
    desc.budgetBytesOverride = 64u;
    desc.stagingCapacityPerFrameBytes = 256u;
    GpuUploader uploader(desc);

    RetireLog log{};
    gp::Vector<UInt8> payload{};
    payload.resize(48u, 0x55u);

    const UploadTicket t1 = uploader.enqueueBuffer(
        dstBuffer.get(),
        0u,
        payload,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        &RetireLog::onComplete,
        &log
    );
    const UploadTicket t2 = uploader.enqueueBuffer(
        dstBuffer.get(),
        64u,
        payload,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        &RetireLog::onComplete,
        &log
    );
    const UploadTicket t3 = uploader.enqueueBuffer(
        dstBuffer.get(),
        128u,
        payload,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        rhi::sync::ResourceAccess::SRVGraphicsNonPixel,
        &RetireLog::onComplete,
        &log
    );

    // Dispatch one ticket per frame across frames 0, 1, 2.
    EXPECT_EQ(uploader.flushFrame(), 48u);    // frame 0 -> t1 retires at frame 3
    EXPECT_EQ(uploader.advanceFrame(), 0u);   // frameIndex = 1
    EXPECT_EQ(uploader.flushFrame(), 48u);    // frame 1 -> t2 retires at frame 4
    EXPECT_EQ(uploader.advanceFrame(), 0u);   // frameIndex = 2
    EXPECT_EQ(uploader.flushFrame(), 48u);    // frame 2 -> t3 retires at frame 5

    EXPECT_FALSE(uploader.isReady(t1));
    EXPECT_FALSE(uploader.isReady(t2));
    EXPECT_FALSE(uploader.isReady(t3));

    EXPECT_EQ(uploader.advanceFrame(), 1u);   // frameIndex = 3 -> t1 retires
    EXPECT_TRUE(uploader.isReady(t1));
    EXPECT_FALSE(uploader.isReady(t2));
    EXPECT_FALSE(uploader.isReady(t3));

    EXPECT_EQ(uploader.advanceFrame(), 1u);   // frameIndex = 4 -> t2 retires
    EXPECT_TRUE(uploader.isReady(t2));
    EXPECT_FALSE(uploader.isReady(t3));

    EXPECT_EQ(uploader.advanceFrame(), 1u);   // frameIndex = 5 -> t3 retires
    EXPECT_TRUE(uploader.isReady(t3));

    ASSERT_EQ(log.retiredTickets.size(), 3u);
    EXPECT_EQ(log.retiredTickets[0u], t1);
    EXPECT_EQ(log.retiredTickets[1u], t2);
    EXPECT_EQ(log.retiredTickets[2u], t3);
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST(GpuUploaderTest, DefaultBudgetReadsCvarAndSupportsOverride)
{
    ValidationRHIScope rhi{};
    ASSERT_TRUE(rhi.initialize(rhi::kNullRHIModuleName));
    GpuUploaderDesc desc{};
    desc.stagingCapacityPerFrameBytes = 4096u;
    GpuUploader uploader(desc);

    EXPECT_EQ(uploader.getEffectiveBudgetBytes(), 16ull * 1024ull * 1024ull);

    setConsoleVariable("r.Upload.BudgetMB", "4");
    EXPECT_EQ(uploader.getEffectiveBudgetBytes(), 4ull * 1024ull * 1024ull);
    setConsoleVariable("r.Upload.BudgetMB", "16");

    uploader.setBudgetBytesOverride(512u);
    EXPECT_EQ(uploader.getEffectiveBudgetBytes(), 512u);

    uploader.setBudgetBytesOverride(0u);
    EXPECT_EQ(uploader.getEffectiveBudgetBytes(), 16ull * 1024ull * 1024ull);
}

}   // namespace gp::renderer::tests
