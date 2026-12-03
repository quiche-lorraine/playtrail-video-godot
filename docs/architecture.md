# Architecture

This document describes the module as designed. The decisions taken are listed at the end of `docs/plan-v1.md`.

## 1. Overview

```
 main / render thread            encoder thread              writer thread
 ─────────────────────────       ───────────────             ───────────────
 viewport (GPU)
   │ downscale to 720p + RGB→NV12
   │ (compute shader, GPU)
   ▼
 async readback ──────► NV12 frame pool ──────► H.264 encoder ───► ring buffer
 (no waiting)           (N fixed slots)         (MF / VA-API)      of packets (30 s)
                                                                        │ save_clip()
                                                                        ▼
                                                                  MP4 muxer ──► .mp4 file
                                                                        │
 clip_saved signal ◄──────────── call_deferred ─────────────────────────┘
```

Three ideas drive the split:

1. **The main thread only triggers.** It asks the GPU for a copy and moves on. Everything else (conversion, encoding, writing) happens elsewhere.
2. **The ring buffer keeps encoded packets, not frames.** 30 s at 3 Mbit/s is about 11 MB, versus 1.2 GB as raw frames. So the encoder runs continuously, and `save_clip()` only has to copy the packets that are already there into an MP4.
3. **Everything is bounded.** The frame pool, the queue to the encoder, the packet buffer and the disk space have a fixed size. If the encoder falls behind, we **drop frames** (and count them); we never wait.

## 2. Components

| Component | Role | Thread |
|---|---|---|
| `PlaytrailVideo` (singleton) | GDScript API, state machine, settings, safeguards | main |
| `CaptureSource` | Triggers the GPU copy and retrieves the frames (one implementation per renderer) | render (= main by default) |
| `FramePool` | Preallocated NV12 frame slots, no allocation in steady state | shared, no blocking lock |
| `Encoder` | H.264 interface; `MediaFoundationEncoder` (Windows), `VaapiEncoder` (Linux) | encoder |
| `PacketRing` | Timestamped H.264 packets, aligned on keyframes (IDR) | encoder → writer |
| `Mp4Writer` | Minimal ISO-BMFF muxer (`ftyp`, `moov`, `mdat`), written as `.tmp` then renamed | writer |
| `PerfGuard` | Monitors the game's fps and the module's cost on the main thread; pauses or disables | main |

The singleton is registered by the extension (`Engine.register_singleton`). The SDK finds it with `Engine.has_singleton("PlaytrailVideo")` then `Engine.get_singleton(...)`: no hard reference, so no loading failure when the folder is excluded from the build.

## 3. Capture

### 3.1 Vulkan rendering (Forward+ and Mobile)

The root viewport is a `RenderingDevice` texture. Godot offers `RenderingDevice.texture_get_data_async()`, which V0 measures. What the Godot 4.6 code shows (`RenderingDevice::_stall_for_frame`):

- the GPU → staging memory copy is recorded in the current frame;
- two frames later, **on the render thread**, Godot waits for the frame's fence, then **copies the whole image row by row** from staging memory into a reused `PackedByteArray`, and calls the callback;
- if the callback keeps a reference to the array, the next frame triggers a full **copy-on-write** of the array, still on the render thread.

At 720p in RGBA8, that is at least one 3.7 MB copy per captured frame on the render thread (two if the array is kept). This is what V0 quantifies.

V0 ruled out this readback: it exceeds the budget (`docs/v0-measurements.md`). **The module captures directly on the GPU**, without going through Godot's copy. The V2 prototype validated this path (`docs/v2-prototype-gpu.md`):

