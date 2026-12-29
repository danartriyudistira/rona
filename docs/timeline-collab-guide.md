# Panduan Kolaborasi & Ekstensi Timeline (Windows + Mac)

Dokumen ini menjelaskan kontrak bersama agar Tim Windows, Tim Mac, Node Editor, dan modul
baru bisa mengembangkan Timeline secara paralel tanpa saling merusak. Prinsipnya:
**satu kontrak murni di `rona/domain`, implementasi platform di lane/provider, aksi lewat
satu command registry.**

## 1. Peta lapisan & pemilik file

```text
UI / MCP / Node Editor bridge
  src/rona/ui/timeline_panel.*        panel + gestur (tanpa deteksi tipe clip)
  src/rona/platform/mcp_server.cpp    MCP -> MainWindow::executeTimelineCommand
  src/rona/ui/main_window.*           host tipis: binding command + runtime bridge

Domain murni (tanpa Qt/OBS, wajib lolos ctest framework-boundaries)
  src/rona/domain/timeline.*          model, edit commands, validasi, layer lock
  src/rona/domain/timeline_playback.* SongClock, TimelinePlayer, TimelinePlayback
  src/rona/domain/transport_arbiter.h soft focus + ownership layer
  src/rona/domain/clip_runtime_plan.* compiler Clip/ClipGraph -> capability + lane spec
  src/rona/domain/placement_runtime.* PlacementRuntimeService + ClipLane + registry
  src/rona/domain/timeline_commands.* TimelineCommandRegistry + validasi parameter

Engine / renderer (platform, menerima kontrak domain)
  AudioEngine / OBS source / VideoSync / NodeGraphSource / lane provider baru
```

Aturan batas:
- `src/rona/domain/*` tidak boleh include Qt/OBS/UI/engine; jangan menyebut nama kelas UI
  di komentar (gate `framework-boundaries` memeriksa string).
- Timeline panel dan host tidak boleh menambah cabang `if (sourceId == ...)`,
  `if (nodeType == ...)`, atau cek ekstensi file. Semua klasifikasi lewat
  `ClipRuntimePlan`.
- Semua aksi Timeline (UI, Node Editor, MCP) memakai `TimelineCommandRegistry` yang sama.

## 2. Kontrak yang sudah tersedia

### 2.1 `ClipRuntimePlan` (`clip_runtime_plan.h`)
Compiler mengubah clip (legacy ataupun ClipGraph) menjadi data generik:
- capability `hasVisual/hasAudio/hasMidi/loopable/timelineDriven`
- `lanes[]`: `ClipLaneSpec { laneId, provider, capability }`
  - contoh provider: `media.video`, `graph.visual`, `generic.visual`, `media.audio`,
    `graph.audio`, `midi.clip`
- preview: aset audio/video, durasi, dan `clipPlanPreviewKind()` yang dipakai panel Timeline
  (`Video/Generator/Audio/Midi/Placeholder`).

Provider key adalah titik ekstensi. Menambah tipe clip/node baru = menambah factory untuk
provider key (atau menghasilkan provider key baru dari compiler) tanpa menyentuh panel.

### 2.2 `PlacementRuntimeService` + `ClipLane` (`placement_runtime.h`)
State machine headless untuk event `TimelinePlaybackEvent`:
- `Started` → membuat lane dari `plan.lanes` lewat `ClipLaneRegistry`, memanggil
  `start(ctx)` + `setPlaying()`; `seekSerial = 0`.
- `Seeked` → **tidak** membuat lane baru / tidak restart; menaikkan `seekSerial`, lalu
  memanggil `seek(ctx)` pada lane yang sama.
- `Stopped` → `stop()` + melepas lane; `Looped` → event bookkeeping.
- `releaseLayer(layerId)` dipanggil saat Session mengambil alih layer; `reset()` untuk
  stop total.
- `TransportContext` murni berisi `pageId`, `placementId`, `clipId`, `layerId`,
  `instanceKey`, `songTick`, `clipTick`, `clipSeconds`, `localBeat`, `bpm`, `playing`,
  `paused`, `loop`, `placementLoop`, `seekSerial`.

Contoh mendaftarkan provider lane (di layer engine/UI host, bukan di domain):

