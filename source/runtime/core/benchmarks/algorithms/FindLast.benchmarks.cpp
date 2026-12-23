// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/FindLast.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>
#include <iterator>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Finds a value that is absent, so the whole array is read.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void findLast(benchmark::State& state)
{
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> gp::USize
    {
        return algorithm::findLast(data, count, static_cast<InT>(1));
    }
    );
}

/// @brief Baseline of `findLast`.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void standardFindLast(benchmark::State& state)
{
    measureScan<InT>(
        state,
        [](InT* const data, const gp::USize count) -> InT*
    {
        return std::find(std::reverse_iterator(data + count), std::reverse_iterator(data), static_cast<InT>(1)).base();
    }
    );
}

BENCHMARK(findLast<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(standardFindLast<gp::UInt8>)->Apply(applyScanSizes);
BENCHMARK(findLast<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(standardFindLast<gp::UInt32>)->Apply(applyScanSizes);
BENCHMARK(findLast<gp::Float32>)->Apply(applyScanSizes);
BENCHMARK(standardFindLast<gp::Float32>)->Apply(applyScanSizes);

}   // namespace

}   // namespace gp::algorithm::benchmarks
