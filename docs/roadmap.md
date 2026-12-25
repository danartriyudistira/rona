# RONA — Analisa Fitur, Bug, Performa, dan Arah Pengembangan

Tanggal: 12 Desember 2026. Pengukuran di i5-10310U / Intel UHD, 1280×720, satu instance
RONA. CPU ditulis sebagai persen **satu core** (8 logical core di mesin ini).

> **Catatan 25 Des 2026:** dokumen ini adalah analisa per 12 Des 2026 dan sebagian temuannya
> sudah diperbaiki sejak itu. Arah rilis resmi: [roadmap-v0.3-timeline.md](roadmap-v0.3-timeline.md)
> (visi Timeline/Arrange v0.3.0) dan [roadmap-v0.2-tasks.md](roadmap-v0.2-tasks.md)
> (daftar task gate v0.2.0).

---

## 1. Inventaris fitur saat ini

### Sumber (Sources)
- Curated OBS sources: Website, Colors, Camera, Audio Input, Window/Monitor/Game Capture.
- **Family + preset** native: Solid Color, Gradient, Checker, Lines, Rings, Spiral, Test
  Card, Strobe, Static, Text; masing-masing punya 3 preset bawaan.
- Node types: solid, gradient, noise, shape, image, checker, testcard, pattern, strobe,
  text, particle morph, hyper cube, blend, transform, output; audio/MIDI: oscillator,
  noise, filter, envelope, LFO, audio loop, MIDI clip/out/clock.
- Website: URL, file `.html`, dan **mode kode** HTML/CSS/JS (server lokal `/code/<token>`,
  console `/log/<token>`).
- Preset user (MY SOURCES): clip Website mode kode dan graf Nodes disimpan ke
  `%APPDATA%\Rona\presets`.
- **Resolusi mengikuti canvas** untuk source internal (node/text/browser/color), bukan
  upscale dari 720p.
- Files browser gaya Resolume (path bar, search, list/grid, favourite).

### Node Editor
Pan, cursor-centered zoom, H/F framing, marquee + multi-select, group drag, context menu,
buat/hapus kabel, insert node di kabel, parameter slider + reset, pin parameter ke Clip
panel, kategori Visual/Audio/MIDI.
- **Search palette ? SELESAI** (P0-2): double-click kanvas kosong atau `Tab` membuka
  palette pencarian fuzzy (tipe ketiksalah satu huruf, mis. "blu" menemukan Blend),
  grup Recent + kategori, `Enter` menyisipkan node di posisi kursor, `Esc` menutup.
- **Undo/redo lokal ? SELESAI** (P0-1): command stack snapshot untuk add/delete/move/
  param/cable/expose/paste/insert, coalescing selama drag dan slider, `Ctrl+Z` /
  `Ctrl+Y` / `Ctrl+Shift+Z`; tidak bentrok dengan undo aplikasi (saat editor ditutup,
  seluruh sesi menyusut jadi satu snapshot). Kabel tarik juga tidak lagi mengecat
  bidang solid hijau saat drag.
- **Copy / Cut / Paste / Duplicate dengan kabel ? SELESAI** (P0-3): `Ctrl+C`, `Ctrl+X`,
  `Ctrl+V`, `Ctrl+D` (dan menu klik kanan) menyalin/memotong/menempel/menggandakan
  multi-seleksi node dengan id unik baru (`+28 px` offset berjenjang atau di posisi klik
  kanan kanvas), menyalin kabel internal antar node yang dipilih, menyalin parameter
  `exposed`, serta membersihkan `exposed` milik node yang dihapus/dipotong.
- **Snap, align, nudge ? SELESAI** (P0-4): toggle **Snap** ke grid `24 px` (tahan `Alt`
  untuk bypass sesaat), arrow-key nudge `1 px` / `Shift + Panah 10 px`, serta menu
  **Align & Distribute** (Left, Horizontal Center, Right, Top, Vertical Center, Bottom,
  Distribute Horizontally, Distribute Vertically) di toolbar dan menu klik kanan untuk
  multi-select.
- **Status node & preview ? SELESAI** (P0-5): badge merah `!` + border merah + banner
  inspector + tooltip saat file hilang (`image`/`audio_loop`), device MIDI belum dipilih,
  kabel tidak valid, atau ada siklus (cycle); thumbnail preview live per node visual
  (`80×45`, throttle `≤10 fps`, cache untuk graph statis, membesar saat tombol `V` aktif,
  otomatis mati saat `zoom < 0.55`).
