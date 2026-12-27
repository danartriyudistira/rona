# RONA — Kontrak Fondasi v0.2 (G2.1, G3.1, G4.1/G4.6, G5.1)

Status: 26 Desember 2026. Dokumen ini mengunci kontrak desain yang dirujuk
`docs/roadmap-v0.2-tasks.md` dan `docs/roadmap-v0.3-timeline.md`; implementasi inti
(G2.2 `TransportScheduler`, G3.2 `ClipIndex`, G4.2 `SessionController`, G5.2
`shouldSkipAudioBlock`) sudah ada dan teruji tanpa Qt/OBS.

## 1. Keputusan M0 yang dipakai

Semua default roadmap §12 diterima tanpa perubahan:

1. **Clip pool** pindah ke `Composition.clips` pada format v3 (`minReader: 3`); proyek
   lama (v2) dibaca lewat loader yang membentuk pool in-memory. Sampai M1 v0.3, Session
   tetap memakai JSON v2 dan `Layer::id` hanya additive di memori (`ensureLayerIds`).
2. **Satu `Timeline`** per composition lintas deck; placement merujuk `clipId` lintas deck;
   pindah deck tidak menghentikan timeline.
3. **Override manual Session**: launch Session menggantikan layer itu sampai boundary
   placement berikutnya di layer tersebut atau pengguna menekan *Return to Timeline*.
   *Stop timeline* menghentikan semua layer yang dikendalikan timeline (termasuk override).
4. **Referensi lintas layer/deck** boleh; `Placement.layerId` menentukan baris tampil.
5. **Tarik ujung kanan**: trim sampai sumber habis, lalu loop-extend bila `loop = true`.
6. **Sumber diubah di Session**: placement tetap memakai clip lama di pool; *Replace
   source* eksplisit; hapus clip yang masih direferensikan ditolak/minta konfirmasi.
7. **Marker/section**: column/scene hanya menjadi section lewat *Add scene to timeline*.
8. **Export/capture** ditunda ke v0.4+.
9. **Waktu**: `int64 ticks`, `PPQ = 1920`; `double beat = tick / 1920.0` hanya di
   scheduler/UI; tidak ada `double` tick di JSON Timeline.
10. **Overlap** dilarang pada `layerId` yang sama di v0.3 (validated edit).
11. **Shortcut split/razor**: `C` atau `Ctrl/Cmd+K`; `Ctrl/Cmd+E` dibuang.
12. **Bahasa**: istilah teknis baku Inggris (Timeline/Clip/Loop/Snap/Razor/Marker/Take);
    kalimat bantuan/tooltip/dialog baru Bahasa Indonesia.
13. **Scheduler**: engine scheduler adalah satu-satunya eksekutor boundary; controller
    memiliki niat/antrean perintah; UI hanya mengamati. G2.4 dikerjakan setelah G4.3.

## 2. G3.1 — Identitas clip, layer, placement

| Konsep | Tipe | Arti | Siklus hidup |
|---|---|---|---|
| `clipId` | `uint64_t` | Identitas **sumber** (definisi clip di pool/Session) | Unik di seluruh Composition; di-repair saat load; tidak berubah saat clip dipindah/diduplikasi (duplikat mendapat id baru) |
| `layerId` | `uint64_t` | Identitas **baris/track** stabil (`Layer::id`) | Additive; `ensureLayerIds()` mengisi id unik non-zero untuk layer lama; v0.3 menyimpannya di format v3 |
| `placementId` | `uint64_t` | Identitas **instance** Timeline | Unik di Timeline; satu `clipId` boleh punya banyak `placementId` (bahkan tumpang tindih di layer berbeda) |
| `slot` | `int` | Kolom Session (grid) | Bukan identitas; hanya koordinat tampilan grid |
| `deckIndex` | `int` | Deck untuk clip yang tersimpan di `Deck::clips` | Bukan identitas; lookup runtime tetap lewat `clipId` |

**Aturan runtime (G3.3 nanti):**

- Cache media/decoder boleh dikunci `clipId` (karena sumber sama), tetapi **voice audio,
  `LayerRuntime`, dan cache renderer instance** memakai `InstanceKey`:
  Session = turunan `clipId` (kompatibel perilaku sekarang), Timeline = `placementId`.
- `LayerRuntime.active` saat ini berisi indeks kolom; kontrak v0.3 menggantinya menjadi
  `{status, placementId, clipId, localBeat}` — Session mengisi `clipId` dan `slot`.
- **Referensi & hapus:** `ClipIndex::referenceCount(clipId)` menghitung semua ref grid +
  deck. Menghapus/menimpa clip yang masih direferensikan Timeline ditolak atau meminta
  konfirmasi (G3.4); undo harus mengembalikan referensi.
