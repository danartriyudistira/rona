# Performance baseline (Phase 0)

Instrumentasi opt-in ada di `src/rona/platform/perf_metrics.{h,cpp}`. Default mati; aktif
hanya lewat environment variable:

- `RONA_PERF=1` / `RONA_PERF_LOG=1`: log ringkas tiap 1 detik ke `stderr` (`rona-perf ...`).
- `RONA_PERF_HUD=1`: label `PERF` ringkas di status bar (diperbarui tiap detik).
- `RONA_NODES_DEBUG=1`: log node yang lebih lambat dari 1,5 ms (perilaku lama).

Yang diukur: waktu tick UI, interval frame + frame drop, waktu render composition/preview,
waktu `renderVisual` total, upload tekstur, blok audio engine, blok audio node graph, xrun
(blok melewati deadline 512 frame / 48 kHz = 10,67 ms), peak/RMS, serta p50/p95/max per tipe
node visual.

## Mesin uji

- Intel Core i5-10310U (4 core / 8 logical), Intel UHD Graphics, 16 GB RAM.
- Windows 11 26300, display 1920x1080 @ 60 Hz, RONA Release build.
- Semua angka dalam milidetik (p50 / p95 / max) dari jendela ~10-12 detik setelah trigger.

## Baseline sebelum Phase 1 (commit Phase 0)

### 1. `library/projects/sparks-particles.rona` — 1 layer Node, 1920x1080

Particle graph (`points_generator -> particle_simulate -> orbit_camera -> particle_render`).

| Metrik | p50 | p95 | max |
|---|---:|---:|---:|
| Frame interval | 50,1 | 67,1 | 233,1 |
| Composition render | 25-30 | 35-40 | 208 |
| Node render | 24,9 | 34,8 | 49,8 |
| Texture upload | 4,2 | 10,2 | 18,4 |
| Audio engine block | 0,13 | 0,45 | 0,90 |
| UI tick | 0,33 | 7-8 | 152 |

- FPS efektif ~15-20; frame drop terakumulasi ~127-158 per 10 detik.
- Per node: `particle_render` 24,3 / 33,0 / 37,8; `particle_simulate` 0,34 / 0,67 / 1,03;
  `points_generator` 0,30 / 0,64 / 0,98; `orbit_camera` 0,02 / 0,10 / 0,28.
- Audio: xrun 0, peak/RMS 0 (clip visual saja).

### 2. `library/projects/rona-complete-av-demo.rona` — 4 layer, 1920x1080

Tiga layer Node + satu layer video, dengan clip audio.

| Metrik | p50 | p95 | max |
|---|---:|---:|---:|
| Frame interval | 68-83 | 100 | 667 |
| Composition render | 40 | 64-70 | 621 |
| Node render (gabungan) | 5,6 | 22,2 | 49,8 |
| Texture upload | 4,9 | 11,1 | 28,4 |
| Audio engine block | 2,0 | 3,8-4,0 | 6,2 |
| Audio node block | 0,36 | 0,8 | 1,9 |
| UI tick | 0,50 | 6,2 | 174 |

- FPS efektif ~12-15; frame drop ~100-120 per 10 detik.
- Per node: `blend` 7,1 / 13,7 / 17,9; `pattern` 6,1 / 11,0 / 26,8;
  `transform` 2,6 / 5,4 / 7,9; `strobe` 0,04 / 2,3 / 3,8.
- Audio: xrun 0, peak ~0,107, RMS ~0,053.

## Hasil sesudah Phase 1 (per-node static cache + precompiled visual plan)

Perubahan: `VisualRenderPool` sekarang menyimpan `VisualPlanStep` (spec, bypass, skip,
input map, flag cacheable) yang dibangun sekali per `graphVersion`/ukuran/mode preview.
Node visual yang deterministik dan seluruh inputnya statis (termasuk tidak ada kabel
modulasi dari node audio/LFO) dirender sekali lalu dipakai ulang; cache diinvalidasi saat
graph berubah, ukuran berubah, mode preview berubah, atau (khusus graph vector-final) clip
transform tidak identity. Lookup `compiled.inputs` di lambda render juga memakai pointer
input yang sudah diprecompile.