- **Polish kabel ? SELESAI** (P0-6): warna per tipe port (Texture `#80FFD2`, Audio
  `#FF9F0A`, MIDI `#B18CFF`, Float `#B8B8C0` putus-putus), tombol toggle **Ortho** (kurva
  Bezier mulus vs jalur orthogonal 90° untuk kabel dan drag preview), highlight jalur
  kabel saat hover di atas kabel maupun node yang terhubung, serta label port yang hanya
  muncul saat hover.
- **Group/comment frame + collapse node body ? SELESAI** (P0-7): tipe node `frame`
  (**Group Frame**: `title`, `color`, `comment`, dapat di-resize, digambar di belakang
  kabel/node, dan ikut menggeser seluruh node di dalamnya saat di-drag atau di-nudge),
  tombol **Group** di toolbar & menu konteks, serta chevron collapse (`▾`/`▸`) di kiri
  header kartu node yang melipat body kartu menjadi strip kompak tanpa menghapus parameter
  maupun koneksi kabel.
- **Port parameter Float in-graph ? SELESAI** (P1-9): setiap parameter `Float` pada node
  visual diekspos sebagai port input `NodePortType::Float` sehingga `LFO` dan `Envelope`
  dapat memodulasi parameter visual secara langsung di dalam graph (visibilitas port pintar
  saat tarik kabel `Float`, hover node kompak, atau toggle klik kanan **Show parameter ports**).

- **Container Node (nested sub-graph) - SELESAI (commit `615e537`)**: node `container`
  menyimpan graph node & wire internal di `data.graph`, exposed In/Out ports dinamis dengan
  mapping deterministik ke node+port child, breadcrumb `Root / Container / ...`, zoom-enter
  (scroll di atas Container), double-click/Enter/Exit, collapse/expand, drag/resize dengan
  wire mengikuti, preview dari exposed output, serta persistensi bounds/flag/exposed ports
  di `.rona`. Compile me-flatten Container aktif ke graph runtime; Container bypass
  menjadi pass-through. Copy/paste/duplicate me-remap ID child; delete/reload membersihkan
  cache child.

### Efek (GPU)
- Enam efek shader: Bright.Contrast, Blur, Bloom, Delay RGB, Displace, Colorize.
- Scope **clip**, **layer**, dan **composition**.
- Header hijau gaya Resolume dengan **B** (bypass), **P** (preset), **X** (hapus);
  setiap parameter dan `Mix` memakai **`ModSlider` lengkap dengan gerigi hover + popup
  Slider Tipe** (`Basic`, `Timeline`, `BPM Sync`, `Dashboard`, `Clip Position`,
  `Clip FFT`, `CrossFader Phase`, `External FFT`, `Composition FFT`, `Envelope`,
  `MIDI / OSC / DMX`); bypass/urutan/hapus; undo.
- Preset bawaan per efek; preset user belum.

### Monitor & mixing
- Preview Monitor dan Composition Monitor terpisah.
- **Live dan Studio independen**: keduanya bisa aktif (live edit); Studio saja = program
  snapshot + Take.
- Wheel zoom, middle-drag pan, reset zoom/pan.
- Fit/Fill/1:1/Stretch di Preview = resize clip (reset box, scale, posisi), mengikuti canvas.
- Layer: opacity/master/volume/pan/blend, audio bus, effect stack, solo/bypass.
- Composition: canvas preset/size, master, crossfader, audio buses, dashboard macros,
  effect stack.
- Output fullscreen per screen, layout dock tersimpan, `layout.ini` versi 5.

### Audio
- Audio engine (stretcher) + audio native OBS.
- Transport per clip (speed, pitch, direction, play mode), audio bus routing.
- Native audio clip lama di-mute saat clip keluar dari output (`gateNativeAudio`).
- **3-Band FFT Analyzer nyata (`media::FftAnalyzer` berbasis PFFFT) ? SELESAI**: menganalisis
  band Low (~20–250 Hz), Mid (~250–2500 Hz), dan High (~2.5–16.5 kHz) baik dari voice
  `AudioEngine` maupun OBS `obs_source_add_audio_capture_callback` untuk source native/input,
  menggerakkan modulasi `Clip FFT`, `Composition FFT`, `External FFT`, dan `BandMeter` live.
- Belum: audio loop/warp, polyphony.

### Proyek
- Format `.rona` (package), undo/redo snapshot, autosave? (tidak), layout/preset,
  thumbnail clip, `.syntetika` compatibility.

