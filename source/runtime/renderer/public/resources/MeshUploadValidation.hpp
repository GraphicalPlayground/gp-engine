// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/views/StringView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "Renderer.hpp"

namespace gp::renderer
{

struct MeshUploadDesc;

/// @brief First reason a `MeshUploadDesc` was rejected; `None` means the mesh is safe to upload.
enum class MeshUploadError : UInt8
{
    None = 0,                //<! Every check passed.
    InvalidLayout = 1,       //<! Header, view sizes, or LOD and section ranges disagree.
    InvalidClusterDag = 2,   //<! Cluster DAG header, array sizes, node, group, or source-group ranges disagree.
    IndexOutOfRange = 3,     //<! An index is not below its LOD's vertex count.
    MeshletOutOfRange = 4,   //<! A meshlet's counts or its remap or triangle range exceed their limits or buffers.
    MeshletVertexOutOfRange = 5,     //<! A meshlet remap entry is not below its LOD's vertex count.
    MeshletTriangleOutOfRange = 6,   //<! A local triangle index is not below its meshlet's vertex count.
};

/// @brief Returns a short, stable, human-readable name for `error`, for logs.
/// @param[in] error Error to name.
/// @return Static string; `"Unknown"` for a value outside the enum.
[[nodiscard]] GP_RENDERER_API gp::StringView toString(const MeshUploadError error) noexcept;

/// @brief Checks every size and range of a mesh against its own header, without reading element values.
/// @details Cheap structural check, O(LODs + sections): every view size matches `desc.layout`, every LOD and section
///          range lies inside the mesh, and a Cluster DAG, if present, has a consistent header and array sizes.
///          `GpuResourceManager` runs it on every upload, so even a trusted caller cannot make a pool write overrun.
/// @param[in] desc Mesh to check.
/// @return `MeshUploadError::None`, `InvalidLayout`, or `InvalidClusterDag`.
[[nodiscard]] GP_RENDERER_API MeshUploadError validateMeshUploadLayout(const MeshUploadDesc& desc) noexcept;

/// @brief Scans every element value the GPU uses as an index, for a mesh whose layout is already valid.
/// @details O(indices + meshlet remap and triangle bytes + DAG elements). Guarantees that no draw of this mesh reads
///          outside its own pool ranges:
///          - every index of a LOD is below that LOD's vertex count (indices are LOD-relative);
///          - every meshlet of a LOD keeps its remap and triangle ranges inside their buffers, and each remap entry
///            is below the LOD's vertex count and each local triangle index below the meshlet's vertex count;
///          - every DAG node child range, group cluster range, and source group is inside the DAG, and every DAG
///            cluster passes the meshlet checks against LOD 0 (the DAG is built from LOD 0's vertices).
/// @note Precondition: `validateMeshUploadLayout(desc) == MeshUploadError::None`; the scan trusts the view sizes.
/// @param[in] desc Mesh to check.
/// @return The first error found, or `MeshUploadError::None`.
[[nodiscard]] GP_RENDERER_API MeshUploadError validateMeshUploadContents(const MeshUploadDesc& desc) noexcept;

/// @brief Full trust-boundary check of an untrusted (cooked-file) mesh: the layout, then the contents.
/// @param[in] desc Mesh to check.
/// @return The first error found, or `MeshUploadError::None`.
[[nodiscard]] GP_RENDERER_API MeshUploadError validateMeshUpload(const MeshUploadDesc& desc) noexcept;

}   // namespace gp::renderer
