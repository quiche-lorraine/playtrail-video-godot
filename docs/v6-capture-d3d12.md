# V6 — Direct3D 12 capture

Since Godot 4.6, new Windows projects use Direct3D 12 by default. This ticket extends direct capture on the GPU (V4) to this driver, with the same shader, the same pacing and the same safeguards.

## What changes

- **One capture, two drivers.** `GpuCapture` (formerly `VulkanCapture`, `src/gpu_capture.*`) keeps everything that is shared: NV12 shader, build thread, tracking of images by frame count, reader thread, safeguards. What depends on the driver, that is the images the CPU can read, goes behind an interface (`CaptureImages`, `src/capture_images.h`):
  - Vulkan (`src/vk_capture_images.cpp`): unchanged, images with linear tiling in CPU-visible memory;
  - Direct3D 12 (`src/d3d12_capture_images.cpp`, Windows only), detailed below.
- **The D3D12 images and their readback**, according to the architecture Direct3D 12 reports (the other method serves as a fallback; the method chosen is in the statistics, `d3d12_readback`):
  - **dedicated card** (`copy_queue`): `R8` textures in video memory. Once Godot's fence for the frame that wrote them has passed, the reader thread copies them into a readback buffer (`READBACK`, cached system memory) with **its own copy queue**, waits for this copy on its own thread, then reads the buffer. Nothing is added to Godot's queue;
  - **unified memory** (`cpu_heap`: integrated GPU, WARP): textures in a "custom" heap in system memory (`WRITE_BACK`, `L0`), where the GPU writes directly, read with `ID3D12Resource::ReadFromSubresource`. Fast there (0.2 ms per frame on WARP, against 16 ms with the copy queue), but 17 ms per frame on a dedicated card (see below).
- **Barriers.** The textures are created for simultaneous access: Godot then places no barriers on them, and they return by themselves to the common state at the end of each submission, which lets the copy queue read them. If the driver refuses this combination, other variants are tried; the one chosen is given in the statistics (`d3d12_variant`).
- **Shutdown.** A fence (`ID3D12Fence`) is signalled on Godot's queue, then waited on for **500 ms at most**. Beyond that, the images are kept until the end of the process rather than freed too early (rule 2).
- **No new dependency.** Direct3D 12 is reached through its COM interfaces, on Godot's device: no import library, no DLL loaded by the module.

## Deviation from the plan

The plan was to pass the texture **directly** to the Media Foundation hardware encoder, without a CPU copy (shared resource opened by D3D11). V6 goes through the CPU first, like Vulkan:

- the whole rest of the pipeline (encoder, buffer, MP4, safeguards) is shared and already verified, and the Windows fallback software encoder only accepts frames in memory;
- the copy happens on the reader thread, never on the main thread or the render thread.

The zero-copy path remains a possible optimisation if a measurement on a real GPU shows that the copy matters.

## Measurements in CI (WARP)

GitHub's Windows machines have no GPU: Godot runs there in Direct3D 12 on **WARP**, the Windows software GPU ("Microsoft Basic Render Driver", feature level 12_0). The timing figures therefore do not apply to a real machine; the check is about correctness.

| | Capture only | Full pipeline (Media Foundation) |
|---|---|---|
| Variant chosen | simultaneous access, initial state "render target" | same |
| Frames captured / lost | 61 / 0 | 128 / 0 |
| Render thread, mean per frame | 21 µs | 13 µs |
| Render thread, worst frame (start included) | 0.24 ms | 0.11 ms |
| Build (separate thread) | 7 ms | 10 ms |
| PSNR against Godot's capture | **41.6 dB** | |

- The clip produced by the module's default pipeline (capture chosen according to the renderer, Media Foundation encoder) is read and decoded without errors by `ffprobe` and `ffmpeg`.
- CPU readback (first version, `ReadFromSubresource`): about 0.18 ms per frame on WARP, on the reader thread.

## Measurement on a real GPU (2 December 2026)

RTX 5060 Ti (Direct3D 12, feature level 12_0), Ryzen 7 5800X, Windows 11, Godot 4.6.3, `full` scene with 300 objects, game at 60 fps, capture at 30 fps, 3 cycles of 10 s. First version (heap in system memory, `ReadFromSubresource`).

| | Values (three phases) |
|---|---|
| Render thread, mean per frame | **3.7 / 3.5 / 3.4 µs** |
| Render thread, worst frame | 95 / 66 / 78 µs |
| Frames captured / lost | 360 per phase / 0 |
| Main thread, with and without capture | 1.17 against 1.15 ms (+17 µs ± 7) |
| PSNR against Godot's capture (`--static=1`) | 35.8 dB |
| **CPU readback (`ReadFromSubresource`)** | **17.2 ms per frame** |

The render thread stays within budget as with Vulkan (3.4 µs on the same card). But reading a texture from a heap in system memory on a dedicated card is very slow: 17 ms per frame on the reader thread, i.e. half a core at 30 fps. Hence the copy queue on dedicated cards, which turns this readback into a GPU copy and a read of cached memory.

Same card, same protocol, with the copy queue (`d3d12_readback`: `copy_queue`):

| | Values (three phases) |
|---|---|
| **Readback (GPU copy, wait, buffer read)** | **0.28 / 0.42 / 0.26 ms per frame** (p95 0.39 to 0.64 ms) |
| Render thread, mean per frame | 4.1 / 4.0 / 4.7 µs |
| Render thread, worst frame | 96 / 58 / 115 µs |
| Frames captured / lost | 357 to 360 per phase / 0 |
| Main thread, with and without capture | 1.44 against 1.42 ms (+28 µs ± 12) |

The readback costs 40 to 65 times less than with the heap in system memory. The main thread stays under the 100 µs budget. The machine was more loaded during this measurement than during the previous ones: a frame without capture took 1.42 ms against 1.15 ms, and the reference copy of 3.7 MB 808 µs against 612 µs. The +28 µs difference is therefore not directly comparable with the Vulkan measurements. The CI tests both methods on WARP (the copy queue is forced there by `PLAYTRAIL_VIDEO_D3D12_READBACK=copy_queue`, a setting for debug builds only).

## Left to do

- **Hardware encoder** on a real machine in Direct3D 12 (the demo shows the encoder in use).
