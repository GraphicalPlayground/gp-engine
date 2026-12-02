// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "SimdConcepts.hpp"   // IWYU pragma: keep
#include "SimdTypes.hpp"      // IWYU pragma: keep

namespace gp::simd
{

namespace detail
{

/// @brief True when the active ABI can pass 2-register (256-bit) homogeneous SIMD aggregates
///        efficiently in registers under `GP_SIMD_CALL`.
inline constexpr bool kPassTwoRegisterSimdByValue = kUsesVectorCall || kHasNEON64 || kHasWasm128 ||
#if GP_SSE2_INTRINSICS && !defined(_WIN32) && defined(__x86_64__)
                                                    true;
#else
                                                    false;
#endif

/// @brief Selects the preferred argument passing type for a given type `T`.
/// @details For scalar types, enums, and small trivially copyable types, pass by value; otherwise, pass by const
//           reference. For SIMD types, pass by value only when the active
template <typename T>
struct ArgSelector
{
    static constexpr bool kByValue = concepts::IsArithmetic<T> || concepts::IsEnum<T> ||
                                     (concepts::IsTriviallyCopyable<T> && sizeof(T) <= sizeof(void*));

    using Type = std::conditional_t<kByValue, T, const T&>;
};

/// @brief Single-register 128-bit SIMD types: pass by value when hardware SIMD is active, else by const ref.
template <typename T>
requires(!kIsScalarFallback) &&
        (concepts::IsSameAs<T, Vector4F> || concepts::IsSameAs<T, QuatF> || concepts::IsSameAs<T, Mask4F> ||
         concepts::IsSameAs<T, Mask4I> || concepts::IsSameAs<T, ScalarF> || concepts::IsSameAs<T, ScalarD> ||
         concepts::IsSameAs<T, Matrix2x2F>)struct ArgSelector<T>
{
    using Type = T;
};

/// @brief Two-register double-precision SIMD types: pass by value only on ABIs supporting register HVAs.
template <typename T>
requires kPassTwoRegisterSimdByValue &&
         (concepts::IsSameAs<T, Vector4D> || concepts::IsSameAs<T, QuatD> || concepts::IsSameAs<T, Mask4D> ||
          concepts::IsSameAs<T, Mask4Q> || concepts::IsSameAs<T, Matrix2x2D>)struct ArgSelector<T>
{
    using Type = T;
};

}   // namespace detail

/// @brief Selects the optimal function parameter passing type (`T` or `const T&`) for the active ABI.
/// @details Use in `GP_SIMD_CALL` function signatures to keep hot SIMD arguments in registers
///          across MSVC `__vectorcall`, SysV x86-64, AArch64 NEON, and WASM128 while avoiding
///          stack copies on scalar fallback or constrained calling conventions.
template <typename T>
using Arg = typename detail::ArgSelector<std::remove_cvref_t<T>>::Type;

using QuatFArg = Arg<QuatF>;
using QuatDArg = Arg<QuatD>;
using Vector4FArg = Arg<Vector4F>;
using Vector4DArg = Arg<Vector4D>;
using Mask4FArg = Arg<Mask4F>;
using Mask4DArg = Arg<Mask4D>;
using Mask4IArg = Arg<Mask4I>;
using Mask4QArg = Arg<Mask4Q>;
using ScalarFArg = Arg<ScalarF>;
using ScalarDArg = Arg<ScalarD>;
using VQFArg = Arg<VQF>;
using VQDArg = Arg<VQD>;
using VQSFArg = Arg<VQSF>;
using VQSDArg = Arg<VQSD>;
using VQVFArg = Arg<VQVF>;
using VQVDArg = Arg<VQVD>;
using VQMFArg = Arg<VQMF>;
using VQMDArg = Arg<VQMD>;
using Matrix2x2FArg = Arg<Matrix2x2F>;
using Matrix2x2DArg = Arg<Matrix2x2D>;
using Matrix3x3FArg = Arg<Matrix3x3F>;
using Matrix3x3DArg = Arg<Matrix3x3D>;
using Matrix3x4FArg = Arg<Matrix3x4F>;
using Matrix3x4DArg = Arg<Matrix3x4D>;
using Matrix4x4FArg = Arg<Matrix4x4F>;
using Matrix4x4DArg = Arg<Matrix4x4D>;

}   // namespace gp::simd
