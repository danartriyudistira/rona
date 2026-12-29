# Handoff & Rencana Lanjutan Mac — Pengembangan Timeline RONA

Status: 29 Des 2026. Dokumen ini adalah sumber rencana kerja bersama Windows-Mac agar
pekerjaan bisa dilanjutkan tim Mac tanpa kehilangan konteks.

## 1. Sinkronisasi repo di Mac

`main` dan `macos` di origin sudah sinkron sampai commit handoff ini:

```bash
git fetch origin
git checkout macos
git pull --ff-only origin macos
# atau jika working tree Mac bersih:
# git reset --hard origin/macos
```

Commit penting terakhir di `origin/macos` / `origin/main` (urut lama -> baru):

- `a25a772` — P2 awal: soft transport focus + `TransportArbiter` + tombol Arm.
- `ff4a34f` — P1: seek tanpa retrigger, layer lock clip, `ClipRuntimePlan`.
- `543257d` — Fondasi kolaborasi: `ClipLane`/`PlacementRuntimeService`,
  `ClipLaneSpec`, `TimelineCommandRegistry`, MCP `timeline.command`/`timeline.commands`,
  `docs/timeline-collab-guide.md`. (`dbc2eb4` handoff Mac sebelumnya.)
- `88ff708` — P3 core: model `TimelinePage` multi-page, serialisasi additive
  `timelinePages`/`activeTimelineId`, repair, undo, command `timeline.page.*`.
- `d90898c` — Docs sinkronisasi collab guide.
- `57d4557` — P3 page switching: `TimelinePlayback` multi-page, switch immediate/
  quantized bar/loop boundary, `PageSwitched`, tab strip panel.
- `88cf19e` — P3 polish: `renameTimelinePage` + `timeline.page.rename`, context menu tab,
  badge pending switch, Add/drop lewat command `timeline.clip.add`.
- `74d7762` — Provider `ClipLane` nyata pertama: `midi.clip` ->
  `AudioEngine::seekLayerClipBeat`, command `timeline.lanes`.
- `f1804e8` — P2 sisa: **Stop All Layers** (`globalTransportStop()` menghentikan Timeline
  + reset placement/lane/override), command `timeline.stop_all_layers`.

## 2. Kondisi hasil terakhir (Windows)

- Versi metadata tetap **0.2.10 beku** — jangan bump versi/tag/GitHub Release sampai
  Timeline lengkap dan disetujui bersama.
- UI Timeline tampil default (`kTimelineFeatureEnabled = true`); `RONA_TIMELINE_UI=0`
  menyembunyikannya. Jalankan build repo, bukan app v0.2.10 terinstal.
- `rona-tests`: **9507 assertions / 225 test cases lulus**.
- `ctest`: **2/2 lulus** (termasuk `framework-boundaries`).
- Release smoke Windows + theme/update/cook smokes lulus.
- Working tree bersih; file user-local tidak di-commit: `AGENTS.md`, `DESIGN.md`,
  `Project/`, `media/audio/` (di Mac biarkan untracked / sesuaikan lokal).

## 3. Yang sudah diimplementasikan

### Timeline M2/M3/M4 (garis besar)
- `TimelinePlayback` (SongClock + TimelinePlayer): play/pause/stop/seek/loop/override,
  scrub, event `Started/Stopped/Seeked/Looped/PageSwitched` + `clipTick`.
- Boundary sample-accurate via `TransportScheduler`, loop-extend placement
  (`TimelineRuntime.placement_loop` / `timelineEffectivePlayMode`).
- Panel editing lengkap: multi-select, move horizontal, trim head/tail + loop-extend, razor,
  split, duplicate, delete, nudge, snap, marker, loop region, undo 1 gestur = 1 step.
- Preview blok: thumbnail asli + overlay waveform `AudioEngine::waveformPeaks()` + overlay
  MIDI asli; klasifikasi lewat `ClipRuntimePlan`.
