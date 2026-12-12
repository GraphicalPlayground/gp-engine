// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "dispatch/RDGComputePass.hpp"
#include "../support/RDGDeviceTestFixture.hpp"
#include "shaders/RDGShaderBindingTable.hpp"
#include "shaders/RDGShaderParameterMacros.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "views/ViewDesc.hpp"

namespace gp::rdg::tests
{

namespace
{

using rhi::resource::BufferUsageFlags;
using rhi::sync::ResourceAccess;

GP_BEGIN_SHADER_PARAMS(ComputeTestParams)
GP_CONSTANTS(gp::UInt32, count)
GP_SRV_BUFFER(gInput)
GP_UAV_BUFFER(gOutput)
GP_UAV_BUFFER(gDebug)
GP_END_SHADER_PARAMS()

/// @brief Makes a reflected binding record for `name`.
[[nodiscard]] RDGShaderBinding makeReflectedBinding(const gp::StringView name, const gp::UInt32 slot) noexcept
{
    RDGShaderBinding binding{};
    binding.nameHash = hashShaderParameterName(name);
    binding.binding = slot;
    return binding;
}

/// @brief Reflection of a shader that uses its constants, gInput and gOutput, and had gDebug stripped.
[[nodiscard]] RDGShaderBindingTable makeReflectedTable() noexcept
{
    RDGShaderBindingTable table{};
    static_cast<void>(table.addBinding(makeReflectedBinding(kShaderGlobalConstantsName, 0u)));
    static_cast<void>(table.addBinding(makeReflectedBinding("gInput", 1u)));
    static_cast<void>(table.addBinding(makeReflectedBinding("gOutput", 2u)));
    return table;
}

class RDGComputePassTest : public RDGNullDeviceTest
{
protected:
    /// @brief Creates a structured buffer readable and writable by shaders.
    [[nodiscard]] RDGBufferHandle createShaderBuffer(const gp::Name name) noexcept
    {
        return m_builder.createBuffer(
            name,
            rhi::resource::BufferCreateDesc::create(
                "ComputeBuffer",
                256u,
                16u,
                BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource |
                    BufferUsageFlags::UnorderedAccess
            )
        );
    }

    /// @brief Fills `gInput` and `gOutput`; `gDebug` stays null since the shader stripped it.
    [[nodiscard]] ComputeTestParams makeParams(RDGBufferHandle& outInput, RDGBufferHandle& outOutput) noexcept
    {
        outInput = createShaderBuffer("Input");
        outOutput = createShaderBuffer("Output");
        ComputeTestParams params{};
        params.count = 4u;
        params.gInput = m_builder.createSRV(
            outInput,
            rhi::view::ViewDesc::createBufferSRV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(16u)
                .asViewDesc()
        );
        params.gOutput = m_builder.createUAV(
            outOutput,
            rhi::view::ViewDesc::createBufferUAV()
                .setType(rhi::view::BufferViewType::Structured)
                .setStride(16u)
                .asViewDesc()
        );
        return params;
    }

    /// @brief Creates a buffer holding indirect dispatch records.
    [[nodiscard]] RDGBufferHandle createArgsBuffer() noexcept
    {
        return m_builder.createBuffer(
            "DispatchArgs",
            rhi::resource::BufferCreateDesc::create(
                "DispatchArgs",
                32u,
                4u,
                BufferUsageFlags::StructuredBuffer | BufferUsageFlags::ShaderResource |
                    BufferUsageFlags::UnorderedAccess | BufferUsageFlags::DrawIndirect
            )
        );
    }

