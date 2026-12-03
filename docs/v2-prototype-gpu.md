# V2 — Prototype of direct capture on the GPU

**Question**: does capturing the viewport without the copy imposed by Godot (V0) stay within the budget of **0.1 ms per frame on average** on the main thread?

**Short answer**: **yes, by a wide margin**. The cost is about **25 µs per capture** (p95 32 to 38 µs). For a game at 60 fps captured at 30 fps, that makes about **0.012 ms per frame on average**, eight times under the budget and 15 to 25 times less than Godot's asynchronous readback. One caveat only: initialisation compiles a shader on the render thread, which causes a single stutter on the first `start()` (see "Limitations").

> **Same caveat as in V0.** The container has no GPU: Vulkan there goes through llvmpipe, a software GPU that runs the shader on the CPU, partly on the main thread. The comparison with and without capture (+3.5 to +4.2 ms here) is therefore dominated by this software GPU and is worthless for a real machine. The figures used are **measured within the extension itself**: the time spent by the module on the render thread, which only includes recording the commands, not their execution by the GPU. Since confirmed on a real GPU (NVIDIA RTX 5060 Ti, 3.4 µs per frame on average): see `docs/v4-capture-vulkan.md`.

## What was built

The details are in `docs/architecture.md` §3.1. In short:

1. **The capture images.** The extension creates 4 `R8` images with linear tiling, in CPU-visible memory (cached and "coherent" here). It hands them to Godot through `texture_create_from_extension()`, and Godot places the barriers itself.
2. **The capture.** On each capture, on the render thread, a compute shader reads the viewport texture and writes an **NV12** frame at 720p (BT.709, limited range). It is recorded into Godot's frame.
3. **The readback.** A separate thread copies the NV12 frame (1.4 MB) once Godot has waited for the fence of the frame that wrote it (`frame_queue_size` + 1 frames later). The render thread never waits.
4. **The control.** Internal `_probe_*` functions of the singleton drive the prototype from the measurement scene (`gpudirect` mode). They are not part of the public API and will be removed.

## Measurements (Godot 4.6.3 and 4.7.2, Forward+, 1280×720 → NV12 720p)

Same machine as in V0 (Xeon 2.1 GHz, 4 cores, llvmpipe). `light` scene, no fps limit: the game runs at about 37 fps, and capturing at 30 fps takes almost every frame. 3 cycles of 25 s without capture then 25 s with.

### Cost on the render thread, measured by the extension

The render thread is the main thread here (default mode). Values are in µs, over 3 capture phases per version.

| | 4.6.3 | 4.7.2 |
|---|---|---|
| Per capture: mean | 24.1 / 24.1 / 25.7 | 25.4 / 26.3 / 23.4 |
| Per capture: p95 | 37.0 / 32.0 / 33.0 | 36.7 / 38.4 / 32.9 |
| Per capture: maximum | 325 / 537 / 390 | 274 / 2,456 / 320 |
| Per frame, capture active (mean) | 22.0 / 21.6 / 24.6 | 23.1 / 23.8 / 22.0 |
| Captures, frames lost | 2,464, **0** | 2,461, **0** |

The 2.5 ms maximum is an isolated case out of about 2,500 captures (thread preemption in the container, to be rechecked on a real machine).

### Projection

| Game | Capture | Mean per frame | p95 per frame |
|---|---|---|---|
| 60 fps | 30 fps (one frame in two) | **≈ 12 µs** | ≈ 35 µs |
| 30 fps | 30 fps (every frame) | ≈ 25 µs | ≈ 35 µs |
| Budget | | **100 µs** | |
| V0 for reference (Godot's readback, real case) | | ≈ 330 µs | ≈ 700 µs |

### Off the render thread

- **Readback of the NV12 frame** by the separate thread: 240 to 270 µs on average (p95 315 to 355 µs) for 1.4 MB. It does not affect the game.
- **Initialisation** on the first `start()`: **77 to 103 ms** on the render thread, almost all of it in shader compilation (GLSL to SPIR-V) and pipeline creation by llvmpipe. A restart within the same session costs 3 to 4 ms.

### Separate render thread

With `--render-thread separate`, on 4.6.3 and 4.7.2: 350 to 360 captures per phase, none lost, 22 to 26 µs per capture on the render thread.

A first attempt showed that Godot then emits `frame_post_draw` on the **main thread**. The prototype was therefore calling the `RenderingDevice` from the wrong thread: Godot refused, and the module disabled itself cleanly with its single warning. This is fixed: the work is moved to the render thread through `RenderingServer.call_on_render_thread()`.

### Vulkan validation

With `--gpu-validation` (Khronos validation layers), on 4.6.3 and 4.7.2, stopping and restarting the capture: **no errors**.

With a separate render thread, shutdown reports undestroyed Vulkan objects, but they belong to Godot. Godot itself fails to finalise its `RenderingDevice` in this mode (`finalize can only be called from the render thread`), including **without** our module. None of the module's images appear in the list.

### Headless tests

`tests/run.sh` checks, on 4.6.3 and 4.7.2:

- without a GPU (headless), `_probe_start()` returns `ERR_UNAVAILABLE` on the first call, with **a single** warning and no errors;
- the capture does not restart within the same session.

## Limitations and next steps

- **The initialisation stutter** (≈ 0.1 s here, probably less on a real GPU) goes against the "never slow the game down" rule. To be fixed in ticket V4: ship the shader precompiled to SPIR-V (or compile it on a separate thread), and create the resources over several frames.
- **No GPU → CPU barrier.** Godot does not offer one. We rely on "coherent" memory and on Godot's fence wait. Desktop drivers follow this practice, but the Vulkan specification does not formally guarantee it. To be checked on NVIDIA, AMD and Intel.
- **Linear tiling** for an `R8` storage image must be supported by the GPU; otherwise the module is unavailable. This is the case for llvmpipe and common desktop GPUs, to be checked on older Intel.
- **The format.** The size follows the viewport's aspect ratio at start, without black bars. A viewport resized during capture is not handled yet (the shader stretches the image).
- **Vulkan only.** Direct3D 12, the default driver for new Windows projects since Godot 4.6, is not covered: this is question Q5 of the plan.

## Reproduce

You need a real GPU and the compiled extension (`scons platform=linux target=template_debug`):

```bash
Godot_v4.6.3-stable_linux.x86_64 --path . -- --mode=gpudirect --scene=full --objects=300 --out=/tmp/v2/gpudirect.csv
```

```bash
python3 tools/v0/analyze.py /tmp/v2/gpudirect.csv
```

The extension's figures are in `/tmp/v2/gpudirect.json` (key `gpudirect`), and the captured frame in `/tmp/v2/v2_gpudirect_sample.png`. On a real GPU, the difference with and without capture also gives the total cost.
