# RONA v0.3 — Timeline / Arrange: Visi & Rencana

> **PERINGATAN / WARNING (28 Des 2026): Timeline UI disembunyikan sementara di `main` dan `macos`.**
> Panel Timeline, menu Panels > Timeline, drag/drop Session ke Timeline, dan aksi Add at
> Playhead dinonaktifkan lewat flag `kTimelineFeatureEnabled = false` di `main_window.cpp`.
> Model M1 (format v3/pool/placement) dan core M2 (`SongClock`/`TimelinePlayer`) tetap ada
> agar project lama aman, tetapi **jangan mengaktifkan atau merilis UI/workflow Timeline
> sebelum diskusi dan evaluasi fitur-fitur sebelumnya selesai**. Tim macOS: jangan
> menghapus flag ini saat membangun rilis berikutnya.


> **Status:** draft visi - 25 Desember 2026; status sinkronisasi per `7d4e61e`
> **Rilis saat ini:** v0.1.0 (Early Alpha)
> **Rilis 2:** v0.2.0 — penyempurnaan + 3D
> **Rilis 3:** v0.3.0 — fokus **Timeline / Arrange**
>
> Dokumen ini adalah arah pengembangan, bukan spesifikasi beku. Detail teknis
> (nama field, signature) boleh berubah selama prinsip di bagian 3 tidak dilanggar.

---

## 1. Visi

RONA adalah live VJ mixer dengan **Session grid** sebagai permukaan pertunjukan.
Mulai v0.3, RONA mendapat **panel Timeline (Arrange)** yang berdampingan dengan Session:
tempat clip dari Session disusun menjadi karya linear yang bisa diputar, diedit, dan
diulang — dengan rasa **sequence editor video (Premiere)** untuk gambar dan **track
DAW** untuk audio/MIDI.

Timeline **bukan mode terpisah**. Tidak ada tombol "switch to Arrange". Selama
pertunjukan, grid Session tetap hidup dan bisa di-klik; saat menyusun karya, panel
Timeline terbuka di sampingnya dan memakai clip yang sama. Satu proyek `.rona`, satu
master clock, satu mesin playback, dua cara memandangnya:

- **Session** = clip sebagai *sumber* dan permukaan live.
- **Timeline** = *penempatan* clip pada waktu, per layer, dengan aturan musik.

Visi jangka panjangnya: RONA menjadi satu-satunya alat yang dibutuhkan untuk
*menyusun* pertunjukan audio-visual (timeline) sekaligus *menjalankannya* (session) —
tanpa berpindah aplikasi dan tanpa menduplikasi clip.

---

## 1.1 Kebijakan versi & rilis (28 Des 2026)

- **v0.2.10 adalah rilis terakhir lini v0.2** (macOS & Windows installer).
- Selama pengembangan **v0.3.0 Timeline**, versi project **tetap `0.2.10`**: tidak ada bump
  versi, tidak ada tag/rilis baru, dan tidak ada paket Windows baru selain
  `Rona-v0.2.10-win64-setup.exe`.
- Semua pekerjaan Timeline dilakukan di `main`/`macos` di atas versi `0.2.10` dan tetap
  menjaga **`kTimelineFeatureEnabled = false`** sampai fungsi Timeline benar-benar berfungsi
  sesuai mindset & workflow, lolos uji, dan disetujui bersama.
- **v0.3.0 baru dirilis setelah** panel/workflow Timeline lengkap: M1 model, M2
  `SongClock`/`TimelinePlayer` terhubung ke AudioEngine + renderer, M3 panel Timeline
  (seek/zoom/add/drag), M4 edit commands + undo/save, serta playback song end-to-end.
- Tim Windows: jangan mengubah metadata versi atau membuat release sendiri sebelum
  koordinasi; selesaikan dulu upload installer `v0.2.10`.

## 2. Peta rilis

| Rilis | Tema | Isi pokok | Bukan isi rilis |
|---|---|---|---|
| **v0.1.0** *(sekarang)* | Pondasi | Clip grid, Live/Studio, clip panel, efek, Node Editor (source/efek/3D awal), audio/MIDI, proyek `.rona` | Timeline |
| **v0.2.0** | Penyempurnaan + 3D | Perbaikan UX/stabilitas, engine 3D + node glTF/GLB PBR/animasi, Node Editor Container Node (sudah masuk), penyelesaian utang P1 + gate G1-G7 (lihat daftar task) | Timeline, recording, automation lane |
| **v0.3.0** | **Timeline / Arrange** | Panel Timeline berdampingan dengan Session; drag clip Session → Timeline; edit sequence; playback song; save/undo — lihat §4 | Recording, automation lane, tempo map, export (→ v0.4+) |

**Aturan antar-rilis:** v0.2.0 tidak boleh menambah asumsi baru yang mengunci model
clip ke grid (mis. menyimpan referensi clip hanya sebagai indeks kolom) atau
menambah jalur launch baru di UI. Fitur 3D dan polish di v0.2.0 harus tetap berada di
dalam batas `framework-boundaries` (core headless tanpa Qt/OBS).

---

## 3. Prinsip desain

1. **Clip Session adalah sumber; Timeline adalah penempatan.**
   Edit clip di Session otomatis berlaku ke semua penempatannya. Tidak ada salinan
   definisi clip di Timeline; bila perlu variasi, buat clip turunan ("Make unique").
2. **Panel, bukan mode.**
   Timeline adalah dock/tab panel. Grid Session tetap terlihat dan dapat dipakai.
3. **Satu master clock, satu mesin playback.**
   Timeline hanya *penjadwal* (fungsi murni + antrean boundary), bukan mesin kedua.
   Audio dan video tetap memakai `TransportClock`, `ClipRuntime`, dan `AudioEngine`
   yang sama dengan Session.
4. **`clipId` = identitas sumber, `placementId` = identitas instance.**
   Cache renderer, voice audio, dan runtime layer memakai `placementId` agar satu
   clip bisa dipakai di beberapa tempat — termasuk tumpang tindih.
5. **Beat adalah waktu kanonik, disimpan sebagai integer ticks.** Posisi dan panjang placement disimpan dalam `int64` ticks dengan `PPQ = 1920` (1 beat = 1 quarter note = 1920 ticks); dikonversi ke `double` beat hanya di boundary scheduler/UI. Detik hanyalah tampilan turunan dari BPM; perubahan BPM menggeser semuanya secara musikal.
   Posisi dan panjang placement disimpan dalam beat (`double`); detik hanyalah
   tampilan turunan dari BPM. Perubahan BPM menggeser semuanya secara musikal.
6. **Satu layer = satu track audio-visual.**
   Tidak ada pemisahan track V dan A ala Premiere. Karakter DAW melekat pada perilaku
   clip (loop, warp, fade, MIDI, automation) dan header track (mixer, bus, routing).
7. **Non-destruktif dan dapat di-undo.**
   Semua edit Timeline masuk undo stack yang sama dengan edit Session, ikut autosave
   dan riwayat versi, dan `.rona` tetap satu file.
8. **Batasi cakupan.**
   Tiru Premiere dan DAW hanya pada perilaku yang dibutuhkan RONA; setiap fitur baru
   harus lolos pertanyaan: *apakah ini memperkuat session→timeline, atau membuat
   proyek kedua?*
