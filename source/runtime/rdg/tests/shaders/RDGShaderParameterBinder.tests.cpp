// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "shaders/RDGShaderParameterBinder.hpp"
#include "../support/RDGDeviceTestFixture.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/ShaderParameters.hpp"
#include "views/ViewDesc.hpp"

namespace gp::rdg::tests
{

namespace
{

using rhi::resource::BufferUsageFlags;
using rhi::shader::ShaderParameterResource;

/// @brief Loose constants of the binder test shader.
struct BinderGlobals
{
    gp::UInt32 count;
    gp::UInt32 offset;
};

GP_BEGIN_SHADER_PARAMS(BinderParams)
GP_CONSTANTS(BinderGlobals, globals)
GP_SRV_BUFFER(gSlot3)
GP_SRV_BUFFER(gSlot4)
GP_UAV_BUFFER(gSlot5)
GP_END_SHADER_PARAMS()

/// @brief Makes a reflected binding record for `name`.
[[nodiscard]] RDGShaderBinding
    makeReflectedBinding(const gp::StringView name, const gp::UInt32 slot, const RDGShaderBindingType type) noexcept
{
    RDGShaderBinding binding{};
    binding.nameHash = hashShaderParameterName(name);
    binding.binding = slot;
    binding.type = type;
    return binding;
}

/// @brief Copy of the batched stream captured inside the execute callback.
struct BoundStream
{
    gp::UInt32 resourceCount{ 0u };
    gp::UInt16 indices[8]{};
    ShaderParameterResource::Type types[8]{};
    gp::UInt32 constantCount{ 0u };
    gp::UInt16 constantBufferIndex{ 0u };
    gp::UInt16 constantByteSize{ 0u };
    bool isComplete{ false };
    bool hasRun{ false };
};

/// @brief Setup-only payload.
struct BinderPassData
{
    gp::UInt32 unused{ 0u };
};

class RDGShaderParameterBinderTest : public RDGNullDeviceTest
{
protected:
    /// @brief Creates a structured buffer readable and writable by shaders.
    [[nodiscard]] RDGBufferHandle createShaderBuffer(const gp::Name name) noexcept
    {
        return m_builder.createBuffer(
            name,
            rhi::resource::BufferCreateDesc::create(
                "BinderBuffer",
                256u,
                16u,
                BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource |
                    BufferUsageFlags::UnorderedAccess
            )
        );
    }

    /// @brief Creates a structured SRV of `buffer`.
    [[nodiscard]] RDGSRVHandle createBufferSRV(const RDGBufferHandle buffer) noexcept
    {
        return m_builder.createSRV(
            buffer,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(16u)
                .asViewDesc()
        );
    }

    /// @brief Creates a structured UAV of `buffer`.
    [[nodiscard]] RDGUAVHandle createBufferUAV(const RDGBufferHandle buffer) noexcept
    {
        return m_builder.createUAV(
            buffer,
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(16u)
                .asViewDesc()
        );
    }

    /// @brief Adds one pass that declares `params` against `bindings`, binds them at execute, and records the stream.
    void addBindingPass(const BinderParams& params, const RDGShaderBindingTable& bindings, BoundStream& out) noexcept
    {
        const RDGShaderBindingTable* const table = &bindings;
        BoundStream* const stream = &out;
        static_cast<void>(m_builder.addPass<BinderPassData>(
            "Bind",
            RDGPassFlags::Compute | RDGPassFlags::NeverCull,
            [params, table](RDGPassBuilder& builder, BinderPassData&) -> void
        {
            EXPECT_TRUE(builder.declareShaderParameters(params, table));
        },
            [params, table, stream](const RDGPassExecutionContext& ctx, const BinderPassData&) -> void
        {
            rhi::shader::BatchedShaderParameters& batched = ctx.cmdList.getScratchShaderParameters();
            batched.reset();
            stream->isComplete = bindShaderParameters(ctx.resources, *table, params, batched);
            stream->resourceCount = static_cast<gp::UInt32>(batched.resourceParameters.size());
            for (gp::UInt32 index = 0u; index < stream->resourceCount && index < 8u; ++index)
            {
                stream->indices[index] = batched.resourceParameters[index].index;
                stream->types[index] = batched.resourceParameters[index].type;
            }
            stream->constantCount = static_cast<gp::UInt32>(batched.parameters.size());
            if (stream->constantCount > 0u)
            {
                stream->constantBufferIndex = batched.parameters[0].bufferIndex;
                stream->constantByteSize = batched.parameters[0].byteSize;
            }
            batched.reset();
            stream->hasRun = true;
        }
        ));
    }
};

}   // namespace

TEST(RDGShaderParameterCompatibilityTest, UnknownBindingTypeAcceptsEveryKind)
{
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::Constants, RDGShaderBindingType::Unknown));
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::TextureUAV, RDGShaderBindingType::Unknown));
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::Sampler, RDGShaderBindingType::Unknown));
}

TEST(RDGShaderParameterCompatibilityTest, EachKindMatchesItsReflectedClass)
{
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::Constants, RDGShaderBindingType::UniformBuffer));
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::BufferSRV, RDGShaderBindingType::ReadOnlyBuffer));
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::BufferSRV, RDGShaderBindingType::StorageBuffer));
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::BufferUAV, RDGShaderBindingType::StorageBuffer));
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::TextureSRV, RDGShaderBindingType::SampledTexture));
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::Texture, RDGShaderBindingType::SampledTexture));
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::TextureUAV, RDGShaderBindingType::StorageTexture));
    EXPECT_TRUE(isShaderParameterCompatible(RDGShaderParameterKind::Sampler, RDGShaderBindingType::Sampler));
}

