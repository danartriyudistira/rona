# Handoff Mac — Pengembangan Timeline RONA

Status akhir sesi Windows: 29 Des 2026. Dokumen ini untuk melanjutkan pekerjaan di Mac
tanpa kehilangan konteks.

## 1. Sinkronisasi repo di Mac

`main` dan `macos` di origin berisi commit yang sama sampai handoff ini:

```bash
git fetch origin
git checkout macos
git pull --ff-only origin macos
# atau jika working tree Mac bersih:
# git reset --hard origin/macos
```

Commit penting terakhir di `origin/macos`:

- `a25a772` — Timeline P2: soft transport focus + `TransportArbiter` (+ tombol Arm).
- `dc84480` — Docs: catat implementasi P1.
- `ff4a34f` — Timeline P1: seek tanpa retrigger, layer lock clip, `ClipRuntimePlan`.
- `30c3c39` — Docs: integrasi modular Node Editor ke rencana workflow.
- `e39a00d` — Docs: riset workflow & mitigasi Timeline.
- `eaa8ee2` — UI Timeline gaya FilmCraft (timecode, tool Select/Razor/Snap/Loop, track
  header, ruler, marker, context menu, scroll horizontal).
- `7dc4b7a` — Preview blok clip: thumbnail asli + overlay waveform/MIDI.
- `673ef62` — Panel editing M3/M4 + undo integration.
- `45c1cc9` — `kTimelineFeatureEnabled = true` (trial) + dock di-raise saat startup.
- `39680f4` — Docs set count setelah M2; `0e9b6eb` Freeze/Cook HAP Alpha.

Handoff doc ini ditambahkan sebagai commit terakhir; `main` dan `macos` di-push bersama.

## 2. Kondisi hasil terakhir (Windows)

- Versi metadata tetap **0.2.10 beku** — jangan bump versi/tag/GitHub Release sampai
  Timeline lengkap dan disetujui.
- UI Timeline tampil default (`kTimelineFeatureEnabled = true`), `RONA_TIMELINE_UI=0`
  menyembunyikannya. Jalankan build repo, bukan app v0.2.10 terinstal.
- `rona-tests`: **9507 assertions / 225 test cases lulus**.
- `ctest`: **2/2 lulus** (termasuk `framework-boundaries`).
- Release smoke Windows + theme/update/cook smokes lulus.
- Working tree bersih; file user-local tidak di-commit: `AGENTS.md`, `DESIGN.md`,
  `Project/`, `media/audio/` (di Mac tetap biarkan untracked / sesuaikan lokal).

## 3. Yang sudah diimplementasikan

### Timeline M2/M3/M4
- `TimelinePlayback` (SongClock + TimelinePlayer): play/pause/stop/seek/loop/override,
  scrub (`beginScrub/scrubTo/endScrub`), event `Started/Stopped/Seeked/Looped` + `clipTick`.
- Offset `offsetTick`/seek → `placement_clip_start_tick`, mapping `timelineTicksToSeconds`.
- Boundary sample-accurate via `TransportScheduler` (`TimelineStart/TimelineStop`).
- Loop-extend placement (`LayerRuntime.placement_loop`, `timelineEffectivePlayMode`).
- Panel editing lengkap: multi-select, move horizontal, trim head/tail + loop-extend,
  razor/split, duplicate, delete, nudge, snap, marker, loop region, undo 1 gestur = 1 step,
  panel refresh setelah undo/redo.
- Preview blok: thumbnail asli clip (tile filmstrip), overlay waveform dari
  `AudioEngine::waveformPeaks()` (background decode/peaks cache), overlay note MIDI asli.
- UI gaya FilmCraft: timecode besar, toolbar Select/Razor/Snap/Loop/Marker/Split/Dup/Del/
  zoom/Add, track header + badge AV, ruler bar+detik, marker pin, loop bar, playhead
  pentagon, context menu, snap guide, horizontal scrollbar, zoom di cursor.

