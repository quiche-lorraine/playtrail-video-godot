# GDScript API of the module

> **Status: approved on 2 December 2026, implemented in ticket V3.** Any new public method, property or signal goes through a proposal first.

The API is deliberately minimal: start, stop, save a clip, know the state. The module knows nothing about Playtrail; the SDK (or the game) decides when to call `start()`.

## Access

A singleton registered by the extension, with no autoload and no class to reference:

```gdscript
if Engine.has_singleton("PlaytrailVideo"):
    var video := Engine.get_singleton("PlaytrailVideo")
```

When `addons/playtrail_video/` is excluded from the build, `has_singleton` returns `false` and nothing else changes: no script mentions the type, so there is no parse error.

## Methods

| Method | Return | Description |
|---|---|---|
| `get_status()` | `int` (`Status`) | Current state. |
| `get_status_reason()` | `String` | Human-readable reason for the last switch to `UNAVAILABLE` or `DISABLED` (for the SDK's logs), empty otherwise. |
| `start(settings: Dictionary = {})` | `Error` | Starts capture and encoding. `OK`, or `ERR_UNAVAILABLE` (no encoder, unsupported renderer, missing `playtest` tag…), or `ERR_ALREADY_IN_USE`. Does not block: the encoder is opened on its own thread, and a failure arrives through `status_changed`. |
| `stop()` | `void` | Stops everything, without waiting for the encoder. The buffer is emptied; a clip being written is abandoned. |
| `save_clip(seconds: float = 0.0, reason: String = "")` | `String` | Requests a clip of the last `seconds` seconds (0 = the whole buffer). Returns **immediately** the absolute path of the future file, or `""` if nothing is being recorded. The file only exists once `clip_saved` is emitted. `reason` is a short free-form label (`"feedback"`, `"error"`, `"crash"`, `"manual"`…), included in the clip info and the file name (characters `[a-z0-9_-]`, 32 at most). |
| `get_settings()` | `Dictionary` | Effective settings, after clamping. |

## Signals

| Signal | Description |
|---|---|
| `clip_saved(path: String, info: Dictionary)` | The file is complete. Emitted on the main thread. |
| `clip_failed(path: String, reason: String)` | The requested clip will not be written (disk full, cap reached, stop). The SDK can forget this path. |
| `status_changed(status: int, reason: String)` | State change. |

`info` contains:

| Key | Type | Description |
|---|---|---|
| `reason` | `String` | The label passed to `save_clip`. |
| `duration` | `float` | Actual duration, in seconds (starts on a keyframe, so up to 2 s more than requested). |
| `start_ticks_msec`, `end_ticks_msec` | `int` | Start and end of the clip on the `Time.get_ticks_msec()` clock, so the caller can place it in its own timeline. |
| `width`, `height`, `fps` | `int` | Effective format. |
| `bytes` | `int` | File size. |
| `dropped_frames` | `int` | Frames lost during the clip (encoder lagging, pause after an fps drop). |
| `encoder` | `String` | `"mf_hardware"`, `"mf_software"`, `"vaapi"`, … |

## States (`Status`)

| Value | Name | Meaning |
|---|---|---|
| 0 | `UNAVAILABLE` | The module cannot record on this machine or this build (no encoder, unsupported renderer, missing `playtest` tag). |
| 1 | `IDLE` | Ready, not started. |
| 2 | `RECORDING` | Capture and encoding in progress. |
| 3 | `PAUSED` | Capture suspended by the performance safeguard (decision Q4 in `docs/plan-v1.md`). |
| 4 | `DISABLED` | An error disabled recording for the session. `start()` returns `ERR_UNAVAILABLE` until the game is launched again. |

The constants are exposed on the singleton (`video.STATUS_RECORDING`), and `is_available()` (`get_status() != UNAVAILABLE and get_status() != DISABLED`) saves the SDK from having to know them.

## Settings of `start()`

All keys are optional; an out-of-range value is clamped to the range (a single warning).

| Key | Default | Range | Description |
|---|---|---|---|
| `height` | 720 | 240–1080 | Capture height; the width follows the viewport's aspect ratio (rounded to an even number). |
| `fps` | 30 | 10–60 | Capture frame rate. |
| `max_bitrate_kbps` | 3000 | 500–8000 | Bitrate cap. |
| `buffer_seconds` | 30 | 5–120 | Duration kept in memory. |
| `segment_seconds` | 0 | 0 or 2–60 | Segment mode (0 = disabled): one file every `segment_seconds` seconds, contiguous with the previous one, announced by `clip_saved` with `reason` = `"segment"`. Clips from `save_clip()` remain possible at the same time. |
| `output_dir` | `user://playtrail_video` | — | Clip folder. |
| `max_disk_mb` | 500 | 50–5000 | Beyond this, `save_clip` fails (`clip_failed`). |
| `min_game_fps` | 0 (auto) | 0–240 | Fps drop threshold; 0 = 90% of the game's target frame rate (`Engine.max_fps`, otherwise the screen's refresh rate, otherwise 60), at least 30 when the target is above 33 fps. Below the threshold for 3 s: pause; above it for 5 s: resume; on the fourth drop of the session: `DISABLED`. |
| `required_feature` | `"playtest"` | — | Required feature tag (`OS.has_feature`); `""` for use outside playtests. Decision Q3 in `docs/plan-v1.md`. |
| `allow_in_editor` | `false` | — | Allow recording in the editor. Decision Q3 in `docs/plan-v1.md`. |

