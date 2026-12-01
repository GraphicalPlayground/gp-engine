// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"         // IWYU pragma: keep
#include "maths/simd/SimdConfig.hpp"

namespace gp::simd
{

#if GP_SSE2_INTRINSICS

/// @brief A single-precision quaternion representing a 3D rotation.
/// @details The [x, y, z] components form the vector (imaginary) part and [w] is the scalar (real)
///          part. Represents a 3D rotation without gimbal lock when kept normalized. Uses the
///          Hamilton convention (ij = k) and bivector basis (e32, e13, e21), where a positive
///          rotation around the Z axis turns the X axis onto the Y axis.
/// @note Aliases `__m128` directly on SSE2 for optimal register allocation and codegen.
using QuatF = __m128;

/// @brief A double-precision quaternion representing a 3D rotation.
/// @details The [x, y, z] components form the vector (imaginary) part and [w] is the scalar (real)
///          part. Uses the Hamilton convention (ij = k) and bivector basis (e32, e13, e21).
///          Stored as two 128-bit SSE2 registers to maintain uniform layout and avoid AVX lane-crossing overhead.
struct QuatD
{
    __m128d xy;   // The [x, y] components.
    __m128d zw;   // The [z, w] components.
};

/// @brief A 4D single-precision SIMD vector.
using Vector4F = __m128;

/// @brief A 4D double-precision SIMD vector.
struct Vector4D
{
    __m128d xy;   // The [x, y] components.
    __m128d zw;   // The [z, w] components.
};

/// @brief A 4x32-bit comparison mask for single-precision floats (`~0u` if true, `0u` otherwise).
using Mask4F = __m128;

/// @brief A 4x64-bit comparison mask for double-precision floats (`~0ull` if true, `0ull` otherwise).
struct Mask4D
{
    __m128d xy;   // Comparison mask for the [x, y] lanes.
    __m128d zw;   // Comparison mask for the [z, w] lanes.
};

/// @brief A 4x32-bit integer comparison mask (`~0u` if true, `0u` otherwise).
using Mask4I = __m128i;

/// @brief A 4x64-bit integer comparison mask (`~0ull` if true, `0ull` otherwise).
struct Mask4Q
{
    __m128i xy;   // Comparison mask for the [x, y] lanes.
    __m128i zw;   // Comparison mask for the [z, w] lanes.
};

#elif GP_NEON_INTRINSICS

/// @brief A single-precision quaternion representing a 3D rotation.
/// @details The [x, y, z] components form the vector (imaginary) part and [w] is the scalar (real)
///          part. Represents a 3D rotation without gimbal lock when kept normalized. Uses the
///          Hamilton convention (ij = k) and bivector basis (e32, e13, e21).
using QuatF = float32x4_t;

    #if GP_NEON64_INTRINSICS

/// @brief A double-precision quaternion representing a 3D rotation.
/// @details Stored as two 128-bit AArch64 NEON double-precision vector registers.
struct QuatD
{
    float64x2_t xy;   // The [x, y] components.
    float64x2_t zw;   // The [z, w] components.
};

    #else

/// @brief A double-precision quaternion representing a 3D rotation.
/// @details Uses 16-byte aligned scalar storage on 32-bit ARM where 64-bit float NEON is unavailable.
struct alignas(16) QuatD
{
    double x;   // The [x] component.
    double y;   // The [y] component.
    double z;   // The [z] component.
    double w;   // The [w] component.
};

    #endif

/// @brief A 4D single-precision SIMD vector.
using Vector4F = float32x4_t;

    #if GP_NEON64_INTRINSICS

/// @brief A 4D double-precision SIMD vector.
struct Vector4D
{
    float64x2_t xy;   // The [x, y] components.
    float64x2_t zw;   // The [z, w] components.
};

    #else

/// @brief A 4D double-precision SIMD vector (scalar fallback on 32-bit ARM).
struct alignas(16) Vector4D
{
    double x;   // The [x] component.
    double y;   // The [y] component.
    double z;   // The [z] component.
    double w;   // The [w] component.
};

    #endif

/// @brief A 4x32-bit comparison mask for single-precision floats (`~0u` if true, `0u` otherwise).
using Mask4F = uint32x4_t;

