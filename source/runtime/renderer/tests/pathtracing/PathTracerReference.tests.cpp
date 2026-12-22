// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Analytic checks of the path tracing reference: scenes whose answer is known without rendering them.
//
// Surfaces are fully rough dielectrics, so the expected values need the engine's BSDF. It is written again here and its
// energy terms are integrated numerically, not read from the lookup table the shader uses.

#include "../support/DeferredFrameHarness.hpp"
#include "../support/RendererTestRHI.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "device/RHIGlobals.hpp"
#include "maths/base/Constants.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

using Vector3 = math::Vector3<gp::Float32>;

constexpr gp::Float32 kPi = math::Constants<gp::Float32>::pi;

/// @brief Reflectance of a dielectric at normal incidence (`kDielectricF0`).
constexpr gp::Float32 kF0 = 0.04f;

/// @brief Vertical field of view of the harness camera, in radians.
constexpr gp::Float32 kVerticalFov = 0.9f;

/// @brief Largest relative error of a checked value.
constexpr gp::Float32 kTolerance = 0.01f;

/// @brief Side of the pixel blocks compared: averaging one block hides the sampling noise, not an error.
constexpr gp::UInt32 kBlockSize = 16u;

/// @brief Frames accumulated, 8 samples per pixel each.
constexpr gp::UInt32 kFrameCount = 64u;

/// @brief The engine's fully rough dielectric: GGX (`alpha = 1`) with multi-scatter compensation over a coupled
///        Lambert base.
class RoughDielectric final
{
public:
    /// @brief Integrates the energy terms.
    /// @param[in] baseColor Lambert albedo.
    explicit RoughDielectric(const gp::Float32 baseColor) noexcept
        : m_baseColor(baseColor)
    {
        for (gp::UInt32 i = 0u; i < kTableSize; ++i)
        {
            m_specularAlbedo[i] = integrateSpecularAlbedo(getCosine(i), m_compensation[i]);
        }
        for (gp::UInt32 i = 0u; i < kTableSize; ++i)
        {
            const gp::Float32 weight = 2.0f * getCosine(i) / static_cast<gp::Float32>(kTableSize);
            m_diffuseAverage += (1.0f - m_specularAlbedo[i]) * weight;
        }
        for (gp::UInt32 i = 0u; i < kTableSize; ++i)
        {
            m_averageAlbedo += getAlbedo(getCosine(i)) * 2.0f * getCosine(i) / static_cast<gp::Float32>(kTableSize);
        }
    }

    /// @brief Fraction of uniform light reflected toward a view direction.
    /// @param[in] NoV Cosine of the view angle.
    /// @return Directional albedo.
    [[nodiscard]] gp::Float32 getAlbedo(const gp::Float32 NoV) const noexcept
    {
        const gp::Float32 specular = interpolate(m_specularAlbedo, NoV);
        return specular + (1.0f - specular) * m_baseColor;
    }

    /// @brief Fraction of uniform light reflected in total.
    /// @return Hemispherical albedo.
    [[nodiscard]] gp::Float32 getAverageAlbedo() const noexcept
    {
        return m_averageAlbedo;
    }

    /// @brief Radiance reflected toward `V` per unit of irradiance measured across the light direction.
    /// @param[in] N Unit normal.
    /// @param[in] V Unit vector to the viewer.
    /// @param[in] L Unit vector to the light.
    /// @return BSDF times `N.L`.
    [[nodiscard]] gp::Float32 evaluate(const Vector3& N, const Vector3& V, const Vector3& L) const noexcept
    {
        const gp::Float32 NoL = N.dot(L);
        const gp::Float32 NoV = N.dot(V);
        if (NoL <= 0.0f || NoV <= 0.0f)
        {
            return 0.0f;
        }
        const Vector3 H = (V + L) / (V + L).length();
        const gp::Float32 fresnel = kF0 + (1.0f - kF0) * std::pow(1.0f - V.dot(H), 5.0f);
        const gp::Float32 specular = fresnel * kLobe / (NoL + NoV) * interpolate(m_compensation, NoV);
        const gp::Float32 diffuse = m_baseColor * (1.0f - interpolate(m_specularAlbedo, NoV)) *
                                    (1.0f - interpolate(m_specularAlbedo, NoL)) / (kPi * m_diffuseAverage);
        return (specular + diffuse) * NoL;
    }

private:
    static constexpr gp::UInt32 kTableSize = 64u;