    /// @brief Adds a pass that writes `args`, standing in for the GPU pass that publishes the dispatch record.
    void addArgsProducer(const RDGBufferHandle args) noexcept
    {
        static_cast<void>(m_builder.addPass<RDGIndirectDispatch>(
            "WriteArgs",
            RDGPassFlags::Compute,
            [args](RDGPassBuilder& passBuilder, RDGIndirectDispatch&) -> void
        {
            static_cast<void>(passBuilder.writeBuffer(args, ResourceAccess::UAVCompute));
        },
            [](const RDGPassExecutionContext&, const RDGIndirectDispatch&) -> void
        {
        }
        ));
    }
};

}   // namespace

TEST_F(RDGComputePassTest, SetupDeclaresTheEdgesOfTheMembersTheShaderUses)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    ASSERT_TRUE(shader.isValid());
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, pipelines.registerComputePipeline(shader) };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    const ComputeTestParams params = makeParams(input, output);

    const RDGPassHandle pass = addComputePass(m_builder, "Cull", params, computeShader, RDGGroupCount{ 4u, 1u, 1u });

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->name, gp::Name("Cull"));
    EXPECT_EQ(node->flags, RDGPassFlags::Compute);
    EXPECT_FALSE(node->hasValidationError);
    ASSERT_EQ(node->reads.size(), 1u);
    EXPECT_EQ(node->reads[0].resourceIndex, input.getIndex());
    EXPECT_EQ(node->reads[0].access, ResourceAccess::SRVCompute);
    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(node->writes[0].resourceIndex, output.getIndex());
    EXPECT_EQ(node->writes[0].access, ResourceAccess::UAVCompute);
}

TEST_F(RDGComputePassTest, ExtraFlagsAreAddedToCompute)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, pipelines.registerComputePipeline(shader) };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    const ComputeTestParams params = makeParams(input, output);

    const RDGPassHandle pass =
        addComputePass(m_builder, "Async", params, computeShader, RDGGroupCount{ 1u, 1u, 1u }, RDGPassFlags::NeverCull);

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->flags, RDGPassFlags::Compute | RDGPassFlags::NeverCull);
}

TEST_F(RDGComputePassTest, UnregisteredShaderKeepsThePassAndDeclaresEveryMember)
{
    ScopedCheckCapture capture{};
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const RDGComputeShader computeShader{ &registry, &pipelines, ShaderAssetHandle{}, PipelineHandle{} };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    ComputeTestParams params = makeParams(input, output);
    params.gDebug = params.gOutput;

    const RDGPassHandle pass =
        addComputePass(m_builder, "GraphOnly", params, computeShader, RDGGroupCount{ 1u, 1u, 1u });

    // Without reflection every member counts as used, so gDebug declares its edge too (merged with gOutput's).
    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_FALSE(node->hasValidationError);
    EXPECT_EQ(node->reads.size(), 1u);
    EXPECT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(ScopedCheckCapture::s_hitCount, 0u);
    EXPECT_EQ(detail::findComputeBindings(computeShader), nullptr);
    EXPECT_EQ(detail::findComputeBindings(RDGComputeShader{}), nullptr);
}

TEST_F(RDGComputePassTest, EmptyDispatchSkipsNullMembersAndKeepsTheOthers)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, pipelines.registerComputePipeline(shader) };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    ComputeTestParams params = makeParams(input, output);
    params.gInput = RDGSRVHandle{};
    RDGPooledBufferHandle extracted{};
    m_builder.queueBufferExtraction(output, &extracted, ResourceAccess::SRVCompute);

    const RDGPassHandle pass = addComputePass(m_builder, "NoWork", params, computeShader, RDGGroupCount{ 0u, 1u, 1u });

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_FALSE(node->hasValidationError);
    EXPECT_EQ(node->reads.size(), 0u);
    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(node->writes[0].resourceIndex, output.getIndex());

    ASSERT_TRUE(executeGraph());
    // Nothing was dispatched, so the pipeline was never built.
    EXPECT_EQ(pipelines.getBuildCount(), 0ULL);
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

