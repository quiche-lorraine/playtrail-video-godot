# Plan v1

Tickets are done **in order**, with one `feature/...` branch and one PR each. A ticket is finished when its CI is green and its acceptance criteria are checked. Tickets marked ⏸ are waiting for validation. The decisions taken are at the end of the document.

## V0 — Capture measurement prototype

**Goal**: find out, before anything else, whether Godot's asynchronous readback of the viewport stays within the budget of 0.1 ms per frame on the main thread.

- Scene `demo/v0_capture_bench/` (Forward+, 1280×720), in GDScript, that alternates phases without and with capture (A/B).
- Readback with `RenderingDevice.texture_get_data_async()` at 30 fps.
- Three modes: `discard` (the callback drops the image: lower bound), `handoff` (a thread keeps the image as an encoder would: real case), `gpucopy` (GPU copy only, no readback: control).
- Per-frame measurements: request call, callback, render window (`frame_pre_draw` → `frame_post_draw`), total busy time. Mean and p95.
- Script `tools/v0/run_bench.sh` + `tools/v0/analyze.py`, usable on any machine.
- On Godot 4.6 and 4.7.

**Output**: `docs/v0-measurements.md`. **Done**: the budget is exceeded, path B (direct capture on the GPU) is chosen.

## V1 — Extension skeleton, CI and releases

- `godot-cpp` as a submodule, compiled against the 4.6 API; SCons; `src/`; `addons/playtrail_video/playtrail_video.gdextension` (`compatibility_minimum = "4.6"`).
- `PlaytrailVideo` singleton registered, which only answers `get_status() == UNAVAILABLE`.
- GitHub Actions CI: Windows x86_64 (MSVC) and Linux x86_64 builds, `template_debug` and `template_release`; headless tests that load the extension in **4.6 and 4.7**.
- `.gitattributes` (`export-ignore`) checked: the archive only contains `addons/playtrail_video/`.
- release-please from `main`; the release archive is attached to the GitHub release.

**Acceptance**: the CI produces both libraries and the archive; an empty project without the folder starts without errors; with the folder, `Engine.has_singleton("PlaytrailVideo")` is true.

## V2 — Prototype of direct capture on the GPU (path B)

Decided after V0 (`docs/v0-measurements.md`): Godot's asynchronous readback exceeds the budget. Before writing the API, we check that path B holds.

- In C++, in the extension: get the `VkDevice`, the `VkQueue` and the viewport's `VkImage` (`RenderingDevice.get_driver_resource`).
- After the frame (`frame_post_draw`), submit our own command: barrier on the image, copy (then downscale and NV12 through a compute shader) into a CPU-visible buffer, barrier back.
- Wait for the fence and read the buffer on a separate thread.
- Check the image layout and the queue sharing on 4.6 and 4.7, with a single render thread and then a separate one.
- Measurement with the V0 scene, plugged into the extension.

**Output**: `docs/v2-prototype-gpu.md` with the figures. **Stop and validate**: if path B fails or exceeds the budget, we stop to decide before going further.

**Done**: path B stays within the budget in the container (software Vulkan), then on a real GPU (NVIDIA, see `docs/v4-capture-vulkan.md`).

## V3 — Public API and state machine

- The API validated on 2 December 2026 (`docs/api.md`).
- States `UNAVAILABLE`, `IDLE`, `RECORDING`, `PAUSED`, `DISABLED`, transitions, `status_changed`, single warning.
- `save_clip()` returns its path immediately, and a writer thread emits `clip_saved` or `clip_failed`. The real MP4 comes in V7.
- Settings validated and bounded (out-of-range values clamped to the bounds, with a warning).
- Protections (Q3): refusal without the `playtest` tag and in the editor, unless explicitly configured.
- Fake source and encoder for tests (solid-color frames, synthetic "packets").

**Acceptance**: headless tests of every transition, including injected errors; no errors in the output, a single warning per session.

## V4 — Vulkan capture

- Path B, starting from the V2 prototype.
- Downscale to 720p (aspect ratio kept) and NV12 conversion on the GPU (compute shader).
- `FramePool` with fixed slots; dropped frames counted, never any waiting.
- Separate render thread supported.
- Built-in measurement of the cost on the main thread and the render thread; the V0 measurement scene is reused with the extension.
- No hitch at startup (noted in V2: ≈ 0.1 s): shader shipped precompiled as SPIR-V or compiled on a separate thread, resources created over several frames.
- Black bars when the viewport's aspect ratio differs, and support for a resized viewport.
- Removal of the internal `_probe_*` functions from V2.

**Acceptance**: less than 0.1 ms per frame on average on the main thread on the reference machine, under 4.6 and 4.7, including the startup frame; NV12 images checked (comparison with a reference capture); no errors from the Vulkan validation layers.

