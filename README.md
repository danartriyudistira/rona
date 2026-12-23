# RONA

**RONA ? Live VJ Mixer** is a standalone VJ mixer and node-based AV environment built on
**libobs** with a **Qt 6** interface, C++20. It combines a Resolume-style clip grid, Preview/Program
monitors, Live/Studio switching, media/audio playback, visual/audio nodes, MIDI/Dashboard
control, and Spout/fullscreen output.

- License: **GNU GPL v3.0** — see [LICENSE](LICENSE)
- Third-party notices: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and
  [licenses/](licenses/)
- User guide: [docs/user-guide.md](docs/user-guide.md)

## Status: Early Alpha

RONA `0.1.0` is the first public foundation release. Core features are usable, but the
project format, node graph behavior, and APIs may still change between releases. It is
not positioned as a stable production replacement yet.

## Requirements

- Windows 10/11 64-bit.
- CPU with **AVX2** support for the official Release build (Intel Core gen 4+ / AMD Ryzen;
  build with `-DRONA_NATIVE_OPT=OFF` for non-AVX2 CPUs).
- 8 GB RAM minimum (16 GB recommended, especially with browser/Website sources).
- GPU/driver with Direct3D 11 support.
- Optional: Spout2-compatible receiver for external video sharing, audio output/monitoring
  device, MIDI controller.

## Download & run

1. Download the release ZIP (`Rona-v<version>-win64.zip`) from GitHub Releases.
2. Extract it anywhere (no installer required).
3. Run `rona.exe`.
4. Open the included demo: `Project\Rona Demo.rona`.

The package includes the OBS runtime, Qt runtime, FFmpeg CLI, demo project/808 samples, and
license notices. Windows SmartScreen may warn because release binaries are not code-signed
unless the release maintainer provides a signing certificate.

## Quick start

See [docs/user-guide.md](docs/user-guide.md) for screenshots/workflows, shortcuts,
autotest/autosave/crash-log paths, and troubleshooting. Very short version:

1. Drag a video/audio file into a grid cell (or right-click cell → `Add source`).
2. Click the cell thumbnail to trigger; click a column header (or `1`–`9`) to trigger a
   whole column; click an empty cell to eject its layer.
3. Right-click a media clip → `Convert to Node` → `Edit Nodes...` to edit its split
   `media.video` + `media.audio` → `clip_output` graph.
4. Drag media into Node Editor: single audio drop replaces the lane; **Ctrl/Shift + drop**
   or multi-file audio drop adds extra audio mixer lanes.
5. Save projects as `.rona` via `File > Save`.

## Build from source

Requires: Windows 10/11 x64, Visual Studio 2022 Build Tools (MSVC), CMake >= 3.24, Ninja,
Python (for Qt bootstrap) or an existing Qt 6.8.x installation.

```powershell
.\scripts\bootstrap-audio.ps1
.\scripts\fetch-ffmpeg.ps1
.\scripts\bootstrap-ffmpeg-dev.ps1
.\scripts\bootstrap-obs.ps1
.\scripts\bootstrap-qt.ps1      # or pass -QtDir to scripts\build.ps1
.\scripts\build.ps1
```

Useful commands:

```powershell
.\scripts\test.ps1                         # build + run core tests
.\run-rona.cmd                             # run from build tree with portable cache
.\scripts\smoke-release.ps1                # smoke-test staged build
.\scripts\package-release.ps1              # build clean release ZIP + SHA-256
```

Build options:

- `RONA_WITH_OBS=OFF` builds a UI shell without the OBS runtime (core tests still build).
- `-DRONA_NATIVE_OPT=OFF` disables AVX2/Release codegen tuning for older CPUs.
- `-DRONA_SPOUT_SDK=<Spout2 root>` enables Spout2 (BSD-2-Clause; notice included).
- `-DRONA_ASIO_SDK=<ASIOSDK root>` enables proprietary Steinberg ASIO support for local
  licensed builds. **Public release packages must not include ASIO** unless the distributor
  holds a Steinberg license; `scripts/package-release.ps1` rejects builds with ASIO by
  default.

Release checks:

- CI: `.github/workflows/ci.yml` (Windows + Qt 6.8.3, builds and runs core tests).
- `scripts/smoke-release.ps1` checks required runtime files, headless OBS boot, project
  open, clip trigger and output frame advance.
- `scripts/fetch-ffmpeg.ps1` pins FFmpeg CLI 9.1 and verifies SHA-256.
- Release checklist (packaging, signing, clean-VM verification):
  [docs/release-checklist.md](docs/release-checklist.md).
- Autosave: `%LOCALAPPDATA%\Rona\Cache\autosave\pending.rona` (`File > Recover Autosave`).
- Crash log: `%LOCALAPPDATA%\Rona\Cache\logs\crash.log`.

## Privacy & network behavior

- No telemetry or analytics are collected.
- The splash/About update check requests the public GitHub repository's latest commit
  (`https://api.github.com/repos/danartriyudistira/rona/commits?per_page=1`). No project or
  personal data is sent. Set `RONA_NO_SPLASH=1` to skip the splash check.
- Local helper servers (browser HTML pages, Dashboard, MCP control endpoint) bind only to
  `127.0.0.1`; MCP defaults to port `17890` and can be overridden with `RONA_MCP_PORT`.
- Settings/autosave/crash logs stay under `%APPDATA%\Rona` and
  `%LOCALAPPDATA%\Rona\Cache` unless overridden.

## Known limitations

- Early Alpha: `.rona` project format and node/ClipGraph behavior may still evolve.
- Visual effect/source nodes inside ClipGraph and Node sources render on CPU; heavy graphs
  or many 1080p layers can lower FPS, especially on integrated GPUs.
- Website/browser sources use CEF and can consume hundreds of MB of RAM per page.
- ClipGraph executes visual effect/source nodes and multiple `media.audio` lanes; audio
  effect nodes inside ClipGraph (filter/gain/reverb nodes) are not executed yet.
- Public builds exclude ASIO unless built locally under a Steinberg license.
- No automatic installer/uninstaller and no code signing by default.

## Layout

```text
src/rona/          Core Rona: domain, project, engine, platform, app UI
src/nodes/core/    Core Node: graph model, compiler, node type registry
src/nodes/runtime/ node graph visual/audio/MIDI runtime
src/nodes/editor/  Node Editor window/canvas UI
src/nodes/modules/ node implementations grouped by category (visual, audio, midi)
src/extensions/    Source catalog, effects, future plugin/template registry
src/media/         media engine: ffmpeg, audio analysis/cache/proxy
resources/         runtime assets: branding, dashboard, fonts, drums, shaders
media/             demo/tutorial media assets (audio, images, midi, svg, video)
library/           demo projects, per-node demos, templates, example plugins
Project/           bundled demo `.rona` project
licenses/          third-party license texts
docs/              architecture notes, user guide, phase history
tests/             Catch2 suites
```