### P1 workflow (commit `ff4a34f`)
- **Seek tanpa retrigger:** `TimelinePlaybackEvent::Kind::Seeked`; `TimelinePlayer::seek`
  mengeluarkan `Started` hanya untuk placement baru, `Seeked` untuk placement yang tetap
  aktif. Runtime: `LayerRuntime.placement_seek_serial`,
  `AudioClipSpec.seekSerial` (AudioEngine seek voice/stretcher in-place),
  `TransportRuntime.needTimelineSeek` untuk OBS native video (set_time +
  pertahankan paused/playing), `VideoSync.timelineSeekSerial` untuk engine video.
- **Layer lock:** `core::clipAllowedOnLayer()` (di `timeline.{h,cpp}`), validasi
  `validateTimeline` menolak placement lintas layer; `addClipToTimeline`, drop Session,
  Add at Playhead, `onTimelineEdit(Move)` dan drag panel dibatasi layer asal. Pool-only
  clip tanpa slot masih fleksibel sampai di-assign.
- **Modular capability:** `core::ClipRuntimePlan` di
  `src/rona/domain/clip_runtime_plan.{h,cpp}` (capability visual/audio/midi/preview/
  transport via adapter ClipGraph/NodeRegistry). Panel Timeline memakai plan ini untuk
  preview, bukan deteksi ekstensi/source id lokal.

### P2 workflow (commit `a25a772`)
- `core::TransportArbiter` di `src/rona/domain/transport_arbiter.h` (headless, header-only):
  `TransportFocus { SessionLive, TimelineArmed }`, `LayerOwner { SessionLive, Timeline,
  SessionOverride, Locked }`, permission + transisi start/stop/seek, lock layer,
  `canEditTimeline`.
- UI: tombol **Arm** di toolbar Timeline + status Armed/Live di caption panel.
- Semua jalur trigger Session (`trigger`, `launchColumn`, `triggerCells`) lewat arbiter:
  saat Armed, layer Timeline-owned butuh **Alt+klik** untuk Override; locked selalu tolak.
- Stop Timeline mempertahankan Session override yang sudah live; seek/scrub membersihkan
  bookkeeping override; edit struktural Timeline saat playing ditolak dengan notice.

### Fondasi kolaborasi modular (commit terbaru)
- `ClipRuntimePlan` memancarkan `ClipLaneSpec { laneId, provider, capability }` dan
  `clipPlanPreviewKind()`; panel Timeline memakai preview kind dari plan.
- `core::PlacementRuntimeService` + `ClipLane`/`ClipLaneRegistry` (`placement_runtime.*`)
  menangani Started/Seeked/Stopped/Looped, lane start/seek/stop tanpa recreate saat seek,
  `releaseLayer` saat Session takeover; `MainWindow::applyTimelineEventsLocked()` sudah
  memakai service ini.
- `core::TimelineCommandRegistry` (`timeline_commands.*`) + `MainWindow::executeTimelineCommand`:
  aksi Timeline UI/Node Editor/MCP satu pintu; MCP punya `timeline.commands` dan
  `timeline.command` (`id` + `params`).
- Panduan kerja bersama Windows-Mac + resep menambah tipe node/command:
  `docs/timeline-collab-guide.md`.

### Multi-timeline core (commit terbaru)
- `TimelinePage` + `Composition.timeline_pages`/`active_timeline_id` dengan mirror
  `Composition.timeline`; helper migrate/switch/add/duplicate/remove/move/validate/repair
  di `timeline.{h,cpp}`; serialisasi additive v3 `timelinePages`/`activeTimelineId`
  (proyek satu page lama tetap hanya `timeline`); undo snapshot menyimpan pages.
- MCP/command registry: `timeline.page.list|add|duplicate|remove|switch|move`
  (mutasi ditolak saat Timeline playing sampai switch quantized ada).
- `MainWindow` meng-commit mirror ke page aktif setelah edit Timeline dan membandingkan
  `active_timeline_id` saat konfigurasi playback, jadi switch page stopped memuat page
  baru di play berikutnya.