9. **Familiar untuk creator, khas RONA.**
   Creator yang pernah memakai editor video (Premiere/CapCut/DaVinci/FilmCraft)
   harus langsung mengenali tampilan & perilaku Timeline (ruler, playhead, baris
   track, blok clip, razor, snap, Space, Ctrl/Cmd+Z), sementara pembedanya jelas dan
   terlihat: Session + Timeline hidup bersama, ruler beat-first, satu layer = satu
   track AV, klip visual-first. Arah lengkap: [timeline-ux-vision.md](timeline-ux-vision.md).

---

## 4. Ruang lingkup v0.3

### 4.1 Masuk (target v0.3.0)

- **Panel Timeline** (dock) berdampingan dengan Session: ruler bar/beat + detik,
  baris = layer, playhead, loop region, zoom/scroll, follow playhead.
- **Drag & drop** sel Session (non-kosong) ke baris Timeline pada beat tertentu;
  alternatif menu: *Add to timeline at playhead*, *Add scene/column to timeline*.
- **Render clip di Timeline** sesuai isi: filmstrip video, waveform audio, blok note
  MIDI, dengan badge loop dan indikator sumber.
- **Editing inti:** select/multi-select, move, trim head/tail, loop-extend, split
  (razor) di playhead, duplicate, delete (tanpa ripple), nudge keyboard.
- **Snap** ke beat/bar, tepi placement lain, playhead, dan marker; tombol magnet.
- **Marker & section** (memakai nama `Column`/scene bila ada).
- **Playback song:** play/stop/seek/scrub dari Timeline, loop region, audio–video
  sinkron di boundary, transisi mengikuti pengaturan layer/clip yang sudah ada.
- **Aturan Session ↔ Timeline** yang deterministik (lihat §6.3).
- **Persistence:** `Timeline` + pool clip tersimpan additif di `visuals/composition.json`
  (manifest `formatVersion: 3`, `minReader: 3` bila timeline/pool dipakai); proyek `.rona`
  lama tanpa timeline tetap terbuka; undo/redo, autosave, recovery.
- **Kontrol live tetap jalan:** klik clip Session saat Timeline berjalan
  menggantikan layer itu (aturan override), Studio/Take tidak berubah.

### 4.2 Ditunda (v0.4+)

- Recording audio/MIDI ke Timeline, capture/print performa Session ke Timeline
  (boleh jadi stretch v0.3 bila waktu cukup).
- Automation lane (fade, gain, parameter) — otomatisasi parameter sebagai sumber
  modulasi berbasis playhead song.
- Tempo map / time signature change; export/bounce audio-video.
- Ripple/roll/slip/slide lanjutan, nesting, multicam, multi-timeline per deck.
- Integrasi timeline dengan Node Editor selain sebagai clip biasa.

### 4.3 Di luar cakupan tanpa batas waktu

Semua yang membuat Timeline menjadi produk terpisah: DAW rekaman penuh, NLE
profesional, scoring, kolaborasi online.

---

## 5. Model data

### 5.1 Clip pool dan Placement

Perlu diputuskan di M0/M1: definisi `Clip` dipindah dari sel grid ke **pool
composition-level** (`Composition.clips`, map `id → Clip`). Sel Session
(`Layer::clips`, `Deck::clips`) dan `Placement` hanya menyimpan referensi `clipId`.
Selama masa transisi, pool dapat dibentuk dari data lama saat load (id sudah unik
se-composition).

```text
Composition
??? clips:        pool Clip (sumber kebenaran definisi clip)              [baru]
??? layers[]      -> id: uint64 stabil + clips[col] = clipId + metadata   [diubah]
??? decks[]       -> clips[row][col] = clipId                             [diubah]
??? timeline:     Timeline                                                [baru]

Timeline
??? version:      1
??? ppq:          1920 (ticks per quarter note; 1 beat = 1920 ticks)
??? loop:         { enabled, startTick, endTick }
??? markers:      [ { id, tick, name, color } ]
??? placements:   [ Placement ]

Placement (satu-satunya identitas instance runtime)
??? id            uint64 unik (dari next_id composition)
??? clipId        referensi ke pool
??? layerId       uint64 referensi stabil ke Layer::id
??? startTick     int64 >= 0
??? lengthTicks   int64 > 0
??? offsetTick    int64 >= 0 - titik mulai di dalam clip (trim head)
??? loop          bool - perpanjang dengan loop bila melewati sumber
??? label         opsional, teks di blok
??? (fase lanjut) gain/fade/overrides - minimal dulu, lihat 12
```

**Invarian dan aturan v0.3:**

- `placementId` unik & stabil; `clipId` harus ada di pool selama dirujuk; `layerId` harus
  ada di `Composition.layers` selama dirujuk.
- **Layer identity:** layer mendapat `id: uint64` stabil (di-repair dari `next_id` bila
  hilang). Reorder/insert/delete layer tidak mengubah `layerId`; placement yatim ditolak
  atau dibersihkan saat validasi dengan log yang jelas.
- **Overlap:** dua placement pada `layerId` yang sama **tidak boleh overlap** di v0.3.
  Operasi move/trim/duplicate/loop-extend yang menimbulkan overlap ditolak sebelum commit
  (validated edit); split hanya boleh memecah satu placement di titik di dalamnya.
- **Durasi/akhir song:** panjang timeline = `max(startTick + lengthTicks)`; playhead
  berhenti di akhir timeline (atau mengulang loop region bila aktif).
- **Tempo:** BPM tidak mengubah `startTick`/`lengthTicks` (koordinat musikal tetap);
  pemetaan ke durasi media memakai aturan beat-linear saat placement dibuat. Opsi
  lock-seconds untuk media non-sync ditunda ke v0.4.
- Validasi dan repair id mengikuti pola yang sudah ada di `model.cpp`; pool, timeline,
  layerId, dan placement saling direpair dalam satu pass.

### 5.2 Kompatibilitas format

- **Proyek lama (tanpa `timeline`/`clips` pool):** tetap ditulis dengan
  `manifest.json` `formatVersion: 2`, `minReader: 2`; loader v0.3 membentuk pool dari
  data grid lama tanpa mengubah tampilan/perilaku Session.
- **Proyek yang memakai `timeline` atau pool:** ditulis dengan `formatVersion: 3`,
  `minReader: 3`. Loader RONA v0.3 menerima format 2 dan 3; format lebih baru yang belum
  dikenal harus ditolak/diperingatkan tanpa menimpa file (dan sebaiknya membuat backup).
- **Build lama (<= v0.2) tidak memahami `timeline`/`clips` pool.** Build lama yang membuka
  project v3 lalu menyimpan akan **membuang** Timeline dan clip yang hanya ada di pool;
  karena itu forward-write compatibility oleh build lama **tidak dijanjikan**. Gunakan
  build v0.3+ untuk project bertimeline; jangan mengklaim build lama bisa mempertahankan
  data yang tidak dikenalnya (serializer sekarang hanya menulis field yang dikenal).
- Sertakan tes: roundtrip JSON format 2 dan 3, load proyek lama, load proyek bertimeline,
  repair `clipId`/`layerId`/`placementId`, undo/redo, autosave/recovery, dan save/load
  `.rona` penuh. Tes "build lama" hanya bisa berupa fixture format 2 yang dipastikan tetap
  utuh setelah roundtrip build baru, bukan jaminan build lama menyimpan format 3.

### 5.3 Perubahan runtime

