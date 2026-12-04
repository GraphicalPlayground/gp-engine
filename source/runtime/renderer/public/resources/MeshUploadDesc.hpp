// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "geometry/MeshLayout.hpp"
#include "geometry/Meshlet.hpp"
#include "geometry/VertexStreams.hpp"

namespace gp::renderer
{

/// @brief Non-owning byte views of one cooked mesh, ready to copy into the `GeometryPool` as-is.
/// @details Every view points at `rendercore` layouts exactly as the cooker wrote them (ADR-0066 R6), so an upload is
///          a straight copy into the pool's buffers. `layout` holds the counts each view's size must match; a stream
///          the mesh does not have (`layout.streams`) has an empty view.
/// @note The views only need to outlive the call they are passed to; the renderer copies what it keeps.
struct MeshUploadDesc
{
    /// @brief Debug label of the mesh.
    gp::StringView debugName{};

    /// @brief Counts, bounds, index format and stream mask of the mesh.
    rendercore::MeshLayoutHeader layout{};

    /// @brief `layout.lodCount` LODs, LOD 0 first.
    gp::ConstVectorView<rendercore::MeshLod> lods{};

    /// @brief `layout.sectionCount` sections.
    gp::ConstVectorView<rendercore::MeshSection> sections{};

    /// @brief `layout.vertexCount * getVertexStreamStride(stream)` bytes per present stream, indexed by `VertexStream`.
    gp::ConstVectorView<UInt8> vertexStreams[rendercore::kVertexStreamCount]{};

    /// @brief `layout.indexCount * getIndexStride(layout.indexFormat)` bytes.
    gp::ConstVectorView<UInt8> indices{};

    /// @brief `layout.meshletCount` meshlets.
    gp::ConstVectorView<rendercore::Meshlet> meshlets{};

    /// @brief `layout.meshletCount` meshlet bounds, parallel to `meshlets`.
    gp::ConstVectorView<rendercore::MeshletBounds> meshletBounds{};

    /// @brief `layout.meshletVertexCount` vertex remap entries.
    gp::ConstVectorView<UInt32> meshletVertices{};

    /// @brief `layout.meshletTriangleByteCount` bytes of local triangles.
    gp::ConstVectorView<UInt8> meshletTriangles{};
};

}   // namespace gp::renderer