### P3 page switch + tab strip (commit terbaru)
- `TimelinePlayback` memuat semua `TimelinePage` (via `configure`), punya `pageId()`,
  `hasPage()`, `pageIds()`, `requestPageSwitch(pageId, quantized)` dan `switchPage`.
  `PageSwitched` event membawa `fromPageId/toPageId/newPageTick/quantized`; switch playing
  quantized berhenti di bar berikutnya / loop end page lama, lalu `Stopped` old + `Started`
  new. `stop/seek/scrubTo` membatalkan pending switch.
- `PlacementRuntimeService`/`PlacementRuntimeChange` punya `PageSwitched` + `pageId` di
  `TransportContext`; `MainWindow` menerapkan page switch (page aktif + config bookkeeping)
  dan siapkan `timeline.page.switch` dengan param `quantized` + status pending.
- Panel Timeline punya tab strip page (`+ Page`, `Dup`, `Del`, klik tab,
  `Ctrl/Cmd+PageUp/PageDown`) yang memanggil command `timeline.page.*`.

### P3 page polish (commit terbaru)
- `renameTimelinePage` + `timeline.page.rename`; context menu page tab (Rename/Duplicate/
  Move Left/Move Right/Remove), caption badge pending switch; Add at Playhead/drop kini
  lewat command `timeline.clip.add`.
### Provider ClipLane nyata (commit terbaru)
- `src/rona/engine/timeline_lanes.{h,cpp}`: `registerBuiltinTimelineLanes()` dipanggil di
  constructor host setelah `registerTimelineCommands()`; provider `midi.clip` memanggil
  `AudioEngine::seekLayerClipBeat(layer, ctx.localBeat)` pada Started/Seeked (tanpa bump
  generation), jadi MIDI clip Timeline mengikuti posisi placement/seek/scrub.
- Command `timeline.lanes` mengembalikan daftar provider + jumlah placement aktif; provider
  lain (`media.video`, `media.audio`, `graph.*`, `generic.visual`) tinggal didaftarkan di
  modul engine/nodes lewat `ClipLaneRegistry`.

### Stop All Layers (commit terbaru)
- `globalTransportStop()` = Stop All Layers: menghentikan Timeline playback/placements,
  reset `PlacementRuntimeService`/lane, `TransportArbiter::resetOverrides()` (lock layer
  dipertahankan), reset field placement di `LayerRuntime`; tombol Stop Layer Control dan
  command/MCP `timeline.stop_all_layers` memakai jalur ini.
### Dokumen riset/rencana
- `docs/timeline-workflow-research.md` — riset lengkap 6 topik + prinsip modular Node
  Editor (`ClipRuntimePlan`, `ClipLane`, `TransportContext`, command registry), P0–P4,
  risiko, keputusan.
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

Checklist validasi khusus perubahan Windows terakhir di Mac:
- **AudioEngine `seekSerial` / `waveformPeaks`:** uji scrub/seek Timeline pada media audio/video;
  pastikan tidak retrigger/restart decoder dan waveform overlay muncul setelah decode.
- **Video OBS native `needTimelineSeek`:** jalur ini memakai `obs_source_media_set_time`;
  uji seek/scrub video non-engine di Timeline Mac.
- **Video engine (`VideoSync.timelineSeekSerial`):** uji seek rona_media / ClipGraph video.
- **TransportArbiter/Alt+klik:** Mac memakai `QGuiApplication::queryKeyboardModifiers()`,
  Alt = Option; uji trigger cell/kolom Armed vs `Alt+klik` override.
- **Layer lock:** drag clip Session ke layer lain harus ditolak di Mac juga.
- **Smoke:** `RONA_TIMELINE_UI=0` menyembunyikan Timeline; default menampilkan dock Timeline.

## 5. Langkah berikutnya (urutan disarankan)