```cpp
ClipLaneRegistry registry;
registry.registerProvider("media.video",
    [](const ClipRuntimePlan& plan, uint64_t placementId) -> std::unique_ptr<ClipLane> {
        return std::make_unique<MyObsOrEngineVideoLane>(plan, placementId);
    });
registry.registerProvider("midi.clip",
    [](const ClipRuntimePlan& plan, uint64_t placementId) -> std::unique_ptr<ClipLane> {
        return std::make_unique<MyMidiLane>(plan, placementId);
    });
```

`MainWindow::applyTimelineEventsLocked()` sudah mendelegasikan transisi placement ke
`placementRuntime_` dan memetakan `PlacementRuntimeChange` ke `LayerRuntime`/arbiter.
`timelineLaneRegistry_` masih kosong di host sampai provider engine didaftarkan — itulah
salah satu pekerjaan bersama berikutnya (lihat §5).

### 2.3 `TimelineCommandRegistry` (`timeline_commands.h`)
Registry headless berisi `TimelineCommandSpec { id, label, category, shortcut, description,
params[], handler }` dengan validasi tipe (`Tick/Int/Number/Bool/String/Id/IdList/StringList`)
dan `describe()` untuk katalog JSON.

Command yang sudah terdaftar di host:
- `timeline.transport.play|stop|toggle|seek`
- `timeline.stop_all_layers` (Stop Timeline + semua Session layer/preview, clear override;
  lock layer tetap)
- `timeline.focus.toggle|set`
- `timeline.edit.move|trim_start|trim_end|split|duplicate|delete|nudge`
- `timeline.marker.add`
- `timeline.loop.toggle|set`
- `timeline.clip.add`
- `timeline.page.list|add|duplicate|remove|rename|switch|move` (`switch` mendukung
  `quantized`; mutasi add/remove/duplicate/rename ditolak saat Timeline playing)
- `timeline.lanes` (provider `ClipLane` terdaftar + active placement count; `midi.clip`
  sudah tersambung ke `AudioEngine::seekLayerClipBeat`)

Jalur pemakaian:
- Panel Timeline → `MainWindow::onTimelineEdit()` → `TimelineCommandRegistry::execute()`.
- Tombol Play/Stop & Arm → command registry yang sama.
- MCP (`src/rona/platform/mcp_server.cpp`):
  - `{"method":"timeline.commands"}` → katalog command + parameter typed.
  - `{"method":"timeline.command","id":"timeline.transport.seek","params":{"tick":3840}}`.
  - `{"method":"timeline.command","id":"timeline.page.add","params":{"name":"Outro"}}`.
- Node Editor bridge (belum diimplementasikan) cukup memanggil
  `MainWindow::executeTimelineCommand(id, paramsJson, &result, &error)`.

Contoh menambah command baru:

```cpp
TimelineCommandSpec spec;
spec.id = "timeline.page.switch";
spec.label = "Switch Timeline Page";
spec.category = "page";
spec.params = {
    {"pageId", TimelineCommandParamType::Id, true, "Target page id"}};
spec.handler = [this](const json& params) {
    TimelineCommandResult result;
    // panggil implementasi host; jangan menaruh logika media di sini
    result.ok = true;
    return result;
};
timelineCommands_.registerCommand(std::move(spec));
```

## 3. Resep menambah tipe clip/node baru

1. Daftarkan `NodeTypeSpec`/metadata di NodeRegistry (domain visual/audio/midi, transport
   policy, preview) — bukan di panel Timeline.
2. Pastikan compiler `compileClipRuntimePlan()` mengenali capability graph tersebut
   (via adapter ClipGraph/NodeRegistry) dan menghasilkan `ClipLaneSpec` yang benar.
3. Daftarkan `ClipLane` factory untuk provider key di layer engine (Windows/Mac boleh
   punya implementasi berbeda di balik key yang sama).
4. Tambah test compiler plan + test kontrak lane (lihat §4); **tidak perlu** mengubah test
   Timeline/UI jika kontraknya sudah benar.
5. Jangan menambah `if (sourceId...)/if extension.../if nodeType...` di
   `timeline_panel.cpp` atau `main_window.cpp`.

## 4. Baseline verifikasi bersama