TEST(RDGShaderParameterCompatibilityTest, MismatchedKindsAreRejected)
{
    EXPECT_FALSE(isShaderParameterCompatible(RDGShaderParameterKind::Constants, RDGShaderBindingType::StorageBuffer));
    EXPECT_FALSE(isShaderParameterCompatible(RDGShaderParameterKind::BufferSRV, RDGShaderBindingType::SampledTexture));
    EXPECT_FALSE(isShaderParameterCompatible(RDGShaderParameterKind::TextureUAV, RDGShaderBindingType::StorageBuffer));
    EXPECT_FALSE(isShaderParameterCompatible(RDGShaderParameterKind::Texture, RDGShaderBindingType::StorageTexture));
    EXPECT_FALSE(isShaderParameterCompatible(RDGShaderParameterKind::Sampler, RDGShaderBindingType::SampledTexture));
    EXPECT_FALSE(
        isShaderParameterCompatible(RDGShaderParameterKind::BufferUAV, RDGShaderBindingType::AccelerationStructure)
    );
}

TEST_F(RDGShaderParameterBinderTest, BindsEachMemberAtTheSlotReflectedForItsName)
{
    BinderParams params{};
    params.globals = BinderGlobals{ 7u, 9u };
    params.gSlot3 = createBufferSRV(createShaderBuffer("A"));
    params.gSlot4 = createBufferSRV(createShaderBuffer("B"));
    params.gSlot5 = createBufferUAV(createShaderBuffer("C"));
    RDGShaderBindingTable bindings{};
    ASSERT_TRUE(
        bindings.addBinding(makeReflectedBinding(kShaderGlobalConstantsName, 0u, RDGShaderBindingType::UniformBuffer))
    );
    ASSERT_TRUE(bindings.addBinding(makeReflectedBinding("gSlot3", 3u, RDGShaderBindingType::ReadOnlyBuffer)));
    ASSERT_TRUE(bindings.addBinding(makeReflectedBinding("gSlot4", 4u, RDGShaderBindingType::ReadOnlyBuffer)));
    ASSERT_TRUE(bindings.addBinding(makeReflectedBinding("gSlot5", 5u, RDGShaderBindingType::StorageBuffer)));
    BoundStream stream{};

    addBindingPass(params, bindings, stream);
    ASSERT_TRUE(executeGraph());

    ASSERT_TRUE(stream.hasRun);
    EXPECT_TRUE(stream.isComplete);
    ASSERT_EQ(stream.resourceCount, 3u);
    EXPECT_EQ(stream.indices[0], 3u);
    EXPECT_EQ(stream.types[0], ShaderParameterResource::Type::ResourceView);
    EXPECT_EQ(stream.indices[1], 4u);
    EXPECT_EQ(stream.indices[2], 5u);
    EXPECT_EQ(stream.types[2], ShaderParameterResource::Type::UnorderedAccessView);
    ASSERT_EQ(stream.constantCount, 1u);
    EXPECT_EQ(stream.constantBufferIndex, 0u);
    EXPECT_EQ(stream.constantByteSize, sizeof(BinderGlobals));
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGShaderParameterBinderTest, StrippedBindingThreeStillBindsFourAndFive)
{
    BinderParams params{};
    params.gSlot4 = createBufferSRV(createShaderBuffer("B"));
    params.gSlot5 = createBufferUAV(createShaderBuffer("C"));
    // The compiler dropped gSlot3 and the loose constants: neither appears in the reflected table.
    RDGShaderBindingTable bindings{};
    ASSERT_TRUE(bindings.addBinding(makeReflectedBinding("gSlot4", 4u, RDGShaderBindingType::ReadOnlyBuffer)));
    ASSERT_TRUE(bindings.addBinding(makeReflectedBinding("gSlot5", 5u, RDGShaderBindingType::StorageBuffer)));
    BoundStream stream{};

    addBindingPass(params, bindings, stream);
    ASSERT_TRUE(executeGraph());

    ASSERT_TRUE(stream.hasRun);
    EXPECT_TRUE(stream.isComplete);
    ASSERT_EQ(stream.resourceCount, 2u);
    EXPECT_EQ(stream.indices[0], 4u);
    EXPECT_EQ(stream.indices[1], 5u);
    EXPECT_EQ(stream.constantCount, 0u);
}

TEST_F(RDGShaderParameterBinderTest, IncompatibleReflectedTypeFailsTheBind)
{
    BinderParams params{};
    params.gSlot3 = createBufferSRV(createShaderBuffer("A"));
    params.gSlot4 = createBufferSRV(createShaderBuffer("B"));
    params.gSlot5 = createBufferUAV(createShaderBuffer("C"));
    RDGShaderBindingTable bindings{};
    ASSERT_TRUE(bindings.addBinding(makeReflectedBinding("gSlot3", 3u, RDGShaderBindingType::ReadOnlyBuffer)));
    ASSERT_TRUE(bindings.addBinding(makeReflectedBinding("gSlot4", 4u, RDGShaderBindingType::ReadOnlyBuffer)));
    // The shader declares a texture where the struct holds a buffer UAV.
    ASSERT_TRUE(bindings.addBinding(makeReflectedBinding("gSlot5", 5u, RDGShaderBindingType::StorageTexture)));
    BoundStream stream{};

    ScopedCheckCapture capture{};
    addBindingPass(params, bindings, stream);
    ASSERT_TRUE(executeGraph());

    ASSERT_TRUE(stream.hasRun);
    EXPECT_FALSE(stream.isComplete);
    EXPECT_EQ(ScopedCheckCapture::s_hitCount, 1u);
    ASSERT_EQ(stream.resourceCount, 2u);
    EXPECT_EQ(stream.indices[0], 3u);
    EXPECT_EQ(stream.indices[1], 4u);
}

}   // namespace gp::rdg::tests