    #if GP_NEON64_INTRINSICS

/// @brief A 4x64-bit comparison mask for double-precision floats (`~0ull` if true, `0ull` otherwise).
struct Mask4D
{
    uint64x2_t xy;   // Comparison mask for the [x, y] lanes.
    uint64x2_t zw;   // Comparison mask for the [z, w] lanes.
};

    #else

/// @brief A 4x64-bit comparison mask for double-precision floats (scalar fallback on 32-bit ARM).
struct alignas(16) Mask4D
{
    gp::UInt64 x;   // The [x] lane.
    gp::UInt64 y;   // The [y] lane.
    gp::UInt64 z;   // The [z] lane.
    gp::UInt64 w;   // The [w] lane.
};

    #endif

/// @brief A 4x32-bit integer comparison mask (`~0u` if true, `0u` otherwise).
/// @details Wrapped in a concrete struct on NEON because MSVC aliases `uint32x4_t` and
///          `float32x4_t` to the same underlying type, and `Mask4F` already aliases `uint32x4_t`.
///          Keeping `Mask4I` distinct prevents duplicate symbol and overload collisions.
struct alignas(16) Mask4I
{
    uint32x4_t value;   // Underlying 4x32-bit NEON integer mask register.
};

    #if GP_NEON64_INTRINSICS

/// @brief A 4x64-bit integer comparison mask (`~0ull` if true, `0ull` otherwise).
struct Mask4Q
{
    uint64x2_t xy;   // Comparison mask for the [x, y] lanes.
    uint64x2_t zw;   // Comparison mask for the [z, w] lanes.
};

    #else

/// @brief A 4x64-bit integer comparison mask (scalar fallback on 32-bit ARM).
struct alignas(16) Mask4Q
{
    gp::UInt64 x;   // The [x] lane.
    gp::UInt64 y;   // The [y] lane.
    gp::UInt64 z;   // The [z] lane.
    gp::UInt64 w;   // The [w] lane.
};

