// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/arrays/Vector.hpp"
#include "containers/strings/String.hpp"
#include "io/AssetIOThread.hpp"
#include "memory/Memory.hpp"
#include "platforms/base/system/Futex.hpp"
#include "threading/atomics/Atomic.hpp"
#include "threading/jobs/JobSystem.hpp"
#include "threading/sync/Mutex.hpp"
#include "threading/sync/UniqueLock.hpp"
#include <gtest/gtest.h>
#include <utility>
#include <zstd.h>

namespace gp::asset::tests
{

namespace
{

struct FakeFileEntry
{
    gp::String uri{};
    gp::Vector<UInt8> bytes{};
};

/// @brief Deterministic in-memory `IAssetFileReader` with optional gating and read-order recording.
class FakeAssetFileReader final : public IAssetFileReader
{
public:
    void addFile(const gp::StringView uri, const gp::ConstVectorView<UInt8> content) noexcept
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        FakeFileEntry entry{};
        entry.uri = gp::String(uri);
        entry.bytes.resizeUninitialized(content.size());
        if (!content.isEmpty())
        {
            gp::memory::copyMemory(entry.bytes.data(), content.data(), content.size());
        }
        m_files.pushBack(std::move(entry));
    }

    void setGateUri(const gp::StringView uri) noexcept
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        m_gateUri = gp::String(uri);
        m_gateEntered.store(0u, gp::MemoryOrder::Release);
        m_gateReleased.store(0u, gp::MemoryOrder::Release);
    }

    void waitUntilGateEntered() noexcept
    {
        while (m_gateEntered.load(gp::MemoryOrder::Acquire) == 0u)
        {
            [[maybe_unused]] const gp::platform::FutexResult res =
                gp::platform::Futex::waitOnAddress(m_gateEntered, 0u);
        }
    }

    void releaseGate() noexcept
    {
        m_gateReleased.store(1u, gp::MemoryOrder::Release);
        gp::platform::Futex::wakeAll(m_gateReleased);
    }

    [[nodiscard]] gp::Vector<gp::String> getReadOrder() noexcept
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        return m_readOrder;
    }

    [[nodiscard]] AssetFileReadStatus readAt(
        const gp::StringView uri,
        const UInt64 offset,
        void* const outBuffer,
        const USize bytesToRead,
        USize& outBytesRead
    ) noexcept override
    {
        outBytesRead = 0u;

        bool shouldGate = false;
        {
            gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
            m_readOrder.pushBack(gp::String(uri));
            if (!m_gateUri.isEmpty() && m_gateUri.view() == uri)
            {
                shouldGate = true;
            }
        }

        if (shouldGate)
        {
            m_gateEntered.store(1u, gp::MemoryOrder::Release);
            gp::platform::Futex::wakeAll(m_gateEntered);
            while (m_gateReleased.load(gp::MemoryOrder::Acquire) == 0u)
            {
                [[maybe_unused]] const gp::platform::FutexResult res =
                    gp::platform::Futex::waitOnAddress(m_gateReleased, 0u);
            }
        }

        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        for (USize i = 0u; i < m_files.size(); ++i)
        {
            if (m_files[i].uri.view() == uri)
            {
                const USize fileSize = m_files[i].bytes.size();
                if (offset >= static_cast<UInt64>(fileSize))
                {
                    outBytesRead = 0u;
                    return AssetFileReadStatus::Ok;
                }

                const USize available = fileSize - static_cast<USize>(offset);
                const USize toCopy = (bytesToRead < available) ? bytesToRead : available;
                if (toCopy > 0u && outBuffer != nullptr)
                {
                    gp::memory::copyMemory(outBuffer, m_files[i].bytes.data() + static_cast<USize>(offset), toCopy);
                }
                outBytesRead = toCopy;
                return AssetFileReadStatus::Ok;
            }
        }

        return AssetFileReadStatus::IoError;
    }

private:
    gp::thread::Mutex m_mutex{};
    gp::Vector<FakeFileEntry> m_files{};
    gp::Vector<gp::String> m_readOrder{};
    gp::String m_gateUri{};
    gp::thread::Atomic<UInt32> m_gateEntered{ 0u };
    gp::thread::Atomic<UInt32> m_gateReleased{ 0u };
};

/// @brief Thread-safe completion collector with futex wait for deterministic test synchronization.
struct CompletionCollector
{
    gp::thread::Mutex mutex{};
    gp::Vector<AssetIOResult> results{};
    gp::thread::Atomic<UInt32> completedCount{ 0u };

