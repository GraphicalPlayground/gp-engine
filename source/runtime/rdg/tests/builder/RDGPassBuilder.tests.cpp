// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGBuilder.hpp"
#include "diagnostics/Assert.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "resources/BufferCreateDesc.hpp"
#include "resources/TextureCreateDesc.hpp"
#include <gtest/gtest.h>

namespace gp::rdg::tests
{

namespace
{

using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;
using rhi::resource::ExclusiveDepthStencil;
using rhi::sync::ResourceAccess;
using rhi::sync::SubresourceRange;

/// @brief Redirects `GP_CHECKF` failures into a counter so misuse paths can be asserted without aborting.
struct ScopedAssertCapture final
{
    static inline gp::UInt32 s_hitCount{ 0u };

    gp::diagnostics::AssertHandlerFn m_previous{ nullptr };

    ScopedAssertCapture() noexcept
    {
        s_hitCount = 0u;
        m_previous = gp::diagnostics::setAssertHandler(&ScopedAssertCapture::handleAssert);
    }

    ~ScopedAssertCapture() noexcept
    {
        static_cast<void>(gp::diagnostics::setAssertHandler(m_previous));
    }

    static gp::diagnostics::AssertAction handleAssert(const gp::diagnostics::AssertContext&) noexcept
    {
        ++s_hitCount;
        return gp::diagnostics::AssertAction::Continue;
    }
};

/// @brief Counts constructions and destructions of non-trivial pass payload members.
struct LifecycleTracker
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void reset() noexcept
    {
        s_constructCount = 0;
        s_destructCount = 0;
    }

    gp::Int32 value{ 0 };

    LifecycleTracker() noexcept
    {
        ++s_constructCount;
    }

    LifecycleTracker(const LifecycleTracker& other) noexcept
        : value(other.value)
    {
        ++s_constructCount;
    }

    LifecycleTracker(LifecycleTracker&& other) noexcept
        : value(other.value)
    {
        ++s_constructCount;
    }

    ~LifecycleTracker() noexcept
    {
        ++s_destructCount;
    }
};

struct PodPassData
{
    RDGTextureHandle output{};
    gp::UInt32 dispatchSize{ 0u };
};

struct NonTrivialPassData
{
    LifecycleTracker tracker{};
};

static_assert(gp::concepts::IsTriviallyDestructible<PodPassData>);
static_assert(!gp::concepts::IsTriviallyDestructible<NonTrivialPassData>);

[[nodiscard]] rhi::resource::TextureDesc makeTextureDesc(const rhi::PixelFormat format) noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("Texture", 256, 256, format);
}

[[nodiscard]] rhi::resource::BufferDesc makeBufferDesc() noexcept
{
    return rhi::resource::BufferCreateDesc::create(
        "Buffer",
        4096u,
        16u,
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess
    );
}

/// @brief Checks that `ptr` lies inside the test arena storage.
[[nodiscard]] bool isInside(const void* const ptr, const gp::Byte* const storage, const gp::USize size) noexcept
{
    const gp::Byte* const bytes = static_cast<const gp::Byte*>(ptr);
    return bytes >= storage && bytes < storage + size;
}

const auto kNoopExecute = [](const RDGPassExecutionContext&, const PodPassData&) -> void
{
};

class RDGPassBuilderTest : public ::testing::Test
{
protected:
    alignas(64) gp::Byte m_arenaStorage[64 * 1024]{};
    gp::memory::LinearAllocator m_arena{ m_arenaStorage, sizeof(m_arenaStorage), "RDGPassBuilderTest" };
    RDGBuilder m_builder;

    virtual void SetUp() override
    {
        m_builder.beginGraph(m_arena, 1ULL);
    }

    virtual void TearDown() override
    {
        m_builder.endGraph();
    }
};

}   // namespace