### `rona-complete-av-demo.rona` (4 layer, 1920x1080)

| Metrik | Sebelum (p50/p95) | Sesudah (p50/p95) |
|---|---|---|
| Composition render | 40 / 64-70 | 22-24 / 43-45 |
| Node render | 5,6 / 22,2 | 3,1-3,6 / 14-16,5 |
| Texture upload | 4,9 / 11,1 | 3,2-3,7 / 6,3-6,8 |
| UI tick | 0,50 / 6,2 | 0,26-0,30 / 3,4-3,6 |
| Audio engine block | 2,0 / 3,8-4,0 | 1,4-2,1 / 2,7-3,5 |
| Per node `blend` | 7,1 / 13,7 | 4,5-4,7 / 8,8-9,5 |
| Per node `pattern` | 6,1 / 11,0 | 3,7-4,6 / 6,0-7,4 |

Frame interval di mesin uji tetap ~67 ms (15 fps efektif) pada jendela ukur ini; waktu
render per frame turun jelas dan xrun tetap 0.

### Uji cache graph dinamis + cabang visual statis

Project uji sementara: satu layer dengan audio `drum_sequencer -> drum_player ->
audio_output` (membuat graph tetap dinamis) dan cabang visual `pattern(speed=0) -> blend
(dengan shape) -> transform -> output` tanpa kabel modulasi.

- `renderVisual` p50 0,01 ms, p95 0,02 ms, max 23 ms (hanya frame pertama).
- `pattern`, `blend`, `transform` masing-masing hanya tercatat sekali (~9,1 / 6,7 / 4,0 ms);
  frame berikutnya tidak menjalankan ulang node tersebut.
- Upload tekstur tetap berjalan tiap frame karena frame output masih disajikan; audio node
  thread tetap aktif tanpa xrun.

## Verifikasi

- `rona-tests`: 6060 assertion / 105 test case lulus (termasuk test klasifikasi dependency
  temporal node).
- `RONA_SMOKE=1`: rc 0, `rona: obs=1 camera=1 audio_in=1 image=1 media=1 composition=1`.
- `RONA_OPEN_NODES=1` dengan preview Node Editor terbuka: aplikasi tetap hidup, cache preview
  bekerja (node render ~0,03 ms setelah frame pertama), tanpa error.

## Catatan

- Angka `comp` mencakup render scene OBS (termasuk source node) dan upload; `node` adalah
  waktu `renderVisual` saja, sehingga keduanya tidak dijumlahkan langsung.
- Spike `max` besar (mis. 621 ms) berasal dari frame pertama setelah trigger / dekode awal.
- Baseline ini menjadi pembanding untuk Phase 1 (cache node statis + precompiled visual plan).

## Phase 3 ? unified audio core & block size

- `RONA_PERF=1` sekarang menampilkan `lat=<ms>` (estimasi latensi output).
- Ukuran blok mixer: 512 frame di jalur OBS/WASAPI, mengikuti buffer ASIO (64/128/256/512)
  saat ASIO aktif. Override uji: `RONA_AUDIO_BLOCK=64|128|256|512`.
- Estimasi latensi ASIO = buffer perangkat + target antrean + blok mixer:
  64 frame ~4,7 ms, 128 frame ~6-9 ms, 256 frame ~17 ms (tergantung driver).
- Demo bassline blok 128: `xrun=0`, audio node nonzero, `lat?2,7 ms` di jalur OBS.
- Demo AV 4 layer blok 512: peak 0,24 / rms 0,14, `xrun=0`, `lat=10,7 ms` (blok mixer OBS,
  belum termasuk buffer perangkat WASAPI).
