// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// The atmosphere as the renderer draws it, checked in the linear scene color of real frames: against a brute-force
// simulation of light in the air, over a whole day, and from places where the geometry degenerates.

#include "../support/DeferredFrameHarness.hpp"
#include "../support/RendererTestRHI.hpp"
#include "../support/ShaderProbe.hpp"
#include "atmosphere/AtmosphereLighting.hpp"
#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "maths/base/Constants.hpp"
#include "memory/Memory.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include <bit>
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

namespace
{

using Vector3 = math::Vector3<gp::Float32>;

constexpr gp::Float32 kPi = math::Constants<gp::Float32>::pi;

/// @brief Vertical field of view of the harness camera, in radians.
constexpr gp::Float32 kVerticalFov = 0.9f;

/// @brief Angular radius of the disks (`kSunAngularRadius`).
constexpr gp::Float32 kDiskRadius = 0.00465f;

/// @brief Independent runs of the simulation per direction, `kSamplesPerChannel` paths each.
constexpr gp::UInt32 kSeeds = 128u;

/// @brief Runs the brute-force simulation (`AtmosphereReferenceProbe.hlsl`).
/// @param[in] directions Unit view directions.
/// @param[in] heightKm Camera height.
/// @param[in] toSun Unit direction toward a light of illuminance 1.
/// @param[in] wallKm Distance of a black wall, or 0 for none.
/// @param[out] outResults Receives `kSeeds` RGBA radiances per direction.
/// @return True when the probe ran.
[[nodiscard]] bool simulate(
    const gp::Vector<Vector3>& directions,
    const gp::Float32 heightKm,
    const Vector3& toSun,
    const gp::Float32 wallKm,
    gp::Vector<gp::Float32>& outResults
)
{
    rendercore::AtmosphereMediumParams medium{};
    medium.pad[0] = wallKm;
    gp::Float32 raw[sizeof(medium) / sizeof(gp::Float32)]{};
    gp::memory::copyMemory(raw, &medium, sizeof(medium));
    gp::Vector<gp::Float32> inputs;
    gp::UInt32 seed = 1u;
    for (const Vector3& dir: directions)
    {
        for (gp::UInt32 k = 0u; k < kSeeds; ++k)
        {
            appendFloat4(inputs, dir.x, dir.y, dir.z, heightKm);
            appendFloat4(inputs, toSun.x, toSun.y, toSun.z, std::bit_cast<gp::Float32>(seed++));
            for (gp::UInt32 f = 0u; f < 24u; f += 4u)
            {
                appendFloat4(inputs, raw[f], raw[f + 1u], raw[f + 2u], raw[f + 3u]);
            }
        }
    }
    ShaderProbeDesc desc{};
    desc.path = "/Engine/RendererTests/atmosphere/AtmosphereReferenceProbe.hlsl";
    desc.caseCount = static_cast<gp::UInt32>(directions.size()) * kSeeds;
    desc.inputsPerCase = 8u;
    desc.resultsPerCase = 1u;
    return runShaderProbe(desc, inputs, outResults);
}

/// @brief Makes a directional light.
/// @param[in] toLight Unit direction toward the light.
/// @param[in] illuminance Illuminance above the air, every channel.
/// @return The light.
[[nodiscard]] GpuLight makeDirectional(const Vector3& toLight, const gp::Float32 illuminance) noexcept
{
    GpuLight light{};
    light.type = GpuLightType::Directional;
    light.direction[0] = -toLight.x;
    light.direction[1] = -toLight.y;
    light.direction[2] = -toLight.z;
    light.color[0] = illuminance;
    light.color[1] = illuminance;
    light.color[2] = illuminance;
    return light;
}

/// @brief Unit direction at an elevation, in the vertical plane of +X.
/// @param[in] degrees Elevation in degrees; past 90 it comes down on the other side.
/// @return Direction.
[[nodiscard]] Vector3 atElevation(const gp::Float32 degrees) noexcept
{
    const gp::Float32 angle = degrees * kPi / 180.0f;
    return Vector3{ std::cos(angle), std::sin(angle), 0.0f };
}

/// @brief Frames of the production renderer with the atmosphere on.
class AtmosphereTest : public ::testing::Test
{
protected:
    ValidationRHIScope m_rhi{};
    gp::UniquePtr<DeferredFrameHarness> m_harness{};
    gp::Vector<gp::Float32> m_image{};
    LightHandle m_sun{};
    LightHandle m_moon{};
    Vector3 m_forward{};
    Vector3 m_right{};
    Vector3 m_up{};