- **Overlap:** dua placement dengan `layerId` sama tidak boleh beririsan di v0.3; edit yang
  melanggar ditolak validator.

**Registry in-memory (G3.2, sudah ada):** `ClipIndex` di `src/rona/domain/clip_index.h`
menyediakan `findClipById`, `findLayerById`, `findLayerIndexById`, `collectClipRefs`,
`referencesTo`, `referenceCount`, `uniqueClipId`, dan `ensureLayerIds`. Tidak mengubah
skema JSON Session lama.

## 3. G2.1 — Kontrak `TransportScheduler`

**Pemilik antrean:** `SessionController`/Timeline adalah pemilik **niat** (kapan dan apa);
engine scheduler adalah **satu-satunya eksekutor boundary** pada resolusi blok audio.
UI tidak mengeksekusi launch; hanya memanggil controller dan menampilkan event/status.

**Event:**
`Launch(layerId, target)`, `LaunchColumn(target)`, `Stop(layerId, target)`,
`Clear(layerId, target)`, `Seek` — masing-masing dengan `atBeat` absolut (double beat di
API scheduler; dikonversi dari ticks 1920 PPQ di pemanggil Timeline) dan `id` unik.

**Aturan `TransportScheduler` (G2.2, sudah ada):**

- `schedule(kind, atBeat, layerId, target)`: antrean terurut beat; **dedupe** per
  `(kind, layerId, target)` — penjadwalan ulang aksi yang sama memperbarui `atBeat`, bukan
  menggandakan eksekusi.
- `collectDue(blockStartBeat, blockBeats, blockFrames, paused)`:
  - event di `[blockStart, blockStart + blockBeats)` dikembalikan urut beat lalu `id`,
    dengan `offsetSamples = clamp(round((atBeat - blockStart) / blockBeats * blockFrames),
    0, blockFrames - 1)`;
  - event yang sudah terlewat (`atBeat < blockStart`) dieksekusi catch-up dengan
    `offsetSamples = 0`;
  - event tepat di `blockEnd` menjadi milik blok berikutnya;
  - `paused = true` tidak mengonsumsi event;
  - `blockBeats <= 0` hanya mengeluarkan event `<= blockStart` di offset 0.
- `cancel(id)`, `cancelPending(kind, layerId)`, `shiftPending(deltaBeats)` (untuk
  resync/loop wrap), `clear()`.
- Integrasi audio callback (G2.3) harus bebas alokasi di audio thread: buffer event
  di-prealloc/swap sebelum callback; jitter target ≤ 1 blok audio (10.67 ms @512).

**Pause/seek/resync:** pause menghentikan `blockStartBeat` dan tidak memajukan antrean;
seek memindahkan `blockStartBeat` dan memicu catch-up event terlewat pada blok pertama;
resync memakai `shiftPending`/rebuild antrean. Fallback tanpa audio engine: wall-clock
controller memakai `SessionController::advance(dt)` seperti sekarang, dengan event queued
berbasis beat UI.

**Hook Timeline:** `SessionController::scheduleAt(atBeat, command)` dan
`overrideLayer(layer, column, clipId, nowBeat)` sudah tersedia untuk dihubungkan ke
`TransportScheduler` di G2.4/M2.

## 4. G4.1 — Peta tanggung jawab `MainWindow::tick()`

| Tanggung jawab saat ini di `tick()`/`MainWindow` | Pindah ke `SessionController`? | Kontrak |
|---|---|---|
| Master beat/transport dari `AudioEngine::transportBeat()` | Tidak (UI mirror) | Controller menerima `nowBeat` dari luar; engine tetap pemilik beat audio |
| `advance(dt)` wall-clock fallback saat audio engine mati | Ya (controller) | `SessionController::advance(nowBeat)` deterministik; UI memberi beat/dt |
| Pengecekan antrean (`queued_beat`) dan eksekusi kolom | Ya (G4.3/G2.4) | Controller memiliki state `queuedColumn/queuedBeat/queuedClear`; boundary dieksekusi scheduler/controller |
| `applyColumnLocked`, `applyTriggerLocked`, toggle | Ya (controller) | Sudah ada di `SessionController` (manual/quantise/toggle/clear) |
| `handleEndedLocked` (OnceClear, autopilot) | Sebagian (controller) | `notifyEnded()` mengosongkan OnceClear & emit `Ended`; autopilot walk disusulkan saat G4.3 (hook `autopilot` disimpan di `SessionCellInfo`) |
| `notifyError` / error column | Ya (controller state) | `notifyError()` set `error` + emit `Error`; UI tetap menggambar badge kolom |
| Preview selection, `previewCell_`, Studio take/preview | Tidak | Tetap UI (`MainWindow`) |
| Refresh grid, inspector, FPS, status, transport buttons | Tidak | Tetap UI; hanya merender state controller |
| Resolume Link sync, MIDI learn, dashboard | Tidak | Tetap host UI |
| Autopilot / beat indicators visual | Sebagian | Indicator merender state; scheduling autopilot pindah bersama G4.3 |

