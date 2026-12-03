# V0 — Measurements of the asynchronous viewport readback

**Question**: does reading the 720p viewport at 30 fps with `RenderingDevice.texture_get_data_async()` stay within the budget of **0.1 ms per frame on average** on the main thread (Forward+)?

**Short answer**: **no**. The cost is about **0.17 ms per frame on average** in the best case, and **0.33 ms** in the realistic case, for a game running at 60 fps. The p95 is 0.4 to 0.7 ms. The overrun comes from a CPU copy of the frame made by Godot itself, on the render thread, which no code on our side can avoid. **Recommendation: direct capture on the GPU (path B).**

> **Important caveat.** These measurements were taken in a container **without a GPU**: Vulkan rendering there goes through llvmpipe, a software GPU that runs the GPU's work on the CPU, partly on the main thread. The comparison with and without capture is therefore dominated by the software GPU and does not count as a result. The figures used combine:
> - the direct measurements, taken on the CPU and valid whatever the GPU;
> - the cost of a memory copy measured on the same machine;
> - a reading of the Godot 4.6.3 and 4.7.2 source code.
>
> Confirmation on a real low-end machine is still to be done: see "Reproduce" at the end of this document.

## Machine and protocol

- Linux container, Intel Xeon 2.1 GHz, 4 cores, 15 GB. Vulkan 1.4 through llvmpipe (Mesa 25.2), under Xvfb.
- Official Godot **4.6.3** and **4.7.2**, Forward+, 1280×720 window: the viewport is 1280×720, format `R8G8B8A8_UNORM`, i.e. 3.7 MB per frame.
- Scene `demo/v0_capture_bench/` (`light` variant: 20 objects, no shadows or post-processing), no fps limit. The software GPU manages about 30 fps, so capturing at 30 fps takes **almost every frame**.
- 3 cycles of 25 s without capture then 25 s with, 3 s of warm-up ignored per phase, i.e. about 2,000 frames per phase and per run.
- Three modes:
  - `discard`: the callback drops the frame immediately. This is the lower bound.
  - `handoff`: a thread holds the frame for 20 ms, as an encoder would. This is the realistic case.
  - `gpucopy`: a control that copies the texture on the GPU without reading it.
- One frame read back was checked visually (correct capture).

## What Godot does (4.6.3 and 4.7.2 code, identical on this point)

`texture_get_data_async()` records a copy of the image to transfer memory. Two frames later, in `RenderingDevice::_stall_for_frame()`, therefore **on the render thread**, which is the main thread by default, Godot:

1. waits for the frame's fence;
2. **copies the whole image again, row by row,** into a `PackedByteArray` (`thread_local`, reused);
3. calls the callback with this array.

If the callback keeps a reference to the array (to pass it to an encoder), the next frame triggers a **copy-on-write** of the whole array, still on that thread. This is the difference between `discard` (one copy) and `handoff` (two copies). `buffer_get_data_async()` works the same way.

## Direct measurements (valid whatever the GPU)

Per capture, in µs, mean / p95:

| | 4.6.3 `discard` | 4.6.3 `handoff` | 4.7.2 `discard` | 4.7.2 `handoff` |
|---|---|---|---|---|
| Call to `texture_get_data_async()` (GDScript) | 49 / 79 | 47 / 70 | 48 / 68 | 46 / 63 |
| Callback (GDScript) | 5 / 6 | 38 / 58 | 5 / 6 | 36 / 56 |
| **Total on the script side, per frame** | **54 / 86** | **85 / 116** | **52 / 74** | **82 / 109** |

`gpucopy` control (call to `texture_copy()`): 8 to 9 µs per capture.

**Copy of 3.7 MB** (`PackedByteArray` of 1280×720×4) on this machine: **280 to 303 µs** (median of 60 copies, 6 runs). That is about 12 GB/s, the order of magnitude of a low-end laptop.

## Comparison with and without capture (inconclusive here)

Difference in main thread busy time per frame (mean ± standard error, then p95):

| | 4.6.3 | 4.7.2 |
|---|---|---|
| `discard` | +2.94 ± 0.12 ms; p95 +4.51 ms | −2.96 ± 3.97 ms (reference phase disturbed, unusable) |
| `handoff` | +2.38 ± 0.16 ms; p95 +3.79 ms | +2.49 ± 0.11 ms; p95 +3.06 ms |
| `gpucopy` (control, no readback) | +1.47 ± 0.14 ms; p95 +2.58 ms | +2.96 ± 0.17 ms; p95 +6.76 ms |

