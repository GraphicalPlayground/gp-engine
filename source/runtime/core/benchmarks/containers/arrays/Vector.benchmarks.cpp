// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Every operation is measured on three containers, because two things differ between `gp::Vector` and `std::vector`:
//   EngineVector       `gp::Vector` on the engine heap.
//   StandardVector     `std::vector` as shipped, on the C runtime heap.
//   StandardOnEngine   `std::vector` on the engine heap. Against `EngineVector`, it isolates the container itself;
//                      against `StandardVector`, it isolates the allocator.
// The banned `std::vector` is used here as a baseline only.
//
// Build: see AlgorithmBenchmarks.hpp. Run on an idle machine, pinned to one core, and compare medians:
//   gp-core-benchmarks "--benchmark_filter=^[a-zA-Z]+Vector(Unchecked)?<" --benchmark_repetitions=15
//                      --benchmark_enable_random_interleaving=true --benchmark_report_aggregates_only=true
//
// The loops over 4-byte elements take about one cycle per element, or two when the linker places them across a cache
// line. Before trusting a difference of up to 2x there, configure with
//   -DCMAKE_EXE_LINKER_FLAGS="/machine:x64 /mllvm:-align-loops=64"

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "../../algorithms/AlgorithmBenchmarks.hpp"
#include "concepts/Memory.hpp"
#include "CoreMinimal.hpp"
#include "maths/random/RandomStream.hpp"
#include "memory/allocators/HeapAllocator.hpp"
#include <benchmark/benchmark.h>
#include <type_traits>
#include <utility>
#include <vector>

namespace gp::container::benchmarks
{

namespace
{

/// @brief Number of insertions or removals applied to each vector by the mutation benchmarks.
constexpr gp::USize kMutationsPerVector = 64u;

/// @brief Number of elements spread over independent vectors by one iteration of the mutation benchmarks.
constexpr gp::USize kMutatedElementCount = 1u << 16;

/// @brief Number of elements per batch in the append benchmark, like the output of one job.
constexpr gp::USize kAppendBatchCount = 64u;

/// @brief Number of handles released, so that destroying a handle has an effect the compiler must keep.
gp::UInt64 g_releasedHandleCount = 0u;

/// @brief World matrix: a trivially copyable element of one cache line.
struct alignas(16) Transform
{
    gp::Float32 elements[16];
};

/// @brief Move-only owner of a resource, with a destructor that must run.
/// @tparam InIsRelocatable Whether the type opts in to bitwise relocation through `IsRelocatableTrait`.
template <bool InIsRelocatable>
class OwningHandle
{
public:
    /// @brief Takes ownership of a resource.
    /// @param[in] id Identifier of the resource. Zero means none.
    explicit OwningHandle(const gp::UInt64 id) noexcept
        : m_id(id)
    {}

    /// @brief Takes the resource of another handle.
    /// @param[in,out] other Handle left empty.
    OwningHandle(OwningHandle&& other) noexcept
        : m_id(std::exchange(other.m_id, 0u))
    {}

    /// @brief Swaps the resources of two handles.
    /// @param[in,out] other Handle receiving the resource of this one.
    /// @return Reference to `*this`.
    OwningHandle& operator=(OwningHandle&& other) noexcept
    {
        std::swap(m_id, other.m_id);
        return *this;
    }

    /// @brief Releases the owned resource, if any.
    ~OwningHandle() noexcept
    {
        if (m_id != 0u)
        {
            ++g_releasedHandleCount;
        }
    }

private:
    gp::UInt64 m_id;
};

using MovableHandle = OwningHandle<false>;
using RelocatableHandle = OwningHandle<true>;

}   // namespace

}   // namespace gp::container::benchmarks

/// @brief Declares `RelocatableHandle` movable by copying its bytes: its source is never destroyed afterwards.
template <>
struct gp::concepts::IsRelocatableTrait<gp::container::benchmarks::RelocatableHandle> : std::true_type
{};

