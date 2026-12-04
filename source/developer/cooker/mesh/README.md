# Cooker Mesh Module

**Table of content**  
[Overview](#overview)  
┕ [Responsibilities](#responsibilities)  
┕ [Forbidden Dependencies](#forbidden-dependencies)  
┕ [Dependencies](#dependencies)  
┕ [CMake Targets](#cmake-targets)  
[Documentation](#documentation)  
[License](#license)  

## Overview

Mesh cooker (ADR-0067): turns an editable `MeshDescription` into optimized `rendercore` vertex streams, LODs and meshlets.

> **Status:** empty skeleton. Implemented by the tasks of the scene and asset plan.

### Responsibilities

- Welding, tangent generation, vertex cache/fetch optimization
- Discrete LOD chain and meshlet building
- Quantization to `rendercore` streams and bounds computation

**Not owned here:** parsing source files; importers produce the `MeshDescription`.

### Forbidden Dependencies

- Developer-only: never linked by `launch/standalone` or any shipping runtime module.
- Never depends on `renderer`, `rhi/*` or `engine`.

### Dependencies

| Dependency | Type | Purpose |
|------------|------|---------|
| `gp::cooker::base` | Public | Cook context and blob writer. |
| `gp::rendercore` | Public | Vertex stream, meshlet and mesh layout definitions. |

### CMake Targets

| Target Name | Type | Description |
|-------------|------|-------------|
| `gp-cooker-mesh` | Library | The main Cooker Mesh module library target. |
| `gp::cooker::mesh` | Alias | CMake alias for `gp-cooker-mesh` target. |

## Documentation

- [Cooker Mesh Module Reference](https://docs.graphical-playground.com/docs/gp-engine/source/developer/cooker/mesh)

## License

`gp-engine` is open-source software. Please see the [LICENSE.md](/LICENSE.md) file in the root
directory for full terms regarding modification, distribution, and use in your own projects.
