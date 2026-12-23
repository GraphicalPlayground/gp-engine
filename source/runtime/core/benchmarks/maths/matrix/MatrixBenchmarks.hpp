// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#pragma once

// Two costs exist for one operation, and they answer different questions:
//   - Throughput: independent operations streamed over arrays, as when updating world matrices. The CPU overlaps them.
//   - Latency: each operation consumes the previous result, as when walking a bone chain. The CPU cannot overlap them.
//
// Build and run (Windows shown; linux-benchmark and macos-benchmark also exist):
//   cmake --preset windows-benchmark
//   cmake --build --preset windows-benchmark --target gp_core_benchmarks
//   binaries/bin/Shipping/gp-core-benchmarks --benchmark_filter=multiply

#include "containers/arrays/Vector.hpp"   // IWYU pragma: keep
#include "maths/matrix/Matrix2x2.hpp"
#include "maths/matrix/Matrix3x3.hpp"
#include "maths/matrix/Matrix3x4.hpp"
#include "maths/matrix/Matrix4x4.hpp"
#include "maths/random/RandomStream.hpp"
#include <benchmark/benchmark.h>
#include <type_traits>
#include <utility>

namespace gp::math::benchmarks
{

/// @brief Batch whose inputs and outputs fit together in a 32 KiB L1 data cache, even for `Float64` multiplication.
inline constexpr gp::Int64 kL1Batch = 64;

/// @brief Fixed seed: every run and every machine measures the same inputs.
inline constexpr gp::UInt64 kSeed = 0x6D61747269783434ULL;

/// @brief Scalar type of a matrix type.
template <typename InMatrixType>
using ScalarOf = std::remove_cvref_t<decltype(std::declval<InMatrixType&>().m00)>;

/// @section Inputs

/// @brief Fills a 2D vector with a random position.
/// @param[in,out] random Random stream to draw from.
/// @param[out] outVector Receives the position.
template <typename InScalarType>
void fillRandom(RandomStream& random, Vector2<InScalarType>& outVector)
{
    outVector = random.nextPointInBox(
        Vector2<InScalarType>{ InScalarType(-10), InScalarType(-10) },
        Vector2<InScalarType>{ InScalarType(10), InScalarType(10) }
    );
}

/// @brief Fills a 3D vector with a random position in front of a camera looking down +Z.
/// @note The depth is always positive, so that projecting the position divides by a valid `w`.
/// @param[in,out] random Random stream to draw from.
/// @param[out] outVector Receives the position.
template <typename InScalarType>
void fillRandom(RandomStream& random, Vector3<InScalarType>& outVector)
{
    outVector = random.nextPointInBox(
        Vector3<InScalarType>{ InScalarType(-10), InScalarType(-10), InScalarType(1) },
        Vector3<InScalarType>{ InScalarType(10), InScalarType(10), InScalarType(100) }
    );
}

/// @brief Fills a 2x2 matrix with a random scale followed by a random rotation.
/// @param[in,out] random Random stream to draw from.
/// @param[out] outMatrix Receives the matrix.
/// @param[in] minScale Smallest scale per axis.
/// @param[in] maxScale Largest scale per axis.
template <typename InScalarType>
void fillRandom(
    RandomStream& random, Matrix2x2<InScalarType>& outMatrix, const InScalarType minScale, const InScalarType maxScale
)
{
    const Vector2<InScalarType> scale =
        random.nextPointInBox(Vector2<InScalarType>{ minScale, minScale }, Vector2<InScalarType>{ maxScale, maxScale });
    const InScalarType radians = random.nextRange(InScalarType(-3), InScalarType(3));
    outMatrix = Matrix2x2<InScalarType>::rotation(radians) * Matrix2x2<InScalarType>::scale(scale);
}

/// @brief Fills a 3x3 matrix with a random scale followed by a random rotation.
/// @copydetails fillRandom(RandomStream&, Matrix2x2<InScalarType>&, const InScalarType, const InScalarType)
template <typename InScalarType>
void fillRandom(
    RandomStream& random, Matrix3x3<InScalarType>& outMatrix, const InScalarType minScale, const InScalarType maxScale
)
{
    const Vector3<InScalarType> scale = random.nextPointInBox(
        Vector3<InScalarType>{ minScale, minScale, minScale }, Vector3<InScalarType>{ maxScale, maxScale, maxScale }
    );
    const Vector3<InScalarType> axis = random.nextUnitSphere<InScalarType>();
    const InScalarType radians = random.nextRange(InScalarType(-3), InScalarType(3));
    outMatrix = Matrix3x3<InScalarType>::rotationAxis(axis, radians) * Matrix3x3<InScalarType>::scale(scale);
}

/// @brief Fills a 3x4 or 4x4 matrix with a random scale, rotation, and translation.
/// @copydetails fillRandom(RandomStream&, Matrix2x2<InScalarType>&, const InScalarType, const InScalarType)
template <typename InMatrixType>
requires requires(const InMatrixType& matrix) { matrix.getTranslation(); } void fillRandom(
    RandomStream& random,
    InMatrixType& outMatrix,
    const ScalarOf<InMatrixType> minScale,
    const ScalarOf<InMatrixType> maxScale
)
{
    Matrix3x3<ScalarOf<InMatrixType>> linear;
    fillRandom(random, linear, minScale, maxScale);
    Vector3<ScalarOf<InMatrixType>> translation;
    fillRandom(random, translation);
    outMatrix = InMatrixType{ linear, translation };
}

/// @brief Creates random matrices.
/// @tparam InMatrixType Matrix type.
/// @param[in] count Number of matrices.
/// @param[in] minScale Smallest scale per axis. Pass 1 for both bounds to get rigid matrices.
/// @param[in] maxScale Largest scale per axis.
/// @param[in] streamId Random stream, to give two operands different values.
/// @return The matrices, invertible as long as @p minScale is positive.
template <typename InMatrixType>
[[nodiscard]] gp::Vector<InMatrixType> makeMatrices(
    const gp::USize count,
    const ScalarOf<InMatrixType> minScale,
    const ScalarOf<InMatrixType> maxScale,
    const gp::UInt64 streamId = 0
)
{
    RandomStream random{ kSeed, streamId };
    gp::Vector<InMatrixType> matrices(count);
    for (InMatrixType& matrix: matrices)
    {
        fillRandom(random, matrix, minScale, maxScale);
    }
    return matrices;
}

/// @brief Creates random vectors.
/// @tparam InVectorType Vector type.
/// @param[in] count Number of vectors.
/// @return The vectors.
template <typename InVectorType>
[[nodiscard]] gp::Vector<InVectorType> makeVectors(const gp::USize count)
{
    RandomStream random{ kSeed };
    gp::Vector<InVectorType> vectors(count);
    for (InVectorType& vector: vectors)
    {
        fillRandom(random, vector);
    }
    return vectors;
}

/// @section Harness

/// @brief Reports the cost of one operation, whatever the batch size.
/// @param[in,out] state Benchmark state, after its measurement loop.
/// @param[in] operationsPerIteration Operations executed by one iteration of the measurement loop.
inline void reportPerOperation(benchmark::State& state, const gp::Int64 operationsPerIteration)
{
    const gp::Int64 operations = state.iterations() * operationsPerIteration;
    state.SetItemsProcessed(operations);
    state.counters["time_per_op"] = benchmark::Counter(
        static_cast<gp::Float64>(operations), benchmark::Counter::kIsRate | benchmark::Counter::kInvert
    );
}

/// @brief Measures independent operations that each write one element of an output array.
/// @tparam InResultType Element type of the output array.
/// @tparam InOperation Callable returning the result for an element index.
/// @param[in,out] state Benchmark state. Argument 0 is the number of elements.
/// @param[in] operation Operation to measure.
template <typename InResultType, typename InOperation>
void measureThroughput(benchmark::State& state, const InOperation& operation)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    gp::Vector<InResultType> results(count);
    InResultType* output = results.data();
    benchmark::DoNotOptimize(output);