- UI gaya FilmCraft: timecode, toolbar, track header, ruler bar+detik, marker, loop bar,
  playhead, context menu, snap guide, scroll horizontal, zoom di cursor.

### P1 workflow
- **Seek tanpa retrigger:** `Seeked` + `clipTick`; `LayerRuntime.placement_seek_serial`,
  `AudioClipSpec.seekSerial`, `TransportRuntime.needTimelineSeek` (OBS native video),
  `VideoSync.timelineSeekSerial` (engine video).
- **Layer lock:** `clipAllowedOnLayer()`; validasi `validateTimeline` menolak placement
  lintas layer; add/drop/move UI dibatasi layer pemilik.
- **Modular capability:** `ClipRuntimePlan` (`clip_runtime_plan.{h,cpp}`) dengan
  `ClipLaneSpec { laneId, provider, capability }` + `clipPlanPreviewKind()`.

### P2 workflow
- `TransportArbiter` (`transport_arbiter.h`): fokus `SessionLive`/`TimelineArmed`,
  `LayerOwner { SessionLive, Timeline, SessionOverride, Locked }`, override `Alt+klik`,
  lock layer, edit lock saat playing.
- Tombol **Arm** + status Armed/Live di panel; semua jalur trigger Session
  (`trigger`, `launchColumn`, `triggerCells`) lewat arbiter.
- **Stop Timeline** mempertahankan Session override yang sudah live; **Stop All Layers**
  (`globalTransportStop` / `timeline.stop_all_layers`) menghentikan Timeline + semua layer,
  reset `PlacementRuntimeService`, dan `resetOverrides()` (lock tetap).

### Fondasi modular & command registry
- `PlacementRuntimeService` + `ClipLane`/`ClipLaneRegistry` (`placement_runtime.*`):
  Started/Seeked/Stopped/Looped/PageSwitched, lane start/seek/stop tanpa recreate saat
  seek, `releaseLayer` saat Session takeover; dipakai `MainWindow::applyTimelineEventsLocked`.
- `TimelineCommandRegistry` (`timeline_commands.*`) + `MainWindow::executeTimelineCommand`:
  UI/MCP satu pintu. MCP: `timeline.commands`, `timeline.command` (`id` + `params`).
- Command terdaftar: `timeline.transport.play|stop|toggle|seek`,
  `timeline.stop_all_layers`, `timeline.focus.toggle|set`,
  `timeline.edit.move|trim_start|trim_end|split|duplicate|delete|nudge`,
  `timeline.marker.add`, `timeline.loop.toggle|set`, `timeline.clip.add`,
  `timeline.page.list|add|duplicate|remove|rename|switch|move`, `timeline.lanes`.
- Provider `ClipLane` nyata: `src/rona/engine/timeline_lanes.{h,cpp}` mendaftarkan
  `midi.clip` -> `AudioEngine::seekLayerClipBeat(layer, ctx.localBeat)` pada Started/Seeked.

### P3 multi-timeline page
- Model `TimelinePage { id, name, color, timeline }` + `Composition.timeline_pages` /
  `active_timeline_id` dengan mirror `Composition.timeline`.
- Helper: `findTimelinePage`, `activeTimelinePage`, `activeTimeline`,
  `commitActiveTimeline`, `syncActiveTimeline`, `ensureTimelinePages`,
  `validateTimelinePages`, `repairTimelinePages`, `setActiveTimelinePage`,
  `addTimelinePage`, `duplicateTimelinePage`, `removeTimelinePage`, `moveTimelinePage`,
  `renameTimelinePage`.
- Serialisasi additive v3 `timelinePages`/`activeTimelineId` (proyek satu page lama tetap
  hanya `timeline`); repair lintas page; undo snapshot menyimpan pages + active id.
- `TimelinePlayback` multi-page: `pageId()`, `hasPage()`, `pageIds()`,
  `requestPageSwitch(pageId, quantized)`, `switchPage`; switch stopped/immediate/quantized
  di bar berikutnya atau loop end page lama; `PageSwitched` event; `Stopped` old +
  `Started` new; `stop/seek/scrubTo` membatalkan pending switch.
