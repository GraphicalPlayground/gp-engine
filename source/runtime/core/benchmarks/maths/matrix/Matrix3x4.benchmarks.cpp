// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "MatrixBenchmarks.hpp"

namespace gp::math::benchmarks
{

BENCHMARK(multiplyThroughput<Matrix3x4F>)->Apply(applyWorkingSets);
BENCHMARK(multiplyThroughput<Matrix3x4D>)->Apply(applyWorkingSets);
BENCHMARK(multiplyLatency<Matrix3x4F>)->Apply(applyL1Batch);
BENCHMARK(multiplyLatency<Matrix3x4D>)->Apply(applyL1Batch);
BENCHMARK(trsThroughput<Matrix3x4F>)->Apply(applyL1Batch);
BENCHMARK(trsThroughput<Matrix3x4D>)->Apply(applyL1Batch);
BENCHMARK(inversedThroughput<Matrix3x4F>)->Apply(applyL1Batch);
BENCHMARK(inversedThroughput<Matrix3x4D>)->Apply(applyL1Batch);
BENCHMARK(inversedLatency<Matrix3x4F>)->Apply(applyL1Batch);
BENCHMARK(inversedLatency<Matrix3x4D>)->Apply(applyL1Batch);
BENCHMARK(tryInverseThroughput<Matrix3x4F>)->Apply(applyL1Batch);
BENCHMARK(tryInverseThroughput<Matrix3x4D>)->Apply(applyL1Batch);
BENCHMARK(inversedRigidThroughput<Matrix3x4F>)->Apply(applyL1Batch);
BENCHMARK(inversedRigidThroughput<Matrix3x4D>)->Apply(applyL1Batch);
BENCHMARK(determinantThroughput<Matrix3x4F>)->Apply(applyL1Batch);
BENCHMARK(determinantThroughput<Matrix3x4D>)->Apply(applyL1Batch);
BENCHMARK(transformPointThroughput<Matrix3x4F>)->Apply(applyWorkingSets);
BENCHMARK(transformPointThroughput<Matrix3x4D>)->Apply(applyWorkingSets);
BENCHMARK(transformPointLatency<Matrix3x4F>)->Apply(applyL1Batch);
BENCHMARK(transformPointLatency<Matrix3x4D>)->Apply(applyL1Batch);
BENCHMARK(transformDirectionThroughput<Matrix3x4F>)->Apply(applyL1Batch);
BENCHMARK(transformDirectionThroughput<Matrix3x4D>)->Apply(applyL1Batch);

}   // namespace gp::math::benchmarks
