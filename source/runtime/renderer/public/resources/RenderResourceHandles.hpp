// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/handles/Handle.hpp"

namespace gp::renderer
{

/// @brief Phantom tag of `MeshHandle`.
struct MeshTag
{};

/// @brief Phantom tag of `TextureHandle`.
struct TextureTag
{};

/// @brief Phantom tag of `MaterialHandle`.
struct MaterialTag
{};

/// @brief Generational handle of a mesh owned by the renderer (ADR-0064 R2).
/// @details The renderer issues it from `MeshUploadDesc`; callers never see the GPU buffers behind it. A released
///          handle fails the owner's generation check instead of aliasing whatever reuses the slot.
using MeshHandle = gp::Handle<MeshTag>;

/// @brief Generational handle of a texture owned by the renderer, issued from `TextureUploadDesc`.
using TextureHandle = gp::Handle<TextureTag>;

/// @brief Generational handle of a GPU material table entry, issued from `MaterialDesc`.
using MaterialHandle = gp::Handle<MaterialTag>;

}   // namespace gp::renderer
