# Struktur project

Semua yang dihasilkan Rona tinggal **di dalam folder project**, supaya mudah diarsipkan
dan tidak ada yang "hilang" di folder lain.

```
RONA\
├─ src\            kode aplikasi (core, media, render, platform, ui)
├─ tests\          unit test Catch2
├─ docs\           dokumen arsitektur dan catatan fase
├─ scripts\        bootstrap + build + test
├─ shaders\        effect ISF & shader
├─ assets\         ikon/aset UI
├─ vendor\         dependensi pihak ketiga (di-fetch, tidak di-commit)
├─ build\          hasil build (tidak di-commit)
├─ cache\          cache runtime: proxy, audio PCM, log (tidak di-commit)
├─ artifacts\      media uji / rekaman (tidak di-commit)
├─ CMakeLists.txt
└─ run-rona.cmd    launcher dev
```

## Yang perlu diarsipkan vs tidak

| Folder | Isi | Arsip? |
|---|---|---|
| `src`, `tests`, `docs`, `scripts`, `shaders`, `assets`, `CMakeLists.txt` | sumber | **ya** |
| `vendor/` | OBS runtime + header, Qt, FFmpeg runtime, **FFmpeg dev files** (`ffmpeg-dev/`), Bungee/Eigen/PFFFT, Catch2 | tidak (bisa di-fetch ulang) |
| `build/` | exe + runtime hasil staging (~680 MB) | tidak (regenerable) |
| `cache/` | proxy MP4, hasil decode audio, `logs/audio.log` | tidak |
| `artifacts/` | media uji dan rekaman | tidak |

`.gitignore` sudah menutup `build/`, `cache/`, `artifacts/`, dan `vendor/`.
Arsip sumber yang bersih:

```powershell
git archive --format=zip -o rona-src.zip HEAD
```

## Menjalankan

```powershell
.\scripts\build.ps1                 # build ke .\build
.\run-rona.cmd                      # jalankan build\bin\64bit\rona.exe
.\run-rona.cmd "D:\clip.mp4"        # langsung dengan media
.\scripts\test.ps1                  # unit test
```

`run-rona.cmd` mengeset `RONA_CACHE_DIR=<project>\cache`, jadi proxy, cache audio, dan
`logs/audio.log` masuk ke folder project. Tanpa launcher itu, aplikasi memakai lokasi
standar Windows (`%LOCALAPPDATA%\Rona\Cache`) seperti aplikasi pada umumnya.

Variabel lingkungan yang dipakai:

| Variabel | Arti |
|---|---|
| `RONA_BUILD_DIR` | override folder build (default `<project>\build`) |
| `RONA_CACHE_DIR` | override folder cache runtime (dipakai `run-rona.cmd`) |
| `RONA_AUDIO_LOG` | (opsional) salin log audio ke stderr juga |

## Mengembalikan dependensi

Kalau folder `vendor/` hilang (mis. setelah clone baru):

```powershell
.\scripts\bootstrap-obs.ps1     # libobs headers, lib, staging runtime
.\scripts\bootstrap-qt.ps1      # Qt 6 msvc
.\scripts\fetch-ffmpeg.ps1      # ffmpeg.exe untuk proxy + decode audio
.\scripts\bootstrap-audio.ps1   # Bungee + Eigen + PFFFT (time-stretch)
.\scripts\bootstrap-ffmpeg-dev.ps1  # FFmpeg 8.1 headers + import libs (custom media source)
```
