# Contributing

Thanks for your interest in the module. Issues and pull requests are welcome.

The project is maintained by a single person: replies can take a few days.

## Before you start

- Read [`AGENTS.md`](AGENTS.md): it lists the rules every change must follow (never crash or slow down the game, never block on shutdown, MIT-compatible licences only, privacy, supported Godot versions).
- For a new feature, a new dependency or a change to the public API (`docs/api.md`), **open an issue first** and wait for agreement before writing the code.
- Bug fixes, tests and documentation can go straight to a pull request.

## Setup

Building and testing are described in [`docs/development.md`](docs/development.md). In short:

```bash
git clone --recursive https://github.com/quiche-lorraine/playtrail-video-godot
cd playtrail-video-godot
scons platform=linux target=template_debug
tests/run.sh /path/to/Godot_v4.6.3-stable_linux.x86_64
```

Supported platforms are Windows x86_64 and Linux x86_64, with Godot 4.6 and 4.7.

## Pull requests

- One subject per pull request.
- Write the title as a [Conventional Commit](https://www.conventionalcommits.org/). The changelog is generated from these titles by release-please, and pull requests are merged with squash. Examples:
  - `fix: keep recording after a window resize on Direct3D 12`
  - `feat: add a max_clip_seconds setting`
  - `docs: explain the export presets in more detail`
- Open the pull request as a **draft** while you work: the CI does not run on drafts. Mark it **Ready for review** when it is complete; the CI then builds on Windows and Linux and runs the tests on Godot 4.6 and 4.7. A pull request that only changes documentation runs no CI.
- Add or update tests for what you change (`tests/`).
- A change to the capture path gives its measured cost per frame on the main thread and on the render thread, and the hardware it was measured on (rule 1 of `AGENTS.md`). The measurement scenes are in `tools/`.
- Do not edit `CHANGELOG.md`, `version.txt` or `.release-please-manifest.json`: release-please maintains them.

## Language

Code, comments, documentation, commits, issues and pull requests are in English.

## Licence

The module is under the MIT licence. By contributing, you agree that your contributions are licensed under the same terms ([`LICENSE`](LICENSE)).
