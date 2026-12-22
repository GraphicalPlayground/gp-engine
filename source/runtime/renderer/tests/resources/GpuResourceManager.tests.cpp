// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "resources/GpuResourceManager.hpp"
#include "../support/RendererTestRHI.hpp"
#include "RDGBase.hpp"
#include "views/ShaderResourceView.hpp"
#include "views/ViewDesc.hpp"
#include "virtualgeometry/ClusterDagTraversal.hpp"
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

/// @brief One-triangle mesh (required streams, `UInt16` indices, one LOD, one section, no meshlets) and its desc.
struct TriangleMesh
{
    UInt8 positions[3u * 12u]{};
    UInt8 tangentFrames[3u * 8u]{};
    UInt8 uv0[3u * 4u]{};
    UInt16 indices[3]{ 0u, 1u, 2u };
    rendercore::MeshLod lod{};
    rendercore::MeshSection section{};
    MeshUploadDesc desc{};

    TriangleMesh() noexcept
    {
        lod.vertexCount = 3u;
        lod.indexCount = 3u;
        lod.sectionCount = 1u;
        section.indexCount = 3u;

        desc.debugName = "Triangle";
        desc.layout.vertexCount = 3u;
        desc.layout.indexCount = 3u;
        desc.layout.lodCount = 1u;
        desc.layout.sectionCount = 1u;
        desc.layout.indexFormat = rendercore::IndexFormat::UInt16;
        desc.lods = gp::ConstVectorView<rendercore::MeshLod>(&lod, 1u);
        desc.sections = gp::ConstVectorView<rendercore::MeshSection>(&section, 1u);
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::Position)] =
            gp::ConstVectorView<UInt8>(positions, sizeof(positions));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::TangentFrame)] =
            gp::ConstVectorView<UInt8>(tangentFrames, sizeof(tangentFrames));
        desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV0)] =
            gp::ConstVectorView<UInt8>(uv0, sizeof(uv0));
        desc.indices = gp::ConstVectorView<UInt8>(reinterpret_cast<const UInt8*>(indices), sizeof(indices));
    }

    TriangleMesh(const TriangleMesh&) = delete;   // `desc` points into this object.
    TriangleMesh& operator=(const TriangleMesh&) = delete;
};

/// @brief Small pool so tests can watch its free space.
GeometryPoolDesc makeTestPoolDesc()
{
    GeometryPoolDesc desc{};
    const UInt32 capacities[kGeometryArenaCount]{ 64u, 64u, 64u, 0u, 0u, 0u, 256u, 256u, 8u, 0u, 128u, 128u };
    for (UInt32 i = 0u; i < kGeometryArenaCount; ++i)
    {
        desc.capacities[i] = capacities[i];
    }
    desc.maxAllocations = 16u;
    return desc;
}

/// @brief Free `Position` elements of the manager's pool.
UInt32 getFreeVertices(const GpuResourceManager& manager)
{
    return manager.getGeometryPool().getStorageReport(GeometryArena::Position).totalFreeSpace;
}

/// @brief Calls `advanceFrame` `count` times.
void advanceFrames(GpuResourceManager& manager, const UInt32 count)
{
    for (UInt32 i = 0u; i < count; ++i)
    {
        manager.advanceFrame();
    }
}

/// @brief Null RHI behind `ValidationRHI`; each test's manager is destroyed before the RHI shuts down.
class GpuResourceManagerTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_rhi.initialize(rhi::kNullRHIModuleName));
    }

    ValidationRHIScope m_rhi{};
};

}   // namespace