    #endif

#elif GP_WASM128_INTRINSICS

/// @brief A single-precision quaternion representing a 3D rotation.
/// @details Uses WebAssembly 128-bit SIMD (`v128_t`), which is shared across all 128-bit lane types.
///          Uses the Hamilton convention (ij = k) and bivector basis (e32, e13, e21).
using QuatF = v128_t;

/// @brief A double-precision quaternion representing a 3D rotation.
struct QuatD
{
    v128_t xy;   // The [x, y] components.
    v128_t zw;   // The [z, w] components.
};

/// @brief A 4D single-precision SIMD vector.
using Vector4F = v128_t;

/// @brief A 4D double-precision SIMD vector.
struct Vector4D
{
    v128_t xy;   // The [x, y] components.
    v128_t zw;   // The [z, w] components.
};

/// @brief A 4x32-bit comparison mask for single-precision floats (`~0u` if true, `0u` otherwise).
using Mask4F = v128_t;

/// @brief A 4x64-bit comparison mask for double-precision floats (`~0ull` if true, `0ull` otherwise).
struct Mask4D
{
    v128_t xy;   // Comparison mask for the [x, y] lanes.
    v128_t zw;   // Comparison mask for the [z, w] lanes.
};

/// @brief A 4x32-bit integer comparison mask (`~0u` if true, `0u` otherwise).
/// @details Wrapped in a concrete struct on WASM128 so it remains a distinct type from `Mask4F`
///          and `Vector4F`, avoiding overload and duplicate-symbol conflicts.
struct alignas(16) Mask4I
{
    v128_t value;   // Underlying 128-bit WASM SIMD register.
};

/// @brief A 4x64-bit integer comparison mask (`~0ull` if true, `0ull` otherwise).
struct Mask4Q
{
    v128_t xy;   // Comparison mask for the [x, y] lanes.
    v128_t zw;   // Comparison mask for the [z, w] lanes.
};

#else

/// @brief A single-precision quaternion representing a 3D rotation (portable scalar fallback).
/// @details The [x, y, z] components form the vector (imaginary) part and [w] is the scalar (real)
///          part. Uses the Hamilton convention (ij = k) and bivector basis (e32, e13, e21).
struct alignas(16) QuatF
{
    float x;   // The [x] component.
    float y;   // The [y] component.
    float z;   // The [z] component.
    float w;   // The [w] component.
};

/// @brief A double-precision quaternion representing a 3D rotation (portable scalar fallback).
struct alignas(16) QuatD
{
    double x;   // The [x] component.
    double y;   // The [y] component.
    double z;   // The [z] component.
    double w;   // The [w] component.
};

/// @brief A 4D single-precision vector (portable scalar fallback).
struct alignas(16) Vector4F
{
    float x;   // The [x] component.
    float y;   // The [y] component.
    float z;   // The [z] component.
    float w;   // The [w] component.
};

/// @brief A 4D double-precision vector (portable scalar fallback).
struct alignas(16) Vector4D
{
    double x;   // The [x] component.
    double y;   // The [y] component.
    double z;   // The [z] component.
    double w;   // The [w] component.
};

/// @brief A 4x32-bit comparison mask for single-precision floats (portable scalar fallback).
struct alignas(16) Mask4F
{
    gp::UInt32 x;   // The [x] lane (`~0u` if true, `0u` otherwise).
    gp::UInt32 y;   // The [y] lane (`~0u` if true, `0u` otherwise).
    gp::UInt32 z;   // The [z] lane (`~0u` if true, `0u` otherwise).
    gp::UInt32 w;   // The [w] lane (`~0u` if true, `0u` otherwise).
};

/// @brief A 4x64-bit comparison mask for double-precision floats (portable scalar fallback).
struct alignas(16) Mask4D
{
    gp::UInt64 x;   // The [x] lane (`~0ull` if true, `0ull` otherwise).
    gp::UInt64 y;   // The [y] lane (`~0ull` if true, `0ull` otherwise).
    gp::UInt64 z;   // The [z] lane (`~0ull` if true, `0ull` otherwise).
    gp::UInt64 w;   // The [w] lane (`~0ull` if true, `0ull` otherwise).
};

/// @brief A 4x32-bit integer comparison mask (portable scalar fallback).
struct alignas(16) Mask4I
{
    gp::UInt32 x;   // The [x] lane (`~0u` if true, `0u` otherwise).
    gp::UInt32 y;   // The [y] lane (`~0u` if true, `0u` otherwise).
    gp::UInt32 z;   // The [z] lane (`~0u` if true, `0u` otherwise).
    gp::UInt32 w;   // The [w] lane (`~0u` if true, `0u` otherwise).
};

/// @brief A 4x64-bit integer comparison mask (portable scalar fallback).
struct alignas(16) Mask4Q
{
    gp::UInt64 x;   // The [x] lane (`~0ull` if true, `0ull` otherwise).
    gp::UInt64 y;   // The [y] lane (`~0ull` if true, `0ull` otherwise).
    gp::UInt64 z;   // The [z] lane (`~0ull` if true, `0ull` otherwise).
    gp::UInt64 w;   // The [w] lane (`~0ull` if true, `0ull` otherwise).
};

#endif

#if GP_SSE2_INTRINSICS

/// @brief A SIMD-friendly single-precision scalar stored in the lowest lane of an XMM register.
/// @details Avoids unnecessary register-file transfers and lane-clearing instructions on SSE2 when
///          only lane 0 is needed (e.g., reciprocal square root or dot products). Wrapped in a
///          concrete struct so overloads such as `vectorMul(Vector4F, Vector4F)` and
///          `vectorMul(Vector4F, ScalarF)` remain unambiguous.
struct ScalarF
{
    __m128 value;   // Scalar value stored in lane 0; upper lanes are undefined.
};

/// @brief A SIMD-friendly double-precision scalar stored in the lowest lane of an XMM register.
/// @details Wrapped in a concrete struct for clean overload resolution alongside `Vector4D` and
///          `double` while keeping scalar computations inside SSE2 registers.
struct ScalarD
{
    __m128d value;   // Scalar value stored in lane 0; upper lane is undefined.
};

#else

/// @brief A SIMD-friendly single-precision scalar.
/// @details Aliases `float` on NEON, WASM128, and scalar backends where native floating-point
///          registers either share the SIMD register file or have zero-cost scalar interop.
using ScalarF = float;

/// @brief A SIMD-friendly double-precision scalar.
using ScalarD = double;

#endif

namespace detail
{

#if GP_SSE2_INTRINSICS

[[nodiscard]] inline __m128i GP_SIMD_CALL unwrapMask4I(Mask4I mask) noexcept
{
    return mask;
}

[[nodiscard]] inline Mask4I GP_SIMD_CALL wrapMask4I(__m128i mask) noexcept
{
    return mask;
}

#elif GP_NEON_INTRINSICS

[[nodiscard]] inline uint32x4_t GP_SIMD_CALL unwrapMask4I(Mask4I mask) noexcept
{
    return mask.value;
}

[[nodiscard]] inline Mask4I GP_SIMD_CALL wrapMask4I(uint32x4_t mask) noexcept
{
    return Mask4I{ mask };
}

#elif defined(GP_WASM128_INTRINSICS) && GP_WASM128_INTRINSICS

[[nodiscard]] inline v128_t GP_SIMD_CALL unwrapMask4I(Mask4I mask) noexcept
{
    return mask.value;
}

[[nodiscard]] inline Mask4I GP_SIMD_CALL wrapMask4I(v128_t mask) noexcept
{
    return Mask4I{ mask };
}

#else

[[nodiscard]] constexpr Mask4I unwrapMask4I(const Mask4I& mask) noexcept
{
    return mask;
}

[[nodiscard]] constexpr Mask4I wrapMask4I(const Mask4I& mask) noexcept
{
    return mask;
}

#endif

}   // namespace detail

/// @brief A rigid 3D transform (single-precision) composed of a quaternion rotation and translation.
/// @details VQ transforms form a mathematical group with well-defined associative multiplication
///          and exact inversion.
struct VQF
{
    QuatF rotation;         // Normalized rotation quaternion.
    Vector4F translation;   // 3D translation in [x, y, z]; [w] is undefined.
};

/// @brief A rigid 3D transform (double-precision) composed of a quaternion rotation and translation.
/// @details VQ transforms form a mathematical group with well-defined associative multiplication
///          and exact inversion.
struct VQD
{
    QuatD rotation;         // Normalized rotation quaternion.
    Vector4D translation;   // 3D translation in [x, y, z]; [w] is undefined.
};

/// @brief A similarity 3D transform (single-precision) with rotation, translation, and uniform scale.
/// @details VQS transforms form a mathematical group with well-defined multiplication and inversion.
///          Packs translation and uniform scale into a single register for compact 2-register layout.
struct VQSF
{
    QuatF rotation;                 // Normalized rotation quaternion.
    Vector4F translationAndScale;   // Translation in [x, y, z] and uniform scale in [w].
};

/// @brief A similarity 3D transform (double-precision) with rotation, translation, and uniform scale.
/// @details VQS transforms form a mathematical group with well-defined multiplication and inversion.
struct VQSD
{
    QuatD rotation;                 // Normalized rotation quaternion.
    Vector4D translationAndScale;   // Translation in [x, y, z] and uniform scale in [w].
};

/// @brief A 3D transform (single-precision) with rotation, translation, and non-uniform 3D scale.
/// @warning VQV transforms do NOT form a mathematical group. Rotating a non-uniform scale introduces
///          shear that VQV cannot represent and therefore discards. Consequently, multiplication is
///          not associative and inversion is approximate when non-uniform scale is present.
///          Prefer `VQMF` or `Matrix3x4F` when exact composition with non-uniform scale is required.
struct VQVF
{
    QuatF rotation;         // Normalized rotation quaternion.
    Vector4F translation;   // 3D translation in [x, y, z]; [w] is undefined.
    Vector4F scale;         // 3D non-uniform scale in [x, y, z]; [w] is undefined.
};

/// @brief A 3D transform (double-precision) with rotation, translation, and non-uniform 3D scale.
/// @warning VQV transforms do NOT form a mathematical group. See `VQVF` for details on discarded
///          shear during composition and inversion. Prefer `VQMD` or `Matrix3x4D` when exact
///          composition with non-uniform scale is required.
struct VQVD
{
    QuatD rotation;         // Normalized rotation quaternion.
    Vector4D translation;   // 3D translation in [x, y, z]; [w] is undefined.
    Vector4D scale;         // 3D non-uniform scale in [x, y, z]; [w] is undefined.
};

/// @brief An affine 3D transform (single-precision) with rotation, translation, and 3x3 scale/shear.
/// @details Supports non-uniform scale, shear, and reflection. A point transforms as:
///          `p' = p * M * R + t`, where `M` is the 3x3 scale/shear matrix and `R` is the rotation
///          from `rotation`. VQM transforms form a group (associative multiplication, exact inverse).
/// @note The internal packing is opaque and uses 4 SIMD registers: the [w] lanes store the third
///       row of `M` (`m20 = zAxis.x`, `m21 = zAxis.y`, `m22 = zAxis.z`). Use dedicated VQM helpers.
struct VQMF
{
    QuatF rotation;            // Normalized rotation quaternion.
    Vector4F translationM22;   // Translation in [x, y, z] and scale/shear entry `m22` in [w].
    Vector4F xAxisM20;         // Scale/shear X axis in [x, y, z] and entry `m20` in [w].
    Vector4F yAxisM21;         // Scale/shear Y axis in [x, y, z] and entry `m21` in [w].
};

/// @brief An affine 3D transform (double-precision) with rotation, translation, and 3x3 scale/shear.
/// @details See `VQMF` for mathematical definition and opaque 4-vector packing layout.
struct VQMD
{
    QuatD rotation;            // Normalized rotation quaternion.
    Vector4D translationM22;   // Translation in [x, y, z] and scale/shear entry `m22` in [w].
    Vector4D xAxisM20;         // Scale/shear X axis in [x, y, z] and entry `m20` in [w].
    Vector4D yAxisM21;         // Scale/shear Y axis in [x, y, z] and entry `m21` in [w].
};

/// @brief A generic 2x2 single-precision matrix packed into a single 4D SIMD register.
/// @details Stores `[m00, m01, m10, m11]` in `[x, y, z, w]` so 2x2 multiplication, transpose,
///          determinant, and inversion execute in a single 128-bit register.
struct Matrix2x2F
{
    Vector4F xy;   // Row 0 `[m00, m01]` in [x, y] and Row 1 `[m10, m11]` in [z, w].
};

/// @brief A generic 2x2 double-precision matrix packed into a 4D double-precision SIMD vector.
/// @details Stores row 0 `[m00, m01]` in `xy.xy` and row 1 `[m10, m11]` in `xy.zw`.
struct Matrix2x2D
{
    Vector4D xy;   // Row 0 `[m00, m01]` in [x, y] and Row 1 `[m10, m11]` in [z, w].
};

/// @brief A generic 3x3 single-precision matrix stored as three 4D basis vectors.
/// @note The [w] component of each axis vector is undefined.
struct Matrix3x3F
{
    Vector4F xAxis;   // The X basis axis ([w] is undefined).
    Vector4F yAxis;   // The Y basis axis ([w] is undefined).
    Vector4F zAxis;   // The Z basis axis ([w] is undefined).
};

/// @brief A generic 3x3 double-precision matrix stored as three 4D basis vectors.
/// @note The [w] component of each axis vector is undefined.
struct Matrix3x3D
{
    Vector4D xAxis;   // The X basis axis ([w] is undefined).
    Vector4D yAxis;   // The Y basis axis ([w] is undefined).
    Vector4D zAxis;   // The Z basis axis ([w] is undefined).
};

/// @brief A 3x4 affine single-precision matrix representing 3D rotation, translation, scale, and shear.
/// @details Represents a 4x4 affine matrix whose implicit fourth column/row is `[0, 0, 0, 1]`.
///          Properly preserves skew/shear during composition, though mirroring combined with scale
///          cannot be uniquely decomposed back into rotation and scale.
/// @note The implicit `[0, 0, 0, 1]` lanes ([w] of each axis) are not tracked and are undefined.
struct Matrix3x4F
{
    Vector4F xAxis;   // The X basis axis.
    Vector4F yAxis;   // The Y basis axis.
    Vector4F zAxis;   // The Z basis axis.
    Vector4F wAxis;   // The W axis holding the 3D translation.
};

/// @brief A 3x4 affine double-precision matrix representing 3D rotation, translation, scale, and shear.
/// @details See `Matrix3x4F` for layout and affine semantics.
struct Matrix3x4D
{
    Vector4D xAxis;   // The X basis axis.
    Vector4D yAxis;   // The Y basis axis.
    Vector4D zAxis;   // The Z basis axis.
    Vector4D wAxis;   // The W axis holding the 3D translation.
};

/// @brief A generic 4x4 single-precision matrix (suitable for projection and general transforms).
struct Matrix4x4F
{
    Vector4F xAxis;   // The X axis (row/column 0).
    Vector4F yAxis;   // The Y axis (row/column 1).
    Vector4F zAxis;   // The Z axis (row/column 2).
    Vector4F wAxis;   // The W axis (row/column 3).
};

/// @brief A generic 4x4 double-precision matrix.
struct Matrix4x4D
{
    Vector4D xAxis;   // The X axis (row/column 0).
    Vector4D yAxis;   // The Y axis (row/column 1).
    Vector4D zAxis;   // The Z axis (row/column 2).
    Vector4D wAxis;   // The W axis (row/column 3).
};

/// @brief Lane selector for two-input vector mix, shuffle, and permute operations.
/// @details `[X, Y, Z, W]` select lanes from the first input vector; `[A, B, C, D]` select lanes
///          from the second input vector. Convert to index via `std::to_underlying(...)`.
enum class Mix4 : gp::UInt8
{
    X = 0,   // Lane 0 of the first input.
    Y = 1,   // Lane 1 of the first input.
    Z = 2,   // Lane 2 of the first input.
    W = 3,   // Lane 3 of the first input.

