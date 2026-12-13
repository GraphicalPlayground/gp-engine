// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/RDGHandle.hpp"
#include "CoreMinimal.hpp"
#include "RDGForward.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

/// @brief Captures one intermediate version of a render-graph texture, picked as `name@version`.
/// @details A texture written by several passes holds a different image after each of them: version `k` is its
///          content right after its `k`-th writer, in declaration order (the numbering `findSnapshotTextureVersion`
///          gives the editor). `begin()` installs a pass observer on the builder; when the `k`-th writer of the named
///          texture is declared, the observer adds a copy of the texture into a new capture texture. Later passes keep
///          writing the original, so the capture holds exactly version `k`.
/// @note Version `0` captures nothing: it means "the final content", which needs no copy.
class GP_RENDERER_API VisualizeTextureCapture final
{
public:
    /// @brief Starts watching the passes declared from now on for writers of `name`.
    /// @param[in,out] builder Graph builder with an active graph; its pass observer must be free.
    /// @param[in] name Texture to capture.
    /// @param[in] version Writer to capture after, from `1`; `0` disarms the capture.
    void begin(gp::rdg::RDGBuilder& builder, gp::Name name, gp::UInt32 version) noexcept;

    /// @brief Stops watching and removes the pass observer.
    /// @param[in,out] builder Builder passed to `begin()`.
    void end(gp::rdg::RDGBuilder& builder) noexcept;

    /// @brief Returns the capture texture.
    /// @return The copy of the requested version; invalid until its writer was declared.
    [[nodiscard]] gp::rdg::RDGTextureHandle getCapture() const noexcept;

    /// @brief Returns how many writers of the watched texture were declared since `begin()`.
    /// @return Writer count.
    [[nodiscard]] gp::UInt32 getWriterCount() const noexcept;

private:
    /// @brief Pass observer: counts the writers and adds the copy after the requested one.
    /// @param[in,out] builder Builder declaring the pass.
    /// @param[in] pass Pass just declared.
    /// @param[in] userData The `VisualizeTextureCapture`.
    static void onPassDeclared(gp::rdg::RDGBuilder& builder, gp::rdg::RDGPassHandle pass, void* userData) noexcept;

    /// @brief Returns the texture named `m_name` that `pass` writes.
    /// @param[in] builder Builder declaring the pass.
    /// @param[in] pass Pass to inspect.
    /// @return The written texture; invalid when `pass` writes none named `m_name`.
    [[nodiscard]] gp::rdg::RDGTextureHandle
        findWrittenTexture(const gp::rdg::RDGBuilder& builder, gp::rdg::RDGPassHandle pass) const noexcept;

    gp::Name m_name{};
    gp::UInt32 m_version{ 0u };
    gp::UInt32 m_writerCount{ 0u };
    gp::rdg::RDGTextureHandle m_capture{};
};

}   // namespace gp::renderer