**Batas modul:** `src/rona/domain` (termasuk `session_controller`, `clip_index`,
`audio_idle`, `transport_clock`, `playback`) wajib bebas Qt/OBS/UI/engine/platform.
`cmake/check_framework_boundaries.cmake` (G4.6) memeriksa `src/syntetika/**` dan
`src/rona/domain/**`, didaftarkan di CTest `framework-boundaries`.

## 5. G5.1 — Kondisi audio idle (`AudioEngine` fast path)

`shouldSkipAudioBlock(AudioIdleInputs)` di `src/rona/domain/audio_idle.h` mengembalikan
`true` hanya jika **semua** kondisi ini benar:

| Kondisi skip | Bangun (jangan skip) bila |
|---|---|
| `!sceneHasClips` | scene ada dan `scene->clips` tidak kosong (clip audio/stretcher aktif) |
| `!layerSynthNeedsRender` | `layerSynth_.needsRender()` true (track synth/MIDI layer instrument; regresi `f6dfa05`) |
| `!asioActive` | ASIO hardware queue aktif |
| `!metronomeEnabled` | metronome aktif |
| `!testTonePending` | `testToneSamples_ > 0` (preferensi test tone) |
| `!nodeGraphPending` | `nodeGraphPending_` true (producer node graph terjadwal) |
| `!anyNodeProducer` | salah satu `nodeProducers_` slot terisi |

Saat idle: `SpectrumTap::pushSilence(frames)` dan timestamp `lastConsumed_` tetap
di-refresh (fallback audio native tidak trip). Unit test regresi ada di
`tests/foundation_test.cpp`; perubahan predikat harus membuat test gagal bila
`layerSynthNeedsRender` dihapus.

## 6. Status implementasi & sisa sprint

| Item | Status |
|---|---|
| G3.1 dokumen, G2.1 dokumen, G4.1 peta | ✅ dokumen ini |
| G3.2 `ClipIndex` + `ensureLayerIds` + test | ✅ |
| G3.3/G3.4 fondasi `InstanceKey` + `LayerRuntime.instance_key` + delete-guard API/test | ✅ sebagian (migrasi penuh cache/UI menunggu Timeline) |
| G2.2 `TransportScheduler` murni + test | ✅ |
| G4.2/G4.4 kerangka `SessionController` + test | ✅ (belum di-wire ke `tick()`; itu G4.3 sprint 2) |
| G5.1/G5.2 `shouldSkipAudioBlock` + test regresi | ✅ |
| G4.6 boundary check `src/rona/domain` | ✅ CTest `framework-boundaries` |
| G1.2-G1.5 workflow CI `.github/workflows/` | ⏳ file siap di `scripts/ci-windows-workflow.yml` + `scripts/ci-macos-workflow.yml`; push butuh token scope `workflow`/owner |
| G4.3 pindahkan logika `tick()`, G2.3-G2.4 integrasi audio, G3.3-G3.4 instance key/hapus, G6, G7 | ⏳ sprint berikutnya |
| M1 v0.3 Timeline model/panel | ⏳ setelah gate G2-G4 terintegrasi |


## 7. Kemajuan Sprint 2 (G4.3 bridge & G5.3)

- **G4.3 (sebagian):** jalur launch/trigger/queue Session di `MainWindow` kini didelegasikan
  ke `SessionController` melalui bridge `syncSessionControllerLocked()` /
  `applySessionControllerEventsLocked()`:
  - `launchColumn`, `trigger`, dan eksekusi boundary antrean di `tick()` memakai
    controller (flash quantise beat/bar, toggle, empty-column eject, preview/take tetap di
    host); `LayerRuntime` (`mix_.layers`) tetap mirror render-facing dan disinkronkan dari
    event/state controller. `applyColumnLocked`/`applyTriggerLocked` lama tetap ada sebagai
    low-level helper untuk jalur lain (MIDI/autopilot/direct hooks).
  - **Belum pindah:** walk autopilot dan `handleEndedLocked` masih di host (state
    disinkronkan balik ke controller tiap tick); wiring penuh + pengurangan `main_window.cpp`
    adalah sisa G4.3/G4.5.