    /// @brief At `alpha = 1` the normal distribution is `1 / pi` and Smith's visibility `0.5 / (NoL + NoV)`.
    static constexpr gp::Float32 kLobe = 0.5f / kPi;

    /// @brief Cosine held by a table entry (midpoints).
    [[nodiscard]] static gp::Float32 getCosine(const gp::UInt32 index) noexcept
    {
        return (static_cast<gp::Float32>(index) + 0.5f) / static_cast<gp::Float32>(kTableSize);
    }

    /// @brief Linear lookup of a table at a cosine.
    [[nodiscard]] static gp::Float32
        interpolate(const gp::Float32 (&table)[kTableSize], const gp::Float32 cosine) noexcept
    {
        const gp::Float32 position =
            math::clamp(cosine * kTableSize - 0.5f, 0.0f, static_cast<gp::Float32>(kTableSize - 1u));
        const gp::UInt32 low = math::min(static_cast<gp::UInt32>(position), kTableSize - 2u);
        const gp::Float32 blend = position - static_cast<gp::Float32>(low);
        return table[low] * (1.0f - blend) + table[low + 1u] * blend;
    }

    /// @brief Integrates the specular lobe over the hemisphere of light directions.
    /// @param[in] NoV Cosine of the view angle.
    /// @param[out] outCompensation Multi-scatter factor of the lobe (Turquin 2019).
    /// @return Directional albedo of the lobe, multi-scatter included.
    [[nodiscard]] static gp::Float32
        integrateSpecularAlbedo(const gp::Float32 NoV, gp::Float32& outCompensation) noexcept
    {
        constexpr gp::UInt32 kSteps = 128u;
        const gp::Float32 sinV = std::sqrt(1.0f - NoV * NoV);
        gp::Float64 white = 0.0;
        gp::Float64 colored = 0.0;
        for (gp::UInt32 i = 0u; i < kSteps; ++i)
        {
            const gp::Float32 NoL = (static_cast<gp::Float32>(i) + 0.5f) / static_cast<gp::Float32>(kSteps);
            const gp::Float32 sinL = std::sqrt(1.0f - NoL * NoL);
            for (gp::UInt32 j = 0u; j < kSteps; ++j)
            {
                const gp::Float32 phi = kPi * (static_cast<gp::Float32>(j) + 0.5f) / static_cast<gp::Float32>(kSteps);
                const gp::Float32 VoL = NoV * NoL + sinV * sinL * std::cos(phi);
                const gp::Float32 VoH = std::sqrt(math::max(0.5f * (1.0f + VoL), 0.0f));
                const gp::Float32 lobe = kLobe / (NoL + NoV) * NoL;
                white += static_cast<gp::Float64>(lobe);
                colored += static_cast<gp::Float64>(lobe * (kF0 + (1.0f - kF0) * std::pow(1.0f - VoH, 5.0f)));
            }
        }
        // `phi` covers half the circle; the other half is its mirror image.
        const gp::Float64 stepSolidAngle = 2.0 * static_cast<gp::Float64>(kPi) / (kSteps * kSteps);
        const gp::Float32 energy = static_cast<gp::Float32>(white * stepSolidAngle);
        outCompensation = 1.0f + kF0 * (1.0f - energy) / energy;
        return static_cast<gp::Float32>(colored * stepSolidAngle) * outCompensation;
    }

    gp::Float32 m_baseColor{ 0.0f };
    gp::Float32 m_diffuseAverage{ 0.0f };
    gp::Float32 m_averageAlbedo{ 0.0f };
    gp::Float32 m_specularAlbedo[kTableSize]{};
    gp::Float32 m_compensation[kTableSize]{};
};

