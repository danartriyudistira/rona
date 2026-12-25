# Riset: Framework & Referensi untuk Timeline / Arrange RONA

> **Tanggal riset:** 25 Desember 2026
> **Untuk:** RONA v0.3 — Timeline / Arrange (lihat [roadmap-v0.3-timeline.md](roadmap-v0.3-timeline.md))
> **Lisensi RONA:** GPL-3.0-only · **Stack:** C++20, Qt 6, libobs, FFmpeg, Bungee, custom `rona-core`
>
> Dokumen ini mencatat framework, pustaka, dan proyek yang bisa **dipakai,
> diadaptasi, atau dijadikan referensi** agar timeline tidak dibangun dari nol. Semua
> fakta lisensi/versi dicek dari sumber publik pada tanggal di atas; lisensi tiap repo
> wajib diverifikasi ulang (per-file, terutama SPDX header) sebelum menyalin kode.

---

## 1. Ringkasan keputusan

| Kebutuhan RONA | Rekomendasi | Kandidat utama | Lisensi | Verdict |
|---|---|---|---|---|
| **UI timeline** (ruler, track, clip, playhead, drag/snap/razor) | Bangun sendiri sebagai widget Qt custom-paint (pola Node Editor), **contek kode/pola** proyek Qt yang sudah matang | LMMS `SongEditor`/`TimeLineWidget`, Kdenlive `timeline2`, FrameTrellis, Shotcut QML | GPL-2.0+/GPL-3.0+ | **Tidak ada library drop-in yang layak**; adaptasi referensi |
| **Model data** `Timeline`/`Placement` + validasi + undo | Tetap model RONA sendiri (`rona-core`); tiru disiplin FrameTrellis (`ft_timeline`/`ft_editing`) & Kdenlive (validated ops, undo lambda) | FrameTrellis, Kdenlive, OpenTimelineIO (istilah) | GPL-3.0+/Apache-2.0 | **Adaptasi pola/kode terpilih** |
| **Scheduling & transport sample-accurate** | Tetap `rona-core` + `AudioEngine` (gate G2 v0.2); referensi state machine/tempo Ardour | Ardour `TransportFSM`, `TempoMap` | GPL-2.0-or-later | **Referensi desain** |
| **Mesin playback/render** | **Jangan diganti** — libobs + `AudioEngine` + `TransportClock`/`ClipRuntime` sudah ada | — | — | **Tolak** MLT/GES/Tracktion/libopenshot sebagai runtime |
| **Import/export editorial** (OTIO/FCPXML/EDL) — v0.4+ | Opsional: adopsi OpenTimelineIO C++ | OpenTimelineIO | Apache-2.0 | **Kandidat bagus (nanti)** |
| **Export / offline render** — v0.4+ | Proses helper terpisah berbasis MLT (atau filtergraph FFmpeg) | MLT 7.x, libopenshot | LGPL-2.1+/LGPL-3.0+ | **Kandidat (nanti)** |
| **Automation/keyframes** — v0.4+ | Sumber modulasi RONA sendiri; referensi `Keyframe` libopenshot / Qt Quick Timeline | libopenshot, Qt Quick Timeline | LGPL-3.0+/GPL-3.0 | **Referensi** |
| **3D (v0.2)** | Sudah berjalan di engine3d + cgltf/stb; di luar cakupan riset ini | — | — | — |

**Kesimpulan:** bagian yang "mahal" dari timeline (engine playback, render, audio,
sinkron) **sudah dimiliki RONA**; yang belum dan perlu dibangun adalah **model waktu,
scheduler, UI sequence, dan operasi edit**. Untuk itu tidak ada framework C++/Qt yang
siap pakai — tetapi ada beberapa proyek GPL yang bisa diadaptasi (terutama
**FrameTrellis**, **LMMS**, **Kdenlive**) dan satu standar data yang layak diikuti
(**OpenTimelineIO**).

---

## 2. Matriks kandidat