TEST_F(GpuResourceManagerTest, FallbacksAreLiveAndStandInForStaleHandles)
{
    {
        GpuResourceManager manager(makeTestPoolDesc());

        rhi::resource::Texture* const white =
            manager.getTexture(manager.getFallbackTexture(FallbackTexture::White), FallbackTexture::Black);
        rhi::resource::Texture* const flat = manager.getTexture(TextureHandle::invalid(), FallbackTexture::FlatNormal);
        ASSERT_NE(white, nullptr);
        ASSERT_NE(flat, nullptr);
        EXPECT_NE(white, flat);
        EXPECT_EQ(
            flat, manager.getTexture(manager.getFallbackTexture(FallbackTexture::FlatNormal), FallbackTexture::White)
        );

        EXPECT_FALSE(manager.getMesh(MeshHandle::invalid()).geometry.isValid());
        EXPECT_EQ(&manager.getMesh(MeshHandle::invalid()), &manager.getMesh(manager.getEmptyMesh()));
        EXPECT_EQ(&manager.getMaterial(MaterialHandle::invalid()), &manager.getMaterial(manager.getDefaultMaterial()));

        // Fallbacks cannot be released.
        manager.release(manager.getFallbackTexture(FallbackTexture::White));
        manager.release(manager.getEmptyMesh());
        manager.release(manager.getDefaultMaterial());
        EXPECT_EQ(manager.getPendingReleaseCount(), 0u);
        EXPECT_EQ(
            manager.getTexture(manager.getFallbackTexture(FallbackTexture::White), FallbackTexture::Black), white
        );
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GpuResourceManagerTest, CreateMeshUploadsIntoThePoolAndKeepsTables)
{
    {
        GpuResourceManager manager(makeTestPoolDesc());
        const TriangleMesh first{};
        const TriangleMesh second{};

        const MeshHandle a = manager.createMesh(first.desc);
        const MeshHandle b = manager.createMesh(second.desc);
        ASSERT_TRUE(a.isValid());
        ASSERT_TRUE(b.isValid());
        EXPECT_NE(a, b);

        const GpuMesh& meshB = manager.getMesh(b);
        EXPECT_TRUE(meshB.geometry.isValid());
        EXPECT_EQ(
            meshB.geometry.streamTable.vertexOffsets[static_cast<UInt32>(rendercore::VertexStream::Position)], 3u
        );
        EXPECT_EQ(meshB.geometry.streamTable.indexOffset, 3u);
        EXPECT_EQ(meshB.layout.vertexCount, 3u);
        ASSERT_EQ(meshB.lods.size(), 1u);
        EXPECT_EQ(meshB.lods[0].indexCount, 3u);
        ASSERT_EQ(meshB.sections.size(), 1u);
        EXPECT_EQ(getFreeVertices(manager), 64u - 6u);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GpuResourceManagerTest, CreateMeshRejectsMalformedDescs)
{
    GpuResourceManager manager(makeTestPoolDesc());

    {
        TriangleMesh mesh{};
        mesh.desc.vertexStreams[0] = gp::ConstVectorView<UInt8>(mesh.positions, 12u);   // One vertex, not three.
        EXPECT_FALSE(manager.createMesh(mesh.desc).isValid());
    }
    {
        TriangleMesh mesh{};
        mesh.desc.vertexStreams[static_cast<UInt32>(rendercore::VertexStream::UV1)] =
            gp::ConstVectorView<UInt8>(mesh.uv0, sizeof(mesh.uv0));   // Stream not in the mask.
        EXPECT_FALSE(manager.createMesh(mesh.desc).isValid());
    }
    {
        TriangleMesh mesh{};
        mesh.lod.firstIndex = 1u;   // [1, 4) is past the 3 indices.
        EXPECT_FALSE(manager.createMesh(mesh.desc).isValid());
    }
    {
        TriangleMesh mesh{};
        mesh.section.indexCount = 0xFFFFFFFFu;   // Would overflow a 32-bit range check.
        mesh.section.firstIndex = 2u;
        EXPECT_FALSE(manager.createMesh(mesh.desc).isValid());
    }
    {
        TriangleMesh mesh{};
        mesh.desc.layout.lodCount = 2u;   // Header and view disagree.
        EXPECT_FALSE(manager.createMesh(mesh.desc).isValid());
    }
    {
        TriangleMesh mesh{};
        mesh.desc.layout.indexFormat = static_cast<rendercore::IndexFormat>(7u);
        EXPECT_FALSE(manager.createMesh(mesh.desc).isValid());
    }
    EXPECT_EQ(getFreeVertices(manager), 64u);
}

TEST_F(GpuResourceManagerTest, MeshReleaseIsDeferredByFramesInFlight)
{
    GpuResourceManager manager(makeTestPoolDesc());
    const TriangleMesh triangle{};
    const MeshHandle handle = manager.createMesh(triangle.desc);
    ASSERT_TRUE(handle.isValid());

    manager.release(handle);
    EXPECT_FALSE(manager.getMesh(handle).geometry.isValid());   // Stale at once: resolves to the empty mesh.
    EXPECT_EQ(manager.getPendingReleaseCount(), 1u);

    manager.release(handle);   // Releasing a stale handle is a no-op.
    EXPECT_EQ(manager.getPendingReleaseCount(), 1u);

    // Frames recorded before the release may still read the geometry.
    advanceFrames(manager, rdg::kMaxFramesInFlight - 1u);
    EXPECT_EQ(getFreeVertices(manager), 64u - 3u);
    EXPECT_EQ(manager.getPendingReleaseCount(), 1u);

    manager.advanceFrame();
    EXPECT_EQ(getFreeVertices(manager), 64u);
    EXPECT_EQ(manager.getPendingReleaseCount(), 0u);
}

TEST_F(GpuResourceManagerTest, TexturesValidateStreamMipsAndReleaseDeferred)
{
    {
        GpuResourceManager manager(makeTestPoolDesc());

        UInt8 mip0[4u * 4u * 4u]{};
        UInt8 mip2[4u]{};
        const gp::ConstVectorView<UInt8> mips[3]{ {}, {}, gp::ConstVectorView<UInt8>(mip2, sizeof(mip2)) };
        TextureUploadDesc desc{};
        desc.debugName = "Streamed";
        desc.layout.width = 4u;
        desc.layout.height = 4u;
        desc.layout.format = math::PixelFormat::R8G8B8A8_UNorm;
        desc.layout.flags = rendercore::TextureLayoutFlags::SRGB;
        desc.layout.mipCount = 3u;
        desc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(mips, 3u);

        // Only the smallest mip present: the texture is usable now and the rest streams in.
        const TextureHandle handle = manager.createTexture(desc);
        ASSERT_TRUE(handle.isValid());
        rhi::resource::Texture* const texture = manager.getTexture(handle, FallbackTexture::White);
        ASSERT_NE(texture, nullptr);
        EXPECT_NE(texture, manager.getTexture(TextureHandle::invalid(), FallbackTexture::White));

        EXPECT_TRUE(manager.uploadTextureMip(handle, 0u, gp::ConstVectorView<UInt8>(mip0, sizeof(mip0))));
        EXPECT_FALSE(manager.uploadTextureMip(handle, 0u, gp::ConstVectorView<UInt8>(mip0, 16u)));   // Wrong size.
        EXPECT_FALSE(manager.uploadTextureMip(handle, 3u, gp::ConstVectorView<UInt8>(mip2, 4u)));    // No mip 3.
        EXPECT_FALSE(manager.uploadTextureMip(
            manager.getFallbackTexture(FallbackTexture::White), 0u, gp::ConstVectorView<UInt8>(mip2, 4u)
        ));

        TextureUploadDesc bad = desc;
        bad.layout.mipCount = 4u;   // 4x4 has 3 mips.
        EXPECT_FALSE(manager.createTexture(bad).isValid());
        bad = desc;
        bad.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(mips, 2u);
        EXPECT_FALSE(manager.createTexture(bad).isValid());
        bad = desc;
        bad.layout.depthOrArraySize = 2u;   // A plain 2D texture has exactly one layer.
        EXPECT_FALSE(manager.createTexture(bad).isValid());
        const gp::ConstVectorView<UInt8> wrongMips[3]{ gp::ConstVectorView<UInt8>(mip2, sizeof(mip2)), {}, {} };
        bad = desc;
        bad.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(wrongMips, 3u);
        EXPECT_FALSE(manager.createTexture(bad).isValid());

        manager.release(handle);
        EXPECT_EQ(manager.getTexture(handle, FallbackTexture::Black), manager.getTexture({}, FallbackTexture::Black));
        EXPECT_EQ(
            manager.getPendingReleaseCount(), 2u
        );   // The texture, plus the mip-2 view retired by the mip-0 upload.
        advanceFrames(manager, rdg::kMaxFramesInFlight);
        EXPECT_EQ(manager.getPendingReleaseCount(), 0u);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GpuResourceManagerTest, BindlessViewCoversOnlyResidentMipsAndFollowsStreaming)
{
    {
        GpuResourceManager manager(makeTestPoolDesc());

        UInt8 mip0[4u * 4u * 4u]{};
        UInt8 mip1[2u * 2u * 4u]{};
        UInt8 mip2[4u]{};
        const gp::ConstVectorView<UInt8> mips[3]{ {}, {}, gp::ConstVectorView<UInt8>(mip2, sizeof(mip2)) };
        TextureUploadDesc desc{};
        desc.debugName = "Clamped";
        desc.layout.width = 4u;
        desc.layout.height = 4u;
        desc.layout.format = math::PixelFormat::R8G8B8A8_UNorm;
        desc.layout.mipCount = 3u;
        desc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(mips, 3u);

        const TextureHandle handle = manager.createTexture(desc);
        ASSERT_TRUE(handle.isValid());
        rhi::resource::Texture* const texture = manager.getTexture(handle, FallbackTexture::White);
        ASSERT_NE(texture, nullptr);
        const auto expectedView = [texture](const UInt8 firstMip) -> rhi::view::ViewDesc
        {
            return rhi::view::ViewDesc::createTextureSRV()
                .setDimensionFromTexture(texture)
                .setMipRange(firstMip, static_cast<UInt8>(3u - firstMip))
                .asViewDesc();
        };

        // Only mip 2 holds texels: the sampled view must not reach mips 0 and 1.
        const GpuTexture* record = manager.getTextureRecord(handle);
        ASSERT_NE(record, nullptr);
        ASSERT_TRUE(record->residentView.isValid());
        EXPECT_TRUE(record->residentView->getDesc() == expectedView(2u));
        EXPECT_TRUE(manager.getBindlessTable().isRegistered(handle));

        // Streaming a finer mip swaps the view, bumps the table revision, and retires the old view.
        const UInt64 revision = manager.getMaterialTableRevision();
        EXPECT_TRUE(manager.uploadTextureMip(handle, 1u, gp::ConstVectorView<UInt8>(mip1, sizeof(mip1))));
        record = manager.getTextureRecord(handle);
        EXPECT_TRUE(record->residentView->getDesc() == expectedView(1u));
        EXPECT_GT(manager.getMaterialTableRevision(), revision);
        EXPECT_EQ(manager.getPendingReleaseCount(), 1u);

        // Re-uploading an already resident mip keeps the view.
        const rhi::view::ShaderResourceView* const viewBefore = record->residentView.get();
        EXPECT_TRUE(manager.uploadTextureMip(handle, 2u, gp::ConstVectorView<UInt8>(mip2, sizeof(mip2))));
        EXPECT_EQ(manager.getTextureRecord(handle)->residentView.get(), viewBefore);

        // The residency hook widens the view the same way.
        EXPECT_TRUE(manager.uploadTextureMip(handle, 0u, gp::ConstVectorView<UInt8>(mip0, sizeof(mip0))));
        EXPECT_TRUE(manager.getTextureRecord(handle)->residentView->getDesc() == expectedView(0u));
        EXPECT_EQ(manager.getPendingReleaseCount(), 2u);

        advanceFrames(manager, rdg::kMaxFramesInFlight);
        EXPECT_EQ(manager.getPendingReleaseCount(), 0u);

        // Release unregisters the handle and defers texture and view together.
        manager.release(handle);
        EXPECT_FALSE(manager.getBindlessTable().isRegistered(handle));
        EXPECT_EQ(manager.getPendingReleaseCount(), 1u);
        advanceFrames(manager, rdg::kMaxFramesInFlight);
        EXPECT_EQ(manager.getPendingReleaseCount(), 0u);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GpuResourceManagerTest, EveryDimensionGetsItsRhiShapeAndAResidentViewOfThatShape)
{
    struct Expectation
    {
        rendercore::TextureDimension cooked{};
        UInt32 depthOrArraySize{ 1u };
        rhi::resource::TextureDimension texture{};
        rhi::view::TextureViewDimension view{};
    };

    const Expectation expectations[4]{
        {      rendercore::TextureDimension::Texture2D,
         1u,      rhi::resource::TextureDimension::Texture2D,
         rhi::view::TextureViewDimension::Texture2D     },
        { rendercore::TextureDimension::Texture2DArray,
         3u, rhi::resource::TextureDimension::Texture2DArray,
         rhi::view::TextureViewDimension::Texture2DArray },
        {    rendercore::TextureDimension::TextureCube,
         6u,    rhi::resource::TextureDimension::TextureCube,
         rhi::view::TextureViewDimension::TextureCube   },
        {      rendercore::TextureDimension::Texture3D,
         4u,      rhi::resource::TextureDimension::Texture3D,
         rhi::view::TextureViewDimension::Texture3D     },
    };

    {
        GpuResourceManager manager(makeTestPoolDesc());
        for (const Expectation& expected: expectations)
        {
            TextureUploadDesc desc{};
            desc.debugName = "Shaped";
            desc.layout.dimension = expected.cooked;
            desc.layout.width = 4u;
            desc.layout.height = 4u;
            desc.layout.depthOrArraySize = expected.depthOrArraySize;
            desc.layout.format = math::PixelFormat::R8G8B8A8_UNorm;
            desc.layout.mipCount = 2u;

            // Mip 1 at creation, mip 0 streamed: both cover every layer (or slice) of the texture.
            gp::Vector<UInt8> mip0{};
            gp::Vector<UInt8> mip1{};
            mip0.resize(static_cast<gp::USize>(rendercore::computeMipByteSize(desc.layout, 0u)), 0x7Fu);
            mip1.resize(static_cast<gp::USize>(rendercore::computeMipByteSize(desc.layout, 1u)), 0x3Fu);
            const gp::ConstVectorView<UInt8> mips[2]{ {}, gp::ConstVectorView<UInt8>(mip1.data(), mip1.size()) };
            desc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(mips, 2u);

            const TextureHandle handle = manager.createTexture(desc);
            ASSERT_TRUE(handle.isValid());
            EXPECT_EQ(manager.getTextureMinResidentMip(handle), 1u);
            EXPECT_TRUE(manager.uploadTextureMip(handle, 0u, gp::ConstVectorView<UInt8>(mip0.data(), mip0.size())));
            EXPECT_EQ(manager.getTextureMinResidentMip(handle), 0u);

            const GpuTexture* const record = manager.getTextureRecord(handle);
            ASSERT_NE(record, nullptr);
            ASSERT_TRUE(record->texture.isValid());
            EXPECT_EQ(record->texture->getDesc().dimension, expected.texture);
            ASSERT_TRUE(record->residentView.isValid());
            EXPECT_EQ(record->residentView->getDesc().texture.srv.dimension, expected.view);
            EXPECT_TRUE(manager.getBindlessTable().isRegistered(handle));

            // A layer short of the whole mip is refused.
            EXPECT_FALSE(
                manager.uploadTextureMip(handle, 0u, gp::ConstVectorView<UInt8>(mip0.data(), mip0.size() - 4u))
            );
        }
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GpuResourceManagerTest, SetTextureMinResidentMipOnlyWidensTheView)
{
    {
        GpuResourceManager manager(makeTestPoolDesc());

        const gp::ConstVectorView<UInt8> mips[2]{};
        TextureUploadDesc desc{};
        desc.debugName = "Hooked";
        desc.layout.width = 2u;
        desc.layout.height = 2u;
        desc.layout.format = math::PixelFormat::R8G8B8A8_UNorm;
        desc.layout.mipCount = 2u;
        desc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(mips, 2u);

        const TextureHandle handle = manager.createTexture(desc);
        ASSERT_TRUE(handle.isValid());
        EXPECT_FALSE(manager.getTextureRecord(handle)->residentView.isValid());   // Nothing resident yet.

        manager.setTextureMinResidentMip(handle, 1u);
        const rhi::view::ShaderResourceView* const coarse = manager.getTextureRecord(handle)->residentView.get();
        ASSERT_NE(coarse, nullptr);
        EXPECT_TRUE(manager.getBindlessTable().isRegistered(handle));

        manager.setTextureMinResidentMip(handle, 1u);   // Same mip: no new view.
        EXPECT_EQ(manager.getTextureRecord(handle)->residentView.get(), coarse);

        manager.setTextureMinResidentMip(handle, 0u);
        EXPECT_NE(manager.getTextureRecord(handle)->residentView.get(), coarse);
        EXPECT_EQ(manager.getPendingReleaseCount(), 1u);                  // The coarse view waits for in-flight frames.

        manager.setTextureMinResidentMip(TextureHandle::invalid(), 0u);   // Stale handle: no-op.
        EXPECT_EQ(manager.getPendingReleaseCount(), 1u);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GpuResourceManagerTest, MaterialsResolveToDefaultOnceReleased)
{
    GpuResourceManager manager(makeTestPoolDesc());

    MaterialDesc desc{};
    desc.roughnessFactor = 0.25f;
    desc.baseColorTexture = manager.getFallbackTexture(FallbackTexture::Black);
    const MaterialHandle handle = manager.createMaterial(desc);
    ASSERT_TRUE(handle.isValid());
    EXPECT_FLOAT_EQ(manager.getMaterial(handle).roughnessFactor, 0.25f);
    EXPECT_EQ(manager.getMaterial(handle).baseColorTexture, desc.baseColorTexture);
    EXPECT_EQ(manager.getMaterialIndex(manager.getDefaultMaterial()), 0u);
    EXPECT_GT(manager.getMaterialIndex(handle), 0u);

    manager.release(handle);
    EXPECT_EQ(&manager.getMaterial(handle), &manager.getMaterial(manager.getDefaultMaterial()));
    EXPECT_EQ(manager.getMaterialIndex(handle), 0u);
    EXPECT_FLOAT_EQ(manager.getMaterial(handle).roughnessFactor, 1.0f);
}

TEST_F(GpuResourceManagerTest, GpuMaterialPackingCapturesExtendedPathTracingFieldsAndFallbacks)
{
    {
        GpuResourceManager manager(makeTestPoolDesc());
        UInt8 pixel[4]{ 255u, 128u, 64u, 255u };
        const gp::ConstVectorView<UInt8> mip(pixel, sizeof(pixel));
        TextureUploadDesc texDesc{};
        texDesc.debugName = "MatTex";
        texDesc.layout.width = 1u;
        texDesc.layout.height = 1u;
        texDesc.layout.format = math::PixelFormat::R8G8B8A8_UNorm;
        texDesc.layout.mipCount = 1u;
        texDesc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(&mip, 1u);

        const TextureHandle baseTex = manager.createTexture(texDesc);
        const TextureHandle emissiveTex = manager.createTexture(texDesc);
        const TextureHandle transmissionTex = manager.createTexture(texDesc);
        const TextureHandle clearcoatNormalTex = manager.createTexture(texDesc);
        ASSERT_TRUE(
            baseTex.isValid() && emissiveTex.isValid() && transmissionTex.isValid() && clearcoatNormalTex.isValid()
        );

        MaterialDesc desc{};
        desc.baseColorTexture = baseTex;
        desc.emissiveTexture = emissiveTex;
        desc.transmissionTexture = transmissionTex;
        desc.clearcoatNormalTexture = clearcoatNormalTex;
        desc.baseColorFactor[0] = 0.8f;
        desc.baseColorFactor[3] = 0.9f;
        desc.emissiveFactor[1] = 2.5f;
        desc.metallicFactor = 0.2f;
        desc.roughnessFactor = 0.35f;
        desc.alphaCutoff = 0.5f;
        desc.normalScale = 1.25f;
        desc.occlusionStrength = 0.75f;
        desc.transmissionFactor = 0.6f;
        desc.ior = 1.45f;
        desc.clearcoatFactor = 0.85f;
        desc.clearcoatRoughnessFactor = 0.15f;
        desc.isDoubleSided = true;

        const GpuMaterial packed = manager.packMaterial(desc);
        EXPECT_FLOAT_EQ(packed.baseColorFactor[0], 0.8f);
        EXPECT_FLOAT_EQ(packed.baseColorFactor[3], 0.9f);
        EXPECT_FLOAT_EQ(packed.emissiveOcclusion[1], 2.5f);
        EXPECT_FLOAT_EQ(packed.emissiveOcclusion[3], 0.75f);
        EXPECT_FLOAT_EQ(packed.materialParams[0], 0.2f);
        EXPECT_FLOAT_EQ(packed.materialParams[1], 0.35f);
        EXPECT_FLOAT_EQ(packed.materialParams[2], 0.5f);
        EXPECT_FLOAT_EQ(packed.materialParams[3], 1.25f);
        EXPECT_FLOAT_EQ(packed.transmissionClearcoat[0], 0.6f);
        EXPECT_FLOAT_EQ(packed.transmissionClearcoat[1], 1.45f);
        EXPECT_FLOAT_EQ(packed.transmissionClearcoat[2], 0.85f);
        EXPECT_FLOAT_EQ(packed.transmissionClearcoat[3], 0.15f);

        const BindlessTable& bindless = manager.getBindlessTable();
        EXPECT_EQ(packed.textures0[0], bindless.getTextureIndex(baseTex, FallbackTexture::White));
        EXPECT_EQ(packed.textures0[1], bindless.getFallbackIndex(FallbackTexture::White));
        EXPECT_EQ(packed.textures0[2], bindless.getFallbackIndex(FallbackTexture::FlatNormal));
        EXPECT_EQ(packed.textures0[3], bindless.getFallbackIndex(FallbackTexture::White));
        EXPECT_EQ(packed.textures1[0], bindless.getTextureIndex(emissiveTex, FallbackTexture::White));
        EXPECT_EQ(packed.textures1[1], bindless.getTextureIndex(transmissionTex, FallbackTexture::White));
        EXPECT_EQ(packed.textures1[2], bindless.getFallbackIndex(FallbackTexture::White));
        EXPECT_EQ(packed.textures1[3], bindless.getFallbackIndex(FallbackTexture::White));
        EXPECT_EQ(
            packed.textures2AndFlags[0], bindless.getTextureIndex(clearcoatNormalTex, FallbackTexture::FlatNormal)
        );

        const GpuMaterialFlags flags = static_cast<GpuMaterialFlags>(packed.textures2AndFlags[1]);
        EXPECT_NE(flags & GpuMaterialFlags::DoubleSided, GpuMaterialFlags::None);
        EXPECT_NE(flags & GpuMaterialFlags::AlphaMasked, GpuMaterialFlags::None);
        EXPECT_NE(flags & GpuMaterialFlags::HasEmissive, GpuMaterialFlags::None);
        EXPECT_NE(flags & GpuMaterialFlags::HasTransmission, GpuMaterialFlags::None);
        EXPECT_NE(flags & GpuMaterialFlags::HasClearcoat, GpuMaterialFlags::None);
        EXPECT_EQ(flags & GpuMaterialFlags::HasSheen, GpuMaterialFlags::None);
        EXPECT_EQ(flags & GpuMaterialFlags::HasAnisotropy, GpuMaterialFlags::None);
        EXPECT_EQ(flags & GpuMaterialFlags::HasThinFilm, GpuMaterialFlags::None);
        EXPECT_EQ(flags & GpuMaterialFlags::HasDualSpecular, GpuMaterialFlags::None);
        EXPECT_EQ(flags & GpuMaterialFlags::HasSubsurface, GpuMaterialFlags::None);

        // Layered closures land on the third cache line, each with the flag that selects the multi-closure tier.
        MaterialDesc layered{};
        layered.sheenColorFactor[0] = 0.5f;
        layered.sheenRoughnessFactor = 0.3f;
        layered.anisotropyStrength = 1.5f;
        layered.anisotropyRotation = 0.25f;
        layered.secondSpecularRoughness = 0.6f;
        layered.secondSpecularWeight = 0.4f;
        layered.thinFilmFactor = 1.0f;
        layered.thinFilmThickness = 350.0f;
        layered.thinFilmIor = 1.4f;
        layered.subsurfaceMeanFreePath[2] = 0.01f;
        layered.subsurfaceProfileId = 3u;
        const GpuMaterial layeredPacked = manager.packMaterial(layered);
        EXPECT_FLOAT_EQ(layeredPacked.closureSheen[0], 0.5f);
        EXPECT_FLOAT_EQ(layeredPacked.closureSheen[3], 0.3f);
        EXPECT_FLOAT_EQ(layeredPacked.closureSpecular[0], 1.0f);
        EXPECT_FLOAT_EQ(layeredPacked.closureSpecular[1], 0.25f);
        EXPECT_FLOAT_EQ(layeredPacked.closureSpecular[2], 0.6f);
        EXPECT_FLOAT_EQ(layeredPacked.closureSpecular[3], 0.4f);
        EXPECT_FLOAT_EQ(layeredPacked.closureThinFilm[1], 350.0f);
        EXPECT_FLOAT_EQ(layeredPacked.closureThinFilm[2], 1.4f);
        EXPECT_FLOAT_EQ(layeredPacked.closureSubsurface[2], 0.01f);
        EXPECT_FLOAT_EQ(layeredPacked.closureSubsurface[3], 3.0f);
        const UInt32 layeredFlags = layeredPacked.textures2AndFlags[1];
        EXPECT_EQ(
            layeredFlags & kGpuMaterialLayeredClosureFlags,
            kGpuMaterialLayeredClosureFlags & ~static_cast<UInt32>(GpuMaterialFlags::HasClearcoat)
        );
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GpuResourceManagerTest, MaterialSlotsAreDeferredRecycledAndRevisionTracksTextureResidency)
{
    {
        GpuResourceManager manager(makeTestPoolDesc());

        const MaterialHandle matA = manager.createMaterial(MaterialDesc{});
        const UInt32 slotA = manager.getMaterialIndex(matA);
        ASSERT_GT(slotA, 0u);

        manager.release(matA);
        EXPECT_EQ(manager.getMaterialIndex(matA), 0u);

        // Released slot stays reserved while in-flight frames may still reference it.
        advanceFrames(manager, rdg::kMaxFramesInFlight - 1u);
        const MaterialHandle matB = manager.createMaterial(MaterialDesc{});
        EXPECT_NE(manager.getMaterialIndex(matB), slotA);

        manager.advanceFrame();
        const MaterialHandle matC = manager.createMaterial(MaterialDesc{});
        EXPECT_EQ(manager.getMaterialIndex(matC), slotA);

        // Streaming a texture's first mip registers it in `BindlessTable` and bumps `getMaterialTableRevision()`.
        const gp::ConstVectorView<UInt8> emptyMip{};
        TextureUploadDesc unresidentDesc{};
        unresidentDesc.debugName = "StreamedTex";
        unresidentDesc.layout.width = 1u;
        unresidentDesc.layout.height = 1u;
        unresidentDesc.layout.format = math::PixelFormat::R8G8B8A8_UNorm;
        unresidentDesc.layout.mipCount = 1u;
        unresidentDesc.mips = gp::ConstVectorView<gp::ConstVectorView<UInt8>>(&emptyMip, 1u);

        const TextureHandle streamed = manager.createTexture(unresidentDesc);
        ASSERT_TRUE(streamed.isValid());
        EXPECT_FALSE(manager.getBindlessTable().isRegistered(streamed));
        const UInt32 whiteFallbackIdx = manager.getBindlessTable().getFallbackIndex(FallbackTexture::White);
        EXPECT_EQ(manager.getTextureBindlessIndex(streamed, FallbackTexture::White), whiteFallbackIdx);

        const UInt64 revisionBeforeResidency = manager.getMaterialTableRevision();
        manager.setTextureMinResidentMip(streamed, 0u);
        EXPECT_TRUE(manager.getBindlessTable().isRegistered(streamed));
        EXPECT_NE(manager.getTextureBindlessIndex(streamed, FallbackTexture::White), whiteFallbackIdx);
        EXPECT_GT(manager.getMaterialTableRevision(), revisionBeforeResidency);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

TEST_F(GpuResourceManagerTest, CreateAndPopulateMeshUploadClusterDagMetadataAndRebaseOffsets)
{
    {
        GeometryPoolDesc poolDesc = makeTestPoolDesc();
        poolDesc.capacities[static_cast<UInt32>(GeometryArena::ClusterNode)] = 32u;
        poolDesc.capacities[static_cast<UInt32>(GeometryArena::ClusterGroup)] = 32u;
        GpuResourceManager manager(poolDesc);

        const auto attachDag = [](TriangleMesh& mesh,
                                  rendercore::ClusterHierarchyNode(&nodes)[2],
                                  rendercore::ClusterGroup(&groups)[2],
                                  rendercore::Meshlet(&clusters)[2],
                                  rendercore::MeshletBounds(&bounds)[2],
                                  UInt32(&sourceGroups)[2],
                                  UInt32(&vertices)[6],
                                  UInt8(&triangles)[8]) -> void
        {
            nodes[0].childOffset = 1u;
            nodes[0].childCount = 1u;
            nodes[0].flags = rendercore::ClusterHierarchyNodeFlags::None;
            nodes[1].childOffset = 0u;
            nodes[1].childCount = 2u;
            nodes[1].flags = rendercore::ClusterHierarchyNodeFlags::Leaf;

            groups[0].firstCluster = 0u;
            groups[0].clusterCount = 1u;
            groups[0].parentError = 0.5f;
            groups[1].firstCluster = 1u;
            groups[1].clusterCount = 1u;
            groups[1].parentError = rendercore::kClusterDagInfiniteError;

            clusters[0].vertexOffset = 0u;
            clusters[0].triangleOffset = 0u;
            clusters[0].vertexCount = 3u;
            clusters[0].triangleCount = 1u;
            clusters[1].vertexOffset = 3u;
            clusters[1].triangleOffset = 4u;
            clusters[1].vertexCount = 3u;
            clusters[1].triangleCount = 1u;

            sourceGroups[0] = kClusterDagLeafSourceGroup;
            sourceGroups[1] = 0u;

            for (UInt32 i = 0u; i < 6u; ++i)
            {
                vertices[i] = i % 3u;
            }
            triangles[0] = 0u;
            triangles[1] = 1u;
            triangles[2] = 2u;
            triangles[4] = 0u;
            triangles[5] = 1u;
            triangles[6] = 2u;

            mesh.desc.dagHeader.nodeCount = 2u;
            mesh.desc.dagHeader.groupCount = 2u;
            mesh.desc.dagHeader.clusterCount = 2u;
            mesh.desc.dagHeader.rootNodeIndex = 0u;
            mesh.desc.dagHeader.rootGroupIndex = 1u;
            mesh.desc.dagNodes = gp::ConstVectorView<rendercore::ClusterHierarchyNode>(nodes, 2u);
            mesh.desc.dagGroups = gp::ConstVectorView<rendercore::ClusterGroup>(groups, 2u);
            mesh.desc.dagClusters = gp::ConstVectorView<rendercore::Meshlet>(clusters, 2u);
            mesh.desc.dagClusterBounds = gp::ConstVectorView<rendercore::MeshletBounds>(bounds, 2u);
            mesh.desc.dagClusterSourceGroups = gp::ConstVectorView<UInt32>(sourceGroups, 2u);
            mesh.desc.dagClusterVertices = gp::ConstVectorView<UInt32>(vertices, 6u);
            mesh.desc.dagClusterTriangles = gp::ConstVectorView<UInt8>(triangles, 8u);
        };

        TriangleMesh first{};
        rendercore::ClusterHierarchyNode nodesA[2]{};
        rendercore::ClusterGroup groupsA[2]{};
        rendercore::Meshlet clustersA[2]{};
        rendercore::MeshletBounds boundsA[2]{};
        UInt32 sourceGroupsA[2]{};
        UInt32 verticesA[6]{};
        UInt8 trianglesA[8]{};
        attachDag(first, nodesA, groupsA, clustersA, boundsA, sourceGroupsA, verticesA, trianglesA);

        const MeshHandle meshA = manager.createMesh(first.desc);
        ASSERT_TRUE(meshA.isValid());
        const GpuMesh& gpuA = manager.getMesh(meshA);
        EXPECT_TRUE(gpuA.hasClusterDag());
        EXPECT_EQ(gpuA.dagRootNodeIndex, 0u);
        EXPECT_EQ(gpuA.dagNodeCount, 2u);
        EXPECT_EQ(gpuA.dagGroupCount, 2u);
        EXPECT_EQ(gpuA.dagClusterOffset, 0u);
        EXPECT_EQ(gpuA.dagClusterCount, 2u);

        // The CPU LOD table the ray tracing cut is picked from: leaf errors come from the owning groups.
        ASSERT_EQ(gpuA.dagClusters.size(), 2u);
        EXPECT_FLOAT_EQ(gpuA.dagClusters[0].selfError, 0.0f);
        EXPECT_FLOAT_EQ(gpuA.dagClusters[0].parentError, 0.5f);
        EXPECT_FLOAT_EQ(gpuA.dagClusters[1].selfError, 0.5f);
        EXPECT_FLOAT_EQ(gpuA.dagClusters[1].parentError, rendercore::kClusterDagInfiniteError);
        EXPECT_EQ(gpuA.dagClusters[0].lod0Section, 0u);
        EXPECT_EQ(gpuA.dagClusters[1].triangleCount, 1u);

        // Second mesh via async `populateMesh` + `GpuUploader` gets non-overlapping DAG ranges.
        GpuUploaderDesc uploaderDesc{};
        uploaderDesc.resources = &manager;
        GpuUploader uploader(uploaderDesc);
        const MeshHandle meshB = manager.createPlaceholderMesh();
        ASSERT_TRUE(meshB.isValid());
        const UploadTicket ticket = manager.populateMesh(meshB, first.desc, uploader);
        ASSERT_NE(ticket, kInvalidUploadTicket);
        static_cast<void>(uploader.flushFrame());
        manager.setMeshReady(meshB, true);

        const GpuMesh& gpuB = manager.getMesh(meshB);
        EXPECT_TRUE(gpuB.hasClusterDag());
        EXPECT_EQ(gpuB.dagRootNodeIndex, 2u);
        EXPECT_EQ(gpuB.dagNodeCount, 2u);
        EXPECT_EQ(gpuB.dagGroupCount, 2u);
        EXPECT_EQ(gpuB.dagClusterOffset, 2u);
        EXPECT_EQ(gpuB.dagClusterCount, 2u);
        EXPECT_EQ(gpuB.dagClusters.size(), 2u);

        // Malformed DAG header (mismatched node count) is rejected without leaking pool space.
        TriangleMesh bad{};
        attachDag(bad, nodesA, groupsA, clustersA, boundsA, sourceGroupsA, verticesA, trianglesA);
        bad.desc.dagHeader.nodeCount = 99u;
        EXPECT_FALSE(manager.createMesh(bad.desc).isValid());
        EXPECT_EQ(manager.getGeometryPool().getStorageReport(GeometryArena::ClusterNode).totalFreeSpace, 32u - 4u);

        // Deferred release returns DAG arena space after `kMaxFramesInFlight`.
        manager.release(meshA);
        manager.release(meshB);
        advanceFrames(manager, rdg::kMaxFramesInFlight);
        EXPECT_EQ(manager.getGeometryPool().getStorageReport(GeometryArena::ClusterNode).totalFreeSpace, 32u);
        EXPECT_EQ(manager.getGeometryPool().getStorageReport(GeometryArena::ClusterGroup).totalFreeSpace, 32u);
    }
    EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u);
}

}   // namespace gp::renderer::tests