- Panel Timeline: tab strip page (`+ Page`, `Dup`, `Del`, klik tab, context menu
  Rename/Duplicate/Move Left/Move Right/Remove, shortcut `Ctrl/Cmd+PageUp/PageDown`),
  caption badge `Switch queued: <page> @ Bar N`.
- `timeline.page.switch` menerima `quantized` (default mengikuti `launch_quantise`);
  mutasi add/remove/duplicate/rename ditolak saat Timeline playing.

### Dokumen
- `docs/timeline-workflow-research.md` — riset 6 topik + prinsip modular Node Editor,
  P0-P4, risiko, keputusan.
- `docs/timeline-collab-guide.md` — peta lapisan, resep menambah tipe node/command,
  pembagian kerja Windows-Mac, aturan sinkronisasi.
- `docs/roadmap-v0.3-timeline.md` §14 — status implementasi.
- `docs/roadmap-v0.2-tasks.md` — changelog kronologis + test count.

## 4. Build & verifikasi di Mac

Dari root repo (butuh Xcode CLT, Qt, OBS sudah di-bootstrap sesuai `docs/macos-port.md`):

```bash
./scripts/bootstrap-macos.sh          # sekali saja bila vendor belum ada
./scripts/build-macos.sh Release      # atau Debug; binary build/bin/rona*
./scripts/test-macos.sh               # Catch2 tests (harus >= 9507 assertions / 225 cases)
ctest --test-dir build --output-on-failure   # 2/2 termasuk framework-boundaries
./scripts/ci-local-macos.sh           # build + tests + semua smoke (OBS/theme/cook/update)
```

Checklist validasi perubahan Windows terakhir di Mac:
- **AudioEngine `seekSerial` / `waveformPeaks`:** scrub/seek Timeline media audio/video;
  tidak retrigger/restart decoder; waveform overlay muncul setelah decode.
- **OBS native video `needTimelineSeek`:** seek/scrub video non-engine di Timeline.
- **Engine video `VideoSync.timelineSeekSerial`:** seek `rona_media` / ClipGraph video.
- **MIDI lane `midi.clip`:** Timeline seek/scrub clip MIDI; `AudioEngine::seekLayerClipBeat`
  harus memindahkan playhead tanpa restart; cek `timeline.lanes` lewat MCP menampilkan
  provider `midi.clip`.
- **TransportArbiter / Alt+klik:** Mac Option = Alt; trigger cell/kolom Armed vs
  `Alt+klik` override; lock layer menolak override.
- **Layer lock:** drag clip Session ke layer lain ditolak.
- **Page tabs:** `+ Page`, rename lewat context menu, duplicate/remove, `Ctrl/Cmd+PageUp/
  Down`; switch page saat stopped/immediate/quantized; caption badge pending switch;
  save/load proyek multi-page; undo/redo kembali ke page semula.
- **Stop All Layers:** tombol Stop Layer Control menghentikan Timeline + Session + preview,
  override dibersihkan, lock layer tetap.
- **Smoke:** `RONA_TIMELINE_UI=0` menyembunyikan Timeline; default menampilkan dock.

## 5. Rencana lanjutan (checklist untuk tim Mac)

Urutan disarankan; kerjakan satu paket per commit kecil + test + smoke. Update status di
bagian ini saat selesai agar tim Windows tahu progresnya.

### P1 sisa — provider `ClipLane` nyata & kurangi hardcode host
- [x] Provider `media.video` + `media.audio` (engine/OBS native/ClipGraph lanes):
      **29 Des (Mac)** — factory `media.video`, `media.audio`, `graph.visual`, `graph.audio`,
      `generic.visual`, `midi.clip` terdaftar di `timeline_lanes.cpp`; `timeline.lanes`
      melaporkan 6 provider. **29 Des (Windows):** provider mempublikasikan state transport
      miliknya (`TimelineLaneState`, keyed `placementId`) dan menjalankan aksi engine
      langsung: `AudioEngine::setTimelineClipState()` untuk offset/loop/seek audio
      graph/media (diterapkan di `AudioEngine::setScene()`), `seekLayerClipBeat()` untuk
      MIDI; `enforceUiTransport()` membaca state provider secara generik untuk transport
      OBS native.
