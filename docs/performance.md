# RONA Performance Benchmark & Workload Analysis Framework

Dokumen ini menjelaskan kerangka benchmark RONA, daftar beban kerja tiap modul, budget
evaluasi, dan hasil baseline pengukuran.

## 1. Ringkasan framework

Framework terdiri dari tiga lapisan:

| Lapisan | Lokasi | Fungsi |
|---|---|---|
| Telemetry runtime | `src/rona/platform/perf_metrics.{h,cpp}` | Merekam waktu per operasi di UI, render video, node graph, dan audio engine. Aktif hanya jika `RONA_PERF`, `RONA_PERF_LOG`, atau `RONA_PERF_HUD` diset. |
| Headless micro-benchmark | `benchmarks/rona_bench.cpp` (target CMake `rona-bench`) | Mengukur modul deterministik tanpa Qt/OBS: domain, node graph compile, MIDI sequencer, audio DSP (Bungee/FFT/peaks/tempo/warp), media transport, HAP args, model JSON. |
| Live benchmark orchestrator | `scripts/benchmark.ps1` (Windows) / `scripts/benchmark-macos.sh` (macOS/Linux) | Menjalankan `rona-bench`, lalu menjalankan aplikasi dengan `RONA_PERF=1`, mentrigger clip lewat MCP lokal, menangkap log `rona-perf`, menghitung statistik (p50/p95/max), mengevaluasi budget, dan menyimpan JSON. Default project keduanya adalah `library/projects/Rona Demo V020.rona`. |
| Evaluasi baseline | dokumen ini | Daftar beban modul, budget, hasil pengukuran, dan temuan bottleneck. |

Output JSON (`artifacts/benchmarks/benchmark-<timestamp>.json`, schema `rona-benchmark/1`):

```json
{
  "schema": "rona-benchmark/1",
  "gitCommit": "...",
  "host": { "cpu": "...", "cores": 4, "threads": 8, "ramGb": 15.7, "gpu": "...", "os": "..." },
  "micro": { "schema": "rona-bench/1", "results": [ { "id": "audio.bungee_1.0x", "medianMs": 72.5, "p95Ms": 73.9 } ] },
  "live": {
    "project": "Rona Demo.rona", "measuredFps": 19.8, "framesDelta": 238,
    "metrics": { "ui": { "p50": 0.70, "p95": 8.30, "max": 150.79 }, "audio": { "p50": 0.40, "p95": 1.06, "max": 1.43 } },
    "nodes": { "particle_render": { "p50": 27.8, "p95": 31.9, "max": 32.82 } }
  },
  "evaluation": { "overall": "FAIL", "checks": [ { "metric": "node", "p95Ms": 32.84, "budgetMs": 8.0, "status": "FAIL" } ] }
}
```

### Cara menjalankan

```powershell
# 1. Build target aplikasi + benchmark headless
cmake --build build-release --target rona rona-tests rona-bench

# 2. Micro + live benchmark (default project demo)
.\scripts\benchmark.ps1 -Exe build-release\bin\64bit\rona.exe `
  -MicroExe build-release\bin\64bit\rona-bench.exe -DurationSec 12

# 3. Skenario node visual / node audio
.\scripts\benchmark.ps1 -Exe build-release\bin\64bit\rona.exe -SkipMicro `
  -Project library\projects\sparks-particles.rona -DurationSec 10
.\scripts\benchmark.ps1 -Exe build-release\bin\64bit\rona.exe -SkipMicro `
  -Project library\nodes\audio\instrument\bassline_generator\demo.rona -DurationSec 10
