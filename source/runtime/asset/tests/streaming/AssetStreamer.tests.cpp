// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "streaming/AssetStreamer.hpp"
#include "containers/arrays/Vector.hpp"
#include "containers/strings/String.hpp"
#include "format/AssetBlobChunk.hpp"
#include "format/AssetBlobHeader.hpp"
#include "io/AssetIOThread.hpp"
#include "manifest/AssetManifest.hpp"
#include "memory/Memory.hpp"
#include "platforms/base/system/Futex.hpp"
#include "platforms/base/system/Thread.hpp"
#include "threading/atomics/Atomic.hpp"
#include "threading/sync/Mutex.hpp"
#include "threading/sync/UniqueLock.hpp"
#include <gtest/gtest.h>
#include <utility>

namespace gp::asset::tests
{

namespace
{

[[nodiscard]] UInt64 alignUp16(const UInt64 value) noexcept
{
    return (value + 15ull) & ~15ull;
}

/// @brief Builds a valid cooked blob with the given type, id, dependencies, and one dummy payload chunk.
[[nodiscard]] gp::Vector<UInt8> makeTestBlob(
    const AssetType type,
    const AssetId id,
    const gp::ConstVectorView<AssetId> dependencies,
    const UInt64 payloadSize = 16u
) noexcept
{
    const UInt64 depOffset = sizeof(AssetBlobHeader);
    const UInt64 depBytes = static_cast<UInt64>(dependencies.size()) * sizeof(AssetId);
    const UInt64 chunkTableOffset = alignUp16(depOffset + depBytes);
    const UInt64 payloadOffset = alignUp16(chunkTableOffset + sizeof(AssetBlobChunk));
    const UInt64 totalSize = alignUp16(payloadOffset + payloadSize);

    gp::Vector<UInt8> bytes{};
    bytes.resize(static_cast<USize>(totalSize), 0u);

    AssetBlobHeader header{};
    header.magic = static_cast<UInt32>(type);
    header.formatVersion = kAssetBlobFormatVersion;
    header.headerSize = sizeof(AssetBlobHeader);
    header.cookerVersion = 1u;
    header.assetId = id;
    header.sourceHash = id ^ 0x55AA55AAull;
    header.dependencyCount = static_cast<UInt32>(dependencies.size());
    header.dependencyOffset = static_cast<UInt32>(depOffset);
    header.chunkCount = 1u;
    header.chunkTableOffset = static_cast<UInt32>(chunkTableOffset);
    header.totalSize = totalSize;
    gp::memory::copyMemory(bytes.data(), &header, sizeof(header));

    if (!dependencies.isEmpty())
    {
        gp::memory::copyMemory(bytes.data() + depOffset, dependencies.data(), static_cast<USize>(depBytes));
    }

    AssetBlobChunk chunk{};
    chunk.type = ChunkType::MipTail;
    chunk.compression = ChunkCompression::None;
    chunk.offset = payloadOffset;
    chunk.storedSize = payloadSize;
    chunk.rawSize = payloadSize;
    gp::memory::copyMemory(bytes.data() + chunkTableOffset, &chunk, sizeof(chunk));

    return bytes;
}

struct ManifestRowSpec
{
    AssetId id{ kInvalidAssetId };
    AssetType type{ AssetType::Unknown };
    gp::String uri{};
};

/// @brief Builds a valid `GPMF` manifest blob from `rows` and loads it into `outManifest`.
[[nodiscard]] bool buildTestManifest(const gp::Vector<ManifestRowSpec>& rows, AssetManifest& outManifest) noexcept
{
    gp::Vector<AssetManifestEntry> entries{};
    gp::Vector<UInt8> stringPool{};
    for (USize i = 0u; i < rows.size(); ++i)
    {
        AssetManifestEntry entry{};
        entry.id = rows[i].id;
        entry.type = rows[i].type;
        entry.pathOffset = static_cast<UInt32>(stringPool.size());
        entry.pathLength = static_cast<UInt32>(rows[i].uri.size());
        entries.pushBack(entry);

        const USize oldSize = stringPool.size();
        stringPool.resizeUninitialized(oldSize + rows[i].uri.size());
        if (!rows[i].uri.isEmpty())
        {
            gp::memory::copyMemory(stringPool.data() + oldSize, rows[i].uri.data(), rows[i].uri.size());
        }
    }

    const UInt64 chunkTableOffset = sizeof(AssetBlobHeader);
    const UInt64 entriesOffset = alignUp16(chunkTableOffset + (2u * sizeof(AssetBlobChunk)));
    const UInt64 entriesBytes = static_cast<UInt64>(entries.size()) * sizeof(AssetManifestEntry);
    const UInt64 stringsOffset = alignUp16(entriesOffset + entriesBytes);
    const UInt64 stringsBytes = static_cast<UInt64>(stringPool.size());
    const UInt64 totalSize = alignUp16(stringsOffset + stringsBytes);

    gp::Vector<UInt8> blob{};
    blob.resize(static_cast<USize>(totalSize), 0u);

    AssetBlobHeader header{};
    header.magic = static_cast<UInt32>(AssetType::Manifest);
    header.formatVersion = kAssetBlobFormatVersion;
    header.headerSize = sizeof(AssetBlobHeader);
    header.cookerVersion = 1u;
    header.assetId = makeAssetId("cache://cooked/test.gpmf");
    header.dependencyCount = 0u;
    header.dependencyOffset = sizeof(AssetBlobHeader);
    header.chunkCount = 2u;
    header.chunkTableOffset = static_cast<UInt32>(chunkTableOffset);
    header.totalSize = totalSize;
    gp::memory::copyMemory(blob.data(), &header, sizeof(header));

    AssetBlobChunk chunks[2]{};
    chunks[0].type = ChunkType::ManifestEntries;
    chunks[0].compression = ChunkCompression::None;
    chunks[0].offset = entriesOffset;
    chunks[0].storedSize = entriesBytes;
    chunks[0].rawSize = entriesBytes;

    chunks[1].type = ChunkType::ManifestStrings;
    chunks[1].compression = ChunkCompression::None;
    chunks[1].offset = stringsOffset;
    chunks[1].storedSize = stringsBytes;
    chunks[1].rawSize = stringsBytes;

    gp::memory::copyMemory(blob.data() + chunkTableOffset, chunks, sizeof(chunks));
    if (entriesBytes > 0u)
    {
        gp::memory::copyMemory(blob.data() + entriesOffset, entries.data(), static_cast<USize>(entriesBytes));
    }
    if (stringsBytes > 0u)
    {
        gp::memory::copyMemory(blob.data() + stringsOffset, stringPool.data(), static_cast<USize>(stringsBytes));
    }

    return outManifest.load(std::move(blob));
}

struct FakeBlobFile
{
    gp::String uri{};
    gp::Vector<UInt8> bytes{};
};

/// @brief In-memory positional reader with optional single-URI gating for deterministic cancellation tests.
class FakeStreamerFileReader final : public IAssetFileReader
{
public:
    void addFile(const gp::StringView uri, gp::Vector<UInt8> bytes) noexcept
    {
        gp::thread::UniqueLock<gp::thread::Mutex> lock(m_mutex);
        FakeBlobFile file{};
        file.uri = gp::String(uri);
        file.bytes = std::move(bytes);
        m_files.pushBack(std::move(file));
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
    gp::Vector<FakeBlobFile> m_files{};
    gp::String m_gateUri{};
    gp::thread::Atomic<UInt32> m_gateEntered{ 0u };
    gp::thread::Atomic<UInt32> m_gateReleased{ 0u };
};

/// @brief Records handler commit/unload invocations and optionally overrides estimated bytes or injects failure.
struct HandlerRecorder
{
    gp::Vector<AssetId> loadedOrder{};
    gp::Vector<AssetId> unloadedOrder{};
    AssetId failOnId{ kInvalidAssetId };
    UInt64 fixedEstimatedBytes{ 0u };

