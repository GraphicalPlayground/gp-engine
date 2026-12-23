// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Count.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Counts a value that every element holds.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void count(benchmark::State& state)
{
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> gp::USize
    {
        return algorithm::count(data, count, InT{});
    }
    );
}

/// @brief Baseline of `count`.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void standardCount(benchmark::State& state)
{
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> gp::USize
    {
        return static_cast<gp::USize>(std::count(data, data + count, InT{}));
    }
    );
}

BENCHMARK(count<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(standardCount<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(count<gp::UInt16>)->Apply(applyScanSizes);
BENCHMARK(standardCount<gp::UInt16>)->Apply(applyScanSizes);
BENCHMARK(count<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(standardCount<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(count<gp::UInt64>)->Apply(applyScanSizes);
BENCHMARK(standardCount<gp::UInt64>)->Apply(applyScanSizes);
BENCHMARK(count<gp::Float32>)->Apply(applyScanSizes);
BENCHMARK(standardCount<gp::Float32>)->Apply(applyScanSizes);

}   // namespace

}   // namespace gp::algorithm::benchmarks