```

`scripts/benchmark.ps1` menjalankan aplikasi dengan environment:
`RONA_PERF=1`, `RONA_PERF_LOG=1`, `RONA_NO_SPLASH=1`, `RONA_AUTOSAVE_DISABLE=1`,
`RONA_CACHE_DIR=<temp>` dan port MCP acak. Script menunggu project benar-benar selesai
terbuka (`rona: opened`) sebelum memanggil `video.set_output`, `composition.trigger` untuk
layer 0..3 column 0, menunggu durasi uji, mengambil `video.status` sebelum/sesudah, lalu
menutup aplikasi dan mem-parse log `rona-perf`. Preferensi Spout pengguna dipulihkan di
blok `finally` agar benchmark tidak mengubah setelan aplikasi.

### Metrik runtime (`perf_metrics`)

| Metrik | Arti | Sumber |
|---|---|---|
| `ui` | Waktu satu tick UI Qt (main thread) | `MainWindow::tick` -> `UiTick` |
| `frame` | Interval antar frame render komposisi | `composition_source.cpp` -> `VideoFrameInterval` |
| `fps` | FPS dari interval frame (p50) | diturunkan dari `frame` |
| `drops` | Counter kumulatif frame yang melewati 1.5x frame budget | `addFrameDrop` |
| `comp` | Waktu compositing scene OBS (D3D11) | `VideoComposition` |
| `prev` | Waktu render preview monitor | `VideoPreview` |
| `node` | Waktu render seluruh graph node visual | `VideoNodeRender` |
| `upload` | Waktu upload tekstur hasil node graph ke GPU | `VideoTextureUpload` |
| `audio` | Waktu proses satu blok audio 512 frame @48 kHz (~10.67 ms deadline) | `AudioEngineBlock` |
| `nodeaudio` | Waktu render audio node graph per blok | `AudioNodeBlock` |
| `wake` | Keterlambatan wake-up thread audio | `AudioWakeLate` |
| `xrun` | Jumlah audio block yang melewati deadline | `addAudioXrun` |
| `lat` | Estimasi latency output audio (ms) | `AudioEngine::estimatedOutputLatencyMs` |
| `peak`/`rms` | Level audio output | `updateAudioLevels` |
| `[node]` | p50/p95/max per tipe node (`NodeScopedTimer`) | node_graph_source.cpp |

### Budget evaluasi (default framework)

| Metrik | Budget p95 | Alasan |
|---|---:|---|
| `ui` | <= 5 ms | Tick UI harus selesai jauh di bawah frame 16.7 ms; p95 > 7.5 ms dianggap FAIL oleh script. |
| `audio` | <= 3.2 ms | <= 30% deadline blok 512 frame @48 kHz (10.67 ms). |
| `nodeaudio` | <= 3.2 ms | Sama dengan audio engine; xrun harus 0. |
| `xrun` | 0 | Tidak boleh ada underrun audio. |
| `wake` | <= 3 ms | Jitter wake-up audio rendah. |
| `comp` | <= 8 ms | Sisakan budget untuk node/upload pada target 60 fps 1080p. |
| `node` | <= 8 ms | Render graph node visual per frame. |
| `upload` | <= 4 ms | Upload tekstur GPU per frame. |
| `frame` | <= 20 ms | Target 60 fps (16.7 ms) dengan toleransi awal. |
| Micro `audio.bungee_*` | <= 250 ms / 5 s audio | Realtime factor >= 20x per voice. |
| Micro `audio.warp_cache_4s` | <= 300 ms | Warp cache 4 s selesai jauh di bawah 1 s. |
| Micro `audio.fft_5s` | <= 20 ms | Beban FFT real-time rendah. |
| Micro `audio.tempo_analysis_30s` | <= 100 ms | Analisis offline tidak mengganggu live. |
| Micro `media.clip_runtime_10s` | <= 0.1 ms | Transport headless sangat ringan. |
| Micro `nodes.compile_graph` (2000x) | <= 20 ms | Compile graph saat edit tidak boleh stall UI. |
| Micro `midi.sequencer_eval` (20kx) | <= 10 ms | Control-rate MIDI murah. |
| Micro `core.model_json_roundtrip` (20x) | <= 50 ms | Snapshot undo/JSON tidak berat. |

Script memberi status `PASS` (<= budget), `WARN` (<= 1.5x budget), `FAIL` (> 1.5x budget)
untuk metrik live yang ada.

## 2. Daftar beban tiap modul

| Modul | Path / area | Beban utama | Thread / pemicu | Diukur dengan | Budget | Baseline (i5-10310U) |
|---|---|---|---|---|---|---|
| UI / Qt | `src/rona/ui/*`, `main_window.cpp` | tick 30 Hz, rebuild inspector, refresh grid, repaint waveform/canvas, dialog | UI thread | `ui` (live) | p95 <= 5 ms | Demo p50 0.70 / p95 8.30 ms (max 150.79); sparks 0.12/5.23; bassline 0.12/2.71 |
| Video compositing | `engine/composition_source.cpp` | compositing layer D3D11, transition, effects per frame | OBS graphics thread | `comp`, `prev` | p95 <= 8 ms | Demo 1.17/5.64; sparks 24.84/36.15; bassline 18.11/20.14 |
| Node graph visual | `nodes/runtime/node_graph_source.cpp`, `src/nodes/modules/visual/*` | evaluasi node visual (generator/effect/particle/typography) per frame | OBS graphics thread | `node`, `[node]` | p95 <= 8 ms | Sparks 28.74/32.84; `particle_render` 27.8/31.9; bassline 16.53/17.76; `audio_ribbon` 16.52/17.70 |
| Texture upload node | `node_graph_source.cpp` | update/upload surface GPU | OBS graphics thread | `upload` | p95 <= 4 ms | Sparks 2.84/4.15; bassline 1.90/2.54 |
| Audio engine | `engine/audio_engine.cpp`, `audio_stretch.cpp` | mixing 512 frame, voice stretch Bungee, gain/pan/bus, FFT | audio thread + worker | `audio`, `wake`, `xrun` | p95 <= 3.2 ms, xrun 0 | Demo 0.40/1.06; sparks 0.07/0.22; bassline 0.37/0.63; xrun 0 semua |
| Audio node graph | `node_graph_source.cpp` audio producer, `nodes/modules/audio/*` | instrument/drum/bassline/MIDI ke audio block | audio callback | `nodeaudio`, `[node]` | p95 <= 3.2 ms, xrun 0 | Bassline 0.27/0.53 ms; `audio_ribbon` 16.5 ms (visual node) |
| MIDI sequencer | `nodes/modules/midi/*` | evaluasi tick range, voice scheduling, CC | control/audio tick | micro `midi.sequencer_eval` | 20k <= 10 ms | 3.46 ms (20k eval ranges) |
| Audio DSP offline | `media/audio_warp.cpp`, `audio_stretch.cpp`, `audio_fft.cpp`, `audio_peaks.cpp`, `audio_analysis.cpp` | render warp cache, stretch, FFT, peaks, tempo/transient analysis | worker thread | micro audio.* | lihat tabel | Bungee 0.5x/1x/2x: 92.5/72.5/96.7 ms per 5 s audio; warp 4 s: 143 ms; FFT 5 s: 3.75 ms; peaks 30 s: 5.30 ms; tempo 30 s: 5.17 ms |
| Media transport core | `src/syntetika/media/clip_runtime.cpp` | advance clock, lane snapshot, trim/warp policy | UI/engine | micro `media.clip_runtime_10s` | <= 0.1 ms per 10 s simulasi 8 lane | 0.006 ms |
| Domain & model | `src/rona/domain/*`, `project/project.cpp`, `model.cpp` | modulation eval, transform rect, JSON serialize/deserialize, undo snapshot | UI/render | micro domain.*, core.model_json_roundtrip | modulation 100k <= 10 ms; transform 100k <= 10 ms; JSON 20x <= 50 ms | 2.75 / 3.24 / 26.32 ms |
| Node registry & compile | `nodes/core/node_graph.cpp`, `node_registry.cpp` | compile graph, lookup spec node | UI edit/node graph init | micro nodes.* | 2000 compile <= 20 ms; 100k lookup <= 10 ms | 6.67 / 4.81 ms |
| HAP / media converter | `media/hap_convert.cpp`, `syntetika/media/hap_transcode.cpp` | arg builder, spawn FFmpeg, progress parse | UI + child process | micro `media.hap_args_builder` + manual convert | 100k build <= 150 ms | 111.4 ms / 100k (~1.1 us per build); konversi aktual tergantung disk/CPU |
| Project / package IO | `project/project.cpp` (miniz), autosave | zip/unzip media + JSON + thumbnail saat save/open | UI/background | smoke load/save, ukuran project | tidak boleh stall UI > 1 frame | belum diukur terpisah di live log; demo 30 MB load lolos smoke; paket media besar memperlambat load |
| Control surfaces / platform | `platform/midi_input`, `external_control`, `dashboard_server`, `resolume_link`, `mcp_server` | poll MIDI tiap 2 s, dashboard refresh <= 12.5 Hz, OSC/MCP lokal | UI/platform thread | masuk `ui` + smoke/MCP | p95 <= 5 ms | terlipat di `ui` (p50 < 0.7 ms saat idle) |
| Decode video/audio | OBS `obs-ffmpeg`, `media/media_source.cpp` | decode video (HAP intra-frame / H.264), AAC/PCM decode | decoder thread per source | tidak ada metrik khusus; terlihat di `frame`, `comp`, `audio` | no sustained drop/xrun | Demo 3 layer: comp ringan (p95 5.64 ms) tetapi frame interval 66 ms di rig uji; bottleneck di frame/output, bukan decode CPU audio |

Catatan: `drops` pada log adalah counter kumulatif sejak start; evaluasi sebaiknya memakai
selisih `drops` antar sampel atau `frame` interval. `prev` 0 pada baseline karena preview
monitor tidak dirender terpisah saat jendela/context uji; `upload/node` 0 pada demo karena
tidak ada node graph visual yang aktif.

## 3. Hasil baseline (24 Des 2026)

Lingkungan: Intel Core i5-10310U (4 core / 8 thread), RAM 15.7 GB, Intel UHD Graphics,
Windows 11 Pro, build `Release` 0.1.0, aplikasi jendela desktop dengan output/Spout
diaktifkan dan project demo bersih dari git HEAD.

### Headless micro (`rona-bench.exe`)

| Case | Modul | Unit | Median | p95 | Ops/s |
|---|---|---|---:|---:|---:|
| domain.modulation_eval | domain | 100k evals | 2.75 ms | 5.63 ms | 363.6 |
| domain.transform_rect | domain | 100k rects | 3.24 ms | 3.29 ms | 308.4 |
| nodes.compile_graph | nodes | 2000 compiles | 6.67 ms | 6.92 ms | 149.8 |
| nodes.spec_lookup | nodes | 100k lookups | 4.81 ms | 4.83 ms | 208.1 |
| midi.sequencer_eval | midi | 20k eval ranges | 3.46 ms | 3.50 ms | 289.5 |
| audio.fft_5s | audio | 5 s audio blocks | 3.75 ms | 3.84 ms | 266.9 |
| audio.bungee_0.5x | audio | 5 s audio blocks | 92.45 ms | 93.89 ms | 10.8 |
| audio.bungee_1.0x | audio | 5 s audio blocks | 72.51 ms | 73.92 ms | 13.8 |
| audio.bungee_2.0x | audio | 5 s audio blocks | 96.70 ms | 98.29 ms | 10.3 |
| audio.peaks_30s | audio | 30 s PCM | 5.30 ms | 6.10 ms | 188.8 |
| audio.tempo_analysis_30s | audio | 30 s PCM | 5.17 ms | 5.17 ms | 193.6 |
| audio.warp_cache_4s | audio | 4 s warp cache | 143.17 ms | 143.17 ms | 7.0 |
| media.clip_runtime_10s | media | 10 s @ 60 Hz, 8 lanes | 0.006 ms | 0.006 ms | 161290.3 |
| media.hap_args_builder | media | 100k builds | 111.44 ms | 111.99 ms | 9.0 |
| core.model_json_roundtrip | core | 20 roundtrips | 26.32 ms | 26.53 ms | 38.0 |

Realtime factor yang bisa dibaca: Bungee ~54-69x realtime per voice (5 s audio selesai
72-97 ms), warp cache 4 s selesai ~143 ms (~28x realtime), FFT 5 s 3.75 ms (>1300x).

### Live runtime (3 skenario)

| Skenario | frames / fps | `ui` p50/p95 | `comp` p50/p95 | `node` p50/p95 | `upload` p95 | `audio` p50/p95 | `nodeaudio` p95 | `wake` p95 | `xrun` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Demo AV (3 layer, 12 s) | 238 / 19.8 | 0.70 / 8.30 | 1.17 / 5.64 | 0 | 0 | 0.40 / 1.06 | 0 | 2.21 | 0 |
| Sparks particles (10 s) | 177 / 17.7 | 0.12 / 5.23 | 24.84 / 36.15 | 28.74 / 32.84 | 4.15 | 0.07 / 0.22 | 0 | 1.99 | 0 |
| Bassline node audio (10 s) | 295 / 29.5 | 0.12 / 2.71 | 18.11 / 20.14 | 16.53 / 17.76 | 2.54 | 0.37 / 0.63 | 0.53 | 1.96 | 0 |

Semua nilai waktu dalam milidetik. Per-node teratas:

- `particle_render`: p50 27.8 / p95 31.9 ms (sparks) -> **FAIL** budget node.
- `audio_ribbon`: p50 16.52 / p95 17.70 ms (bassline) -> **FAIL** budget node.

## 4. Analisa & evaluasi baseline

**Sehat / headroom besar**
- Audio engine dan audio node graph sangat ringan: p95 < 1.1 ms vs deadline 10.67 ms,
  `xrun=0` di semua skenario. Bungee dan warp cache punya headroom realtime besar.
- Domain, MIDI sequencer, node compile, model JSON, media transport, HAP arg builder
  semuanya jauh di bawah budget micro.
- UI idle tick konsisten < 0.7 ms p50.

**Bottleneck utama (FAIL/WARN)**
1. **Node visual berat**: `particle_render` ~32 ms p95 dan `audio_ribbon` ~17.7 ms p95
   melebihi budget 8 ms; akibatnya `comp` ikut naik (20-36 ms) dan frame turun ke ~18-30 fps.
   Rekomendasi: turunkan jumlah partikel/resolusi node, cache hasil static, atau batasi
   jumlah layer node visual aktif; target p95 node <= 8 ms.
2. **Frame interval / drops**: live benchmark rig uji mencatat `frame` p95 33-67 ms
   (fps 17-30) saat output/Spout aktif. Ini adalah sinyal utama untuk tuning render/output;
   perlu dibandingkan dengan output monitor biasa dan profiling GPU (RenderDoc/PIX) untuk
   memisahkan biaya node graph vs output/Spout.
3. **UI tick spikes**: demo `ui` p95 8.30 ms dan max sesaat 150 ms (kemungkinan saat startup
   / rebuild panel / load); p50 tetap < 1 ms. Rekomendasi: jaga rebuild inspector tetap
   lazy/debounced (sudah dilakukan sebagian) dan hindari pekerjaan berat di handler kontrol.
4. **Composition cost**: `comp` > 8 ms pada sparks/bassline karena node graph visual; setelah
   node dioptimalkan, ukur ulang dengan project yang sama untuk melihat penurunan `comp`.

## 5. Cara memperluas framework

1. **Tambah metrik runtime**: tambahkan nilai di `rona::perf::Metric`, nama di
   `metricName()`, lalu bungkus operasi dengan `perf::ScopedTimer` atau panggil
   `perf::perf().record(...)`. Tambahkan field ke `Snapshot`, `logIfDue()`, dan
   `hudLine()` bila perlu.
2. **Node baru**: `NodeScopedTimer` di `node_graph_source.cpp` sudah otomatis merekam
   `[node]` p50/p95/max; tidak perlu perubahan framework untuk node visual/audio.
3. **Tambah micro-benchmark**: tambahkan `results.push_back(measure(...))` di
   `benchmarks/rona_bench.cpp` dengan `id` berformat `<modul>.<nama>`, tentukan unit dan
   budget di dokumen ini.
4. **Tambah skenario live**: jalankan `scripts/benchmark.ps1 -Project <file.rona>
   -DurationSec <detik>`; script memakai trigger layer 0..3 column 0. Untuk skenario
   khusus, tambahkan urutan MCP di blok trigger script dan simpan hasil JSON sebagai
   pembanding baseline.
5. **Analisa tren**: bandingkan `medianMs`/`p95Ms` micro dan metrik live antar commit
   (`gitCommit` ada di JSON). Fokus pada regresi p95 dan xrun/drops, bukan hanya rata-rata.


## 6. Perbaikan pacing, compositing, dan hasil terbaru

Setelah baseline di atas, bottleneck utama yang ditemukan dan diperbaiki:

1. **Present monitor tidak lagi menserialisasi vblank di video thread libobs.** Sebelumnya
   setiap `PreviewDisplay` memakai `obs_display` (`Present(1, 0)`); dua monitor (Preview +
   Composition) membuat video tick tertahan di 30/20 fps, dan output/projector menambah
   beban yang sama. Sekarang semua monitor (termasuk OutputWindow) memakai
   `RawWindowPresenter` (`src/rona/ui/raw_presenter.{h,cpp}`): swap chain flip-model sendiri
   dengan `Present(0, 0)` non-blocking. Satu tick callback libobs mengomposisikan frame sekali
   lalu mem-present semua jendela; ini juga menjaga komposisi/Spout tetap jalan ketika dock
   monitor tersembunyi.
   - Dampak: `frame` p95 turun dari 33-67 ms menjadi ~18 ms; fps demo 19.8 -> ~60 fps.
2. **Preview Selection dirender pada resolusi monitor**, bukan 1920x1080 penuh; menghemat
   biaya fill-rate GPU untuk monitor kecil tanpa mengubah koordinat transform.
3. **Pipeline effect lebih ringan**: layer tanpa post-transform effect dibatch ke satu render
   scene OBS (tidak diisolasi + composite per layer); drop shadow memakai blur alpha
   setengah resolusi (9-tap) dan untuk blend Normal digabung ke satu pass composite di atas
   accumulator. Ini memangkas biaya GPU/CPU pada layer efek tanpa mengubah tampilan.
4. **Proxy builder tidak dijalankan serentak saat project dibuka.** Proxy keyframe-dense
   yang sudah ada di cache tetap dipakai; yang belum ada dibangun lazy saat clip
   ditambahkan/di-edit, sehingga ffmpeg latar tidak merebut CPU saat playback baru mulai
   (terasa pada project H.264 di laptop 4-core / power-throttled).
5. **Node visual berat sementara disembunyikan dari palette & katalog** (`particle_render`,
   `particle_simulate`, `orbit_camera`, `points_generator`, `particle_morph`, `audio_ribbon`),
   beserta source family `particle_sparks`; template bassline/physics memakai generator
   ringan. Spec node tetap bisa di-resolve `findNodeType` agar graph `.rona` lama tetap dapat
   di-parse/compile, dan `nodeTypeSpecs()` (palette/UI) menyaring node tersembunyi.
6. **Benchmark script** sekarang menunggu project selesai dibuka sebelum trigger dan
   memulihkan preferensi Spout setelah run, sehingga pengukuran tidak race dengan startup.

### Hasil live setelah perbaikan (8 s, project demo HAP, Intel UHD, laptop throttled)

| Metrik | p50 | p95 | max | Budget p95 | Status |
|---|---:|---:|---:|---:|---|
| `ui` | 0.12 | 1.09 | 66.87 | 5.00 | PASS |
| `frame` | 16.67 | 18.03 | 45.18 | 20.00 | PASS |
| `comp` | 0.10 | 0.21 | 32.36 | 8.00 | PASS |
| `audio` | 0.30 | 1.02 | 1.66 | 3.20 | PASS |
| `wake` | 1.13 | 1.97 | 2.68 | 3.00 | PASS |
| `xrun` | 0 | 0 | 0 | 0 | PASS |

Frames terukur: `36 -> 518` (60.2 fps), evaluation: **PASS**. Sebelumnya baseline Demo AV
mencatat 238 frame / 19.8 fps dengan `frame` p95 ~33-67 ms. Micro-benchmark tetap sama
(15 kasus, tidak ada regresi berarti; nilai sedikit bergeser karena frekuensi CPU throttled).

Sisa catatan:
- Beberapa host laptop sangat throttled (CPU performance ~35% saat baterai rendah) masih bisa
  menunjukkan `frame` max spike saat startup/decoding; p95 sudah dalam budget tetapi margin
  p95 dekat 20 ms, jadi regresi baru perlu diwaspadai.
- `sparks-particles.rona` / graph lama yang memakai node tersembunyi masih bisa dijalankan
  untuk kompatibilitas, tetapi node tersebut tidak muncul di palette sampai dibangun ulang.
- Prioritas lanjutan: optimasi `comp` untuk graph node visual non-hidden (mis. metaballs /
  voronoi / parametric_3d), guard UI tick spikes saat rebuild inspector, dan ramp-up audio
  callback jitter.


## 7. Sinkronisasi template AV dengan BPM master & metronome

Semua jalur waktu musikal kini mengacu ke satu master beat yang dihitung di thread audio
48 kHz:

- `AudioEngine` menyimpan `transportBeat_` per blok audio dan menerbitkannya ke UI
  (`transportBeat()`). Metronome (`renderTransportMetronome`) dan semua producer node graph
  menerima `blockStartBeat`, `masterBpm`, dan `transportPaused` yang sama pada blok yang sama,
  sehingga click metronome dan event audio template AV jatuh pada sampel yang sama.
- Click metronome berada di beat bulat `0, 1, 2, 3, ...` (beat 0 dan tiap 4 beat diaksen),
  dilacak dalam satuan beat (`nextClickBeat_`) agar perubahan tempo tidak menggeser click.
- Thread video node graph mengikuti `audioBeat` dan mengintegrasikan waktu visual dari delta
  beat (`nodeTick`), jadi perubahan BPM tetap kontinu secara fase. Pause global membekukan
  master beat dan semua template.
- `MainWindow::tick()` menyalin `transportBeat()` ke `clock_` UI (fallback `clock_.advance`
  hanya bila audio engine tidak berjalan) dan mendorong tempo + status pause ke engine tiap
  tick, sehingga buka project / undo / restore BPM tidak meninggalkan tempo lama.
- `LayerSynthEngine` menerima `masterBeat` dan `transportPaused` yang sama pada setiap blok
  dari `AudioEngine::renderScene`; master beat layer tidak lagi berjalan sendiri dan tidak
  lagi di-reset ke 0 oleh clip DAW pertama. Clip MIDI/DAW yang di-trigger di-phase-lock ke
  master beat (`fmod(masterBeat, loopLen)`), sehingga grid clip, click metronome, dan event
  audio node graph selalu sefase.
- Tombol **RESYNC** memanggil `AudioEngine::resyncTransport(0)` + hard-resync layer synth:
  master beat, anchor click metronome, seluruh layer aktif (MIDI/DAW phase, media cue/In,
  restart source node graph), dan `clock_` UI serentak mulai dari beat 0 pada blok audio
  berikutnya. Queue launch yang belum jatuh dibatalkan agar tidak memakai batas beat lama.

Audit template AV (`src/extensions/source/source_catalog.cpp`):

| Family | Sumber grid | Perbaikan / status |
|---|---|---|
| `drum_visual` | 16n (240 tick), swing 0 (preset gamelan sengaja bergaya swing) | Event NoteOn tepat di grid |
| `euclidean_drums` | Ring 16/16/12/8 step per bar | Event tepat di grid ring masing-masing |
| `euclidean_gamelan` | Ring 16/12/8/10 + chorder strum 24 tick | Event dan strum tepat grid |
| `acid_tunnel` | M185 16n + note echo 8nt | `note_echo.humanize = 0` agar echo tidak jitter |
| `wavetable_bass` | Sequencer 16n + ratchet | `micro_timing = 0` menghapus offset acak |
| `bassline_generator` | Loop 1 bar di beat 0 | Visual spiral kini dimodulasi `bass.mod` ke `thickness`/`angle` |
| `physics_plucks` | Bouncing balls step 16 tick di grid beat + cycle pre-roll | Integrasi fisika tidak lagi meleset di batas blok; cycle 4 bar mulai tepat di beat 0 |
| `arp_superformula` | M185 8n -> chorder -> arpeggiator 16n | Event tepat grid |

Verifikasi:

- `rona-tests`: **6760 assertion / 132 test case lulus**, termasuk uji phase cycle Bouncing
  Balls (blok 47 tick vs mulai tengah cycle) dan uji template.
- Perekaman log event MIDI semua 8 template pada transport 120 BPM: seluruh NoteOn berada
  tepat di grid tick yang diharapkan; penempatan sampel dalam blok <= 0.21 ms.
- Live benchmark demo HAP tetap **PASS** (60.1 fps, `frame` p95 18.31 ms, `audio` p95 1.03 ms,
  `xrun` 0).


## Tahap A - ClipGraph v3 measurement & stabilization (25 Des 2026)

Lingkungan: Intel Core i5-10310U (4 core / 8 thread), 15.7 GB RAM, Intel UHD Graphics,
Windows 11 Pro, build Release `4a2727a` + benchmark tambahan.

### Smoke test

- Headless `RONA_SMOKE=1`: `obs=1 camera=1 audio_in=1 image=1 media=1 composition=1`.
- App smoke `library/projects/rona-complete-av-demo.rona`: frames `0 -> 67`, 1920x1080.
- App smoke project uji 8x16 ClipGraph v3 (`clipgraph-8x16.rona`, media + MIDI + clip
  instrument): frames `2 -> 152`, 1280x720; trigger layer 0 col 0/1/3 (video, MIDI,
  MIDI + clip instrument) berhasil, audio peak nonzero, `xrun=0`, `fps=60`,
  `lat=10.7 ms`, `audio p95 0.29 ms`.

### Headless 8 layer x 16 kolom (128 clip)

| Ukuran / operasi | Hasil |
|---|---:|
| JSON Composition (128 clip graph v3 + MIDI + clip instrument) | 706 KB (5.5 KB/clip) |
| JSON roundtrip 8x16 | 56-68 ms |
| Copy 40 undo snapshot penuh (baseline benchmark) | 292-426 ms (~7-11 ms/snapshot) |
| Estimasi JSON 40 snapshot penuh | ~28-29 MB |
| Undo snapshot structural sharing, 40 edit berurutan | 96 ms total (~2.4 ms/edit) |
| Estimasi memori history 40 edit (unik) | 3.6 MB (~8x lebih kecil) |
| `syncClipGraphFromClip` 1 pass 128 clip | ~10 ms |
| Save + load project 8x16 (media kecil) | 152-163 ms |
| Ukuran `.rona` terkompresi 8x16 | 43-54 KB |

Temuan & tindakan:
- `commitUndo` sebelumnya menyalin Composition penuh dua kali per edit (capture current +
  copy baseline ke stack). Sekarang baseline di-move ke undo stack dan current di-move ke
  baseline; undo/redo juga memindahkan snapshot, bukan menyalin ulang.
- `syncConvertedClipGraphsLocked` tidak lagi menyinkronkan graph v3 (canonical) saat
  autosave/save; hanya graph legacy v2/wrapper.
- **Mitigasi RAM undo snapshot (selesai):**
  - Snapshot undo/redo memakai structural sharing (`core::UndoSnapshot`,
    `src/rona/domain/undo_snapshot.{h,cpp}`): metadata Composition disalin, sedangkan tiap
    clip disimpan sebagai `shared_ptr<const Clip>` immutable. Snapshot berikutnya memakai
    ulang pointer clip yang tidak berubah, jadi satu edit hanya menyalin clip yang berubah
    (bukan seluruh dokumen).
  - Anggaran RAM adaptif di `MainWindow::trimUndoHistory()`: maksimal 40 langkah dan
    64 MB estimasi unik (metadata + clip unik lintas snapshot undo/redo). Entri tertua
    dibuang lebih dulu; minimal satu langkah undo selalu dipertahankan.
  - Hasil ukur ulang 8x16 (128 clip ClipGraph v3, 40 edit berurutan): capture 40 snapshot
    96 ms (vs 426 ms untuk 40 salinan penuh), estimasi memori history 3.6 MB vs 29.0 MB
    salinan penuh (~8x lebih kecil). Benchmark: `core.undo_shared_edit40` vs
    `core.clipgraph_v3_snapshot40`.
  - Test: `undo snapshot shares unchanged clips and materializes edits` (pointer sharing,
    materialize, absorb media duration, structural change, deck clips).

### Live benchmark `rona-complete-av-demo.rona`

- `ui` p50 0.22-0.29 ms, p95 4.51-7.84 ms (spike UI existing).
- `audio` p50 1.61-1.85 ms, p95 3.30-4.15 ms, max 6.3 ms, `xrun=0`, `lat=10.7 ms`.
- `wake` p95 1.95-2.00 ms; `nodeaudio` p95 0.64-0.66 ms.
- Idle app dengan project demo: ~1.5% total CPU (8 thread), working set ~160 MB.
- Catatan: `comp`/`node`/`frame` masih FAIL budget di iGPU i5-10310U seperti baseline
  sebelumnya; bukan regresi dari ClipGraph (project benchmark memakai node graph visual).


## 8. Benchmark project default `Rona Demo V020` (27 Des 2026)

Project default (4 layer global × 8 kolom, **5 halaman berbasis genre**: Tech House, Acid
Trance, Dubstep, Drum & Bass, Gamelan Fusion; media tertanam, Dashboard, audio bus, layer
groups, layer effect + clip effect, wavetable/clip instruments) dipakai sebagai bahan
benchmark resmi. Setiap halaman memakai genre musik yang sama di semua layer/clip.
Script `scripts/benchmark-macos.sh` adalah padanan lintas-platform dari `benchmark.ps1`
(keduanya default ke project ini dan mentrigger layer 0–3).

```bash
# Release build + benchmark lengkap (micro + live) — Page 1 (Tech House) 4 layer
cmake --build build-Release --target rona rona-bench
./scripts/benchmark-macos.sh --exe build-Release/bin/rona \
  --micro-exe build-Release/bin/rona-bench --duration 10 --layers 0-3
# Skenario fokus G6 (layer 1: AV scene + layer effect + clip effect + crossfade)
./scripts/benchmark-macos.sh --exe build-Release/bin/rona --layers 0 --duration 8 --skip-micro
# Halaman lain diuji lewat hook RONA_TEST_DECK=1..4 (Page 2-5)
```

Lingkungan: Apple M1 (8 core, 8 GB RAM), macOS 27.2.1, build `Release` 0.2.0.

### Live runtime

| Skenario | frames / fps | `ui` p50/p95 | `frame` p95 | `comp` p50/p95 | `node` p95 | `upload` p95 | `audio` p95 | `nodeaudio` p95 | `wake` p95 | xrun |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Layer 1 saja (G6: AV scene + clip effect + layer effect), 8 s | 484 / 60.0 | 0.06 / 0.31 | 16.76 | 2.22 / 2.68 | 1.83 | 0.41 | 0.26 | 0.19 | 2.42 | 0 |
| Page 1 Tech House — 4 layer penuh, 10 s | 599 / 59.3 | 0.06 / 0.34 | 17.59 | 10.63 / 11.70 | 5.12 | 0.44 | 0.41 | 0.13 | 2.38 | 0 |

Nilai milidetik. Skenario layer 1 **PASS** semua budget (G6.4: layer effect + clip effect
lewat jalur isolasi/merge tetap 60 fps). Skenario 4 layer Page 1 **WARN** di `comp` p95
11.70 ms (budget 8 ms; batas WARN 12 ms) tetapi `frame` p95 17.59 ms (59.3 fps), `ui`,
`node` 5.12 ms, `upload`, `audio` 0.41 ms, `nodeaudio` 0.13 ms, `wake` 2.38 ms, dan xrun
semua **PASS**. Bottleneck `comp` berasal dari 4 layer visual 1080p aktif bersamaan (masing-
masing dengan clip effect + blend Screen dan `render3d` p95 4.54 ms); audio sangat ringan.
Semua halaman genre lain (Page 2–5) diuji runtime lewat `RONA_TEST_DECK`: video 1920×1080
bergerak, audio peak 0.02–0.27, tidak ada error graph.

### Headless micro (`rona-bench`, 20 kasus)

| Case | Median | p95 |
|---|---:|---:|
| domain.modulation_eval (100k) | 0.972 ms | 1.060 ms |
| domain.transform_rect (100k) | 0.620 ms | 0.643 ms |
| nodes.compile_graph (2000x) | 5.165 ms | 5.504 ms |
| nodes.spec_lookup (100k) | 1.267 ms | 1.285 ms |
| midi.sequencer_eval (20k) | 1.122 ms | 1.122 ms |
| audio.fft_5s | 3.553 ms | 3.661 ms |
| audio.bungee_0.5x / 1.0x / 2.0x | 40.20 / 31.96 / 40.23 ms | 40.21 / 32.22 / 40.32 ms |
| audio.peaks_30s | 3.405 ms | 3.405 ms |
| audio.tempo_analysis_30s | 3.269 ms | 3.269 ms |
| audio.warp_cache_4s | 67.707 ms | 67.707 ms |
| media.clip_runtime_10s | 0.004 ms | 0.004 ms |
| media.hap_args_builder (100k) | 22.070 ms | 22.237 ms |
| core.model_json_roundtrip (20x) | 5.463 ms | 5.492 ms |
| core.clipgraph_v3_json_roundtrip | 8.868 ms | 9.101 ms |
| core.clipgraph_v3_snapshot40 | 41.904 ms | 43.116 ms |
| core.undo_shared_edit40 | 9.966 ms | 10.090 ms |
| core.clipgraph_v3_sync_8x16 | 0.886 ms | 0.889 ms |
| core.clipgraph_v3_save_load | 46.903 ms | 46.903 ms |

Semua micro case jauh di bawah budget; project `.rona` berisi 4 layer × 5 halaman genre
(160 clip) plus 4 media tertanam hanya 0,79 MB. Output JSON tersimpan di
`artifacts/benchmarks/`.