TEST_F(RDGPassBuilderTest, PodPayloadLivesInArenaAndNeedsNoDestroy)
{
    const RDGTextureHandle texture = m_builder.createTexture("Out", makeTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm));

    const RDGPassHandle pass = m_builder.addPass<PodPassData>(
        "Compute",
        RDGPassFlags::Compute,
        [texture](RDGPassBuilder& builder, PodPassData& data) -> void
    {
        EXPECT_EQ(data.dispatchSize, 0u);   // value-initialized before setup
        data.output = texture;
        data.dispatchSize = 64u;
        EXPECT_TRUE(builder.writeTexture(texture));
    },
        kNoopExecute
    );

    ASSERT_TRUE(pass.isValid());
    EXPECT_EQ(m_builder.getPassCount(), 1u);
    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, gp::Name("Compute"));
    EXPECT_EQ(node->flags, RDGPassFlags::Compute);
    EXPECT_FALSE(node->hasValidationError);
    EXPECT_NE(node->executeFn, nullptr);
    EXPECT_EQ(node->destroyPayloadFn, nullptr);
    EXPECT_TRUE(isInside(node->payload, m_arenaStorage, sizeof(m_arenaStorage)));

    const PodPassData* const data = static_cast<const PodPassData*>(node->passData);
    ASSERT_NE(data, nullptr);
    EXPECT_EQ(data->output, texture);
    EXPECT_EQ(data->dispatchSize, 64u);

    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_TRUE(node->reads.isEmpty());
    EXPECT_TRUE(isInside(node->writes.data(), m_arenaStorage, sizeof(m_arenaStorage)));
    EXPECT_EQ(node->writes[0].access, ResourceAccess::UAVCompute);
    EXPECT_EQ(node->writes[0].resourceKind, RDGResourceKind::Texture);
    EXPECT_EQ(node->writes[0].resourceIndex, texture.getIndex());
}

TEST_F(RDGPassBuilderTest, NonTrivialPayloadAndCapturesDestroyedOnEndGraph)
{
    LifecycleTracker::reset();
    {
        LifecycleTracker captured{};
        captured.value = 7;
        const gp::Int32 constructsBefore = LifecycleTracker::s_constructCount;

        const RDGPassHandle pass = m_builder.addPass<NonTrivialPassData>(
            "NonTrivial",
            RDGPassFlags::NeverCull,
            [](RDGPassBuilder&, NonTrivialPassData& data) -> void
        {
            data.tracker.value = 42;
        },
            [captured](const RDGPassExecutionContext&, const NonTrivialPassData&) -> void
        {
            static_cast<void>(captured);
        }
        );
        ASSERT_TRUE(pass.isValid());

        const RDGPassNode* const node = m_builder.getPassNode(pass);
        ASSERT_NE(node, nullptr);
        EXPECT_NE(node->destroyPayloadFn, nullptr);
        EXPECT_EQ(static_cast<const NonTrivialPassData*>(node->passData)->tracker.value, 42);

        // Pass data + the lambda capture are now live in the arena payload.
        const gp::Int32 arenaLive = (LifecycleTracker::s_constructCount - constructsBefore);
        EXPECT_GE(arenaLive, 2);
        const gp::Int32 destructsBeforeEnd = LifecycleTracker::s_destructCount;

        m_builder.endGraph();
        EXPECT_EQ(m_builder.getPassCount(), 0u);
        EXPECT_EQ(LifecycleTracker::s_destructCount - destructsBeforeEnd, 2);
    }
    EXPECT_EQ(LifecycleTracker::s_constructCount, LifecycleTracker::s_destructCount);
}