| Kandidat | Jenis | Lisensi | Kompatibel dgn RONA GPL-3.0? | Aktivitas (per 25 Des 2026) | Nilai untuk RONA |
|---|---|---|---|---|---|
| **FrameTrellis** (`sanskarIN/frametrellis`) | Editor video C++20 + Qt Quick + MLT, arsitektur modular | **GPL-3.0-or-later** | ✅ ya | Aktif; v1.5.0 Nov 2026, v1.6.2 Des 2026 | ⭐⭐⭐ **Pola arsitektur & `ft_timeline`/`ft_editing` bisa diadaptasi** |
| **OpenEditor** (`yuno3311/OpenEditor`) | NLE C++17 + Qt 6 Widgets + FFmpeg, MCP server | **MIT** | ✅ ya (dengan notice) | Sangat baru (Nov 2026), 8★ | ⭐⭐ Referensi UI/operasi edit; kode bisa dipelajari |
| **FilmCraft** (`storytold/filmcraft`) | NLE profesional Rust (wgpu, codec sendiri, UI egui, command/MCP) | **Apache-2.0 / MIT** (dual) | ✅ ya (dengan atribusi) | Sangat aktif; ~20 rb ★, 8.292 commit (mulai Sep 2026) | ⭐⭐⭐ Referensi workflow familiar + arsitektur command/engine; **bukan** dependensi |
| **OpenTimelineIO** (AcademySoftwareFoundation) | API & format interchange editorial (C++ core + Python) | **Apache-2.0** | ✅ ya (dengan NOTICE) | Aktif; 0.18.x, 0.19 dev | ⭐⭐⭐ Istilah/schema + adapter OTIO nanti |
| **MLT Framework** | Engine multitrack timeline (XML), dipakai Shotcut/Kdenlive | **LGPL-2.1-or-later** (modul GPL) | ✅ ya | Aktif; v7.42.0 Okt 2026 | ⭐⭐ Kandidat **offline render helper**; bukan runtime |
| **libopenshot** | Library timeline/keyframe C++ (mesin OpenShot) | **LGPL-3.0-or-later** (audio via JUCE) | ✅ ya (cek JUCE) | Aktif | ⭐⭐ Referensi timeline/keyframe; bukan runtime |
| **GStreamer Editing Services (GES)** | Library NLE di atas GStreamer | LGPL-2.1-or-later | ✅ ya | Aktif di monorepo GStreamer | ⭐ ⭐ Beban berat, duplikasi media pipeline — tidak disarankan |
| **Tracktion Engine** | Engine DAW/arrangement C++20 (JUCE module) | **GPL-3.0-or-later** / komersial | ⚠️ via JUCE (AGPL-3.0/komersial) | Aktif | ⭐⭐ Referensi model DAW; **sulit dipakai** di RONA |
| **JUCE 8/9** | Framework audio/app C++ | **AGPL-3.0** / komersial | ❌ untuk RONA GPL-3.0 | Aktif | ❌ Jangan di-link tanpa lisensi komersial |
| **LMMS** (`LMMS/lmms`) | DAW Qt Widgets; `SongEditor`/`TimeLineWidget`/`TrackView` | **GPL-2.0-or-later** | ✅ ya | Matang (v1.2.2) | ⭐⭐⭐ **Referensi widget timeline Qt paling dekat** |
| **Qtractor** | DAW audio/MIDI Qt | **GPL-2.0-or-later** | ✅ ya | Aktif | ⭐⭐ Referensi perilaku clip & edit |
| **Kdenlive** (`src/timeline2`) | NLE Qt/QML + MLT, MVC timeline, undo lambda | GPL-3.0 / KDE-Accepted-GPL | ✅ ya | Aktif | ⭐⭐⭐ Referensi model/controller/undo (QML berat) |
| **Shotcut** | NLE Qt/QML + MLT, timeline QML | GPL-3.0-or-later | ✅ ya | Aktif | ⭐⭐ Referensi UX & QML |
| **Olive** (`olive-editor/olive`) | NLE C++/Qt/OpenGL, timeline sendiri | GPL-3.0 | ✅ ya | **Dormant** (kode terakhir Sep 2023) | ⭐ Referensi ide; jangan dijadikan dependensi |
| **Ardour** (`libs/ardour`, `libs/temporal`) | DAW C++/GTK | **GPL-2.0-or-later** | ✅ ya | Aktif (v8.x) | ⭐⭐ Referensi `TransportFSM`, `TempoMap`, playlist/region |
| **Zrythm** | DAW C++23/Qt/QML/JUCE | **AGPL-3.0-or-later** | ❌ (tidak boleh salin kode) | Aktif | ⭐ Ide UX saja |
| **Qt Quick Timeline** | Modul QML keyframe animasi | GPL-3.0 / komersial (bukan LGPL) | ✅ ya (proyek GPL) | Bagian dari Qt | ⭐ Untuk automation/keyframes jika pakai QML |
| **Etro** (`etro-js/etro`) | Framework video editing TypeScript (browser) | GPL-3.0 | ✅ ya | Aktif | ❌ Bukan UI/timeline; tidak relevan |
| Widget kecil: `QtEditorialTimelineWidget`, `chatzich/VideoTimeline`, `rivenblades/Timeline`, `AdamHassan338/TimelineWidget` | Widget timeline Qt eksperimental | MIT / Unlicense / tidak jelas | ✅ (sebagian) | Kecil, tidak terawat (2018–2023) | ❌ Terlalu mentah untuk dependensi; hanya baca ide |

