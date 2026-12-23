// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/StableSort.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Sorts arrays by key, keeping equal keys in order.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void stableSort(benchmark::State& state)
{
    measureReorder<InT>(
        state,
        [](InT* const data, const gp::USize count, InT* const scratch) -> void
    {
        algorithm::stableSort(data, count, scratch, KeyLess{});
    }
    );
}

/// @brief Baseline of `stableSort`. Its time includes the heap allocation of its own scratch.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void standardStableSort(benchmark::State& state)
{
    measureReorder<InT>(
        state,
        [](InT* const data, const gp::USize count, InT* const) -> void
    {
        std::stable_sort(data, data + count, KeyLess{});
    }
    );
}

BENCHMARK(stableSort<gp::UInt32>)->Apply(applySortSizes);
BENCHMARK(standardStableSort<gp::UInt32>)->Apply(applySortSizes);
BENCHMARK(stableSort<KeyedItem>)->Apply(applySortSizes);
BENCHMARK(standardStableSort<KeyedItem>)->Apply(applySortSizes);
BENCHMARK(stableSort<WideItem>)->Apply(applySortSizes);
BENCHMARK(standardStableSort<WideItem>)->Apply(applySortSizes);
BENCHMARK(stableSort<gp::UInt32>)->Apply(applySortPatterns);
BENCHMARK(standardStableSort<gp::UInt32>)->Apply(applySortPatterns);

}   // namespace

}   // namespace gp::algorithm::benchmarks