- [x] Provider `graph.visual` / `graph.audio` / `generic.visual`: terdaftar + compiler
      `ClipRuntimePlan` mengklasifikasikan `rona_nodes` sebagai `graph.visual`; seluruh lane
      memakai kontrak state provider yang sama tanpa cabang tipe clip di host.
- [x] Pindahkan cabang hardcode `MainWindow::syncAudioEngine()` dan
      `MainWindow::enforceUiTransport()` ke provider. **29 Des (Mac):** `activeContext`
      dipakai untuk live. **29 Des (Windows):** `syncAudioEngine()` dan
      `enforceUiTransport()` tidak lagi membaca `placementRuntime_.activeContext()` atau
      field placement di `LayerRuntime`/`program.layers`; field duplikat
      `placement_clip_start_tick`/`placement_seek_serial`/`placement_loop` dihapus dari
      `LayerRuntime`. Snapshot Studio memakai `placement_id` dan provider state retired
      (dipertahankan saat placement stop, dibersihkan saat reset/load/undo/Stop All).
      `AudioClipSpec` membawa `timelinePlacementId`; engine menerapkan offset/warp/loop/seek
      dari state provider.
- [x] Perluas test compiler `ClipRuntimePlan` per tipe clip (media/MIDI/generator/3D/HTML/
      ClipGraph) dan test bahwa plan menghasilkan `lanes[]` yang tepat
      (`ClipRuntimePlan lane providers cover media, MIDI, graph, 3D and HTML clips`).

**Exit:** tidak ada cabang `if (sourceId/extension/nodeType)` baru di Timeline/MainWindow;
provider bisa ditambah modul baru tanpa mengubah Timeline; `midi.clip` + provider media/
graph lulus test & smoke Windows/Mac.

### P2 sisa kecil — lock UI & badge ownership
- [x] Toggle lock layer di UI (panel/layer strip) yang memanggil
      `TransportArbiter::setLocked(layerId, bool)`; **29 Des (Mac):** ikon gembok di name bar
      `LayerStrip` (klik = lock/unlock, tooltip), item context menu layer
      **Lock Layer (Timeline)**, dan command/MCP `timeline.layer.lock` (`layer`, `locked`).
      Lock tetap menolak override saat Armed maupun Live.
- [x] Badge ownership per layer (`SessionLive/Timeline/SessionOverride/Locked`) di grid/
      layer strip supaya perilaku Armed/Override transparan. **29 Des (Mac):** badge pill di
      area monitor layer strip (`TL` accent, `OVR`/`LOCK` amber; `SessionLive` tanpa badge),
      di-refresh dari `TransportArbiter::owner()` pada `refreshGrid()`.
- [x] Audit semua jalur trigger (keyboard, MIDI, OSC, MCP, dashboard) agar lewat
      `TransportArbiter` (tidak ada jalur langsung ke `mix_.layers`). **29 Des (Mac):**
      `trigger()`, `launchColumn()`, `DashboardMatrix` (`triggerCells`), dan trigger cue di
      Intersect/Clip panel kini lewat `noteSessionLaunch`/`canLaunchColumn`; jalur MCP/OSC/
      keyboard memakai `trigger()`/`launchColumn()` yang sama. Dashboard menolak target layer
      locked tanpa menghentikan target lain.

### P3 polish multi-timeline
- [x] Simpan/restore posisi playhead per page di UI state (`MainWindow`/panel), tanpa
      mengubah kontrak `TimelinePage` tersimpan. **29 Des (Mac):**
      `timelinePagePlayheads_` di `MainWindow` menyimpan tick aktif tiap halaman saat
      play/stop/seek/scrub/tick/page-switch; switch stopped mengembalikan playhead halaman
      target lewat `timelineSeekTick()`; map dibersihkan saat reset/load proyek.
