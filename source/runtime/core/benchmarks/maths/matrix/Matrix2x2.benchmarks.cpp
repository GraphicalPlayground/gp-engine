// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground.com/legal
// mailto:support AT graphical-playground DOT com

#include "MatrixBenchmarks.hpp"

namespace gp::math::benchmarks
{

BENCHMARK(multiplyThroughput<Matrix2x2F>)->Apply(applyWorkingSets);
BENCHMARK(multiplyThroughput<Matrix2x2D>)->Apply(applyWorkingSets);
BENCHMARK(multiplyLatency<Matrix2x2F>)->Apply(applyL1Batch);
BENCHMARK(multiplyLatency<Matrix2x2D>)->Apply(applyL1Batch);
BENCHMARK(inversedThroughput<Matrix2x2F>)->Apply(applyL1Batch);
BENCHMARK(inversedThroughput<Matrix2x2D>)->Apply(applyL1Batch);
BENCHMARK(inversedLatency<Matrix2x2F>)->Apply(applyL1Batch);
BENCHMARK(inversedLatency<Matrix2x2D>)->Apply(applyL1Batch);
BENCHMARK(tryInverseThroughput<Matrix2x2F>)->Apply(applyL1Batch);
BENCHMARK(tryInverseThroughput<Matrix2x2D>)->Apply(applyL1Batch);
BENCHMARK(transposedThroughput<Matrix2x2F>)->Apply(applyL1Batch);
BENCHMARK(transposedThroughput<Matrix2x2D>)->Apply(applyL1Batch);
BENCHMARK(determinantThroughput<Matrix2x2F>)->Apply(applyL1Batch);
BENCHMARK(determinantThroughput<Matrix2x2D>)->Apply(applyL1Batch);
BENCHMARK(transformVectorThroughput<Matrix2x2F>)->Apply(applyWorkingSets);
BENCHMARK(transformVectorThroughput<Matrix2x2D>)->Apply(applyWorkingSets);
BENCHMARK(transformVectorLatency<Matrix2x2F>)->Apply(applyL1Batch);
BENCHMARK(transformVectorLatency<Matrix2x2D>)->Apply(applyL1Batch);

}   // namespace gp::math::benchmarks