Baseline saat ini (commit setelah P1/P2 + fondasi kolaborasi):
- `rona-tests`: **9507 assertions / 225 test cases**.
- `ctest`: **2/2** (termasuk `framework-boundaries`).
- Release smoke Windows lulus; Mac menjalankan `./scripts/ci-local-macos.sh`.
- Versi tetap **0.2.10 beku**; jangan bump versi/tag/GitHub Release sampai v0.3.0
  disetujui.

Test baru yang menjaga kontrak:
- `ClipRuntimePlan compiles lane providers and preview capabilities`
- `PlacementRuntimeService creates lanes once and seeks without retrigger`
- `TimelineCommandRegistry validates typed params and dispatches`
- `Timeline pages migrate, edit, duplicate, switch and round-trip`
- `TimelinePlayback switches pages immediately, quantized at bar and loop end`
- test lama Timeline/arbiter/playback tetap wajib hijau.

## 5. Pembagian kerja yang saling melengkapi

Pilih paket yang tidak bertabrakan file; koordinasikan lewat commit kecil + pesan.

| Paket | Fokus Windows | Fokus Mac | File utama |
|---|---|---|---|
| Lane provider runtime | Daftarkan provider OBS/AudioEngine/engine video/cooked/warped/node graph di host; pindahkan cabang `syncAudioEngine()`/`enforceUiTransport()` ke provider | Implementasi lane provider Mac (OBS/Syphon/VideoSync/Mac audio) memakai kontrak yang sama; validasi seek/scrub di Mac | `main_window.cpp`, `audio_engine.*`, lane provider baru |
| Multi-page | Playback `pageId`/`PageSwitchEvent` + switch quantized saat playing; bridge Node Editor | UI tab strip page (tambah/hapus/duplikat/rename/reorder via command `timeline.page.*`), shortcut pindah page, simpan playhead per page | `timeline_playback.*`, `timeline_panel.*`, `main_window.*` |
| Command & Node Editor | Bridge action Node Editor ke `TimelineCommandRegistry`; command `timeline.page.*`; perluas MCP | Command palette/help UI + shortcut binding konsisten Mac (Option/Command) | `timeline_commands.*`, `main_window.cpp`, `mcp_server.cpp`, `node_editor_window.*` |
| Polish & acceptance | Performance seek/scrub, cache plan/waveform, user guide | Uji UI Mac, theme tokens, smoke/CI lokal, laporan gap | docs, `timeline_panel.*`, scripts |

Aturan sinkronisasi:
- Sebelum push: `git fetch origin`, rebase/merge, lalu push ke `main` dan `main:macos`
  agar dua branch tetap sama.
- Perubahan kontrak (mis. field `TransportContext`/`ClipRuntimePlan`) harus kecil,
  additive, disertai test, dan dicatat di `docs/timeline-handoff.md`.
- Jangan commit file user-local: `AGENTS.md`, `DESIGN.md`, `Project/`, `media/audio/`.
- Semua warna UI lewat token tema (`token()/themedColor()/themedCss()`), ikuti `DESIGN.md`.

## 6. Gap yang masih perlu dilengkapi bersama

1. **Provider lane nyata di host**: selesai (29 Des) — `midi.clip`, `media.video`,
   `media.audio`, `graph.visual`, `graph.audio`, `generic.visual` aktif di
   `timeline_lanes.cpp`; provider mempublikasikan `TimelineLaneState` (keyed placementId)
   dan mengirim aksi ke `AudioEngine`/MIDI. `syncAudioEngine()` dan `enforceUiTransport()`
   hanya membaca state generik provider; field placement duplikat di `LayerRuntime` sudah
   dihapus, dan snapshot Studio memakai state provider retired lewat `placement_id`.
2. **Multi-timeline page/tab**: model + serialisasi + repair + undo + command `timeline.page.*` + switch quantized + tab strip UI + rename/reorder + drag tab + simpan/restore playhead per page + cancel pending (`timeline.page.cancel_switch`) sudah ada di Mac (29 Des); sisa uji acceptance lintas OS.
3. **Node Editor → command registry**: hubungkan aksi Node Editor/Clip panel ke command
   Timeline yang sama; ClipGraph tetap source of truth edit clip.
4. **P2 sisa kecil**: tombol “Stop All Layers”, UI lock layer, badge ownership per layer.
5. **P4**: user guide, benchmark performa, acceptance v0.3.0, baru bump/rilis setelah
   approval bersama.