TEST(RDGComputePassDetailTest, IsEmptyDispatchIsTrueWhenAnyAxisIsZero)
{
    EXPECT_TRUE(detail::isEmptyDispatch(RDGGroupCount{ 0u, 1u, 1u }));
    EXPECT_TRUE(detail::isEmptyDispatch(RDGGroupCount{ 4u, 0u, 1u }));
    EXPECT_TRUE(detail::isEmptyDispatch(RDGGroupCount{ 4u, 2u, 0u }));
    EXPECT_FALSE(detail::isEmptyDispatch(RDGGroupCount{ 4u, 2u, 1u }));
}

TEST_F(RDGComputePassTest, RecordsTheDispatchWithoutValidationErrors)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, pipelines.registerComputePipeline(shader) };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    const ComputeTestParams params = makeParams(input, output);
    RDGPooledBufferHandle extracted{};
    m_builder.queueBufferExtraction(output, &extracted, ResourceAccess::SRVCompute);

    ASSERT_TRUE(addComputePass(m_builder, "Dispatch", params, computeShader, RDGGroupCount{ 2u, 1u, 1u }).isValid());

    ASSERT_TRUE(executeGraph());
    EXPECT_EQ(m_builder.getCompiledGraph().livePassCount, 1u);
    EXPECT_EQ(pipelines.getBuildCount(), 1ULL);
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGComputePassTest, UnresolvablePipelineSkipsTheDispatch)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    // No pipeline was registered: execution must record nothing rather than dispatch with stale state.
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, PipelineHandle{} };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    const ComputeTestParams params = makeParams(input, output);

    ASSERT_TRUE(addComputePass(
                    m_builder, "NoPipeline", params, computeShader, RDGGroupCount{ 1u, 1u, 1u }, RDGPassFlags::NeverCull
    )
                    .isValid());

    ASSERT_TRUE(executeGraph());
    EXPECT_EQ(pipelines.getBuildCount(), 0ULL);
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGComputePassTest, IndirectSetupDeclaresTheArgsAndTheMembersTheShaderUses)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, pipelines.registerComputePipeline(shader) };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    const ComputeTestParams params = makeParams(input, output);
    const RDGBufferHandle args = createArgsBuffer();

    const RDGPassHandle pass = addIndirectComputePass(
        m_builder, "Traverse", params, computeShader, RDGIndirectDispatch{ args, 12u }, RDGPassFlags::NeverCull
    );

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->flags, RDGPassFlags::Compute | RDGPassFlags::NeverCull);
    EXPECT_FALSE(node->hasValidationError);
    ASSERT_EQ(node->reads.size(), 2u);
    EXPECT_EQ(node->reads[0].resourceIndex, args.getIndex());
    EXPECT_EQ(node->reads[0].access, ResourceAccess::IndirectArgs);
    EXPECT_EQ(node->reads[1].resourceIndex, input.getIndex());
    EXPECT_EQ(node->reads[1].access, ResourceAccess::SRVCompute);
    ASSERT_EQ(node->writes.size(), 1u);
    EXPECT_EQ(node->writes[0].resourceIndex, output.getIndex());
}

TEST_F(RDGComputePassTest, IndirectArgsAlsoBoundAsAMemberMergeIntoOneRead)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, pipelines.registerComputePipeline(shader) };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    ComputeTestParams params = makeParams(input, output);
    const RDGBufferHandle args = createArgsBuffer();
    params.gInput = m_builder.createSRV(
        args,
        rhi::view::ViewDesc::createBufferSRV().setType(rhi::view::BufferViewType::Structured).setStride(4u).asViewDesc()
    );

    const RDGPassHandle pass =
        addIndirectComputePass(m_builder, "ReadsItsArgs", params, computeShader, RDGIndirectDispatch{ args, 0u });

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_FALSE(node->hasValidationError);
    ASSERT_EQ(node->reads.size(), 1u);
    EXPECT_EQ(node->reads[0].resourceIndex, args.getIndex());
    EXPECT_EQ(node->reads[0].access, ResourceAccess::IndirectArgs | ResourceAccess::SRVCompute);
}