| Sekarang (v0.1) | v0.3 |
|---|---|
| `LayerRuntime.active` = indeks kolom | instance aktif per layer: `placementId` + `clipId` + posisi lokal |
| `activeClipFor()` cari clip lewat kolom/deck | resolusi lewat pool untuk clip & placement |
| cache renderer & `AudioClipSpec.voiceId` per `clipId` | kunci instance `placementId` (cache media tetap boleh per `clipId`/aset) |
| `Layer::clips[col]` tertanam `Clip` | pool `Clip` + referensi |

---

## 6. Arsitektur waktu & playback

### 6.1 Song clock & scheduler

- **Satu master clock** (beat sample-accurate di audio thread seperti sekarang).
  Timeline menambah **posisi song**: playhead linear yang membawa `songBeat`
  (bisa dimulai/dihentikan/di-seek, dengan loop region).
- **Scheduler headless** (`rona-core`, tanpa Qt/OBS): satu-satunya otoritas waktu untuk
  boundary audio; menerima daftar placement yang sudah dievaluasi dan menghasilkan event
  `START(placement, offset)` / `STOP(placement)` pada beat boundary. `SessionController`
  memiliki niat/antrean perintah pengguna dan mengirimkannya ke scheduler; UI hanya
  mengamati event. Event dieksekusi di engine pada block audio (sample-accurate) -
  **bukan** di `MainWindow::tick()` (timer UI 33 ms). Fallback tanpa audio engine memakai
  scheduler yang sama dalam mode wall-clock.
- **Snapshot murni** untuk seek/scrub: `timelineSnapshot(songTick)` -> per layer placement
  aktif + posisi lokal dalam ticks/beat; dipakai juga oleh scrub UI dan test.
- Setelah placement aktif, pemutaran di dalamnya tetap memakai `TransportClock`
  + `ClipRuntime`/jalur media yang sudah ada.

### 6.2 Aturan boundary

- Boundary dievaluasi pada resolusi block audio; ticks dikonversi ke double beat di boundary scheduler.
- `START` di tengah clip (karena seek/loop) memakai `offsetTick` dari snapshot.
- `STOP` pada `startTick + lengthTicks`; perilaku clip setelah habis mengikuti
  `play_mode` clip, kecuali di-override placement (`loop`).
- Perpindahan state Studio/Program tetap memakai mekanisme yang ada.

### 6.3 Session ↔ Timeline (satu clock, dua sumber perintah)

- Saat Timeline diputar, placement menjadi perintah terjadwal.
- **Override manual:** launch clip dari Session menggantikan isi layer itu sampai
  boundary placement berikutnya pada layer tersebut, atau sampai pengguna menekan
  *Return to Timeline* untuk layer itu. Override harus terlihat di UI (header layer
  / badge pada placement).
- **Stop timeline** menghentikan seluruh layer yang sedang diputar oleh timeline
  (manual override dihentikan juga, atau mengikuti aturan yang ditulis di dokumen
  desain — diputuskan di M0).
- **Deck:** untuk v0.3 timeline adalah milik composition (satu timeline). Switching
  deck tidak menghentikan/mengubah playback timeline; placement merujuk clip
  berdasarkan `clipId` lintas deck.
- **Tanpa audio engine:** bila `AudioEngine` tidak berjalan, clock jatuh ke
  wall-clock seperti perilaku sekarang; playback timeline tetap berfungsi untuk
  visual (dengan catatan sinkronisasi audio tidak dijamin).

---

## 7. UI / UX panel Timeline

> **Arah UX lengkap:** [timeline-ux-vision.md](timeline-ux-vision.md) — prinsip
> *Familiar by default, RONA by design*: anatomi panel, perilaku & shortcut,
> enam pembeda RONA, bahasa visual, workspace (Live/Arrange/Design), batas cakupan,
> dan kriteria keberhasilan UX.

**Anatomi (dock, mis. tab di area bawah bersama Clip panel):**

- **Ruler** di atas: bar/beat utama + detik sekunder, marker, loop brace,
  playhead.
- **Baris = layer**, urutan sama dengan grid Session. Header baris memakai kontrol
  layer yang ada (nama, M/A, solo/bypass, volume) atau tombol untuk mengembangkannya.
- **Blok clip**: filmstrip (video), waveform (audio), blok note (MIDI), label nama,
  badge loop; highlight bila clip sumbernya sedang dipilih/diputar di Session.
- **Playhead song** + kontrol zoom (Ctrl+wheel), scroll horizontal, zoom-to-fit,
  follow playhead.
- **Status kosong:** ajakan "Drag clip dari Session ke sini".

**Alur drag Session → Timeline:**

1. Tekan sel Session non-kosong → drag mengangkat clip (ghost + nama).
2. Hover baris Timeline → sorot baris target; garis snap ke beat/tepi placement/
   playhead.
3. Lepas -> satu `Placement` baru (`layerId` = layer baris drop, `startTick` = hasil snap,
   `lengthTicks` = panjang natural clip, `loop = false`).
4. Semua jalur (drag, menu *Add to timeline at playhead*, *Add scene to timeline*)
   memakai satu undo command yang sama.

**Operasi edit:**

| Operasi | Pemicu | Catatan |
|---|---|---|
| Move | drag blok | snap; boleh pindah baris (ganti `layer`) |
| Trim head/tail | tarik ujung | mengubah `startTick`/`offsetTick`/`lengthTicks` |
| Loop-extend | tarik ujung kanan melewati panjang sumber | hanya bila sumber loop-able |
| Split (razor) | tool `C` atau `Ctrl/Cmd+K` di playhead | dua placement, `clipId` sama, offset berbeda |
| Duplicate | `Alt`-drag / `Ctrl/Cmd+D` | placement baru, id baru |
| Delete | `Del`/`Backspace` | tanpa ripple; clip sumber tetap |
| Nudge | panah (`Shift` ×10) | snap-aware |
| Make unique | menu klik kanan | turunkan clip sumber baru bila perlu variasi |

**Shortcut kandidat:** `Space` play/stop (konteks transport yang sama), `L` loop
region, `S` snap, `Home`/`End`, `+`/`-` zoom, `F` zoom-to-fit.

**Bahasa UI:** istilah teknis yang sudah dikenal di RONA (Timeline, Clip, Loop, Snap, Razor, Marker, Take) tetap Inggris seperti panel lain; kalimat bantuan, tooltip, empty state, dan dialog baru memakai Bahasa Indonesia. Tidak memaksa migrasi label panel lama di v0.3.

---

## 8. Milestone menuju v0.3.0

| M | Nama | Isi | Kriteria lulus |
|---|---|---|---|
| **M0** | Keputusan & desain | `docs/arrangement-mode.md` final: clip pool vs embedded, `clipId`/`placementId`/`layerId`, ticks 1920 PPQ, aturan overlap/override/deck x timeline/tempo/semantik edit, format v3 & kebijakan bahasa/shortcut | Dokumen disetujui; semua keputusan default di 12 dikonfirmasi/direvisi |
| **M1** | Model & data | Struct `Layer::id`, `Timeline`/`Placement` (ticks), pool, serialisasi format 2/3, repair/validasi `clipId`/`layerId`/`placementId`, `timelineSnapshot()` murni | Unit test Catch2: roundtrip JSON f2/f3, load proyek lama, repair id/layer, overlap guard, snapshot; `framework-boundaries` tetap lulus |
| **M2** | Playback | Song clock (ticks -> beat), scheduler boundary sample-accurate (gate G2), seek/scrub/loop, integrasi `AudioEngine` + renderer, aturan override | Benchmark boundary jitter <= 1 blok audio; 0 xrun; beda A/V start <= 1 frame; smoke playback lulus di CI |
| **M3** | Panel read-only + drag | Dock Timeline: ruler, baris, blok clip, playhead, zoom; drag Session→Timeline; *Add at playhead*; save/load | Proyek bisa disusun lewat drag, disimpan, dibuka ulang, diputar dari Timeline |
| **M4** | Editing | Move, trim, loop-extend, split, duplicate, delete, nudge, snap, multi-select, marker/loop region; undo/redo; command registry internal untuk aksi Timeline (UI + MCP) | Unit test tiap operasi; undo satu langkah; tidak ada placement yatim/overlap |
| **M5** | Polish & rilis | Shortcut, empty states, waveform/filmstrip cache, performa, dokumentasi pengguna, release notes, paket rilis; command registry UI + MCP diuji | Kriteria penerimaan 10 terpenuhi; command registry terdokumentasi |