    virtual void SetUp() override
    {
        if (!m_rhi.initialize(kVulkanRHIModuleName))
        {
            GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
        }
        m_harness = gp::makeUnique<DeferredFrameHarness>();
        ASSERT_TRUE(m_harness->initialize(m_rhi.getModuleManager()));
        m_harness->getSettings().enableAtmosphere = true;
        m_harness->getSettings().enableTAA = false;
        m_sun = m_harness->getScene().addLight(makeDirectional(atElevation(45.0f), 1.0f));
        m_moon = m_harness->getScene().addLight(makeDirectional(atElevation(-45.0f), 0.0f));
    }

    virtual void TearDown() override
    {
        m_harness.reset();
        m_rhi.shutdown();
    }

    /// @brief Points the camera.
    /// @param[in] eye World position.
    /// @param[in] forward View direction, not vertical.
    void look(const Vector3& eye, const Vector3& forward) noexcept
    {
        m_forward = forward / forward.length();
        const Vector3 right = m_forward.cross(Vector3{ 0.0f, 1.0f, 0.0f });
        m_right = right / right.length();
        m_up = m_right.cross(m_forward);
        m_harness->setCamera(eye, eye + m_forward * 10.0f, { 0.0f, 1.0f, 0.0f });
    }

    /// @brief Direction seen at the center of a pixel through the default lens.
    /// @param[in] x Column.
    /// @param[in] y Row.
    /// @return Unit direction.
    [[nodiscard]] Vector3 getDirection(const gp::UInt32 x, const gp::UInt32 y) const noexcept
    {
        const gp::Float32 pixelSize = 2.0f * std::tan(0.5f * kVerticalFov) / DeferredFrameHarness::kHeight;
        const Vector3 dir =
            m_forward +
            m_right * ((static_cast<gp::Float32>(x) + 0.5f - 0.5f * DeferredFrameHarness::kWidth) * pixelSize) -
            m_up * ((static_cast<gp::Float32>(y) + 0.5f - 0.5f * DeferredFrameHarness::kHeight) * pixelSize);
        return dir / dir.length();
    }

    /// @brief Renders one frame and reads it.
    void render() noexcept
    {
        ASSERT_TRUE(m_harness->renderFrames(1u));
        EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
            << rhi::validation::getLastValidationFailureMessage().data();
        ASSERT_TRUE(m_harness->readbackSceneColorHdr(m_image));
    }

    /// @brief Counts the values of the image that are not finite, or negative.
    /// @return Number of bad values.
    [[nodiscard]] gp::UInt32 countBadValues() const noexcept
    {
        gp::UInt32 count = 0u;
        for (const gp::Float32 value: m_image)
        {
            count += (std::isfinite(value) && value >= 0.0f) ? 0u : 1u;
        }
        return count;
    }

    /// @brief Mean of every value of the image, each cut at 100 so that a disk does not decide it.
    /// @return Mean radiance.
    [[nodiscard]] gp::Float64 getMean() const noexcept
    {
        gp::Float64 sum = 0.0;
        for (const gp::Float32 value: m_image)
        {
            sum += static_cast<gp::Float64>(math::min(value, 100.0f));
        }
        return sum / static_cast<gp::Float64>(m_image.size());
    }

    /// @brief One color channel of a pixel.
    [[nodiscard]] gp::Float32 getPixel(const gp::UInt32 x, const gp::UInt32 y, const gp::UInt32 channel) const noexcept
    {
        return m_image[(static_cast<gp::USize>(y) * DeferredFrameHarness::kWidth + x) * 3u + channel];
    }
};

}   // namespace