- **G3.3/G3.4 (fondasi):** `src/rona/domain/instance_key.h` mendefinisikan `InstanceKey`
  (`sessionInstanceKey(clipId, lane/node)` = layout voiceId ClipGraph yang sudah ada;
  `placementInstanceKey(placementId)` memakai bit tinggi); `LayerRuntime.instance_key` diisi
  pada jalur aktif utama (controller bridge, trigger, column, autopilot). `ClipIndex`
  menambah `referenceCountAfterRemoving` / `canDeleteReference` untuk delete guard Timeline.
  Migrasi penuh cache renderer/voice ke `placementId` dan guard hapus di UI menunggu M1/v0.3.
- **G5.3/G5.4 temuan runtime:** saat transport idle, fast-path `AudioEngine` melewati
  update `transportBeat_`, sehingga launch/trigger ber-quantise dari kondisi idle tidak
  pernah mencapai boundary. Diperbaiki: fast-path idle tetap memajukan `transportBeat_`
  (kecuali `transportPaused`) dan mempublikasikannya. Diverifikasi runtime: project
  `launch_quantise=beat` dari idle → clip aktif di boundary berikutnya (`out clip=1` di
  audio.log). Pause tetap membekukan beat.


## 8. Satu modul Transform: node `transform` (pra-rilis)

- **Hanya satu transform:** clip visual tidak lagi memakai modul Transform clip-level di
  luar node. Transform = node `transform` di Node Editor; tidak ada kartu "Transform"
  hardcoded di Clip panel untuk clip ber-Transform-node (ClipGraph media dan `rona_nodes`).
- **Default graph:** `source -> transform -> output`.
  - ClipGraph (media) naik ke **versi 5**: `media.video -> transform -> clip_output.video`;
    `makeClipGraphFromClip` dan migrasi v4→v5 menyisipkan node transform kanonik
    (`data["clip_transform"]=true`, `clip_transform_schema=2`).
  - `rona_nodes`: `NodeGraph::createDefault()` = `color_field -> transform -> output`;
    `ensureClipTransformNode` menyisipkan transform sebelum `output` untuk project lama.
- **Clip parameters dari node (pin default):** setiap source yang memiliki node Transform
  otomatis **mencentang (pin) semua slider Transform** sehingga langsung muncul di
  Clip > **Parameters** — termasuk source yang baru di-drop (mis. Test Card) dan project
  lama saat dimigrasi. Pin tetap bisa dilepas manual di Node Editor dan tidak akan
  dipasang ulang (`node.data["clip_pin_defaults"]=true`). Mekanisme `graph.exposed` +
  channel `param/<nodeId>:<key>` dipakai untuk ClipGraph media maupun `rona_nodes`
  (slider `ModSlider` + modulation). Parameter node: `pos_x`, `pos_y`, `scale` (master
  multiplier %), `scale_x`, `scale_y` (skala absolut %), `rotation`, `anchor_x`,
  `anchor_y`. Skala efektif = `scale_x * scale / 100`.
- **Renderer (single application):**
  - Clip yang dirender `rona_nodes` (source `rona_nodes` atau ClipGraph dengan node visual):
    transform node dieksekusi di graph renderer; `applyClipBounds` menetralkan transform
    clip-level (item OBS full-canvas, `setNodeGraphClipTransform` identitas), jadi tidak ada
    double-transform.
  - Clip media native (ffmpeg/rona_media tanpa node visual): `solveClipTransform` membaca
    parameter node transform kanonik + modulation `param/<id>:<key>` dari `clip_graph` dan
    menerapkannya lewat item transform OBS.
  - Clip legacy tanpa Transform node tetap memakai fallback clip-level (kompatibilitas).
- **Edit & sinkronisasi:** edit slider pinned di Clip panel menulis `node.params`; untuk
  ClipGraph native dibaca langsung renderer, untuk yang dirender node dikirim `param_patch`
  ringan (`effectiveSourceKey` tidak memasukkan parameter transform kanonik supaya source
  tidak dibuat ulang saat drag). Gizmo preview (`writeTransform`) menulis node params dan
  mengirim patch. `syncClipFromClipGraph` / `syncClipTransformFromNode` menjaga mirror clip
  (untuk gizmo/preview) dan base modulation `param/...`. Modulasi lama `transform/*`
  dimigrasikan ke channel `param/<id>:<key>` dan dipin otomatis.
- **Clip panel Transport:** section **Transport** hanya dibuat untuk clip media yang
  memiliki nilai transport (`buildMediaClipPanel`). Source non-media (node generator,
  Test Card, MIDI, text, browser, solid, dll.) tidak lagi menampilkan section Transport
  kosong; legacy block transport non-media di `rebuildInspector` dihapus.