    // `auto` is the loop form Google Benchmark requires: its value type is an implementation detail.
    for (auto _: state)
    {
        for (gp::USize index = 0; index < count; ++index)
        {
            output[index] = operation(index);
        }
        benchmark::ClobberMemory();
    }
    reportPerOperation(state, state.range(0));
}

/// @brief Measures operations that each depend on the previous result.
/// @details The chain restarts from @p initial at every iteration, so rounding errors cannot accumulate into
///          infinities or denormals, which would change the cost.
/// @tparam InValueType Type carried along the chain.
/// @tparam InOperation Callable returning the next value from the previous value and the link index.
/// @param[in,out] state Benchmark state. Argument 0 is the number of links.
/// @param[in] initial First value of the chain.
/// @param[in] operation Operation to measure.
template <typename InValueType, typename InOperation>
void measureLatency(benchmark::State& state, const InValueType& initial, const InOperation& operation)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    for (auto _: state)
    {
        InValueType value = initial;
        for (gp::USize index = 0; index < count; ++index)
        {
            value = operation(value, index);
        }
        benchmark::DoNotOptimize(value);
    }
    reportPerOperation(state, state.range(0));
}

/// @brief Measures a unary matrix operation in throughput.
/// @tparam InResultType Result type of the operation.
/// @tparam InMatrixType Matrix type.
/// @tparam InOperation Callable returning the result for a matrix.
/// @param[in,out] state Benchmark state. Argument 0 is the number of matrices.
/// @param[in] minScale Smallest scale of the input matrices.
/// @param[in] maxScale Largest scale of the input matrices.
/// @param[in] operation Operation to measure.
template <typename InResultType, typename InMatrixType, typename InOperation>
void measureUnary(
    benchmark::State& state,
    const ScalarOf<InMatrixType> minScale,
    const ScalarOf<InMatrixType> maxScale,
    const InOperation& operation
)
{
    const gp::Vector<InMatrixType> inputs =
        makeMatrices<InMatrixType>(static_cast<gp::USize>(state.range(0)), minScale, maxScale);
    const InMatrixType* const input = inputs.data();
    measureThroughput<InResultType>(
        state,
        [input, &operation](const gp::USize index) -> InResultType
    {
        return operation(input[index]);
    }
    );
}

