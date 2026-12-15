// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/vector/Vector3.hpp"
#include <cmath>   // IWYU pragma: keep

namespace gp::math
{

/// @brief Real spherical-harmonic normalization constants (standard Y_l^m basis, Y-up).
namespace sh
{

// TODO: Consider moving these constants to a shared header with the HLSL or Constants.hpp versions.

inline constexpr Float32 kPi = 3.14159265358979323846f;
inline constexpr Float32 kY00 = 0.28209479177387814347f;    ///< 1 / (2 * sqrt(pi))
inline constexpr Float32 kY1 = 0.48860251190291992159f;     ///< sqrt(3 / (4 * pi))
inline constexpr Float32 kY2m2 = 1.09254843059207907054f;   ///< sqrt(15 / (4 * pi))
inline constexpr Float32 kY20 = 0.31539156525252000603f;    ///< sqrt(5 / (16 * pi))
inline constexpr Float32 kY22 = 0.54627421529603953527f;    ///< sqrt(15 / (16 * pi))

/// @brief Clamped cosine-lobe zonal harmonic transfer coefficients (Ramamoorthi & Hanrahan 2001).
inline constexpr Float32 kCosineLobeL0 = 3.14159265358979323846f;   ///< pi
inline constexpr Float32 kCosineLobeL1 = 2.09439510239319549231f;   ///< 2*pi / 3
inline constexpr Float32 kCosineLobeL2 = 0.78539816339744830962f;   ///< pi / 4

}   // namespace sh

/// @brief Two-band (L0 + L1, 4 coefficients) real Spherical Harmonics basis (`SH2`).
/// @details Mirrors `SH2` in `/Engine/RenderCore/math/SphericalHarmonics.hlsli`.
struct SH2
{
    Float32 c[4]{ 0.0f, 0.0f, 0.0f, 0.0f };

    /// @brief Evaluates the 4 real SH basis functions for unit direction `dir`.
    /// @param[in] dir Unit 3D direction vector.
    /// @return `SH2` basis vector `(Y_0^0, Y_1^{-1}, Y_1^0, Y_1^1)`.
    [[nodiscard]] static constexpr SH2 evaluateBasis(const Vector3F& dir) noexcept
    {
        SH2 result{};
        result.c[0] = sh::kY00;
        result.c[1] = -sh::kY1 * dir.y;
        result.c[2] = sh::kY1 * dir.z;
        result.c[3] = -sh::kY1 * dir.x;
        return result;
    }

    /// @brief Projects a directional impulse `value` along unit direction `dir` into `SH2`.
    /// @param[in] dir Unit 3D direction vector.
    /// @param[in] value Scalar radiance or intensity sample.
    /// @return Projected `SH2` coefficients.
    [[nodiscard]] static constexpr SH2 projectDirection(const Vector3F& dir, const Float32 value) noexcept
    {
        const SH2 basis = evaluateBasis(dir);
        SH2 result{};
        for (UInt32 i = 0u; i < 4u; ++i)
        {
            result.c[i] = basis.c[i] * value;
        }
        return result;
    }

    /// @brief Reconstructs the spherical function value at unit direction `dir`.
    /// @param[in] dir Unit 3D query direction.
    /// @return Dot product of coefficients with `evaluateBasis(dir)`.
    [[nodiscard]] constexpr Float32 evaluate(const Vector3F& dir) const noexcept
    {
        const SH2 basis = evaluateBasis(dir);
        return c[0] * basis.c[0] + c[1] * basis.c[1] + c[2] * basis.c[2] + c[3] * basis.c[3];
    }

    /// @brief Convolves this `SH2` radiance distribution with the clamped Lambertian cosine lobe.
    /// @return Irradiance `SH2` coefficients (evaluating at surface normal `N` yields diffuse irradiance).
    [[nodiscard]] constexpr SH2 convolveCosineLobe() const noexcept
    {
        SH2 result{};
        result.c[0] = c[0] * sh::kCosineLobeL0;
        result.c[1] = c[1] * sh::kCosineLobeL1;
        result.c[2] = c[2] * sh::kCosineLobeL1;
        result.c[3] = c[3] * sh::kCosineLobeL1;
        return result;
    }

    /// @brief Evaluates cosine-convolved Lambertian irradiance along unit surface normal `normal`.
    /// @param[in] normal Unit surface normal.
    /// @return Non-negative diffuse irradiance.
    [[nodiscard]] constexpr Float32 evaluateIrradiance(const Vector3F& normal) const noexcept
    {
        const Float32 val = convolveCosineLobe().evaluate(normal);
        return (val > 0.0f) ? val : 0.0f;
    }

