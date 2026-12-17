// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "ir/MaterialIREvaluator.hpp"
#include "MaterialCompiler.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::materialc::tests
{

namespace
{

/// @brief Screen-space UV gradients used to seed every test (a rotated, anisotropic footprint).
constexpr Float32 kUvDdx[2]{ 0.0031f, -0.0007f };
constexpr Float32 kUvDdy[2]{ 0.0004f, 0.0023f };

/// @brief Evaluates the pixel stage of `material` with UV `uv` (seeded with `kUvDdx` / `kUvDdy`).
/// @param[in] material Compiled material.
/// @param[in] uv UV at the pixel.
/// @param[in] output Output to read.
/// @return The output's value and derivatives.
IrDualValue evaluateOutput(const CompiledMaterial& material, const Float32 (&uv)[2], const MaterialOutput output)
{
    IrEvaluationInputs inputs{};
    IrDualValue& texCoord = inputs.inputs[static_cast<UInt32>(IrInput::TexCoord)];
    for (UInt32 i = 0u; i < 2u; ++i)
    {
        texCoord.value[i] = uv[i];
        texCoord.dx[i] = kUvDdx[i];
        texCoord.dy[i] = kUvDdy[i];
    }

    gp::Vector<IrDualValue> values{};
    EXPECT_TRUE(evaluateIrFunction(material.pixelFunction, inputs, values));
    for (const IrOutputBinding& binding: material.pixelFunction.outputs)
    {
        if (binding.output == output)
        {
            return values[binding.value];
        }
    }
    ADD_FAILURE() << "output not bound";
    return IrDualValue{};
}

/// @brief Central finite difference of `output` along the screen X and Y axes, in pixels.
/// @param[in] material Compiled material.
/// @param[in] uv UV at the pixel.
/// @param[in] output Output to differentiate.
/// @param[out] outDx Receives `d/dx` of lane 0.
/// @param[out] outDy Receives `d/dy` of lane 0.
void finiteDifference(
    const CompiledMaterial& material,
    const Float32 (&uv)[2],
    const MaterialOutput output,
    Float64& outDx,
    Float64& outDy
)
{
    // A quarter pixel: small enough for the curvature, large enough for float32 resolution.
    constexpr Float32 kStep = 0.25f;
    const auto evaluateAt = [&material, &uv, output](const Float32 pixelX, const Float32 pixelY) -> Float64
    {
        const Float32 shifted[2]{ uv[0] + pixelX * kUvDdx[0] + pixelY * kUvDdy[0],
                                  uv[1] + pixelX * kUvDdx[1] + pixelY * kUvDdy[1] };
        return static_cast<Float64>(evaluateOutput(material, shifted, output).value[0]);
    };
    outDx = (evaluateAt(kStep, 0.0f) - evaluateAt(-kStep, 0.0f)) / (2.0 * static_cast<Float64>(kStep));
    outDy = (evaluateAt(0.0f, kStep) - evaluateAt(0.0f, -kStep)) / (2.0 * static_cast<Float64>(kStep));
}

}   // namespace

TEST(MaterialIREvaluatorTest, AnalyticDerivativeOfSinMatchesFiniteDifference)
{
    // The P8.1 done-gate: d/dx sin(uv.x * k), analytic (dual numbers) against a central finite difference.
    constexpr Float32 kFrequency = 37.0f;
    MaterialGraph graph{};
    const MaterialNodeId u = graph.addSwizzle(graph.addInput(MaterialNodeKind::TexCoord), "x");
    const MaterialNodeId scaled = graph.addBinary(MaterialNodeKind::Multiply, u, graph.addConstant(kFrequency));
    graph.setOutput(MaterialOutput::Roughness, graph.addUnary(MaterialNodeKind::Sin, scaled));

    CompiledMaterial material{};
    gp::String error{};
    ASSERT_TRUE(compileMaterial(graph, material, error)) << error.cString();

    const Float32 samples[][2]{
        {  0.0f,  0.0f },
        { 0.13f,  0.7f },
        {  0.5f, 0.25f },
        { 0.91f, 0.42f },
        {  2.7f, -1.3f }
    };
    for (const Float32(&uv)[2]: samples)
    {
        const IrDualValue analytic = evaluateOutput(material, uv, MaterialOutput::Roughness);
        Float64 numericDx = 0.0;
        Float64 numericDy = 0.0;
        finiteDifference(material, uv, MaterialOutput::Roughness, numericDx, numericDy);

        // Closed form: d/dx sin(k u) = k cos(k u) du/dx.
        const Float64 slope = static_cast<Float64>(kFrequency) * std::cos(static_cast<Float64>(kFrequency * uv[0]));
        const Float64 expectedDx = slope * static_cast<Float64>(kUvDdx[0]);
        const Float64 expectedDy = slope * static_cast<Float64>(kUvDdy[0]);
        EXPECT_NEAR(analytic.dx[0], expectedDx, 1e-5);
        EXPECT_NEAR(analytic.dy[0], expectedDy, 1e-5);
        EXPECT_NEAR(analytic.dx[0], numericDx, 1e-4);
        EXPECT_NEAR(analytic.dy[0], numericDy, 1e-4);
    }
}

TEST(MaterialIREvaluatorTest, EveryDerivativeRuleMatchesFiniteDifference)
{
    // One graph per rule, each a smooth function of the UV away from its kinks, all checked the same way.
    struct RuleCase
    {
        const char* name;
        MaterialNodeKind kind;
    };

    const RuleCase unaryCases[]{
        {      "Sin",      MaterialNodeKind::Sin },
        {      "Cos",      MaterialNodeKind::Cos },
        {      "Abs",      MaterialNodeKind::Abs },
        {     "Frac",     MaterialNodeKind::Frac },
        {     "Sqrt",     MaterialNodeKind::Sqrt },
        { "Saturate", MaterialNodeKind::Saturate },
    };
    const RuleCase binaryCases[]{
        {      "Add",      MaterialNodeKind::Add },
        { "Subtract", MaterialNodeKind::Subtract },
        { "Multiply", MaterialNodeKind::Multiply },
        {   "Divide",   MaterialNodeKind::Divide },
        {      "Min",      MaterialNodeKind::Min },
        {      "Max",      MaterialNodeKind::Max },
        {    "Power",    MaterialNodeKind::Power },
        {      "Dot",      MaterialNodeKind::Dot },
    };
    const Float32 uv[2]{ 0.37f, 0.61f };

    const auto check = [&uv](const char* const name, MaterialGraph& graph, const MaterialNodeId result) -> void
    {
        graph.setOutput(MaterialOutput::Roughness, graph.addSwizzle(result, "x"));
        CompiledMaterial material{};
        gp::String error{};
        ASSERT_TRUE(compileMaterial(graph, material, error)) << name << ": " << error.cString();
        const IrDualValue analytic = evaluateOutput(material, uv, MaterialOutput::Roughness);
        Float64 numericDx = 0.0;
        Float64 numericDy = 0.0;
        finiteDifference(material, uv, MaterialOutput::Roughness, numericDx, numericDy);
        EXPECT_NEAR(analytic.dx[0], numericDx, 2e-5) << name;
        EXPECT_NEAR(analytic.dy[0], numericDy, 2e-5) << name;
        EXPECT_NE(analytic.dx[0], 0.0f) << name << ": the rule must not drop the derivative";
    };

    for (const RuleCase& rule: unaryCases)
    {
        MaterialGraph graph{};
        const MaterialNodeId uvNode = graph.addInput(MaterialNodeKind::TexCoord);
        check(rule.name, graph, graph.addUnary(rule.kind, uvNode));
    }
    for (const RuleCase& rule: binaryCases)
    {
        // `a = uv * 2 + 0.1`, `b = uv.yx + 0.3`: both vary, never equal, never zero.
        MaterialGraph graph{};
        const MaterialNodeId uvNode = graph.addInput(MaterialNodeKind::TexCoord);
        const MaterialNodeId a = graph.addBinary(
            MaterialNodeKind::Add,
            graph.addBinary(MaterialNodeKind::Multiply, uvNode, graph.addConstant(2.0f)),
            graph.addConstant(0.1f)
        );
        const MaterialNodeId b =
            graph.addBinary(MaterialNodeKind::Add, graph.addSwizzle(uvNode, "yx"), graph.addConstant(0.3f));
        check(rule.name, graph, graph.addBinary(rule.kind, a, b));
    }
    {
        MaterialGraph graph{};
        const MaterialNodeId uvNode = graph.addInput(MaterialNodeKind::TexCoord);
        const MaterialNodeId t = graph.addUnary(MaterialNodeKind::Sin, graph.addSwizzle(uvNode, "y"));
        check("Lerp", graph, graph.addLerp(uvNode, graph.addSwizzle(uvNode, "yx"), t));
    }
    {
        MaterialGraph graph{};
        const MaterialNodeId uvNode = graph.addInput(MaterialNodeKind::TexCoord);
        check(
            "Normalize",
            graph,
            graph.addUnary(
                MaterialNodeKind::Normalize, graph.addBinary(MaterialNodeKind::Append, uvNode, graph.addConstant(0.5f))
            )
        );
    }
}

TEST(MaterialIREvaluatorTest, ValuesThatDoNotVaryHaveZeroDerivatives)
{
    MaterialGraph graph{};
    const MaterialNodeId time = graph.addInput(MaterialNodeKind::Time);
    const MaterialNodeId parameter = graph.addScalarParameter("Speed", 2.0f);
    graph.setOutput(
        MaterialOutput::Roughness,
        graph.addUnary(MaterialNodeKind::Sin, graph.addBinary(MaterialNodeKind::Multiply, time, parameter))
    );
    graph.setOutput(
        MaterialOutput::Metallic,
        graph.addUnary(MaterialNodeKind::Floor, graph.addSwizzle(graph.addInput(MaterialNodeKind::TexCoord), "x"))
    );

    CompiledMaterial material{};
    gp::String error{};
    ASSERT_TRUE(compileMaterial(graph, material, error)) << error.cString();

    IrEvaluationInputs inputs{};
    inputs.inputs[static_cast<UInt32>(IrInput::Time)].value[0] = 1.5f;
    inputs.inputs[static_cast<UInt32>(IrInput::TexCoord)].value[0] = 0.7f;
    inputs.inputs[static_cast<UInt32>(IrInput::TexCoord)].dx[0] = 0.01f;
    const Float32 parameterVectors[4]{ 2.0f, 0.0f, 0.0f, 0.0f };
    inputs.parameterVectors = parameterVectors;
    inputs.parameterVectorCount = 1u;
    gp::Vector<IrDualValue> values{};
    ASSERT_TRUE(evaluateIrFunction(material.pixelFunction, inputs, values));

    for (const IrOutputBinding& binding: material.pixelFunction.outputs)
    {
        EXPECT_FLOAT_EQ(values[binding.value].dx[0], 0.0f);
        EXPECT_FLOAT_EQ(values[binding.value].dy[0], 0.0f);
        if (binding.output == MaterialOutput::Roughness)
        {
            EXPECT_FLOAT_EQ(values[binding.value].value[0], std::sin(3.0f));
        }
    }
}

TEST(MaterialIREvaluatorTest, CollectionParametersReadTheSharedVectors)
{
    MaterialGraph graph{};
    graph.setOutput(MaterialOutput::Roughness, graph.addSwizzle(graph.addCollectionParameter(1u), "z"));
    CompiledMaterial material{};
    gp::String error{};
    ASSERT_TRUE(compileMaterial(graph, material, error)) << error.cString();

    Float32 collection[4u * rendercore::kMaterialCollectionVectorCount]{};
    collection[4u + 2u] = 0.75f;
    IrEvaluationInputs inputs{};
    inputs.collectionVectors = collection;
    gp::Vector<IrDualValue> values{};
    ASSERT_TRUE(evaluateIrFunction(material.pixelFunction, inputs, values));
    ASSERT_EQ(material.pixelFunction.outputs.size(), 1u);
    EXPECT_FLOAT_EQ(values[material.pixelFunction.outputs[0].value].value[0], 0.75f);
}

TEST(MaterialIREvaluatorTest, RejectsNonFoldableOperationsAndMissingParameters)
{
    IrInstruction sample{};
    sample.op = IrOp::TextureSample;
    sample.width = 4u;
    const IrDualValue operand{};
    const IrDualValue* const operands[3]{ &operand, nullptr, nullptr };
    IrDualValue result{};
    EXPECT_FALSE(evaluateIrInstruction(sample, operands, result));

    IrInstruction add{};
    add.op = IrOp::Add;
    EXPECT_FALSE(evaluateIrInstruction(add, operands, result));   // Second operand missing.

    IrFunction function{};
    IrInstruction parameter{};
    parameter.op = IrOp::Parameter;
    parameter.immediate = 3u;
    function.instructions.pushBack(parameter);
    gp::Vector<IrDualValue> values{};
    EXPECT_FALSE(evaluateIrFunction(function, IrEvaluationInputs{}, values));
}

}   // namespace gp::materialc::tests
