# Asset Module

**Table of content**  
[Overview](#overview)  
┕ [Responsibilities](#responsibilities)  
┕ [Forbidden Dependencies](#forbidden-dependencies)  
┕ [Dependencies](#dependencies)  
┕ [CMake Targets](#cmake-targets)  
[Documentation](#documentation)  
[License](#license)  

## Overview

Cooked asset container and streaming (ADR-0065). Identifies assets by `AssetId`, validates cooked
blobs, and streams raw chunk bytes from disk by byte range. It never interprets the GPU payload.

> **Status:** empty skeleton. Implemented by the tasks of the scene and asset plan.

### Responsibilities

- `AssetId`, the cooked container format and its validation
- Asset manifest, I/O thread, ranged reads and decompression
- Reference counts, dependency closure and load states

**Not owned here:** GPU resources and the meaning of mesh/texture payloads; those belong to `renderer` and `rendercore`.

### Forbidden Dependencies

- `asset` never depends on `renderer`, `rhi/*` or `rendercore`: it moves bytes, it does not know
  what they mean.
- No runtime module may depend on `developer/*`.

### Dependencies

| Dependency | Type | Purpose |
|------------|------|---------|
| `gp::core` | Public | Containers, file I/O, threading and foundational types. |

### CMake Targets

| Target Name | Type | Description |
|-------------|------|-------------|
| `gp-asset` | Library | The main Asset module library target. |
| `gp::asset` | Alias | CMake alias for `gp-asset` target. |

## Documentation

- [Asset Module Reference](https://docs.graphical-playground.com/docs/gp-engine/source/runtime/asset)

## License

`gp-engine` is open-source software. Please see the [LICENSE.md](/LICENSE.md) file in the root
directory for full terms regarding modification, distribution, and use in your own projects.