namespace gp::container::benchmarks
{

namespace
{

/// @brief Lets `std::vector` allocate exactly like `gp::Vector` does.
/// @tparam InT Element type.
template <typename InT>
struct EngineHeapAdapter
{
    using value_type = InT;

    /// @brief Creates an adapter. The engine heap has no per-instance state.
    EngineHeapAdapter() noexcept = default;

    /// @brief Rebinds an adapter to another element type.
    /// @tparam InOtherT Element type of the source.
    template <typename InOtherT>
    explicit(false) EngineHeapAdapter(const EngineHeapAdapter<InOtherT>&) noexcept
    {}

    /// @brief Allocates uninitialized storage on the engine heap.
    /// @param[in] count Number of elements.
    /// @return Pointer to the storage.
    [[nodiscard]] InT* allocate(const gp::USize count) noexcept
    {
        return static_cast<InT*>(
            gp::memory::HeapAllocator{}.allocate(count * sizeof(InT), gp::Vector<InT>::kAllocAlignment)
        );
    }

    /// @brief Frees storage returned by `allocate`.
    /// @param[in] pointer Storage to free.
    /// @param[in] count Number of elements it was allocated for.
    void deallocate(InT* const pointer, const gp::USize count) noexcept
    {
        gp::memory::HeapAllocator{}.deallocate(pointer, count * sizeof(InT), gp::Vector<InT>::kAllocAlignment);
    }

    /// @brief Compares two adapters.
    /// @return Always true: any adapter can free the storage of any other.
    [[nodiscard]] bool operator==(const EngineHeapAdapter&) const noexcept
    {
        return true;
    }
};

template <typename InT>
using EngineVector = gp::Vector<InT>;
template <typename InT>
using StandardVector = std::vector<InT>;
template <typename InT>
using StandardOnEngine = std::vector<InT, EngineHeapAdapter<InT>>;

/// @brief Element type of a vector of either library.
/// @tparam InVector Vector type.
template <typename InVector>
using ElementOf = std::remove_cvref_t<decltype(std::declval<InVector&>()[0u])>;

/// @brief Creates the element stored at `index`.
/// @tparam InT Element type.
/// @param[in] index Position of the element.
/// @return The element.
template <typename InT>
[[nodiscard]] GP_FORCEINLINE InT makeElement(const gp::USize index) noexcept
{
    if constexpr (std::is_same_v<InT, Transform>)
    {
        return Transform{ { static_cast<gp::Float32>(index) } };
    }
    else
    {
        return InT(static_cast<gp::UInt32>(index + 1u));
    }
}

/// @brief Appends one element, with a capacity check.
/// @tparam InVector Vector type.
/// @param[in,out] vector Vector to modify.
/// @param[in] index Position of the new element.
template <typename InVector>
GP_FORCEINLINE void appendElement(InVector& vector, const gp::USize index)
{
    if constexpr (requires { vector.pushBack(makeElement<ElementOf<InVector>>(index)); })
    {
        vector.pushBack(makeElement<ElementOf<InVector>>(index));
    }
    else
    {
        vector.push_back(makeElement<ElementOf<InVector>>(index));
    }
}

/// @brief Appends a contiguous range.
/// @tparam InVector Vector type.
/// @param[in,out] vector Vector to modify.
/// @param[in] source First element to copy.
/// @param[in] count Number of elements to copy.
template <typename InVector>
GP_FORCEINLINE void appendRange(InVector& vector, const ElementOf<InVector>* const source, const gp::USize count)
{
    if constexpr (requires { vector.append(source, count); })
    {
        vector.append(source, count);
    }
    else
    {
        vector.insert(vector.end(), source, source + count);
    }
}

/// @brief Removes one element in constant time by moving the last one into its place.
/// @tparam InVector Vector type.
/// @param[in,out] vector Vector to modify.
/// @param[in] index Position of the element to remove.
template <typename InVector>
GP_FORCEINLINE void removeSwap(InVector& vector, const gp::USize index)
{
    if constexpr (requires { vector.removeAtSwap(index); })
    {
        vector.removeAtSwap(index);
    }
    else
    {
        if (index + 1u != vector.size())
        {
            vector[index] = std::move(vector.back());
        }
        vector.pop_back();
    }
}

/// @brief Fills a new vector without reserving, then destroys it. Dominated by the growth policy and by reallocation.
/// @details Also reports the number of allocations and the unused capacity, which do not depend on the machine.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector>
void growVector(benchmark::State& state)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    for (auto _: state)
    {
        InVector vector;
        for (gp::USize i = 0u; i < count; ++i)
        {
            appendElement(vector, i);
        }
        benchmark::DoNotOptimize(vector.data());
        benchmark::ClobberMemory();
    }