---

## 3. Analisa kandidat utama

### 3.1 FrameTrellis — pola arsitektur paling relevan (GPL-3.0-or-later)

Editor video lokal C++20 + Qt Quick + MLT (rilis stabil 1.x kedua di 2026, aktif di
Linux/Windows/macOS). Yang menarik bukan editornya, melainkan **pemecahan
library-nya** — hampir persis pola yang RONA butuhkan:

```
ft_core      → Rational, FrameRate, timecode, Result/Error, ids, logging  (Qt Core)
ft_timeline  → tracks, clips, validated edit operations, snapping          (Qt Core saja)
ft_project   → media assets, project aggregate, format file
ft_editing   → undoable commands (CommandHistory), ProjectDocument
ft_engine    → MLT runtime, project → MLT graph
ft_ui        → QML module + C++ controllers/models
```

Prinsip yang layak diadopsi:

- **Domain logic tanpa UI dan tanpa MLT** — `timeline` & `editing` hanya butuh Qt Core
  dan diuji cepat. RONA sudah punya target `rona-core` + cek `framework-boundaries`;
  jadikan `timeline` & `editing` modul baru di dalamnya.
- **Waktu integer/rational** — posisi/durasi dalam frame integer pada frame rate
  rasional; identitas clip tidak pernah bergantung floating point.
- **Validated edits** — setiap operasi mengecek prasyarat (overlap, panjang sumber,
  jenis track, lock); bila gagal, timeline **tidak berubah sama sekali** (return
  `Result`/`Status`).
- **Undo via snapshot per-track yang berubah** — command menyimpan hanya track yang
  terdampak.
- **Untrusted input** — project/media diperlakukan sebagai input tidak tepercaya
  (validasi ketat, batas ukuran).
- **Export di proses terpisah** — kegagalan codec tidak menjatuhkan aplikasi.

Cocok untuk disalin/diadaptasi (GPL-3.0-or-later → GPL-3.0, dengan atribusi): logika
`ft_timeline` (snapping, validasi overlap, operasi trim/split) dan `ft_editing`
(command + history). Perbedaan yang harus disesuaikan: RONA memakai **beat** (dengan
BPM) dan clip AV-nya sudah ada (`Clip`, `ClipRuntime`), bukan model clip video murni
berbasis frame.

### 3.2 OpenEditor — NLE Qt 6 Widgets modern, lisensi MIT

Proyek baru (Nov 2026) dari `yuno3311`: NLE lengkap C++17 + **Qt 6 Widgets** + FFmpeg
pipes, dengan timeline multi-track (razor, ripple delete, trim to playhead, linked
clips, nested sequences, markers, paste attributes), mixer audio, efek GPU/CPU,
keyframes, dan MCP server. Arsitektur: `src/core` (project model, undo, edit ops,
media probing) → `src/engine` (compositor, mixer, export) → `src/ui` (panels,
timeline).

- **Nilai:** referensi UI/UX NLE di **Qt Widgets** (bukan QML), dan karena MIT,
  pola/kode boleh diadaptasi dengan atribusi. Dekat dengan konteks RONA (Qt Widgets,
  MCP, timeline editing).
- **Risiko:** sangat muda (bukan dependensi), hanya Windows, engine-nya CPU/FFmpeg
  (bukan libobs), jadi jangan diadopsi sebagai mesin — **baca polanya** (operasi edit,
  struktur panel, keyframe) dan pantau perkembangannya.