/// @brief Creates a gray material.
/// @param[in] baseColor Base color of every channel.
/// @param[in] roughness Perceptual roughness.
/// @param[in] metallic Metallic factor.
/// @param[in] emission Emitted radiance.
/// @return Material description.
[[nodiscard]] MaterialDesc makeGray(
    const gp::Float32 baseColor,
    const gp::Float32 roughness = 1.0f,
    const gp::Float32 metallic = 0.0f,
    const gp::Float32 emission = 0.0f
) noexcept
{
    MaterialDesc desc{};
    for (gp::UInt32 channel = 0u; channel < 3u; ++channel)
    {
        desc.baseColorFactor[channel] = baseColor;
        desc.emissiveFactor[channel] = emission;
    }
    desc.metallicFactor = metallic;
    desc.roughnessFactor = roughness;
    return desc;
}

/// @brief A closed room, or a ground plane, rendered by the path tracer in reference mode without any sky.
class PathTracerReferenceTest : public ::testing::Test
{
protected:
    ValidationRHIScope m_rhi{};
    gp::UniquePtr<DeferredFrameHarness> m_harness{};
    gp::Vector<gp::Float32> m_image{};

    virtual void SetUp() override
    {
        if (!m_rhi.initialize(kVulkanRHIModuleName))
        {
            GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
        }
        const gp::rhi::RHIGlobals& globals = gp::rhi::getRHIGlobals();
        if (!globals.rayTracing.supported || !globals.rayTracing.supportsInlineRayTracing)
        {
            GTEST_SKIP() << "Inline ray tracing unavailable on this device.";
        }
        m_harness = gp::makeUnique<DeferredFrameHarness>();
        ASSERT_TRUE(m_harness->initialize(m_rhi.getModuleManager()));
        m_harness->getView().ambientIntensity = 0.0f;
        DeferredRendererSettings& settings = m_harness->getSettings();
        settings.enablePathTracing = true;
        settings.pathTracingReferenceMode = true;
        settings.pathTracingSpp = 8u;
    }

    virtual void TearDown() override
    {
        m_harness.reset();
        m_rhi.shutdown();
    }

    /// @brief Adds the ground: its top face is the plane `y = 0`.
    void addGround() noexcept
    {
        m_harness->addBox({ 0.0f, -0.1f, 0.0f }, { 20.0f, 0.1f, 20.0f }, makeGray(0.5f));
    }

    /// @brief Adds the six walls of a closed 8 x 4 x 8 room standing on `y = 0`.
    /// @param[in] material Material of every wall.
    void addRoom(const MaterialDesc& material) noexcept
    {
        m_harness->addBox({ 0.0f, -0.1f, 0.0f }, { 4.2f, 0.1f, 4.2f }, material);
        m_harness->addBox({ 0.0f, 4.1f, 0.0f }, { 4.2f, 0.1f, 4.2f }, material);
        m_harness->addBox({ -4.1f, 2.0f, 0.0f }, { 0.1f, 2.0f, 4.2f }, material);
        m_harness->addBox({ 4.1f, 2.0f, 0.0f }, { 0.1f, 2.0f, 4.2f }, material);
        m_harness->addBox({ 0.0f, 2.0f, -4.1f }, { 4.0f, 2.0f, 0.1f }, material);
        m_harness->addBox({ 0.0f, 2.0f, 4.1f }, { 4.0f, 2.0f, 0.1f }, material);
    }

    /// @brief Looks straight down from `height`, accumulates, and reads the image.
    /// @param[in] height Camera height above `y = 0`.
    void render(const gp::Float32 height) noexcept
    {
        m_height = height;
        m_harness->setCamera({ 0.0f, height, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f });
        ASSERT_TRUE(m_harness->renderFrames(kFrameCount));
        EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
            << rhi::validation::getLastValidationFailureMessage().data();
        EXPECT_EQ(m_harness->getRenderer()->getPathTracingSampleCount(), kFrameCount * 8u);
        ASSERT_TRUE(m_harness->readbackSceneColorHdr(m_image));
    }