**Prasyarat (lihat §9)** harus selesai sebelum M1/M2 — dikerjakan di v0.1.x patch
dan v0.2.0.

---

## 9. Fondasi yang harus selesai sebelum v0.3 (gate)

Kondisi awal per 25 Des 2026 (snapshot historis): branch `macos` 153 commit di depan
`main`; CI hanya Windows/Qt 6.8.3/`RONA_WITH_OBS=OFF`; launch dieksekusi di UI `tick()` 33 ms;
clip tertanam di sel grid & runtime memakai `clipId`/indeks kolom; 139 test case / 6.918
assertion lulus; `main_window.cpp` 22.196 baris.

> **Status per `7d4e61e` (25 Des 2026):** `main` dan `macos` sudah sama-sama di `7d4e61e`
> (G1.1 secara isi; branch `macos` tinggal dibekukan/dihapus). Build/paket macOS memakai Qt
> 6.11.1; Windows lokal dan `.github/workflows/ci.yml` masih Qt 6.8.3 + `RONA_WITH_OBS=OFF`.
> Workflow macOS ada di `scripts/ci-macos-workflow.yml` (belum disalin ke
> `.github/workflows/`); trigger `pull_request` sudah ada di CI Windows. `rona-tests` 141
> kasus / 6.935 assertion lulus; `main_window.cpp` 21.215 baris; `node_editor_window.cpp`
> 8.877 baris; Container Node sudah masuk. G2-G7 belum dikerjakan.

> Daftar task per gate (checklist v0.2.0): [roadmap-v0.2-tasks.md](roadmap-v0.2-tasks.md).

| Gate | Pekerjaan | Kapan | Bukti selesai |
|---|---|---|---|
| **G1** | Konsolidasi `main`/`macos`; CI menguji OBS-ON + macOS + Release; Qt 6.11.1 seragam di Windows & macOS | v0.1.x | `main...macos = 0 0`; CI hijau |
| **G2** | `SongScheduler`/scheduler boundary headless + pindahkan eksekusi launch/stop dari `MainWindow::tick()` ke engine; ukur jitter | v0.2.0 (boleh dimulai di v0.1.x) | Test + benchmark; jitter ≤ 1 blok |
| **G3** | Clip pool/registry + `Layer::id` stabil + `placementId` sebagai kunci runtime (cache, voice, layer runtime) + proteksi hapus/overlap | v0.2.0 | Migrasi `.rona` lama lulus; format v2/v3; unit test |
| **G4** | Ekstrak `SessionController`/transport dari `MainWindow` (21.215 baris) jadi unit yang bisa diuji | v0.2.0 | Unit test controller; `tick()` tinggal wiring |
| **G5** | Matriks regression `audio idle fast-path` & edge transport (idle→start terjadwal, stop→idle, pause/resume, boundary) | v0.2.0 | Test lulus; bug `f6dfa05` tercakup |
| **G6** | Perbaiki efek layer/crossfade (saat ini efek layer ditempel per clip aktif) & putuskan nasib `LayerGroup::effects` | v0.2.0 | Test render/efek; perilaku terdokumentasi |
| **G7** | Smoke/integration test playback multi-layer melewati boundary + masuk CI | v0.2.0 | LOLOS di CI Windows + macOS |

Bila salah satu gate belum selesai saat v0.2.0 dirilis, M1 hanya boleh menyentuh
model murni (tanpa runtime), dan M2 ditahan sampai gate terkait selesai.

---

## 10. Kriteria sukses v0.3.0

1. **Fungsional:** pengguna dapat menyusun proyek ±2 menit dari clip Session (audio
   + video) lewat drag ke Timeline, memutar, mengedit (move/trim/loop/split), lalu
   menyimpan dan membuka ulang tanpa kehilangan data.
2. **Sinkron:** boundary launch dalam 1 blok audio; audio dan video mulai bersamaan
   dalam 1 frame; 0 xrun pada beban uji.
3. **Koeksistensi:** selama Timeline berjalan, klik clip Session meng-override layer
   sesuai aturan; Stop/Play konsisten; Studio/Take tetap bekerja.
4. **Kompatibilitas:** semua proyek `.rona` v0.1/v0.2 terbuka; save/load roundtrip
   identik; autosave/recovery mencakup timeline.
5. **Kualitas:** tidak ada regresi pada suite yang ada; smoke playback di CI;
   `framework-boundaries` lulus; dokumentasi pengguna (`docs/user-guide.md`,
   `docs/arrangement-mode.md`) diperbarui.
6. **Performa dasar:** timeline dengan ≥ 100 placement dan 8 layer tetap responsif
   di mesin referensi; tidak menurunkan fps playback Session.

---

## 11. Risiko & mitigasi

| Risiko | Dampak | Mitigasi |
|---|---|---|
| Scheduler masih bergantung UI tick | Jitter boundary, audio/video tidak sinkron | Gate G2 sebelum M2; benchmark |
| Clip tertanam / cache per `clipId`; layer tanpa ID stabil | Placement yatim, dua instance berebut decoder, placement pindah baris saat layer di-reorder | G3/M1: pool + `placementId` + `Layer::id`/`layerId`; overlap guard |
| `MainWindow` membengkak | Bug undo/sinkron, sulit diuji | G4: ekstrak controller; UI timeline file terpisah |
| Scope creep ala Premiere | v0.3 molor | §4.2 non-goals; tiap fitur harus lolos prinsip §3.8 |
| BPM berubah menggeser segalanya | Video non-beat terasa "melompat" | Beat kanonik ticks 1920 PPQ; aturan tempo linear di M0; opsi lock-seconds ditunda |
| Build lama membuka project v3 | Timeline/pool hilang saat save oleh build <= v0.2 | `formatVersion`/`minReader` 3 untuk project bertimeline/pool; loader baru menolak format tak dikenal tanpa menimpa; dokumentasikan keterbatasan forward-write |
| Performa node CPU / CEF | Timeline menambah beban | Guard budget; jalur GPU & cap CEF sudah masuk rencana v0.2 |
| Dua proses besar berjalan (v0.2 3D & fondasi v0.3) | Fokus pecah | Gate G1–G7 dijadwalkan di v0.2; tidak ada fitur timeline di v0.2 |

---

## 12. Keputusan M0 (default yang direkomendasikan)

Semua butir di bawah adalah **default yang dipakai kecuali diubah eksplisit di
`docs/arrangement-mode.md`** pada M0; tidak ada lagi pertanyaan terbuka tanpa pemilik.

