// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Search.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Measures the search of an absent word in text where its first letter is frequent, as in real identifiers.
/// @tparam InOperation Callable `(const char* text, gp::USize count, const char* needle, gp::USize needleCount)`.
/// @param[in,out] state Benchmark state. Argument 0 is the size of the text in bytes.
/// @param[in] operation Search to measure.
template <typename InOperation>
void measureSearch(benchmark::State& state, const InOperation& operation)
{
    constexpr char kPhrase[] = "shader texture sampler buffer ";
    constexpr char kNeedle[] = "texel";
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    gp::Vector<char> text(count);
    for (gp::USize i = 0u; i < count; ++i)
    {
        text[i] = kPhrase[i % (sizeof(kPhrase) - 1u)];
    }

    const char* data = text.data();
    const char* needle = kNeedle;
    for (auto _: state)
    {
        benchmark::DoNotOptimize(data);
        benchmark::DoNotOptimize(needle);
        benchmark::DoNotOptimize(operation(data, count, needle, sizeof(kNeedle) - 1u));
    }
    reportPerElement<char>(state, state.range(0));
}

/// @brief Searches a word in a text.
/// @param[in,out] state Benchmark state.
void search(benchmark::State& state)
{
    measureSearch(
        state,
        [](const char* const text, const gp::USize count, const char* const needle, const gp::USize needleCount)
            -> gp::USize
    {
        return algorithm::search(text, count, needle, needleCount);
    }
    );
}

/// @brief Baseline of `search`.
/// @param[in,out] state Benchmark state.
void standardSearch(benchmark::State& state)
{
    measureSearch(
        state,
        [](const char* const text, const gp::USize count, const char* const needle, const gp::USize needleCount)
            -> const char*
    {
        return std::search(text, text + count, needle, needle + needleCount);
    }
    );
}

BENCHMARK(search)->Apply(applyScanSizes);
BENCHMARK(standardSearch)->Apply(applyScanSizes);

}   // namespace

}   // namespace gp::algorithm::benchmarks
