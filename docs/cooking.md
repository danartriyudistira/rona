# RONA Cooking (Freeze / Cook Clip)

Status: **Step 1-5 selesai** - core contract, hash, cache layout, cleanup, offline
renderer/encoder visual + audio, runtime cooked playback, serta UI Freeze/Unlock/Recook.
Integrasi Timeline M2/M3 menyusul saat runtime Timeline dikerjakan.

Cooking adalah cache derived untuk clip: definisi clip yang berat (node graph, 3D, SVG,
text, drop shadow, efek; atau MIDI + instrumen internal/VST) dirender sekali ke cache,
lalu saat live clip memutar hasil tersebut. Untuk clip visual, output dibake menjadi file
HAP/HAPQ. Untuk audio, sidecar PCM f32 48 kHz stereo dibake dari node graph audio atau
instrumen clip/layer/VST. Ini adalah optimasi performa, bukan fitur export/bounce (export
tetap v0.4+).

## Kontrak inti

Modul headless: `src/rona/domain/cook.h` / `cook.cpp`.

- `CookRecipe`: parameter output yang mempengaruhi hasil bake - `width`, `height`, `fps`,
  `bpm`, `length_ticks` (PPQ 1920), `codec`, dan `audio_context_hash` opsional (hash
  instrumen layer yang ikut dibake; kosong untuk cook visual/clip-instrument saja agar key
  cook lama tidak berubah).
- `CookMeta` (menempel di `Clip::cook`, additive di JSON clip):
  - `enabled`: flag frozen/aktif.
  - `cook_key`: hash definisi clip + recipe + isi asset.
  - `file`: nama file visual relatif di cache (`<clipId>-<key>.mov`); kosong untuk
    cook audio-only.
  - `width`, `height`, `fps`, `frames`, `duration_secs`, `length_ticks`, `baked_bpm`,
    `codec`, `created_at`, `loop`.
  - `has_audio`, `audio_file`, `audio_frames`, `audio_sample_rate`,
    `audio_context_hash`: sidecar audio cooked (raw interleaved stereo float32 @ 48 kHz,
    `<clipId>-<key>.f32`, format yang sama dengan cache `PcmClip`) dan konteks instrumen.
- Metadata hanya ditulis bila bukan default, sehingga JSON clip lama tidak berubah.
  Metadata ini derived: boleh hilang, stale, atau dihapus tanpa merusak clip.

## Hash cook

`cookKeyFor(clip, recipe, projectDir)` = FNV-1a 64-bit (16 hex) dari:

1. Definisi clip (`source`, `params`, `transform`, `clip_graph`, `midi_clip`,
   timing/speed, `input_recording`, `macros`, dll).
2. `CookRecipe` (termasuk `audio_context_hash` bila non-kosong).
3. Daftar asset yang direferensikan clip: path, exists, ukuran, hash isi file. Path relatif
   di-resolve terhadap `projectDir`.

Field non-visual/volatile dikecualikan: `id`, `name`, `color`, `playhead`, autopilot,
trigger settings, transition settings, `effects`, dan `pre_transform_count`. Rename clip
atau edit clip effect tidak meng-invalidate cook; edit graph/parameter/asset/recipe atau
instrumen layer yang dibake meng-invalidate.

## Cache dan status

- Direktori: `<cacheRoot>/Cooked/<projectKey>/`.
- `cookProjectKey(projectPath)` = stem project + hash path (atau `unsaved`).
- File visual: `cookFileName(clipId, cookKey)` = `<clipId>-<cookKey>.mov`.
- File audio: `cookAudioFileName(clipId, cookKey)` = `<clipId>-<cookKey>.f32`;
  `cookAudioPathFor(...)` mengembalikan path lengkap di cache project.
- `evaluateCookStatus(meta, currentKey, cacheDir)`:
  - `enabled == false` -> `Live`
  - key berbeda -> `NeedsRecook`
  - key sama tapi file visual atau audio sidecar yang direferensikan tidak ada -> `Missing`
  - semua file yang direferensikan ada -> `Cooked`