### 3.3 OpenTimelineIO — standar data editorial (Apache-2.0)

API + format interchange untuk informasi cut editorial: `Timeline`, `Stack`, `Track`,
`Clip`, `Gap`, `Transition`, `Marker`, `Effect`, `TimeRange`, `RationalTime`.
C++ core dipakai juga oleh binding Python; adapter untuk FCPXML/EDL/AAF/OTIO.

- **Nilai:** istilah dan schema yang sudah mapan; `RationalTime`/`TimeRange` bisa
  menjadi referensi untuk konversi beat↔detik↔frame; suatu hari RONA bisa
  **mengekspor/impor `.otio`** untuk interoperabilitas dengan Premiere/Resolve.
- **Bukan untuk model internal:** OTIO murni editorial — tidak mengenal MIDI,
  parameter efek, automation, audio bus, atau `clipId` pool khas RONA. Jangan
  memaksakan model RONA masuk ke schema OTIO; cukup petakan saat ekspor.
- **Keputusan:** belum perlu dependensi di v0.3; dokumentasikan pemetaan istilah
  (`Placement` ↔ `Clip` di track, `Marker`, `TimeRange`) dan pertimbangkan adapter
  OTIO di v0.4+ (Apache-2.0 → tambahkan ke `THIRD_PARTY_NOTICES.md` + NOTICE).

### 3.4 MLT Framework — kandidat render/export nanti (LGPL-2.1-or-later)

Framework multitrack (authoring DOM: playlist, track, filter, transition) dengan
serialisasi XML; mesin di balik Shotcut & Kdenlive; sangat aktif (v7.42.0 Okt 2026),
dukungan FFmpeg luas, keyframes, GPU via Movit, multi-modul. Framework berlisensi
LGPL-2.1-or-later; sebagian modul GPL (`normalize`, `qt`, dll) — konfigurasi build
menentukan.

- **Bukan untuk runtime RONA:** memakai MLT sebagai engine berarti menduplikasi
  renderer libobs, audio engine, dan semua source OBS/CEF/VST3 yang sudah dimiliki RONA.
- **Kandidat kuat untuk offline export/bounce (v0.4+):** proses helper
  `rona-render` yang menerima rencana render (placement + media) dan menghasilkan file
  lewat MLT. Terpisah dari aplikasi (aman dari crash codec) — pola yang sama dengan
  FrameTrellis `frametrellis-render`.
- **Lisensi:** LGPL-2.1-or-later kompatibel dengan GPL-3.0 (dynamic link, sertakan
  teks lisensi & sumber). Sebelum dipakai: uji build Windows (MSYS2) + macOS
  (Homebrew) dan ukuran bundle.

### 3.5 libopenshot (LGPL-3.0-or-later)

Library C++ timeline/keyframe: `Timeline`, `Clip`, `Keyframe`/`Point` (bezier, linear,
constant), `FrameMapper`, banyak reader/writer. **Nilai:** referensi desain keyframe
(titik, handle, interpolasi) dan model `Timeline` → `Clip` → effect. **Catatan:** audio
memakai JUCE (perhatikan lisensi JUCE 8/9 AGPL-3.0/komersial); bukan runtime untuk
RONA. Gunakan sebagai referensi, jangan di-link.

### 3.6 GStreamer Editing Services (GES) — LGPL-2.1-or-later

Library NLE di atas GStreamer: `GESTimeline`, `GESLayer`, `GESTrack`, `GESClip`,
auto-transition, overlap rules, `GESPipeline` untuk preview/render, simpan/muat.
Aktif di monorepo GStreamer. **Tidak disarankan untuk RONA:** menambah stack GStreamer
besar di Windows/macOS, menduplikasi media pipeline/audio device, dan aturan overlap
layer-nya beda dengan model layer RONA. Ide yang bisa dipinjam: pemisahan
Timeline/Layer/Track, aturan overlap, commit/edit API.

### 3.7 Tracktion Engine & JUCE — referensi DAW, bukan dependensi

- **Tracktion Engine** (GPL-3.0-or-later / komersial; C++20; JUCE module) adalah
  engine DAW lengkap: `Edit`, `ClipTrack`, `AudioClip`, `MidiClip`, tempo/key/time
  signature sequence, automation, `TransportControl`, `RenderingEngine` (offline
  render). Kalau RONA ingin "mesin DAW siap pakai", ini kandidat satu-satunya yang
  serius.
