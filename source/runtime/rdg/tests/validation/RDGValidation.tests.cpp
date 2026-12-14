// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "validation/RDGValidation.hpp"
#include "../support/RDGDeviceTestFixture.hpp"
#include "builder/RDGPass.hpp"
#include "resources/RDGResourceResolver.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "views/ViewDesc.hpp"

namespace gp::rdg::tests
{

namespace
{

using rhi::command::RenderTargetLoadAction;
using rhi::command::RenderTargetStoreAction;
using rhi::sync::ResourceAccess;

/// @brief Pass data for passes that only declare accesses.
struct EmptyPassData
{};

/// @brief What the "Sneaky" pass resolved during execution.
struct ResolvedPointers
{
    rhi::resource::Texture* declaredTexture{ nullptr };
    rhi::resource::Texture* undeclaredTexture{ nullptr };
    rhi::resource::Buffer* undeclaredBuffer{ nullptr };
    rhi::view::UnorderedAccessView* declaredUav{ nullptr };
    rhi::view::UnorderedAccessView* undeclaredUav{ nullptr };
    rhi::view::ShaderResourceView* undeclaredSrv{ nullptr };
    bool hasExecuted{ false };
};

[[nodiscard]] rhi::resource::TextureDesc makeTextureDesc() noexcept
{
    return rhi::resource::TextureCreateDesc::create2D("Texture", 32, 32, rhi::PixelFormat::R8G8B8A8_UNorm)
        .setFlags(
            rhi::resource::TextureCreateFlags::RenderTargetable | rhi::resource::TextureCreateFlags::ShaderResource |
            rhi::resource::TextureCreateFlags::UAV
        );
}

[[nodiscard]] rhi::resource::BufferDesc makeBufferDesc() noexcept
{
    return rhi::resource::BufferCreateDesc::create(
        "Buffer",
        256u,
        4u,
        rhi::resource::BufferUsageFlags::StructuredBuffer | rhi::resource::BufferUsageFlags::UnorderedAccess |
            rhi::resource::BufferUsageFlags::ShaderResource
    );
}

[[nodiscard]] rhi::view::ViewDesc makeTextureUavDesc() noexcept
{
    return rhi::view::ViewDesc::createTextureUAV()
        .setDimension(rhi::resource::TextureDimension::Texture2D)
        .asViewDesc();
}

class RDGValidationTest : public RDGNullDeviceTest
{
protected:
    /// @brief Adds a never-culled compute pass writing `texture` as UAV.
    RDGPassHandle addWriterPass(const char* const name, const RDGTextureHandle texture) noexcept
    {
        return m_builder.addPass<EmptyPassData>(
            name,
            RDGPassFlags::Compute | RDGPassFlags::NeverCull,
            [texture](RDGPassBuilder& builder, EmptyPassData&) -> void
        {
            EXPECT_TRUE(builder.writeTexture(texture, ResourceAccess::UAVCompute));
        },
            [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
        {
        }
        );
    }

    [[nodiscard]] const RDGPassNode& node(const RDGPassHandle pass) const noexcept
    {
        const RDGPassNode* const result = m_builder.getPassNode(pass);
        EXPECT_NE(result, nullptr);
        return *result;
    }
};

}   // namespace

TEST_F(RDGValidationTest, ReadsWritesAndAttachmentsCountAsDeclared)
{
    const RDGTextureHandle sampled = m_builder.createTexture("Sampled", makeTextureDesc());
    const RDGTextureHandle target = m_builder.createTexture("Target", makeTextureDesc());
    const RDGBufferHandle counters = m_builder.createBuffer("Counters", makeBufferDesc());

    const RDGPassHandle compute = m_builder.addPass<EmptyPassData>(
        "Compute",
        RDGPassFlags::Compute,
        [sampled, counters](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.readTexture(sampled, ResourceAccess::SRVCompute));
        EXPECT_TRUE(builder.writeBuffer(counters, ResourceAccess::UAVCompute));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    );
    const RDGPassHandle raster = m_builder.addPass<EmptyPassData>(
        "Raster",
        RDGPassFlags::Raster,
        [target](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(
            builder.writeRenderTarget(0u, target, RenderTargetLoadAction::Clear, RenderTargetStoreAction::Store)
        );
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    );

    EXPECT_TRUE(isResourceDeclaredByPass(node(compute), RDGResourceKind::Texture, sampled.getIndex()));
    EXPECT_TRUE(isResourceDeclaredByPass(node(compute), RDGResourceKind::Buffer, counters.getIndex()));
    EXPECT_FALSE(isResourceDeclaredByPass(node(compute), RDGResourceKind::Texture, target.getIndex()));
    EXPECT_FALSE(isResourceDeclaredByPass(node(compute), RDGResourceKind::AccelStruct, 0u));

    // The render-target binding is an edge, so the attachment counts as declared.
    EXPECT_TRUE(isResourceDeclaredByPass(node(raster), RDGResourceKind::Texture, target.getIndex()));
    EXPECT_FALSE(isResourceDeclaredByPass(node(raster), RDGResourceKind::Texture, sampled.getIndex()));
    EXPECT_FALSE(isResourceDeclaredByPass(node(raster), RDGResourceKind::Buffer, counters.getIndex()));
}

TEST_F(RDGValidationTest, CheckIsSilentForDeclaredResources)
{
    const RDGTextureHandle texture = m_builder.createTexture("Texture", makeTextureDesc());
    const RDGPassHandle pass = addWriterPass("Writer", texture);

    const ScopedCheckCapture capture;
    EXPECT_TRUE(checkResourceDeclaredByPass(m_builder, node(pass), RDGResourceKind::Texture, texture.getIndex()));
    EXPECT_EQ(ScopedCheckCapture::s_hitCount, 0u);
}

TEST_F(RDGValidationTest, CheckReportsUndeclaredResources)
{
    const RDGTextureHandle declared = m_builder.createTexture("Declared", makeTextureDesc());
    const RDGTextureHandle undeclared = m_builder.createTexture("Undeclared", makeTextureDesc());
    const RDGBufferHandle undeclaredBuffer = m_builder.createBuffer("UndeclaredBuffer", makeBufferDesc());
    const RDGPassHandle pass = addWriterPass("Writer", declared);

    const ScopedCheckCapture capture;
    EXPECT_FALSE(checkResourceDeclaredByPass(m_builder, node(pass), RDGResourceKind::Texture, undeclared.getIndex()));
    EXPECT_FALSE(
        checkResourceDeclaredByPass(m_builder, node(pass), RDGResourceKind::Buffer, undeclaredBuffer.getIndex())
    );
#if GP_DO_CHECK
    EXPECT_EQ(ScopedCheckCapture::s_hitCount, 2u);
#endif
}

TEST_F(RDGValidationTest, ForPassBindsTheResolverToOnePass)
{
    const RDGTextureHandle texture = m_builder.createTexture("Texture", makeTextureDesc());
    const RDGPassHandle pass = addWriterPass("Writer", texture);

    const RDGResourceResolver ungated(m_builder);
    EXPECT_EQ(ungated.getPass(), nullptr);

    const RDGResourceResolver gated = ungated.forPass(node(pass));
    EXPECT_EQ(gated.getPass(), &node(pass));
    EXPECT_EQ(gated.forPass(node(pass)).getPass(), &node(pass));
}

TEST_F(RDGValidationTest, UngatedResolverResolvesAnyCompiledResource)
{
    const RDGTextureHandle first = m_builder.createTexture("First", makeTextureDesc());
    const RDGTextureHandle second = m_builder.createTexture("Second", makeTextureDesc());
    static_cast<void>(addWriterPass("First", first));
    static_cast<void>(addWriterPass("Second", second));
    ASSERT_EQ(m_builder.compile(m_pool, rhi::command::getImmediateCommandList()).status, RDGCompileStatus::Success);

    const ScopedCheckCapture capture;
    const RDGResourceResolver ungated(m_builder);
    EXPECT_NE(ungated.getTexture(first), nullptr);
    EXPECT_NE(ungated.getTexture(second), nullptr);
    EXPECT_EQ(ScopedCheckCapture::s_hitCount, 0u);

    ASSERT_TRUE(m_builder.execute(rhi::command::getImmediateCommandList()));
}

TEST_F(RDGValidationTest, PassReadingAnUndeclaredHandleTripsTheCheck)
{
#if !GP_ENABLE_RDG_VALIDATION
    GTEST_SKIP() << "Access gating is compiled out without GP_ENABLE_RDG_VALIDATION.";
#else
    const RDGTextureHandle declared = m_builder.createTexture("Declared", makeTextureDesc());
    const RDGTextureHandle other = m_builder.createTexture("Other", makeTextureDesc());
    const RDGBufferHandle otherBuffer = m_builder.createBuffer("OtherBuffer", makeBufferDesc());
    const RDGUAVHandle declaredUav = m_builder.createUAV(declared, makeTextureUavDesc());
    const RDGUAVHandle otherUav = m_builder.createUAV(other, makeTextureUavDesc());
    const RDGSRVHandle otherSrv = m_builder.createSRV(
        other,
        rhi::view::ViewDesc::createTextureSRV().setDimension(rhi::resource::TextureDimension::Texture2D).asViewDesc()
    );

    // `Other` and `OtherBuffer` are live (another pass writes them), so only the declaration gate can refuse them.
    static_cast<void>(addWriterPass("OwnsOther", other));
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "OwnsOtherBuffer",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [otherBuffer](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeBuffer(otherBuffer, ResourceAccess::UAVCompute));
    },
        [](const RDGPassExecutionContext&, const EmptyPassData&) -> void
    {
    }
    ));

