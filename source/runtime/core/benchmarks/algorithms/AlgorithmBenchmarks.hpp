// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

// Every algorithm is measured next to the standard library function it replaces (`Standard...`). Compare the two on the
// same machine: absolute times change with the CPU, the ratio is what a regression moves. The banned `std` algorithms
// are used here for that purpose only.
//
// Build and run (Windows shown; linux-benchmark and macos-benchmark also exist):
//   cmake --preset windows-benchmark
//   cmake --build --preset windows-benchmark --target gp_core_benchmarks
//   binaries/bin/Shipping/gp-core-benchmarks --benchmark_filter=[sS]ort

#include "containers/arrays/Vector.hpp"
#include "CoreMinimal.hpp"
#include "maths/random/RandomStream.hpp"
#include "memory/Memory.hpp"
#include <benchmark/benchmark.h>

namespace gp::algorithm::benchmarks
{

/// @brief Fixed seed: every run and every machine measures the same inputs.
inline constexpr gp::UInt64 kSeed = 0x616C676F72697468ULL;

/// @brief Number of elements sorted by one iteration, split into independent arrays.
/// @details Sorting one small array again and again lets the branch predictor memorize it, which hides the cost of
///          mispredictions. A real frame never sorts the same input twice, and neither does this many elements.
inline constexpr gp::Int64 kSortedElementCount = 1 << 17;

/// @brief Sort item of 16 bytes: a key and a handle, like a draw call.
struct KeyedItem
{
    gp::UInt64 key{ 0u };
    gp::UInt64 handle{ 0u };
};

/// @brief Item of one cache line, expensive to move.
struct WideItem
{
    gp::UInt64 key{ 0u };
    gp::UInt64 payload[7]{};
};

/// @brief Order of the keys before sorting.
enum class KeyPattern : gp::UInt8
{
    Random,
    Ascending,
    Descending,
    FewKeys
};

/// @brief Returns the sort key of a benchmark element.
/// @tparam InT Element type: an unsigned integer, or an item with a `key` member.
/// @param[in] item Element to read.
/// @return The unsigned integer key.
template <typename InT>
[[nodiscard]] constexpr auto keyOf(const InT& item) noexcept
{
    if constexpr (requires { item.key; })
    {
        return item.key;
    }
    else
    {
        return item;
    }
}

/// @brief Orders benchmark elements by key.
struct KeyLess
{
    /// @brief Checks whether `lhs` is ordered before `rhs`.
    /// @tparam InT Element type.
    /// @param[in] lhs Left operand.
    /// @param[in] rhs Right operand.
    /// @return True if the key of `lhs` is smaller.
    template <typename InT>
    [[nodiscard]] constexpr bool operator()(const InT& lhs, const InT& rhs) const noexcept
    {
        return keyOf(lhs) < keyOf(rhs);
    }
};

/// @brief Creates consecutive arrays of keys.
/// @tparam InT Element type.
/// @param[in] arrayCount Number of arrays.
/// @param[in] count Number of elements per array.
/// @param[in] pattern Order of the keys inside each array.
/// @return All the arrays, one after the other.
template <typename InT>
[[nodiscard]] gp::Vector<InT> makeKeys(const gp::USize arrayCount, const gp::USize count, const KeyPattern pattern)
{
    gp::math::RandomStream random{ kSeed };
    gp::Vector<InT> items(arrayCount * count);
    for (gp::USize i = 0u; i < items.size(); ++i)
    {
        const gp::USize index = i % count;
        gp::UInt64 key = 0u;
        switch (pattern)
        {
        case KeyPattern::Ascending:
            key = index;
            break;
        case KeyPattern::Descending:
            key = count - index;
            break;
        case KeyPattern::FewKeys:
            key = random.nextBoundedUInt32(16u);
            break;
        case KeyPattern::Random:
        default:
            key = random.nextUInt64();
            break;
        }

        if constexpr (requires { items[i].key; })
        {
            items[i].key = key;
        }
        else
        {
            items[i] = static_cast<InT>(key);
        }
    }
    return items;
}

/// @brief Reports the cost per element and the bandwidth, whatever the batch size.
/// @tparam InT Element type.
/// @param[in,out] state Benchmark state, after its measurement loop.
/// @param[in] elementsPerIteration Elements processed by one iteration of the measurement loop.
template <typename InT>
void reportPerElement(benchmark::State& state, const gp::Int64 elementsPerIteration)
{
    const gp::Int64 elements = state.iterations() * elementsPerIteration;
    state.SetItemsProcessed(elements);
    state.SetBytesProcessed(elements * static_cast<gp::Int64>(sizeof(InT)));
    state.counters["time_per_element"] = benchmark::Counter(
        static_cast<gp::Float64>(elements), benchmark::Counter::kIsRate | benchmark::Counter::kInvert
    );
}

/// @brief Measures a function that reads or overwrites a whole array and leaves it reusable.
/// @tparam InT Element type.
/// @tparam InOperation Callable `(InT* data, gp::USize count)`, returning a value that must not be optimized away.
/// @param[in,out] state Benchmark state. Argument 0 is the size of the array in bytes.
/// @param[in] operation Operation to measure.
template <typename InT, typename InOperation>
void measureScan(benchmark::State& state, const InOperation& operation)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0)) / sizeof(InT);
    gp::Vector<InT> items(count);
    InT* data = items.data();

    // `auto` is the loop form Google Benchmark requires: its value type is an implementation detail.
    for (auto _: state)
    {
        // Hiding the pointer keeps the compiler from specializing the algorithm for this array.
        benchmark::DoNotOptimize(data);
        benchmark::DoNotOptimize(operation(data, count));
        benchmark::ClobberMemory();
    }
    reportPerElement<InT>(state, static_cast<gp::Int64>(count));
}