### Clip panel (gaya Resolume) ? SELESAI
- Panel Clip untuk clip media memakai layout Resolume: strip nama + still + cari/gear,
  Transport (Timeline/BPM/Manual, trim bar, tombol transport, Speed, Duration /2 x2),
  Cue Points (6 slot: tombol cue pendek + tombol trigger cue panjang), Transition, kartu Audio (waveform, Volume, Pan), kartu Video (R/G/B,
  tombol fit diagonal, Opacity, Width, Height, Blend Mode), Transform (Position X/Y, Scale, Rotation, Anchor)
  dan section Advanced terlipat untuk kontrol lama (play mode, beat loop, pitch, dsb).
- Section dan kartu bisa dilipat; gear menyediakan expand/collapse/reset layout. Clip efek
  pindah sepenuhnya ke panel Effects (scope Clip), sesuai Resolume.
- Volume/Pan clip memakai jalur audio yang sudah ada (core::layerGain), sehingga berlaku
  untuk playback native maupun stretcher.
- **Slider tipe popup + gerigi hover (`ModSlider`)**: saat mouse didekatkan ke baris slider
  muncul ikon gerigi (`⚙`) di sisi kiri (atau tetap terlihat dengan aksen mint saat tipe
  non-Basic aktif); klik gerigi langsung membuka popup slider tipe dengan header nama
  parameter, indikator titik mint (`Basic`, `Timeline`, `BPM Sync`, `Dashboard`,
  `Clip Position`, `Clip FFT`, `CrossFader Phase`, `External FFT`, `Composition FFT`,
  `Envelope`, `MIDI / OSC / DMX`), serta submenu `Start Settings ▸` dan `Presets ▸`.
  Transform juga menampilkan grup `Scale` (`Scale` master + `Scale W` + `Scale H`).

### Thumbnail clip (gaya Resolume) ? SELESAI
- Thumbnail adalah **still**: diambil sekali saat clip pertama kali tampil (frame awal),
  tidak pernah di-refresh timer. Renderer tidak lagi membaca balik 160x90 tiap 1?5 detik.
- Klik kanan clip ? **Thumbnail** ? **Update Thumbnail** (capture dari source yang berjalan)
  atau **Custom Thumbnail...** (unggah file gambar, dipotong 16:9).
- Disimpan di dalam package `.rona` sebagai `thumbnails/<clip id>.png`, jadi grid kembali
  sama saat proyek dibuka tanpa menjalankan clip.


### Test
- **1476 assertions / 65 test cases** lulus.

---

## 2. Pengukuran performa

| Skenario (720p) | CPU (1 core) | RAM |
|---|---:|---:|
| UI kosong (baseline) | 12–21% | 113 MB |
| 1 source Nodes (Solid, sebelum cache) | 103% | 138 MB |
| 1 source Nodes (Test Card statis, setelah cache + perbaikan layout) | 14% | 138 MB |
| 3 layer Nodes (Solid/Checker/Pattern) | 184% | 143 MB |
| 1 source Test Card + 6 efek clip (sebelum cache) | 184% | 181 MB |
| 1 source Test Card + 6 efek clip (setelah cache) | 86% | 181 MB |
| `effect-scopes` (clip+layer+composition effects, setelah perbaikan layout) | 49% | 159 MB |
| Lines animasi (setelah perbaikan layout) | 46% | 138 MB |
| Website code (1 halaman) | 118% | 475 MB |

Catatan:
- Satu efek full-frame kira-kira menambah **~10–15% satu core** di 720p; biaya naik linear
  dengan jumlah pass dan resolusi (1080p ≈ 2.25× piksel).
- Source Node merender frame penuh ke `QImage` dengan QPainter lalu meng-upload ke GPU
  setiap tick. Bahkan Solid/Test Card yang statis tetap membayar biaya itu (103% core).
- Preview Monitor menampilkan selection canvas yang merender clip **lagi** di jalur
  terpisah; pada Studio biaya source bisa berlipat.
- Website/CEF: CPU rendah untuk animasi ringan, tetapi memori ~475 MB dan 6 proses per
  halaman; beberapa halaman sekaligus cepat menghabiskan RAM.

---

## 3. Bug dan risiko (terurut prioritas)

### P0 — harus segera
1. **Composition Monitor hitam atau hanya menyisakan potongan gambar ? SELESAI.**
   Penyebab utamanya bukan display: pass efek composition mewarisi projection/matrix/blend
   state dari filter chain source (clip/layer effects). Pass sekarang melakukan
   `gs_projection_push/ortho`, `gs_matrix_push/identity`, `gs_blend_state_push/disable`
   dan pop setelahnya, sehingga kuad full-screen selalu digambar utuh. Display monitor juga
   dibuat ulang saat pindah dock/`WinIdChange` dan setelah layout settle.
