# Visi UX Timeline RONA v0.3 — Familiar dulu, RONA kemudian

> **Status:** draft arah UX — 25 Desember 2026
> **Rujukan:** [roadmap-v0.3-timeline.md](roadmap-v0.3-timeline.md) §7 ·
> [timeline-framework-research.md](timeline-framework-research.md) ·
> [FilmCraft](https://github.com/storytold/filmcraft) (referensi workflow, bukan dependensi)
>
> **Inti:** creator yang pernah memakai editor video (Premiere, CapCut, DaVinci, FilmCraft)
> harus langsung "tahu harus klik di mana" saat membuka Timeline RONA. Perbedaannya
> bukan pada tampilan yang asing, melainkan pada **cara timeline terhubung ke Session,
> beat, dan layer AV RONA** — dan semuanya disampaikan secara **visual**.

---

## 1. Prinsip: Familiar by default, RONA by design

RONA tumbuh dari dua grammar: **Resolume** (clip grid live) dan **TouchDesigner**
(node editor). Untuk v0.3 kita tambah grammar ketiga yang sudah dikenal siapa pun yang
pernah menyunting video: **NLE timeline**. Bukan dengan meniru Premiere sepenuhnya,
tetapi **80% familiar + 20% pembeda**:

| Lapis familiarity | Yang dikenali creator | Yang khas RONA |
|---|---|---|
| **Tampilan** | Ruler di atas, playhead, baris track di kiri, blok clip berwarna, monitor Preview/Program, panel dockable | Klip AV menyatu (filmstrip + waveform dalam satu blok), warna layer dari Session, dual ruler beat + timecode |
| **Perilaku** | Drag clip ke timeline, tarik tepi = trim, `C` razor, snap magnet, `Space` play/stop, `Ctrl/Cmd+Z` | Drag langsung dari sel Session; playback beat-accurate; klik grid Session tetap live saat timeline jalan |
| **Kosakata** | Timeline, Track, Clip, Playhead, Marker, Snap, Loop, Razor, Take | "Session cell = sumber", "Placement", "Override", "Loop brace bar/beat" |

**Prinsip visual-first:** panel harus menjelaskan dirinya sendiri tanpa manual — klip
menunjukkan isinya, warna menunjukkan identitas, ikon menunjukkan aksi, status
terlihat (playing / queued / override), dan setiap kontrol punya tooltip + shortcut.

**Prinsip kedua — jangan bikin creator belajar dua aplikasi:** apa pun yang tidak
umum di NLE (Session+Timeline hidup bersama, layer AV, beat) harus diperkenalkan
lewat visual (warna, badge, empty state), bukan lewat dialog atau dokumentasi.

---

## 2. Pelajaran dari FilmCraft: apa yang membuatnya terasa familiar

FilmCraft (`storytold/filmcraft`, Rust, dual MIT/Apache-2.0, ~20 rb ★) adalah NLE
lengkap yang secara eksplisit menargetkan paritas dengan **Premiere Pro 2026**:
*"familiar panels, workspaces, tools and shortcuts, so your hands already know where
everything is."* Ini aplikasi (bukan library) dengan UI egui — tidak bisa di-plug ke
Qt/RONA — tetapi **checklist dan prinsipnya** layak diadopsi.

| Elemen FilmCraft | Kenapa familiar | Untuk RONA v0.3 |
|---|---|---|
| Workspace bernama (Editing, Assembly, Color, Effects, Audio) + panel dockable | Creator tahu "mode kerja" tanpa mengubah proyek | **Adaptasi**: 3 layout preset (Live / Arrange / Design) — layout, bukan mode |
| Source & Program monitor + bins berisi thumbnail | Posisi mata sudah hafal | **Adaptasi**: Preview & Program + Session grid sebagai "bin visual" |
| Timeline multi-track dengan track header, patch/target, sync lock, linked selection | Standar NLE | **Adaptasi**: baris = layer RONA + header M/S; **tanpa** matriks patch/target (disederhanakan) |
| Tiga-point editing (In/Out → insert/overwrite) | Alur utama editor | **Tunda** (v0.4+); v0.3 cukup drag + *Add to timeline at playhead* |
| Toolset: Select, Track Select, Ripple, Rolling, Rate Stretch, Razor, Slip, Slide, Pen, Hand, Zoom + Trim/Slip Monitor | Tangan langsung tahu | **Ambil inti**: Select, Razor, trim handle, Hand/zoom; sisanya bertahap |
| Snap, marker berwarna, loop, ripple/roll, add edit, keyboard shortcut editor + preset NLE | Standar | **Ambil**: snap, marker, loop region; shortcut editor ditunda |
| Undo tanpa batas + History panel | Kepercayaan | **Ambil**: undo/redo (sudah ada); History panel nanti |
| Effect Controls dengan keyframe lane + grafik value/velocity | Standar Premiere | **Tunda** ke automation lane (v0.4+) |
| **Everything is a command** (>650 command: id, label, shortcut, enabled+alasan, run; UI/CLI/JSON/MCP satu jalur) | Mengunci familiarity & membuka ekosistem agen | **Ambil polanya** untuk aksi timeline — lihat §5.6 |
| **Ticks integer** (PPQ 1920; FilmCraft memakai 254.016.000.000/detik, frame rate rasional) | Edit tidak drift; familiar bagi editor presisi | **Diadopsi** untuk `Placement`: `startTick`/`lengthTicks`/`offsetTick` int64, dikonversi ke double beat di boundary scheduler (lihat riset 5) |
| Interchange: FCP7 XML, FCPXML, OTIO, EDL, AAF, OMF | Timeline bisa pindah editor | **Tunda** (v0.4+); ikuti OpenTimelineIO |
| Recovery journal + atomic save + schema migration bertingkat | Tidak kehilangan kerja | **Ambil idenya** setelah v0.3 stabil |

Catatan: FilmCraft sangat aktif dan besar (8.292 commit sejak Sep 2026) — **jangan**
mencoba menyamai luasnya di v0.3. Ambil **grammar**-nya, bukan scope-nya.

---

## 3. Anatomi panel Timeline RONA (v0.3)

```text
┌────────────────────────────────────────────────────────────────────────────────┐
│ [V Select] [C Razor]   [S Snap] [M Marker] [L Loop]   [−]──zoom──[+] [F Fit]  │
├───────────────┬────────────────────────────────────────────────────────────────┤
│               │  Ruler:  1   2   3   4   5  (bar/beat — utama)                 │
│               │          0:00  0:02  0:04 … (timecode — sekunder)              │
│               │  Playhead ▼                                                    │
├───────────────┼────────────────────────────────────────────────────────────────┤
│ ● L3  Layer 3 │  [▶︎ Intro  ▓▓▓filmstrip▓▓▓ ][Loop ×2 ▓▓▓▓ ]                   │
│   M  S  🔒    │                                                                │
│ ● L2  Layer 2 │          [Audio  ∿∿∿∿∿∿∿∿∿∿ ][MIDI  ▮▮▮▮▮  ]                    │
│ ● L1  Layer 1 │  [🎬 Video + ∿ audio — satu blok, filmstrip di atas waveform ]  │
│               │             ┊ snap line                         ╭─────loop────╮  │
└───────────────┴────────────────────────────────────────────────────────────────┘
      Session grid (kiri)                     Timeline (dock bawah)
```

**Aturan anatomi:**

1. **Ruler ganda:** bar/beat **dominan** (tanda bar tebal, tanda beat tipis, label
   angka bar), timecode/seconds kecil di bawahnya. BPM + readout bar/beat di kiri
   ruler. Ini pembeda utama dari ruler frame-first.
2. **Baris = layer**, urutan sama dengan grid Session. Header baris: titik warna
   layer + nama + kontrol yang sudah dimiliki layer (`M`, `S`, bypass/lock) — bukan
   tombol baru yang belum berfungsi.
3. **Playhead** satu garis vertikal mencolok (accent) + handle segitiga di ruler;
   highlight bar/beat terkini.
4. **Loop brace** di ruler (tarik untuk mengatur loop region; snap ke bar/beat).
5. **Blok clip** (lihat §6): filmstrip thumbnail untuk video, waveform untuk audio,
   blok note untuk MIDI, badge `RND` untuk node graph; label + ikon tipe; badge
   `loop`; warna sesuai layer.
6. **Handle trim** muncul saat hover di tepi kiri/kanan (kursor ↔), bukan permanen;
   snap line vertikal muncul saat menyeret.
7. **Panel bawah/kanan tetap panel yang sudah ada** (Clip, Effects, MIDI, Audio,
   Node) — klik dua kali blok membuka editor clip yang sesuai di Clip panel.

---

## 4. Perilaku & interaksi familiar

### 4.1 Alur drag Session → Timeline

1. Tekan sel Session non-kosong → **ghost clip** mengikuti kursor (silhouette blok +
   nama). Sel kosong tidak bisa di-drag; kursor `not-allowed` dan tooltip singkat.
2. Hover ke baris Timeline → **baris target disorot** (accent tipis); garis snap
   muncul di beat/tepi/marker terdekat.
3. Lepas → `Placement` dibuat; sel sumber dan blok baru **berkedip bersama** sekali
   (menjelaskan asal-usul). Panjang awal = panjang natural clip; `loop = off`.
4. Alternatif setara: klik kanan sel → **"Add to timeline at playhead"**; menu
   **"Add scene/column to timeline"** meletakkan satu kolom sebagai section N bar.

### 4.2 Aksi & gestur (semua masuk undo stack yang sama)

| Aksi | Gestur familiar |
|---|---|
| Pilih / multi-pilih | klik; `Shift`+klik rentang; marquee di area kosong; `Ctrl/Cmd`+klik toggle |
| Move | drag badan blok (snap ke beat/tepi/playhead); pindah baris = ganti layer |
| Trim | tarik tepi kiri/kanan; melewati panjang sumber → loop-extend (badge `×N`) |
| Razor | tool `C` klik di posisi, atau `Ctrl/Cmd+K` split di playhead |
| Duplicate | `Alt`-drag, atau `Ctrl/Cmd+D` |
| Delete | `Del`/`Backspace` (hapus placement; clip sumber tetap; tanpa ripple) |
| Nudge | `←/→` 1 langkah snap, `Shift` ×10 |
| Snap | toggle `S` (magnet); `Alt` sementara mematikan snap |
| Marker | `M` di posisi playhead; label saat hover |
| Loop region | `L` toggle; tarik brace di ruler |
| Zoom | `Ctrl/Cmd`+wheel, `+`/`−`, `F` fit; scroll horizontal `Shift`+wheel |
| Play/Stop | `Space` di mana pun (global); playhead bisa di-drag/scrub |

### 4.3 Konteks keyboard (menghindari bentrok dengan Session)

- Shortcut mengikuti **panel yang fokus** — persis seperti NLE: klik Timeline →
  huruf (`V`, `C`, `S`, `M`, `L`, `F`, `Delete`) memicu aksi Timeline; klik grid
  Session → `1`–`9` tetap trigger kolom seperti sekarang.
- `Space`, `Ctrl/Cmd+Z/Y`, `Ctrl/Cmd+S` tetap **global**.
- Setiap shortcut timeline punya tooltip di toolbar (label + tombol), sehingga
  creator menemukan tanpa membaca manual.
- Daftar di atas **kandidat** — finalisasi & uji bentrok di M0 (tercatat di
  `docs/arrangement-mode.md`).

### 4.4 Familiarisasi dengan tombol yang sudah ada

Tombol dan perilaku yang **tidak berubah** (jangan sampai pengguna dua kali belajar):
klik sel Session & `1`–`9` trigger kolom, Live/Studio + `Take` (`Ctrl+Enter`),
`Ctrl+Z/Y`, `Ctrl+S`, panel Clip/MIDI/Audio/Effects, tombol Node Editor.

---

## 5. Enam pembeda RONA (sedikit, tetapi bermakna)

1. **Session + Timeline hidup bersama — bukan mode.** Grid Session tetap terlihat di
   kiri saat Timeline terbuka; menekan clip di Session saat timeline jalan meng-
   override layer itu (badge "Override" di placement/header). Warna sel dan blok
   timeline sama → creator langsung paham "ini sumber, ini penempatan".
2. **Dual ruler beat-first.** Bar/beat besar + timecode kecil; loop brace snap ke
   bar; BPM/tap/jogwheel tetap di transport. Terasa seperti DAW, tetap akrab bagi
   editor video karena ruler & timecode tetap ada.
3. **Satu layer = satu track AV.** Video dan audionya satu blok (filmstrip di atas,
   waveform di bawah) — tidak ada track V/A terpisah, tidak ada patch/target matrix.
   Ini menyederhanakan keputusan bagi kreator dan menjaga model layer RONA.
4. **Klip visual-first yang "hidup".** Filmstrip, waveform, note block, badge tipe;
   state terlihat: *playing* (highlight berjalan + progress), *queued* (`Q`),
   *overridden*, *offline* (strip diagonal). Sumber clip (sel Session) disorot saat
   placement hover.
5. **Live performance tetap hadir.** Preview/Program monitor, Live/Studio + Take,
   Dashboard/MIDI/OSC tidak hilang; timeline hanya menambah lapisan komposisi.
   Workspace `Arrange` menyusun panel agar mirip NLE; `Live` mengembalikan ke grid
   penuh — satu klik, bukan reload proyek.
6. **Setiap aksi = command yang sama untuk UI, CLI, MCP, dan agen.** Meniru pola
   FilmCraft: `command id + label + shortcut + enabled(alasan) + run`. Aksi Timeline
   (`timeline.place`, `timeline.move`, `timeline.trim`, `timeline.split`,
   `timeline.loop`, `timeline.delete`, `timeline.undo` …) muncul sebagai tooltip,
   item MCP, dan pelajaran bagi ekosistem/creator — satu sumber kebenaran.

---

## 6. Bahasa visual (visual-first)

**Warna — pakai palet yang sudah dimiliki RONA** (konsisten dengan port Node Editor):

| Unsur | Warna / gaya |
|---|---|
| Video / Texture | `#80FFD2` (mint) — filmstrip, aksen blok video |
| Audio | `#FF9F0A` (oranye) — waveform |
| MIDI | `#B18CFF` (ungu) — blok note |
| Node graph | badge `RND` + thumbnail node (pola yang sudah ada) |
| Identitas layer | satu warna per layer dari palet layer, dipakai di header baris, border blok, dan highlight sel Session |
| Accent seleksi / playhead | warna accent tema RONA; snap line satu warna tegas |
| Status | playing = accent + progress; queued = `Q`; overridden = badge; offline = garis diagonal; error = merah |

**Tipografi:** nama track semi-bold; label clip dipotong elipsis; label ruler hanya
di bar mayor (jarak 35–40 px, pola sama seperti ruler DAW); timecode monospace.

**Ikonografi:** satu set ikon garis familiar (play, stop, loop, magnet, flag marker,
razor, kursor, zoom). Ukuran 16 px di toolbar, 12–14 px di blok.

**Gerak:** transisi halus 120–150 ms (hover, seleksi, munculnya ghost); **tanpa
animasi** yang mengganggu saat playback; hover pada blok mengangkat border tipis.

**Empty state:** ilustrasi ringan + satu kalimat: *"Drag clip dari Session ke sini
untuk mulai menyusun timeline."* + chip tiga langkah (Drag → Snap → Play).

**Onboarding:** tooltip pertama kali membuka Timeline menunjuk 3 hal: ruler bar/beat,
cara drag dari Session, dan tombol Play. Bisa dimatikan.

**Density:** tinggi baris nyaman (cukup filmstrip + waveform), zoom vertikal
opsional; panel dapat ditutup/di-resize tanpa mengubah data.

---

## 7. Workspace: preset layout, bukan mode

| Workspace | Susunan | Kapan dipakai |
|---|---|---|
| **Live** | Grid Session besar + Preview/Program; Timeline tersembunyi/collapsed | Pertunjukan langsung (pola Resolume sekarang) |
| **Arrange** | Session (kiri, lebih ramping) + Timeline (bawah, utama) + Program (kanan) + Clip panel | Menyusun karya (pola NLE) |
| **Design** | Node Editor + Program/Preview | Merancang source/efek (pola TouchDesigner) |

Implementasi: memanfaatkan `saveLayout`/`restoreLayout` yang sudah ada; tombol workspace di toolbar/menu `View` -> `Workspace`; berpindah workspace hanya mengubah visibilitas/dock, **tidak menghentikan playback dan tidak mengubah proyek** (sejalan dengan prinsip "panel, bukan mode"). Menyembunyikan Timeline di workspace Live hanya visibilitas: playback Timeline yang sedang berjalan tetap lanjut dan state tidak berubah.
workspace di toolbar/menu `View → Workspace`; berpindah workspace hanya mengubah
visibilitas/dock, **tidak menghentikan playback dan tidak mengubah proyek**
(sejalan dengan prinsip "panel, bukan mode").

---

## 8. Batas cakupan: familiar tanpa menjadi Premiere

**Diadopsi di v0.3:** anatomi panel, warna & ikon, drag dari Session, operasi edit
inti (§4.2), snap/marker/loop, dual ruler, state visual, workspace, command registry
untuk aksi timeline, empty state + tooltip.

**Ditunda (v0.4+):** tiga-point editing + track targeting/patch, ripple/roll/slip/
slide/rate-stretch, Trim/Slip Monitor, Effect Controls + keyframe lane, History
panel, keyboard shortcut editor + preset NLE, interchange OTIO/FCPXML, proxy &
media-relink UI, color workspace, captions, nested sequence.

**Sengaja tidak ditiru:** memisahkan track V/A, matriks patch/target, menu bar
NLE penuh, dialog/dialog yang menghalangi alur live. RONA tetap alat VJ yang bisa
menyusun sequence, bukan NLE yang kebetulan punya clip grid.

---

## 9. Kriteria keberhasilan UX (diuji di M3/M4)

1. Pengguna baru yang pernah memakai Premiere/CapCut/FilmCraft dapat **drag clip
   Session ke Timeline, memutar, memotong (razor), trim, dan undo dalam < 2 menit
   tanpa membaca dokumentasi**.
2. Saat ditanya "di mana sumber clip ini?", pengguna langsung menunjuk sel Session
   yang benar (terbantu warna/kilat).
3. Pengguna menemukan semua aksi timeline dari **toolbar + tooltip** (tidak perlu
   hafal shortcut lebih dulu).
4. Tidak ada bentrok shortcut dengan perilaku Session (1–9 tetap trigger kolom saat
   grid fokus).
5. Uji visual: blok clip dapat dibedakan tipenya (video/audio/MIDI/node) dalam
   sekali lihat pada zoom default; state playing/queued/override terbaca.

---

## 10. Rujukan

- FilmCraft — https://github.com/storytold/filmcraft (`README.md`, `docs/architecture.md`,
  `docs/ui-parity.md`, `docs/project-files.md`)
- [timeline-framework-research.md](timeline-framework-research.md) — riset framework & referensi
- [roadmap-v0.3-timeline.md](roadmap-v0.3-timeline.md) — visi, model, milestone
- [roadmap-v0.2-tasks.md](roadmap-v0.2-tasks.md) — gate fondasi v0.2
- `docs/ref/resolume-grid.png`, `resolume-preview.png`, `resolume-layout.png` — referensi visual Resolume yang sudah ada
