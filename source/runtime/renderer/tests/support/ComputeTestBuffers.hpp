// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "commands/CommandListExecutor.hpp"
#include "commands/CommandListImmediate.hpp"
#include "device/DynamicRHI.hpp"
#include "memory/Memory.hpp"
#include "resources/Buffer.hpp"            // IWYU pragma: keep
#include "resources/BufferCreateDesc.hpp"
#include "shaders/ComputeShader.hpp"       // IWYU pragma: keep
#include "sync/Transition.hpp"             // IWYU pragma: keep
#include "TestShaderCompiler.hpp"
#include "views/ShaderResourceView.hpp"    // IWYU pragma: keep
#include "views/UnorderedAccessView.hpp"   // IWYU pragma: keep
#include "views/ViewDesc.hpp"

namespace gp::renderer::tests
{

/// @brief Creates a static structured buffer, fills it from `data` (zeros when null), and moves it to `finalAccess`.
/// @param[in] name Debug name.
/// @param[in] byteSize Buffer size in bytes.
/// @param[in] stride Element stride in bytes.
/// @param[in] data Initial contents (`byteSize` bytes), or null to zero-fill.
/// @param[in] finalAccess State the buffer is left in.
/// @return The buffer; invalid when creation failed.
[[nodiscard]] inline gp::rhi::resource::BufferRef createComputeTestBuffer(
    const char* const name,
    const gp::UInt32 byteSize,
    const gp::UInt32 stride,
    const void* const data,
    const gp::rhi::sync::ResourceAccess finalAccess
)
{
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    const gp::rhi::resource::BufferUsageFlags usage =
        gp::rhi::resource::BufferUsageFlags::StructuredBuffer | gp::rhi::resource::BufferUsageFlags::ShaderResource |
        gp::rhi::resource::BufferUsageFlags::UnorderedAccess | gp::rhi::resource::BufferUsageFlags::Static;
    gp::rhi::resource::BufferRef buffer = cmdList.createBuffer(
        gp::rhi::resource::BufferCreateDesc::create(name, byteSize, stride, usage)
            .setInitialState(gp::rhi::sync::ResourceAccess::CopyDest)
    );
    if (buffer.isValid())
    {
        void* const mapped =
            cmdList.lockBuffer(buffer.get(), 0u, byteSize, gp::rhi::resource::ResourceLockMode::WriteOnly);
        if (mapped != nullptr)
        {
            if (data != nullptr)
            {
                gp::memory::copyMemory(mapped, data, byteSize);
            }
            else
            {
                gp::memory::setMemory(mapped, 0, byteSize);
            }
            cmdList.unlockBuffer(buffer.get());
        }
        const gp::rhi::sync::TransitionInfo transition(
            buffer.get(), gp::rhi::sync::ResourceAccess::CopyDest, finalAccess
        );
        cmdList.transition(gp::ConstVectorView<gp::rhi::sync::TransitionInfo>(&transition, 1u));
    }
    return buffer;
}

/// @brief Creates a structured SRV over `count` elements of `stride` bytes.
/// @param[in] buffer Viewed buffer.
/// @param[in] stride Element stride in bytes.
/// @param[in] count Element count.
/// @return The view.
[[nodiscard]] inline gp::rhi::view::ShaderResourceViewRef
    createComputeTestSrv(gp::rhi::resource::Buffer* const buffer, const gp::UInt32 stride, const gp::UInt32 count)
{
    return gp::rhi::getDynamicRHI()->createShaderResourceView(
        gp::rhi::command::getImmediateCommandList(),
        buffer,
        gp::rhi::view::ViewDesc::createBufferSRV()
            .setType(gp::rhi::view::BufferViewType::Structured)
            .setStride(stride)
            .setNumElements(count)
            .asViewDesc()
    );
}

/// @brief Creates a structured UAV over `count` elements of `stride` bytes.
/// @param[in] buffer Viewed buffer.
/// @param[in] stride Element stride in bytes.
/// @param[in] count Element count.
/// @return The view.
[[nodiscard]] inline gp::rhi::view::UnorderedAccessViewRef
    createComputeTestUav(gp::rhi::resource::Buffer* const buffer, const gp::UInt32 stride, const gp::UInt32 count)
{
    return gp::rhi::getDynamicRHI()->createUnorderedAccessView(
        gp::rhi::command::getImmediateCommandList(),
        buffer,
        gp::rhi::view::ViewDesc::createBufferUAV()
            .setType(gp::rhi::view::BufferViewType::Structured)
            .setStride(stride)
            .setNumElements(count)
            .asViewDesc()
    );
}

/// @brief Copies `byteSize` bytes of a buffer already in `CopySrc` (and GPU-idle) into `outData`.
/// @param[in] buffer Buffer to read.
/// @param[out] outData Receives the bytes.
/// @param[in] byteSize Bytes to copy.
/// @return True when the buffer could be mapped.
[[nodiscard]] inline bool
    readComputeTestBuffer(gp::rhi::resource::Buffer* const buffer, void* const outData, const gp::UInt32 byteSize)
{
    gp::rhi::command::CommandListImmediate& cmdList = gp::rhi::command::getImmediateCommandList();
    const void* const mapped = cmdList.lockBuffer(buffer, 0u, byteSize, gp::rhi::resource::ResourceLockMode::ReadOnly);
    if (mapped == nullptr)
    {
        return false;
    }
    gp::memory::copyMemory(outData, mapped, byteSize);
    cmdList.unlockBuffer(buffer);
    return true;
}

/// @brief Compiles one compute entry point and creates its shader.
/// @param[in] path Shader path (relative to `source/shaders/private`, or an absolute virtual path).
/// @param[in] entry Entry point name.
/// @return The shader; invalid when compilation failed.
[[nodiscard]] inline gp::rhi::shader::ComputeShaderRef
    createComputeTestShader(const gp::StringView path, const gp::StringView entry)
{
    return gp::rhi::getDynamicRHI()->createComputeShader(
        compileTestShader(path, entry, gp::rhi::shader::ShaderFrequency::Compute, gp::shaderc::ShaderModel::SM_6_6),
        gp::rhi::shader::ShaderHash{}
    );
}

}   // namespace gp::renderer::tests