TEST_F(RDGPassBuilderTest, RasterPassPopulatesRenderPassInfo)
{
    const RDGTextureHandle color0 =
        m_builder.createTexture("Color0", makeTextureDesc(rhi::PixelFormat::R16G16B16A16_Float));
    const RDGTextureHandle color1 =
        m_builder.createTexture("Color1", makeTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm));
    const RDGTextureHandle resolve =
        m_builder.createTexture("Resolve", makeTextureDesc(rhi::PixelFormat::R16G16B16A16_Float));
    const RDGTextureHandle depth =
        m_builder.createTexture("Depth", makeTextureDesc(rhi::PixelFormat::D32_Float_S8_UInt));

    const RDGPassHandle pass = m_builder.addPass<PodPassData>(
        "GBuffer",
        RDGPassFlags::Raster,
        [color0, color1, resolve, depth](RDGPassBuilder& builder, PodPassData&) -> void
    {
        EXPECT_TRUE(builder.writeRenderTarget(
            0u, color0, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store, 0u, 0xFFFFFFFFu, resolve
        ));
        EXPECT_TRUE(builder.writeRenderTarget(
            1u, color1, RenderTargetLoadAction::Load, RenderTargetStoreAction::NoAction, 1u, 2u
        ));
        EXPECT_TRUE(builder.writeDepthStencil(
            depth,
            RenderTargetLoadAction::Clear,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::Load,
            RenderTargetStoreAction::NoAction,
            ExclusiveDepthStencil::kDepthWriteStencilRead
        ));
    },
        kNoopExecute
    );

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_FALSE(node->hasValidationError);

    const rhi::command::RenderPassInfo& info = node->renderPassInfo;
    EXPECT_EQ(
        info.colorRenderTargets[0].action,
        rhi::command::makeRenderTargetActions(RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
    );
    EXPECT_EQ(info.colorRenderTargets[0].arraySlice, -1);
    EXPECT_EQ(info.colorRenderTargets[0].mipIndex, 0u);
    EXPECT_EQ(
        info.colorRenderTargets[1].action,
        rhi::command::makeRenderTargetActions(RenderTargetLoadAction::Load, RenderTargetStoreAction::NoAction)
    );
    EXPECT_EQ(info.colorRenderTargets[1].mipIndex, 1u);
    EXPECT_EQ(info.colorRenderTargets[1].arraySlice, 2);
    EXPECT_EQ(info.colorRenderTargets[0].renderTarget, nullptr);   // bound at compile time
    EXPECT_EQ(
        info.depthStencilRenderTarget.action,
        rhi::command::makeDepthStencilTargetActions(
            rhi::command::makeRenderTargetActions(RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store),
            rhi::command::makeRenderTargetActions(RenderTargetLoadAction::Load, RenderTargetStoreAction::NoAction)
        )
    );
    EXPECT_EQ(info.depthStencilRenderTarget.exclusiveDepthStencil, ExclusiveDepthStencil::kDepthWriteStencilRead);

    EXPECT_EQ(node->colorTargets[0], color0);
    EXPECT_EQ(node->colorTargets[1], color1);
    EXPECT_FALSE(node->colorTargets[2].isValid());
    EXPECT_EQ(node->colorResolveTargets[0], resolve);
    EXPECT_FALSE(node->colorResolveTargets[1].isValid());
    EXPECT_EQ(node->depthStencilTarget, depth);

    // Writes: RTV0, ResolveDst, RTV1 (mip 1 / slice 2), depth plane. Reads: stencil plane.
    ASSERT_EQ(node->writes.size(), 4u);
    EXPECT_EQ(node->writes[0].access, ResourceAccess::RTV);
    EXPECT_EQ(node->writes[0].flags, RDGEdgeFlags::RenderTarget);
    EXPECT_EQ(node->writes[1].access, ResourceAccess::ResolveDst);
    EXPECT_EQ(node->writes[1].resourceIndex, resolve.getIndex());
    EXPECT_EQ(node->writes[2].subresource.mipIndex, 1u);
    EXPECT_EQ(node->writes[2].subresource.arraySlice, 2u);
    EXPECT_EQ(node->writes[3].access, ResourceAccess::DSVRead | ResourceAccess::DSVWrite);
    EXPECT_EQ(node->writes[3].subresource.planeSlice, SubresourceRange::kDepthPlaneSlice);
    EXPECT_EQ(node->writes[3].flags, RDGEdgeFlags::DepthStencil);
    ASSERT_EQ(node->reads.size(), 1u);
    EXPECT_EQ(node->reads[0].access, ResourceAccess::DSVRead);
    EXPECT_EQ(node->reads[0].subresource.planeSlice, SubresourceRange::kStencilPlaneSlice);
}

TEST_F(RDGPassBuilderTest, DepthOnlyFormatSkipsStencilPlane)
{
    const RDGTextureHandle depth = m_builder.createTexture("Depth", makeTextureDesc(rhi::PixelFormat::D32_Float));

    const RDGPassHandle pass = m_builder.addPass<PodPassData>(
        "DepthPrepass",
        RDGPassFlags::Raster,
        [depth](RDGPassBuilder& builder, PodPassData&) -> void
    {
        EXPECT_TRUE(builder.writeDepthStencil(
            depth,
            RenderTargetLoadAction::Clear,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            ExclusiveDepthStencil::kDepthWriteStencilRead
        ));
    },
        kNoopExecute
    );

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->writes.size(), 1u);
    EXPECT_TRUE(node->reads.isEmpty());
}

