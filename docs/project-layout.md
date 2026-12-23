# Struktur project

Semua kode, resource runtime, media demo, dan library contoh tinggal di dalam folder project.

```text
RONA/
|-- src/
|   |-- main.cpp, rona.rc
|   |-- rona/                      # Core Rona
|   |   |-- domain/                # model, types, transport, playback, modulation, transform
|   |   |-- project/               # project .rona I/O, code document
|   |   |-- engine/                # composition source, audio engine, media source, mix state
|   |   |-- platform/              # OBS host, paths, preferences, MIDI, VST, Spout, MCP, update
|   |   `-- ui/                    # app shell, panels, docks, dialogs, theme, preview/output
|   |-- nodes/                     # Core Node + modul node
|   |   |-- core/                  # graph model, compiler, registry, port/type system
|   |   |-- runtime/               # node_graph_source, preview runtime, audio plan
|   |   |-- editor/                # NodeEditorWindow, canvas, palette, inspector
|   |   `-- modules/               # modul node per kategori
|   |       |-- visual/source/     # generator/source visual & helper render
|   |       |-- visual/fx/         # (target) effect visual
|   |       |-- visual/particles/  # (target) particle pipeline
|   |       |-- audio/instrument/  # bassline_generator, drum_player
|   |       |-- audio/sequencer/   # drum_sequencer
|   |       |-- audio/shared/      # shared DSP engines (Model D, wavetable, dll)
|   |       `-- midi/              # midi_clip_tools, midi_sequencer, midi_fx, midi_file
|   |-- extensions/                # Source, Effect & Plugin
|   |   |-- source/                # source_catalog, source_size, user presets
|   |   |-- effect/                # effect_catalog, effect_filter
|   |   |-- plugin/                # reserved: .ronasource/.ronaplugin registry
|   |   `-- templates/             # reserved: template registry
|   `-- media/                     # media engine: decode, FFT, cache, proxy
|-- resources/                     # aset runtime wajib (di-copy ke build/installer)
|   |-- branding/                  # icon.ico, icon.png, splash.jpg, rona-logo.jpg
|   |-- dashboard/                 # index.html, app.js, styles.css
|   |-- fonts/                     # Inter, ZenDots, licenses, specimens (untracked)
|   |-- drums/                     # 808kit + drums.json
|   `-- shaders/isf/               # DM-UVGrid.effect
|-- media/                         # aset demo/tutorial/library (tidak wajib dibundel)
|   |-- audio/, images/, fonts/, midi/, svg/, video/, documents/
|   `-- */library/nodes|projects/  # pengelompokan aset per demo
|-- library/                       # library contoh
|   |-- projects/                  # .rona demo projects (dulu examples/)
|   |-- nodes/                     # demo per node: README.md, preview.png, demo.rona
|   |-- templates/                 # reserved .ronasource starter
|   `-- plugins/                   # reserved contoh .ronaplugin
|-- docs/                          # arsitektur & catatan fase
|-- scripts/                       # bootstrap + build + test
|-- tests/                         # unit test Catch2
|-- tools/                         # utility Python/HTML pendukung
|-- vendor/                        # dependensi pihak ketiga (ignored)
|-- build/ cache/ artifacts/       # output lokal (ignored)
|-- CMakeLists.txt
|-- README.md
`-- run-rona.cmd
```

## Yang perlu diarsipkan vs tidak

| Folder | Isi | Arsip? |
|---|---|---|
| `src`, `resources`, `media`, `library`, `tests`, `docs`, `scripts`, `tools`, `CMakeLists.txt` | sumber + aset | **ya** |
| `vendor/` | OBS runtime + header, Qt, FFmpeg, Bungee/Eigen/PFFFT, Catch2 | tidak (bisa di-fetch ulang) |
| `build/` | exe + runtime hasil staging | tidak |
| `cache/` | proxy MP4, hasil decode audio, log | tidak |
| `artifacts/` | media uji dan rekaman | tidak |

`.gitignore` menutup `build/`, `cache/`, `artifacts/`, `vendor/`, dan `resources/fonts/specimens/`.

## Resource runtime vs media demo

- `resources/` wajib ada di samping `rona.exe` (`<exe>/resources/...`). CMake menyalin folder
  ini otomatis saat build. `RONA_RESOURCES_DIR` bisa menimpa lokasi untuk test/dev.
- `media/` tidak disalin ke build; dipakai oleh file di `library/` dan docs.
- `library/projects/` berisi proyek `.rona` siap buka; `library/nodes/` disiapkan untuk demo
  per node beserta dokumentasi/tutorial.

## Menjalankan

```powershell
.\scripts\build.ps1                 # build ke .\build
.\run-rona.cmd                      # jalankan build\bin\64bit\rona.exe
.\run-rona.cmd "D:\clip.mp4"        # langsung dengan media
.\scripts\test.ps1                  # unit test
```

Variabel lingkungan utama:

| Variabel | Arti |
|---|---|
| `RONA_BUILD_DIR` | override folder build |
| `RONA_CACHE_DIR` | override folder cache runtime |
| `RONA_RESOURCES_DIR` | override folder resource runtime |
| `RONA_PRESETS_DIR` | override folder preset source user |
| `RONA_AUDIO_LOG` | salin log audio ke stderr juga |

## Mengembalikan dependensi

```powershell
.\scripts\bootstrap-obs.ps1
.\scripts\bootstrap-qt.ps1
.\scripts\fetch-ffmpeg.ps1
.\scripts\bootstrap-audio.ps1
.\scripts\bootstrap-ffmpeg-dev.ps1
```