1. **Lengkapi lane provider nyata di host** (paling relevan untuk "jangan hardcode"):
   - `midi.clip` sudah nyata (`timeline_lanes.cpp` -> `AudioEngine::seekLayerClipBeat`);
     lanjutkan provider untuk `media.video`, `graph.visual`, `generic.visual`, `media.audio`,
     `graph.audio` di layer engine/nodes.
   - Pindahkan cabang `MainWindow::syncAudioEngine()` / `enforceUiTransport()` ke provider
     lane bertahap tanpa mengubah perilaku seek/scrub/loop yang sudah lulus.
   - `PlacementRuntimeService` + `ClipRuntimePlan` sudah dipakai untuk transisi placement
     dan preview; perluas test compiler/lane per tipe clip.
2. **CommandRegistry bersama** - fondasi sudah ada (`TimelineCommandRegistry` + MCP
   `timeline.command`/`timeline.commands`); lanjutkan:
   - Bridge aksi Node Editor/Clip panel ke `MainWindow::executeTimelineCommand`.
   - Tambahkan command `timeline.page.*` bersama P3; ClipGraph tetap source of truth.
3. **P3 multi-timeline page/tab (hampir lengkap; sisa polish):**
   - Rename page + reorder via drag/command sudah ada helper (`moveTimelinePage`); tambah
     dialog rename bila perlu; simpan posisi playhead per page; undo entry membawa page id
     dan restore mengaktifkan page (saat ini snapshot sudah menyimpan pages + active id).
   - Tampilkan badge "Page switch queued - bar N" di panel saat pending switch.
4. **P4 polish & rilis:** migrasi tipe legacy ke ClipGraph/provider, dokumentasi user-guide,
   performance/benchmark seek/scrub, acceptance v0.3.0, baru kemudian bump/rilis setelah
   approval bersama. Jangan ubah versi 0.2.10 selama pengembangan.

## 6. File sentuh utama

- `src/rona/domain/timeline.{h,cpp}` — model/ticks/edit commands/layer ownership.
- `src/rona/domain/timeline_playback.{h,cpp}` — SongClock, TimelinePlayer (events
  `Started/Stopped/Seeked/Looped`, `clipTick`), TimelinePlayback transport.
- `src/rona/domain/clip_runtime_plan.{h,cpp}` — compiler capability modular.
- `src/rona/domain/transport_arbiter.h` — soft focus/arbiter headless.
- `src/rona/engine/mix_state.h` — `LayerRuntime` placement fields (`placement_id`,
  `placement_clip_start_tick`, `placement_seek_serial`, `placement_loop`).
- `src/rona/engine/audio_engine.{h,cpp}` — `AudioClipSpec.seekSerial`,
  `requestSeek`/voice seek, `waveformPeaks` + peaks cache.
- `src/rona/ui/timeline_panel.{h,cpp}` — panel UI + preview/overlay/scrub/edit.
- `src/rona/ui/main_window.{h,cpp}` — Timeline runtime bridge, arbiter integration,
  thumbnail push, edit commands, undo.
- `src/syntetika/core/transport_scheduler.h` — Timeline boundary events.
- `tests/foundation_test.cpp` — test TimelinePlayback, scheduler, layer lock,
  ClipRuntimePlan, TransportArbiter.
- `docs/timeline-workflow-research.md`, `docs/roadmap-v0.3-timeline.md`,
  `docs/roadmap-v0.2-tasks.md`.

## 7. Aturan kerja yang harus dijaga

- Jangan commit `AGENTS.md`, `DESIGN.md`, `Project/`, `media/audio/` (user-local).
- `src/rona/domain` dan `src/syntetika` wajib bebas dependency UI/OBS/Qt
  (`ctest -R framework-boundaries`); komentar di header domain jangan menyebut nama
  kelas UI/forbidden dependency.
- Semua warna UI lewat `token()/themedColor()/themedCss()`; ikuti `DESIGN.md`.
- Satu gestur edit Timeline = satu undo step (`commitUndo(true)`).
- Sebelum push: fetch/rebase karena tim Mac rutin push; push ke `main` dan `main:macos`
  (atau merge `main` ke `macos`) agar dua branch sinkron.
- Jangan bump `CMakeLists`/version/tag/GitHub Release sampai approval v0.3.0.