    /// @brief Point of the plane `y = planeHeight` seen at the center of a pixel.
    /// @param[in] x Pixel column.
    /// @param[in] y Pixel row.
    /// @param[in] planeHeight Height of the plane.
    /// @return World position.
    [[nodiscard]] Vector3
        getPlanePoint(const gp::UInt32 x, const gp::UInt32 y, const gp::Float32 planeHeight = 0.0f) const noexcept
    {
        const gp::Float32 pixelSize =
            2.0f * std::tan(0.5f * kVerticalFov) * (m_height - planeHeight) / DeferredFrameHarness::kHeight;
        return Vector3{ (static_cast<gp::Float32>(x) + 0.5f - 0.5f * DeferredFrameHarness::kWidth) * pixelSize,
                        planeHeight,
                        (static_cast<gp::Float32>(y) + 0.5f - 0.5f * DeferredFrameHarness::kHeight) * pixelSize };
    }

    /// @brief Mean of the green channel over a pixel rectangle.
    /// @param[in] left First column.
    /// @param[in] top First row.
    /// @param[in] width Columns.
    /// @param[in] height Rows.
    /// @return Mean radiance.
    [[nodiscard]] gp::Float32 getMean(
        const gp::UInt32 left, const gp::UInt32 top, const gp::UInt32 width, const gp::UInt32 height
    ) const noexcept
    {
        gp::Float64 sum = 0.0;
        for (gp::UInt32 y = top; y < top + height; ++y)
        {
            for (gp::UInt32 x = left; x < left + width; ++x)
            {
                sum += static_cast<gp::Float64>(m_image[(y * DeferredFrameHarness::kWidth + x) * 3u + 1u]);
            }
        }
        return static_cast<gp::Float32>(sum / (width * height));
    }

    /// @brief Compares every pixel block with the mean of its expected radiance.
    /// @param[in] name Case name, for the messages.
    /// @param[in] expected Radiance expected from a ground point toward the unit view vector.
    template <typename InExpected>
    void expectGround(const char* const name, const InExpected& expected) const
    {
        gp::Float32 worst = 0.0f;
        gp::Float64 imageSum = 0.0;
        gp::Float64 expectedSum = 0.0;
        for (gp::UInt32 top = 0u; top < DeferredFrameHarness::kHeight; top += kBlockSize)
        {
            for (gp::UInt32 left = 0u; left < DeferredFrameHarness::kWidth; left += kBlockSize)
            {
                gp::Float64 sum = 0.0;
                for (gp::UInt32 y = top; y < top + kBlockSize; ++y)
                {
                    for (gp::UInt32 x = left; x < left + kBlockSize; ++x)
                    {
                        const Vector3 position = getPlanePoint(x, y);
                        const Vector3 toEye = Vector3{ 0.0f, m_height, 0.0f } - position;
                        sum += static_cast<gp::Float64>(expected(position, toEye / toEye.length()));
                    }
                }
                const gp::Float32 blockExpected = static_cast<gp::Float32>(sum / (kBlockSize * kBlockSize));
                const gp::Float32 blockMean = getMean(left, top, kBlockSize, kBlockSize);
                EXPECT_NEAR(blockMean / blockExpected, 1.0f, kTolerance)
                    << name << ", block (" << left << ", " << top << ")";
                worst = math::max(worst, math::abs(blockMean / blockExpected - 1.0f));
                imageSum += static_cast<gp::Float64>(blockMean);
                expectedSum += static_cast<gp::Float64>(blockExpected);
            }
        }
        GTEST_LOG_(INFO) << "measured " << name << ": image / expected = " << imageSum / expectedSum
                         << ", worst block error = " << worst * 100.0f << "%";
    }

    gp::Float32 m_height{ 0.0f };
};

}   // namespace

