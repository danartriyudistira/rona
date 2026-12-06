# Fase 0 — Fondasi & Spike

Tujuan: membuktikan bahwa libobs bisa menjadi engine Rona sebelum menulis fitur apa pun.

## Pendekatan

Disk bebas hanya ±10 GB, jadi **tidak** membangun obs-studio dari source. Karena Rona
tidak memakai `obs-frontend-api`, Qt Rona tidak perlu sama dengan Qt OBS. Yang dipakai:

1. OBS runtime resmi 33.0.3 (`OBS-Studio-33.0.3-Windows-x64.zip`).
2. Header libobs dari source tag 33.0.3 (zip GitHub).
3. `obs.lib` digenerate dari export `obs.dll` dengan `dumpbin` + `lib`.

Total ±1 GB, bukan 12 GB.

Risiko yang diterima: ABI mengikuti DLL resmi; jika suatu saat butuh debug masuk ke
libobs, baru pertimbangkan build dari source di disk lain.

## Langkah

```powershell
cd C:\Users\holut\Documents\SYNTETIKA\rona

# 1. OBS runtime + header + obs.lib
.\scripts\bootstrap-obs.ps1

# 2. Qt 6 (sekali, ~1.2 GB)
.\scripts\bootstrap-qt.ps1

# 3. Build shell
.\scripts\build.ps1
C:\Users\holut\.cache\rona-build\rona.exe
```

Build dir di luar OneDrive: `C:\Users\holut\.cache\rona-build`.

## Urutan kerja

- [ ] `bootstrap-obs.ps1` sukses, `vendor/obs/lib/obs.lib` ada.
- [ ] `bootstrap-qt.ps1` sukses, `vendor/qt/6.8.3/msvc2022_64` ada.
- [ ] Shell Qt tampil (tanpa OBS) — verifikasi UI path lebih dulu.
- [ ] `ObsHost::start()` sukses: `obs_startup`, video 1080p60 D3D11, audio 48 kHz.
- [ ] Modul termuat: `win-dshow`, `win-wasapi`, `obs-ffmpeg`, `obs-x264`, `obs-nvenc`.
- [ ] `OBSQTDisplay` menampilkan color source.
- [ ] `rona_composition` stub: `video_tick` + `video_render` solid color.
- [ ] Harness ISF: glslang → SPIRV-Cross → `.effect`, jalankan pack 345 shader.
- [ ] Harness HAP: parse + Snappy + upload DXT.
- [ ] Benchmark 8 layer 1080p HAP.
- [ ] 50 × start/stop bersih.

## Gate

| Metrik | Ambang | Keputusan jika gagal |
|---|---|---|
| 8 × 1080p HAP | ≥ 60 fps | evaluasi ulang engine |
| ISF coverage | ≥ 70% | fallback backend-native / hentikan |
| start/stop | 50× tanpa crash | perbaiki `obs_host` sebelum lanjut |
| source leak | 0 setelah 50 siklus | perbaiki lifecycle |

Gagal gate = **berhenti**, bukan lanjut sambil berharap.

## Catatan teknis

- `obsconfig.h` disintesis dari template; nilai path mengarah absolut ke `vendor/obs`.
  Sebelum distribusi, path data harus relatif terhadap exe.
- `obs_add_module_path(exe\obs-plugins\64bit, exe\data\obs-plugins)` dipanggil sebelum
  `obs_load_all_modules()`.
- Semua `gs_*` nanti hanya di `video_render` / draw callback display.
- `OBSQTDisplay` butuh widget native (`WA_NativeWindow`, `WA_PaintOnScreen`).