1. The extension creates a few images itself (4 by default) with **linear** tiling, in **CPU-visible** memory, and hands them to Godot with `RenderingDevice.texture_create_from_extension()`. This is the function OpenXR uses; Godot then tracks these images like its own and places the barriers itself.
2. On each capture, on the render thread (`frame_post_draw` signal), a **compute shader** reads the viewport texture, downscales it to the requested size and writes an **NV12** image (BT.709, limited range) into one of these images. It is recorded into Godot's frame through the `RenderingDevice` API: the extension submits nothing to the GPU queue itself.
3. The render thread only pays this recording cost (about 20 µs per capture), then moves on. It never waits for the GPU. The heavy startup work (images, shader compilation, pipeline) is done on a build thread: these `RenderingDevice` functions are protected by a lock in Godot, not reserved to the render thread.
4. An image is safe to read once Godot has waited for the fence of the frame that wrote it, that is `frame_queue_size` frames later (one more to be safe). A **separate thread** then copies the NV12 image (1.4 MB at 720p) into CPU memory, or will later pass it to the encoder.

Known points:

- The compute shader does not place a "GPU → CPU" barrier (Godot does not offer one). We rely on "coherent" memory and on Godot's fence wait; this is what desktop drivers do in practice, without a formal guarantee from the specification. To be watched with synchronization validation.
- Linear tiling for an `R8` storage image must be supported by the GPU; otherwise the module is unavailable.
- The output size is fixed at startup. A resized viewport keeps its aspect ratio in the output, with black bars.
- Shutdown waits for the GPU to be idle (`vkDeviceWaitIdle`) just before Godot does so itself, then frees the images.
- If the game uses a separate render thread (`rendering/driver/threads/thread_model`), the whole path runs on that thread: the code never assumes it is on the main thread.

Planned evolution: the same image could be shared **without any CPU copy** with the encoder (DMA-BUF to VA-API on Linux, shared memory to Media Foundation on Windows).

For the record, path A (NV12 shader then readback by Godot) still left two 1.4 MB copies on the render thread.

### 3.1 bis Direct3D 12 (Windows)

Since Godot 4.6, **new Windows projects use Direct3D 12** by default; Vulkan remains available through a setting. Done in V6 (`docs/v6-capture-d3d12.md`) with the same method: only the images change (`CaptureImages` interface). In D3D12, they are `R8` textures in video memory, created for simultaneous access (Godot does not place barriers on them). The reader thread copies them into a buffer in system memory with its own copy queue, then reads that buffer; as a fallback, a custom heap in system memory read with `ReadFromSubresource` (slow on a discrete card). Passing frames directly to the hardware encoder, without a CPU copy, remains a possible optimization.

### 3.2 Compatibility rendering (OpenGL)

Classic asynchronous readback, done in V11 (`docs/v11-capture-opengl.md`):

- at the end of the frame, on the thread that owns the GL context, a downscaled copy with `glBlitFramebuffer`, then `glReadPixels` into a *pixel buffer object* with a fence (`glFenceSync`);
- a later frame maps the buffer if the fence has passed, without waiting (`glClientWaitSync` with a zero timeout);
- the reader thread converts to NV12 on the CPU;
- Godot's OpenGL state is saved and restored around each intervention.

The cost on the render thread is still to be measured on a real GPU.

### 3.3 Size and frame rate

- The capture size comes from the settings (720p by default), whatever the game's resolution: downscaling is done on the GPU, keeping the aspect ratio (black bars if needed).
- The frame rate (30 fps by default) is kept by the module's own clock: with the game at 60 fps, we capture every other frame; if the game drops below the capture rate, we capture every frame and the timestamps follow real time.

## 4. H.264 encoding

Common to both systems:

- Main or Constrained Baseline profile, capped bitrate (CBR or VBR with a cap, 3 Mbit/s by default at 720p30);
- **one keyframe every 2 s**, so that a clip can start less than 2 s before the requested instant;
- no B-frames (simpler latency and muxing);
- NV12 input.

### 4.1 Windows: Media Foundation

- `MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, …)` picks the hardware encoder (NVIDIA, AMD, Intel). Failing that, Microsoft's H.264 software encoder, shipped with Windows: no dependency or license to manage.
- Hardware MFTs are asynchronous (`METransformNeedInput` / `METransformHaveOutput`): they are driven from the encoder thread only.
- "N" editions of Windows do not have Media Foundation: the module then becomes unavailable, with a warning.

### 4.2 Linux: VA-API