TEST_F(RDGPassBuilderTest, BufferIndirectAndAccelStructEdges)
{
    const RDGBufferHandle args = m_builder.createBuffer("Args", makeBufferDesc());
    const RDGBufferHandle instances = m_builder.createBuffer("Instances", makeBufferDesc());

    // Never dereferenced: the setup phase only records the pointer.
    alignas(16) gp::Byte fakeStorage[16]{};
    rhi::resource::RayTracingAccelerationStructure* const fakeTlas =
        reinterpret_cast<rhi::resource::RayTracingAccelerationStructure*>(fakeStorage);
    const RDGAccelStructHandle tlas = m_builder.importExternalAccelStruct("TLAS", fakeTlas, ResourceAccess::BVHRead);

    const RDGPassHandle pass = m_builder.addPass<PodPassData>(
        "TraceRays",
        RDGPassFlags::RayTracing,
        [args, instances, tlas](RDGPassBuilder& builder, PodPassData&) -> void
    {
        EXPECT_TRUE(builder.useIndirectArgsBuffer(args));
        EXPECT_TRUE(builder.readBuffer(instances, ResourceAccess::SRVCompute));
        EXPECT_TRUE(builder.writeAccelerationStructure(tlas));
    },
        kNoopExecute
    );

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    ASSERT_EQ(node->reads.size(), 2u);
    EXPECT_EQ(node->reads[0].access, ResourceAccess::IndirectArgs);
    EXPECT_EQ(node->reads[0].flags, RDGEdgeFlags::IndirectArgs);
    EXPECT_EQ(node->reads[0].resourceKind, RDGResourceKind::Buffer);
    EXPECT_EQ(node->reads[1].access, ResourceAccess::SRVCompute);
    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(node->writes[0].access, ResourceAccess::BVHWrite);
    EXPECT_EQ(node->writes[0].resourceKind, RDGResourceKind::AccelStruct);
}

TEST_F(RDGPassBuilderTest, DuplicateDeclarationsMergeAndDisjointRangesCoexist)
{
    const RDGTextureHandle texture = m_builder.createTexture("Mips", makeTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm));

    const RDGPassHandle pass = m_builder.addPass<PodPassData>(
        "Downsample",
        RDGPassFlags::Compute,
        [texture](RDGPassBuilder& builder, PodPassData&) -> void
    {
        const SubresourceRange mip0(0u, SubresourceRange::kAllSubresources, SubresourceRange::kAllSubresources);
        const SubresourceRange mip1(1u, SubresourceRange::kAllSubresources, SubresourceRange::kAllSubresources);
        EXPECT_TRUE(builder.readTexture(texture, ResourceAccess::SRVCompute, mip0));
        EXPECT_TRUE(builder.readTexture(texture, ResourceAccess::SRVGraphicsPixel, mip0));   // merged
        EXPECT_TRUE(builder.writeTexture(texture, ResourceAccess::UAVCompute, mip1));
        EXPECT_TRUE(builder.writeTexture(texture, ResourceAccess::UAVCompute, mip1));        // collapsed
    },
        kNoopExecute
    );

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_FALSE(node->hasValidationError);
    ASSERT_EQ(node->reads.size(), 1u);
    EXPECT_EQ(node->reads[0].access, ResourceAccess::SRVCompute | ResourceAccess::SRVGraphicsPixel);
    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(node->writes[0].subresource.mipIndex, 1u);
}

