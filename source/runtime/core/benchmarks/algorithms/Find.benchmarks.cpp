// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Find.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Finds a value that is absent, so the whole array is read.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void find(benchmark::State& state)
{
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> gp::USize
    {
        return algorithm::find(data, count, static_cast<InT>(1));
    }
    );
}

/// @brief Baseline of `find`.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void standardFind(benchmark::State& state)
{
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> InT*
    {
        return std::find(data, data + count, static_cast<InT>(1));
    }
    );
}

BENCHMARK(find<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(standardFind<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(find<gp::UInt16>)->Apply(applyScanSizes);
BENCHMARK(standardFind<gp::UInt16>)->Apply(applyScanSizes);
BENCHMARK(find<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(standardFind<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(find<gp::UInt64>)->Apply(applyScanSizes);
BENCHMARK(standardFind<gp::UInt64>)->Apply(applyScanSizes);
BENCHMARK(find<gp::Float32>)->Apply(applyScanSizes);
BENCHMARK(standardFind<gp::Float32>)->Apply(applyScanSizes);

}   // namespace

}   // namespace gp::algorithm::benchmarks