- `cleanupCookCache(dir, keep)` menghapus file regular di direktori cook yang tidak
  direferensikan `meta.file`/`meta.audio_file` dari meta `keep`, dan melaporkan jumlah
  file dihapus/ukuran dibebaskan.

## Offline cook worker

- `src/media/cook_job.h/.cpp` - `CookJob`:
  - `CookJobRequest { clip, recipe, cacheRoot, projectPath, projectDir, layerInstrument,
    cookKey? }`.
  - Berjalan di worker thread; callback `onProgress(frame,total,progress)` (di-throttle
    100 ms) dan `onFinished(ok,error,outputPath,meta)` dikirim ke Qt thread pemilik job.
  - `cancel()` mematikan FFmpeg dan menghapus file sementara `.part`.
  - Output visual ditulis ke file sementara lalu di-rename atomik ke
    `<cacheRoot>/Cooked/<projectKey>/<clipId>-<key>.mov`; sidecar audio ke
    `<clipId>-<key>.f32`.
  - Path media relatif di-resolve terhadap `projectDir` sebelum render.
- `src/nodes/runtime/node_graph_preview.h/.cpp` - `NodeGraphFrameRenderer`:
  - Renderer offline reusable dengan `VisualRenderPool` privat (tidak berebut pool
    preview Node Editor), memakai pipeline visual yang sama dengan source `rona_nodes`.
  - Output frame di-flatten di atas hitam (format BGRA/ARGB32 premultiplied).
- `src/syntetika/media/hap_transcode.h/.cpp` - `RawHapEncodeOptions` +
  `buildRawHapFfmpegArgs`: FFmpeg menerima frame BGRA mentah lewat `pipe:0`, encode
  MOV HAP/HAPQ (`hap_q` / `hap`) tanpa audio. Dimensi dibulatkan ke kelipatan 4
  (`alignHapDimension`, 16..4096).
- Bake audio:
  - Node graph audio (`audio_output`) dirender offline memakai `renderAudioBlock` yang
    sama dengan runtime, termasuk sequencer/MIDI node, synth/drum node, dan audio FX.
  - MIDI clip yang dirutekan ke Layer Instrument (internal synth/drum atau VST) dan
    Clip Instrument di ClipGraph dirender memakai `LayerSynthEngine` privat pada 48 kHz,
    sample-accurate terhadap BPM/length siklus resep.
  - `CookCapabilities` (`cookCapabilitiesForClip`) menentukan apakah clip punya output
    visual, audio, atau keduanya. Clip audio-only menghasilkan `.f32` tanpa `.mov`; graph
    tanpa output visual tetapi punya audio otomatis menjadi audio-only cook.
- Smoke offline:
  - `RONA_COOK_SMOKE=1` - render + encode 15 frame 320x180 dari graph default lalu
    memverifikasi file HAP.
  - `RONA_COOK_AUDIO_SMOKE=1` - bake MIDI clip + instrumen internal menjadi `.f32`,
    memverifikasi metadata, key, ukuran, dan PCM non-silent.
  - `RONA_COOK_DEBUG=1` mencetak timing tahap.

## Runtime cooked playback

- `CompositionSource` memeriksa `clip.cook`: bila `enabled`, `cook_key` cocok dengan
  definisi clip saat ini (diverifikasi sekali per key lalu di-cache per context), dan file
  HAP ada di cache project, clip diputar dari file cooked via source video loop
  (`ffmpeg_source`, `hw_decode=false`) alih-alih mengevaluasi node graph.
- Source cooked memakai identitas cache `cooked|<path>|<key>` sehingga Freeze, Unlock,
  Recook, atau perpindahan project otomatis mengganti source pada frame berikutnya.
