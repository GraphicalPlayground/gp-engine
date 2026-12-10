// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "maths/color/ColorSpace.hpp"
#include "maths/base/Arithmetic.hpp"
#include "maths/base/Constants.hpp"       // IWYU pragma: keep
#include "maths/base/FloatingPoint.hpp"   // IWYU pragma: keep
#include "threading/sync/Mutex.hpp"
#include <cmath>                          // IWYU pragma: keep

namespace gp::math
{

namespace
{

/// @brief Global working color space mutex and instance.
gp::thread::Mutex g_workingColorSpaceMutex{};

/// @brief Returns the mutable singleton storage for the working `ColorSpace`.
[[nodiscard]] ColorSpace& getMutableWorkingColorSpace() noexcept
{
    static ColorSpace s_working(ColorSpaceType::sRGB);
    return s_working;
}

}   // namespace

Chromaticities::Chromaticities(const ColorSpaceType spaceType) noexcept
{
    switch (spaceType)
    {
    case ColorSpaceType::sRGB:
        red = Vector2<gp::Float64>(0.64, 0.33);
        green = Vector2<gp::Float64>(0.30, 0.60);
        blue = Vector2<gp::Float64>(0.15, 0.06);
        white = getWhitePoint(WhitePoint::CIE1931_D65);
        break;

    case ColorSpaceType::Rec2020:
        red = Vector2<gp::Float64>(0.708, 0.292);
        green = Vector2<gp::Float64>(0.170, 0.797);
        blue = Vector2<gp::Float64>(0.131, 0.046);
        white = getWhitePoint(WhitePoint::CIE1931_D65);
        break;

    case ColorSpaceType::ACESAP0:
        red = Vector2<gp::Float64>(0.7347, 0.2653);
        green = Vector2<gp::Float64>(0.0000, 1.0000);
        blue = Vector2<gp::Float64>(0.0001, -0.0770);
        white = getWhitePoint(WhitePoint::ACES_D60);
        break;

    case ColorSpaceType::ACESAP1:
        red = Vector2<gp::Float64>(0.713, 0.293);
        green = Vector2<gp::Float64>(0.165, 0.830);
        blue = Vector2<gp::Float64>(0.128, 0.044);
        white = getWhitePoint(WhitePoint::ACES_D60);
        break;

    case ColorSpaceType::P3DCI:
        red = Vector2<gp::Float64>(0.680, 0.320);
        green = Vector2<gp::Float64>(0.265, 0.690);
        blue = Vector2<gp::Float64>(0.150, 0.060);
        white = getWhitePoint(WhitePoint::DCI_CalibrationWhite);
        break;

    case ColorSpaceType::P3D65:
        red = Vector2<gp::Float64>(0.680, 0.320);
        green = Vector2<gp::Float64>(0.265, 0.690);
        blue = Vector2<gp::Float64>(0.150, 0.060);
        white = getWhitePoint(WhitePoint::CIE1931_D65);
        break;

    case ColorSpaceType::REDWideGamut:
        red = Vector2<gp::Float64>(0.780308, 0.304253);
        green = Vector2<gp::Float64>(0.121595, 1.493994);
        blue = Vector2<gp::Float64>(0.095612, -0.084589);
        white = getWhitePoint(WhitePoint::CIE1931_D65);
        break;

    case ColorSpaceType::SonySGamut3:
        red = Vector2<gp::Float64>(0.730, 0.280);
        green = Vector2<gp::Float64>(0.140, 0.855);
        blue = Vector2<gp::Float64>(0.100, -0.050);
        white = getWhitePoint(WhitePoint::CIE1931_D65);
        break;

    case ColorSpaceType::SonySGamut3Cine:
        red = Vector2<gp::Float64>(0.766, 0.275);
        green = Vector2<gp::Float64>(0.225, 0.800);
        blue = Vector2<gp::Float64>(0.089, -0.087);
        white = getWhitePoint(WhitePoint::CIE1931_D65);
        break;

    case ColorSpaceType::AlexaWideGamut:
        red = Vector2<gp::Float64>(0.684, 0.313);
        green = Vector2<gp::Float64>(0.221, 0.848);
        blue = Vector2<gp::Float64>(0.0861, -0.1020);
        white = getWhitePoint(WhitePoint::CIE1931_D65);
        break;

    case ColorSpaceType::CanonCinemaGamut:
        red = Vector2<gp::Float64>(0.740, 0.270);
        green = Vector2<gp::Float64>(0.170, 1.140);
        blue = Vector2<gp::Float64>(0.080, -0.100);
        white = getWhitePoint(WhitePoint::CIE1931_D65);
        break;

    case ColorSpaceType::GoProProtuneNative:
        red = Vector2<gp::Float64>(0.698448, 0.193026);
        green = Vector2<gp::Float64>(0.329555, 1.024597);
        blue = Vector2<gp::Float64>(0.108443, -0.034679);
        white = getWhitePoint(WhitePoint::CIE1931_D65);
        break;

    case ColorSpaceType::PanasonicVGamut:
        red = Vector2<gp::Float64>(0.730, 0.280);
        green = Vector2<gp::Float64>(0.165, 0.840);
        blue = Vector2<gp::Float64>(0.100, -0.030);
        white = getWhitePoint(WhitePoint::CIE1931_D65);
        break;

    case ColorSpaceType::PLASA_E1_54:
        red = Vector2<gp::Float64>(0.7347, 0.2653);
        green = Vector2<gp::Float64>(0.1596, 0.8404);
        blue = Vector2<gp::Float64>(0.0366, 0.0001);
        white = Vector2<gp::Float64>(0.4254, 0.4044);
        break;

    case ColorSpaceType::None:
    case ColorSpaceType::Count:
        // falls through
    default:
        red = Vector2<gp::Float64>::zero();
        green = Vector2<gp::Float64>::zero();
        blue = Vector2<gp::Float64>::zero();
        white = Vector2<gp::Float64>::zero();
        break;
    }
}

const ColorSpace& ColorSpace::getWorking() noexcept
{
    return getMutableWorkingColorSpace();
}

void ColorSpace::setWorking(const ColorSpace& workingColorSpace) noexcept
{
    g_workingColorSpaceMutex.lock();
    getMutableWorkingColorSpace() = workingColorSpace;
    g_workingColorSpaceMutex.unlock();
}

ColorSpace::ColorSpace() noexcept
    : ColorSpace(ColorSpaceType::sRGB)
{}

ColorSpace::ColorSpace(const ColorSpaceType spaceType) noexcept
    : m_chromaticities(spaceType)
    , m_type(spaceType)
    , m_isSRGB(spaceType == ColorSpaceType::sRGB)
{
    initializeMatrices();
}

ColorSpace::ColorSpace(
    const Vector2<gp::Float64>& red,
    const Vector2<gp::Float64>& green,
    const Vector2<gp::Float64>& blue,
    const Vector2<gp::Float64>& white
) noexcept
    : m_chromaticities(red, green, blue, white)
    , m_type(ColorSpaceType::None)
    , m_isSRGB(false)
{
    const Chromaticities srgbChroma(ColorSpaceType::sRGB);
    m_isSRGB = m_chromaticities.equals(srgbChroma, 1.0e-7);
    if (m_isSRGB)
    {
        m_type = ColorSpaceType::sRGB;
    }
    initializeMatrices();
}

ColorSpace::ColorSpace(const Chromaticities& chromaticities) noexcept
    : ColorSpace(chromaticities.red, chromaticities.green, chromaticities.blue, chromaticities.white)
{}

bool ColorSpace::equals(const ColorSpace& other, const gp::Float64 tolerance) const noexcept
{
    return m_chromaticities.equals(other.m_chromaticities, tolerance);
}

bool ColorSpace::equals(const Chromaticities& chromaticities, const gp::Float64 tolerance) const noexcept
{
    return m_chromaticities.equals(chromaticities, tolerance);
}

Vector2<gp::Float64>
    ColorSpace::makeChromaticitiesFromTemperature(const gp::Float32 temp, const gp::Float32 tint) noexcept
{
    const gp::Float64 clampedTemp = static_cast<gp::Float64>(gp::math::clamp(temp, 1000.0f, 15000.0f));
    const gp::Float64 clampedTint = static_cast<gp::Float64>(tint);

    // Krystek (1985) rational approximation of Planckian locus in CIE 1960 UCS (u, v)
    const gp::Float64 t2 = clampedTemp * clampedTemp;
    const gp::Float64 u0 = (0.860117757 + 1.54118254e-4 * clampedTemp + 1.28641212e-7 * t2) /
                           (1.0 + 8.42420235e-4 * clampedTemp + 7.08145163e-7 * t2);
    const gp::Float64 v0 = (0.317398726 + 4.22806245e-5 * clampedTemp + 4.20481691e-8 * t2) /
                           (1.0 - 2.89741816e-5 * clampedTemp + 1.61456053e-7 * t2);

    gp::Float64 u = u0;
    gp::Float64 v = v0;

    if (gp::math::abs(clampedTint) > 1.0e-9)
    {
        // Derivative along the Planckian locus via central finite difference for perpendicular isotherm offset
        constexpr gp::Float64 kDeltaT = 10.0;
        const gp::Float64 tp = clampedTemp + kDeltaT;
        const gp::Float64 tm = clampedTemp - kDeltaT;

        const gp::Float64 up = (0.860117757 + 1.54118254e-4 * tp + 1.28641212e-7 * tp * tp) /
                               (1.0 + 8.42420235e-4 * tp + 7.08145163e-7 * tp * tp);
        const gp::Float64 vp = (0.317398726 + 4.22806245e-5 * tp + 4.20481691e-8 * tp * tp) /
                               (1.0 - 2.89741816e-5 * tp + 1.61456053e-7 * tp * tp);

        const gp::Float64 um = (0.860117757 + 1.54118254e-4 * tm + 1.28641212e-7 * tm * tm) /
                               (1.0 + 8.42420235e-4 * tm + 7.08145163e-7 * tm * tm);
        const gp::Float64 vm = (0.317398726 + 4.22806245e-5 * tm + 4.20481691e-8 * tm * tm) /
                               (1.0 - 2.89741816e-5 * tm + 1.61456053e-7 * tm * tm);

        const gp::Float64 du = up - um;
        const gp::Float64 dv = vp - vm;
        const gp::Float64 len = gp::math::sqrt(du * du + dv * dv);
        if (len > 1.0e-12)
        {
            // Standard Delta_uv scale (0.05 max excursion for tint in [-1, 1])
            constexpr gp::Float64 kTintScale = 0.05;
            u += (-dv / len) * clampedTint * kTintScale;
            v += (du / len) * clampedTint * kTintScale;
        }
    }

    const gp::Float64 denom = 2.0 * u - 8.0 * v + 4.0;
    if (gp::math::abs(denom) <= 1.0e-12)
    {
        return getWhitePoint(WhitePoint::CIE1931_D65);
    }

    const gp::Float64 x = (3.0 * u) / denom;
    const gp::Float64 y = (2.0 * v) / denom;
    return Vector2<gp::Float64>(x, y);
}

void ColorSpace::initializeMatrices() noexcept
{
    const Vector3<gp::Float64> rXyz = xyYToXYZ(m_chromaticities.red, 1.0);
    const Vector3<gp::Float64> gXyz = xyYToXYZ(m_chromaticities.green, 1.0);
    const Vector3<gp::Float64> bXyz = xyYToXYZ(m_chromaticities.blue, 1.0);
    const Vector3<gp::Float64> wXyz = xyYToXYZ(m_chromaticities.white, 1.0);

    if (wXyz.isZero())
    {
        m_rgbToXyz = Matrix4x4<gp::Float64>::identity();
        m_xyzToRgb = Matrix4x4<gp::Float64>::identity();
        return;
    }

    // Build unscaled primary matrix P where columns 0, 1, 2 are R_xyz, G_xyz, B_xyz
    const Matrix3x3<gp::Float64> primaries = Matrix3x3<gp::Float64>::fromColumns(rXyz, gXyz, bXyz);

    // Solve for primary scale factors S = P^-1 * W_xyz
    const Matrix3x3<gp::Float64> invPrimaries = primaries.inversed(Matrix3x3<gp::Float64>::identity(), 1.0e-18);
    const Vector3<gp::Float64> scale = invPrimaries * wXyz;

    const Matrix3x3<gp::Float64> rgbToXyz3x3 =
        Matrix3x3<gp::Float64>::fromColumns(rXyz * scale.x, gXyz * scale.y, bXyz * scale.z);

    m_rgbToXyz = Matrix4x4<gp::Float64>{ rgbToXyz3x3 };
    m_xyzToRgb = Matrix4x4<gp::Float64>{ rgbToXyz3x3.inversed(Matrix3x3<gp::Float64>::identity(), 1.0e-18) };
}

Matrix4x4<gp::Float64> ColorSpaceTransform::calcChromaticAdaptationMatrix(
    const Vector3<gp::Float64>& sourceXyz, const Vector3<gp::Float64>& destXyz, const ChromaticAdaptationMethod method
) noexcept
{
    if (sourceXyz.equals(destXyz, 1.0e-7) || sourceXyz.isZero() || destXyz.isZero())
    {
        return Matrix4x4<gp::Float64>::identity();
    }

    if (method == ChromaticAdaptationMethod::None)
    {
        return Matrix4x4<gp::Float64>::scale(
            (gp::math::abs(sourceXyz.x) > 1.0e-12) ? (destXyz.x / sourceXyz.x) : 1.0,
            (gp::math::abs(sourceXyz.y) > 1.0e-12) ? (destXyz.y / sourceXyz.y) : 1.0,
            (gp::math::abs(sourceXyz.z) > 1.0e-12) ? (destXyz.z / sourceXyz.z) : 1.0
        );
    }

    Matrix4x4<gp::Float64> coneMatrix = Matrix4x4<gp::Float64>::identity();
    if (method == ChromaticAdaptationMethod::Bradford)
    {
        coneMatrix = Matrix4x4<gp::Float64>{ 0.8951, 0.2664,  -0.1614, 0.0, -0.7502, 1.7135, 0.0367, 0.0,
                                             0.0389, -0.0685, 1.0296,  0.0, 0.0,     0.0,    0.0,    1.0 };
    }
    else if (method == ChromaticAdaptationMethod::CAT02)
    {
        coneMatrix = Matrix4x4<gp::Float64>{ 0.7328, 0.4296, -0.1624, 0.0, -0.7036, 1.6975, 0.0061, 0.0,
                                             0.0030, 0.0136, 0.9834,  0.0, 0.0,     0.0,    0.0,    1.0 };
    }
    else
    {
        return Matrix4x4<gp::Float64>::identity();
    }

    const Vector3<gp::Float64> srcLms = coneMatrix.transformDirection(sourceXyz);
    const Vector3<gp::Float64> dstLms = coneMatrix.transformDirection(destXyz);

    const Matrix4x4<gp::Float64> lmsScale = Matrix4x4<gp::Float64>::scale(
        (gp::math::abs(srcLms.x) > 1.0e-12) ? (dstLms.x / srcLms.x) : 1.0,
        (gp::math::abs(srcLms.y) > 1.0e-12) ? (dstLms.y / srcLms.y) : 1.0,
        (gp::math::abs(srcLms.z) > 1.0e-12) ? (dstLms.z / srcLms.z) : 1.0
    );

    const Matrix4x4<gp::Float64> invConeMatrix{
        coneMatrix.toMatrix3x3().inversed(Matrix3x3<gp::Float64>::identity(), 1.0e-18)
    };
    return invConeMatrix * (lmsScale * coneMatrix);
}

ColorSpaceTransform::ColorSpaceTransform(
    const ColorSpace& source, const ColorSpace& destination, const ChromaticAdaptationMethod method
) noexcept
{
    if (source.equals(destination, 1.0e-7))
    {
        m_matrix = Matrix4x4<gp::Float64>::identity();
        return;
    }

    const Vector3<gp::Float64> srcWhiteXyz = xyYToXYZ(source.getChromaticities().white, 1.0);
    const Vector3<gp::Float64> dstWhiteXyz = xyYToXYZ(destination.getChromaticities().white, 1.0);
    const Matrix4x4<gp::Float64> cat = calcChromaticAdaptationMatrix(srcWhiteXyz, dstWhiteXyz, method);

    // M = Dst_XyzToRgb * CAT * Src_RgbToXyz
    m_matrix = destination.getXyzToRgb() * (cat * source.getRgbToXyz());
}

ColorSpaceTransform::ColorSpaceTransform(const Matrix4x4<gp::Float64>& matrix) noexcept
    : m_matrix(matrix)
{}

LinearColor ColorSpaceTransform::apply(const LinearColor& color) const noexcept
{
    const Vector3<gp::Float64> rgb{ static_cast<gp::Float64>(color.r),
                                    static_cast<gp::Float64>(color.g),
                                    static_cast<gp::Float64>(color.b) };
    const Vector3<gp::Float64> out = m_matrix.transformPoint(rgb);

    return LinearColor(
        static_cast<gp::Float32>(out.x), static_cast<gp::Float32>(out.y), static_cast<gp::Float32>(out.z), color.a
    );
}

}   // namespace gp::math