1. **Clip pool:** pindah penuh ke `Composition.clips`; loader membentuk pool dari proyek
   lama; pool/timeline memakai format v3 (`minReader: 3`).
2. **Timeline & deck:** satu `Timeline` per composition lintas deck; switching deck tidak
   menghentikan timeline; placement merujuk `clipId` lintas deck.
3. **Override manual:** launch Session menggantikan layer itu sampai boundary placement
   berikutnya di layer tersebut atau pengguna menekan **Return to Timeline**. **Stop
   timeline** menghentikan semua layer yang sedang dikendalikan timeline (termasuk override
   pada layer itu) dan membersihkan status override; clip manual di layer lain tidak diubah.
4. **Referensi lintas layer/deck:** boleh; `Placement.layerId` menentukan baris tampil,
   bukan layer asal clip di Session.
5. **Tarik ujung kanan:** trim sampai sumber habis, lalu loop-extend bila placement
   `loop = true`/clip loop-able; bila `loop = false`, ujung berhenti di panjang sumber.
6. **Sumber diubah di Session:** placement tetap memakai clip lama di pool; mengganti
   sumber dilakukan eksplisit lewat **Replace source**; menghapus clip yang masih
   direferensikan ditolak atau minta konfirmasi.
7. **Marker/section:** marker bebas disimpan di Timeline; column/scene hanya menjadi section
   bila pengguna memakai aksi **Add scene to timeline**, tidak otomatis sinkron dua arah.
8. **Export/capture:** ditunda penuh ke v0.4+; bukan stretch v0.3.
9. **Waktu:** `int64 ticks` dengan `PPQ = 1920`; `double beat = tick / 1920.0` hanya di
   scheduler/UI. Tidak ada `double` tick di JSON Timeline.
10. **Overlap:** dilarang pada `layerId` yang sama di v0.3 (validated edit).
11. **Shortcut split/razor:** tool `C` atau `Ctrl/Cmd+K`; `Ctrl/Cmd+E` dibuang.
12. **Bahasa:** istilah teknis baku Inggris (Timeline/Clip/Loop/Snap/Razor/Marker/Take);
    kalimat bantuan/tooltip/empty state/dialog baru Bahasa Indonesia.
13. **Scheduler:** engine scheduler adalah satu-satunya eksekutor boundary; controller
    memiliki niat/antrean perintah; UI hanya mengamati. G2.4 dikerjakan setelah G4.3.

## 13. Backlog setelah v0.3 (v0.4+)

- Automation lane (parameter, gain, fade) sebagai sumber modulasi playhead song;
  fade in/out per placement.
- Recording audio/MIDI ke timeline; count-in; loop recording.
- Capture/print performa Session ke Timeline (dan sebaliknya: *Copy section to
  Session*).
- Tempo map & time signature; export/bounce audio-video; export stems.
- Ripple/roll/slip/slide, nesting, multiple timeline per deck.
- Timeline untuk clip Node Editor tingkat lanjut; integrasi 3D/scene.

---

## Lampiran — Rujukan kode & dokumen

- `docs/roadmap.md`, `docs/framework-architecture.md`, `docs/audio-video-architecture.md`,
  `docs/performance.md`, `docs/macos-port.md`, `docs/macos-bug-report-2026-12-25.md`
- `docs/timeline-framework-research.md` — riset framework & referensi untuk Timeline
  (FrameTrellis, LMMS, Kdenlive, Shotcut, OpenTimelineIO, MLT, Tracktion, FilmCraft, dll)
- `docs/timeline-ux-vision.md` — arah UX Timeline: familiar untuk creator, pembeda RONA
- `docs/timeline-workflow-research.md` — riset & rencana workflow Timeline editor
  (clip control, transport focus/override, layer lock clip, seek tanpa retrigger,
  multi-timeline page/tab) beserta mitigasi dan tahapan implementasi
- `docs/timeline-handoff.md` — handoff lanjutan di Mac: status commit, checklist uji
  macOS, dan langkah berikutnya (ClipLane/PlacementRuntimeService, CommandRegistry,
  multi-timeline page)
- `src/rona/domain/model.h` (`Composition`, `Layer`, `Clip`, `Deck`, `Column`)
- `src/syntetika/core/transport_clock.h`, `src/syntetika/media/clip_runtime.h`
- `src/rona/engine/audio_engine.h`, `src/rona/engine/mix_state.h`
- `src/rona/ui/main_window.cpp` (`tick()`, `syncAudioEngine()`)
- `src/rona/project/project.cpp` (`formatVersion: 2` untuk proyek lama, `3` untuk project bertimeline/pool)
- `tests/core_model_test.cpp`, `tests/clip_graph_test.cpp`,
  `tests/syntetika_media_test.cpp`, `tests/audio_stretch_test.cpp`,
  `tests/engine3d_test.cpp`
- `.github/workflows/ci.yml`

---

## Status M1 — Model & data (27 Des 2026)

- **`src/rona/domain/timeline.{h,cpp}`:** `Placement` (`id`, `clipId`, `layerId`,
  `startTick`, `lengthTicks`, `offsetTick`, `loop`, `label`), `TimelineMarker`,
  `TimelineLoop`, `Timeline` (`version=1`, `ppq=1920`), helper ticks↔beat
  (`timelineTicksToBeat` / `timelineBeatToTicks`), `placementConflicts`,
  `validateTimeline`, `repairTimeline`, `buildClipPool`, `timelineSnapshot(songTick)`.
- **Model additive:** `Composition::clips` (pool `id → Clip`) dan `Composition::timeline`;
  `Layer::id` kini diserialisasi bila non-zero. Proyek lama **tetap format 2** dan JSON
  `visuals/composition.json` tidak berubah (tanpa `clips`/`timeline`); proyek dengan pool
  atau timeline ditulis dengan manifest `formatVersion: 3`, `minReader: 3` dan loader
  menolak format > 3 tanpa menimpa file.
- **Repair/validasi:** `from_json`/`repairTimeline` mengisi `Layer::id`, membentuk pool
  dari grid/deck, memperbaiki id marker/placement, membuang placement yatim (clip/layer
  hilang) dan placement yang overlap pada layer sama, serta membetulkan loop/tick.
  `validateTimeline` memeriksa ppq/versi, id unik, referensi pool/layer, tick, dan overlap.
- **Snapshot murni:** `timelineSnapshot(comp, songTick)` mengembalikan placement aktif
  (`startTick <= tick < endTick`, end exclusive) dengan `layerIndex`, `localTick`, dan
  `clipTick = offsetTick + localTick`, terurut baris/tick.
- **UndoSnapshot:** metadata layer `id`, `timeline`, dan pool ikut tersimpan/dipulihkan.
- **Test:** 5 test case M1 ditambahkan (ticks/JSON, validasi overlap/orphan/ticks, repair,
  snapshot, project v2→v3 roundtrip + tolak format 4 + undo) — total **8447 assertions /
  185 test cases**, `ctest` 2/2, `framework-boundaries` lulus.
- **Catatan transisi:** Session masih menyimpan clip tertanam di grid/deck (format v2);
  pemindahan referensi penuh ke pool dan runtime playback Timeline adalah M2/M3.

---

## 10. Status implementasi v0.2.1 (28 Des 2026)

- **M1** ✅ selesai (`3dd876f`, `2dbd6b3`): model Timeline/Placement ticks PPQ 1920, pool,
  format v3, repair/validasi/snapshot, ClipIndex refs, unit test.
