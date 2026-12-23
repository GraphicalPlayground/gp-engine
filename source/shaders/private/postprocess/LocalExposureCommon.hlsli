// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Bilateral grid of log2 luminance: low resolution on screen, and a third axis for the luminance itself, so a bright
// window and the dark wall next to it land in different cells and never mix. A cell stores (sum of log2 luminance *
// weight, weight). Luminance is exposed (with the exposure last read back), so the range is centered on what the eye is
// adapted to.

#pragma once

#define GP_LOCAL_EXPOSURE_TILE_SIZE 64
#define GP_LOCAL_EXPOSURE_SLICE_COUNT 32

static const float kLocalExposureMinLog2 = -14.0f;
static const float kLocalExposureLog2Range = 28.0f;

/// Slice coordinate of a log2 luminance, in slices.
float getLocalExposureSlice(float logLuminance)
{
    return saturate((logLuminance - kLocalExposureMinLog2) / kLocalExposureLog2Range) *
           float(GP_LOCAL_EXPOSURE_SLICE_COUNT - 1);
}
