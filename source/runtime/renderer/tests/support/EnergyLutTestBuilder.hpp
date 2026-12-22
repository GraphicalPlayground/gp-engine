// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "builder/RDGBuilder.hpp"
#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "execution/RDGHost.hpp"
#include "materials/EnergyConservationLut.hpp"
#include "reflection/ShaderReflectionBridge.hpp"
#include "shaders/RuntimePSOCache.hpp"
#include "shaders/RuntimeShaderRegistry.hpp"
#include "TestShaderCompiler.hpp"

namespace gp::renderer::tests
{

/// @brief Builds the layered BSDF energy LUT the way the renderer does (one RDG frame), for tests that bind it.
class EnergyLutTestBuilder final
{
public:
    /// @brief Compiles `BuildEnergyLut.hlsl` and runs one frame that builds the LUT.
    /// @return True when the LUT was built and the GPU went idle.
    [[nodiscard]] inline bool build()
    {
        gp::shaderc::ShaderCompileResult compileResult{};
        if (!compileTestShaderResult(
                "materials/BuildEnergyLut.hlsl",
                "mainCS",
                gp::rhi::shader::ShaderFrequency::Compute,
                gp::shaderc::ShaderModel::SM_6_0,
                gp::StringView{},
                compileResult
            ))
        {
            return false;
        }
        gp::rdg::RDGHostDesc hostDesc{};
        hostDesc.width = 32u;
        hostDesc.height = 32u;
        hostDesc.backBufferFormat = gp::rhi::PixelFormat::R8G8B8A8_UNorm;
        hostDesc.createViewport = false;
        if (!m_host.initialize(hostDesc))
        {
            return false;
        }
        gp::rdg::RDGShaderBindingTable bindingTable{};
        gp::shaderc::ShaderReflectionBridge::buildBindingTable(compileResult.reflection, bindingTable);
        const gp::rdg::ShaderAssetHandle shaderHandle = m_host.getShaderRegistry().registerShader(
            gp::rhi::shader::ShaderFrequency::Compute,
            gp::ConstVectorView<gp::UInt8>(compileResult.bytecode.data(), compileResult.bytecode.size()),
            compileResult.codeHash,
            bindingTable
        );
        const gp::rdg::PipelineHandle pipeHandle = m_host.getPSOCache().registerComputePipeline(shaderHandle);
        if (!shaderHandle.isValid() || !pipeHandle.isValid())
        {
            return false;
        }
        m_shader =
            gp::rdg::RDGComputeShader{ &m_host.getShaderRegistry(), &m_host.getPSOCache(), shaderHandle, pipeHandle };
        return runFrame();
    }

    /// @brief Runs one frame that imports the LUT (and builds it if it is not built yet).
    /// @return True when the frame ran and the GPU went idle.
    [[nodiscard]] inline bool runFrame()
    {
        gp::rdg::RDGBuilder& builder = m_host.beginFrame();
        const gp::rdg::RDGTextureHandle handle = addEnergyLutPass(builder, m_lut, m_shader);
        if (!handle.isValid() || !m_host.endFrame(nullptr, false))
        {
            return false;
        }
        gp::rhi::command::getImmediateCommandList().blockUntilGPUIdle(true);
        return true;
    }

    /// @brief The built LUT.
    /// @return The persistent tables.
    [[nodiscard]] EnergyConservationLut& getLut() noexcept
    {
        return m_lut;
    }

private:
    gp::rdg::RDGHost m_host{};              ///< Graph host running the build frame.
    gp::rdg::RDGComputeShader m_shader{};   ///< `BuildEnergyLut.hlsl` `mainCS`.
    EnergyConservationLut m_lut{};          ///< The tables under test.
};

}   // namespace gp::renderer::tests