- **M2 (core)** 🟡 sebagian: `src/rona/domain/timeline_playback.{h,cpp}` menambah
  `SongClock` (ticks↔beat/detik, sample-accurate `advanceFrames`, seek, tempo, loop wrap)
  dan `TimelinePlayer` (event Started/Stopped/Looped deterministik, snapshot aktif,
  override layer Session) + `firstBoundaryOffsetFrames` untuk penjadwalan boundary
  sample-accurate. Test: 3 test case baru (`SongClock`, boundary events, loop/override).
  **Belum**: wiring langsung ke callback audio `AudioEngine` + render/override runtime penuh
  (masih pure core + UI panel; integrasi live berikutnya).
- **M3 (panel)** 🟡 read-only + add/drop: `src/rona/ui/timeline_panel.{h,cpp}` dock
  **Timeline** (View > Panels > Timeline): ruler + bar/beat, baris layer, blok placement,
  playhead mengikuti transport beat, klik ruler = seek (resync `AudioEngine::resyncTransport`),
  zoom wheel/tombol/Fit, **Add at Playhead**, double-click baris = add, drag clip dari grid
  Session → baris Timeline (memakai MIME `kClipMimeType`, resolve overlap, pool clip,
  `repairTimeline`). **Belum**: edit move/trim/split/undo timeline (M4), playback timeline
  otomatis menggantikan Session tanpa input manual, cooking integration penuh.
- **G4.3/G4.5** 🟡 bridge SessionController di `tick()` sudah ada; pemindahan total logika
  `tick()` dan pemecahan `main_window.cpp` (±25k baris) belum dilakukan.
- **P1/P2 lain**: demo `.rona` dibuat ulang (packed, `tools/demo_project.cpp` autoPack),
  fixture `tests/fixtures/smoke-playback.rona` dikembalikan, `scripts/ci-local-macos.sh`
  menggantikan CI lokal (7 gate lulus), benchmark v0.2.1 PASS (page 0 layer 0: 54.4 fps,
  p95 frame 17.32 ms), rilis **v0.2.1** disiapkan, catatan Windows
  `docs/windows-parity-v0.2.1.md`.

## 11. M4 core edit commands (28 Des 2026, `main`)

Ditambahkan di `src/rona/domain/timeline.{h,cpp}` (murni model, tanpa Qt/OBS; UI edit tetap
di belakang `kTimelineFeatureEnabled=false` sesuai warning di atas):

- `timelineSnapTick(tick, step)` — snap ke kelipatan terdekat.
- `timelineMovePlacement` — pindah layer/start tick (snap), tolak tick negatif & overlap.
- `timelineTrimPlacementStart` / `timelineTrimPlacementEnd` — trim head (offset & length
  menyesuaikan delta, tolak offset < 0/length <= 0/overlap) dan tail.
- `timelineLoopExtendPlacement` — extend tail hanya bila sumber loop-able; set `loop=true`.
- `timelineSplitPlacement` — split di tick di dalam placement; half kanan id baru, offset
  maju sebesar panjang kiri.
- `timelineDuplicatePlacement` — duplikat di start/layer lain dengan id baru, tolak overlap.
- `timelineDeletePlacement` — hapus placement tanpa ripple (clip pool tetap).
- `timelineNudgePlacement` — geser delta lalu snap (snap-aware).
- Semua hasil memakai `TimelineEditResult { ok, error, placementId, newPlacementId }` dan
  menjaga placements tersortir (start, layer, id). Test regresi di `tests/foundation_test.cpp`
  (`Timeline M4 edit commands...`); total suite **9040 assertions / 209 test cases**.
- **Belum**: command registry UI/MCP, undo grouping UI Timeline, dan pengaktifan panel
  Timeline (tetap menunggu diskusi/evaluasi).

## 12. M2 runtime milestone 1 — TimelinePlayback & pool runtime (28 Des 2026, `main`)

Lanjutan M2 di atas versi `0.2.10` (tanpa bump versi/tag/rilis; UI Timeline tetap
`kTimelineFeatureEnabled=false`):

- **Aturan Session ↔ Timeline dikunci di `core::TimelinePlayback`**
  (`timeline_playback.{h,cpp}`):
  - `play()` melakukan seed placement aktif di tick saat ini (atau resume dari pause tanpa
    `Started` ganda).
  - `pause()` membekukan song clock; placement aktif tetap.
  - `stop()` menghentikan semua placement Timeline, membersihkan override, mem-pause, dan
    mengembalikan playhead ke loop start (bila loop aktif) atau 0. Override Session manual
    tetap milik Session (tidak dihentikan oleh Timeline stop).
  - `seek()` menghentikan placement lama, memulai set aktif di tick baru, dan membersihkan
    override layer.
  - Loop wrap menghentikan placement aktif di loop end, mengirim `Looped`, lalu seed ulang
    di loop start; tanpa loop, playhead berhenti di `durationTicks()` dan pause.
  - `overrideLayer(layerId)` dari launch Session menahan event Timeline untuk layer itu
    sampai boundary placement berikutnya (atau seek/stop/clear eksplisit).
- **Runtime pool placement**: `LayerRuntime.placement_id` + `activeClipFor()` me-resolve
  clip Timeline dari `Composition::clips` (bisa clip dari deck lain / pool-only), memakai
  `placementInstanceKey(placementId)`. SessionController tidak menganggap layer Timeline
  sebagai clip Session (tidak ada perebutan autopilot/quantise).
- **MainWindow bridge**: tick memajukan `TimelinePlayback` memakai delta master beat,
  menerapkan event `Started`/`Stopped`/`Looped` ke `mix_.layers` (generation/active/instance
  key), menandai override saat Session launch, dan menyediakan `timelinePlay()/stop()/
  seekTick()` untuk UI/MCP berikutnya. Proyek reset/open/undo menghentikan dan
  mengonfigurasi ulang playback.
- **Offset `offsetTick` ke playhead media**: `LayerRuntime.placement_clip_start_tick`
  dihitung dari `offsetTick + (event.tick - placement.startTick)` saat Started/seek;
  `syncAudioEngine` menambahkan `timelineTicksToSeconds()` (beat-linear, mengikuti BPM) ke
  `AudioClipSpec.position` untuk jalur media biasa, ClipGraph lane, cooked sidecar, dan
  warped cache; jalur video non-engine memakai `playStart + offset` saat start seek.
- **Boundary sample-accurate**: `TransportEvent`/`TransportScheduler` kini membawa identitas
  boundary Timeline (`TimelineStart`/`TimelineStop`, `placementId`, `clipId`,
  `placementLayerId`, `tick`) dan dideduplikasi per placement/tick. `publishSchedulerQueueLocked`
  menjadwalkan boundary placement ke scheduler audio callback; `applySessionControllerEventsLocked`
  menerima `DueTransportEvent` (dengan `offsetSamples`) dan menerapkan event Timeline ke
  runtime. Loop wrap dan akhir timeline memakai event `TimelinePlayback` (fallback tick
  berlaku saat AudioEngine tidak berjalan).
- **Loop-extend placement**: `LayerRuntime.placement_loop` menyimpan `Placement.loop`;
  `core::timelineEffectivePlayMode()` memaksa `PlayMode::Loop` selama placement aktif (audio
  engine `clockMode` untuk media biasa/ClipGraph lane dan video transport `enforceUiTransport`
  memakai mode efektif yang sama, termasuk mode manual). Saat Session mengambil alih layer,
  `placement_loop` dibersihkan.
