// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Forward-mode automatic differentiation for compute-shaded materials.
//
// A compute shader has no pixel quad, so `ddx` / `ddy` and implicit-LOD `Sample` do not exist. A material carries its
// screen-space derivatives by hand instead: every value that feeds a texture coordinate is a `Dual<T>` (the value plus
// its `d/dx` and `d/dy` in pixels), seeded from the visibility buffer's analytic barycentric derivatives
// (`VisBufferResolve.hlsli:computeVisBufferBarycentrics`). Each operation applies its derivative rule, so a texture
// sample ends with the exact `SampleGrad` gradients of its UV, whatever math produced it.
//
// `materialc` emits these calls; `MaterialIREvaluator.cpp` holds the same rules on the CPU (the unit-test oracle).
// Change both together.
//
// Mounted at `/Engine/RenderCore`; include it as `#include "/Engine/RenderCore/material/DualNumber.hlsli"`.

#pragma once

/// A value and its screen-space partial derivatives.
template <typename T>
struct Dual
{
    T value;
    T dx;
    T dy;
};

template <typename T>
Dual<T> makeDual(T value, T dx, T dy)
{
    Dual<T> result;
    result.value = value;
    result.dx = dx;
    result.dy = dy;
    return result;
}

/// A value that does not vary across the screen.
template <typename T>
Dual<T> dualConstant(T value)
{
    return makeDual(value, value * 0.0f, value * 0.0f);
}

template <typename T>
Dual<T> dualAdd(Dual<T> a, Dual<T> b)
{
    return makeDual(a.value + b.value, a.dx + b.dx, a.dy + b.dy);
}

template <typename T>
Dual<T> dualSubtract(Dual<T> a, Dual<T> b)
{
    return makeDual(a.value - b.value, a.dx - b.dx, a.dy - b.dy);
}

template <typename T>
Dual<T> dualMultiply(Dual<T> a, Dual<T> b)
{
    return makeDual(a.value * b.value, a.dx * b.value + a.value * b.dx, a.dy * b.value + a.value * b.dy);
}

template <typename T>
Dual<T> dualDivide(Dual<T> a, Dual<T> b)
{
    const T inverseSquare = 1.0f / (b.value * b.value);
    return makeDual(
        a.value / b.value,
        (a.dx * b.value - a.value * b.dx) * inverseSquare,
        (a.dy * b.value - a.value * b.dy) * inverseSquare
    );
}

/// Per component, the derivative of the operand `min` picks (`a` on ties).
template <typename T>
Dual<T> dualMin(Dual<T> a, Dual<T> b)
{
    const T pickA = step(a.value, b.value);
    return makeDual(min(a.value, b.value), b.dx + (a.dx - b.dx) * pickA, b.dy + (a.dy - b.dy) * pickA);
}

/// Per component, the derivative of the operand `max` picks (`a` on ties).
template <typename T>
Dual<T> dualMax(Dual<T> a, Dual<T> b)
{
    const T pickA = step(b.value, a.value);
    return makeDual(max(a.value, b.value), b.dx + (a.dx - b.dx) * pickA, b.dy + (a.dy - b.dy) * pickA);
}

template <typename T>
Dual<float> dualDot(Dual<T> a, Dual<T> b)
{
    return makeDual(dot(a.value, b.value), dot(a.dx, b.value) + dot(a.value, b.dx), dot(a.dy, b.value) + dot(a.value, b.dy));
}

/// `lerp(a, b, t) = a + (b - a) * t`.
template <typename T>
Dual<T> dualLerp(Dual<T> a, Dual<T> b, Dual<T> t)
{
    const T delta = b.value - a.value;
    return makeDual(
        lerp(a.value, b.value, t.value),
        a.dx + (b.dx - a.dx) * t.value + delta * t.dx,
        a.dy + (b.dy - a.dy) * t.value + delta * t.dy
    );
}

template <typename T>
Dual<T> dualSaturate(Dual<T> a)
{
    const T inside = step(0.0f, a.value) * step(a.value, 1.0f);
    return makeDual(saturate(a.value), a.dx * inside, a.dy * inside);
}

template <typename T>
Dual<T> dualSin(Dual<T> a)
{
    const T slope = cos(a.value);
    return makeDual(sin(a.value), a.dx * slope, a.dy * slope);
}

template <typename T>
Dual<T> dualCos(Dual<T> a)
{
    const T slope = -sin(a.value);
    return makeDual(cos(a.value), a.dx * slope, a.dy * slope);
}

template <typename T>
Dual<T> dualAbs(Dual<T> a)
{
    const T slope = sign(a.value);
    return makeDual(abs(a.value), a.dx * slope, a.dy * slope);
}

/// `floor` is piecewise constant: its derivative is 0 everywhere it exists.
template <typename T>
Dual<T> dualFloor(Dual<T> a)
{
    return dualConstant(floor(a.value));
}

/// `frac(x) = x - floor(x)`: the derivative passes through (the jump at integers is ignored, as hardware does).
template <typename T>
Dual<T> dualFrac(Dual<T> a)
{
    return makeDual(frac(a.value), a.dx, a.dy);
}

template <typename T>
Dual<T> dualSqrt(Dual<T> a)
{
    const T root = sqrt(a.value);
    const T slope = 0.5f / max(root, 1e-8f);
    return makeDual(root, a.dx * slope, a.dy * slope);
}

/// `d(a^b) = a^b * (b / a * da + ln(a) * db)`.
template <typename T>
Dual<T> dualPower(Dual<T> a, Dual<T> b)
{
    const T result = pow(a.value, b.value);
    const T safeA = max(a.value, 1e-8f);
    const T slopeA = result * b.value / safeA;
    const T slopeB = result * log(safeA);
    return makeDual(result, a.dx * slopeA + b.dx * slopeB, a.dy * slopeA + b.dy * slopeB);
}

/// `d(v / |v|) = (dv - n * dot(n, dv)) / |v|`.
template <typename T>
Dual<T> dualNormalize(Dual<T> a)
{
    const float inverseLength = rsqrt(max(dot(a.value, a.value), 1e-16f));
    const T n = a.value * inverseLength;
    return makeDual(n, (a.dx - n * dot(n, a.dx)) * inverseLength, (a.dy - n * dot(n, a.dy)) * inverseLength);
}
