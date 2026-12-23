// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "algorithms/BinarySearch.hpp"
#include "AlgorithmBenchmarks.hpp"
#include "CoreMinimal.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

namespace
{

/// @brief Number of distinct queries: enough to keep the branch predictor from memorizing them.
constexpr gp::USize kQueryCount = 1u << 16u;

/// @brief Measures independent lookups of random values.
/// @tparam InOperation Callable `(const gp::UInt32* data, gp::USize count, gp::UInt32 value) -> gp::USize`.
/// @param[in,out] state Benchmark state. Argument 0 is the number of sorted elements.
/// @param[in] operation Lookup to measure.
template <typename InOperation>
void measureLookup(benchmark::State& state, const InOperation& operation)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    const gp::Vector<gp::UInt32> items = makeKeys<gp::UInt32>(1u, count, KeyPattern::Ascending);
    gp::math::RandomStream random{ kSeed };
    gp::Vector<gp::UInt32> queries(kQueryCount);
    for (gp::UInt32& query: queries)
    {
        query = random.nextBoundedUInt32(static_cast<gp::UInt32>(count));
    }

    const gp::UInt32* data = items.data();
    for (auto _: state)
    {
        benchmark::DoNotOptimize(data);
        gp::USize checksum = 0u;
        for (const gp::UInt32 query: queries)
        {
            checksum += operation(data, count, query);
        }
        benchmark::DoNotOptimize(checksum);
    }
    const gp::Int64 lookups = state.iterations() * static_cast<gp::Int64>(kQueryCount);
    state.SetItemsProcessed(lookups);
    state.counters["time_per_lookup"] = benchmark::Counter(
        static_cast<gp::Float64>(lookups), benchmark::Counter::kIsRate | benchmark::Counter::kInvert
    );
}

/// @brief Looks up random values in a sorted array.
/// @param[in,out] state Benchmark state.
void lowerBound(benchmark::State& state)
{
    measureLookup(
        state,
        [](const gp::UInt32* const data, const gp::USize count, const gp::UInt32 value) -> gp::USize
    {
        return algorithm::lowerBound(data, count, value, KeyLess{});
    }
    );
}

/// @brief Baseline of `lowerBound`.
/// @param[in,out] state Benchmark state.
void standardLowerBound(benchmark::State& state)
{
    measureLookup(
        state,
        [](const gp::UInt32* const data, const gp::USize count, const gp::UInt32 value) -> gp::USize
    {
        return static_cast<gp::USize>(std::lower_bound(data, data + count, value, KeyLess{}) - data);
    }
    );
}

/// @brief Runs a lookup on arrays from one cache line to 16 MiB.
/// @param[in,out] registration Benchmark to configure.
void applyLookupSizes(benchmark::Benchmark* const registration)
{
    registration->ArgName("count")->UseRealTime()->Unit(benchmark::kMicrosecond);
    registration->Arg(16)->Arg(1 << 10)->Arg(1 << 16)->Arg(1 << 22);
}

BENCHMARK(lowerBound)->Apply(applyLookupSizes);
BENCHMARK(standardLowerBound)->Apply(applyLookupSizes);

}   // namespace

}   // namespace gp::algorithm::benchmarks