    ResolvedPointers resolved{};
    ResolvedPointers* const out = &resolved;
    static_cast<void>(m_builder.addPass<EmptyPassData>(
        "Sneaky",
        RDGPassFlags::Compute | RDGPassFlags::NeverCull,
        [declared](RDGPassBuilder& builder, EmptyPassData&) -> void
    {
        EXPECT_TRUE(builder.writeTexture(declared, ResourceAccess::UAVCompute));
    },
        [out, declared, other, otherBuffer, declaredUav, otherUav, otherSrv](
            const RDGPassExecutionContext& ctx, const EmptyPassData&
        ) -> void
    {
        out->declaredTexture = ctx.resources.getTexture(declared);
        out->declaredUav = ctx.resources.getUAV(declaredUav);
        out->undeclaredTexture = ctx.resources.getTexture(other);
        out->undeclaredBuffer = ctx.resources.getBuffer(otherBuffer);
        out->undeclaredUav = ctx.resources.getUAV(otherUav);
        out->undeclaredSrv = ctx.resources.getSRV(otherSrv);
        out->hasExecuted = true;
    }
    ));

    const ScopedCheckCapture capture;
    ASSERT_TRUE(executeGraph());

    ASSERT_TRUE(resolved.hasExecuted);
    EXPECT_NE(resolved.declaredTexture, nullptr);
    EXPECT_NE(resolved.declaredUav, nullptr);
    EXPECT_EQ(resolved.undeclaredTexture, nullptr);
    EXPECT_EQ(resolved.undeclaredBuffer, nullptr);
    EXPECT_EQ(resolved.undeclaredUav, nullptr);
    EXPECT_EQ(resolved.undeclaredSrv, nullptr);
    #if GP_DO_CHECK
    EXPECT_EQ(ScopedCheckCapture::s_hitCount, 4u);
    #endif
#endif
}

}   // namespace gp::rdg::tests