/// @brief Sky and ground, as drawn, match a simulation that follows light through every scattering order.
TEST_F(AtmosphereTest, SkyMatchesBruteForceSimulation)
{
    constexpr gp::UInt32 kColumns = 4u;
    constexpr gp::UInt32 kRows = 4u;
    constexpr gp::UInt32 kPixels = kColumns * kRows;
    constexpr gp::Float32 kSunElevations[] = { 80.0f, 30.0f, 8.0f, 1.0f };
    constexpr gp::Float32 kHeightMeters = 200.0f;

    look({ 0.0f, kHeightMeters, 0.0f }, { 0.8f, 0.2f, 0.6f });
    for (gp::UInt32 s = 0u; s < 4u; ++s)
    {
        SCOPED_TRACE(kSunElevations[s]);
        const Vector3 toSun = atElevation(kSunElevations[s]);
        m_harness->getScene().updateLight(m_sun, makeDirectional(toSun, 1.0f));
        render();

        gp::Vector<Vector3> directions;
        for (gp::UInt32 p = 0u; p < kPixels; ++p)
        {
            directions.pushBack(getDirection(20u + (p % kColumns) * 40u, 8u + (p / kColumns) * 26u));
        }
        gp::Vector<gp::Float32> results;
        ASSERT_TRUE(simulate(directions, kHeightMeters * 0.001f, toSun, 0.0f, results));

        gp::Float64 errorSum = 0.0;
        gp::Float64 worst = 0.0;
        gp::Float64 noise = 0.0;
        for (gp::UInt32 p = 0u; p < kPixels; ++p)
        {
            const gp::UInt32 x = 20u + (p % kColumns) * 40u;
            const gp::UInt32 y = 8u + (p / kColumns) * 26u;
            gp::Float64 mean[3]{};
            gp::Float64 squares[3]{};
            for (gp::UInt32 k = 0u; k < kSeeds; ++k)
            {
                for (gp::UInt32 c = 0u; c < 3u; ++c)
                {
                    const gp::Float64 value = static_cast<gp::Float64>(results[(p * kSeeds + k) * 4u + c]);
                    mean[c] += value / kSeeds;
                    squares[c] += value * value / kSeeds;
                }
            }
            const gp::Float64 luminance = 0.2126 * mean[0] + 0.7152 * mean[1] + 0.0722 * mean[2];
            for (gp::UInt32 c = 0u; c < 3u; ++c)
            {
                const gp::Float64 drawn = static_cast<gp::Float64>(getPixel(x, y, c));
                // Relative to the luminance too: a channel that is almost black cannot be seen to be wrong.
                const gp::Float64 error = std::abs(drawn - mean[c]) / math::max(mean[c], luminance);
                errorSum += error / (kPixels * 3.0);
                worst = math::max(worst, error);
                noise = math::max(
                    noise,
                    std::sqrt(math::max(squares[c] - mean[c] * mean[c], 0.0) / kSeeds) / math::max(mean[c], luminance)
                );
            }
        }
        EXPECT_LT(noise, 0.02) << "The reference itself is too noisy to judge.";
        // The tables take later scattering orders as isotropic: measured 1 to 4 % on average, 9 % at worst.
        EXPECT_LT(errorSum, 0.05);
        EXPECT_LT(worst, 0.12);
    }
}