- **Kenapa tidak dipakai sekarang:** (1) butuh JUCE, dan **JUCE 8/9 dual-license
  AGPL-3.0/komersial** — RONA GPL-3.0-only tidak bisa menautkan JUCE tanpa lisensi
  komersial; (2) Tracktion membawa audio device, plugin host, dan jalur audio
  sendiri → bertabrakan dengan `AudioEngine`/libobs/VST host RONA; (3) UI tetap harus
  dibangun sendiri. Biaya integrasi >> manfaat untuk v0.3.
- **Nilai:** baca `Edit`/`ClipTrack`/`TempoSequence`/`RenderingEngine` sebagai
  referensi model dan untuk membayangkan `export/bounce` offline nanti.

### 3.8 LMMS, Qtractor, Kdenlive, Shotcut, Olive, Ardour — referensi (kode boleh dipinjam)

| Proyek | Lisensi | Yang layak dipelajari/diadaptasi |
|---|---|---|
| **LMMS** | GPL-2.0-or-later | `TimeLineWidget` (ruler bar/beat, loop brace, playhead, drag marker), `SongEditor` (mode Draw/Knife/Select, rubberband select, snap per grid), `TrackView`/`TrackContentWidget` (drag clip, zoom horisontal). Paling dekat dengan widget Qt Widgets sederhana; kode ~1–2 rb baris per file. |
| **Kdenlive** | GPL-3.0 / KDE-Accepted-GPL | `src/timeline2/model/timelinemodel.*` (semua perubahan lewat `requestClipMove` dkk. yang memvalidasi & mengembalikan undo/redo lambda), `timelineitemmodel` (model QAbstractItemModel untuk QML), `timelinecontroller` (interaksi ↔ model), `SnapModel`. Referensi terbaik untuk MVC timeline + undo lambda. |
| **Shotcut** | GPL-3.0-or-later | `src/qml/views/timeline/timeline.qml` dkk.: track header Repeater, clip delegate, selection logic — referensi jika suatu saat ingin QML. |
| **Qtractor** | GPL-2.0-or-later | Perilaku clip DAW: non-destruktif, clip properties (offset/length/fade/gain/stretch), clip/range/rectangle selection, snap ticks, split/extend, MIDI clip display. |
| **Ardour** | GPL-2.0-or-later | `libs/ardour` `TransportFSM` (state machine transport: roll/stop/locate/preroll/count-in), `libs/temporal` `TempoMap` (Beats fixed-point 1920 PPQ, superclock, RCU), region/playlist. Referensi untuk gate G2 (scheduler) dan tempo map masa depan. |
| **Olive** | GPL-3.0 | Timeline/undocommands (ripple/split/track/workarea) — ide; proyek dormant sejak 2023, jangan dijadikan sumber kode utama. |
| **Zrythm** | AGPL-3.0-or-later | **Jangan salin kode.** Ide UX: adaptive snap, tool select/eraser/cut/ramp, track lanes, automation clips, bounce in place. |

### 3.9 FilmCraft — NLE Rust dengan workflow yang sudah dikenal creator (Apache-2.0 / MIT)

`storytold/filmcraft` adalah editor video profesional yang ditulis dari nol dalam
Rust (mulai Sep 2026, ~20 rb ★, 8.292 commit — sangat aktif). Bukan library: ini
aplikasi lengkap (codec H.264/HEVC/ProRes/AAC/Opus sendiri, kompositor wgpu, audio
DSP, teks, captions, interchange). Lisensi dual **MIT / Apache-2.0** → kompatibel
penuh dengan RONA GPL-3.0 (dengan atribusi).

Yang membuatnya relevan untuk RONA v0.3 **bukan kodenya, melainkan cara ia membangun
"rasa familiar"**:

- **Familiar by design** — target paritas eksplisit dengan Premiere Pro 2026
  (`docs/target-app-parity.md`, `docs/ui-parity.md`): panel, workspace bernama
  (Editing, Assembly, Color, Effects, Audio), Source/Program monitor + bin,
  multi-track timeline dengan patch/target, sync lock, linked selection, tiga-point
  editing, toolset lengkap (Select, Ripple, Rolling, Rate Stretch, Razor, Slip,
  Slide, Pen, Hand, Zoom), Trim/Slip Monitor, marker, add edit `⌘K`, History panel,
  Keyboard Shortcuts editor dengan preset NLE. Prinsipnya: *"your hands already know
  where everything is."*
