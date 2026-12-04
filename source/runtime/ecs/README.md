# ECS Module

**Table of content**  
[Overview](#overview)  
┕ [Responsibilities](#responsibilities)  
┕ [Forbidden Dependencies](#forbidden-dependencies)  
┕ [Dependencies](#dependencies)  
┕ [CMake Targets](#cmake-targets)  
[Documentation](#documentation)  
[License](#license)  

## Overview

Archetype-chunk Entity Component System (ADR-0063). Entities live in 16 KiB chunks with one SoA
column per component, so multi-component joins iterate linearly and per-column change versions let
consumers skip untouched chunks.

> **Status:** empty skeleton. Implemented by the tasks of the scene and asset plan.

### Responsibilities

- Entities, archetypes and 16 KiB chunks with SoA columns
- Queries (`With` / `Without` / `Changed`) and per-column change versions
- `EntityCommandBuffer` for deferred structural changes

**Not owned here:** any concrete component (transform, camera, light, ...); those belong to `engine`.

### Forbidden Dependencies

- `ecs` depends on `core` only. It never includes `asset`, `rendercore`, `renderer`, `engine` or
  any `developer/*` module.

### Dependencies

| Dependency | Type | Purpose |
|------------|------|---------|
| `gp::core` | Public | Containers, handles, allocators and foundational types. |

### CMake Targets

| Target Name | Type | Description |
|-------------|------|-------------|
| `gp-ecs` | Library | The main ECS module library target. |
| `gp::ecs` | Alias | CMake alias for `gp-ecs` target. |

## Documentation

- [ECS Module Reference](https://docs.graphical-playground.com/docs/gp-engine/source/runtime/ecs)

## License

`gp-engine` is open-source software. Please see the [LICENSE.md](/LICENSE.md) file in the root
directory for full terms regarding modification, distribution, and use in your own projects.
