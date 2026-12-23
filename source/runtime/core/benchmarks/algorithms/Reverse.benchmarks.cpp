// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Reverse.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Reverses an array in place.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void reverse(benchmark::State& state)
{
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> InT*
    {
        algorithm::reverse(data, count);
        return data;
    }
    );
}

/// @brief Baseline of `reverse`.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void standardReverse(benchmark::State& state)
{
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> InT*
    {
        std::reverse(data, data + count);
        return data;
    }
    );
}

BENCHMARK(reverse<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(standardReverse<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(reverse<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(standardReverse<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(reverse<KeyedItem>)->Apply(applyScanSizes);
BENCHMARK(standardReverse<KeyedItem>)->Apply(applyScanSizes);

}   // namespace

}   // namespace gp::algorithm::benchmarks
