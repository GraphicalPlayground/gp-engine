# Cooker Texture Module

**Table of content**  
[Overview](#overview)  
┕ [Responsibilities](#responsibilities)  
┕ [Forbidden Dependencies](#forbidden-dependencies)  
┕ [Dependencies](#dependencies)  
┕ [CMake Targets](#cmake-targets)  
[Documentation](#documentation)  
[License](#license)  

## Overview

Texture cooker (ADR-0067): turns an `ImageDescription` into a full mip chain and block-compressed (BC/ASTC) `rendercore` texture data.

> **Status:** empty skeleton. Implemented by the tasks of the scene and asset plan.

### Responsibilities

- Image decoding and color-space-correct mip generation
- Channel packing (ORM) and normal-map renormalization
- BC1-7 / BC6H / ASTC encoding by usage and platform

**Not owned here:** parsing model files; importers produce the `ImageDescription`.

### Forbidden Dependencies

- Developer-only: never linked by `launch/standalone` or any shipping runtime module.
- Never depends on `renderer`, `rhi/*` or `engine`.

### Dependencies

| Dependency | Type | Purpose |
|------------|------|---------|
| `gp::cooker::base` | Public | Cook context, blob writer and platform target. |
| `gp::rendercore` | Public | Texture layout and mip table definitions. |

### CMake Targets

| Target Name | Type | Description |
|-------------|------|-------------|
| `gp-cooker-texture` | Library | The main Cooker Texture module library target. |
| `gp::cooker::texture` | Alias | CMake alias for `gp-cooker-texture` target. |

## Documentation

- [Cooker Texture Module Reference](https://docs.graphical-playground.com/docs/gp-engine/source/developer/cooker/texture)

## License

`gp-engine` is open-source software. Please see the [LICENSE.md](/LICENSE.md) file in the root
directory for full terms regarding modification, distribution, and use in your own projects.