- **Test:** `tests/clip_graph_test.cpp` (default v5, eksekusi transform node, mirror dua
  arah, skala master/axis, migrasi v4→v5, migrasi graph `rona_nodes`, adopsi transform,
  normalisasi schema lama, migrasi modulasi, pin default + unpin persisten) +
  `tests/core_model_test.cpp`. Total **7969 assertions / 173 test cases**; `ctest` 2/2.


## 9. Kemajuan Gate v0.2 (G2.3–G2.4, G4.3, G3.4, G7) — 26 Des

- **G2.2 realtime:** `TransportScheduler::collectDueInto` (tanpa alokasi, kapasitas terbatas;
  sisa due tetap di antrean) + test kesetaraan dengan `collectDue`.
- **G2.3/G2.4:** `AudioEngine` memiliki antrean `TransportScheduler` sendiri:
  `replaceTransportEvents` (UI publish), audio callback memanggil `collectDueInto` sebelum
  mix tiap blok (try-lock, tanpa alokasi), lalu menerbitkan `DueTransportEvent` + offset
  sampel lewat ring SPSC (`takeDueTransportEvents`). UI tick `drain` event tersebut dan
  memanggil `SessionController::applyTransportEvent` pada beat boundary; saat audio engine
  hidup `SessionController::advance` tidak lagi mengeksekusi antrean dari beat UI
  (`externalBoundary=true`), fallback wall-clock tetap ada saat engine mati. Log
  `RONA_BOUNDARY_DEBUG=1` mencetak `rona-boundary` + `offset_ms`. Telemetry MCP
  `audio.status`: `audioPeak`, `transportBeat`, `transportEventsFired/Dropped`,
  `lastTransportEventOffsetMs`. Diverifikasi runtime quantised launch dari idle: event
  `beat=3.0000 offset_ms=6.67` (≤1 blok 10.67 ms), clip aktif.
- **G4.3:** autopilot walk (`advanceAutopilot`), `notifyEnded` (OnceClear + autopilot
  OnEnd), durasi autopilot Beats/Seconds, dan `applyTransportEvent` pindah ke
  `SessionController`; host hanya meneruskan MixEvent Ended / engine ended lewat antrean
  event dan menerapkan state controller ke `LayerRuntime` (mirror). Test controller
  autopilot/OnceClear/durasi/external boundary ditambahkan.
- **G3.4:** `clearClip` memakai `ClipIndex::canDeleteReference` — jika clip masih
  direferensikan (deck/timeline), hapus sel meminta konfirmasi.
- **G5.3/G5.4:** skenario idle → launch quantised → audio berbunyi kini diuji lewat
  `scripts/smoke-playback.sh` (fixture kecil `tests/fixtures/smoke-playback.rona`, graph
  `drum_sequencer → drum_player → audio_output` + visual) dengan verdict JSON: frames,
  audio peak, event scheduler fired/dropped, offset boundary, crash log. Test pause/resume
  controller + fallback external boundary ada di `tests/foundation_test.cpp`.
- **Section 2 keputusan:** clip legacy tanpa node graph tetap memakai fallback transform
  clip-level (didokumentasikan; source baru selalu lewat node/ClipGraph). Kontrol
  **Play mode / Away / Transition** untuk clip ber-node dipindah ke section **Playback**
  (bukan Transport), sementara Transport tetap hanya untuk clip media.
- **Sisa yang belum selesai:** G6 (efek layer/crossfade per-layer di compositor OBS +
  `LayerGroup::effects`), smoke playback Windows/CI workflow (token scope `workflow`),
  dan benchmark G6.4.

## 10. M1 v0.3 — model Timeline/pool (27 Des)

`src/rona/domain/timeline.h/.cpp` mengimplementasikan `Timeline`/`Placement` ticks
`int64` (PPQ 1920), marker/loop, `validateTimeline`, `repairTimeline`, `buildClipPool`,
dan `timelineSnapshot(songTick)`. `Composition::clips` (pool) dan `Composition::timeline`
bersifat additive: proyek v2 tetap ditulis tanpa key tersebut (manifest 2/minReader 2),
sedangkan proyek yang memakai pool/timeline ditulis manifest 3/minReader 3 dan loader
menolak format lebih baru. `Layer::id` additive diserialisasi bila non-zero; undo
snapshot menyimpan layer id, timeline, dan pool. Session grid/deck masih embedded sampai
migrasi referensi penuh di M2/M3. Test: 8447 assertions / 185 test cases.