    A = 4,   // Lane 0 of the second input.
    B = 5,   // Lane 1 of the second input.
    C = 6,   // Lane 2 of the second input.
    D = 7    // Lane 3 of the second input.
};

/// @brief Identifies one of the three basis axes in 3D space.
enum class Axis3 : gp::UInt8
{
    X = 0,   // The X axis.
    Y = 1,   // The Y axis.
    Z = 2    // The Z axis.
};

/// @brief Identifies one of the four basis axes in 4D space.
enum class Axis4 : gp::UInt8
{
    X = 0,   // The X axis.
    Y = 1,   // The Y axis.
    Z = 2,   // The Z axis.
    W = 3    // The W axis.
};

/// @brief Identifies a component of a 2D vector.
enum class Component2 : gp::UInt8
{
    X = 0,   // The [x] component.
    Y = 1    // The [y] component.
};

/// @brief Identifies a component of a 3D vector.
enum class Component3 : gp::UInt8
{
    X = 0,   // The [x] component.
    Y = 1,   // The [y] component.
    Z = 2    // The [z] component.
};

/// @brief Identifies a component of a 4D vector.
enum class Component4 : gp::UInt8
{
    X = 0,   // The [x] component.
    Y = 1,   // The [y] component.
    Z = 2,   // The [z] component.
    W = 3    // The [w] component.
};

/// @brief An unaligned 2D vector of 32-bit floats for GPU buffers, vertex streams, and serialization.
struct Float2F
{
    using ValueType = float;
    static constexpr gp::USize kComponentCount = 2;