- **Everything is a command** — >650 command di registry engine (`id`, label, menu,
  shortcut, params, `enabled()` + alasan, `run()`); UI, CLI, JSON control channel, dan
  MCP server memanggil command yang sama. Widget punya automation id sehingga agen
  bisa mengklik/mengetik seperti manusia. Ini pola terbaik untuk "ekosistem & creator".
- **Exact time** — `Tick(i64)` pada 254.016.000.000/detik; frame rate rasional
  (`FrameRate {num, den}`); tidak ada `f64` detik dalam edit math.
- **Engine-first & swappable UI** — engine headless (crates `time`, `edit`, `render`,
  `engine`, dst.), UI egui hanya salah satu front-end; `cargo xtask` menegakkan batas
  layer.
- **CPU reference, GPU fast path** — kompositor CPU adalah oracle; jalur GPU diuji
  terhadapnya (golden image).
- **Copy-on-write snapshot** — project `Arc<Project>`; undo = stack snapshot; reader
  latar (playback, export) memegang snapshot tanpa lock. Selaras dengan target
  scheduler/snapshot RONA.
- **Dokumentasi jujur** — status alpha "breadth ~86%, ready for real work ~56%",
  daftar gap (kecepatan footage besar, grading/export masih CPU, belum ada plugin,
  codec delivery terbatas, Windows/Linux kurang teruji).

**Untuk RONA:** ambil **checklist familiarity + pola command registry + edit algebra
(`crates/edit`: insert/overwrite/razor/ripple/roll/slip/slide/rate stretch) + disiplin
waktu integer + COW snapshot**. UI egui-nya tidak bisa dipakai di Qt; sebagai
dependensi runtime tidak cocok (monolit aplikasi Rust, bukan library). Detail arah UX:
[timeline-ux-vision.md](timeline-ux-vision.md).

### 3.10 Yang sebaiknya dihindari

- **Ganti engine ke MLT/GES/libopenshot/Tracktion** — duplikasi engine, audio device,
  source OBS, plugin, dan proyek; RONA sudah punya semuanya.
- **JUCE 8/9 di proyek GPL-3.0-only** — lisensi AGPL-3.0/komersial; tidak bisa ditautkan
  tanpa lisensi komersial.
- **Menyalin kode Zrythm (AGPL) atau komponen Syntetika Engine ber-AGPL** ke RONA
  GPL-3.0 — tidak kompatibel; ide boleh, kode tidak.
- **Widget timeline kecil (2018–2023, 0–70★)** sebagai dependensi — kualitas dan
  lisensi tidak terjamin; tidak sepadan dengan menulis widget sendiri.
- **Timeline berbasis web/CEF (Etro, React timeline)** — menambah beban CEF (±475 MB
  per halaman), bridge JS, dan keluar dari arah native Qt RONA.

---

## 4. Daftar "pinjam" konkret per kebutuhan RONA