    InVector vector;
    gp::USize allocationCount = 0u;
    for (gp::USize i = 0u; i < count; ++i)
    {
        const gp::USize previousCapacity = vector.capacity();
        appendElement(vector, i);
        allocationCount += vector.capacity() != previousCapacity ? 1u : 0u;
    }
    state.counters["allocations"] = static_cast<gp::Float64>(allocationCount);
    state.counters["slack_percent"] =
        100.0 * static_cast<gp::Float64>(vector.capacity() - count) / static_cast<gp::Float64>(count);
    algorithm::benchmarks::reportPerElement<ElementOf<InVector>>(state, state.range(0));
}

/// @brief Refills a vector that kept its capacity, like a per-frame draw list.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector>
void refillVector(benchmark::State& state)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    InVector vector;
    vector.reserve(count);
    for (auto _: state)
    {
        vector.clear();
        for (gp::USize i = 0u; i < count; ++i)
        {
            appendElement(vector, i);
        }
        benchmark::DoNotOptimize(vector.data());
        benchmark::ClobberMemory();
    }
    algorithm::benchmarks::reportPerElement<ElementOf<InVector>>(state, state.range(0));
}

/// @brief Same work as `refillVector`, without the capacity checks. `std::vector` has no equivalent.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector>
void refillVectorUnchecked(benchmark::State& state)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    InVector vector;
    vector.reserve(count);
    for (auto _: state)
    {
        vector.clear();
        for (gp::USize i = 0u; i < count; ++i)
        {
            vector.emplaceBackUnchecked(makeElement<ElementOf<InVector>>(i));
        }
        benchmark::DoNotOptimize(vector.data());
        benchmark::ClobberMemory();
    }
    algorithm::benchmarks::reportPerElement<ElementOf<InVector>>(state, state.range(0));
}

/// @brief Resizes a vector that kept its capacity, then overwrites every element, like an upload staging buffer.
/// @tparam InVector Vector type.
/// @tparam InIsUninitialized Whether to skip the redundant initialization, which only `gp::Vector` can do.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector, bool InIsUninitialized = false>
void overwriteVector(benchmark::State& state)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    InVector vector;
    vector.reserve(count);
    for (auto _: state)
    {
        vector.clear();
        if constexpr (InIsUninitialized)
        {
            vector.resizeUninitialized(count);
        }
        else
        {
            vector.resize(count);
        }
        ElementOf<InVector>* data = vector.data();
        // The initialization must not be merged with the overwrite: real writers are not visible to the optimizer.
        benchmark::DoNotOptimize(data);
        for (gp::USize i = 0u; i < count; ++i)
        {
            data[i] = makeElement<ElementOf<InVector>>(i);
        }
        benchmark::ClobberMemory();
    }
    algorithm::benchmarks::reportPerElement<ElementOf<InVector>>(state, state.range(0));
}