/// @brief Measures a function that reorders arrays, on inputs restored before every iteration.
/// @tparam InT Element type.
/// @tparam InOperation Callable `(InT* data, gp::USize count, InT* scratch)`.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements per array, argument 1 a `KeyPattern`.
/// @param[in] operation Operation to measure. Its scratch holds `count` elements.
template <typename InT, typename InOperation>
void measureReorder(benchmark::State& state, const InOperation& operation)
{
    constexpr const char* kPatternNames[]{ "random", "ascending", "descending", "16 keys" };
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    const gp::USize arrayCount = static_cast<gp::USize>(kSortedElementCount) / count;
    const gp::Vector<InT> inputs = makeKeys<InT>(arrayCount, count, static_cast<KeyPattern>(state.range(1)));
    gp::Vector<InT> items(inputs.size());
    gp::Vector<InT> scratch(count);

    for (auto _: state)
    {
        // Pausing costs far less than one iteration, which sorts `kSortedElementCount` elements.
        state.PauseTiming();
        gp::memory::copyMemory(items.data(), inputs.data(), inputs.size() * sizeof(InT));
        state.ResumeTiming();

        for (gp::USize i = 0u; i < arrayCount; ++i)
        {
            operation(items.data() + i * count, count, scratch.data());
        }
        benchmark::ClobberMemory();
    }
    state.SetLabel(kPatternNames[state.range(1)]);
    reportPerElement<InT>(state, static_cast<gp::Int64>(inputs.size()));
}

/// @brief Runs a scan on a few cache lines (120 bytes leaves a partial register at the end), inside the L1 cache, and
/// past the L2 cache.
/// @note Uses wall-clock time: the CPU clock of some platforms is too coarse for these durations.
/// @param[in,out] registration Benchmark to configure.
inline void applyScanSizes(benchmark::Benchmark* const registration)
{
    registration->ArgName("bytes")->Arg(120)->Arg(256)->Arg(16 << 10)->Arg(4 << 20)->UseRealTime();
}

/// @brief Runs a sort on random keys from a handful of elements to a full array.
/// @param[in,out] registration Benchmark to configure.
inline void applySortSizes(benchmark::Benchmark* const registration)
{
    registration->ArgNames({ "count", "pattern" })->UseRealTime()->Unit(benchmark::kMicrosecond);
    for (const gp::Int64 count: { 8, 32, 128, 1024, 1 << 17 })
    {
        registration->Args({ count, static_cast<gp::Int64>(KeyPattern::Random) });
    }
}

/// @brief Runs a sort on the inputs where shortcuts matter: monotonic keys and many duplicates.
/// @param[in,out] registration Benchmark to configure.
inline void applySortPatterns(benchmark::Benchmark* const registration)
{
    registration->ArgNames({ "count", "pattern" })->UseRealTime()->Unit(benchmark::kMicrosecond);
    for (const KeyPattern pattern: { KeyPattern::Ascending, KeyPattern::Descending, KeyPattern::FewKeys })
    {
        registration->Args({ 1 << 13, static_cast<gp::Int64>(pattern) });
    }
}

}   // namespace gp::algorithm::benchmarks
