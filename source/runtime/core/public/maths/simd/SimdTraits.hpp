// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "SimdConcepts.hpp"   // IWYU pragma: keep
#include "SimdTypes.hpp"      // IWYU pragma: keep

namespace gp::simd
{

/// @brief Maps a scalar floating-point type (`float` or `double`) to its corresponding SIMD family.
/// @details Enables precision-generic engine math code without register-type aliasing ambiguity.
template <gp::concepts::IsFloatingPoint T>
struct SimdTraits;

/// @brief Specialization of SimdTraits for single-precision floating-point types.
template <>
struct SimdTraits<float>
{
    using Real = gp::Float32;
    using IntMaskLane = gp::UInt32;
    using Scalar = ScalarF;
    using Vector4 = Vector4F;
    using Quat = QuatF;
    using Mask4 = Mask4F;
    using IntMask4 = Mask4I;
    using VQ = VQF;
    using VQS = VQSF;
    using VQV = VQVF;
    using VQM = VQMF;
    using Matrix2x2 = Matrix2x2F;
    using Matrix3x3 = Matrix3x3F;
    using Matrix3x4 = Matrix3x4F;
    using Matrix4x4 = Matrix4x4F;
    using Float2 = Float2F;
    using Float3 = Float3F;
    using Float4 = Float4F;
};

/// @brief Specialization of SimdTraits for double-precision floating-point types.
template <>
struct SimdTraits<double>
{
    using Real = gp::Float64;
    using IntMaskLane = gp::UInt64;
    using Scalar = ScalarD;
    using Vector4 = Vector4D;
    using Quat = QuatD;
    using Mask4 = Mask4D;
    using IntMask4 = Mask4Q;
    using VQ = VQD;
    using VQS = VQSD;
    using VQV = VQVD;
    using VQM = VQMD;
    using Matrix2x2 = Matrix2x2D;
    using Matrix3x3 = Matrix3x3D;
    using Matrix3x4 = Matrix3x4D;
    using Matrix4x4 = Matrix4x4D;
    using Float2 = Float2D;
    using Float3 = Float3D;
    using Float4 = Float4D;
};

}   // namespace gp::simd