- [x] Reorder tab via drag di panel (helper `moveTimelinePage` + command
      `timeline.page.move` sudah ada; context menu Move Left/Right sudah ada). **29 Des
      (Mac):** `PageTabButton` drag-drop (`application/x-rona-timeline-page`) memanggil
      `onPageMove` → command `timeline.page.move`.
- [x] Uji undo/redo lintas page: snapshot sudah membawa `timeline_pages` +
      `active_timeline_id`; pastikan restore mengaktifkan page yang benar dan panel/playback
      reconfigure. **29 Des (Mac):** test
      `Undo snapshot restores active Timeline page and its edits across pages` (restore
      halaman + edit, redo kembali ke halaman edit); `restoreUndoState` reset playhead ke 0
      (transport stopped) agar konsisten dengan `timelinePlayback_.stop()`.
- [x] (Opsional) cancel pending page switch / aksi “Switch Now”. **29 Des (Mac):**
      command/MCP `timeline.page.cancel_switch`; memilih halaman aktif saat switch queued
      otomatis membatalkan pending (`requestPageSwitch`); “Switch Now” via
      `timeline.page.switch` dengan `quantized=false`.

### Node Editor & ClipGraph bridge
- [x] Hubungkan aksi edit ClipGraph/Node Editor/Clip panel ke adapter/command registry yang
      sama (`MainWindow::executeTimelineCommand`), ClipGraph tetap source of truth, legacy
      `Clip` tetap mirror. **29 Des (Mac):** logika callback `NodeEditorWindow::setOnChanged`
      diekstrak ke adapter `MainWindow::applyClipGraphEdit(clipId, graph, clipGraphMode)`
      (sync ClipGraph + mirror `syncClipFromClipGraph`, update renderer `param_patch`/
      full source/`rona_media`); Node Editor dan command ClipGraph sama-sama memanggil
      adapter ini; `mutateClipNodeGraph` Clip panel tetap memakai sync core yang sama.
- [x] Tambah command edit clip/ClipGraph yang dibutuhkan Node Editor/MCP tanpa logika media
      di UI Timeline. **29 Des (Mac):** command/MCP `timeline.clip.graph.node_param`,
      `timeline.clip.graph.set_exposed`, `timeline.clip.graph.add_node`,
      `timeline.clip.graph.remove_node`, `timeline.clip.graph.connect`,
      `timeline.clip.graph.set` (ganti graph JSON); semua lewat `executeTimelineCommand` →
      `applyClipGraphEdit` → `commitUndo(true)`.
- [x] Test: edit graph memengaruhi semua placement clip + undo. **29 Des (Mac):** test
      `ClipGraph edit affects every Timeline placement and undo restores it` (dua placement
      pool clip yang sama, edit node ClipGraph, snapshot undo mengembalikan parameter graph).

### P4 polish, user guide & acceptance v0.3.0
- [ ] Migrasi bertahap tipe clip legacy (generator/3D/HTML/plugin) ke ClipGraph/capability
      provider; legacy wrapper tetap dimuat sebagai adapter.
- [ ] User guide: mode/focus Armed/Live, Alt+klik override, layer lock, multi-page page
      tabs/switch quantized, shortcut, Stop All Layers, cara menambah provider/command.
- [ ] Performance check: benchmark seek/scrub (tanpa lonjakan xrun/restart), cache plan
      compiler & waveform peaks; CPU repaint block thumbnail.
- [ ] Acceptance bersama Windows + Mac; **baru setelah disetujui** bump versi/tag/GitHub
      Release v0.3.0. Selama pengembangan tetap `0.2.10`.

### Tes kinerja Timeline (29 Des, Mac Apple Silicon, build Release)

`benchmarks/rona_bench.cpp` menambah 3 kasus Timeline; hasil tersimpan di
`artifacts/benchmarks/micro-20261229-150842.json`:

