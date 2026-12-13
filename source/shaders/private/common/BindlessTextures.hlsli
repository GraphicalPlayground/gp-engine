// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

// Bindless sampled-image heap (set 5, binding 1 of `VulkanBindlessDescriptorManager`), seen through every texture
// dimension the renderer creates (`renderer/resources/TextureUpload.hpp`).
//
// The heap is one untyped `SAMPLED_IMAGE` array: a `BindlessTable` slot holds whatever view the renderer registered,
// and the view's dimension follows the texture's (`ViewDesc::setDimensionFromTexture`). HLSL types a resource array by
// dimension, so each dimension gets its own declaration aliasing the same binding. Index the array that matches the
// texture: reading a cube slot through `gBindlessTextures2D` is undefined.

[[vk::binding(1, 5)]] Texture2D gBindlessTextures2D[];
[[vk::binding(1, 5)]] Texture2DArray gBindlessTextures2DArray[];
[[vk::binding(1, 5)]] TextureCube gBindlessTexturesCube[];
[[vk::binding(1, 5)]] Texture3D gBindlessTextures3D[];