2. **Native audio lolos dari gate ? SELESAI (audit jalur).** Selain gate per-tick,
   `silenceClip` sekarang dipanggil eksplisit saat clip dihapus (`forgetClipState`), layer
   di-eject, dan saat media error. Clear/eject/ended lain tetap tertangkap gate.
3. **Batas CPU source Node**: 1 layer sudah ~100% core di 720p; 3 layer 184%. Di 1080p
   frame drop (sekitar 36–45 fps untuk pattern). Ini plafon arsitektur, bukan bug kecil.

### P1 — penting
4. **Preview selection merender source dua kali** (output + preview). Saat Studio
   (`studioMode_`) dan clip yang sama dipreview, biaya Node berlipat.
5. **Layer effects belum benar-benar per-layer**: efek layer ditempel pada source clip
   aktif, jadi saat crossfade efek berjalan pada masing-masing clip, bukan hasil gabungan.
6. **FFT analyzer nyata (Low / Mid / High) ? SELESAI.** `media::FftAnalyzer` (PFFFT 1024-sample
   Hann window + envelope attack/release) terpasang pada setiap voice `AudioEngine`, master bus,
   serta probe `obs_source_add_audio_capture_callback` pada setiap source audio OBS native,
   sehingga `Clip FFT`, `Composition FFT`, `External FFT`, dan bar `BandMeter` bekerja real-time.
7. **Modulasi parameter efek (`ModSlider` pada Clip / Layer / Composition effects) ? SELESAI.**
   Setiap `core::Param` pada efek menyimpan `mod_config` (ikut round-trip JSON `.rona`) dan
   dievaluasi setiap frame oleh `core::evaluateEffectChain()` sebelum uniform shader dikirim.
8. **Group panel/effect group** masih placeholder; model `LayerGroup::effects` ada tetapi
   belum dirender.
9. **CEF memory**: satu halaman ±475 MB; tidak ada batas jumlah halaman aktif/reuse.
10. **Files browser**: filter “media only” disembunyikan dan selalu aktif; file non-media
    tidak bisa dilihat tanpa mengubah kode.
11. **Target efek global** (`effectScope_`) bisa membingungkan: setelah menekan Add di
    panel Composition, dobel-klik di Effects menambah ke composition sampai target diubah.

### P2 — polish/UX
12. Resize-fit mereset posisi manual ke tengah; perilaku ini sengaja tetapi perlu opsi
    “fit size only” agar tidak mengejutkan.
13. Zoom/pan monitor tidak tersimpan dan reset saat ganti fit mode.
14. Decks: tombol tambah deck masih disabled; hanya satu deck efektif di UI.
15. ISF dan depth/background-removal effects belum ada.
16. Beberapa dialog (Website/Effects) masih memakai bahasa campur ID/EN.

---

## 4. Optimasi performa — prioritas dan target

### O1. Cache frame statis untuk source Node ? SUDAH DIIMPLEMENTASIKAN
Deteksi graph yang tidak bergantung waktu (Solid, Test Card, Gradient, Image, Checker/
Pattern/Noise speed 0, Text motion none, Hyper Cube speed 0 tanpa BPM sync). Render sekali;
lewati `renderVisual`, alokasi `QImage`, dan `gs_texture_set_image` sampai settings berubah
(`frameDirty`/`textureDirty`). Graph animasi tetap render setiap tick.
**Hasil terukur:** Test Card 101% ? **77%** satu core; Test Card + 6 efek clip 184% ?
**86%**; Lines (animasi) tetap ~119%. Target lanjutan: <50% untuk satu source statis dengan
GPU path (O3).

### O2. Hilangkan render ganda Preview
Saat preview menampilkan clip yang sama dengan output, gambar dari tekstur/canvas yang
sudah ada (crop selection) atau hentikan render preview saat tidak ada interaksi.
**Target:** Studio hemat 30–40% pada source Node.

### O3. Jalur GPU untuk Node (investasi besar)
Ganti raster QPainter/QImage dengan offscreen GPU (QOpenGLFramebufferObject/QRhi atau
`gs_texrender`) untuk node visual. Pertahankan efek Node dalam shader.
**Target:** 60 fps di 1080p untuk 3 layer Node; CPU <150% satu core total.

### O4. Efek: kurangi pass dan alokasi
- Gabungkan efek warna berurutan (Bright.Contrast + Colorize + Delay RGB) menjadi satu
  shader pass.
- Cache uniform/parameter per frame (hindari string signature tiap frame).
- Batasi pass per clip (mis. 4) dan tampilkan biaya di UI.
**Target:** 4 efek di 720p tetap 60 fps; 1080p tidak drop frame.