/// @brief Measures one matrix applied to an array of vectors, in throughput.
/// @tparam InVectorType Vector type.
/// @tparam InMatrixType Matrix type.
/// @tparam InOperation Callable returning the transformed vector from a matrix and a vector.
/// @param[in,out] state Benchmark state. Argument 0 is the number of vectors.
/// @param[in] matrix Matrix applied to every vector.
/// @param[in] operation Operation to measure.
template <typename InVectorType, typename InMatrixType, typename InOperation>
void measureTransform(benchmark::State& state, InMatrixType matrix, const InOperation& operation)
{
    const gp::Vector<InVectorType> vectors = makeVectors<InVectorType>(static_cast<gp::USize>(state.range(0)));
    const InVectorType* const input = vectors.data();
    benchmark::DoNotOptimize(matrix);
    measureThroughput<InVectorType>(
        state,
        [input, &matrix, &operation](const gp::USize index) -> InVectorType
    {
        return operation(matrix, input[index]);
    }
    );
    state.SetBytesProcessed(state.items_processed() * static_cast<gp::Int64>(2 * sizeof(InVectorType)));
}

/// @section Operations shared by several matrix types

/// @brief Composes two arrays of matrices, as a world matrix update does.
template <typename InMatrixType>
void multiplyThroughput(benchmark::State& state)
{
    const gp::USize count = static_cast<gp::USize>(state.range(0));
    const gp::Vector<InMatrixType> parents =
        makeMatrices<InMatrixType>(count, ScalarOf<InMatrixType>(0.5), ScalarOf<InMatrixType>(2), 0);
    const gp::Vector<InMatrixType> locals =
        makeMatrices<InMatrixType>(count, ScalarOf<InMatrixType>(0.5), ScalarOf<InMatrixType>(2), 1);
    const InMatrixType* const parent = parents.data();
    const InMatrixType* const local = locals.data();
    measureThroughput<InMatrixType>(
        state,
        [parent, local](const gp::USize index) -> InMatrixType
    {
        return parent[index] * local[index];
    }
    );
    state.SetBytesProcessed(state.items_processed() * static_cast<gp::Int64>(3 * sizeof(InMatrixType)));
}

