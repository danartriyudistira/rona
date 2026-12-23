# Rona

Standalone VJ mixer built on **libobs** with a **Qt 6** interface. C++20.

Rona is a rewrite of Syntetika Visual (Rust + wgpu + Slint) keeping its features and
workflow, not its pixels. The old tree stays at `../syntetika-visual` as reference.

Full plan: `C:\Users\holut\.opencode\plan\rona-migration-plan.md`.

## User guide

Quick start, shortcuts, autosave/crash-log locations and known limitations:
[docs/user-guide.md](docs/user-guide.md).

## Status

Foundation v1 is in: clip grid, preview and output monitors, playback (retrigger, play
modes, autopilot, quantise), scene compositor (opacity/blend/fit/crossfade), Node Editor
and ClipGraph split media lanes, audio mixing/stretching, effects, and `.rona` project
save/load with media. Core tests: 6481 assertions in 127 cases (`scripts/test.ps1`, also
run in CI).

## Splash screen & update info

An interactive launch shows a splash screen (`src/rona/ui/splash_screen.cpp`) over the
artwork in `resources/branding/splash.jpg`: the "RONA AV Sequencer by Syntetika" wordmark, a startup
status line, and a software-update card fed live from GitHub. The splash is sized to
30% of the screen's available work area (`min(availW*0.30/1376, availH*0.30/768)`),
keeping the artwork's aspect ratio, and centered on that screen (e.g. 376×210 on a
1920×1040 work area). While the app is running, **View → About RONA...** reopens the
same 30% splash in About mode: it shows the live update card with a static footer
marker, stays open without auto-fading, and closes on click or Esc (clicking the
repository button still opens GitHub).

`platform::UpdateChecker` reads the latest commit on `main` from
`https://github.com/danartriyudistira/rona` (there are no tagged releases yet) and
compares it with the `RONA_GIT_COMMIT` hash baked in at configure time; the splash shows
"Sudah versi terbaru" or "Update tersedia" (with the commit subject and date).

- Token: `RONA_GITHUB_TOKEN` (or `GH_TOKEN` / `GITHUB_TOKEN`). Without one the checker
  tries `gh auth token`; the repository is private, so anonymous requests get 404 and the
  card reports that update info is unavailable.
- Transport: Qt Network first, then the system `curl.exe` if the Qt socket cannot reach
  GitHub (IPv6 timeouts on some networks).
- Overrides: `RONA_NO_SPLASH=1` skips the splash for scripted launches;
  `RONA_SPLASH_MIN_MS` / `RONA_SPLASH_MAX_MS` tune its timing; `RONA_UPDATE_REPO`,
  `RONA_UPDATE_API_BASE`, `RONA_UPDATE_NO_GH`, `RONA_UPDATE_NO_CURL` exist for tests.
- `RONA_SPLASH_CAPTURE=<png>` (with `RONA_SPLASH_CAPTURE_DELAY_MS`) renders the real
  splash and its live update state to a PNG and exits, for visual checks.

## Build

Requires MSVC 2022, CMake, Ninja, Qt 6.

Release checks:
- CI: `.github/workflows/ci.yml` (Windows + Qt 6.8.3, builds and runs core tests).
- Smoke test: `scripts/smoke-release.ps1` (checks staged runtime files, headless OBS boot,
  opens the demo project and verifies output frames advance).
- `scripts/fetch-ffmpeg.ps1` pins the FFmpeg CLI version and SHA-256.
- Autosave snapshots and crash logs live under `%LOCALAPPDATA%\Rona\Cache\autosave` and
  `%LOCALAPPDATA%\Rona\Cache\logs\crash.log`.

```powershell
.\scripts\bootstrap-obs.ps1   # once: fetch OBS runtime + headers, generate obs.lib
.\scripts\build.ps1
```

Without a prepared `vendor/obs`, the shell still builds with `-DRONA_WITH_OBS=OFF`.

Optional external SDKs:

```powershell
# ASIO (audio):            -DRONA_ASIO_SDK=<ASIOSDK 2.3.5 root>
# Spout2 (video output):   -DRONA_SPOUT_SDK=<Spout2 root>   see docs/spout.md
```

## Layout

```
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
docs/              architecture notes and phase history
tests/             Catch2 suites
```
