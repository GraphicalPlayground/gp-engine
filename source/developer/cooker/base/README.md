# Cooker Base Module

**Table of content**  
[Overview](#overview)  
┕ [Responsibilities](#responsibilities)  
┕ [Forbidden Dependencies](#forbidden-dependencies)  
┕ [Dependencies](#dependencies)  
┕ [CMake Targets](#cmake-targets)  
[Documentation](#documentation)  
[License](#license)  

## Overview

Shared cooking infrastructure (ADR-0067): cook driver, derived data cache, cooked blob and manifest writers, and the platform target that picks texture encodings.

> **Status:** empty skeleton. Implemented by the tasks of the scene and asset plan.

### Responsibilities

- Cook driver and `CookContext`
- Derived data cache (`cache://cooked`)
- Asset blob writer and manifest writer
- Cook platform target (PC-BC / Mobile-ASTC / Uncompressed)

**Not owned here:** source file formats; those belong to the importers (`cooker/gltf`, ...).

### Forbidden Dependencies

- Developer-only: never linked by `launch/standalone` or any shipping runtime module.
- Never depends on `renderer`, `rhi/*` or `engine`.

### Dependencies

| Dependency | Type | Purpose |
|------------|------|---------|
| `gp::core` | Public | Containers, file I/O and foundational types. |
| `gp::asset` | Public | Cooked container format written by the blob writer. |

### CMake Targets

| Target Name | Type | Description |
|-------------|------|-------------|
| `gp-cooker-base` | Library | The main Cooker Base module library target. |
| `gp::cooker::base` | Alias | CMake alias for `gp-cooker-base` target. |

## Documentation

- [Cooker Base Module Reference](https://docs.graphical-playground.com/docs/gp-engine/source/developer/cooker/base)

## License

`gp-engine` is open-source software. Please see the [LICENSE.md](/LICENSE.md) file in the root
directory for full terms regarding modification, distribution, and use in your own projects.