Done in V8 (`src/vaapi_encoder.*`):

- `libva` (MIT) is loaded **dynamically** (`dlopen("libva.so.2")`, `libva-drm.so.2`) and never unloaded: no dependency at launch, and the module becomes unavailable if it is missing. Its messages are silenced (rule 1 in `AGENTS.md`). The headers come from the `thirdparty/libva` submodule (2.22.0), for compilation only.
- Opens `/dev/dri/renderD128` (then the following ones) until the first GPU that encodes H.264: `Main` profile, then `High`, then `ConstrainedBaseline`, with `VAEntrypointEncSlice` or `EncSliceLP` (low power, Intel), 4:2:0 format, constant bitrate (`CBR`, otherwise `VBR`). NVIDIA GPUs do not encode through VA-API: the module is unavailable there.
- The check (`is_available`) opens the GPUs and loads the VA driver once, on the main thread, then keeps the answer for the session; the encoder opens its own connection on the encoder thread.
- The module writes the SPS and PPS itself (Main, High or Constrained Baseline, POC type 2 without B-frames, BT.709 colors in the VUI) and passes them to the driver when it accepts them (*packed headers*); otherwise the driver writes its own. The slice headers are the driver's.
- One keyframe every 2 s, a single reference frame (the previous one). Up to 4 frames in flight on the GPU: the encoder collects the finished ones without waiting (`vaSyncBuffer` with a zero timeout, or the surface status), and only waits for the oldest one, on its own thread, if all 4 are taken.
- Frame upload: directly into the surface if the driver lets it be mapped (`vaDeriveImage`), otherwise through an intermediate image (`vaPutImage`).
- **No fallback software encoder in v1** (decision Q2): without VA-API, the module is unavailable. Cisco's OpenH264 remains possible after v1.

## 5. Ring buffer and clips

- `PacketRing` keeps the packets of the last `buffer_seconds` seconds (30 by default), plus a margin back to the previous keyframe.
- `save_clip(seconds)` freezes the range `[now − seconds, now]`, moves back to the previous keyframe, copies the relevant packets (not frames) and hands the writing to the writer thread. It returns the path of the upcoming file **immediately**; `clip_saved` is emitted when the file is complete and renamed.
- **Segment mode**: when `segment_seconds > 0`, every `segment_seconds` seconds, the module writes a file with the **complete** groups of pictures encoded since the previous segment, and emits `clip_saved` (with `reason` = `"segment"`).
  - Segments are contiguous, without overlap: each one starts on the keyframe where the previous one stopped, and its last frame lasts until that keyframe.
  - The first segment can be shorter (a single complete group of pictures at the first deadline).
  - On stop or shutdown, the current segment (at most `segment_seconds` + 2 s) is lost: we do not wait for the encoder.
  - The buffer then keeps at least two segments plus 4 s, so that a writer thread running late loses nothing.
- File names are timestamped and contain no personal data. The file is written as `.tmp` then renamed: a visible `.mp4` file is always complete.
- Capped disk space (`max_disk_mb`): beyond it, the module refuses new clips (and reports it); it never deletes a clip that has not been uploaded yet. At startup, it removes orphaned `.tmp` files.

The MP4 muxer is written in the repository (`src/packet_ring.cpp`, a few hundred lines: `ftyp`, `moov` with `avcC`, then `mdat`). The `moov` is placed before the data, so that the clip can play while it downloads. Frame durations come from the capture times: an irregular frame rate stays accurate.

Implementation details (V7):

- The buffer keeps **whole groups of pictures** (one keyframe every 2 s). The oldest one goes when the next keyframe leaves the window, or when the memory cap is reached (twice what the bitrate cap allows, at least 64 MB).
- The encoder runs on the capture's reader thread. It turns each frame into an MP4 sample (4-byte sizes, SPS and PPS set aside for the `avcC` box).
- Frames dropped by the capture are counted on that same thread: the render thread never takes the buffer lock.
- A clip is built in memory (a few MB), then written in 256 KB chunks: `stop()` abandons it between two chunks.
- The clip times (`start_ticks_msec`, `end_ticks_msec`) are converted from the capture clock to the `Time.get_ticks_msec()` clock.
- For tests, a **test encoder** (`PcmTestEncoder`) produces valid H.264 without any dependency: keyframes in I_PCM (raw pixels), intermediate frames entirely "skipped". It is never used in a game.

