// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Fill.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Overwrites an array.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void fill(benchmark::State& state)
{
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> InT*
    {
        algorithm::fill(data, count, static_cast<InT>(1));
        return data;
    }
    );
}

/// @brief Baseline of `fill`.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void standardFill(benchmark::State& state)
{
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> InT*
    {
        std::fill(data, data + count, static_cast<InT>(1));
        return data;
    }
    );
}

BENCHMARK(fill<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(standardFill<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(fill<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(standardFill<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(fill<gp::Float32>)->Apply(applyScanSizes);
BENCHMARK(standardFill<gp::Float32>)->Apply(applyScanSizes);

}   // namespace

}   // namespace gp::algorithm::benchmarks
