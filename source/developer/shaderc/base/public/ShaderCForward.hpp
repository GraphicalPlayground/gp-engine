// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"

namespace gp::shaderc
{

// Enums
enum class ShaderTargetFormat : gp::UInt8;
enum class ShaderModel : gp::UInt8;
enum class ShaderOptimizationLevel : gp::UInt8;
enum class ShaderMatrixPacking : gp::UInt8;
enum class ShaderCompileFlags : gp::UInt32;
enum class ShaderDiagnosticSeverity : gp::UInt8;
enum class ShaderPermutationDimensionKind : gp::UInt8;

// Core Value Types & Containers
struct ShaderMacroDefinition;
class ShaderMacroSet;
struct ShaderDiagnostic;
class ShaderDiagnosticList;
class ShaderCacheKey;
class ShaderCacheKeyBuilder;
struct ShaderSourceDependency;
struct ShaderCompileStats;

// Compilation Descriptors
struct ShaderCompileRequest;
struct ShaderCompileResult;

// Permutation System
class ShaderPermutationDimension;
class ShaderPermutationSpace;

// Interfaces & Registries
struct ShaderIncludeFile;
class IShaderIncludeResolver;
class FileSystemIncludeResolver;
class ShaderDependencyGraph;
struct ShaderCacheConfig;
struct ShaderCacheStats;
struct ShaderCacheEntry;
class ShaderCache;
class IShaderFormat;
class ShaderFormatRegistry;

}   // namespace gp::shaderc