    static void callback(AssetIOResult&& result, void* const userData) noexcept
    {
        CompletionCollector* const collector = static_cast<CompletionCollector*>(userData);
        {
            gp::thread::UniqueLock<gp::thread::Mutex> lock(collector->mutex);
            collector->results.pushBack(std::move(result));
        }
        collector->completedCount.fetchAdd(1u, gp::MemoryOrder::AcqRel);
        gp::platform::Futex::wakeAll(collector->completedCount);
    }

    void waitForCount(const UInt32 expectedCount) noexcept
    {
        for (;;)
        {
            const UInt32 current = completedCount.load(gp::MemoryOrder::Acquire);
            if (current >= expectedCount)
            {
                return;
            }
            [[maybe_unused]] const gp::platform::FutexResult res =
                gp::platform::Futex::waitOnAddress(completedCount, current);
        }
    }

    [[nodiscard]] const AssetIOResult* findByHandle(const AssetIORequestHandle handle) const noexcept
    {
        for (USize i = 0u; i < results.size(); ++i)
        {
            if (results[i].handle == handle)
            {
                return &results[i];
            }
        }
        return nullptr;
    }
};

[[nodiscard]] AssetIORequest makeRawRequest(
    const gp::StringView uri,
    const UInt64 offset,
    const UInt64 size,
    const StreamPriority priority,
    CompletionCollector& collector
) noexcept
{
    AssetIORequest req{};
    req.assetId = makeAssetId(uri);
    req.uri = gp::String(uri);
    req.chunkType = ChunkType::MeshLayout;
    req.compression = ChunkCompression::None;
    req.offset = offset;
    req.storedSize = size;
    req.rawSize = size;
    req.priority = priority;
    req.onComplete = &CompletionCollector::callback;
    req.userData = &collector;
    return req;
}

}   // namespace

TEST(AssetIOTest, ServicesRequestsInPriorityThenFifoOrder)
{
    FakeAssetFileReader fakeReader{};
    const UInt8 dummyBytes[4] = { 1u, 2u, 3u, 4u };
    const gp::ConstVectorView<UInt8> dummyView(dummyBytes, 4u);

    fakeReader.addFile("game://gate", dummyView);
    fakeReader.addFile("game://low_1", dummyView);
    fakeReader.addFile("game://norm_1", dummyView);
    fakeReader.addFile("game://high_1", dummyView);
    fakeReader.addFile("game://norm_2", dummyView);
    fakeReader.addFile("game://crit_1", dummyView);
    fakeReader.addFile("game://high_2", dummyView);
    fakeReader.setGateUri("game://gate");

    AssetIOThread ioThread{};
    AssetIOThreadDesc desc{};
    desc.fileReader = &fakeReader;
    ASSERT_TRUE(ioThread.initialize(desc));

    CompletionCollector collector{};

    const AssetIORequestHandle gateHandle =
        ioThread.submit(makeRawRequest("game://gate", 0u, 4u, StreamPriority::Normal, collector));
    ASSERT_NE(gateHandle, kInvalidAssetIORequestHandle);
    fakeReader.waitUntilGateEntered();

    ASSERT_NE(
        ioThread.submit(makeRawRequest("game://low_1", 0u, 4u, StreamPriority::Low, collector)),
        kInvalidAssetIORequestHandle
    );
    ASSERT_NE(
        ioThread.submit(makeRawRequest("game://norm_1", 0u, 4u, StreamPriority::Normal, collector)),
        kInvalidAssetIORequestHandle
    );
    ASSERT_NE(
        ioThread.submit(makeRawRequest("game://high_1", 0u, 4u, StreamPriority::High, collector)),
        kInvalidAssetIORequestHandle
    );
    ASSERT_NE(
        ioThread.submit(makeRawRequest("game://norm_2", 0u, 4u, StreamPriority::Normal, collector)),
        kInvalidAssetIORequestHandle
    );
    ASSERT_NE(
        ioThread.submit(makeRawRequest("game://crit_1", 0u, 4u, StreamPriority::Critical, collector)),
        kInvalidAssetIORequestHandle
    );
    ASSERT_NE(
        ioThread.submit(makeRawRequest("game://high_2", 0u, 4u, StreamPriority::High, collector)),
        kInvalidAssetIORequestHandle
    );

    fakeReader.releaseGate();
    collector.waitForCount(7u);
    ioThread.shutdown();

    const gp::Vector<gp::String> order = fakeReader.getReadOrder();
    ASSERT_EQ(order.size(), 7u);
    EXPECT_EQ(order[0u].view(), gp::StringView("game://gate"));
    EXPECT_EQ(order[1u].view(), gp::StringView("game://crit_1"));
    EXPECT_EQ(order[2u].view(), gp::StringView("game://high_1"));
    EXPECT_EQ(order[3u].view(), gp::StringView("game://high_2"));
    EXPECT_EQ(order[4u].view(), gp::StringView("game://norm_1"));
    EXPECT_EQ(order[5u].view(), gp::StringView("game://norm_2"));
    EXPECT_EQ(order[6u].view(), gp::StringView("game://low_1"));
}