| Kebutuhan (v0.3) | Sumber pinjaman | Lisensi | Bentuk pinjam | Catatan integrasi |
|---|---|---|---|---|
| Validasi operasi edit + rentang waktu | FrameTrellis `ft_timeline`, `ft_core` | GPL-3.0-or-later | Adaptasi konsep/kode (validated ops, `Result`, integer time) | RONA pakai beat; sesuaikan tipe waktu (lihat §5) |
| Undo/redo timeline | FrameTrellis `ft_editing`; Kdenlive `timeline2` lambda-undo | GPL-3.0+/GPL-3.0 | Adaptasi: command + snapshot track terdampak / lambda do-undo | RONA sudah punya snapshot `Composition`; pilih satu pola |
| Snapping (grid beat/bar, tepi clip, playhead, marker) | Kdenlive `SnapModel`; LMMS `getSnapSize`/`quantize` | GPL-3.0 / GPL-2.0+ | Adaptasi logika + test | Reuse ide snap Node Editor RONA |
| Widget ruler + loop brace + playhead | LMMS `TimeLineWidget` | GPL-2.0-or-later | Adaptasi widget/paint code | LMMS Qt 5 → sesuaikan Qt 6 |
| Widget track/clip + mode Draw/Knife/Select | LMMS `SongEditor` + `TrackView`; OpenEditor UI (MIT) | GPL-2.0+ / MIT | Referensi/adaptasi | Bungkus dalam `TimelinePanel` RONA (QWidget custom-paint) |
| MVC timeline + controller + QML (jika memilih QML) | Kdenlive `timeline2`, Shotcut `timeline.qml` | GPL-3.0 / GPL-3.0+ | Referensi arsitektur | RONA saat ini Qt Widgets; QML = keputusan terpisah |
| Perilaku clip DAW (trim/loop/fade/selection) | Qtractor source/manual | GPL-2.0-or-later | Referensi perilaku | — |
| Transport state machine & tempo map | Ardour `libs/ardour` (TFSM), `libs/temporal` | GPL-2.0-or-later | Referensi desain (tidak copy) | Gate G2 v0.2 |
| Istilah & schema interchange | OpenTimelineIO | Apache-2.0 | Pemetaan istilah; adapter `.otio` v0.4+ | Tambah NOTICE bila memakai kode |
| Keyframe/automation (v0.4+) | libopenshot `Keyframe`; Qt Quick Timeline | LGPL-3.0+ / GPL-3.0 | Referensi / modul QML opsional | Belum untuk v0.3 |
| Export/offline render (v0.4+) | MLT 7.x sebagai helper process | LGPL-2.1+ (+modul GPL) | Integrasi library di proses terpisah | Uji packaging Windows/macOS dulu |
| Familiaritas NLE untuk creator (UX) | FilmCraft `README`, `docs/ui-parity.md`, `docs/keyboard.md`; OpenEditor; Kdenlive/Shotcut | Apache-2.0/MIT/GPL | Adaptasi prinsip & checklist | Lihat `timeline-ux-vision.md` |
| Command registry (UI = CLI = MCP) + enabled reason | FilmCraft `crates/engine/src/commands.rs` (pola) | Apache-2.0/MIT | Adaptasi desain ke `rona-core`/MCP RONA | Jangan port Rust; tulis ulang di C++ |
| Edit algebra murni (trim/split/ripple/roll/slip/slide) | FilmCraft `crates/edit` | Apache-2.0/MIT | Port logika + test bila perlu | Sesuaikan beat/ticks RONA |
| Exact time + COW snapshot + recovery journal | FilmCraft `time` / `project-files.md` | Apache-2.0/MIT | Referensi desain | Beat-based RONA tetap `Placement` ticks |

---

## 5. Implikasi untuk keputusan desain (M0)

Riset ini memperkuat rekomendasi sebelumnya dan menambah beberapa poin:

1. **Tidak ada alasan mengganti engine.** Yang diadopsi adalah *pola* timeline
   (validasi, undo, snapping, widget) — engine tetap milik RONA.
2. **Pertimbangkan waktu integer (ticks/PPQ) untuk `Placement`.**
   FrameTrellis memakai frame integer + frame-rate rasional; Ardour memakai `Beats`
   fixed-point 1920 PPQ. RONA saat ini memakai `double` beat + BPM float. Untuk
   placement, `int64 ticks` (mis. 960 atau 1920 PPQ) menghilangkan masalah pembulatan
   saat split/quantize/round-trip, lalu dikonversi ke `double` hanya di boundary
   scheduler. Putuskan di M0 (double beat tetap bisa, asalkan ada toleransi `epsilon`
   dan pembulatan eksplisit saat validasi).
   **Keputusan 25 Des 2026:** dipakai `int64 ticks` dengan `PPQ = 1920` untuk
   `Timeline`/`Placement` (lihat `roadmap-v0.3-timeline.md` 5.1); double beat hanya di
   boundary scheduler/UI.
3. **Struktur modul di `rona-core`** — tiru pemisahan FrameTrellis:
   `timeline` (model, placement, snap, validasi) dan `editing` (command + history)
   sebagai library headless yang diuji tanpa Qt/OBS; UI hanya memanggil command.
4. **Undo:** pilih satu pola — snapshot `Composition` (yang sudah dipakai RONA) atau
   command + snapshot track terdampak (FrameTrellis) — dan bungkus semua edit timeline
   di dalamnya; jangan menambah undo stack kedua.
