// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "MatrixBenchmarks.hpp"

namespace gp::math::benchmarks
{

namespace
{

/// @brief Inverts affine matrices, ignoring the projective row.
template <typename InMatrixType>
void inversedAffineThroughput(benchmark::State& state)
{
    measureUnary<InMatrixType, InMatrixType>(
        state,
        ScalarOf<InMatrixType>(0.5),
        ScalarOf<InMatrixType>(2),
        [](const InMatrixType& matrix) -> InMatrixType
    {
        return matrix.inversedAffine();
    }
    );
}

/// @brief Projects points to normalized device coordinates, perspective divide included.
template <typename InMatrixType>
void projectPointThroughput(benchmark::State& state)
{
    using VectorType = Vector3<ScalarOf<InMatrixType>>;
    measureTransform<VectorType>(
        state,
        InMatrixType::perspectiveReverseZLH(
            ScalarOf<InMatrixType>(1),
            ScalarOf<InMatrixType>(16) / ScalarOf<InMatrixType>(9),
            ScalarOf<InMatrixType>(0.1),
            ScalarOf<InMatrixType>(1000)
        ),
        [](const InMatrixType& matrix, const VectorType& point) -> VectorType
    {
        return matrix.projectPoint(point);
    }
    );
}

}   // namespace

BENCHMARK(multiplyThroughput<Matrix4x4F>)->Apply(applyWorkingSets);
BENCHMARK(multiplyThroughput<Matrix4x4D>)->Apply(applyWorkingSets);
BENCHMARK(multiplyLatency<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(multiplyLatency<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(trsThroughput<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(trsThroughput<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(inversedThroughput<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(inversedThroughput<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(inversedLatency<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(inversedLatency<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(tryInverseThroughput<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(tryInverseThroughput<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(inversedAffineThroughput<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(inversedAffineThroughput<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(inversedRigidThroughput<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(inversedRigidThroughput<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(transposedThroughput<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(transposedThroughput<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(determinantThroughput<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(determinantThroughput<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(transformPointThroughput<Matrix4x4F>)->Apply(applyWorkingSets);
BENCHMARK(transformPointThroughput<Matrix4x4D>)->Apply(applyWorkingSets);
BENCHMARK(transformPointLatency<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(transformPointLatency<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(transformDirectionThroughput<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(transformDirectionThroughput<Matrix4x4D>)->Apply(applyL1Batch);
BENCHMARK(projectPointThroughput<Matrix4x4F>)->Apply(applyL1Batch);
BENCHMARK(projectPointThroughput<Matrix4x4D>)->Apply(applyL1Batch);

}   // namespace gp::math::benchmarks
