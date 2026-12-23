// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "MatrixBenchmarks.hpp"

namespace gp::math::benchmarks
{

namespace
{

/// @brief Computes cofactor matrices, which transform normals under non-uniform scale.
template <typename InMatrixType>
void cofactorThroughput(benchmark::State& state)
{
    measureUnary<InMatrixType, InMatrixType>(
        state,
        ScalarOf<InMatrixType>(0.5),
        ScalarOf<InMatrixType>(2),
        [](const InMatrixType& matrix) -> InMatrixType
    {
        return matrix.cofactor();
    }
    );
}

}   // namespace

BENCHMARK(multiplyThroughput<Matrix3x3F>)->Apply(applyWorkingSets);
BENCHMARK(multiplyThroughput<Matrix3x3D>)->Apply(applyWorkingSets);
BENCHMARK(multiplyLatency<Matrix3x3F>)->Apply(applyL1Batch);
BENCHMARK(multiplyLatency<Matrix3x3D>)->Apply(applyL1Batch);
BENCHMARK(inversedThroughput<Matrix3x3F>)->Apply(applyL1Batch);
BENCHMARK(inversedThroughput<Matrix3x3D>)->Apply(applyL1Batch);
BENCHMARK(inversedLatency<Matrix3x3F>)->Apply(applyL1Batch);
BENCHMARK(inversedLatency<Matrix3x3D>)->Apply(applyL1Batch);
BENCHMARK(tryInverseThroughput<Matrix3x3F>)->Apply(applyL1Batch);
BENCHMARK(tryInverseThroughput<Matrix3x3D>)->Apply(applyL1Batch);
BENCHMARK(transposedThroughput<Matrix3x3F>)->Apply(applyL1Batch);
BENCHMARK(transposedThroughput<Matrix3x3D>)->Apply(applyL1Batch);
BENCHMARK(determinantThroughput<Matrix3x3F>)->Apply(applyL1Batch);
BENCHMARK(determinantThroughput<Matrix3x3D>)->Apply(applyL1Batch);
BENCHMARK(cofactorThroughput<Matrix3x3F>)->Apply(applyL1Batch);
BENCHMARK(cofactorThroughput<Matrix3x3D>)->Apply(applyL1Batch);
BENCHMARK(transformVectorThroughput<Matrix3x3F>)->Apply(applyWorkingSets);
BENCHMARK(transformVectorThroughput<Matrix3x3D>)->Apply(applyWorkingSets);
BENCHMARK(transformVectorLatency<Matrix3x3F>)->Apply(applyL1Batch);
BENCHMARK(transformVectorLatency<Matrix3x3D>)->Apply(applyL1Batch);

}   // namespace gp::math::benchmarks
