// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Equal.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Compares two equal ranges, each half of the array.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void equal(benchmark::State& state)
{
    // Two halves of one array: both are zero-initialized, so every element is compared.
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> bool
    {
        const gp::USize half = count / 2u;
        return algorithm::equal(data, data + half, half);
    }
    );
}

/// @brief Baseline of `equal`.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void standardEqual(benchmark::State& state)
{
    // Two halves of one array: both are zero-initialized, so every element is compared.
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> bool
    {
        const gp::USize half = count / 2u;
        return std::equal(data, data + half, data + half);
    }
    );
}

BENCHMARK(equal<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(standardEqual<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(equal<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(standardEqual<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(equal<gp::Float32>)->Apply(applyScanSizes);
BENCHMARK(standardEqual<gp::Float32>)->Apply(applyScanSizes);

}   // namespace

}   // namespace gp::algorithm::benchmarks