/// @brief Accumulates a chain of matrices, as a bone hierarchy does.
template <typename InMatrixType>
void multiplyLatency(benchmark::State& state)
{
    const gp::Vector<InMatrixType> locals = makeMatrices<InMatrixType>(
        static_cast<gp::USize>(state.range(0)), ScalarOf<InMatrixType>(1), ScalarOf<InMatrixType>(1)
    );
    const InMatrixType* const local = locals.data();
    measureLatency(
        state,
        locals[0],
        [local](const InMatrixType& parent, const gp::USize index) -> InMatrixType
    {
        return parent * local[index];
    }
    );
}

/// @brief Builds matrices from translation, axis-angle rotation, and scale.
template <typename InMatrixType>
void trsThroughput(benchmark::State& state)
{
    using VectorType = Vector3<ScalarOf<InMatrixType>>;
    const gp::Vector<VectorType> translations = makeVectors<VectorType>(static_cast<gp::USize>(state.range(0)));
    const VectorType* const translation = translations.data();
    VectorType axis{ ScalarOf<InMatrixType>(0.6), ScalarOf<InMatrixType>(0), ScalarOf<InMatrixType>(0.8) };
    benchmark::DoNotOptimize(axis);
    measureThroughput<InMatrixType>(
        state,
        [translation, &axis](const gp::USize index) -> InMatrixType
    {
        const VectorType& value = translation[index];
        return InMatrixType::trs(value, axis, value.x, value);
    }
    );
}

/// @brief Inverts matrices, returning a fallback for singular ones.
template <typename InMatrixType>
void inversedThroughput(benchmark::State& state)
{
    measureUnary<InMatrixType, InMatrixType>(
        state,
        ScalarOf<InMatrixType>(0.5),
        ScalarOf<InMatrixType>(2),
        [](const InMatrixType& matrix) -> InMatrixType
    {
        return matrix.inversed();
    }
    );
}

/// @brief Inverts the previous inverse, so that each inversion waits for the one before.
template <typename InMatrixType>
void inversedLatency(benchmark::State& state)
{
    const gp::Vector<InMatrixType> inputs =
        makeMatrices<InMatrixType>(1, ScalarOf<InMatrixType>(0.5), ScalarOf<InMatrixType>(2));
    measureLatency(
        state,
        inputs[0],
        [](const InMatrixType& matrix, const gp::USize) -> InMatrixType
    {
        return matrix.inversed();
    }
    );
}

/// @brief Inverts matrices through the variant that reports singular inputs.
template <typename InMatrixType>
void tryInverseThroughput(benchmark::State& state)
{
    bool allInvertible = true;
    measureUnary<InMatrixType, InMatrixType>(
        state,
        ScalarOf<InMatrixType>(0.5),
        ScalarOf<InMatrixType>(2),
        [&allInvertible](const InMatrixType& matrix) -> InMatrixType
    {
        InMatrixType inverse;
        allInvertible &= matrix.tryInverse(inverse);
        return inverse;
    }
    );
    if (!allInvertible)
    {
        state.SkipWithError("A singular input took the early exit, so the timing is not that of an inversion.");
    }
}

/// @brief Inverts rotation-translation matrices, as a camera does to get its view matrix.
template <typename InMatrixType>
void inversedRigidThroughput(benchmark::State& state)
{
    measureUnary<InMatrixType, InMatrixType>(
        state,
        ScalarOf<InMatrixType>(1),
        ScalarOf<InMatrixType>(1),
        [](const InMatrixType& matrix) -> InMatrixType
    {
        return matrix.inversedRigid();
    }
    );
}

/// @brief Transposes matrices.
template <typename InMatrixType>
void transposedThroughput(benchmark::State& state)
{
    measureUnary<InMatrixType, InMatrixType>(
        state,
        ScalarOf<InMatrixType>(0.5),
        ScalarOf<InMatrixType>(2),
        [](const InMatrixType& matrix) -> InMatrixType
    {
        return matrix.transposed();
    }
    );
}

/// @brief Computes determinants.
template <typename InMatrixType>
void determinantThroughput(benchmark::State& state)
{
    measureUnary<ScalarOf<InMatrixType>, InMatrixType>(
        state,
        ScalarOf<InMatrixType>(0.5),
        ScalarOf<InMatrixType>(2),
        [](const InMatrixType& matrix) -> ScalarOf<InMatrixType>
    {
        return matrix.determinant();
    }
    );
}

