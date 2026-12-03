# Licenses

The module is under the **MIT** license (`LICENSE`, copied to `addons/playtrail_video/LICENSE`).

## What ships in `addons/playtrail_video/`

| Component | License | Note |
|---|---|---|
| Module code (`src/`) | MIT | |
| godot-cpp (statically linked) | MIT | `godot-cpp` submodule, version 10.0.0; its license notice ships in `addons/playtrail_video/THIRD_PARTY_NOTICES.md` |

Nothing else is linked into the module.

## What the module uses on the machine, without shipping it

| Component | License | Note |
|---|---|---|
| Vulkan loader | — | Godot's, loaded at runtime |
| OpenGL | — | Godot's context, functions loaded at runtime |
| Media Foundation (V5) | Windows component | the vendor's hardware encoder, or Windows' software encoder; absent from "N" editions |
| libva (V8) | MIT | loaded dynamically if present; the VA-API driver is the system's |

The module **contains no H.264 encoder of its own**: it relies on those of the system (Windows) and of the graphics driver (Linux). It contains neither x264 nor FFmpeg (rule 3 of `AGENTS.md`).

## Only for building or testing

| Component | License | Note |
|---|---|---|
| Vulkan-Headers (Khronos) | Apache-2.0 (some files Apache-2.0 or MIT) | `thirdparty/vulkan-headers` submodule, headers only, nothing shipped |
| libva headers (Intel) | MIT | `thirdparty/libva` submodule (2.22.0) and `thirdparty/libva-generated/va/va_version.h`, generated from its template; headers only, nothing shipped |
| SCons | MIT | build tool |
| FFmpeg (`ffprobe`, `ffmpeg`) | LGPL or GPL depending on the distribution | test tools in CI: they check the clips, and are neither linked nor shipped |

## Test encoder

`PcmTestEncoder` (I_PCM keyframes, no compression) is written in the repository. It is only compiled in `template_debug` builds and is never shipped in a release build (verified: no trace of it in `libplaytrail_video.linux.template_release.x86_64.so`).

## OpenH264

Not used (decision Q2). If it ever were, only the binary distributed by Cisco would be loaded, never a build of our own: the patent coverage only applies to that binary.
