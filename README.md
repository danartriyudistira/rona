# Rona

Standalone VJ mixer built on **libobs** with a **Qt 6** interface. C++20.

Rona is a rewrite of Syntetika Visual (Rust + wgpu + Slint) keeping its features and
workflow, not its pixels. The old tree stays at `../syntetika-visual` as reference.

Full plan: `C:\Users\holut\.opencode\plan\rona-migration-plan.md`.

## Status

Foundation v1 is in: clip grid, preview and output monitors, playback (retrigger, play
modes, autopilot, quantise), scene compositor (opacity/blend/fit/crossfade), and
`.syntetika` project save/load with media. Core tests: 67 assertions in 11 cases
(`scripts/test.ps1`). Next: clip inspector, effects, audio reactivity.

## Build

Requires MSVC 2022, CMake, Ninja, Qt 6.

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

### macOS (Apple Silicon)

See `docs/macos-port.md`. Short version:

```bash
./scripts/bootstrap-macos.sh     # once: Qt 6, OBS frameworks/plugins, DSP deps, ffmpeg
./scripts/build-macos.sh Debug   # build/bin/rona
./scripts/test-macos.sh          # Catch2 unit tests
./run-rona.sh [project.rona]     # dev run
./scripts/package-macos.sh       # dist/Rona.app
```

## Layout

```
src/platform   libobs host, paths, identity, commands
src/core       model, playback, tempo, modulation, ISF, library, project (no Qt/OBS)
src/render     rona_composition source, blend, passes, mapping, thumbnails
src/media      ffmpeg player, HAP, DXV, images, live inputs
src/audio      analysis, tap, recording track
src/control    MIDI, Link, MIDI clock
src/ui         Qt widgets
tests/         Catch2 for core
```