**Done** (`docs/v4-capture-vulkan.md`): about 10 µs per frame on average, 0.4 ms at worst including startup, PSNR of 39.2 dB, no validation errors, measured with llvmpipe. On a real GPU (RTX 5060 Ti, Windows): **3.4 µs per frame on average**, 128 µs at worst, no deviation on the main thread.

## V5 — Windows encoder (Media Foundation)

- Enumeration of hardware MFTs, fallback to the Windows software encoder.
- Asynchronous and synchronous MFTs, NV12, capped bitrate, IDR every 2 s, no B-frames.
- Cleanly unavailable on "N" editions or without an encoder.

**Acceptance**: valid H.264 stream (checked by decoding in CI), on at least one hardware encoder tested by hand and on the software encoder in CI.

**Partly done**: in Windows CI (Godot 4.6.3 and 4.7.2), the Windows **software** encoder encodes all the synthetic frames (207 out of 207, 4 to 5 ms per frame on its thread), as H.264 Main profile 1280×720, and `ffmpeg` decodes the clips without errors. **The hardware encoder still has to be tested by hand** (NVIDIA, AMD, Intel), since its asynchronous driving cannot run in CI without a GPU.

First try on a real machine (2 December 2026; RTX 5060 Ti, Windows 11, Godot 4.6.3, Vulkan rendering): the demo records, F8 writes the clip, and the clip plays in VLC. The demo then shows `mf_hardware`: it is indeed NVIDIA's hardware encoder. But a 20 s clip requested lasted 31.9 s: this encoder ignores the GOP size (`AVEncMPVGOPSize`) and emits almost no IDR frames, so the clip starts much earlier. Fixed by requesting a keyframe every 2 s (`AVEncVideoForceKeyFrame`); the CI now checks the gap between keyframes in the clips. **To be checked again on that machine.**

## V6 — Direct3D 12 capture

Added on 2 December 2026 (Q5): since Godot 4.6, new Windows projects use Direct3D 12 by default.

- Same method as V4: a shareable resource created by the extension (`ID3D12Resource`), handed to Godot through `texture_create_from_extension()`, written by the NV12 shader.
- Handoff to Media Foundation without a CPU copy (resource opened by D3D11, `IMFDXGIDeviceManager`).
- Same budget, same protections as V4.

**Acceptance**: as V4, under Direct3D 12; clip checked on at least one hardware encoder tested by hand.