The control, which does **no** readback to the CPU, already costs 1.5 to 3 ms. It is the software GPU running the copy on the main thread. On a real GPU, this work costs the CPU nothing. The part we care about (0.3 to 0.7 ms) is of the same order as the drift between two runs (the reference varies from 30 to 38 ms): this bench cannot isolate it without a real GPU.

## Estimate on a real machine

Cost per capture on the main thread = call + Godot's copy + callback (+ copy-on-write in `handoff`). The GPU copy itself costs the CPU nothing.

| | Per capture | Mean per frame, game at 60 fps, capture at 30 fps | p95 per frame | Game at 30 fps (capture every frame) |
|---|---|---|---|---|
| `discard` (lower bound) | 47 + 290 + 5 ≈ **0.34 ms** | **≈ 0.17 ms** | ≈ 0.4 ms | ≈ 0.34 ms |
| `handoff` (real case) | 46 + 2 × 290 + 37 ≈ **0.66 ms** | **≈ 0.33 ms** | ≈ 0.7 ms | ≈ 0.66 ms |
| Budget | | **0.1 ms** | | **0.1 ms** |

One frame in two carries a capture, so the p95 per frame is roughly the cost of one capture.

Options for staying with Godot's readback (**path A** in `architecture.md`), in a GDExtension:

- **call from C++**: a few µs instead of 47;
- **downscaling and NV12 conversion on the GPU**: 1.4 MB instead of 3.7 MB;
- **one copy into our pool** instead of the copy-on-write.

That still leaves two copies of 1.4 MB (Godot's, then ours): about **0.22 ms per capture, i.e. about 0.11 ms per frame** at 60/30 on this machine. That is still above budget, and further still for a game at 30 fps or on a slow machine. This part is fixed by Godot's code: we cannot reduce it.

Another risk, not measured: on some drivers, transfer memory is not CPU-cached. Reading it is then several times slower.

## Conclusion and proposed change of plan

The budget is exceeded by a factor of 2 to 3 in the best case, and 3 to 7 in the real case. **Godot's asynchronous readback is not suitable**, even optimised.

Proposal: **path B, direct capture on the GPU** (`architecture.md` §3.1).

- The extension retrieves the `VkDevice`, the `VkQueue` and the viewport's `VkImage` (`RenderingDevice.get_driver_resource`).
- After the frame (`frame_post_draw`), it submits **its own** command buffer: downscaling and NV12 by a compute shader, then a copy into a buffer of its own, visible to the CPU.
- The main thread only pays for one submission, on the order of 10 to 30 µs per capture (to be measured). That makes about 0.01 ms per frame at 60/30.
- It is the encoder thread that waits for the fence and reads the buffer. Later, the frame can go to the encoder without any CPU copy (DMA-BUF to VA-API, shared memory to Media Foundation).

Risks of path B, to be cleared by a prototype **before** the API:

- knowing the layout of the viewport image after the frame, an internal Godot detail, on 4.6 and 4.7;
- sharing the `VkQueue` with Godot without conflict (same thread as rendering, or a separate transfer queue);
- the separate render thread.

Consequence for `plan-v1.md`, **approved on 2 December 2026**:

1. V1 (skeleton, CI) does not change.
2. A new ticket **V2 — path B prototype** is inserted: direct capture in C++, measured with the same scene.
3. The API becomes V3, and the Vulkan capture V4 builds on the prototype.

If the prototype fails, the optimised path A remains, with a revised budget or a lower capture rate: a decision will be needed.

The Compatibility renderer (OpenGL, PBO + fence) does not have this copy imposed by Godot: it will be measured in its own ticket.

## Reproduce

You need a real GPU, Godot 4.6.x or 4.7.x, and Python 3 for the analysis:

```bash
tools/v0/run_bench.sh /path/to/Godot_v4.6.3-stable --scene=full --objects=300
```

By default, the game is capped at 60 fps and capture runs at 30 fps, with 3 cycles of 10 s. Results go into `tools/v0/results/<version>/` (per-frame CSV, machine JSON, `summary.txt`). On Windows, without Bash, run the scene directly, once per mode (`discard`, `handoff`, `gpucopy`):

```bash
Godot_v4.6.3-stable_win64.exe --path . -- --mode=handoff --scene=full --objects=300 --out=C:/tmp/v0/handoff.csv
```

then:

```bash
python tools/v0/analyze.py C:/tmp/v0/discard.csv C:/tmp/v0/handoff.csv C:/tmp/v0/gpucopy.csv
```

On a real GPU, the with/without-capture difference for `handoff` minus that of `gpucopy` gives the CPU cost of the readback directly.
