# V4 — Vulkan capture

The direct capture validated by the V2 prototype becomes the final component (`src/gpu_capture.*`, class `VulkanCapture`, renamed `GpuCapture` in V6). The principle is described in `docs/architecture.md` §3.1; this ticket adds:

- **No stutter at start.** The capture images, shader compilation (GLSL to SPIR-V) and pipeline creation happen on a **build thread**. The `RenderingDevice` functions involved are protected by a lock in Godot, not reserved for the render thread. The render thread only does small steps: read the Vulkan handles at the start, check that the build is finished, then hand the images to Godot.
- **Fixed size and black bars.** The output size is fixed at start, because an encoder cannot change it. If the viewport changes size or aspect ratio, the image keeps its proportions in the output, with black bars. The offset stays even so that the colour (2×2 subsampled) stays aligned.
- **A frame "sink".** The reader thread passes each NV12 frame to the sink directly from GPU memory, without an intermediate copy. The sink will be the encoder (V5, V8).
- **Pause.** While paused (performance safeguard, V9), nothing is captured any more.
- **Test functions.** The internal `_probe_*` functions from V2 are removed. An internal "capture only" backend (`_test_use_capture_backend()`) goes through the public API (`start()`, `stop()`); it counts frames instead of encoding them.

## Measurements

Machine and protocol from V0 and V2: container without a GPU (llvmpipe), Xeon 2.1 GHz, `light` scene, capture at 30 fps on a game at about 37 fps, 3 cycles of 25 s. The figures are **measured by the extension**: the time spent on the render thread, which is the main thread in default mode.

### Render thread (µs, three capture phases per version)

| | 4.6.3 | 4.7.2 |
|---|---|---|
| Per capture: mean | 19.4 / 18.7 / 19.8 | 20.8 / 18.4 / 17.0 |
| Per capture: p95 | 32.0 / 27.3 / 29.3 | 34.8 / 33.1 / 27.1 |
| Any frame, start included: maximum | 373 / 141 / 261 | 350 / 362 / 257 |
| Start frames: maximum | 171 / 114 / 77 | 176 / 188 / 202 |
| Frames captured / lost | 2,488 / **0** | 2,507 / **0** |

### Projection for a game at 60 fps captured at 30 fps

| | Mean per frame | p95 per frame | Worst frame |
|---|---|---|---|
| V4 | **≈ 10 µs** | ≈ 35 µs | ≈ 0.4 ms |
| Budget | 100 µs | | |
| V2 (prototype) | ≈ 12 µs | ≈ 35 µs | **77 to 103 ms at start** |
| V0 (Godot's readback, real case) | ≈ 330 µs | ≈ 700 µs | |

### Off the render thread

- **Build** (separate thread): 85 to 120 ms on the first start, almost all of it shader and pipeline compilation by llvmpipe; 3 to 26 ms on later restarts (Godot's shader cache).
- **Passing a frame to the sink**: 17 to 21 µs on average. The test sink reads one byte in 256; the encoder will do the real work on it.

### Real GPU: Windows, NVIDIA (2 December 2026)

A team member's machine: **GeForce RTX 5060 Ti** (Vulkan 1.4.357), Ryzen 7 5800X, Windows 11 (10.0.26200), official Godot 4.6.3, `full` scene with 300 objects, game capped at 60 fps, capture at 30 fps, 3 cycles of 10 s (+ 2 s of warm-up). The three phases are given in order.

| Render thread (µs) | Values |
|---|---|
| Any frame: mean | **3.4 / 3.4 / 3.4** |
| Any frame: p95 | 7.4 / 7.7 / 7.4 |
| Per capture: mean | 6.0 / 6.3 / 6.2 |
| Per capture: p95 | 8.1 / 8.1 / 7.8 |
| Worst frame, start included | 128 / 51 / 61 |
| Frames captured / lost | 358, 359, 360 / **0** |

- The module costs **3.4 µs per frame on average**, i.e. 3% of the 100 µs budget, and three times less than under llvmpipe. The 128 µs only happens once, on the very first start.
- **Main thread**: no measurable difference. With capture, a frame takes 1.09 ms on average, against 1.15 ms without (± 0.006 ms): the difference is noise. The first frames after each `start()` (1.2 to 1.5 ms) are the same as the others: **no stutter at start**.
- **Build** (separate thread): 63 ms on the first start, then 2 to 4 ms thanks to the shader cache.
- **Passing to the sink** (reader thread): 12 to 13 µs on average.
- The memory of the capture images is **coherent and cached** on this driver: CPU reads are fast, with no cache flush needed.
- For comparison: a simple copy of 3.7 MB (one 720p RGBA frame) takes 607 µs on this processor. That is the order of magnitude the V0 path would have cost.

Not measured on this machine: image quality (`--static=1`, PSNR) and the separate render thread.

### Separate render thread

With `--render-thread separate`: 354 to 360 captures per phase, none lost, 15.6 to 21 µs per capture, and 0.2 ms at worst at start.

### Image quality

With a frozen scene (`--static=1`, `full` scene), the captured frame is converted back to RGB and compared with Godot's capture (`get_image()`), scaled to the same size: **PSNR of 39.2 dB** on both 4.6.3 and 4.7.2. The remaining difference comes from colour subsampling, inherent to NV12.

### Black bars

When the window goes from 1280×720 to 800×800 during capture (`--resize-mid=800x800`), the content becomes a 720×720 image centred in the 1280×720 output, with black bars on each side. No errors, no frames lost.

### Vulkan validation

`--gpu-validation`, on 4.6.3 and 4.7.2, with stop, restart and resize: **no errors**.

## Left to do elsewhere

- **Other GPUs.** Measured on NVIDIA (above). AMD and Intel remain, as does image quality (PSNR) on a real GPU. Command in `docs/v2-prototype-gpu.md`, with `--mode=gpudirect`.
- **GPU → CPU barrier.** No frames lost and no errors on NVIDIA. Still to be checked on AMD and Intel drivers.
- **Shutdown during the build.** If the game quits during the 0.1 s of the build, shutdown waits for the shader compilation to finish. Interrupting it would crash Godot.
