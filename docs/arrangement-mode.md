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


## 8. Transform node = sumber slider Clip panel (pra-rilis)

- **Default graph:** setiap clip visual memakai pipeline `source -> transform -> output`.
  - ClipGraph (media) naik ke **versi 5**: `media.video -> transform -> clip_output.video`
    (audio + kabel timeline tetap); `makeClipGraphFromClip` dan migrasi v4→v5 menyisipkan
    node `transform` kanonik (flag `data["clip_transform"]=true`) sebelum `clip_output`
    dengan nilai dari mirror clip (pos/scale W-H/rotation/anchor).
  - Clip `rona_nodes` (graph di `source.settings.graph`): graph default
    (`NodeGraph::createDefault`) = `color_field -> transform -> output`; migrasi
    `ensureClipTransformNode` menyisipkan transform kanonik sebelum `output` untuk project
    lama (node transform yang sudah langsung ke output diadopsi bila tidak punya kabel
    modulasi float; bila ada, node baru disisipkan setelahnya).
- **Satu sumber nilai:** `Transform` node (Node Editor) memegang `pos_x`, `pos_y`, `scale`,
  `scale_x`, `scale_y`, `rotation`, `anchor_x`, `anchor_y`. `clip.pos_x/pos_y/scale_x/
  scale_y/rotation_z/anchor_x/anchor_y` tetap mirror untuk renderer, preview, drag gizmo,
  dan modulasi (`clip.modulation["transform/..."]` base ikut disinkronkan).
  - Slider Clip panel menulis mirror lalu `syncClipGraphFromClip` /
    `syncClipTransformNodeFromClip` menulis node; edit node di Node Editor memanggil
    `syncClipFromClipGraph` / `syncClipTransformFromNode` untuk memperbarui mirror dan
    menjadwalkan rebuild inspector (slider Clip panel mengikuti nilai node).
  - Node Editor: slider `Scale` pada node `transform` adalah master untuk `scale_x`/
    `scale_y`; `scale_x` juga menjaga `scale`.
- **Renderer tidak double-transform:** `compileNodeGraph` memperlakukan node transform
  kanonik sebagai bypass (kabel diteruskan ke sumber di atasnya), sehingga transform tetap
  diterapkan sekali oleh jalur clip-level (`applyClipBounds`/`clipTransformRect`, termasuk
  `pre_transform_count`, modulation, W/H, anchor). `clipGraphUsesNodeVisuals` mengabaikan
  node transform kanonik supaya clip media tanpa efek tetap memakai pipeline media native.
  Preview dalam Node Editor (`renderNodeGraphPreview`) mengompilasi salinan graph dengan
  node kanonik aktif agar kartu Output menampilkan gambar yang sama dengan clip.
- **Test:** `tests/clip_graph_test.cpp` (default v5, mirror dua arah, migrasi v4→v5,
  migrasi graph `rona_nodes`, adopsi transform & kabel modulasi, bypass compile) dan update
  test `core_model_test.cpp`. Total 7920 assertions / 171 test cases; `ctest` 2/2.
