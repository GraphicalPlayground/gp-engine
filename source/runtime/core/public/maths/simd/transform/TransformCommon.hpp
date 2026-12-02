// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "maths/simd/quat/QuatD.hpp"   // IWYU pragma: keep
#include "maths/simd/quat/QuatF.hpp"   // IWYU pragma: keep
#include "maths/simd/SimdArg.hpp"
#include "maths/simd/SimdConfig.hpp"
#include "maths/simd/SimdMemory.hpp"
#include "maths/simd/SimdTypes.hpp"
#include "maths/simd/vector/Vector4D.hpp"
#include "maths/simd/vector/Vector4F.hpp"

namespace gp::simd
{

namespace detail
{

/// @brief Quiet NaN payload flag stored in `VQM::translationM22.w` when scale/shear is exact identity.
inline constexpr gp::UInt32 kVqmfIdentityScaleShearFlag = 0x7FC00001u;
inline constexpr gp::UInt64 kVqmdIdentityScaleShearFlag = 0x7FF8000020000000ull;

template <typename InFloatType>
[[nodiscard]] GP_FORCEINLINE InFloatType vqmIdentityScaleShearFlag() noexcept;

template <>
[[nodiscard]] GP_FORCEINLINE gp::Float32 vqmIdentityScaleShearFlag<gp::Float32>() noexcept
{
    return bitCast<gp::Float32>(kVqmfIdentityScaleShearFlag);
}

template <>
[[nodiscard]] GP_FORCEINLINE gp::Float64 vqmIdentityScaleShearFlag<gp::Float64>() noexcept
{
    return bitCast<gp::Float64>(kVqmdIdentityScaleShearFlag);
}

[[nodiscard]] GP_FORCEINLINE bool vqmHasIdentityScaleShear(const VQMF& input) noexcept
{
    return bitCast<gp::UInt32>(vectorGetW(input.translationM22)) == kVqmfIdentityScaleShearFlag;
}

[[nodiscard]] GP_FORCEINLINE bool vqmHasIdentityScaleShear(const VQMD& input) noexcept
{
    return bitCast<gp::UInt64>(vectorGetW(input.translationM22)) == kVqmdIdentityScaleShearFlag;
}

struct VqIdentityProxy
{
    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator VQF() const noexcept
    {
        return VQF{ quatIdentityF(), vectorZeroF() };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator VQD() const noexcept
    {
        return VQD{ quatIdentityD(), vectorZeroD() };
    }
};

struct VqsIdentityProxy
{
    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator VQSF() const noexcept
    {
        return VQSF{ quatIdentityF(), vectorSet(0.0f, 0.0f, 0.0f, 1.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator VQSD() const noexcept
    {
        return VQSD{ quatIdentityD(), vectorSet(0.0, 0.0, 0.0, 1.0) };
    }
};

struct VqvIdentityProxy
{
    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator VQVF() const noexcept
    {
        return VQVF{ quatIdentityF(), vectorZeroF(), vectorSet(1.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator VQVD() const noexcept
    {
        return VQVD{ quatIdentityD(), vectorZeroD(), vectorSet(1.0) };
    }
};

struct VqmIdentityProxy
{
    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator VQMF() const noexcept
    {
        return VQMF{ quatIdentityF(),
                     vectorSet(0.0f, 0.0f, 0.0f, vqmIdentityScaleShearFlag<gp::Float32>()),
                     vectorSet(1.0f, 0.0f, 0.0f, 0.0f),
                     vectorSet(0.0f, 1.0f, 0.0f, 0.0f) };
    }

    [[nodiscard]] GP_FORCEINLINE GP_SIMD_CALL operator VQMD() const noexcept
    {
        return VQMD{ quatIdentityD(),
                     vectorSet(0.0, 0.0, 0.0, vqmIdentityScaleShearFlag<gp::Float64>()),
                     vectorSet(1.0, 0.0, 0.0, 0.0),
                     vectorSet(0.0, 1.0, 0.0, 0.0) };
    }
};

}   // namespace detail

/// @brief Creates a single-precision rigid `VQF` transform.
[[nodiscard]] GP_FORCEINLINE constexpr VQF GP_SIMD_CALL vqSet(QuatFArg rotation, Vector4FArg translation) noexcept
{
    return VQF{ rotation, translation };
}

/// @brief Creates a double-precision rigid `VQD` transform.
[[nodiscard]] GP_FORCEINLINE constexpr VQD GP_SIMD_CALL vqSet(QuatDArg rotation, Vector4DArg translation) noexcept
{
    return VQD{ rotation, translation };
}

/// @brief Returns an identity `VQ` proxy convertible to `VQF` or `VQD`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::VqIdentityProxy GP_SIMD_CALL vqIdentity() noexcept
{
    return detail::VqIdentityProxy{};
}

/// @brief Creates a single-precision similarity `VQSF` transform.
[[nodiscard]] GP_FORCEINLINE VQSF GP_SIMD_CALL
    vqsSet(QuatFArg rotation, Vector4FArg translation, const gp::Float32 scale) noexcept
{
    return VQSF{ rotation, vectorSetW(translation, scale) };
}

/// @brief Creates a double-precision similarity `VQSD` transform.
[[nodiscard]] GP_FORCEINLINE VQSD GP_SIMD_CALL
    vqsSet(QuatDArg rotation, Vector4DArg translation, const gp::Float64 scale) noexcept
{
    return VQSD{ rotation, vectorSetW(translation, scale) };
}

/// @brief Returns an identity `VQS` proxy convertible to `VQSF` or `VQSD`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::VqsIdentityProxy GP_SIMD_CALL vqsIdentity() noexcept
{
    return detail::VqsIdentityProxy{};
}

/// @brief Creates a single-precision TRS `VQVF` transform.
[[nodiscard]] GP_FORCEINLINE constexpr VQVF GP_SIMD_CALL
    vqvSet(QuatFArg rotation, Vector4FArg translation, Vector4FArg scale) noexcept
{
    return VQVF{ rotation, translation, scale };
}

/// @brief Creates a double-precision TRS `VQVD` transform.
[[nodiscard]] GP_FORCEINLINE constexpr VQVD GP_SIMD_CALL
    vqvSet(QuatDArg rotation, Vector4DArg translation, Vector4DArg scale) noexcept
{
    return VQVD{ rotation, translation, scale };
}

/// @brief Returns an identity `VQV` proxy convertible to `VQVF` or `VQVD`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::VqvIdentityProxy GP_SIMD_CALL vqvIdentity() noexcept
{
    return detail::VqvIdentityProxy{};
}

/// @brief Returns an identity `VQM` proxy convertible to `VQMF` or `VQMD`.
[[nodiscard]] GP_FORCEINLINE constexpr detail::VqmIdentityProxy GP_SIMD_CALL vqmIdentity() noexcept
{
    return detail::VqmIdentityProxy{};
}

}   // namespace gp::simd