TEST_F(RDGComputePassTest, NullIndirectArgsSkipNullMembersAndDispatchNothing)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, pipelines.registerComputePipeline(shader) };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    ComputeTestParams params = makeParams(input, output);
    params.gInput = RDGSRVHandle{};
    RDGPooledBufferHandle extracted{};
    m_builder.queueBufferExtraction(output, &extracted, ResourceAccess::SRVCompute);

    const RDGPassHandle pass =
        addIndirectComputePass(m_builder, "NoWork", params, computeShader, RDGIndirectDispatch{});

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_FALSE(node->hasValidationError);
    EXPECT_EQ(node->reads.size(), 0u);
    ASSERT_EQ(node->writes.size(), 1u);

    ASSERT_TRUE(executeGraph());
    EXPECT_EQ(pipelines.getBuildCount(), 0ULL);
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGComputePassTest, SkipPolicyAcceptsANullMemberOfAnIndirectDispatch)
{
    ScopedCheckCapture capture{};
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, pipelines.registerComputePipeline(shader) };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    ComputeTestParams params = makeParams(input, output);
    params.gInput = RDGSRVHandle{};
    const RDGBufferHandle args = createArgsBuffer();

    const RDGPassHandle pass = addIndirectComputePass(
        m_builder,
        "OptionalInput",
        params,
        computeShader,
        RDGIndirectDispatch{ args, 0u },
        RDGPassFlags::None,
        RDGNullParameterPolicy::Skip
    );

    const RDGPassNode* const node = m_builder.getPassNode(pass);
    ASSERT_NE(node, nullptr);
    EXPECT_FALSE(node->hasValidationError);
    EXPECT_EQ(ScopedCheckCapture::s_hitCount, 0u);
    ASSERT_EQ(node->reads.size(), 1u);
    EXPECT_EQ(node->reads[0].resourceIndex, args.getIndex());
}

TEST_F(RDGComputePassTest, RecordsTheIndirectDispatchWithoutValidationErrors)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, pipelines.registerComputePipeline(shader) };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    const ComputeTestParams params = makeParams(input, output);
    const RDGBufferHandle args = createArgsBuffer();
    addArgsProducer(args);
    RDGPooledBufferHandle extracted{};
    m_builder.queueBufferExtraction(output, &extracted, ResourceAccess::SRVCompute);

    ASSERT_TRUE(
        addIndirectComputePass(m_builder, "Indirect", params, computeShader, RDGIndirectDispatch{ args, 12u }).isValid()
    );

    ASSERT_TRUE(executeGraph());
    EXPECT_EQ(m_builder.getCompiledGraph().livePassCount, 2u);
    EXPECT_EQ(pipelines.getBuildCount(), 1ULL);
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

TEST_F(RDGComputePassTest, UnresolvablePipelineSkipsTheIndirectDispatch)
{
    RuntimeShaderRegistry registry{};
    RuntimePSOCache pipelines(registry);
    const ShaderAssetHandle shader =
        registry.registerShader(rhi::shader::ShaderFrequency::Compute, {}, {}, makeReflectedTable());
    const RDGComputeShader computeShader{ &registry, &pipelines, shader, PipelineHandle{} };
    RDGBufferHandle input{};
    RDGBufferHandle output{};
    const ComputeTestParams params = makeParams(input, output);
    const RDGBufferHandle args = createArgsBuffer();
    addArgsProducer(args);

    ASSERT_TRUE(
        addIndirectComputePass(
            m_builder, "NoPipeline", params, computeShader, RDGIndirectDispatch{ args, 0u }, RDGPassFlags::NeverCull
        )
            .isValid()
    );

    ASSERT_TRUE(executeGraph());
    EXPECT_EQ(pipelines.getBuildCount(), 0ULL);
    EXPECT_EQ(getReportedErrorCount(), 0u) << rhi::validation::getLastValidationFailureMessage().data();
}

}   // namespace gp::rdg::tests
