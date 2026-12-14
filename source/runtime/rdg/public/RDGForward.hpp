// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/ContainerForward.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"

namespace gp::rdg
{

/// @section RDG Enum Forward Declarations

enum class RDGPassFlags : gp::UInt32;
enum class RDGResourceLifetime : gp::UInt8;
enum class RDGResourceKind : gp::UInt16;
enum class RDGEdgeFlags : gp::UInt16;
enum class RDGCompileStatus : gp::UInt8;

/// @section RDG Frame-Local Handle Forward Declarations

template <typename InTag>
struct RDGHandle;

struct TextureTag;
struct BufferTag;
struct SRVTag;
struct UAVTag;
struct PassTag;
struct AccelStructTag;

using RDGTextureHandle = RDGHandle<TextureTag>;
using RDGBufferHandle = RDGHandle<BufferTag>;
using RDGSRVHandle = RDGHandle<SRVTag>;
using RDGUAVHandle = RDGHandle<UAVTag>;
using RDGPassHandle = RDGHandle<PassTag>;
using RDGAccelStructHandle = RDGHandle<AccelStructTag>;

/// @section RDG Persistent Generational Handle Forward Declarations

struct PooledTextureTag;
struct PooledBufferTag;
struct ShaderAssetTag;
struct ShaderPermutationSetTag;
struct PipelineTag;

using RDGPooledTextureHandle = gp::Handle<PooledTextureTag>;
using RDGPooledBufferHandle = gp::Handle<PooledBufferTag>;
using ShaderAssetHandle = gp::Handle<ShaderAssetTag>;
using ShaderPermutationSetHandle = gp::Handle<ShaderPermutationSetTag>;
using PipelineHandle = gp::Handle<PipelineTag>;

/// @section RDG Type & Class Forward Declarations

using RDGViewId = gp::UInt32;

struct RDGResourceAccessEdge;
struct RDGPassExecutionContext;
struct RDGCompileResult;
struct RDGPassNode;
struct RDGTextureNode;
struct RDGBufferNode;
struct RDGAccelStructNode;
struct RDGViewNode;
struct RDGGraphSnapshot;
struct RDGEventScope;

class RDGBlackboard;
class RDGBuilder;
class RDGPassBuilder;
class RDGResourceResolver;
class RDGResourcePool;
class SubresourceStateTracker;
class RDGHost;
class RDGDebugDumper;
class RDGEventScopeStack;
class RDGModule;
class RuntimeShaderRegistry;
class RuntimePSOCache;
class RDGShaderBindingTable;
class IRenderFeatureModule;
class IShaderReloadBridge;

}   // namespace gp::rdg