    float x;   // The [x] component.
    float y;   // The [y] component.

    [[nodiscard]] constexpr bool operator==(const Float2F&) const noexcept = default;
};

/// @brief An unaligned 3D vector of 32-bit floats for GPU buffers, vertex streams, and serialization.
struct Float3F
{
    using ValueType = float;
    static constexpr gp::USize kComponentCount = 3;

    float x;   // The [x] component.
    float y;   // The [y] component.
    float z;   // The [z] component.

    [[nodiscard]] constexpr bool operator==(const Float3F&) const noexcept = default;
};

/// @brief An unaligned 4D vector of 32-bit floats for GPU buffers, vertex streams, and serialization.
struct Float4F
{
    using ValueType = float;
    static constexpr gp::USize kComponentCount = 4;

    float x;   // The [x] component.
    float y;   // The [y] component.
    float z;   // The [z] component.
    float w;   // The [w] component.

    [[nodiscard]] constexpr bool operator==(const Float4F&) const noexcept = default;
};

/// @brief An unaligned 2D vector of 64-bit floats for high-precision storage and interop.
struct Float2D
{
    using ValueType = double;
    static constexpr gp::USize kComponentCount = 2;

    double x;   // The [x] component.
    double y;   // The [y] component.

    [[nodiscard]] constexpr bool operator==(const Float2D&) const noexcept = default;
};

/// @brief An unaligned 3D vector of 64-bit floats for high-precision storage and interop.
struct Float3D
{
    using ValueType = double;
    static constexpr gp::USize kComponentCount = 3;