TEST(AssetIOTest, CancelQueuedRequestSkipsReadAndDeliversCancelled)
{
    FakeAssetFileReader fakeReader{};
    const UInt8 dummyBytes[4] = { 0xAAu, 0xBBu, 0xCCu, 0xDDu };
    const gp::ConstVectorView<UInt8> dummyView(dummyBytes, 4u);

    fakeReader.addFile("game://gate", dummyView);
    fakeReader.addFile("game://keep", dummyView);
    fakeReader.addFile("game://drop", dummyView);
    fakeReader.setGateUri("game://gate");

    AssetIOThread ioThread{};
    AssetIOThreadDesc desc{};
    desc.fileReader = &fakeReader;
    ASSERT_TRUE(ioThread.initialize(desc));

    CompletionCollector collector{};
    ASSERT_NE(
        ioThread.submit(makeRawRequest("game://gate", 0u, 4u, StreamPriority::Normal, collector)),
        kInvalidAssetIORequestHandle
    );
    fakeReader.waitUntilGateEntered();

    const AssetIORequestHandle keepHandle =
        ioThread.submit(makeRawRequest("game://keep", 0u, 4u, StreamPriority::High, collector));
    const AssetIORequestHandle dropHandle =
        ioThread.submit(makeRawRequest("game://drop", 0u, 4u, StreamPriority::Normal, collector));
    ASSERT_NE(keepHandle, kInvalidAssetIORequestHandle);
    ASSERT_NE(dropHandle, kInvalidAssetIORequestHandle);

    EXPECT_TRUE(ioThread.cancel(dropHandle));
    EXPECT_FALSE(ioThread.cancel(dropHandle));

    fakeReader.releaseGate();
    collector.waitForCount(3u);
    ioThread.shutdown();

    const gp::Vector<gp::String> order = fakeReader.getReadOrder();
    ASSERT_EQ(order.size(), 2u);
    EXPECT_EQ(order[0u].view(), gp::StringView("game://gate"));
    EXPECT_EQ(order[1u].view(), gp::StringView("game://keep"));

    const AssetIOResult* const dropResult = collector.findByHandle(dropHandle);
    ASSERT_NE(dropResult, nullptr);
    EXPECT_EQ(dropResult->status, AssetIOStatus::Cancelled);
    EXPECT_TRUE(dropResult->data.isEmpty());

    const AssetIOResult* const keepResult = collector.findByHandle(keepHandle);
    ASSERT_NE(keepResult, nullptr);
    EXPECT_EQ(keepResult->status, AssetIOStatus::Ok);
    ASSERT_EQ(keepResult->data.size(), 4u);
    EXPECT_EQ(keepResult->data[0u], 0xAAu);
}

TEST(AssetIOTest, CancelInFlightRequestSkipsValidationAndDeliversCancelled)
{
    FakeAssetFileReader fakeReader{};
    const UInt8 dummyBytes[8] = { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u };
    fakeReader.addFile("game://inflight", gp::ConstVectorView<UInt8>(dummyBytes, 8u));
    fakeReader.setGateUri("game://inflight");

    AssetIOThread ioThread{};
    AssetIOThreadDesc desc{};
    desc.fileReader = &fakeReader;
    ASSERT_TRUE(ioThread.initialize(desc));

    gp::thread::Atomic<UInt32> validatorCalls{ 0u };
    CompletionCollector collector{};
    AssetIORequest req = makeRawRequest("game://inflight", 0u, 8u, StreamPriority::Normal, collector);
    req.validateFn = [](const gp::ConstVectorView<UInt8>, void* const userData) -> bool
    {
        gp::thread::Atomic<UInt32>* const calls = static_cast<gp::thread::Atomic<UInt32>*>(userData);
        calls->fetchAdd(1u, gp::MemoryOrder::AcqRel);
        return true;
    };
    req.validateUserData = &validatorCalls;

    const AssetIORequestHandle handle = ioThread.submit(std::move(req));
    ASSERT_NE(handle, kInvalidAssetIORequestHandle);
    fakeReader.waitUntilGateEntered();

    EXPECT_TRUE(ioThread.cancel(handle));
    fakeReader.releaseGate();

    collector.waitForCount(1u);
    ioThread.shutdown();

    const AssetIOResult* const result = collector.findByHandle(handle);
    ASSERT_NE(result, nullptr);
    EXPECT_EQ(result->status, AssetIOStatus::Cancelled);
    EXPECT_TRUE(result->data.isEmpty());
    EXPECT_EQ(validatorCalls.load(gp::MemoryOrder::Acquire), 0u);
}