/// @brief The air in front of a distant wall adds the light, and only the light, scattered before it.
TEST_F(AtmosphereTest, AerialPerspectiveMatchesBruteForceSimulation)
{
    MaterialDesc black{};
    black.baseColorFactor[0] = black.baseColorFactor[1] = black.baseColorFactor[2] = 0.0f;
    black.metallicFactor = 0.0f;
    black.roughnessFactor = 1.0f;
    // The sun stands behind the wall, and no sky light falls on it: what is left is air.
    const Vector3 toSun = atElevation(30.0f);
    m_harness->getScene().updateLight(m_sun, makeDirectional(toSun, 1.0f));
    m_harness->getView().ambientIntensity = 0.0f;
    m_harness->getView().farPlane = 50000.0f;
    m_harness->getView().clipFromView = math::Matrix4x4F::perspectiveReverseZRH(
        kVerticalFov,
        static_cast<gp::Float32>(DeferredFrameHarness::kWidth) /
            static_cast<gp::Float32>(DeferredFrameHarness::kHeight),
        0.1f,
        50000.0f
    );
    m_harness->addBox({ 25000.0f, 0.0f, 0.0f }, { 100.0f, 20000.0f, 40000.0f }, black);
    // The camera moves instead of the wall.
    for (const gp::Float32 distance: { 500.0f, 4000.0f, 20000.0f })
    {
        SCOPED_TRACE(distance);
        look({ 24900.0f - distance, 200.0f, 0.0f }, { 1.0f, 0.0f, 0.0f });
        render();
        const Vector3 dir = getDirection(80u, 40u);
        gp::Vector<Vector3> directions;
        // The nearest wall stops few paths in the air: the same direction, simulated many times over.
        constexpr gp::UInt32 kDirections = 48u;
        for (gp::UInt32 i = 0u; i < kDirections; ++i)
        {
            directions.pushBack(dir);
        }
        gp::Vector<gp::Float32> results;
        ASSERT_TRUE(simulate(directions, 0.2f, toSun, distance * 0.001f / dir.x, results));
        for (gp::UInt32 c = 0u; c < 3u; ++c)
        {
            gp::Float64 mean = 0.0;
            gp::Float64 square = 0.0;
            for (gp::UInt32 k = 0u; k < kDirections * kSeeds; ++k)
            {
                const gp::Float64 value = static_cast<gp::Float64>(results[k * 4u + c]);
                mean += value / (kDirections * kSeeds);
                square += value * value / (kDirections * kSeeds);
            }
            const gp::Float64 noise = std::sqrt(math::max(square - mean * mean, 0.0) / (kDirections * kSeeds));
            ASSERT_LT(noise, 0.02 * mean) << "The reference itself is too noisy to judge.";
            EXPECT_NEAR(static_cast<gp::Float64>(getPixel(80u, 40u, c)), mean, 0.05 * mean + 2.0 * noise)
                << "channel " << c;
        }
    }
}

/// @brief The sun's disk, drawn through the GPU table, is as dim as the CPU function that colors the light says.
TEST_F(AtmosphereTest, DiskMatchesTheLightThatArrives)
{
    // A narrow lens puts the center pixels well inside the disk.
    m_harness->getView().clipFromView = math::Matrix4x4F::perspectiveReverseZRH(
        0.02f,
        static_cast<gp::Float32>(DeferredFrameHarness::kWidth) /
            static_cast<gp::Float32>(DeferredFrameHarness::kHeight),
        0.1f,
        60.0f
    );
    constexpr gp::Float32 kIlluminance = 0.5f;
    for (const gp::Float32 heightMeters: { 2.0f, 3000.0f, 40000.0f })
    {
        for (const gp::Float32 elevation: { 85.0f, 45.0f, 15.0f, 5.0f, 1.0f })
        {
            SCOPED_TRACE(::testing::Message() << heightMeters << " m, " << elevation << " degrees");
            const Vector3 toSun = atElevation(elevation);
            m_harness->getScene().updateLight(m_sun, makeDirectional(toSun, kIlluminance));
            look({ 0.0f, heightMeters, 0.0f }, toSun);
            render();
            gp::Float32 transmittance[3]{};
            computeTransmittanceToLight(
                rendercore::AtmosphereMediumParams{}, heightMeters * 0.001f, toSun.y, transmittance
            );
            const gp::Float32 center = kIlluminance / (0.8f * kPi * kDiskRadius * kDiskRadius);
            for (gp::UInt32 c = 0u; c < 3u; ++c)
            {
                const gp::Float32 drawn = getPixel(80u, 48u, c) / center;
                EXPECT_NEAR(drawn, transmittance[c], 0.005f + 0.03f * transmittance[c]) << "channel " << c;
            }
        }
    }
}

/// @brief The rim of the sun has pixels between sky and white: no stair-steps, although the sun is far brighter.
TEST_F(AtmosphereTest, DiskEdgeIsSmooth)
{
    // About 20 pixels across the disk.
    m_harness->getView().clipFromView = math::Matrix4x4F::perspectiveReverseZRH(
        0.045f,
        static_cast<gp::Float32>(DeferredFrameHarness::kWidth) /
            static_cast<gp::Float32>(DeferredFrameHarness::kHeight),
        0.1f,
        60.0f
    );
    const Vector3 toSun = atElevation(30.0f);
    m_harness->getScene().updateLight(m_sun, makeDirectional(toSun, 1.8f));
    look({ 0.0f, 2.0f, 0.0f }, toSun);
    render();
    const gp::Float32 sky = getPixel(2u, 2u, 1u);
    gp::UInt32 white = 0u;
    gp::UInt32 between = 0u;
    for (gp::UInt32 y = 0u; y < DeferredFrameHarness::kHeight; ++y)
    {
        for (gp::UInt32 x = 0u; x < DeferredFrameHarness::kWidth; ++x)
        {
            const gp::Float32 value = getPixel(x, y, 1u);
            white += (value > 1000.0f) ? 1u : 0u;
            between += (value > 1.2f * sky && value < 2.0f) ? 1u : 0u;
        }
    }
    EXPECT_GT(white, 200u);
    EXPECT_GT(between, 20u);
}