    static bool onLoad(const AssetId id, const AssetBlobView&, UInt64& outEstimatedBytes, void* const userData) noexcept
    {
        HandlerRecorder* const rec = static_cast<HandlerRecorder*>(userData);
        if (rec->failOnId == id)
        {
            return false;
        }
        rec->loadedOrder.pushBack(id);
        outEstimatedBytes = rec->fixedEstimatedBytes;
        return true;
    }

    static void onUnload(const AssetId id, void* const userData) noexcept
    {
        HandlerRecorder* const rec = static_cast<HandlerRecorder*>(userData);
        rec->unloadedOrder.pushBack(id);
    }

    [[nodiscard]] Int32 findLoadIndex(const AssetId id) const noexcept
    {
        for (USize i = 0u; i < loadedOrder.size(); ++i)
        {
            if (loadedOrder[i] == id)
            {
                return static_cast<Int32>(i);
            }
        }
        return -1;
    }

    [[nodiscard]] bool wasUnloaded(const AssetId id) const noexcept
    {
        for (USize i = 0u; i < unloadedOrder.size(); ++i)
        {
            if (unloadedOrder[i] == id)
            {
                return true;
            }
        }
        return false;
    }
};

void registerAllHandlers(AssetStreamer& streamer, HandlerRecorder& recorder) noexcept
{
    const AssetType types[4] = { AssetType::Texture, AssetType::Mesh, AssetType::Material, AssetType::Scene };
    for (USize i = 0u; i < 4u; ++i)
    {
        AssetTypeHandler handler{};
        handler.type = types[i];
        handler.onLoad = &HandlerRecorder::onLoad;
        handler.onUnload = &HandlerRecorder::onUnload;
        handler.userData = &recorder;
        ASSERT_TRUE(streamer.registerHandler(handler));
    }
}

void pumpUntilSettled(AssetStreamer& streamer, const AssetId id) noexcept
{
    for (UInt32 iter = 0u; iter < 5000u; ++iter)
    {
        streamer.pump();
        const AssetState state = streamer.getState(id);
        if (state == AssetState::Loaded || state == AssetState::Failed)
        {
            return;
        }
        gp::platform::Thread::sleep(1u);
    }
}

}   // namespace

TEST(AssetStreamerTest, DependencyClosureCommitsInBottomUpOrder)
{
    const AssetId texA = makeAssetId("game://tex_a.png");
    const AssetId texB = makeAssetId("game://tex_b.png");
    const AssetId meshId = makeAssetId("game://mesh.gltf#0");
    const AssetId matId = makeAssetId("game://mat.gltf#0");
    const AssetId sceneId = makeAssetId("game://scene.gltf");

    const AssetId matDeps[2] = { texA, texB };
    const AssetId sceneDeps[2] = { meshId, matId };

    FakeStreamerFileReader reader{};
    reader.addFile("cache://cooked/tex_a.gptx", makeTestBlob(AssetType::Texture, texA, {}));
    reader.addFile("cache://cooked/tex_b.gptx", makeTestBlob(AssetType::Texture, texB, {}));
    reader.addFile("cache://cooked/mesh.gpms", makeTestBlob(AssetType::Mesh, meshId, {}));
    reader.addFile("cache://cooked/mat.gpmt", makeTestBlob(AssetType::Material, matId, matDeps));
    reader.addFile("cache://cooked/scene.gpsc", makeTestBlob(AssetType::Scene, sceneId, sceneDeps));

    gp::Vector<ManifestRowSpec> rows{};
    rows.pushBack({ texA, AssetType::Texture, gp::String("cache://cooked/tex_a.gptx") });
    rows.pushBack({ texB, AssetType::Texture, gp::String("cache://cooked/tex_b.gptx") });
    rows.pushBack({ meshId, AssetType::Mesh, gp::String("cache://cooked/mesh.gpms") });
    rows.pushBack({ matId, AssetType::Material, gp::String("cache://cooked/mat.gpmt") });
    rows.pushBack({ sceneId, AssetType::Scene, gp::String("cache://cooked/scene.gpsc") });

    AssetManifest manifest{};
    ASSERT_TRUE(buildTestManifest(rows, manifest));

    AssetIOThread ioThread{};
    AssetIOThreadDesc ioDesc{};
    ioDesc.fileReader = &reader;
    ASSERT_TRUE(ioThread.initialize(ioDesc));

    AssetStreamer streamer{};
    AssetStreamerDesc streamerDesc{};
    streamerDesc.ioThread = &ioThread;
    streamerDesc.manifest = &manifest;
    ASSERT_TRUE(streamer.initialize(streamerDesc));

    HandlerRecorder recorder{};
    registerAllHandlers(streamer, recorder);

    EXPECT_EQ(streamer.request(sceneId, StreamPriority::High), AssetState::Loading);
    pumpUntilSettled(streamer, sceneId);

    EXPECT_EQ(streamer.getState(texA), AssetState::Loaded);
    EXPECT_EQ(streamer.getState(texB), AssetState::Loaded);
    EXPECT_EQ(streamer.getState(meshId), AssetState::Loaded);
    EXPECT_EQ(streamer.getState(matId), AssetState::Loaded);
    EXPECT_EQ(streamer.getState(sceneId), AssetState::Loaded);

    const Int32 texAIdx = recorder.findLoadIndex(texA);
    const Int32 texBIdx = recorder.findLoadIndex(texB);
    const Int32 meshIdx = recorder.findLoadIndex(meshId);
    const Int32 matIdx = recorder.findLoadIndex(matId);
    const Int32 sceneIdx = recorder.findLoadIndex(sceneId);
    ASSERT_GE(texAIdx, 0);
    ASSERT_GE(texBIdx, 0);
    ASSERT_GE(meshIdx, 0);
    ASSERT_GE(matIdx, 0);
    ASSERT_GE(sceneIdx, 0);

    EXPECT_LT(texAIdx, matIdx);
    EXPECT_LT(texBIdx, matIdx);
    EXPECT_LT(matIdx, sceneIdx);
    EXPECT_LT(meshIdx, sceneIdx);

    EXPECT_EQ(streamer.getRefCount(sceneId), 1u);
    EXPECT_EQ(streamer.getRefCount(matId), 1u);
    EXPECT_EQ(streamer.getRefCount(texA), 1u);
    EXPECT_GT(streamer.getResidentBytes(), 0u);

    streamer.release(sceneId);
    EXPECT_EQ(streamer.getState(sceneId), AssetState::Unloaded);
    EXPECT_EQ(streamer.getState(matId), AssetState::Unloaded);
    EXPECT_EQ(streamer.getState(meshId), AssetState::Unloaded);
    EXPECT_EQ(streamer.getState(texA), AssetState::Unloaded);
    EXPECT_EQ(streamer.getState(texB), AssetState::Unloaded);
    EXPECT_EQ(streamer.getResidentBytes(), 0u);
    EXPECT_EQ(recorder.unloadedOrder.size(), 5u);

    streamer.shutdown();
    ioThread.shutdown();
}

TEST(AssetStreamerTest, CancelOnRefcountZeroWhileLoadingAbortsIoAndResetsToUnloaded)
{
    const AssetId meshId = makeAssetId("game://gated_mesh.gltf#0");

    FakeStreamerFileReader reader{};
    reader.addFile("cache://cooked/gated.gpms", makeTestBlob(AssetType::Mesh, meshId, {}));
    reader.setGateUri("cache://cooked/gated.gpms");

    gp::Vector<ManifestRowSpec> rows{};
    rows.pushBack({ meshId, AssetType::Mesh, gp::String("cache://cooked/gated.gpms") });
    AssetManifest manifest{};
    ASSERT_TRUE(buildTestManifest(rows, manifest));

    AssetIOThread ioThread{};
    AssetIOThreadDesc ioDesc{};
    ioDesc.fileReader = &reader;
    ASSERT_TRUE(ioThread.initialize(ioDesc));

    AssetStreamer streamer{};
    AssetStreamerDesc streamerDesc{};
    streamerDesc.ioThread = &ioThread;
    streamerDesc.manifest = &manifest;
    ASSERT_TRUE(streamer.initialize(streamerDesc));

    HandlerRecorder recorder{};
    registerAllHandlers(streamer, recorder);

    EXPECT_EQ(streamer.request(meshId), AssetState::Loading);
    EXPECT_EQ(streamer.getRefCount(meshId), 1u);
    reader.waitUntilGateEntered();

    streamer.release(meshId);
    EXPECT_EQ(streamer.getState(meshId), AssetState::Unloaded);
    EXPECT_EQ(streamer.getRefCount(meshId), 0u);

    reader.releaseGate();
    for (UInt32 i = 0u; i < 20u; ++i)
    {
        streamer.pump();
        gp::platform::Thread::sleep(1u);
    }

    EXPECT_EQ(streamer.getState(meshId), AssetState::Unloaded);
    EXPECT_TRUE(recorder.loadedOrder.isEmpty());
    EXPECT_EQ(streamer.getResidentBytes(), 0u);

    streamer.shutdown();
    ioThread.shutdown();
}

TEST(AssetStreamerTest, FailurePropagatesToDependents)
{
    const AssetId texOk = makeAssetId("game://tex_ok.png");
    const AssetId texMissing = makeAssetId("game://tex_missing.png");
    const AssetId meshId = makeAssetId("game://mesh_ok.gltf#0");
    const AssetId matId = makeAssetId("game://mat_broken.gltf#0");
    const AssetId sceneId = makeAssetId("game://scene_broken.gltf");

    const AssetId matDeps[2] = { texOk, texMissing };
    const AssetId sceneDeps[2] = { meshId, matId };

    FakeStreamerFileReader reader{};
    reader.addFile("cache://cooked/tex_ok.gptx", makeTestBlob(AssetType::Texture, texOk, {}));
    reader.addFile("cache://cooked/mesh_ok.gpms", makeTestBlob(AssetType::Mesh, meshId, {}));
    reader.addFile("cache://cooked/mat_broken.gpmt", makeTestBlob(AssetType::Material, matId, matDeps));
    reader.addFile("cache://cooked/scene_broken.gpsc", makeTestBlob(AssetType::Scene, sceneId, sceneDeps));
    // Intentionally omit `cache://cooked/tex_missing.gptx` from reader -> IoError.

    gp::Vector<ManifestRowSpec> rows{};
    rows.pushBack({ texOk, AssetType::Texture, gp::String("cache://cooked/tex_ok.gptx") });
    rows.pushBack({ texMissing, AssetType::Texture, gp::String("cache://cooked/tex_missing.gptx") });
    rows.pushBack({ meshId, AssetType::Mesh, gp::String("cache://cooked/mesh_ok.gpms") });
    rows.pushBack({ matId, AssetType::Material, gp::String("cache://cooked/mat_broken.gpmt") });
    rows.pushBack({ sceneId, AssetType::Scene, gp::String("cache://cooked/scene_broken.gpsc") });

    AssetManifest manifest{};
    ASSERT_TRUE(buildTestManifest(rows, manifest));

    AssetIOThread ioThread{};
    AssetIOThreadDesc ioDesc{};
    ioDesc.fileReader = &reader;
    ASSERT_TRUE(ioThread.initialize(ioDesc));

    AssetStreamer streamer{};
    AssetStreamerDesc streamerDesc{};
    streamerDesc.ioThread = &ioThread;
    streamerDesc.manifest = &manifest;
    ASSERT_TRUE(streamer.initialize(streamerDesc));

    HandlerRecorder recorder{};
    registerAllHandlers(streamer, recorder);

    EXPECT_EQ(streamer.request(sceneId), AssetState::Loading);
    pumpUntilSettled(streamer, sceneId);

    EXPECT_EQ(streamer.getState(texMissing), AssetState::Failed);
    EXPECT_EQ(streamer.getState(matId), AssetState::Failed);
    EXPECT_EQ(streamer.getState(sceneId), AssetState::Failed);
    EXPECT_EQ(recorder.findLoadIndex(matId), -1);
    EXPECT_EQ(recorder.findLoadIndex(sceneId), -1);

    streamer.release(sceneId);
    EXPECT_EQ(streamer.getState(sceneId), AssetState::Unloaded);
    EXPECT_EQ(streamer.getState(matId), AssetState::Unloaded);
    EXPECT_EQ(streamer.getState(texMissing), AssetState::Unloaded);
    EXPECT_EQ(streamer.getState(texOk), AssetState::Unloaded);
    EXPECT_EQ(streamer.getState(meshId), AssetState::Unloaded);

    streamer.shutdown();
    ioThread.shutdown();
}

TEST(AssetStreamerTest, HandlerLoadFailurePropagatesToDependent)
{
    const AssetId texId = makeAssetId("game://tex_reject.png");
    const AssetId matId = makeAssetId("game://mat_reject.gltf#0");
    const AssetId matDeps[1] = { texId };

    FakeStreamerFileReader reader{};
    reader.addFile("cache://cooked/tex_reject.gptx", makeTestBlob(AssetType::Texture, texId, {}));
    reader.addFile("cache://cooked/mat_reject.gpmt", makeTestBlob(AssetType::Material, matId, matDeps));

    gp::Vector<ManifestRowSpec> rows{};
    rows.pushBack({ texId, AssetType::Texture, gp::String("cache://cooked/tex_reject.gptx") });
    rows.pushBack({ matId, AssetType::Material, gp::String("cache://cooked/mat_reject.gpmt") });

    AssetManifest manifest{};
    ASSERT_TRUE(buildTestManifest(rows, manifest));

    AssetIOThread ioThread{};
    AssetIOThreadDesc ioDesc{};
    ioDesc.fileReader = &reader;
    ASSERT_TRUE(ioThread.initialize(ioDesc));

    AssetStreamer streamer{};
    AssetStreamerDesc streamerDesc{};
    streamerDesc.ioThread = &ioThread;
    streamerDesc.manifest = &manifest;
    ASSERT_TRUE(streamer.initialize(streamerDesc));

    HandlerRecorder recorder{};
    recorder.failOnId = texId;
    registerAllHandlers(streamer, recorder);

    EXPECT_EQ(streamer.request(matId), AssetState::Loading);
    pumpUntilSettled(streamer, matId);

    EXPECT_EQ(streamer.getState(texId), AssetState::Failed);
    EXPECT_EQ(streamer.getState(matId), AssetState::Failed);
    EXPECT_EQ(recorder.findLoadIndex(matId), -1);

    streamer.shutdown();
    ioThread.shutdown();
}

TEST(AssetStreamerTest, MemoryBudgetRetainsUnreferencedAssetsAndEvictsLru)
{
    const AssetId tex1 = makeAssetId("game://lru_1.png");
    const AssetId tex2 = makeAssetId("game://lru_2.png");
    const AssetId tex3 = makeAssetId("game://lru_3.png");

    FakeStreamerFileReader reader{};
    reader.addFile("cache://cooked/lru_1.gptx", makeTestBlob(AssetType::Texture, tex1, {}));
    reader.addFile("cache://cooked/lru_2.gptx", makeTestBlob(AssetType::Texture, tex2, {}));
    reader.addFile("cache://cooked/lru_3.gptx", makeTestBlob(AssetType::Texture, tex3, {}));

    gp::Vector<ManifestRowSpec> rows{};
    rows.pushBack({ tex1, AssetType::Texture, gp::String("cache://cooked/lru_1.gptx") });
    rows.pushBack({ tex2, AssetType::Texture, gp::String("cache://cooked/lru_2.gptx") });
    rows.pushBack({ tex3, AssetType::Texture, gp::String("cache://cooked/lru_3.gptx") });

    AssetManifest manifest{};
    ASSERT_TRUE(buildTestManifest(rows, manifest));

    AssetIOThread ioThread{};
    AssetIOThreadDesc ioDesc{};
    ioDesc.fileReader = &reader;
    ASSERT_TRUE(ioThread.initialize(ioDesc));

    AssetStreamer streamer{};
    AssetStreamerDesc streamerDesc{};
    streamerDesc.ioThread = &ioThread;
    streamerDesc.manifest = &manifest;
    streamerDesc.memoryBudgetBytes = 256u;
    ASSERT_TRUE(streamer.initialize(streamerDesc));

    HandlerRecorder recorder{};
    recorder.fixedEstimatedBytes = 128u;
    registerAllHandlers(streamer, recorder);

    EXPECT_EQ(streamer.request(tex1), AssetState::Loading);
    pumpUntilSettled(streamer, tex1);
    EXPECT_EQ(streamer.request(tex2), AssetState::Loading);
    pumpUntilSettled(streamer, tex2);
    EXPECT_EQ(streamer.getResidentBytes(), 256u);

    streamer.release(tex1);
    streamer.release(tex2);
    EXPECT_EQ(streamer.getState(tex1), AssetState::Loaded);
    EXPECT_EQ(streamer.getState(tex2), AssetState::Loaded);
    EXPECT_EQ(streamer.getResidentBytes(), 256u);

    // Touch tex1 so tex2 becomes least recently used.
    EXPECT_EQ(streamer.request(tex1), AssetState::Loaded);
    streamer.release(tex1);

    EXPECT_EQ(streamer.request(tex3), AssetState::Loading);
    pumpUntilSettled(streamer, tex3);

    EXPECT_EQ(streamer.getState(tex2), AssetState::Unloaded);
    EXPECT_TRUE(recorder.wasUnloaded(tex2));
    EXPECT_EQ(streamer.getState(tex1), AssetState::Loaded);
    EXPECT_EQ(streamer.getState(tex3), AssetState::Loaded);
    EXPECT_EQ(streamer.getResidentBytes(), 256u);

    streamer.evictUnused();
    EXPECT_EQ(streamer.getState(tex1), AssetState::Unloaded);
    EXPECT_EQ(streamer.getState(tex3), AssetState::Loaded);
    EXPECT_EQ(streamer.getResidentBytes(), 128u);

    streamer.shutdown();
    ioThread.shutdown();
}

TEST(AssetStreamerTest, DependencyCycleFailsCleanlyWithoutDeadlock)
{
    const AssetId matA = makeAssetId("game://cycle_a.gltf#0");
    const AssetId matB = makeAssetId("game://cycle_b.gltf#0");
    const AssetId depsA[1] = { matB };
    const AssetId depsB[1] = { matA };

    FakeStreamerFileReader reader{};
    reader.addFile("cache://cooked/cycle_a.gpmt", makeTestBlob(AssetType::Material, matA, depsA));
    reader.addFile("cache://cooked/cycle_b.gpmt", makeTestBlob(AssetType::Material, matB, depsB));

    gp::Vector<ManifestRowSpec> rows{};
    rows.pushBack({ matA, AssetType::Material, gp::String("cache://cooked/cycle_a.gpmt") });
    rows.pushBack({ matB, AssetType::Material, gp::String("cache://cooked/cycle_b.gpmt") });

    AssetManifest manifest{};
    ASSERT_TRUE(buildTestManifest(rows, manifest));

    AssetIOThread ioThread{};
    AssetIOThreadDesc ioDesc{};
    ioDesc.fileReader = &reader;
    ASSERT_TRUE(ioThread.initialize(ioDesc));

    AssetStreamer streamer{};
    AssetStreamerDesc streamerDesc{};
    streamerDesc.ioThread = &ioThread;
    streamerDesc.manifest = &manifest;
    ASSERT_TRUE(streamer.initialize(streamerDesc));

    HandlerRecorder recorder{};
    registerAllHandlers(streamer, recorder);

    EXPECT_EQ(streamer.request(matA), AssetState::Loading);
    pumpUntilSettled(streamer, matA);

    EXPECT_EQ(streamer.getState(matA), AssetState::Failed);
    EXPECT_EQ(streamer.getState(matB), AssetState::Failed);
    EXPECT_TRUE(recorder.loadedOrder.isEmpty());

    streamer.shutdown();
    ioThread.shutdown();
}

}   // namespace gp::asset::tests