- Item cooked memakai bounds full-canvas dan melewati transform clip (transform sudah
  di-bake); `sourceLooks[...].cooked` mencegah SourceUpdate/param_patch live mengganggu
  decoder cooked.
- Audio cooked: `MainWindow::syncAudioEngine` memverifikasi key + konteks instrumen layer,
  lalu memutar sidecar `.f32` lewat `AudioEngine` (`AudioClipSpec::directPcm`, memory-map
  langsung tanpa decode FFmpeg). Live MIDI/instrument track untuk clip tersebut tidak
  dibangkitkan sehingga tidak dobel. Layer Audio FX tetap live di atas audio cooked.
- Cook audio-only (tanpa `.mov`) menekan source node graph live; bila key/file hilang atau
  instrumen layer berubah, runtime otomatis fallback ke jalur live.
- `MainWindow` menyinkronkan `mix_.cookCacheDir` / `cookProjectDir` saat project dibuka,
  disimpan, atau di-reset; Save As menyalin file cooked visual + audio ke direktori cache
  project baru.

## UI Freeze / Cook

- Aksi cook ada di **klik kanan cell clip**:
  - **Freeze & Cook** - dialog progress (frame/total, Cancel), lalu clip menjadi
    `Frozen / Cooked`.
  - Saat frozen, kontrol node/source di Clip panel disembunyikan dan Node Editor menolak
    dibuka sampai clip di-unlock. Section **Effects** tetap tampil dan bisa diedit karena
    cook hanya membekukan output node; clip effects live di atas cooked source. Hash cook
    tidak memasukkan `effects`/`pre_transform_count`.
  - **Unlock & Edit (Cooked)** - clip kembali live dan bisa diedit; cache tetap disimpan.
  - **Recook** - bake ulang definisi terbaru. Recook saat frozen otomatis melepas source
    cooked dulu agar file lama tidak terkunci decoder (Windows).
- Section **Freeze / Cook** tidak lagi ditampilkan di panel Clip.
- `File > Cleanup Cook Cache` menghapus file di direktori cook yang tidak direferensikan
  clip mana pun.
- Resep default: lebar/tinggi komposisi (max 1920, kelipatan 4), 60 fps, BPM komposisi,
  HAPQ; panjang siklus mengikuti `midi_clip.length_beats`, lalu `sync_beats`, lalu
  `sync_secs`, default 8 beat (2 bar).
- Mendukung clip `rona_nodes` dan ClipGraph dengan node visual, node graph audio, MIDI
  clip + Layer Instrument (internal/VST), dan Clip Instrument. Clip media polos (tanpa
  node/audio graph) tidak memerlukan cook.
- Test hook: `RONA_TEST_FREEZE=1` menjalankan Freeze pada clip visual pertama lewat jalur
  UI; `RONA_COOK_DEBUG=1` mencatat timing cook dan source cooked yang diputar.

## Sinkronisasi dengan Timeline v0.3

- Cook menempel di definisi clip (`clipId` pool); semua `Placement` dengan `clipId` sama
  memakai cooked file yang sama.
- Runtime voice/playback tetap per `placementId`; decoder/cache file boleh dishare per
  `clipId`/`cookKey`.
- Freeze mengunci definisi clip, bukan placement: move/trim/split/duplicate/loop-extend
  placement tetap boleh.
- Satu siklus cook disimpan dalam ticks (PPQ 1920) dan dibake memakai `baked_bpm`; BPM
  termasuk hash, sehingga perubahan BPM menandai cook `NeedsRecook`.
- Recook meng-invalidate semua placement yang memakai `clipId` tersebut.

## Berikutnya (integrasi Timeline v0.3)

Saat runtime Timeline M2/M3 dikerjakan: cooked clip dipakai lewat `clipId` pool,
decoder/file dishare antar-placement, voice/transport tetap per `placementId`, dan
`offsetTick`/`lengthTicks`/`loop` Timeline dipetakan ke waktu file cooked.