/// @brief A whole day, sun and moon: no bad value, no jump between steps, a dark night and a bright day.
TEST_F(AtmosphereTest, DayAndNightSweepIsSmoothAndFinite)
{
    MaterialDesc gray{};
    gray.metallicFactor = 0.0f;
    m_harness->addBox({ 0.0f, -0.1f, 0.0f }, { 8.0f, 0.1f, 8.0f }, gray);
    m_harness->addBox({ 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, gray);
    look({ 0.0f, 3.2f, 6.5f }, { 0.1f, 0.05f, -1.0f });
    constexpr gp::UInt32 kSteps = 288u;   // Five minutes each.
    gp::Float64 brightest = 0.0;
    gp::Float64 darkest = 1e30;
    gp::Float64 previous = -1.0;
    gp::Float64 worstJump = 0.0;
    for (gp::UInt32 step = 0u; step <= kSteps; ++step)
    {
        const gp::Float32 elevation = 360.0f * static_cast<gp::Float32>(step) / static_cast<gp::Float32>(kSteps);
        m_harness->getScene().updateLight(m_sun, makeDirectional(atElevation(elevation), 2.0f));
        m_harness->getScene().updateLight(m_moon, makeDirectional(atElevation(elevation + 180.0f), 0.02f));
        render();
        ASSERT_EQ(countBadValues(), 0u) << "elevation " << elevation;
        const gp::Float64 mean = getMean();
        brightest = math::max(brightest, mean);
        darkest = math::min(darkest, mean);
        if (previous >= 0.0)
        {
            // In twilight five minutes change the light a lot: relative to the day, with a floor.
            worstJump = math::max(worstJump, std::abs(mean - previous));
        }
        previous = mean;
    }
    EXPECT_GT(darkest, 0.0);
    EXPECT_LT(darkest, brightest * 0.05) << "Nights are dark.";
    EXPECT_LT(worstJump, brightest * 0.08) << "No jump between two five-minute steps.";
}

/// @brief No bad value on the ground, below it, at the edge of the air, or from space; space is black.
TEST_F(AtmosphereTest, ExtremeCamerasStayFinite)
{
    for (const gp::Float32 height:
         { -5000.0f, -1.0f, 0.0f, 0.5f, 99999.0f, 100000.0f, 100001.0f, 4.0e5f, 2.0e7f, 1.0e9f })
    {
        for (const gp::Float32 pitch: { -1.5f, -0.5f, 0.0f, 0.5f, 1.5f })
        {
            for (const gp::Float32 elevation: { 90.0f, 0.0f, -10.0f, -90.0f })
            {
                m_harness->getScene().updateLight(m_sun, makeDirectional(atElevation(elevation), 2.0f));
                look({ 0.0f, height, 0.0f }, { std::cos(pitch), std::sin(pitch), 0.0f });
                render();
                EXPECT_EQ(countBadValues(), 0u) << height << " m, pitch " << pitch << ", sun " << elevation;
                if (height >= 4.0e5f && pitch > 1.0f && elevation <= 0.0f)
                {
                    EXPECT_LT(getMean(), 1e-5) << "Nothing scatters above the air.";
                }
            }
        }
    }
}

/// @brief The switch changes the image, and off gives the frame that the procedural sky has always given.
TEST_F(AtmosphereTest, SwitchSelectsTheSky)
{
    look({ 0.0f, 2.0f, 0.0f }, { 1.0f, 0.3f, 0.4f });
    render();
    const gp::Float32 physical = getPixel(80u, 20u, 2u);
    m_harness->getSettings().enableAtmosphere = false;
    ASSERT_TRUE(m_harness->renderFrames(2u));
    render();
    const gp::Float32 procedural = getPixel(80u, 20u, 2u);
    m_harness->getSettings().enableAtmosphere = true;
    render();
    // One 16-bit float step apart at most: the two frames may be stored with another pre-exposure.
    EXPECT_NEAR(getPixel(80u, 20u, 2u), physical, 0.001f * physical);
    EXPECT_GT(std::abs(physical - procedural), 0.05f);
}

/// @brief The path tracer and the raster passes show the same sky, the same sun, and the same light on open ground.
TEST_F(AtmosphereTest, PathTracerSharesTheSky)
{
    const gp::rhi::RHIGlobals& globals = gp::rhi::getRHIGlobals();
    if (!globals.rayTracing.supported || !globals.rayTracing.supportsInlineRayTracing)
    {
        GTEST_SKIP() << "Inline ray tracing unavailable on this device.";
    }
    MaterialDesc gray{};
    gray.metallicFactor = 0.0f;
    gray.roughnessFactor = 1.0f;
    m_harness->addBox({ 0.0f, -0.1f, 0.0f }, { 40.0f, 0.1f, 40.0f }, gray);
    m_harness->getView().ambientIntensity = 1.0f;
    m_harness->getScene().updateLight(m_sun, makeDirectional(atElevation(20.0f), 1.0f));

    const auto renderBoth = [this](gp::Vector<gp::Float32>& outRaster) -> void
    {
        m_harness->getSettings().enablePathTracing = false;
        ASSERT_TRUE(m_harness->renderFrames(3u));
        render();
        outRaster = m_image;
        m_harness->getSettings().enablePathTracing = true;
        m_harness->getSettings().pathTracingReferenceMode = true;
        m_harness->getSettings().pathTracingSpp = 8u;
        ASSERT_TRUE(m_harness->renderFrames(64u));
        render();
    };
    // Mean of a 16 x 8 block.
    const auto getBlock =
        [](const gp::Vector<gp::Float32>& image, const gp::UInt32 row, const gp::UInt32 channel) -> gp::Float32
    {
        gp::Float32 sum = 0.0f;
        for (gp::UInt32 y = row; y < row + 8u; ++y)
        {
            for (gp::UInt32 x = 72u; x < 88u; ++x)
            {
                sum += image[(y * DeferredFrameHarness::kWidth + x) * 3u + channel];
            }
        }
        return sum / 128.0f;
    };

    gp::Vector<gp::Float32> raster;
    look({ 0.0f, 2.0f, 0.0f }, { 0.3f, -0.05f, 1.0f });
    renderBoth(raster);
    for (gp::UInt32 c = 0u; c < 3u; ++c)
    {
        SCOPED_TRACE(::testing::Message() << "channel " << c);
        const gp::Float32 sky = getBlock(m_image, 4u, c);
        EXPECT_NEAR(getBlock(raster, 4u, c), sky, 0.01f * sky);
        const gp::UInt32 bottom = DeferredFrameHarness::kHeight - 12u;
        const gp::Float32 ground = getBlock(m_image, bottom, c);
        GTEST_LOG_(INFO) << "measured ground, raster / traced = " << getBlock(raster, bottom, c) / ground;
        EXPECT_NEAR(getBlock(raster, bottom, c), ground, 0.1f * ground);
    }

    // A narrow lens puts the center block inside the sun.
    m_harness->getView().clipFromView = math::Matrix4x4F::perspectiveReverseZRH(
        0.02f,
        static_cast<gp::Float32>(DeferredFrameHarness::kWidth) /
            static_cast<gp::Float32>(DeferredFrameHarness::kHeight),
        0.1f,
        60.0f
    );
    look({ 0.0f, 2.0f, 0.0f }, atElevation(20.0f));
    renderBoth(raster);
    for (gp::UInt32 c = 0u; c < 3u; ++c)
    {
        const gp::UInt32 middle = DeferredFrameHarness::kHeight / 2u - 4u;
        const gp::Float32 sun = getBlock(m_image, middle, c);
        EXPECT_GT(sun, 1000.0f);
        EXPECT_NEAR(getBlock(raster, middle, c), sun, 0.02f * sun) << "channel " << c;
    }
}

}   // namespace gp::renderer::tests
