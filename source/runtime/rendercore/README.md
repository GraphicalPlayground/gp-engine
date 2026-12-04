# Render Core Module

**Table of content**  
[Overview](#overview)  
┕ [Responsibilities](#responsibilities)  
┕ [Forbidden Dependencies](#forbidden-dependencies)  
┕ [Dependencies](#dependencies)  
┕ [CMake Targets](#cmake-targets)  
[Documentation](#documentation)  
[License](#license)  

## Overview

Single definition of every CPU/GPU shared data layout (ADR-0066): split vertex streams, meshlets,
mesh LOD/section tables and texture mip tables. The cooker writes them, the renderer uploads them
byte for byte, and an HLSL header mirrors them.

> **Status:** empty skeleton. Implemented by the tasks of the scene and asset plan.

### Responsibilities

- Vertex stream, meshlet, mesh layout and texture layout structs
- Packing helpers built on the core octahedral/normalized packing
- `RenderCoreLayouts.hlsli`, the shader mirror of the layouts

**Not owned here:** file I/O and RHI objects.

### Forbidden Dependencies

- `rendercore` depends on `core` only. It never includes `rhi/*`, `renderer`, `asset`, `ecs` or `engine`.

### Dependencies

| Dependency | Type | Purpose |
|------------|------|---------|
| `gp::core` | Public | Maths, packing helpers and foundational types. |

### CMake Targets

| Target Name | Type | Description |
|-------------|------|-------------|
| `gp-rendercore` | Library | The main Render Core module library target. |
| `gp::rendercore` | Alias | CMake alias for `gp-rendercore` target. |

## Documentation

- [Render Core Module Reference](https://docs.graphical-playground.com/docs/gp-engine/source/runtime/rendercore)

## License

`gp-engine` is open-source software. Please see the [LICENSE.md](/LICENSE.md) file in the root
directory for full terms regarding modification, distribution, and use in your own projects.
