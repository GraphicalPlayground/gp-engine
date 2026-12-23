// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "postprocess/CameraExposure.hpp"
#include "../support/DeferredFrameHarness.hpp"
#include "../support/RendererTestRHI.hpp"
#include "maths/base/Arithmetic.hpp"
#include "postprocess/CombineLuts.hpp"
#include "validation/ValidationTypes.hpp"
#include <cmath>
#include <gtest/gtest.h>

namespace gp::renderer::tests
{

TEST(CameraExposureTest, FollowsTheExposureEquation)
{
    // f/1, 1 s, ISO 100 defines EV100 0; the sunny 16 rule gives EV100 15 at 1/125 s.
    EXPECT_FLOAT_EQ(computeEV100(1.0f, 1.0f, 100.0f), 0.0f);
    EXPECT_NEAR(computeEV100(16.0f, 1.0f / 125.0f, 100.0f), 15.0f, 0.05f);
    EXPECT_FLOAT_EQ(computeEV100(4.0f, 1.0f / 60.0f, 200.0f), computeEV100(4.0f, 1.0f / 60.0f, 100.0f) - 1.0f);
    EXPECT_FLOAT_EQ(computeExposureScale(3.0f), 0.5f * computeExposureScale(2.0f));
    EXPECT_FLOAT_EQ(computeExposureScale(0.0f), 1.0f / 1.2f);
}

TEST(CombineLutsTest, WhiteBalanceIsNeutralAtItsReference)
{
    const math::Vector3<gp::Float32> neutral = computeWhiteBalance(6500.0f, 0.0f);
    EXPECT_FLOAT_EQ(neutral.x, 1.0f);
    EXPECT_FLOAT_EQ(neutral.y, 1.0f);
    EXPECT_FLOAT_EQ(neutral.z, 1.0f);
    // Tungsten light holds little blue: taking it as white raises blue the most.
    const math::Vector3<gp::Float32> tungsten = computeWhiteBalance(3200.0f, 0.0f);
    EXPECT_GT(tungsten.z, 1.5f);
    EXPECT_LT(tungsten.x, 1.0f);
    const math::Vector3<gp::Float32> shade = computeWhiteBalance(10000.0f, 0.0f);
    EXPECT_LT(shade.z, 1.0f);
}

namespace
{

/// @brief The production renderer without temporal effects: two frames of it are identical.
class ExposedFrameTest : public ::testing::Test
{
protected:
    ValidationRHIScope m_rhi{};
    gp::UniquePtr<DeferredFrameHarness> m_harness{};

    virtual void SetUp() override
    {
        if (!m_rhi.initialize(kVulkanRHIModuleName))
        {
            GTEST_SKIP() << "Vulkan RHI unavailable on this host.";
        }
        m_harness = gp::makeUnique<DeferredFrameHarness>();
        ASSERT_TRUE(m_harness->initialize(m_rhi.getModuleManager()));
        m_harness->getSettings().enableTAA = false;
        // Virtual shadows change their soft edges every frame for TAA to average.
        m_harness->getSettings().enableVirtualShadowMaps = false;
    }

    virtual void TearDown() override
    {
        m_harness.reset();
        m_rhi.shutdown();
    }