    /// @brief Adds `rhs` component-wise into this `SH2`.
    constexpr SH2& operator+=(const SH2& rhs) noexcept
    {
        for (UInt32 i = 0u; i < 4u; ++i)
        {
            c[i] += rhs.c[i];
        }
        return *this;
    }

    /// @brief Scales all 4 coefficients by `scalar`.
    [[nodiscard]] constexpr SH2 operator*(const Float32 scalar) const noexcept
    {
        SH2 result{};
        for (UInt32 i = 0u; i < 4u; ++i)
        {
            result.c[i] = c[i] * scalar;
        }
        return result;
    }
};

/// @brief Three-band (L0 + L1 + L2, 9 coefficients) real Spherical Harmonics basis (`SH3`).
/// @details Mirrors `SH3` in `/Engine/RenderCore/math/SphericalHarmonics.hlsli`.
struct SH3
{
    Float32 c[9]{ 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };

    /// @brief Evaluates the 9 real SH basis functions for unit direction `dir`.
    /// @param[in] dir Unit 3D direction vector.
    /// @return `SH3` basis vector.
    [[nodiscard]] static constexpr SH3 evaluateBasis(const Vector3F& dir) noexcept
    {
        SH3 result{};
        result.c[0] = sh::kY00;
        result.c[1] = -sh::kY1 * dir.y;
        result.c[2] = sh::kY1 * dir.z;
        result.c[3] = -sh::kY1 * dir.x;
        result.c[4] = sh::kY2m2 * dir.x * dir.y;
        result.c[5] = -sh::kY2m2 * dir.y * dir.z;
        result.c[6] = sh::kY20 * (3.0f * dir.z * dir.z - 1.0f);
        result.c[7] = -sh::kY2m2 * dir.x * dir.z;
        result.c[8] = sh::kY22 * (dir.x * dir.x - dir.y * dir.y);
        return result;
    }

    /// @brief Projects a directional impulse `value` along unit direction `dir` into `SH3`.
    /// @param[in] dir Unit 3D direction vector.
    /// @param[in] value Scalar radiance or intensity sample.
    /// @return Projected `SH3` coefficients.
    [[nodiscard]] static constexpr SH3 projectDirection(const Vector3F& dir, const Float32 value) noexcept
    {
        const SH3 basis = evaluateBasis(dir);
        SH3 result{};
        for (UInt32 i = 0u; i < 9u; ++i)
        {
            result.c[i] = basis.c[i] * value;
        }
        return result;
    }

    /// @brief Reconstructs the spherical function value at unit direction `dir`.
    /// @param[in] dir Unit 3D query direction.
    /// @return Dot product of coefficients with `evaluateBasis(dir)`.
    [[nodiscard]] constexpr Float32 evaluate(const Vector3F& dir) const noexcept
    {
        const SH3 basis = evaluateBasis(dir);
        Float32 sum = 0.0f;
        for (UInt32 i = 0u; i < 9u; ++i)
        {
            sum += c[i] * basis.c[i];
        }
        return sum;
    }

    /// @brief Convolves this `SH3` radiance distribution with the clamped Lambertian cosine lobe.
    /// @return Irradiance `SH3` coefficients.
    [[nodiscard]] constexpr SH3 convolveCosineLobe() const noexcept
    {
        SH3 result{};
        result.c[0] = c[0] * sh::kCosineLobeL0;
        for (UInt32 i = 1u; i < 4u; ++i)
        {
            result.c[i] = c[i] * sh::kCosineLobeL1;
        }
        for (UInt32 i = 4u; i < 9u; ++i)
        {
            result.c[i] = c[i] * sh::kCosineLobeL2;
        }
        return result;
    }

    /// @brief Evaluates cosine-convolved Lambertian irradiance along unit surface normal `normal`.
    /// @param[in] normal Unit surface normal.
    /// @return Non-negative diffuse irradiance.
    [[nodiscard]] constexpr Float32 evaluateIrradiance(const Vector3F& normal) const noexcept
    {
        const Float32 val = convolveCosineLobe().evaluate(normal);
        return (val > 0.0f) ? val : 0.0f;
    }

    /// @brief Adds `rhs` component-wise into this `SH3`.
    constexpr SH3& operator+=(const SH3& rhs) noexcept
    {
        for (UInt32 i = 0u; i < 9u; ++i)
        {
            c[i] += rhs.c[i];
        }
        return *this;
    }

    /// @brief Scales all 9 coefficients by `scalar`.
    [[nodiscard]] constexpr SH3 operator*(const Float32 scalar) const noexcept
    {
        SH3 result{};
        for (UInt32 i = 0u; i < 9u; ++i)
        {
            result.c[i] = c[i] * scalar;
        }
        return result;
    }
};

}   // namespace gp::math