TEST_F(RDGPassBuilderTest, ConflictingAndMalformedDeclarationsAreRejected)
{
    ScopedAssertCapture capture;
    const RDGTextureHandle texture = m_builder.createTexture("Tex", makeTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm));
    const RDGBufferHandle buffer = m_builder.createBuffer("Buf", makeBufferDesc());

    const RDGPassHandle pass = m_builder.addPass<PodPassData>(
        "Bad",
        RDGPassFlags::Compute,
        [texture, buffer](RDGPassBuilder& builder, PodPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(texture, ResourceAccess::SRVCompute));
        EXPECT_FALSE(builder.writeTexture(texture, ResourceAccess::UAVCompute));   // read + write hazard
        EXPECT_TRUE(builder.writeBuffer(buffer, ResourceAccess::UAVCompute));
        EXPECT_FALSE(builder.writeBuffer(buffer, ResourceAccess::CopyDest));       // write + write hazard
        EXPECT_FALSE(builder.readBuffer(buffer, ResourceAccess::SRVCompute));      // write + read hazard
        EXPECT_FALSE(builder.readTexture(texture, ResourceAccess::UAVCompute));    // not a read-only state
        EXPECT_FALSE(builder.writeTexture(texture, ResourceAccess::SRVCompute));   // not a writable state
        EXPECT_FALSE(
            builder.writeRenderTarget(0u, texture, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );   // requires Raster
    },
        kNoopExecute
    );

    EXPECT_EQ(ScopedAssertCapture::s_hitCount, 6u);
    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_TRUE(node->hasValidationError);
    EXPECT_EQ(node->reads.size(), 1u);
    EXPECT_EQ(node->writes.size(), 1u);
}

TEST_F(RDGPassBuilderTest, RenderTargetSlotMisuseIsRejected)
{
    ScopedAssertCapture capture;
    const RDGTextureHandle color = m_builder.createTexture("Color", makeTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm));
    const RDGTextureHandle other = m_builder.createTexture("Other", makeTextureDesc(rhi::PixelFormat::R8G8B8A8_UNorm));
    const RDGTextureHandle depth = m_builder.createTexture("Depth", makeTextureDesc(rhi::PixelFormat::D32_Float));

    const RDGPassHandle pass = m_builder.addPass<PodPassData>(
        "Raster",
        RDGPassFlags::Raster,
        [color, other, depth](RDGPassBuilder& builder, PodPassData&) -> void
    {
        EXPECT_TRUE(
            builder.writeRenderTarget(0u, color, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        EXPECT_FALSE(
            builder.writeRenderTarget(0u, other, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
        EXPECT_FALSE(builder.writeRenderTarget(
            rhi::kMaxSimultaneousRenderTargets, other, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store
        ));
        EXPECT_FALSE(builder.writeDepthStencil(
            depth,
            RenderTargetLoadAction::Load,
            RenderTargetStoreAction::Store,
            RenderTargetLoadAction::NoAction,
            RenderTargetStoreAction::NoAction,
            ExclusiveDepthStencil::kDepthNopStencilNop
        ));
    },
        kNoopExecute
    );

    EXPECT_EQ(ScopedAssertCapture::s_hitCount, 3u);
    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_TRUE(node->hasValidationError);
    EXPECT_EQ(node->colorTargets[0], color);
    EXPECT_FALSE(node->depthStencilTarget.isValid());
}

TEST_F(RDGPassBuilderTest, NestedAddPassAndStaleHandlesAreRejected)
{
    ScopedAssertCapture capture;

    RDGPassHandle nested{};
    const RDGPassHandle outer = m_builder.addPass<PodPassData>(
        "Outer",
        RDGPassFlags::Compute,
        [this, &nested](RDGPassBuilder&, PodPassData&) -> void
    {
        nested = m_builder.addPass<PodPassData>(
            "Inner",
            RDGPassFlags::Compute,
            [](RDGPassBuilder&, PodPassData&) -> void
        {
        },
            kNoopExecute
        );
    },
        kNoopExecute
    );
    EXPECT_TRUE(outer.isValid());
    EXPECT_FALSE(nested.isValid());
    EXPECT_EQ(m_builder.getPassCount(), 1u);
    EXPECT_EQ(ScopedAssertCapture::s_hitCount, 1u);

    // A pass handle from the previous graph must not resolve in the next one.
    m_builder.endGraph();
    m_arena.reset();
    m_builder.beginGraph(m_arena, 2ULL);
    EXPECT_EQ(m_builder.getPassNode(outer), nullptr);
    EXPECT_GE(ScopedAssertCapture::s_hitCount, 2u);
}

}   // namespace gp::rdg::tests
