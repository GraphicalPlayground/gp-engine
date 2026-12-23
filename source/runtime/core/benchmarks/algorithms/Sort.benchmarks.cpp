// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Sort.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "algorithms/HeapSort.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Sorts arrays by key. Up to 32 elements, this measures `smallSort`.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void sort(benchmark::State& state)
{
    measureReorder<InT>(
        state,
        [](InT* const data, const gp::USize count, InT* const) -> void
    {
        algorithm::sort(data, count, KeyLess{});
    }
    );
}

/// @brief Baseline of `sort`.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void standardSort(benchmark::State& state)
{
    measureReorder<InT>(
        state,
        [](InT* const data, const gp::USize count, InT* const) -> void
    {
        std::sort(data, data + count, KeyLess{});
    }
    );
}

/// @brief Measures the fallback `sort` takes on adversarial input.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void heapSort(benchmark::State& state)
{
    measureReorder<InT>(
        state,
        [](InT* const data, const gp::USize count, InT* const) -> void
    {
        algorithm::heapSort(data, count, KeyLess{});
    }
    );
}

BENCHMARK(sort<gp::UInt32>)->Apply(applySortSizes);
BENCHMARK(standardSort<gp::UInt32>)->Apply(applySortSizes);
BENCHMARK(sort<KeyedItem>)->Apply(applySortSizes);
BENCHMARK(standardSort<KeyedItem>)->Apply(applySortSizes);
BENCHMARK(sort<WideItem>)->Apply(applySortSizes);
BENCHMARK(standardSort<WideItem>)->Apply(applySortSizes);
BENCHMARK(sort<gp::UInt32>)->Apply(applySortPatterns);
BENCHMARK(standardSort<gp::UInt32>)->Apply(applySortPatterns);
BENCHMARK(heapSort<gp::UInt32>)->Apply(applySortSizes);

}   // namespace

}   // namespace gp::algorithm::benchmarks