| Kasus | Unit | Median | p95 |
|---|---|---|---|
| `timeline.plan_compile` | 1000 compile `ClipRuntimePlan` | 4.242 ms | 4.326 ms |
| `timeline.playback_seek_scrub` | 1000 langkah seek/scrub `TimelinePlayback` | 0.357 ms | 0.357 ms |
| `timeline.playback_advance` | 60 s playback @ 60 Hz (3600 tick, loop) | 0.126 ms | 0.126 ms |
| `timeline.page_switch` | 1000 queued page switch | 0.954 ms | 0.956 ms |
| `timeline.placement_apply_seek` | 1000 event seek + `PlacementRuntimeService` | 0.900 ms | 0.916 ms |

Hasil tersimpan di `artifacts/benchmarks/micro-20261229-154212.json`. Live benchmark 8 s
(`benchmark-20261229-154220.json`): 60.1 fps, p95 frame 16.72 ms, ui p95 0.36 ms, audio p95
0.10 ms, xrun 0 — PASS. `ci-local-macos.sh` 8/8 PASS, `rona-tests` 16782 assertions / 229
test cases. Stress test baru: `TimelinePlayback advances a dense looped timeline without
dropping boundaries` (4 layer × 16 placement, 60 s @ 60 Hz, multiple loop wraps).

## 6. File sentuh utama

- `src/rona/domain/timeline.{h,cpp}` — model/ticks/edit commands/layer ownership/pages.
- `src/rona/domain/timeline_playback.{h,cpp}` — SongClock, TimelinePlayer, TimelinePlayback,
  multi-page switch (`PageSwitched`).
- `src/rona/domain/clip_runtime_plan.{h,cpp}` — compiler capability + `ClipLaneSpec`.
- `src/rona/domain/placement_runtime.{h,cpp}` — `PlacementRuntimeService`, `ClipLane`,
  `ClipLaneRegistry`, `TransportContext`.
- `src/rona/domain/timeline_commands.{h,cpp}` — `TimelineCommandRegistry`.
- `src/rona/domain/transport_arbiter.h` — soft focus/ownership/lock.
- `src/rona/engine/timeline_lanes.{h,cpp}` — provider `ClipLane` nyata (`midi.clip`).
- `src/rona/engine/mix_state.h` — `LayerRuntime` placement fields.
- `src/rona/engine/audio_engine.{h,cpp}` — `AudioClipSpec.seekSerial`, `seekLayerClipBeat`,
  `waveformPeaks`.
- `src/rona/ui/timeline_panel.{h,cpp}` — panel UI, preview, tab strip page, context menu.
- `src/rona/ui/main_window.{h,cpp}` — runtime bridge, arbiter, command handlers, MCP
  execution entry, page switch apply, Stop All Layers.
- `src/rona/platform/mcp_server.cpp` — `timeline.commands`, `timeline.command`.
- `src/syntetika/core/transport_scheduler.h` — boundary Timeline.
- `tests/foundation_test.cpp` — test Timeline/playback/pages/lanes/arbiter/commands.
- `docs/timeline-collab-guide.md`, `docs/timeline-workflow-research.md`,
  `docs/roadmap-v0.3-timeline.md`, `docs/roadmap-v0.2-tasks.md`.

## 7. Aturan kerja yang harus dijaga

- Jangan commit `AGENTS.md`, `DESIGN.md`, `Project/`, `media/audio/` (user-local).
- `src/rona/domain` dan `src/syntetika` wajib bebas dependency UI/OBS/Qt
  (`ctest -R framework-boundaries`); komentar di header domain jangan menyebut nama
  kelas UI/forbidden dependency.
- Semua warna UI lewat `token()/themedColor()/themedCss()`; ikuti `DESIGN.md`.
- Satu gestur edit Timeline = satu undo step (`commitUndo(true)`).
- Sebelum push: `git fetch origin`, rebase/merge, push ke `main` dan `main:macos` agar dua
  branch sinkron.
- Jangan bump `CMakeLists`/version/tag/GitHub Release sampai approval v0.3.0.