TEST(AssetIOTest, ShortReadAndIoErrorReportDistinctStatuses)
{
    FakeAssetFileReader fakeReader{};
    const UInt8 shortBytes[16] = {};
    fakeReader.addFile("game://short.gpms", gp::ConstVectorView<UInt8>(shortBytes, 16u));

    AssetIOThread ioThread{};
    AssetIOThreadDesc desc{};
    desc.fileReader = &fakeReader;
    ASSERT_TRUE(ioThread.initialize(desc));

    CompletionCollector collector{};
    const AssetIORequestHandle shortHandle =
        ioThread.submit(makeRawRequest("game://short.gpms", 0u, 32u, StreamPriority::Normal, collector));
    const AssetIORequestHandle missingHandle =
        ioThread.submit(makeRawRequest("game://missing.gpms", 0u, 16u, StreamPriority::Normal, collector));

    collector.waitForCount(2u);
    ioThread.shutdown();

    const AssetIOResult* const shortResult = collector.findByHandle(shortHandle);
    ASSERT_NE(shortResult, nullptr);
    EXPECT_EQ(shortResult->status, AssetIOStatus::ShortRead);
    EXPECT_TRUE(shortResult->data.isEmpty());

    const AssetIOResult* const missingResult = collector.findByHandle(missingHandle);
    ASSERT_NE(missingResult, nullptr);
    EXPECT_EQ(missingResult->status, AssetIOStatus::IoError);
    EXPECT_TRUE(missingResult->data.isEmpty());
}

TEST(AssetIOTest, RangedPositionalReadSlicesExactByteRange)
{
    FakeAssetFileReader fakeReader{};
    gp::Vector<UInt8> blob{};
    blob.resizeUninitialized(256u);
    for (USize i = 0u; i < 256u; ++i)
    {
        blob[i] = static_cast<UInt8>(i);
    }
    fakeReader.addFile("game://ranged.gptx", gp::ConstVectorView<UInt8>(blob.data(), blob.size()));

    AssetIOThread ioThread{};
    AssetIOThreadDesc desc{};
    desc.fileReader = &fakeReader;
    ASSERT_TRUE(ioThread.initialize(desc));

    CompletionCollector collector{};
    const AssetIORequestHandle handle =
        ioThread.submit(makeRawRequest("game://ranged.gptx", 73u, 41u, StreamPriority::High, collector));

    collector.waitForCount(1u);
    ioThread.shutdown();

    const AssetIOResult* const result = collector.findByHandle(handle);
    ASSERT_NE(result, nullptr);
    EXPECT_EQ(result->status, AssetIOStatus::Ok);
    ASSERT_EQ(result->data.size(), 41u);
    for (USize i = 0u; i < 41u; ++i)
    {
        EXPECT_EQ(result->data[i], static_cast<UInt8>(73u + i));
    }
}