No sound setting: there is no sound.

## Example: what the SDK would do

```gdscript
var _video: Object = null

func _maybe_start_video() -> void:
    if not Engine.has_singleton("PlaytrailVideo"):
        return
    if not (_playtest_video_enabled and _consent == "identified" and _video_consented):
        return
    _video = Engine.get_singleton("PlaytrailVideo")
    _video.clip_saved.connect(_on_clip_saved)
    _video.start({"buffer_seconds": _playtest_video_buffer_seconds})

func _on_feedback_submitted(feedback_id: String) -> void:
    if _video and _video.get_status() == _video.STATUS_RECORDING:
        var path: String = _video.save_clip(20.0, "feedback")
        if path != "":
            _pending_clips[path] = {"ref": feedback_id}
```

## Deliberately outside the API

- No network upload, no file deletion: that is the caller's job.
- No capture of a viewport other than the main window (may come later).
- No sound, no still screenshots (the SDK already does that for F8).

## Implementation status

- **V3**: the API, the state machine, the settings, the protections and asynchronous clip writing are in place and tested (`tests/test_api.gd`) with a fake backend reserved for tests. Without an encoder, the module reports `STATUS_UNAVAILABLE` ("no H.264 encoder in this version of the module") and `start()` returns `ERR_UNAVAILABLE`.
- **V4**: Vulkan capture. **V11**: Compatibility capture (desktop OpenGL). **V7**: ring buffer and real MP4 files (verified with a test encoder).
- **V5**: Media Foundation encoder. **On Windows, the module records** (Direct3D 12, Vulkan or OpenGL capture, chosen according to the game's renderer). Verified end to end on an NVIDIA machine (Vulkan and Direct3D 12 capture, hardware encoder `mf_hardware`, clip played by VLC); AMD and Intel remain to be tested.
- **V6**: Direct3D 12 capture, verified in CI on WARP and on an NVIDIA GPU. **V8**: VA-API encoder on Linux (Intel, AMD), written and verified in CI for the "unavailable" case, to be tested on hardware.
- **V10**: segment mode.
- **V9**: the `PAUSED` state is driven by the performance safeguard (game fps drop, module cost), and shutdown never waits more than 200 ms for a module thread.
- The `_test_*` functions (tests and measurements) only exist in `template_debug` builds.
- A single warning per session, whatever the number of problems: the reason remains readable through `get_status_reason()`.
- File names: `clip_<YYYYMMDD-HHMMSS UTC>_<4 hexadecimal digits of the session><number>_<reason>.mp4`.
