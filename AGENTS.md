# AGENTS.md — playtrail-video-godot

Rules for everyone who changes this repository, human contributors and coding agents alike. Human contributors will also find the setup and the pull request process in `CONTRIBUTING.md`.

`playtrail-video-godot` is an optional GDExtension for Godot 4, under the **MIT** licence, that records gameplay clips **during playtests only**. It is the video module of Playtrail, a playtest tracking platform, and it also works on its own as a clip recorder for any Godot 4 game.

## Language and conventions

- Everything in the repository is in **English**: code, identifiers, comments, documentation, commit messages, issues and pull requests.
- **Conventional Commits** (`feat:`, `fix:`, `docs:`, `ci:`, `chore:`, `perf:`, `test:`…). Commit titles, and the titles of pull requests merged with squash, become the changelog written by release-please.
- **One branch and one pull request per change.** Open the pull request as a **draft**: the CI does not run on drafts. Mark it **Ready for review** once the change is complete, which starts the CI.
- Releases are made with **release-please**, from `main`. Do not edit `CHANGELOG.md`, `version.txt` or `.release-please-manifest.json` by hand.

## Mandatory rules

1. **Never crash or slow down the game.**
   - No exception, `ERR_FAIL` or `CRASH_COND` leaves the module towards the game.
   - Any error (driver, missing encoder, unsupported format, full disk…) **disables recording for the session** and is reported **once** with `push_warning`. After that, silence.
   - Budget: **less than 0.1 ms per frame on average on the main thread**, measured, not estimated. A pull request that touches the capture path gives its measurements.
   - No disk I/O, no allocation of several MB, and no waiting for another thread on the main thread or on the render thread.
2. **Never block on shutdown.** The clip being written is dropped rather than waiting for the encoder. Worker threads are stopped by a flag; if one does not return in time, it is left behind and the library stays loaded ("pinned") until the process ends.
3. **MIT-compatible licences only.**
   - Allowed: Media Foundation (part of Windows), VA-API / libva (MIT), libvpx (BSD), SVT-AV1 (BSD), public domain or CC0 code.
   - Forbidden: x264, FFmpeg built as GPL, any GPL dependency.
   - OpenH264: Cisco's patent coverage applies **only to the binary Cisco distributes**. If it is ever used, it is documented and that binary is loaded at run time, never our own build.
   - Every new dependency is proposed and justified in an issue before it is added. **When in doubt about a licence: stop and ask.**
4. **Privacy.**
   - The module never starts by itself: recording needs an explicit call to `start()`. With Playtrail, the SDK only calls it when the three activation conditions below are met.
   - **No audio.**
   - The module caps the disk space it uses and removes orphaned files. Sending and deleting clips is the job of the caller (the Playtrail SDK, or the game).
   - The module sends **nothing** over the network.
5. **Supported versions: the two latest minor versions of Godot 4**, currently **4.6 and 4.7**. The CI runs on both.

## Activation: playtests only

With Playtrail, recording only starts when **all three** conditions are met:

1. **The module is in the build.** The studio exports with two presets:
   - "Playtest": includes `addons/playtrail_video/` and the `playtest` feature tag;
   - "Release": excludes that folder with the export filter. The published game contains no native code from the module.
2. **The studio enabled video for this playtest** on the Playtrail platform.
3. **The tester is identified** and accepted the collection, with video listed in what is collected. An anonymous session never records.

By default the module itself refuses to start without the `playtest` feature tag and in the editor, unless told otherwise in `start()`.

## What the module does

- Captures the game image **without blocking the main thread**, directly on the GPU: Vulkan (Forward+ and Mobile), Direct3D 12 on Windows, and OpenGL for the Compatibility renderer.
- Encodes **H.264** on a separate thread: Media Foundation on Windows (hardware encoder from NVIDIA, AMD or Intel chosen by the system, otherwise Windows' software encoder), VA-API on Linux (Intel, AMD). Without VA-API, the module is unavailable on Linux.
- Keeps a **ring buffer** (30 s by default) and writes an MP4 clip on request. It can also record the session as segments of a few seconds.
- Cautious defaults: **720p, 30 fps, capped bitrate**. It **pauses by itself when the game's frame rate drops**, so as not to skew the playtest's performance measurements.
- The GDScript API is small and documented in `docs/api.md`. Any new public method, property or signal is proposed in an issue first.

## Repository layout

- A complete Godot project at the root (`project.godot`); `godot-cpp`, `thirdparty/vulkan-headers` and `thirdparty/libva` are submodules.
- C++ sources in `src/`. The compiled extension and its `.gdextension` go to `addons/playtrail_video/`: it is **the only folder in the published archive**.
- `demo/` (demo scene), `tests/`, `tools/` (measurement scenes and scripts) and `docs/` are excluded from the published archive by `.gitattributes` (`export-ignore`).
- GitHub Actions CI: Windows x86_64 and Linux x86_64 builds, headless tests on 4.6 and 4.7, release archive.

## Reference documents

- `docs/architecture.md`: pipeline, threads, technical choices.
- `docs/api.md`: the public GDScript API.
- `docs/integration.md`: adding the module to a game.
- `docs/development.md`: building and testing.
- `docs/licenses.md`: licences of everything the module uses.
- `docs/plan-v1.md`: the tickets of the first version and the decisions taken.
- `docs/v*-*.md`: measurements and design notes, one per ticket.

## When to stop and ask

Open an issue, or ask the maintainers, before going further when a change involves:

- a product choice (what is recorded, when, how long it is kept);
- a licence or a new dependency;
- a change to the public API;
- measurements above the budget of rule 1.
