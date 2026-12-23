// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/Unique.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Compacts runs of random length: 1 element out of 16 repeats its neighbor.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void unique(benchmark::State& state)
{
    measureReorder<InT>(
        state,
        [](InT* const data, const gp::USize count, InT* const) -> void
    {
        benchmark::DoNotOptimize(algorithm::unique(data, count));
    }
    );
}

/// @brief Baseline of `unique`.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state.
template <typename InT>
void standardUnique(benchmark::State& state)
{
    measureReorder<InT>(
        state,
        [](InT* const data, const gp::USize count, InT* const) -> void
    {
        benchmark::DoNotOptimize(std::unique(data, data + count));
    }
    );
}

/// @brief Runs `unique` on keys drawn among 16 values.
/// @param[in,out] registration Benchmark to configure.
void applyDuplicates(benchmark::Benchmark* const registration)
{
    registration->ArgNames({ "count", "pattern" })->UseRealTime()->Unit(benchmark::kMicrosecond);
    registration->Args({ 1 << 13, static_cast<gp::Int64>(KeyPattern::FewKeys) });
}

BENCHMARK(unique<gp::UInt8>)->Apply(applyDuplicates);
BENCHMARK(standardUnique<gp::UInt8>)->Apply(applyDuplicates);
BENCHMARK(unique<gp::UInt16>)->Apply(applyDuplicates);
BENCHMARK(standardUnique<gp::UInt16>)->Apply(applyDuplicates);
BENCHMARK(unique<gp::UInt32>)->Apply(applyDuplicates);
BENCHMARK(standardUnique<gp::UInt32>)->Apply(applyDuplicates);
BENCHMARK(unique<gp::UInt64>)->Apply(applyDuplicates);
BENCHMARK(standardUnique<gp::UInt64>)->Apply(applyDuplicates);

}   // namespace

}   // namespace gp::algorithm::benchmarks
