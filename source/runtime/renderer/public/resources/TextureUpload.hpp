// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "Renderer.hpp"
#include "resources/TextureCreateDesc.hpp"
#include "resources/TextureUploadDesc.hpp"
#include "texture/TextureLayout.hpp"

namespace gp::rhi::command
{
class CommandListImmediate;
}   // namespace gp::rhi::command

namespace gp::rhi::resource
{
class Texture;
}   // namespace gp::rhi::resource

namespace gp::renderer
{

/// @brief Shape of one tightly packed mip of a cooked texture, as the upload path walks it.
/// @details A mip is `layerCount` layers, each `depth` slices of `rowCount` block rows of `rowPitch` bytes. Exactly one
///          of `layerCount` and `depth` can exceed 1: layers for 2D arrays and cubes (faces in `CubeFace` order),
///          slices for volumes. `slicePitch * depth * layerCount` equals `rendercore::computeMipByteSize`.
struct TextureMipRegion
{
    /// @brief Mip width in texels (`max(width >> mip, 1)`).
    UInt32 width{ 0u };

    /// @brief Mip height in texels (`max(height >> mip, 1)`).
    UInt32 height{ 0u };

    /// @brief Mip depth in texels: halved per mip for `Texture3D`, 1 otherwise.
    UInt32 depth{ 1u };

    /// @brief Array layers in the mip: `depthOrArraySize` for arrays and cubes, 1 otherwise.
    UInt32 layerCount{ 1u };

    /// @brief Bytes of one row of blocks.
    UInt32 rowPitch{ 0u };

    /// @brief Rows of blocks in one slice.
    UInt32 rowCount{ 0u };

    /// @brief Bytes of one depth slice of one layer (`rowPitch * rowCount`).
    UInt64 slicePitch{ 0u };
};

/// @brief Checks a cooked texture layout against the shape rules of its dimension (trust boundary).
/// @details Rejects an unknown dimension or format, a zero or out-of-range extent, a mip count outside
///          `[1, computeFullMipCount]`, and a `depthOrArraySize` the dimension forbids: `Texture2D` needs 1,
///          `TextureCube` needs 6 square faces, arrays and volumes need `[1, 65535]` (the RHI stores them in 16 bits).
/// @param[in] layout Layout to check.
/// @return True if the renderer can create a texture of this shape.
[[nodiscard]] GP_RENDERER_API bool isValidTextureLayout(const rendercore::TextureLayoutHeader& layout) noexcept;

/// @brief Checks a cooked texture layout and the size of every mip view it carries (trust boundary).
/// @param[in] desc Layout and per-mip byte views; an empty view is a mip streamed in later and always accepted.
/// @return True if the layout is valid, `desc.mips` holds `layout.mipCount` views, and each non-empty view is exactly
///         `computeMipByteSize` bytes.
[[nodiscard]] GP_RENDERER_API bool isValidTextureUpload(const TextureUploadDesc& desc) noexcept;

/// @brief Computes the texel extent, block rows and pitches of one mip.
/// @param[in] layout A layout accepted by `isValidTextureLayout`.
/// @param[in] mipIndex Mip level; past the chain it clamps every extent to 1.
/// @return The mip's shape; all-zero pitches for an unknown format.
[[nodiscard]] GP_RENDERER_API TextureMipRegion
    computeTextureMipRegion(const rendercore::TextureLayoutHeader& layout, const UInt32 mipIndex) noexcept;

/// @brief Translates a cooked layout into the RHI creation desc of a sampled texture with every mip.
/// @details Maps the dimension (`rendercore` never sees the RHI), puts `depthOrArraySize` into `depth` for volumes or
///          `arraySize` for arrays (a cube keeps `arraySize = 1`: its six faces are implied), and adds `SRGB` from the
///          layout flags. The texture starts in `SRVGraphics` so a fallback-bound draw can read it before any upload.
/// @param[in] debugName Debug label; must outlive the returned desc.
/// @param[in] layout A layout accepted by `isValidTextureLayout`.
/// @return Creation desc ready for `CommandListImmediate::createTexture`.
[[nodiscard]] GP_RENDERER_API rhi::resource::TextureCreateDesc
    makeTextureCreateDesc(const gp::StringView debugName, const rendercore::TextureLayoutHeader& layout) noexcept;

/// @brief Records the upload of one tightly packed mip, every layer or slice, into `texture`.
/// @details Picks the RHI path the dimension needs:
///          - `Texture2D`: one `updateTexture2D`.
///          - `Texture3D`: one `updateTexture3D` over the whole volume (`slicePitch` between slices).
///          - `Texture2DArray`, `TextureCube`: one write-only `lockTexture` per layer (or face), since the RHI's
///            region updates address layer 0 only. Rows are copied at the stride the lock reports.
/// @note Records only: the caller flushes the command list before the bytes die. Render thread.
/// @param[in,out] cmdList Immediate command list receiving the copies.
/// @param[in] texture Target, created from `makeTextureCreateDesc(layout)`; must be non-null.
/// @param[in] layout Layout of `texture`.
/// @param[in] mipIndex Mip to write; must be `< layout.mipCount`.
/// @param[in] bytes Mip data, exactly `computeMipByteSize(layout, mipIndex)` bytes, layers in order.
/// @return True if recorded; false for a null texture, a bad mip or size, or a lock the RHI could not map.
[[nodiscard]] GP_RENDERER_API bool recordTextureMipUpload(
    rhi::command::CommandListImmediate& cmdList,
    rhi::resource::Texture* const texture,
    const rendercore::TextureLayoutHeader& layout,
    const UInt32 mipIndex,
    const gp::ConstVectorView<UInt8> bytes
) noexcept;

}   // namespace gp::renderer