### O5. HTML/CEF
- Batas maksimum halaman browser aktif + opsi unload saat tidak terlihat.
- Thumbnail/poster tanpa memuat renderer penuh (thumbnail clip sudah still).
- Bridge parameter/BPM/FFT agar halaman bisa menjadi source native-like (bukan sekadar
  iframe visual).
**Target:** satu halaman <250 MB; dua halaman <400 MB.

### O8. UI layout churn ? SELESAI
Akar masalah beban CPU ternyata bukan renderer: thread UI (Qt) memakai ~73% satu core
bahkan pada komposisi kosong. Dua pemicu utama:
- `refreshDockHeaders()` memanggil `setStyleSheet` pada setiap dock yang tidak di-tab. Ini
  me-repolish seluruh subtree widget dan dipicu ulang oleh setiap `LayoutRequest` ?
  termasuk layout yang dibuat oleh `status_->setText` setiap tick.
- Teks status bar di-set 30x/detik dengan string yang berubah (beat), memicu layout terus.
Perbaikan: style judul dock hanya sekali (property `ronaTitleStyled`), daftar `QTabBar`
dipindai sekali per pass, timer header di-debounce 250 ms, status bar dibatasi 10 Hz dan
hanya di-set bila teks berubah. Hasil: komposisi kosong 75% ? **14%**, Test Card statis
100% ? **14%**, Lines animasi 152% ? **46%**, effect-scopes 177% ? **49%**.

### O6. Komposisi/efek idle
- Saat tidak ada layer aktif, tidak ada animasi, dan tidak ada perubahan parameter,
  lewati render canvas + efek dan pakai tekstur terakhir.
- Program canvas hanya saat Studio (sudah), pastikan tidak dirender di Live.

### O7. Audio
- Uji stres 8 layer + clip switch; pastikan tidak ada voice/native leak.
- Gate audio juga saat `clearClip`, `eject`, `remove layer`, media error, dan project close.

---

## 5. Arah pengembangan

> Arah rilis resmi per 25 Des 2026 ada di [roadmap-v0.3-timeline.md](roadmap-v0.3-timeline.md)
> dan [roadmap-v0.2-tasks.md](roadmap-v0.2-tasks.md). Bagian di bawah ini dipertahankan
> sebagai catatan historis analisa 12 Des 2026.

### Fase A — Stabilitas (1–2 minggu)
- Perbaiki race display monitor (bukan timer), audit audio gate di semua jalur.
- Regression test: clip switch audio, preview fit target, composition effect scope,
  preset round-trip.
- Tambah logging/telemetry ringan untuk frame time per source dan per effect.

### Fase B — Performa inti (2–3 minggu)
- O1 static Node cache, O2 preview reuse.
- O4 effect batching + pass budget.
- Profiling UI: tampilkan ms per node/effect di panel (opsional via env).
- Target: 3 layer Node 1080p ≥50 fps di mesin uji; 1 layer ≥60 fps.

### Fase C — Engine GPU (3–4 minggu)
- O3 renderer Node GPU + shader node (blur/warp/feedback) agar katalog Node bisa bersaing
  dengan WebGL tanpa QPainter.
- Bridge HTML: `window.rona` params/BPM/beat/FFT, sehingga HTML source bisa dimodulasi
  seperti source native.

### Fase D — Fitur VJ (paralel)
- Modulasi parameter efek + preset efek user (P).
- Layer group + efek gabungan per-layer (refactor compositor per-layer offscreen).
- Katalog WebGL: Abstract Field, Feedback, glTF Loader, Mandala/Meteaballs/Tunnelines.
- Audio: FFT analyzer nyata, loop/warp, polyphony.
- Decks, depth/background removal (butuh model), thumbnail preset, drag efek ke target.

### Fase E — Polish
- Opsi “fit size only”, persist zoom/pan, layout rasio Resolume, dialog bilingual konsisten,
  panel Group.

---

## 6. Rekomendasi urutan kerja
1. **P0 display + audio gate** (stabilitas).
2. **O1 static Node cache** (perbaikan performa tercepat dengan dampak terbesar).
3. **O2 preview reuse**.
4. **O4 effect batching**.
5. **O3 GPU Node** + bridge HTML.
6. Fitur VJ (group effects, preset efek, WebGL catalog).

Alasan: O1 dan O2 bisa menurunkan beban CPU source Node hingga separuh tanpa mengubah
tampilan; O3 adalah solusi jangka panjang tetapi mahal. Efek batching menjaga agar
penambahan efek tidak langsung menurunkan fps.