5. **Model clip tetap milik RONA** (pool `clipId` + `placementId`); OTIO hanya untuk
   adapter/interchange di masa depan, bukan schema internal.
6. **Export/bounce adalah masalah terpisah** — selesaikan setelah v0.3 (MLT helper
   process atau FFmpeg), jangan mencampurnya dengan playback real-time.

---

## 6. Catatan lisensi untuk menyalin kode

RONA dirilis **GPL-3.0-only**. Sebelum menyalin kode dari proyek lain:

| Lisensi sumber | Boleh dipakai di RONA GPL-3.0? | Syarat |
|---|---|---|
| MIT / BSD / ISC / Unlicense | ✅ | Sertakan copyright + izin; catat di `licenses/` & `THIRD_PARTY_NOTICES.md` |
| Apache-2.0 | ✅ | Sertakan LICENSE + NOTICE; tandai file yang diubah |
| GPL-3.0-only / GPL-3.0-or-later | ✅ | Hasil gabungan tetap GPL-3.0; pertahankan header & atribusi; tandai perubahan |
| GPL-2.0-or-later | ✅ (pilih opsi "or later" → GPL-3.0) | Sama seperti di atas |
| LGPL-2.1 / LGPL-3.0 (-or-later) | ✅ (dinamis) | Link dinamis, sediakan teks lisensi & cara relink; modul GPL ikut GPL |
| **AGPL-3.0 (-or-later)** | ❌ | Tidak kompatibel dengan GPL-3.0-only (kecuali RONA diubah ke AGPL-3.0-only) |
| **GPL-2.0-only** | ❌ | Tidak kompatibel dengan GPL-3.0 |
| Komersial/proprietary | ❌ | Kecuali membeli lisensi (mis. JUCE komersial) |

Praktik: cek **SPDX header per file** (Kdenlive memakai
`GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL` per file); simpan catatan sumber
(nama repo, commit, path file, tanggal ambil) saat mengadaptasi kode agar atribusi
mudah ditulis. Ide/algoritma yang ditulis ulang mandiri tanpa menyalin ekspresi kode
tidak terkena batasan di atas.

---

## 7. Sumber yang dibuka (25 Des 2026)

- FrameTrellis — https://github.com/sanskarIN/frametrellis · https://sanskarin.github.io/frametrellis/docs/architecture/ · https://sanskarin.github.io/frametrellis/docs/licensing/
- OpenEditor — https://github.com/yuno3311/OpenEditor
- FilmCraft — https://github.com/storytold/filmcraft · `docs/architecture.md` · `docs/ui-parity.md` · `docs/project-files.md` · `crates/edit`, `crates/time`, `crates/engine`
- OpenTimelineIO — https://github.com/AcademySoftwareFoundation/OpenTimelineIO · https://opentimelineio.readthedocs.io/
- MLT — https://www.mltframework.org/ · https://www.mltframework.org/features/ · https://www.mltframework.org/docs/copyrightpolicy/
- libopenshot — https://github.com/OpenShot/libopenshot · https://www.openshot.org/libopenshot/
- GStreamer Editing Services — https://gstreamer.freedesktop.org/documentation/gst-editing-services/
- Tracktion Engine — https://github.com/Tracktion/tracktion_engine · https://www.engine.tracktion.com/
- JUCE — https://github.com/juce-framework/JUCE/blob/master/LICENSE.md
- LMMS — https://github.com/LMMS/lmms (`src/gui/editors/SongEditor.cpp`, `TimeLineWidget.cpp`)
- Qtractor — https://github.com/rncbc/qtractor
- Kdenlive — https://github.com/KDE/kdenlive (`src/timeline2/model/timelinemodel.hpp`, `src/timeline2/view/`)
- Shotcut — https://github.com/mltframework/shotcut (`src/qml/views/timeline/timeline.qml`)
- Olive — https://github.com/olive-editor/olive
- Ardour — https://github.com/Ardour/ardour · https://ardour.org/representing-time.html
- Zrythm — https://github.com/Zrythm/zrythm
- Qt Quick Timeline — https://doc.qt.io/qt-6/qtquicktimeline-index.html
- Etro — https://github.com/etro-js/etro
