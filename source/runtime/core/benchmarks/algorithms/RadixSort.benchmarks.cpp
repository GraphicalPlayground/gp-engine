// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/RadixSort.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Sorts arrays by integer key. Compare with `sort` and `stableSort` to find the size where it starts to win.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void radixSort(benchmark::State& state)
{
    measureReorder<InT>(
        state,
        [](InT* const data, const gp::USize count, InT* const scratch) -> void
    {
        algorithm::radixSort(
            data,
            count,
            scratch,
            [](const InT& item)
        {
            return keyOf(item);
        }
        );
    }
    );
}

BENCHMARK(radixSort<gp::UInt32>)->Apply(applySortSizes);
BENCHMARK(radixSort<KeyedItem>)->Apply(applySortSizes);
BENCHMARK(radixSort<WideItem>)->Apply(applySortSizes);
BENCHMARK(radixSort<gp::UInt32>)->Apply(applySortPatterns);

}   // namespace

}   // namespace gp::algorithm::benchmarks