TEST(AssetIOTest, ZstdDecodeAndValidationRunOnJobSystemWorker)
{
    gp::thread::JobSystem jobSystem{};
    gp::thread::JobSystemDesc jobDesc{};
    jobDesc.workerThreadCount = 2u;
    ASSERT_EQ(jobSystem.initialize(jobDesc), gp::thread::JobSystemResult::Success);

    constexpr USize kRawSize = 4096u;
    constexpr UInt64 kChunkOffset = 64u;
    gp::Vector<UInt8> rawPayload{};
    rawPayload.resizeUninitialized(kRawSize);
    for (USize i = 0u; i < kRawSize; ++i)
    {
        rawPayload[i] = static_cast<UInt8>((i * 31u + 7u) & 0xFFu);
    }

    const size_t maxCompressedSize = ZSTD_compressBound(kRawSize);
    gp::Vector<UInt8> compressed{};
    compressed.resizeUninitialized(static_cast<USize>(maxCompressedSize));
    const size_t compressedSize = ZSTD_compress(compressed.data(), maxCompressedSize, rawPayload.data(), kRawSize, 1);
    ASSERT_EQ(ZSTD_isError(compressedSize), 0u);
    compressed.resize(static_cast<USize>(compressedSize));

    gp::Vector<UInt8> fileBytes{};
    fileBytes.resize(static_cast<USize>(kChunkOffset) + compressed.size(), 0x5Au);
    gp::memory::copyMemory(fileBytes.data() + static_cast<USize>(kChunkOffset), compressed.data(), compressed.size());

    gp::Vector<UInt8> corruptFileBytes{};
    corruptFileBytes.resize(32u, 0xFFu);

    FakeAssetFileReader fakeReader{};
    fakeReader.addFile("game://zstd.gpms", gp::ConstVectorView<UInt8>(fileBytes.data(), fileBytes.size()));
    fakeReader.addFile(
        "game://corrupt.gpms", gp::ConstVectorView<UInt8>(corruptFileBytes.data(), corruptFileBytes.size())
    );

    AssetIOThread ioThread{};
    AssetIOThreadDesc desc{};
    desc.jobSystem = &jobSystem;
    desc.fileReader = &fakeReader;
    ASSERT_TRUE(ioThread.initialize(desc));

    gp::thread::Atomic<UInt32> ranOnJobWorker{ 0u };
    CompletionCollector collector{};

    AssetIORequest okReq{};
    okReq.assetId = makeAssetId("game://zstd.gpms");
    okReq.uri = gp::String("game://zstd.gpms");
    okReq.chunkType = ChunkType::VertexStream0;
    okReq.compression = ChunkCompression::Zstd;
    okReq.offset = kChunkOffset;
    okReq.storedSize = static_cast<UInt64>(compressed.size());
    okReq.rawSize = static_cast<UInt64>(kRawSize);
    okReq.priority = StreamPriority::High;
    okReq.validateFn = [](const gp::ConstVectorView<UInt8> payload, void* const userData) -> bool
    {
        if (gp::thread::JobSystem::getCurrentJobContext().jobSystem != nullptr)
        {
            static_cast<gp::thread::Atomic<UInt32>*>(userData)->store(1u, gp::MemoryOrder::Release);
        }
        return payload.size() == kRawSize && payload[0u] == 7u;
    };
    okReq.validateUserData = &ranOnJobWorker;
    okReq.onComplete = &CompletionCollector::callback;
    okReq.userData = &collector;

    AssetIORequest corruptReq{};
    corruptReq.assetId = makeAssetId("game://corrupt.gpms");
    corruptReq.uri = gp::String("game://corrupt.gpms");
    corruptReq.chunkType = ChunkType::VertexStream0;
    corruptReq.compression = ChunkCompression::Zstd;
    corruptReq.offset = 0u;
    corruptReq.storedSize = 32u;
    corruptReq.rawSize = 128u;
    corruptReq.priority = StreamPriority::Normal;
    corruptReq.onComplete = &CompletionCollector::callback;
    corruptReq.userData = &collector;

    AssetIORequest badValidateReq = okReq;
    badValidateReq.validateFn = [](const gp::ConstVectorView<UInt8>, void*) -> bool
    {
        return false;
    };
    badValidateReq.validateUserData = nullptr;

    const AssetIORequestHandle okHandle = ioThread.submit(std::move(okReq));
    const AssetIORequestHandle corruptHandle = ioThread.submit(std::move(corruptReq));
    const AssetIORequestHandle badValidateHandle = ioThread.submit(std::move(badValidateReq));

    collector.waitForCount(3u);
    ioThread.shutdown();
    jobSystem.shutdown();

    const AssetIOResult* const okResult = collector.findByHandle(okHandle);
    ASSERT_NE(okResult, nullptr);
    EXPECT_EQ(okResult->status, AssetIOStatus::Ok);
    ASSERT_EQ(okResult->data.size(), kRawSize);
    EXPECT_EQ(gp::memory::compareMemory(okResult->data.data(), rawPayload.data(), kRawSize), 0);
    EXPECT_EQ(ranOnJobWorker.load(gp::MemoryOrder::Acquire), 1u);

    const AssetIOResult* const corruptResult = collector.findByHandle(corruptHandle);
    ASSERT_NE(corruptResult, nullptr);
    EXPECT_EQ(corruptResult->status, AssetIOStatus::DecompressFailed);
    EXPECT_TRUE(corruptResult->data.isEmpty());

    const AssetIOResult* const badValidateResult = collector.findByHandle(badValidateHandle);
    ASSERT_NE(badValidateResult, nullptr);
    EXPECT_EQ(badValidateResult->status, AssetIOStatus::ValidationFailed);
    EXPECT_TRUE(badValidateResult->data.isEmpty());
}

}   // namespace gp::asset::tests
