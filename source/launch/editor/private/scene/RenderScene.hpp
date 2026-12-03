// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "core/ResourceTypes.hpp"              // IWYU pragma: keep
#include "CoreMinimal.hpp"                     // IWYU pragma: keep
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "resources/Buffer.hpp"                // IWYU pragma: keep
#include "resources/Texture.hpp"               // IWYU pragma: keep
#include "SandboxScene.hpp"                    // IWYU pragma: keep
#include "SceneRenderView.hpp"                 // IWYU pragma: keep

namespace gp::editor
{

/// @brief One draw-ready mesh (a single glTF primitive): a range of the scene's shared vertex and index buffers.
struct RenderMesh
{
    /// @brief Number of vertices of the mesh.
    gp::UInt32 vertexCount{ 0u };

    /// @brief Number of indices of the mesh (multiple of 3).
    gp::UInt32 indexCount{ 0u };

    /// @brief First index of the mesh in `RenderScene::indexBuffer`.
    gp::UInt32 firstIndex{ 0u };

    /// @brief First vertex of the mesh in `RenderScene::vertexBuffer`; its indices are relative to it.
    gp::Int32 baseVertex{ 0 };

    /// @brief Index into `RenderScene::materials`.
    gp::UInt32 materialIndex{ 0u };

    /// @brief Object-space bounding sphere center derived from vertex positions.
    gp::Float32 localBoundsCenter[3]{ 0.0f, 0.0f, 0.0f };

    /// @brief Object-space bounding sphere radius enclosing all vertices.
    gp::Float32 localBoundsRadius{ 0.0f };
};

/// @brief glTF metallic-roughness PBR material: base color, metallic/roughness, normal, occlusion, emissive, alpha
/// mask.
struct RenderMaterial
{
    /// @brief Linear RGBA multiplier applied to the base color texture.
    gp::Float32 baseColorFactor[4]{ 1.0f, 1.0f, 1.0f, 1.0f };

    /// @brief Index into `RenderScene::textures` (`RenderScene::kWhiteTextureIndex` when untextured).
    gp::UInt32 baseColorTextureIndex{ 0u };

    /// @brief Multiplier of the metallic channel (glTF default `1`).
    gp::Float32 metallicFactor{ 1.0f };

    /// @brief Multiplier of the roughness channel (glTF default `1`).
    gp::Float32 roughnessFactor{ 1.0f };

    /// @brief Index into `RenderScene::textures` of the metallic (B) / roughness (G) texture (white when absent).
    gp::UInt32 metallicRoughnessTextureIndex{ 0u };

    /// @brief Index into `RenderScene::textures` of the tangent-space normal map (`kFlatNormalTextureIndex` when
    /// absent).
    gp::UInt32 normalTextureIndex{ 1u };

    /// @brief Tangent-space normal X/Y scale (glTF default `1`).
    gp::Float32 normalScale{ 1.0f };

    /// @brief Index into `RenderScene::textures` of the baked AO texture in R (`kWhiteTextureIndex` when absent).
    gp::UInt32 occlusionTextureIndex{ 0u };

    /// @brief Baked ambient occlusion strength in `[0, 1]` (glTF default `1`).
    gp::Float32 occlusionStrength{ 1.0f };

    /// @brief Linear RGB emissive factor (already scaled by `KHR_materials_emissive_strength`).
    gp::Float32 emissiveFactor[3]{ 0.0f, 0.0f, 0.0f };

    /// @brief Index into `RenderScene::textures` of the emissive texture (`kWhiteTextureIndex` when absent).
    gp::UInt32 emissiveTextureIndex{ 0u };

    /// @brief Alpha below which fragments are discarded (`0` = opaque / blend materials, nothing is clipped).
    gp::Float32 alphaCutoff{ 0.0f };
};

/// @brief Flat, renderer-facing scene: contiguous arrays of GPU meshes, materials, textures and instances.
/// @details Deliberately "dumb": no hierarchy, no ownership graph, no streaming. The node tree of the source asset is
///          flattened at load time into parallel instance arrays (`instanceMeshIndices[i]` drawn with
///          `worldTransforms[i]`), so the draw loop is a single linear walk with no pointer chasing.
/// @note Holds RHI references: release it (`reset()`) before the renderer drains the deletion queues on shutdown.
struct RenderScene
{
    /// @brief Slot of the 1x1 white texture every loader inserts first, used by untextured materials.
    static constexpr gp::UInt32 kWhiteTextureIndex = 0u;

    /// @brief Slot of the 1x1 flat tangent-space normal texture `(128, 128, 255, 255)` inserted second.
    static constexpr gp::UInt32 kFlatNormalTextureIndex = 1u;

    /// @brief Releases every GPU resource and empties all arrays.
    void reset() noexcept
    {
        vertexBuffer.reset();
        indexBuffer.reset();
        meshes.clear();
        materials.clear();
        textures.clear();
        worldTransforms.clear();
        instanceMeshIndices.clear();
    }

    /// @brief Checks whether there is anything to draw.
    /// @return True when at least one instance exists.
    [[nodiscard]] bool isEmpty() const noexcept
    {
        return instanceMeshIndices.isEmpty();
    }

    /// @brief Vertex buffer of every mesh (`renderer::SceneVertex`), shared so a pass draws them all in one call.
    gp::rhi::resource::BufferRef vertexBuffer{};

    /// @brief Triangle-list index buffer (`UInt32`) of every mesh.
    gp::rhi::resource::BufferRef indexBuffer{};

    /// @brief Meshes, one per source primitive, each a range of `vertexBuffer` / `indexBuffer`.
    gp::Vector<RenderMesh> meshes{};

    /// @brief Materials referenced by `RenderMesh::materialIndex`.
    gp::Vector<RenderMaterial> materials{};

    /// @brief Shader-readable textures referenced by the `RenderMaterial` texture indices.
    gp::Vector<gp::rhi::resource::TextureRef> textures{};

    /// @brief Row-major world transform matrix of each instance.
    gp::Vector<gp::math::Matrix4x4F> worldTransforms{};

    /// @brief Mesh drawn by each instance, parallel to `worldTransforms`.
    gp::Vector<gp::UInt32> instanceMeshIndices{};
};

}   // namespace gp::editor