/// @brief Transforms vectors with one linear matrix.
template <typename InMatrixType>
void transformVectorThroughput(benchmark::State& state)
{
    using VectorType = std::remove_cvref_t<decltype(std::declval<InMatrixType&>().getRow(0))>;
    RandomStream random{ kSeed };
    InMatrixType matrix;
    fillRandom(random, matrix, ScalarOf<InMatrixType>(0.5), ScalarOf<InMatrixType>(2));
    measureTransform<VectorType>(
        state,
        matrix,
        [](const InMatrixType& transform, const VectorType& vector) -> VectorType
    {
        return transform.transformVector(vector);
    }
    );
}

/// @brief Moves one vector through a chain of matrices.
template <typename InMatrixType>
void transformVectorLatency(benchmark::State& state)
{
    using VectorType = std::remove_cvref_t<decltype(std::declval<InMatrixType&>().getRow(0))>;
    const gp::Vector<InMatrixType> transforms = makeMatrices<InMatrixType>(
        static_cast<gp::USize>(state.range(0)), ScalarOf<InMatrixType>(1), ScalarOf<InMatrixType>(1)
    );
    const InMatrixType* const transform = transforms.data();
    measureLatency(
        state,
        makeVectors<VectorType>(1)[0],
        [transform](const VectorType& vector, const gp::USize index) -> VectorType
    {
        return transform[index].transformVector(vector);
    }
    );
}

/// @brief Transforms points with one affine matrix, as CPU skinning or bounds updates do.
template <typename InMatrixType>
void transformPointThroughput(benchmark::State& state)
{
    using VectorType = Vector3<ScalarOf<InMatrixType>>;
    RandomStream random{ kSeed };
    InMatrixType matrix;
    fillRandom(random, matrix, ScalarOf<InMatrixType>(0.5), ScalarOf<InMatrixType>(2));
    measureTransform<VectorType>(
        state,
        matrix,
        [](const InMatrixType& transform, const VectorType& vector) -> VectorType
    {
        return transform.transformPoint(vector);
    }
    );
}

/// @brief Moves one vector through a chain of matrices.
template <typename InMatrixType>
void transformPointLatency(benchmark::State& state)
{
    using VectorType = Vector3<ScalarOf<InMatrixType>>;
    const gp::Vector<InMatrixType> transforms = makeMatrices<InMatrixType>(
        static_cast<gp::USize>(state.range(0)), ScalarOf<InMatrixType>(1), ScalarOf<InMatrixType>(1)
    );
    const InMatrixType* const transform = transforms.data();
    measureLatency(
        state,
        makeVectors<VectorType>(1)[0],
        [transform](const VectorType& vector, const gp::USize index) -> VectorType
    {
        return transform[index].transformPoint(vector);
    }
    );
}

/// @brief Transforms directions with one affine matrix.
template <typename InMatrixType>
void transformDirectionThroughput(benchmark::State& state)
{
    using VectorType = Vector3<ScalarOf<InMatrixType>>;
    RandomStream random{ kSeed };
    InMatrixType matrix;
    fillRandom(random, matrix, ScalarOf<InMatrixType>(0.5), ScalarOf<InMatrixType>(2));
    measureTransform<VectorType>(
        state,
        matrix,
        [](const InMatrixType& transform, const VectorType& vector) -> VectorType
    {
        return transform.transformDirection(vector);
    }
    );
}

/// @section Registration

/// @brief Runs a benchmark on one batch that stays in the L1 cache.
/// @note Wall-clock time is used because Windows updates CPU time only every 15.6 ms, which would round the results.
/// @param[in,out] registration Benchmark to configure.
inline void applyL1Batch(benchmark::Benchmark* const registration)
{
    registration->Arg(kL1Batch)->UseRealTime();
}

/// @brief Runs a benchmark on batches from the L1 cache up to several megabytes, past the L2 cache.
/// @note Uses wall-clock time for the same reason as `applyL1Batch()`.
/// @param[in,out] registration Benchmark to configure.
inline void applyWorkingSets(benchmark::Benchmark* const registration)
{
    registration->RangeMultiplier(8)->Range(kL1Batch, kL1Batch << 12)->UseRealTime();
}

}   // namespace gp::math::benchmarks
