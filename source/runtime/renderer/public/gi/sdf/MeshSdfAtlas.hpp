// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"      // IWYU pragma: keep
#include "containers/maps/Map.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "gi/sdf/MeshSdfTypes.hpp"
#include "memory/pointers/RefCountedPtr.hpp"   // IWYU pragma: keep
#include "Renderer.hpp"
#include "resources/Buffer.hpp"
#include "resources/Texture.hpp"

namespace gp::rhi::command
{
class CommandListImmediate;
}   // namespace gp::rhi::command

namespace gp::renderer
{

/// @brief Persistent GPU `8^3` brick atlas and indirection table for cooked per-mesh signed distance fields.
/// @details Stores mip-0 narrow-band `8^3` bricks in a single `R8_UNorm` `Texture3D` atlas (`atlasEdgeBricks * 8` per
///          axis), remapping each mesh's local brick indices to global atlas slots on upload. Free slots are recycled
///          on `unregisterMeshSdf()`.
/// @note Render thread only. Not copyable or movable.
class GP_RENDERER_API MeshSdfAtlas final
{
public:
    /// @brief Constructs an uninitialized atlas with the requested brick grid edge (`[2, 32]`).
    /// @param[in] atlasEdgeBricks Number of `8^3` bricks per atlas axis (default `16` -> `128^3` texels, 4,096 bricks).
    explicit MeshSdfAtlas(UInt32 atlasEdgeBricks = kDefaultSdfAtlasEdgeBricks) noexcept;

    /// @brief Releases all owned GPU resources.
    ~MeshSdfAtlas() noexcept;

    MeshSdfAtlas(const MeshSdfAtlas&) = delete;
    MeshSdfAtlas& operator=(const MeshSdfAtlas&) = delete;
    MeshSdfAtlas(MeshSdfAtlas&&) = delete;
    MeshSdfAtlas& operator=(MeshSdfAtlas&&) = delete;

    /// @brief Lazily creates the GPU 3D brick atlas texture. Idempotent.
    /// @return True when the atlas texture exists.
    [[nodiscard]] bool initialize() noexcept;

    /// @brief Validates and registers a cooked `ChunkType::DistanceField` payload for `meshKey`.
    /// @param[in] meshKey Caller-assigned unique mesh key (e.g. `MeshHandle` index).
    /// @param[in] chunkBytes Raw `ChunkType::DistanceField` bytes (validated via `rendercore::isValidMeshSdfChunk`).
    /// @param[out] outMeshSdfIndex Receives the mesh's GPU header index on success.
    /// @return True on success; false if the chunk is invalid or the brick atlas is full.
    [[nodiscard]] bool
        registerMeshSdf(UInt32 meshKey, gp::ConstVectorView<UInt8> chunkBytes, UInt32& outMeshSdfIndex) noexcept;

    /// @brief Unregisters `meshKey` and returns its allocated brick slots to the free list.
    /// @param[in] meshKey Mesh key previously passed to `registerMeshSdf()`.
    void unregisterMeshSdf(UInt32 meshKey) noexcept;

    /// @brief Uploads dirty mesh headers and brick indirection entries to GPU buffers.
    /// @param[in,out] cmdList Immediate command list receiving buffer uploads.
    /// @return True when GPU buffers are valid and up to date.
    [[nodiscard]] bool syncToGpu(rhi::command::CommandListImmediate& cmdList) noexcept;

    /// @brief Releases all GPU textures/buffers and resets CPU bookkeeping.
    void release() noexcept;

    /// @brief Looks up the GPU header index for `meshKey`.
    /// @param[in] meshKey Mesh key.
    /// @return Mesh SDF index, or `kInvalidMeshSdfIndex` if not registered.
    [[nodiscard]] UInt32 findMeshSdfIndex(UInt32 meshKey) const noexcept;

    /// @brief Returns the 3D `R8_UNorm` brick atlas texture, or null before `initialize()`.
    /// @return Raw RHI texture pointer.
    [[nodiscard]] rhi::resource::Texture* getBrickAtlasTexture() const noexcept;

    /// @brief Returns the `StructuredBuffer<MeshSdfGpuHeader>` buffer, or null before `syncToGpu()`.
    /// @return Raw RHI buffer pointer.
    [[nodiscard]] rhi::resource::Buffer* getMeshHeadersBuffer() const noexcept;

    /// @brief Returns the `StructuredBuffer<UInt32>` global brick indirection buffer, or null before `syncToGpu()`.
    /// @return Raw RHI buffer pointer.
    [[nodiscard]] rhi::resource::Buffer* getIndirectionBuffer() const noexcept;

    /// @brief Returns the number of `MeshSdfGpuHeader` entries currently in the header table.
    /// @return Header entry count.
    [[nodiscard]] UInt32 getMeshHeaderCount() const noexcept;

    /// @brief Returns the number of `UInt32` entries in the global indirection table.
    /// @return Indirection element count.
    [[nodiscard]] UInt32 getIndirectionCount() const noexcept;

    /// @brief Returns the brick grid edge (`atlasTexelEdge = getAtlasEdgeBricks() * 8`).
    /// @return Bricks per atlas axis.
    [[nodiscard]] UInt32 getAtlasEdgeBricks() const noexcept;

    /// @brief Returns current atlas occupancy telemetry.
    /// @return `MeshSdfAtlasStats` snapshot.
    [[nodiscard]] MeshSdfAtlasStats getStats() const noexcept;

private:
    struct MeshAllocation
    {
        UInt32 headerIndex{ kInvalidMeshSdfIndex };
        gp::Vector<UInt32> allocatedBricks{};
    };

    UInt32 m_atlasEdgeBricks{ kDefaultSdfAtlasEdgeBricks };
    UInt32 m_maxBrickCount{ 0u };
    gp::Vector<UInt32> m_freeBrickSlots{};
    gp::Vector<MeshSdfGpuHeader> m_meshHeaders{};
    gp::Vector<UInt32> m_indirectionTable{};
    gp::Map<UInt32, MeshAllocation> m_allocations{};

    rhi::resource::TextureRef m_brickAtlasTexture{};
    rhi::resource::BufferRef m_meshHeadersBuffer{};
    rhi::resource::BufferRef m_indirectionBuffer{};
    UInt32 m_meshHeadersCapacity{ 0u };
    UInt32 m_indirectionCapacity{ 0u };
    bool m_isMetadataDirty{ false };
};

}   // namespace gp::renderer