/// @brief Merges small batches into a vector that kept its capacity, like gathering the results of jobs.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the total number of elements.
template <typename InVector>
void appendToVector(benchmark::State& state)
{
    const gp::USize batchCount = static_cast<gp::USize>(state.range(0)) / kAppendBatchCount;
    const gp::Vector<ElementOf<InVector>> batch(kAppendBatchCount);
    const ElementOf<InVector>* source = batch.data();
    InVector vector;
    vector.reserve(batchCount * kAppendBatchCount);
    for (auto _: state)
    {
        vector.clear();
        for (gp::USize i = 0u; i < batchCount; ++i)
        {
            benchmark::DoNotOptimize(source);
            appendRange(vector, source, kAppendBatchCount);
        }
        benchmark::DoNotOptimize(vector.data());
        benchmark::ClobberMemory();
    }
    algorithm::benchmarks::reportPerElement<ElementOf<InVector>>(state, state.range(0));
}

/// @brief Copies a vector over another that already has the capacity, like a simulation snapshot.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector>
void copyAssignVector(benchmark::State& state)
{
    const InVector source(static_cast<gp::USize>(state.range(0)));
    InVector destination(source);
    for (auto _: state)
    {
        benchmark::DoNotOptimize(source.data());
        destination = source;
        benchmark::DoNotOptimize(destination.data());
        benchmark::ClobberMemory();
    }
    algorithm::benchmarks::reportPerElement<ElementOf<InVector>>(state, state.range(0));
}

/// @brief Reads every element in order. All containers should tie: a difference reveals an accessor that blocks
/// vectorization.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector>
void iterateVector(benchmark::State& state)
{
    InVector vector(static_cast<gp::USize>(state.range(0)));
    for (auto _: state)
    {
        benchmark::DoNotOptimize(vector.data());
        benchmark::ClobberMemory();
        gp::UInt32 sum = 0u;
        for (const gp::UInt32 value: vector)
        {
            sum += value;
        }
        benchmark::DoNotOptimize(sum);
    }
    algorithm::benchmarks::reportPerElement<ElementOf<InVector>>(state, state.range(0));
}

/// @brief Reads elements in random order through `operator[]`, like resolving handles.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector>
void indexVector(benchmark::State& state)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    gp::math::RandomStream random{ algorithm::benchmarks::kSeed };
    InVector vector(count);
    InVector indices(count);
    for (gp::USize i = 0u; i < count; ++i)
    {
        indices[i] = random.nextBoundedUInt32(static_cast<gp::UInt32>(count));
    }
    for (auto _: state)
    {
        benchmark::DoNotOptimize(vector.data());
        benchmark::ClobberMemory();
        gp::UInt32 sum = 0u;
        for (gp::USize i = 0u; i < count; ++i)
        {
            sum += vector[indices[i]];
        }
        benchmark::DoNotOptimize(sum);
    }
    algorithm::benchmarks::reportPerElement<ElementOf<InVector>>(state, state.range(0));
}

/// @brief Creates, fills and destroys a short-lived vector, like a local list inside a system update.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector>
void createSmallVector(benchmark::State& state)
{
    gp::USize count = static_cast<gp::USize>(state.range(0));
    for (auto _: state)
    {
        benchmark::DoNotOptimize(count);
        InVector vector;
        vector.reserve(count);
        for (gp::USize i = 0u; i < count; ++i)
        {
            appendElement(vector, i);
        }
        benchmark::DoNotOptimize(vector.data());
        benchmark::ClobberMemory();
    }
}

