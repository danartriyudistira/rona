# Rona

Standalone VJ mixer built on **libobs** with a **Qt 6** interface. C++20.

Rona is a rewrite of Syntetika Visual (Rust + wgpu + Slint) keeping its features and
workflow, not its pixels. The old tree stays at `../syntetika-visual` as reference.

Full plan: `C:\Users\holut\.opencode\plan\rona-migration-plan.md`.

## Status

Phase 1 — core C++ + first usable UI. `rona.exe` opens a 4×8 clip grid with layer strips,
BPM/TAP/master and a live output; load videos with **Add Videos…** or pass a file on the
command line. Core model and JSON round-trip are covered by 43 Catch2 assertions
(`scripts/test.ps1`). Video layering (opacity/blend for video) is the next milestone.

## Build

Requires MSVC 2022, CMake, Ninja, Qt 6.

```powershell
.\scripts\bootstrap-obs.ps1   # once: fetch OBS runtime + headers, generate obs.lib
.\scripts\build.ps1
```

Without a prepared `vendor/obs`, the shell still builds with `-DRONA_WITH_OBS=OFF`.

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