TEST_F(PathTracerReferenceTest, PointLightOverPlaneFollowsInverseSquare)
{
    addGround();
    GpuLight light{};
    light.type = GpuLightType::Point;
    light.position[0] = 0.7f;
    light.position[1] = 0.35f;   // Close enough that a clamped falloff shows.
    light.position[2] = -0.4f;
    light.range = 1000.0f;
    light.color[0] = light.color[1] = light.color[2] = 5.0f;
    m_harness->addLight(light);
    render(4.0f);

    const RoughDielectric ground(0.5f);
    expectGround(
        "point light",
        [&ground](const Vector3& position, const Vector3& V) -> gp::Float32
    {
        const Vector3 toLight = Vector3{ 0.7f, 0.35f, -0.4f } - position;
        const gp::Float32 distance = toLight.length();
        return 5.0f / (distance * distance) * ground.evaluate({ 0.0f, 1.0f, 0.0f }, V, toLight / distance);
    }
    );
}

TEST_F(PathTracerReferenceTest, EveryDirectionalLightCounts)
{
    addGround();
    const Vector3 directions[2] = {
        { 0.48f, -0.8f, 0.36f },
        { -0.6f, -0.8f,  0.0f }
    };
    const gp::Float32 illuminances[2] = { 3.0f, 1.5f };
    for (gp::UInt32 i = 0u; i < 2u; ++i)
    {
        GpuLight light{};
        light.type = GpuLightType::Directional;
        light.direction[0] = directions[i].x;
        light.direction[1] = directions[i].y;
        light.direction[2] = directions[i].z;
        light.color[0] = light.color[1] = light.color[2] = illuminances[i];
        m_harness->addLight(light);
    }
    render(4.0f);

    const RoughDielectric ground(0.5f);
    expectGround(
        "two directional lights",
        [&ground, &directions, &illuminances](const Vector3&, const Vector3& V) -> gp::Float32
    {
        const Vector3 up{ 0.0f, 1.0f, 0.0f };
        return illuminances[0] * ground.evaluate(up, V, directions[0] * -1.0f) +
               illuminances[1] * ground.evaluate(up, V, directions[1] * -1.0f);
    }
    );
}

TEST_F(PathTracerReferenceTest, RectangleLightMatchesItsIntegral)
{
    constexpr gp::Float32 kRadiance = 3.0f;
    constexpr gp::Float32 kLightHeight = 1.5f;
    constexpr gp::Float32 kHalfWidth = 0.6f;
    constexpr gp::Float32 kHalfDepth = 0.4f;
    addGround();
    GpuLight light{};
    light.type = GpuLightType::Area;
    light.position[1] = kLightHeight;
    light.direction[1] = -1.0f;
    light.range = 2.0f * kHalfWidth;
    light.spotCosOuter = 2.0f * kHalfDepth;
    light.color[0] = light.color[1] = light.color[2] = kRadiance;
    m_harness->addLight(light);
    render(4.0f);

    // Integrates `weight(L) * cos(light) / d^2` over the rectangle.
    constexpr gp::UInt32 kSteps = 24u;
    const auto integrate = [](const Vector3& position, const auto& weight) -> gp::Float32
    {
        gp::Float32 sum = 0.0f;
        for (gp::UInt32 i = 0u; i < kSteps * kSteps; ++i)
        {
            const gp::Float32 u = (static_cast<gp::Float32>(i % kSteps) + 0.5f) / kSteps;
            const gp::Float32 v = (static_cast<gp::Float32>(i / kSteps) + 0.5f) / kSteps;
            const Vector3 toLight =
                Vector3{ (2.0f * u - 1.0f) * kHalfWidth, kLightHeight, (2.0f * v - 1.0f) * kHalfDepth } - position;
            const gp::Float32 distance = toLight.length();
            const Vector3 L = toLight / distance;
            sum += weight(L) * L.y / (distance * distance);
        }
        return sum * (4.0f * kHalfWidth * kHalfDepth / (kSteps * kSteps));
    };

    // The integral itself against the closed form under the center: four corner view factors.
    const gp::Float32 a = kHalfWidth / kLightHeight;
    const gp::Float32 b = kHalfDepth / kLightHeight;
    const gp::Float32 closedForm = 2.0f * (a / std::sqrt(1.0f + a * a) * std::atan(b / std::sqrt(1.0f + a * a)) +
                                           b / std::sqrt(1.0f + b * b) * std::atan(a / std::sqrt(1.0f + b * b)));
    const auto lambert = [](const Vector3& L) -> gp::Float32
    {
        return L.y;
    };
    EXPECT_NEAR(integrate(Vector3{ 0.0f, 0.0f, 0.0f }, lambert) / closedForm, 1.0f, 0.001f);

    const RoughDielectric ground(0.5f);
    expectGround(
        "rectangle light",
        [&ground, &integrate](const Vector3& position, const Vector3& V) -> gp::Float32
    {
        const auto reflect = [&ground, &V](const Vector3& L) -> gp::Float32
        {
            return ground.evaluate({ 0.0f, 1.0f, 0.0f }, V, L);
        };
        return kRadiance * integrate(position, reflect);
    }
    );
}