- **Scrub UI + transport Timeline**: `TimelinePlayback::beginScrub()/scrubTo()/endScrub()`
  menahan song clock selama drag, memindahkan active placement set sesuai `snapshot()` di
  tiap tick (Stopped/Started events membawa offset lokal), dan mengembalikan status playing
  sebelum scrub saat release. Panel Timeline (`timeline_panel.{h,cpp}`) sekarang mengubah
  drag ruler menjadi scrub (press/move/release -> `onScrubBegin/onScrub/onScrubEnd`), punya
  tombol Play/Stop (`onToggleTransport`) dan `Space` saat panel fokus; `MainWindow` menjembatani
  `timelineScrubBegin()/timelineScrubTick()/timelineScrubEnd()` (resync master clock/audio,
  apply events, refresh panel) dan `refreshTimelinePanel()` menyinkronkan status playing.
  Semua UI tetap di belakang `kTimelineFeatureEnabled=false`.
- **Test**: `TimelinePlayback transport...`, `TransportScheduler carries Timeline boundary...`,
  dan `LayerRuntime resolves Timeline placement clips...` di `tests/foundation_test.cpp`;
  suite **9188 assertions / 216 test cases**, `ctest` 2/2, smoke release lulus.
- **Belum untuk M2 penuh**: sinkronisasi audio-block start untuk voice (event boundary sudah
  sample-accurate; scene audio tetap di-publish per tick UI).

## 14. M3/M4 editing Timeline + jalur uji lokal (28 Des 2026)

- **Panel editing (`src/rona/ui/timeline_panel.{h,cpp}`):** ruler dual (bar + detik dari
  BPM project), blok placement dengan badge `LOOP`, marker, loop region + brace yang bisa
  di-drag, dan seleksi multi (`Ctrl/Cmd`+klik). Gestur edit:
  - drag badan blok = move (snap beat, boleh lintas baris layer; multi-select bergerak
    bersama secara atomik lewat `core::timelineApplyPlacementEdits()`);
  - tarik tepi kiri/kanan = trim head/tail; extend melewati end = loop-extend (`loop=true`);
  - `C` razor lalu klik blok = split di titik klik; `Ctrl/Cmd+K` = split placement terpilih
    di playhead; `Ctrl/Cmd+D` = duplicate (auto geser ke slot bebas berikutnya);
  - `Del`/`Backspace` = delete tanpa ripple; panah kiri/kanan = nudge 1 beat (`Shift` ×10);
  - `S` snap on/off, `M` marker di playhead, `L` toggle loop region (1 bar dari playhead),
    `F` fit, `+`/`-` zoom, `Home`/`End`, `Esc`.
- **MainWindow:** `onTimelineEdit()` menerapkan `TimelineEditRequest` ke `comp_.timeline`
  lewat perintah edit murni M4, menghentikan transport Timeline saat edit struktural agar
  tidak ada layer yatim, menggabungkan satu gestur jadi satu `commitUndo(true)`, refresh
  panel/grid, dan `restoreUndoState()` kini me-refresh panel Timeline. Perubahan loop/marker
  tidak me-reset playback (sync config hanya `configure` ulang saat placements/versi/ppq/
  layer berubah).
- **Verifikasi:** `rona-tests` **9198 assertions / 217 test cases** (termasuk batch edit
  atomik), `ctest` 2/2, release smoke + theme smoke + update smoke lulus, dan app smoke
  dengan `RONA_TIMELINE_UI=1` lulus (panel Timeline dibuat tanpa crash).
- **Jalur uji lokal:** `kTimelineFeatureEnabled = true` agar dock Timeline langsung tampil
  di area bawah (tab bersama Dashboard, di-`raise()` saat startup) untuk trial/evaluasi;
  versi tetap `0.2.10` beku tanpa bump/tag/rilis. Set `RONA_TIMELINE_UI=0` untuk
  menyembunyikannya sementara. Dock bisa dipakai drag Session → Timeline, Add at Playhead,
  scrub, move/trim/split/duplicate/delete/nudge, marker, loop region, undo/redo, simpan/buka
  `.rona` (format v3). Jalankan `run-rona.cmd` dari repo (bukan aplikasi v0.2.10 yang
  terinstal) agar memakai `build-release\bin\64bit\rona.exe` terbaru.
- **Polish gaya NLE (referensi FilmCraft):** header panel menampilkan timecode besar
  (`HH:MM:SS:FF`, mono, accent) + status bar/beat/tool; tool row dipisah Select (`V`) / Razor
  (`C`) / Snap (`S`) / Loop (`L`) / Marker (`M`) / Split / Dup / Del / zoom / Add; track header
  berwarna + badge `AV`; ruler dual bar+detik dengan pin marker berwarna, loop bar, playhead
  pentagon accent; blok clip punya label strip + motif isi (filmstrip sel video, waveform
  deterministik audio, blok note MIDI, garis diagonal generator), badge `LOOP`, border putih
  + grip trim saat selected, snap-guide vertikal saat drag, context menu klik kanan (Split at
  Playhead / Duplicate / Delete / Add Marker), horizontal scrollbar + zoom di cursor
  (`Ctrl`/wheel) dan `Shift+wheel` scroll. Playhead Timeline tidak lagi mengikuti master beat
  saat Timeline berhenti (tick `MainWindow` hanya update playhead saat Timeline aktif).
- **Preview blok clip (thumbnail + overlay):** blok Timeline memakai thumbnail clip asli
  dari grid (`thumbs_`) di-tile sebagai filmstrip; tidak lagi menggambar motif MIDI palsu
  untuk semua clip (klasifikasi MIDI kini hanya source MIDI atau `midi_clip.notes` non-empty).
  Overlay waveform audio memakai peak asli via `AudioEngine::waveformPeaks()` (decode/peaks
  background, non-blocking, cache di engine); overlay MIDI menggambar note asli
  (`midi_clip`/`clipGraphMidiData`) di atas thumbnail. Clip tanpa audio/MIDI hanya
  menampilkan thumbnail/placeholder netral. Thumbnail baru dari capture ikut di-refresh ke
  panel Timeline.
- **P1 workflow (29 Des): seek tanpa retrigger + layer lock + ClipRuntimePlan:**
  `TimelinePlaybackEvent` punya `Kind::Seeked` + `clipTick`; `TimelinePlayer::seek()` mengirim
  `Started/Stopped/Seeked` berbasis diff active set sehingga placement yang tetap aktif tidak
  di-retrigger. Runtime: `LayerRuntime.placement_seek_serial`, `AudioClipSpec.seekSerial`
  (voice/stretcher seek in-place tanpa rebuild), `TransportRuntime.needTimelineSeek` untuk
  OBS native video (set_time + pertahankan paused/playing), dan `VideoSync.timelineSeekSerial`
  force-seek untuk engine video. Layer lock: `clipAllowedOnLayer()` + validasi
  `validateTimeline()`, `addClipToTimeline()/drop/Add at Playhead` menolak layer salah,
  move panel horizontal-only, `onTimelineEdit(Move)` cek pemilik layer. Compiler modular
  awal `core::ClipRuntimePlan` (`clip_runtime_plan.{h,cpp}`) untuk capability
  visual/audio/midi/preview/transport; panel Timeline memakai plan ini untuk preview.
  Test suite **9224 assertions / 218 test cases**, `ctest` 2/2, release smoke lulus.
