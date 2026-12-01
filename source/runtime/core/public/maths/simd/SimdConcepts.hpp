// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"   // IWYU pragma: keep
#include "SimdTypes.hpp"

namespace gp::concepts
{

/// @brief Matches single- or double-precision SIMD 4D vector types.
/// @note On SSE2 and WASM128, `Vector4F`, `QuatF`, and `Mask4F` alias the same register type;
///       do not rely on concepts alone to distinguish those three in overload sets.
template <typename T>
concept IsSimdVector = IsSameAs<T, gp::simd::Vector4F> || IsSameAs<T, gp::simd::Vector4D>;

/// @brief Matches single- or double-precision SIMD quaternion types.
template <typename T>
concept IsSimdQuat = IsSameAs<T, gp::simd::QuatF> || IsSameAs<T, gp::simd::QuatD>;

/// @brief Matches any 4-lane SIMD comparison mask type.
template <typename T>
concept IsSimdMask = IsSameAs<T, gp::simd::Mask4F> || IsSameAs<T, gp::simd::Mask4D> || IsSameAs<T, gp::simd::Mask4I> ||
                     IsSameAs<T, gp::simd::Mask4Q>;

/// @brief Matches SIMD-friendly scalar wrapper/alias types (`ScalarF`, `ScalarD`).
template <typename T>
concept IsSimdScalar = IsSameAs<T, gp::simd::ScalarF> || IsSameAs<T, gp::simd::ScalarD>;

/// @brief Matches any SIMD transform type (`VQ*`, `VQS*`, `VQV*`, `VQM*`).
template <typename T>
concept IsSimdTransform = IsSameAs<T, gp::simd::VQF> || IsSameAs<T, gp::simd::VQD> || IsSameAs<T, gp::simd::VQSF> ||
                          IsSameAs<T, gp::simd::VQSD> || IsSameAs<T, gp::simd::VQVF> || IsSameAs<T, gp::simd::VQVD> ||
                          IsSameAs<T, gp::simd::VQMF> || IsSameAs<T, gp::simd::VQMD>;

/// @brief Matches any SIMD matrix type (`Matrix2x2*`, `Matrix3x3*`, `Matrix3x4*`, `Matrix4x4*`).
template <typename T>
concept IsSimdMatrix =
    IsSameAs<T, gp::simd::Matrix2x2F> || IsSameAs<T, gp::simd::Matrix2x2D> || IsSameAs<T, gp::simd::Matrix3x3F> ||
    IsSameAs<T, gp::simd::Matrix3x3D> || IsSameAs<T, gp::simd::Matrix3x4F> || IsSameAs<T, gp::simd::Matrix3x4D> ||
    IsSameAs<T, gp::simd::Matrix4x4F> || IsSameAs<T, gp::simd::Matrix4x4D>;

/// @brief Matches any unaligned packed floating-point storage type (`Float2*` through `Float4*`).
template <typename T>
concept IsPackedFloatVector =
    IsSameAs<T, gp::simd::Float2F> || IsSameAs<T, gp::simd::Float3F> || IsSameAs<T, gp::simd::Float4F> ||
    IsSameAs<T, gp::simd::Float2D> || IsSameAs<T, gp::simd::Float3D> || IsSameAs<T, gp::simd::Float4D>;

}   // namespace gp::concepts
