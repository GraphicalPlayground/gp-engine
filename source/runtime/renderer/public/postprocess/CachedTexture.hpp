// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Texture.hpp"               // IWYU pragma: keep
#include "resources/TextureCreateDesc.hpp"

namespace gp::rdg
{
class RDGBuilder;
}   // namespace gp::rdg

namespace gp::renderer
{

/// @brief A texture that outlives the frame and is filled again only when the inputs it was made from change.
/// @details The caller hashes those inputs; `import` compares the hash with the one of the last fill. The texture is in
///          `SRVCompute` between frames.
/// @note Not thread-safe: the render thread owns it.
class GP_RENDERER_API CachedTexture final
{
public:
    /// @brief Imports the texture into the graph, creating it when it does not exist or its size changed.
    /// @param[in,out] builder The frame's graph builder.
    /// @param[in] desc Description of the texture; its debug name also names the graph resource.
    /// @param[in] inputHash Hash of everything the contents depend on (`hashInputs`).
    /// @param[out] outNeedsFill True when the caller must add the passes that fill it to this graph.
    /// @return The texture in this graph, or an invalid handle when it cannot be created.
    [[nodiscard]] gp::rdg::RDGTextureHandle import(
        gp::rdg::RDGBuilder& builder,
        const rhi::resource::TextureCreateDesc& desc,
        gp::UInt64 inputHash,
        bool& outNeedsFill
    ) noexcept;

    /// @brief Releases the texture; the next `import` creates it again and asks for a fill.
    void release() noexcept;

    /// @brief Hashes raw bytes (64-bit FNV-1a).
    /// @param[in] data First byte; the struct it points to must have no padding.
    /// @param[in] size Number of bytes.
    /// @return Hash.
    [[nodiscard]] static gp::UInt64 hashInputs(const void* data, gp::USize size) noexcept;

private:
    rhi::resource::TextureRef m_texture{};
    gp::UInt64 m_inputHash{ 0u };
};

}   // namespace gp::renderer