## 6. Safeguards

### 6.1 Errors

- Every public entry point and every callback is wrapped: an error switches the module to the `DISABLED` state with a reason, emits `status_changed`, and a **single** `push_warning("PlaytrailVideo: …")`.
- The module is compiled without C++ exceptions crossing the API (COM and libva calls are checked one by one).
- No error goes through `ERR_PRINT` / `push_error`: a playtest must not fill the studio's error logs, nor the errors captured by the SDK.

### 6.2 Performance

The guard runs on the main thread (scene tree `process_frame` signal). It decides in half-second slices:

- **Game fps drop (decision Q4).** Below the threshold for 3 s, the capture **pauses** (`STATUS_PAUSED`), so as not to skew the playtest's measurements. It resumes after 5 s above the threshold. Three pauses are allowed per session; a fourth drop stops recording for the session (`STATUS_DISABLED`).
- **The threshold.** It is `min_game_fps`, or in automatic mode 90% of the game's target frame rate (`Engine.max_fps`, otherwise the screen's refresh rate, otherwise 60), without going below 30 when the target allows it.
- **Module cost.** On the render thread, the average time per frame is measured by the capture itself. Above 0.1 ms for 5 s, the capture takes every other frame; if that is not enough, recording stops for the session.
- **Dropped frames.** Frames dropped by the capture (encoder running late) are counted in the clips' `dropped_frames`.

### 6.3 Shutdown

- `stop()` and the game's shutdown set a stop flag and wake the threads.
- **Bounded waits.** On shutdown, we wait at most 200 ms for the writer thread and the capture's reader thread (`join_with_timeout`, `src/thread_util.h`). In practice, they return within a few milliseconds: the test of shutting down while a 720p clip is being written measures 63 to 75 ms between `quit()` and the end of the process, Godot's shutdown included.
- **Clip in progress.** It is abandoned between two 256 KB chunks; the `.tmp` will be removed on the next launch.
- **Blocked thread.** A thread that is still blocked (driver, disk) is **detached**. Everything it uses stays in memory: the writer thread's shared state, and the whole backend for the capture. The library is pinned as soon as it is loaded (`GetModuleHandleEx(GET_MODULE_HANDLE_EX_FLAG_PIN)` on Windows, `RTLD_NODELETE` on Linux), so that its code is never unloaded from under it.
- **Exceptions to the rule.** Two waits remain full waits (no timeout), but they are short and bounded by nature: the end of the shader compilation, if the game quits during the 0.1 s of capture startup, and `vkDeviceWaitIdle`, which Godot does right after anyway.

## 7. Activation and privacy

The module is generic: it knows nothing about Playtrail, sessions or consent. The three activation conditions are checked by **the SDK**, which only calls `start()` if they are all met. The module adds two default protections (decision Q3):

- it refuses to start if the `playtest` feature tag is missing (`OS.has_feature`), unless the game explicitly disables this in the settings (`required_feature = ""`) for use outside playtests;
- it refuses to start in the editor, unless explicitly configured.

## 8. Build and versions

- `godot-cpp` as a submodule, compiled against the **Godot 4.6** API (the oldest supported); the `.gdextension` declares `compatibility_minimum = "4.6"`. The CI loads the extension in 4.6 and 4.7.
- SCons, like godot-cpp. Targets: `windows.x86_64` (MSVC) and `linux.x86_64` (GCC, old glibc for compatibility).
- Libraries shipped in `addons/playtrail_video/bin/`, as `template_debug` and `template_release`.

## 9. What stays outside the module

- Uploading the files, retries and deletion after upload: the SDK, through its on-disk queue.
- Attaching a clip to the session and the tester: the Playtrail SDK and platform.
- Sound.