/// @brief Measures an operation that changes the size of vectors, restored before every iteration.
/// @details Many vectors are modified per iteration, so that the cost of pausing the timer is negligible and the branch
///          predictor cannot learn a single input.
/// @tparam InVector Vector type.
/// @tparam InOperation Callable `(InVector& vector, const gp::UInt32* randoms)`.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements per vector.
/// @param[in] expectedCount Number of elements each vector must hold afterwards, or zero to skip the check.
/// @param[in] operationsPerVector Number of operations, to report the time of one.
/// @param[in] operation Operation to measure. It receives `kMutationsPerVector` random numbers.
template <typename InVector, typename InOperation>
void measureMutation(
    benchmark::State& state,
    const gp::USize expectedCount,
    const gp::USize operationsPerVector,
    const InOperation& operation
)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    const gp::USize vectorCount = kMutatedElementCount / count;
    gp::math::RandomStream random{ algorithm::benchmarks::kSeed };

    InVector pristine;
    for (gp::USize i = 0u; i < count; ++i)
    {
        appendElement(pristine, random.nextBoundedUInt32(1u << 20));
    }
    gp::Vector<gp::UInt32> randoms(vectorCount * kMutationsPerVector);
    for (gp::UInt32& value: randoms)
    {
        value = random.nextUInt32();
    }
    gp::Vector<InVector> vectors(vectorCount);
    for (InVector& vector: vectors)
    {
        vector.reserve(count + kMutationsPerVector);
    }

    for (auto _: state)
    {
        state.PauseTiming();
        for (InVector& vector: vectors)
        {
            vector = pristine;
        }
        benchmark::ClobberMemory();
        state.ResumeTiming();

        for (gp::USize i = 0u; i < vectorCount; ++i)
        {
            operation(vectors[i], randoms.data() + i * kMutationsPerVector);
        }
        benchmark::ClobberMemory();
    }

    if (expectedCount != 0u && vectors[0u].size() != expectedCount)
    {
        state.SkipWithError("The operation left an unexpected number of elements.");
        return;
    }
    algorithm::benchmarks::reportPerElement<ElementOf<InVector>>(
        state, static_cast<gp::Int64>(vectorCount * operationsPerVector)
    );
}

/// @brief Inserts at random positions, keeping the order. Reports the time per insertion.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector>
void insertVector(benchmark::State& state)
{
    measureMutation<InVector>(
        state,
        static_cast<gp::USize>(state.range(0)) + kMutationsPerVector,
        kMutationsPerVector,
        [](InVector& vector, const gp::UInt32* const randoms) -> void
    {
        for (gp::USize i = 0u; i < kMutationsPerVector; ++i)
        {
            vector.insert(vector.begin() + (randoms[i] % vector.size()), makeElement<ElementOf<InVector>>(i));
        }
    }
    );
}

/// @brief Erases at random positions, keeping the order. Reports the time per removal.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector>
void eraseVector(benchmark::State& state)
{
    measureMutation<InVector>(
        state,
        static_cast<gp::USize>(state.range(0)) - kMutationsPerVector,
        kMutationsPerVector,
        [](InVector& vector, const gp::UInt32* const randoms) -> void
    {
        for (gp::USize i = 0u; i < kMutationsPerVector; ++i)
        {
            vector.erase(vector.begin() + (randoms[i] % vector.size()));
        }
    }
    );
}

/// @brief Erases at random positions, filling the hole with the last element. Reports the time per removal.
/// @tparam InVector Vector type.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector>
void eraseSwapVector(benchmark::State& state)
{
    measureMutation<InVector>(
        state,
        static_cast<gp::USize>(state.range(0)) - kMutationsPerVector,
        kMutationsPerVector,
        [](InVector& vector, const gp::UInt32* const randoms) -> void
    {
        for (gp::USize i = 0u; i < kMutationsPerVector; ++i)
        {
            removeSwap(vector, randoms[i] % vector.size());
        }
    }
    );
}

/// @brief Removes a random quarter of the elements, like culling dead particles. Reports the time per element tested.
/// @tparam InVector Vector type.
/// @tparam InIsUnordered Whether the order may change, which only `gp::Vector` offers.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
template <typename InVector, bool InIsUnordered = false>
void removeIfVector(benchmark::State& state)
{
    measureMutation<InVector>(
        state,
        0u,
        static_cast<gp::USize>(state.range(0)),
        [](InVector& vector, const gp::UInt32* const) -> void
    {
        const auto isDead = [](const gp::UInt32 value) -> bool
        {
            return (value & 3u) == 0u;
        };
        if constexpr (InIsUnordered)
        {
            vector.removeAllIfSwap(isDead);
        }
        else if constexpr (requires { vector.removeAllIf(isDead); })
        {
            vector.removeAllIf(isDead);
        }
        else
        {
            std::erase_if(vector, isDead);
        }
    }
    );
}

