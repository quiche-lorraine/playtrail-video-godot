# Integrating the module into a game

## 1. Copy the addon

Copy `addons/playtrail_video/` (with `bin/`, taken from the release archive) into the project. Nothing else to enable: the extension loads at startup and registers the `PlaytrailVideo` singleton.

On the **very first** opening of the project in the editor after adding it, the editor may crash while closing. This is a Godot defect that affects any GDExtension and does not affect the game: see `docs/development.md`.

## 2. Two export presets

In *Project > Export*, for each platform:

| Preset | Feature tags (*Features*) | Export filter (*Resources > Filters to exclude*) |
|---|---|---|
| **Playtest** | `playtest` | (none) |
| **Release** | (none) | `addons/playtrail_video/*` |

- The **Playtest** build contains the module and the `playtest` tag: the module agrees to start.
- The **Release** build contains neither the `.gdextension` nor the libraries: **the published game contains no native code from the module**, and `Engine.has_singleton("PlaytrailVideo")` is `false` there.

**Checking a Release build**:

- no `libplaytrail_video.*` file must be next to the executable (Godot copies the libraries of exported GDExtensions there):

  ```bash
  ls build/release/ | grep -i playtrail_video
  ```

  The command must print nothing.
- in the exported game, `Engine.has_singleton("PlaytrailVideo")` must be `false`.

## 3. With Playtrail

Nothing else to do: the Playtrail SDK (from the release after 0.13.0) detects the module and only calls `start()` if all three conditions are met.

1. The build is a playtest build.
2. The studio has enabled video for this playtest, in the dashboard (clip duration, triggers).
3. The tester is identified and has accepted video.

The SDK calls `save_clip()` when the F8 form opens (the clip is only sent if the feedback is submitted) and on the first occurrence of an error (at most one clip per clip duration); it uses segments if the studio asked for them. It sends the clips to the platform, then deletes them. A crash produces no clip: the process stops before the module writes; only segments keep the end of an interrupted session.

The studio watches the clips on the session page (each in its place on the timeline) and on the feedback page. The exchange format between the SDK and the platform is documented by the Playtrail platform.

## 4. Without Playtrail

The API is described in `docs/api.md`. The essentials:

```gdscript
var video: Object = null

func _ready() -> void:
    if Engine.has_singleton("PlaytrailVideo"):
        video = Engine.get_singleton("PlaytrailVideo")
        video.clip_saved.connect(func(path: String, info: Dictionary) -> void: print("clip: ", path))
        video.start() # refused without the "playtest" tag, and in the editor

func _on_bug_reported() -> void:
    if video and video.is_available():
        video.save_clip(20.0, "bug")
```

The game sends the files and deletes them: the module sends nothing over the network.

The `demo/clip_demo/` scene shows the complete usage (F8). In a debug build, `godot --path . -- --test-encoder` runs it with the internal test encoder (useful on a machine without a supported GPU or encoder).

## 5. What works today

| | Windows x86_64 | Linux x86_64 |
|---|---|---|
| Vulkan capture (Forward+, Mobile) | yes | yes |
| Direct3D 12 capture | yes (verified in CI on WARP and on an NVIDIA GPU) | — |
| Compatibility capture (desktop OpenGL) | yes | yes |
| H.264 encoder | Media Foundation: software encoder verified in CI, clip verified on an NVIDIA machine; AMD and Intel to be tested | VA-API (Intel, AMD): written, to be tested on hardware; unavailable on NVIDIA |

On Linux, without VA-API able to encode H.264 (no libva, NVIDIA GPU, machine without a GPU), the module reports `STATUS_UNAVAILABLE` with the reason: it does nothing, without error. On Windows, it also reports `STATUS_UNAVAILABLE` on an "N" edition without Media Foundation.

On Windows, the module records with all three of Godot's rendering drivers: Direct3D 12 (the default for new projects since Godot 4.6), Vulkan and OpenGL (Compatibility).