- **P2 workflow (29 Des): soft transport focus + arbiter:** `core::TransportArbiter`
  (`transport_arbiter.h`, murni) menyimpan fokus `SessionLive`/`TimelineArmed`, ownership
  layer (`SessionLive/Timeline/SessionOverride/Locked`), `canSessionLaunch`/`canLaunchColumn`
  dengan override eksplisit (`Alt`), transisi Timeline start/stop/seek, dan lock layer.
  Tombol `Arm` di toolbar Timeline + status Armed/Live di caption; semua jalur trigger
  Session (`trigger`, `launchColumn`, `triggerCells`) lewat arbiter sehingga saat Armed
  layer Timeline-owned butuh `Alt+klik` (kecuali locked); edit struktural Timeline saat
  playing ditolak dengan notice (bukan menghentikan transport diam-diam). Stop Timeline
  mempertahankan Session override yang sudah live; seek membersihkan bookkeeping override.
  Test suite **9245 assertions / 219 test cases**, `ctest` 2/2, release smoke lulus.

- **Fondasi kolaborasi modular (29 Des):** `ClipRuntimePlan` memancarkan `ClipLaneSpec`
  (provider key) + `clipPlanPreviewKind()`; `PlacementRuntimeService` + `ClipLane` /
  `ClipLaneRegistry` (`placement_runtime.{h,cpp}`, murni) menjadi state machine headless
  untuk Started/Seeked/Stopped/Looped + lane dispatch (Seeked tidak recreate lane,
  `seekSerial` naik, `releaseLayer` saat Session mengambil alih). `MainWindow::
  applyTimelineEventsLocked()` mendelegasikan transisi placement ke service ini.
  `TimelineCommandRegistry` (`timeline_commands.{h,cpp}`, murni) dengan validasi parameter
  typed + katalog JSON menjadi satu sumber aksi Timeline: UI (`onTimelineEdit`, toggle
  Play/Stop, Arm), command edit/transport/focus/clip, dan MCP (`timeline.command` /
  `timeline.commands` lewat `MainWindow::executeTimelineCommand`). Panduan kerja bersama
  Windows-Mac ada di `docs/timeline-collab-guide.md`. Versi tetap 0.2.10; suite
  **9335 assertions / 222 test cases**, `ctest` 2/2, release smoke lulus.
- **P3 multi-timeline core (29 Des):** model `TimelinePage { id, name, color, timeline }` +
  `Composition.timeline_pages`/`active_timeline_id` dengan mirror `Composition.timeline`
  untuk kompatibilitas kode/panel lama. Helper murni: `findTimelinePage`,
  `activeTimelinePage`, `activeTimeline`, `commitActiveTimeline`, `syncActiveTimeline`,
  `ensureTimelinePages`, `validateTimelinePages`, `repairTimelinePages`,
  `setActiveTimelinePage`, `addTimelinePage`, `duplicateTimelinePage`,
  `removeTimelinePage`, `moveTimelinePage`. Serialisasi additive v3 (`timelinePages` +
  `activeTimelineId`; proyek satu page lama tetap hanya `timeline`), migrasi legacy ke
  page 1 saat page dipakai, repair id page/placement/marker lintas page, dan undo snapshot
  ikut menyimpan semua page + active id. Command registry/MCP: `timeline.page.list|add|
  duplicate|remove|switch|move` (mutasi ditolak saat Timeline playing sampai switch
  quantized tersedia); `syncTimelinePlaybackConfigurationLocked` membandingkan page id
  sehingga switch stopped memuat page baru pada play berikutnya, dan edit Timeline
  meng-commit mirror ke page aktif. Test suite **9413 assertions / 223 test cases**,
  `ctest` 2/2, release smoke lulus.

- **P3 page switch + tab strip (29 Des):** `TimelinePlayer::configureTimeline(timeline,
  layerIds)` + `TimelinePlayback` menyimpan semua `TimelinePage` (`pageId`, `hasPage`,
  `pageIds`, `requestPageSwitch(pageId, quantized)`, `switchPage`). Switch stopped/reset
  langsung; switch saat playing immediate atau quantized di boundary bar berikutnya / loop
  end page lama (`PageSwitchEvent` dengan `fromPageId/toPageId/newPageTick/quantized`),
  diikuti `Stopped` page lama + `Started` page baru; `stop()/seek()/scrubTo()` membatalkan
  pending switch. `PlacementRuntimeService`/`PlacementRuntimeChange::PageSwitched` dan
  `TransportContext.pageId` ikut membawa identitas page; `MainWindow` meng-apply
  `PageSwitched` (update page aktif + bookkeeping config playback tanpa reconfigure paksa)
  dan tick loop memaksa apply/reseat saat page switch. Command `timeline.page.switch`
  menerima `quantized` (default mengikuti `launch_quantise`) dan melaporkan status pending;
  panel Timeline punya tab strip page (`+ Page`, `Dup`, `Del`, klik tab, shortcut
  `Ctrl/Cmd+PageUp/PageDown`) yang memanggil command yang sama. Test suite **9482 assertions
  / 224 test cases**, `ctest` 2/2, release smoke lulus.

- **P3 page polish (29 Des):** helper `renameTimelinePage` + command
  `timeline.page.rename`; tab page punya context menu (Rename/Duplicate/Move Left/Move
  Right/Remove), caption menampilkan badge `Switch queued: <page> @ Bar N` selama pending;
  `timeline.page.move`/rename tidak mereset playhead; aksi UI `Add at Playhead` dan drop
  clip Session kini juga lewat command `timeline.clip.add` (bukan jalur langsung). Suite
  **9486 assertions / 224 test cases**, `ctest` 2/2, release smoke lulus.

- **Provider `ClipLane` nyata di host (29 Des):** modul baru
  `src/rona/engine/timeline_lanes.{h,cpp}` mendaftarkan provider `midi.clip` di
  `clipLaneRegistry` host lewat `render::registerBuiltinTimelineLanes()` saat startup.
  `MidiClipLane` memanggil `AudioEngine::seekLayerClipBeat(layer, ctx.localBeat)` pada
  `Started`/`Seeked` sehingga playhead clip MIDI di Timeline (termasuk masuk tengah
  placement/offset dan scrub) pindah posisi tanpa bump generation/rebuild track; lane
  dipilih dari `ClipRuntimePlan.lanes` (tidak ada cabang tipe clip di host). Command
  `timeline.lanes` melaporkan provider terdaftar + jumlah placement aktif. Test suite
  **9505 assertions / 225 test cases**, `ctest` 2/2, release smoke lulus.

- **P2 sisa: Stop All Layers (29 Des):** `globalTransportStop()` kini menghentikan Timeline
  playback/placements lebih dulu, me-reset `PlacementRuntimeService`/lane, dan
  membersihkan ownership override lewat `TransportArbiter::resetOverrides()` (lock layer
  tetap); `LayerRuntime` juga me-reset field placement. Tombol Stop Layer Control dan
  command/MCP baru `timeline.stop_all_layers` memakai jalur yang sama. Test suite **9507
  assertions / 225 test cases**, `ctest` 2/2, release smoke lulus.

- **Belum (lanjutan P1-P4):** provider `ClipLane` engine nyata di host (refactor
  `syncAudioEngine()`/`enforceUiTransport()`), bridge Node Editor ke command registry,
  multi-timeline page/tab, autosave/recovery Timeline khusus, dan finalisasi rilis v0.3.0.
