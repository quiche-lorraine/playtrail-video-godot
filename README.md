# Playtrail Video for Godot

Video clip recorder for Godot 4 (4.6 and 4.7), as a GDExtension. It keeps the last seconds of gameplay in memory and writes an MP4 (H.264) clip on request, without blocking the game. License: MIT.

It is the **optional** video module of Playtrail, a playtest tracking platform. It can also be used on its own, in any Godot game.

> **Status: records on Windows.** The API, capture (Vulkan and OpenGL), the ring buffer, MP4 clips, segment mode, the safeguards and the Media Foundation encoder are done and tested; a clip has been verified on a real NVIDIA machine. Direct3D 12 capture (V6) is verified in CI and on a real NVIDIA machine. The Linux encoder (V8, VA-API) is written and awaits a test on an Intel or AMD machine. See [`docs/plan-v1.md`](docs/plan-v1.md) and [`docs/integration.md`](docs/integration.md).

## Principles

- **Only during playtests.** The module never starts on its own. With Playtrail, the build must be a playtest build, the studio must have enabled video for this playtest, and the tester, identified, must have accepted it. An anonymous session never records.
- **Never at the game's expense.** Less than 0.1 ms per frame on average on the main thread. Any error disables recording for the session, with a single warning. It stops by itself if the game's fps drop, and never waits for the encoder on shutdown.
- **Nothing on the network.** The module writes files; the Playtrail SDK (or your game) sends them, then deletes them.
- **No sound**, 720p and 30 fps by default, capped bitrate.
- **MIT-compatible licenses**: Media Foundation on Windows, VA-API on Linux. No x264, no GPL FFmpeg.

## Platforms

| System | Capture | Encoding |
|---|---|---|
| Windows x86_64 | Direct3D 12, Vulkan (Forward+, Mobile) and Compatibility | Media Foundation (NVIDIA, AMD, Intel hardware, or Windows software encoder) |
| Linux x86_64 | Vulkan (Forward+, Mobile) and Compatibility | VA-API, Intel and AMD (to be tested on hardware; unavailable without VA-API, and on NVIDIA) |

## Integration

1. Copy `addons/playtrail_video/` into the project.
2. Create two export presets:
   - **Playtest**: adds the `playtest` feature tag and keeps `addons/playtrail_video/`;
   - **Release**: excludes `addons/playtrail_video/*` with the export filter. The published game then contains no native code.
3. With Playtrail, there is nothing else to do: the SDK detects the module and drives it. Without Playtrail, the API is in [`docs/api.md`](docs/api.md).

Details: [`docs/integration.md`](docs/integration.md). Licenses: [`docs/licenses.md`](docs/licenses.md). The `demo/clip_demo/` scene shows the usage (F8 to save a clip).

## Development

- `godot-cpp` is a submodule: `git clone --recursive`.
- The measurement scene of ticket V0 is in `demo/v0_capture_bench/`, with `tools/v0/run_bench.sh` to run it.
- The project rules, for contributors and coding agents, are in [`AGENTS.md`](AGENTS.md); see also [`CONTRIBUTING.md`](CONTRIBUTING.md).

## Contributing

See [`CONTRIBUTING.md`](CONTRIBUTING.md) for how to build, test and submit changes.

## License

MIT, see [`LICENSE`](LICENSE). Third-party notices are in [`addons/playtrail_video/THIRD_PARTY_NOTICES.md`](addons/playtrail_video/THIRD_PARTY_NOTICES.md).