/// @brief Runs a small list, a typical frame list, and one larger than the L2 cache for 64-byte elements.
/// @param[in,out] registration Benchmark to configure.
void applyCounts(benchmark::Benchmark* const registration)
{
    registration->ArgName("count")->Arg(16)->Arg(1 << 10)->Arg(1 << 16)->UseRealTime();
}

/// @brief Runs an in-cache array and one of 4 MiB of 32-bit elements.
/// @param[in,out] registration Benchmark to configure.
void applyReadCounts(benchmark::Benchmark* const registration)
{
    registration->ArgName("count")->Arg(1 << 10)->Arg(1 << 20)->UseRealTime();
}

/// @brief Runs short vectors that fit the inline capacity used below.
/// @param[in,out] registration Benchmark to configure.
void applySmallCounts(benchmark::Benchmark* const registration)
{
    registration->ArgName("count")->Arg(2)->Arg(8)->UseRealTime();
}

/// @brief Runs vectors that hold more elements than are removed.
/// @param[in,out] registration Benchmark to configure.
void applyMutationCounts(benchmark::Benchmark* const registration)
{
    registration->ArgName("count")->Arg(256)->Arg(1 << 13)->UseRealTime();
}

/// @brief Registers a benchmark for the three containers, next to each other in the report.
#define GP_BENCHMARK_VECTORS(function, elementType, configure)          \
    BENCHMARK(function<EngineVector<elementType>>)->Apply(configure);   \
    BENCHMARK(function<StandardVector<elementType>>)->Apply(configure); \
    BENCHMARK(function<StandardOnEngine<elementType>>)->Apply(configure)

GP_BENCHMARK_VECTORS(growVector, gp::UInt32, applyCounts);
GP_BENCHMARK_VECTORS(growVector, Transform, applyCounts);
GP_BENCHMARK_VECTORS(growVector, MovableHandle, applyCounts);
GP_BENCHMARK_VECTORS(growVector, RelocatableHandle, applyCounts);

GP_BENCHMARK_VECTORS(refillVector, gp::UInt32, applyCounts);
BENCHMARK(refillVectorUnchecked<EngineVector<gp::UInt32>>)->Apply(applyCounts);
GP_BENCHMARK_VECTORS(refillVector, Transform, applyCounts);
BENCHMARK(refillVectorUnchecked<EngineVector<Transform>>)->Apply(applyCounts);

GP_BENCHMARK_VECTORS(overwriteVector, Transform, applyCounts);
BENCHMARK(overwriteVector<EngineVector<Transform>, true>)->Apply(applyCounts);

GP_BENCHMARK_VECTORS(appendToVector, gp::UInt32, applyReadCounts);
GP_BENCHMARK_VECTORS(copyAssignVector, gp::UInt32, applyCounts);
GP_BENCHMARK_VECTORS(iterateVector, gp::UInt32, applyReadCounts);
GP_BENCHMARK_VECTORS(indexVector, gp::UInt32, applyReadCounts);

GP_BENCHMARK_VECTORS(createSmallVector, gp::UInt32, applySmallCounts);
BENCHMARK(createSmallVector<gp::InlineVector<gp::UInt32, 8u>>)->Apply(applySmallCounts);

GP_BENCHMARK_VECTORS(insertVector, gp::UInt32, applyMutationCounts);
GP_BENCHMARK_VECTORS(eraseVector, gp::UInt32, applyMutationCounts);
GP_BENCHMARK_VECTORS(eraseSwapVector, gp::UInt32, applyMutationCounts);
GP_BENCHMARK_VECTORS(eraseSwapVector, Transform, applyMutationCounts);
GP_BENCHMARK_VECTORS(removeIfVector, gp::UInt32, applyMutationCounts);
BENCHMARK(removeIfVector<EngineVector<gp::UInt32>, true>)->Apply(applyMutationCounts);

#undef GP_BENCHMARK_VECTORS

}   // namespace

}   // namespace gp::container::benchmarks
