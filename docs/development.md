# Development

## Building

Prerequisites: Python 3, SCons 4.11, a C++17 compiler (GCC or Clang on Linux, MSVC on Windows).

```bash
git clone --recursive https://github.com/quiche-lorraine/playtrail-video-godot
scons platform=linux target=template_debug     # or platform=windows, target=template_release
```

The submodules: `godot-cpp`, `thirdparty/vulkan-headers` (official Khronos headers, Apache-2.0, and Apache-2.0 or MIT for some files) and `thirdparty/libva` (libva headers, MIT). These headers are only used for building and are absent from the published archive. The extension does not link against Vulkan: it loads the functions at runtime from the loader already used by Godot.

The library is written to `addons/playtrail_video/bin/`. `godot-cpp` (submodule, version 10.0.0) is compiled against the **Godot 4.6** API (`api_version` in `SConstruct`), and the extension loads in 4.6 and 4.7 (`compatibility_minimum = "4.6"`). The first build of `godot-cpp` takes a few minutes; the `SCONS_CACHE` environment variable enables a cache.

## Testing

```bash
tests/run.sh /path/to/Godot_v4.6.3-stable_linux.x86_64
```

The script checks, in order:

- the extension in the project;
- the API (fake backend);
- MP4 clips (test encoder and synthetic frames);
- segment mode (contiguous files);
- the VA-API encoder: on a machine without VA-API (CI), that it is cleanly unavailable; with VA-API, a real clip;
- the performance safeguard (simulated fps drop);
- shutdown while a clip is being written (less than 1.5 s between `quit()` and the end of the process);
- that a project **without** `addons/playtrail_video/` starts without errors. It fails on the slightest `ERROR` in the output and on more than one warning per session.

Clips are checked with `ffprobe` and `ffmpeg` if they are installed (`apt install ffmpeg`). They are **test tools only**: they are neither linked nor shipped, and their license does not affect the module.

To see a clip of the actual rendering, you need a display and Vulkan:

```bash
xvfb-run -a godot --path . -s res://tools/v7/vulkan_clip.gd -- --mode=render --phase-s=60
```

## Testing VA-API by hand (Linux, Intel or AMD)

CI has no GPU: VA-API encoding can only be checked on a real machine. You need the `vainfo` and `ffmpeg` packages (test tools only), and the GPU's VA driver: `intel-media-va-driver` (iHD) for Intel, `mesa-va-drivers` for AMD.

1. Check that the GPU encodes H.264: `vainfo` must list `VAProfileH264Main` (or `High`, `ConstrainedBaseline`) with `VAEntrypointEncSlice` or `VAEntrypointEncSliceLP`.

   ```bash
   vainfo 2>/dev/null | grep -E "H264.*EncSlice"
   ```

2. Build, then run the test of the encoder alone, on synthetic frames. It must print `VA-API status: 1`, then `CLIP <duration> <path>`, with no `FAIL`:

   ```bash
   scons platform=linux target=template_debug
   ```

   ```bash
   godot --headless --path . -s res://tests/test_vaapi.gd
   ```

3. Check the clip:

   ```bash
   ffprobe -v error -show_entries stream=codec_name,profile,width,height -show_entries format=duration "<clip path>"
   ```

4. The full game: `godot --path .` launches the demo, which records with render capture and VA-API; F8 saves a clip and the printed line ends with `vaapi`.

The module tries the GPUs in the order of `/dev/dri/renderD*`. `LIBVA_DRIVER_NAME` (a libva variable) forces a VA driver if needed.

## Known issue: editor crash on first import

On the **very first** opening of a project that contains the extension (no `.godot/` folder), the editor crashes while closing (`SIGSEGV` in Godot's code). After that, it no longer happens.

- The extension is not the cause: the `godot-cpp` test extension does the same, and `godot-cpp`'s CI ignores this crash for the same reason.
- It affects neither the running game nor an exported game: only the editor, once, on closing, after the import is already done.
- Our CI therefore ignores the exit code of the import, and runs the tests afterwards.

To be followed upstream. Studios are told about it in `docs/integration.md` (section 1).

## CI and releases

- `.github/workflows/ci.yml`: Windows and Linux x86_64 builds, tests on Godot 4.6.3 and 4.7.2 (headless on Linux; Media Foundation and Direct3D 12 on Windows), checking and building the archive (only `addons/playtrail_video/`, libraries included).
- On a PR, only the `template_debug` libraries are built (the tests use them); the `template_release` ones are built on `main`, for the archive. A PR that only touches documentation (`docs/`, `.md` files) does not run CI.
- CI does not run on a draft PR: switch it to "Ready for review".
- release-please, on `main`: release PR (`CHANGELOG.md`, `version.txt`); merging it creates the tag and the GitHub release, with the archive attached.