    /// @brief Renders until the exposure read back is the one of the current settings, then reads the final color.
    void renderColor(gp::Vector<gp::UInt8>& outRgba)
    {
        ASSERT_TRUE(m_harness->renderFrames(8u));
        ASSERT_TRUE(m_harness->readbackColor(outRgba));
    }
};

/// @brief CIE L*a*b* of linear Rec. 709 light, 1 being white.
[[nodiscard]] math::Vector3<gp::Float32> toLab(const math::Vector3<gp::Float32>& rgb) noexcept
{
    const auto curve = [](const gp::Float32 t) -> gp::Float32
    {
        return (t > 0.008856f) ? std::cbrt(t) : 7.787f * t + 16.0f / 116.0f;
    };
    const gp::Float32 x = curve((0.4124f * rgb.x + 0.3576f * rgb.y + 0.1805f * rgb.z) / 0.9505f);
    const gp::Float32 y = curve(0.2126f * rgb.x + 0.7152f * rgb.y + 0.0722f * rgb.z);
    const gp::Float32 z = curve((0.0193f * rgb.x + 0.1192f * rgb.y + 0.9505f * rgb.z) / 1.089f);
    return { 116.0f * y - 16.0f, 500.0f * (x - y), 200.0f * (y - z) };
}

/// @brief sRGB code to light.
[[nodiscard]] gp::Float32 decodeSrgb(const gp::UInt8 code) noexcept
{
    const gp::Float32 v = static_cast<gp::Float32>(code) / 255.0f;
    return (v <= 0.04045f) ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

/// @brief ST 2084 code to nits.
[[nodiscard]] gp::Float32 decodePq(const gp::Float32 code) noexcept
{
    const gp::Float32 p = std::pow(code, 1.0f / 78.84375f);
    return 10000.0f *
           std::pow(gp::math::max(p - 0.8359375f, 0.0f) / (18.8515625f - 18.6875f * p), 1.0f / 0.1593017578125f);
}

}   // namespace

/// @brief Scene color is stored times the pre-exposure; the picture must not depend on that factor.
TEST_F(ExposedFrameTest, PictureDoesNotDependOnThePreExposure)
{
    m_harness->buildReferenceScene();
    DeferredRendererSettings& settings = m_harness->getSettings();
    settings.enableAutoExposure = false;
    settings.preExposureOverride = 1.0f;
    gp::Vector<gp::UInt8> reference{};
    renderColor(reference);
    for (const gp::Float32 factor: { 0.02f, 64.0f })
    {
        SCOPED_TRACE(::testing::Message() << "pre-exposure " << factor);
        settings.preExposureOverride = factor;
        gp::Vector<gp::UInt8> color{};
        renderColor(color);
        EXPECT_FLOAT_EQ(m_harness->getRenderer()->getPreExposure(), factor);
        gp::Int32 maxDifference = 0;
        for (gp::USize i = 0u; i < color.size(); ++i)
        {
            maxDifference = gp::math::max(
                maxDifference, gp::math::abs(static_cast<gp::Int32>(color[i]) - static_cast<gp::Int32>(reference[i]))
            );
        }
        EXPECT_LE(maxDifference, 2);
    }
}

/// @brief The high dynamic range picture, mapped back to paper white, is the standard range picture.
TEST_F(ExposedFrameTest, HdrMatchesSdrAfterDisplayMapping)
{
    m_harness->buildReferenceScene();
    DeferredRendererSettings& settings = m_harness->getSettings();
    m_harness->getView().exposureMode = ExposureMode::Manual;
    m_harness->getView().manualEV100 = -1.5f;   // Bright enough for highlights above the shoulder.
    gp::Vector<gp::UInt8> sdr{};
    renderColor(sdr);
    m_harness->setDisplayEncoding(DisplayEncoding::Pq);
    ASSERT_TRUE(m_harness->renderFrames(2u));
    gp::Vector<gp::Float32> pq{};
    ASSERT_TRUE(m_harness->readbackPq(pq));

    const gp::Float32 peak = settings.displayPeakNits / settings.displayPaperWhiteNits;
    const gp::Float32 top = (peak - 0.5f) / 0.5f;
    const auto mapToPaperWhite = [top](const gp::Float32 light) -> gp::Float32
    {
        const gp::Float32 t = gp::math::max((light - 0.5f) / 0.5f, 0.0f);
        return gp::math::min(light, 0.5f) + 0.5f * t * (1.0f + t / (top * top)) / (1.0f + t);
    };
    const gp::USize pixelCount = pq.size() / 3u;
    gp::Float64 sum = 0.0;
    gp::Float32 maxDelta = 0.0f;
    gp::Float32 brightest = 0.0f;
    for (gp::USize i = 0u; i < pixelCount; ++i)
    {
        const gp::Float32 r = decodePq(pq[i * 3u]) / settings.displayPaperWhiteNits;
        const gp::Float32 g = decodePq(pq[i * 3u + 1u]) / settings.displayPaperWhiteNits;
        const gp::Float32 b = decodePq(pq[i * 3u + 2u]) / settings.displayPaperWhiteNits;
        const math::Vector3<gp::Float32> light(
            1.6604910f * r - 0.5876411f * g - 0.0728499f * b,
            -0.1245505f * r + 1.1328999f * g - 0.0083494f * b,
            -0.0181508f * r - 0.1005789f * g + 1.1187297f * b
        );
        brightest = gp::math::max(brightest, gp::math::max(light.x, light.y, light.z));
        const math::Vector3<gp::Float32> hdrLab =
            toLab({ mapToPaperWhite(light.x), mapToPaperWhite(light.y), mapToPaperWhite(light.z) });
        const math::Vector3<gp::Float32> sdrLab =
            toLab({ decodeSrgb(sdr[i * 4u]), decodeSrgb(sdr[i * 4u + 1u]), decodeSrgb(sdr[i * 4u + 2u]) });
        const gp::Float32 delta = (hdrLab - sdrLab).length();
        sum += static_cast<gp::Float64>(delta);
        maxDelta = gp::math::max(maxDelta, delta);
    }
    const gp::Float64 meanDelta = sum / static_cast<gp::Float64>(pixelCount);
    GTEST_LOG_(INFO) << "measured dE76 mean " << meanDelta << " max " << maxDelta << ", brightest " << brightest
                     << " x paper white";
    EXPECT_LT(meanDelta, 1.0);
    EXPECT_LT(maxDelta, 2.3f);   // A just noticeable difference.
    EXPECT_GT(brightest, 1.5f) << "The scene has no highlight that uses the high dynamic range.";
}

/// @brief Resizing and switching every post-process feature mid-run, with and without geometry, binds valid resources.
TEST_F(ExposedFrameTest, SurvivesResizesAndToggles)
{
    DeferredRendererSettings& settings = m_harness->getSettings();
    settings.enableTAA = true;
    setConsoleVariable("r.Gi.Method", "Dynamic");   // The defaults of the hosts; the harness turns GI off again.
    const auto expectSoundFrames = [this](const char* const step) -> void
    {
        SCOPED_TRACE(step);
        EXPECT_TRUE(m_harness->renderFrames(3u));
        EXPECT_EQ(rhi::validation::getValidationFailureCount(), 0u)
            << rhi::validation::getLastValidationFailureMessage().data();
        gp::Vector<gp::UInt8> color{};
        EXPECT_TRUE(m_harness->readbackColor(color));
    };
    expectSoundFrames("empty scene");
    m_harness->buildReferenceScene();
    expectSoundFrames("defaults");
    settings.enableFftBloom = true;
    expectSoundFrames("frequency domain bloom");
    settings.renderWidth = 1100u;
    settings.renderHeight = 620u;
    expectSoundFrames("frequency domain bloom, larger");
    settings.renderWidth = 5u;
    settings.renderHeight = 3u;
    expectSoundFrames("frequency domain bloom, tiny");
    settings.enableFftBloom = false;
    expectSoundFrames("mip bloom, tiny");
    settings.renderWidth = DeferredFrameHarness::kWidth;
    settings.renderHeight = DeferredFrameHarness::kHeight;
    settings.enableFftBloom = true;
    settings.exposure = 0.0f;
    expectSoundFrames("no exposure");
    settings.exposure = 1.0f;
    settings.enableBloom = false;
    expectSoundFrames("no bloom");
    settings.enableLocalExposure = false;
    settings.colorTemperature = 3200.0f;
    expectSoundFrames("no local exposure, warm white");
    settings.enableBloom = true;
    settings.enableLocalExposure = true;
    settings.enableFftBloom = false;
    expectSoundFrames("back to the mip bloom");
}

/// @brief The camera is shifted by a fraction of a pixel each frame; on a still view nobody may see it.
TEST_F(ExposedFrameTest, StillViewDoesNotShake)
{
    m_harness->buildReferenceScene();
    m_harness->getSettings().enableTAA = true;
    m_harness->getSettings().enableAutoExposure = false;
    ASSERT_TRUE(m_harness->renderFrames(80u));
    gp::Vector<gp::UInt8> reference{};
    ASSERT_TRUE(m_harness->readbackColor(reference));
    gp::Int32 maxDifference = 0;
    for (gp::UInt32 frame = 0u; frame < 16u; ++frame)
    {
        ASSERT_TRUE(m_harness->renderFrames(1u));
        gp::Vector<gp::UInt8> color{};
        ASSERT_TRUE(m_harness->readbackColor(color));
        ASSERT_EQ(color.size(), reference.size());
        for (gp::USize i = 0u; i < color.size(); ++i)
        {
            maxDifference = gp::math::max(
                maxDifference, gp::math::abs(static_cast<gp::Int32>(color[i]) - static_cast<gp::Int32>(reference[i]))
            );
        }
    }
    GTEST_LOG_(INFO) << "measured still view, largest change " << maxDifference << " of 255";
    EXPECT_LE(maxDifference, 16);   // 31 with a history shorter than the jitter cycle, 10 with this one.
}

/// @brief The neutral curve shows a lit gray at the sRGB code of its exposed light; the filmic curve does not.
TEST_F(ExposedFrameTest, NeutralToneCurveShowsMidtonesAsLit)
{
    DeferredRendererSettings& settings = m_harness->getSettings();
    settings.enableAutoExposure = false;
    settings.enableBloom = false;
    settings.enableLocalExposure = false;
    m_harness->buildReferenceScene();
    const auto measureError = [this](const bool isNeutral) -> gp::Float64
    {
        m_harness->getSettings().useNeutralToneCurve = isNeutral;
        gp::Vector<gp::UInt8> color{};
        renderColor(color);
        gp::Vector<gp::Float32> hdr{};
        EXPECT_TRUE(m_harness->readbackSceneColorHdr(hdr));
        const gp::USize pixelCount = color.size() / 4u;
        const gp::USize stride = hdr.size() / pixelCount;
        gp::Float64 error = 0.0;
        gp::UInt32 count = 0u;
        for (gp::USize i = 0u; i < pixelCount; ++i)
        {
            const gp::Float32* const light = &hdr[i * stride];
            const gp::Float32 brightest = gp::math::max(light[0], light[1], light[2]);
            if (brightest > 0.02f && brightest < 0.7f)
            {
                error += static_cast<gp::Float64>(gp::math::abs(decodeSrgb(color[i * 4u + 1u]) - light[1]) / brightest);
                ++count;
            }
        }
        EXPECT_GT(count, 1000u);
        return error / static_cast<gp::Float64>(gp::math::max(count, 1u));
    };
    const gp::Float64 neutral = measureError(true);
    const gp::Float64 filmic = measureError(false);
    GTEST_LOG_(INFO) << "measured midtone error: neutral " << neutral << ", filmic " << filmic;
    EXPECT_LT(neutral, 0.03);
    EXPECT_GT(filmic, 2.0 * neutral);
}

/// @brief From night to beyond a real noon, 10^7 : 1: scene color stays finite and in range, and the eye adapts to both
/// ends while the picture keeps getting darker below daylight.
TEST_F(ExposedFrameTest, NoonToNightSweepStaysFinite)
{
    m_harness->getSettings().autoExposureSpeed = 1000.0f;
    MaterialDesc gray{};
    gray.metallicFactor = 0.0f;
    // The sun is the only light, and the camera sees no sky: the whole picture scales with it.
    m_harness->getView().ambientIntensity = 0.0f;
    m_harness->setCamera({ 0.0f, 5.0f, 0.1f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f });
    m_harness->addBox({ 0.0f, -0.1f, 0.0f }, { 20.0f, 0.1f, 20.0f }, gray);
    m_harness->addBox({ 0.5f, 0.5f, 0.0f }, { 0.5f, 0.5f, 0.5f }, gray);
    GpuLight sun{};
    sun.type = GpuLightType::Directional;
    sun.direction[0] = -0.4f;
    sun.direction[1] = -0.8f;
    sun.direction[2] = -0.45f;
    const LightHandle handle = m_harness->getScene().addLight(sun);
    const auto setSun = [this, &sun, handle](const gp::Float32 intensity) -> void
    {
        sun.color[0] = intensity;
        sun.color[1] = intensity;
        sun.color[2] = intensity;
        m_harness->getScene().updateLight(handle, sun);
    };
    // Values the 16-bit target stores at its limit: light that was cut off.
    const auto countCutValues = [this]() -> gp::UInt32
    {
        gp::Vector<gp::Float32> hdr{};
        EXPECT_TRUE(m_harness->readbackSceneColorHdr(hdr));
        const gp::Float32 limit = 65000.0f / m_harness->getRenderer()->getPreExposure();
        gp::UInt32 count = 0u;
        for (const gp::Float32 value: hdr)
        {
            count += (value >= limit) ? 1u : 0u;
        }
        return count;
    };
    const auto countBadValues = [this]() -> gp::UInt32
    {
        gp::Vector<gp::Float32> hdr{};
        EXPECT_TRUE(m_harness->readbackSceneColorHdr(hdr));
        gp::UInt32 count = 0u;
        for (const gp::Float32 value: hdr)
        {
            count += std::isfinite(value) ? 0u : 1u;
        }
        return count;
    };
    gp::Float64 firstMean = 0.0;
    gp::Float64 previousMean = 0.0;
    gp::Float64 lastMean = 0.0;
    gp::Float32 firstEV100 = 0.0f;
    for (gp::Int32 decade = 5; decade >= -2; --decade)
    {
        SCOPED_TRACE(::testing::Message() << "light scale 10^" << decade);
        const gp::Float32 scale = std::pow(10.0f, static_cast<gp::Float32>(decade));
        setSun(3.0f * scale);
        ASSERT_TRUE(m_harness->renderFrames(12u));
        EXPECT_EQ(countBadValues(), 0u);
        EXPECT_EQ(countCutValues(), 0u);

        gp::Vector<gp::UInt8> color{};
        ASSERT_TRUE(m_harness->readbackColor(color));
        gp::Float64 mean = 0.0;
        for (gp::USize i = 0u; i < color.size(); i += 4u)
        {
            mean += static_cast<gp::Float64>(color[i + 1u]);
        }
        mean /= static_cast<gp::Float64>(color.size() / 4u);
        const gp::Float32 ev100 = m_harness->getRenderer()->getExposureData().adaptedEV100;
        GTEST_LOG_(INFO) << "measured scale 10^" << decade << ": EV100 " << ev100 << ", mean green " << mean;
        firstMean = (decade == 5) ? mean : firstMean;
        firstEV100 = (decade == 5) ? ev100 : firstEV100;
        // Noon is far above EV100 12, where the metered level is used as is; below, 0.15 stops per stop, at most 2.5.
        const gp::Float32 metered = firstEV100 - static_cast<gp::Float32>(5 - decade) * 3.3219f;
        const gp::Float32 darkening = gp::math::clamp((12.0f - metered) * 0.15f, 0.0f, 2.5f);
        EXPECT_NEAR(ev100, metered + darkening, 0.3f);
        if (darkening == 0.0f)
        {
            EXPECT_NEAR(mean, firstMean, 0.05 * firstMean);
        }
        else
        {
            EXPECT_LT(mean, previousMean + 0.5);
        }
        previousMean = mean;
        lastMean = mean;
    }

    EXPECT_LT(lastMean, 0.7 * firstMean) << "night must not look as bright as noon";

    // Night to noon in one frame: scene color still carries the exposure of the night, and is limited, not infinite.
    setSun(3e5f);
    for (gp::UInt32 frame = 0u; frame < 6u; ++frame)
    {
        ASSERT_TRUE(m_harness->renderFrames(1u));
        EXPECT_EQ(countBadValues(), 0u) << "frame " << frame;
    }

    // The same noon stored as absolute radiance does not fit: the check above depends on the pre-exposure.
    m_harness->getSettings().preExposureOverride = 1.0f;
    ASSERT_TRUE(m_harness->renderFrames(4u));
    EXPECT_GT(countCutValues(), 0u);
}

}   // namespace gp::renderer::tests