**Done in CI** (`docs/v6-capture-d3d12.md`): on WARP (Windows' software GPU), PSNR of 41.6 dB against Godot's capture, no dropped frames, and a clip from the default pipeline decoded without errors, on 4.6.3 and 4.7.2. Deviation from the plan: the frames go through the CPU (reader thread) before Media Foundation, as with Vulkan; the zero-copy handoff remains a possible optimization. On a real machine (RTX 5060 Ti): 3.4 to 3.7 µs per frame on the render thread and PSNR of 35.8 dB, but 17 ms per frame for the CPU readback on the reader thread; with a copy queue, 0.26 to 0.42 ms.

## V7 — Ring buffer, MP4 muxer and `save_clip`

- `PacketRing` (30 s by default), alignment on IDRs.
- Minimal MP4 muxer, writing as `.tmp` then renaming, writer thread.
- `save_clip(seconds)` and `clip_saved`; disk space cap; cleanup of orphaned `.tmp` files.

**Acceptance**: a 10 s clip requested after 60 s of play lasts between 10 and 12 s, plays in a standard player and passes a validation (`ffprobe` in CI, a test tool only, not shipped).

**Done before V5** (decision of 2 December 2026: V5 cannot be tested in the Linux container). Tested with a dependency-free test encoder (I_PCM) and synthetic frames: a requested 6 s clip lasts 6.93 to 7.00 s, the whole buffer (10 s) 11.0 s. `ffprobe` and `ffmpeg` read and decode them without errors, in CI as well as locally. The complete pipeline (Vulkan capture, test encoder, MP4) has been checked on the game's rendering.

## V8 — Linux encoder (VA-API)

- `libva` loaded dynamically, choice of device and entry point, writing of the H.264 headers.
- Cleanly unavailable without VA-API or without an H.264 profile.

**Acceptance**: valid stream on Intel (iHD) and AMD (Mesa) tested by hand; in CI, the "unavailable" path is tested.

**Partly done**: the encoder is written (`src/vaapi_encoder.*`, `docs/architecture.md` §4.2), and it is the default encoder on Linux. In CI, without a GPU, `tests/test_vaapi.gd` checks the "unavailable" path (a reason, a single warning, `start()` refused). The SPS and PPS written by the module are read without errors by ffmpeg (Main, High, Constrained Baseline, 720p and 1080p). **Still to be tested by hand on Intel and AMD**: the same script records a real clip there (`docs/development.md`).

## V9 — Performance and shutdown safeguards

- `PerfGuard`: main thread budget, game fps drop: pause then automatic resume, and stop for the session after three stops (Q4).
- Shutdown without blocking: stop flag, bounded wait, detached threads, pinned library.

**Acceptance**: shutdown test during encoding and while a clip is being written, with no measurable wait; simulated fps drop test.

**Done**: `tests/test_guard.gd` (three pauses and resumes, then stop for the session at the fourth drop) and `tests/test_shutdown.gd` (63 to 75 ms between `quit()` and the end of the process while a 720p clip is being written, Godot's shutdown included), on 4.6.3 and 4.7.2. The cost guard has been checked on real rendering (`tools/v9/cost_guard.gd`, lowered budget): frame rate halved, then stop.

## V10 — Segment mode

- `segment_seconds`: successive files cut on IDRs, with `clip_saved` for each one.

**Done**: `tests/test_segments.gd`. With 4 s segments over 13 s of recording, we get three files (2 s, then about 4 s, then about 4 s), contiguous to within 1 ms, valid and decoded without errors by `ffprobe` and `ffmpeg`, on 4.6.3 and 4.7.2.

## V11 — Compatibility capture (OpenGL)

- PBO + `glFenceSync`, downscale with `glBlitFramebuffer`, NV12 conversion.
- Cost measurement with the measurement scene in Compatibility.

**Done** (`docs/v11-capture-opengl.md`): capture, conversion and clip checked under Mesa llvmpipe, PSNR of 36.7 dB against Godot's capture, on 4.6.3 and 4.7.2. **The cost on the render thread could not be measured**: with a software GPU, the copy happens on that thread. Measurement to be done on a real GPU.

## V12 — Demo, integration and documentation

- Demo scene: a minimal game where F8 records a clip.
- `docs/api.md`, `docs/integration.md`: "Playtest" and "Release" export presets, export filter, check that the Release build contains no native code.
- License documentation (Media Foundation, libva, and OpenH264 if chosen).

**Done**:
- `demo/clip_demo/` is the project's main scene; F8 saves a clip.
- `docs/integration.md` covers the presets, the export filter, checking a Release build and the status per platform; `docs/licenses.md` covers the licenses.
- The `_test_*` functions, the fake backend, the synthetic source and the test encoder are only compiled in `template_debug` builds.

## After v1

- Fallback software encoder on Linux (Cisco's OpenH264), if the need is confirmed.

## Outside this module

- **Playtrail SDK**: detects the module, calls `start()` when the three conditions are met, calls `save_clip()` on F8 feedback and on errors, uploads the clips and deletes them after upload.
- **Playtrail platform**: enables video per playtest, lists video in what is collected, receives, stores and retains the clips.

## Decisions

Taken on 2 December 2026.

- **Q2 — Software encoder on Linux. Decided: no fallback in v1.** Without VA-API, the module is unavailable. OpenH264 (Cisco's binary loaded at runtime) remains possible after v1, if the need is confirmed.
- **Q3 — Default protections. Decided: yes.** Refusal to start without the `playtest` tag and in the editor, unless explicitly configured.
- **Q4 — Fps drop. Decided: pause and automatic resume**, with at most three stops per session before the final stop.
- **Plan after V0. Decided: direct capture on the GPU (path B)**, with the V2 prototype before the API.
- **Vulkan-Headers dependency. Decided: accepted.** Official Khronos headers (Apache-2.0, some files Apache-2.0 or MIT), as a submodule, used only at compile time, absent from the published archive.
- **Q5 — Direct3D 12. Decided: one ticket after the Vulkan capture** (V6, after the Media Foundation encoder it depends on).
- **GDScript API. Validated as is** (`docs/api.md`).
- **Default settings. Validated**: 720p, 30 fps, 3 Mbit/s at most, 30 s in memory, 500 MB at most on disk; 20 s clips on the SDK side.
- **Release 0.1.0. Wait for an encoder**: the release PR stays open until the module actually records on at least one platform.
- **V5. Developed and checked with the Windows CI** (Windows software encoder); the hardware encoder will be tested by hand.
- **Ticket order. V7 before V5**: V5 (Windows) cannot be tested in the Linux container; it waits for a Windows machine.
- **Measurement on a real GPU. Later**: noted as to do in `docs/v2-prototype-gpu.md` and `docs/v4-capture-vulkan.md`. Done on 2 December 2026 for Vulkan on NVIDIA (`docs/v4-capture-vulkan.md`); AMD, Intel and OpenGL remain.
