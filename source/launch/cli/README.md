# gp-cli

Headless test host: renders production assets through the real deferred renderer **without a window**, driven by
text commands, and writes screenshots and statistics an agent (or a CI job) can check.

```text
gp-cli.exe [--script=<file>] [--exec="<cmd>; <cmd>"] [--out=<dir>] [--width=1280] [--height=720] [--verbose]
```

- Commands come from `--script=` (one per line, `#` comments), then `--exec=` (`;`-separated). With neither, they are
  read from stdin, one line at a time.
- Use `--flag=value` or `-flag value` in PowerShell (PowerShell splits single-dash `-flag=a.b` at `.`).
- The end of the commands quits. The first failing command prints `error: ...` on stderr, drops the rest and exits
  with code `1`. Otherwise the exit code is `0`.
- Screenshots go to `--out` (default `gp-cli-out`, relative to the working directory).
- stdout carries the command output; engine logs reach the terminal only from `Warning` up (all of them with
  `--verbose`) and always go to the log file.
- Each frame advances the scene by a fixed 1/60 s, so `wait 100` always reaches the same temporal state (TAA,
  eye adaptation, path-tracing accumulation).
- Scenes are cooked on demand into the cache shared with the editor (`GP Engine Sandbox`).

## Commands

Run `help` for the list. Changes apply to the next rendered frame; `screenshot` renders one first when anything
changed since the last frame.

| Command | Does |
| :--- | :--- |
| `load <vfs uri>` | Cooks (when changed) and loads a glTF scene; one per process. The camera frames it. |
| `waitstreaming [maxFrames]` | Renders until no asset is loading or uploading (fails after 600 frames by default). |
| `wait <frames>` | Renders that many frames. |
| `screenshot <name>` | Writes the last frame to `<out>/<name>.png`. |
| `capture <name> [texture]` | Renders one frame and writes a linear HDR texture (`SceneColorHDR` by default) to `<out>/<name>.pfm`. |
| `converge [threshold] [maxFrames]` | Accumulates the path tracing reference until doubling its samples changes the image by less than the threshold (0.01), then prints the samples per pixel; prints `NOT converged` at the frame limit. |
| `ambient <scale>` | Scales the sky light on surfaces (1: physical, 0: none). |
| `set <setting> <value>` / `settings [filter]` | Sets / prints `DeferredRendererSettings` fields by name. |
| `view [mode]` | `off` (lit), `overview`, `basecolor`, `worldnormal`, `scenedepth`, `overdraw`, `lodlevel`, ... |
| `inspect <texture>[@version]` / `inspect off` | Shows any RDG texture fullscreen; `textures [filter]` lists them. |
| `wireframe <0\|1>` | Wireframe rasterization. |
| `camera` | Prints the camera as `camera.pos` / `camera.rot` / `camera.fov` lines that restore it. |
| `camera.pos x y z`, `camera.rot pitch yaw`, `camera.lookat x y z`, `camera.fov deg`, `camera.frame` | Places the camera (degrees, editor convention). |
| `camera.exposure auto`, `camera.exposure ev100`, `camera.exposure fstop seconds iso` | Meters the scene, or fixes the exposure. Scene lights are not in real units yet: an outdoor camera setting shows black. |
| `display sdr`, `display pq` | Encodes screenshots for a standard display, or as HDR10 codes (BT.2020, ST 2084). |
| `outliner [filter]`, `entity <#index\|name>` | Lists / prints entities (index, type, name, world position, scale). |
| `entity.pos`, `entity.rot`, `entity.scale` | Edits an entity's local transform. |
| `entity.intensity <#index\|name> <value>` | Sets a light's intensity (candela or lux). |
| `select <#index\|name>` / `select none` | Draws the selection outline (needs `useVisibilityBuffer`). |
| `stats [rdg\|ecs\|vfs\|streaming\|app]` | RDG passes with GPU times, ECS archetypes, VFS mounts, streaming, frame and job stats. |
| `quit` | Stops early. |

Any other line goes to the engine console: cvars (`r.Renderer.UseVisBuffer 1`), `vfs.Ls game://`, `r.RDG.Dump` (writes
`<exe>/rdg-dump/`), `app.Stats`.

## Reference images and scores

`set pathTracingReferenceMode 1` with `set enablePathTracing 1` traces the unbiased reference. `set pathTracingTerm N`
keeps one term of it: 0 all, 1 direct, 2 indirect diffuse, 3 indirect specular, 4 direct without shadows.

`python examples/scenes/quality_scoreboard.py` scores fixed cameras against it, per term, and writes the image, the
reference, the difference and one CSV line per camera. Run `generate_quality_scenes.py` once before it.

## Example

```text
# Path-traced capture with stats.
load game://<path to>/Bistro.gltf
waitstreaming
camera.pos -12.5 2.1 4.0
camera.rot -5 120
set enableDenoiser 0
set enablePathTracing 1
set pathTracingMaxBounces 2
set pathTracingSpp 1
wait 100
screenshot bistro_pt_lit
view overdraw
screenshot bistro_overdraw
stats rdg
stats ecs
stats vfs
```

```text
gp-cli.exe --script=bistro.gpcli --out=.cache/gp-cli
```