    double x;   // The [x] component.
    double y;   // The [y] component.
    double z;   // The [z] component.

    [[nodiscard]] constexpr bool operator==(const Float3D&) const noexcept = default;
};

/// @brief An unaligned 4D vector of 64-bit floats for high-precision storage and interop.
struct Float4D
{
    using ValueType = double;
    static constexpr gp::USize kComponentCount = 4;

    double x;   // The [x] component.
    double y;   // The [y] component.
    double z;   // The [z] component.
    double w;   // The [w] component.

    [[nodiscard]] constexpr bool operator==(const Float4D&) const noexcept = default;
};

static_assert(sizeof(QuatF) == 16 && alignof(QuatF) == 16, "QuatF must be 16-byte sized and aligned.");
static_assert(sizeof(QuatD) == 32 && alignof(QuatD) >= 16, "QuatD must be 32-byte sized and at least 16-byte aligned.");
static_assert(sizeof(Vector4F) == 16 && alignof(Vector4F) == 16, "Vector4F must be 16-byte sized and aligned.");
static_assert(
    sizeof(Vector4D) == 32 && alignof(Vector4D) >= 16, "Vector4D must be 32-byte sized and at least 16-byte aligned."
);
static_assert(sizeof(Mask4F) == 16 && alignof(Mask4F) == 16, "Mask4F must be 16-byte sized and aligned.");
static_assert(
    sizeof(Mask4D) == 32 && alignof(Mask4D) >= 16, "Mask4D must be 32-byte sized and at least 16-byte aligned."
);
static_assert(sizeof(Mask4I) == 16 && alignof(Mask4I) == 16, "Mask4I must be 16-byte sized and aligned.");
static_assert(
    sizeof(Mask4Q) == 32 && alignof(Mask4Q) >= 16, "Mask4Q must be 32-byte sized and at least 16-byte aligned."
);

static_assert(
    sizeof(Float2F) == 8 && sizeof(Float3F) == 12 && sizeof(Float4F) == 16,
    "Packed float storage types must contain no padding."
);
static_assert(
    sizeof(Float2D) == 16 && sizeof(Float3D) == 24 && sizeof(Float4D) == 32,
    "Packed double storage types must contain no padding."
);

static_assert(sizeof(Matrix2x2F) == 16 && alignof(Matrix2x2F) == 16, "Matrix2x2F must be 16-byte sized and aligned.");
static_assert(
    sizeof(Matrix2x2D) == 32 && alignof(Matrix2x2D) >= 16,
    "Matrix2x2D must be 32-byte sized and at least 16-byte aligned."
);

static_assert(concepts::IsTriviallyCopyable<Vector4F> && concepts::IsTriviallyCopyable<Vector4D>);
static_assert(concepts::IsTriviallyCopyable<QuatF> && concepts::IsTriviallyCopyable<QuatD>);
static_assert(concepts::IsTriviallyCopyable<Mask4I> && concepts::IsTriviallyCopyable<ScalarF>);
static_assert(concepts::IsTriviallyCopyable<Matrix2x2F> && concepts::IsTriviallyCopyable<Matrix2x2D>);
static_assert(concepts::IsTriviallyCopyable<VQMF> && concepts::IsTriviallyCopyable<Matrix4x4F>);
static_assert(
    concepts::IsStandardLayout<Float2F> && concepts::IsStandardLayout<Float3F> && concepts::IsStandardLayout<Float4F>
);
static_assert(
    concepts::IsStandardLayout<Float2D> && concepts::IsStandardLayout<Float3D> && concepts::IsStandardLayout<Float4D>
);

}   // namespace gp::simd