TEST_F(PathTracerReferenceTest, ClosedGrayRoomSumsEveryBounce)
{
    constexpr gp::Float32 kEmission = 0.5f;
    addRoom(makeGray(0.5f, 1.0f, 0.0f, kEmission));
    render(3.5f);

    // Every wall sees the same radiance, so the bounces form the series `E (1 + a + a^2 + ...)`.
    const RoughDielectric wall(0.5f);
    const gp::Float32 incident = kEmission / (1.0f - wall.getAverageAlbedo());
    expectGround(
        "closed gray room",
        [&wall, incident](const Vector3&, const Vector3& V) -> gp::Float32
    {
        return kEmission + wall.getAlbedo(V.y) * incident;
    }
    );
}

TEST_F(PathTracerReferenceTest, WhiteFurnaceNeitherAddsNorLosesLight)
{
    // Black walls glow evenly; whatever reflects all light must shine exactly as bright as they do.
    addRoom(makeGray(0.0f, 1.0f, 0.0f, 1.0f));
    constexpr gp::Float32 kBoxTop = 0.4f;
    const MaterialDesc whites[3] = { makeGray(1.0f, 1.0f, 0.0f),
                                     makeGray(1.0f, 0.5f, 0.0f),
                                     makeGray(1.0f, 0.3f, 1.0f) };
    const char* const names[3] = { "rough white dielectric", "glossy white dielectric", "white metal" };
    for (gp::UInt32 i = 0u; i < 3u; ++i)
    {
        m_harness->addBox({ (static_cast<gp::Float32>(i) - 1.0f) * 1.2f, 0.2f, 0.0f }, { 0.4f, 0.2f, 0.4f }, whites[i]);
    }
    render(3.5f);

    const RoughDielectric wall(0.0f);
    const gp::Float32 incident = 1.0f / (1.0f - wall.getAverageAlbedo());
    for (gp::UInt32 i = 0u; i < 3u; ++i)
    {
        // Pixels well inside the top face of box `i`.
        const gp::Float32 pixelSize = getPlanePoint(1u, 0u, kBoxTop).x - getPlanePoint(0u, 0u, kBoxTop).x;
        const gp::UInt32 center = static_cast<gp::UInt32>(
            0.5f * DeferredFrameHarness::kWidth + (static_cast<gp::Float32>(i) - 1.0f) * 1.2f / pixelSize
        );
        const gp::Float32 mean = getMean(center - 8u, DeferredFrameHarness::kHeight / 2u - 8u, 16u, 16u);
        EXPECT_NEAR(mean / incident, 1.0f, kTolerance) << names[i];
        GTEST_LOG_(INFO) << "measured white furnace, " << names[i] << ": image / expected = " << mean / incident;
    }
}

}   // namespace gp::renderer::tests
