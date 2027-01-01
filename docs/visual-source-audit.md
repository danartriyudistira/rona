# Audit Visual Source & Potensi Audio (pra-node-baru)

Tanggal: 31 Des 2026 (di atas v0.2.11, commit `dbdbad8`)
Sifat: audit statis kode — spesifikasi node, implementasi renderer, jalur modulasi, dan
mekanisme cache. Belum termasuk profiling on-device; kelas biaya adalah perkiraan
struktural dari kompleksitas render per frame.

## 1. Ringkasan eksekutif

- Ada **20 Visual Source tampil** di kategori `VisualSource` (termasuk `media.video`,
  `media_clip`, dan `particle_life`), plus **5 spesifikasi legacy/tersembunyi** di modul
  source (`solid`, `gradient`, `checker`, `particle_morph`, `audio_ribbon`) dan 4 node
  pipeline partikel lama yang juga disembunyikan.
- Node yang sudah memenuhi prinsip **ringan + kaya**: `pop_pattern`, `lsystem`,
  `parametric_3d`, `voronoi`, `hypercube`, `pattern`, `text`, `reaction_diffusion`,
  `metaballs` (classic). Semuanya analitik/vektor atau sub-grid kecil, bukan simulasi
  penuh-resolusi.
- **Kandidat perbaikan sebelum node baru** (tanpa menambah node):
  1. `audio_analyzer` masih merender tekstur penuh walau hanya output `frequency` (Float)
     yang dipakai — pemborosan saat dijadikan modulator.
  2. Sumber generatif baru (`pop_pattern`, `lsystem`, `parametric_3d`, `voronoi`,
     `metaballs`, `reaction_diffusion`) tidak masuk daftar static-cache saat `speed == 0`;
     preset diam selalu dianggap dinamis dan dirender ulang tiap frame.
  3. `audio_ribbon` sudah punya implementasi live-waveform + input `audio`/`amp`, tapi
     masih `hidden` — kandidat re-enable setelah test/perf, bukan node baru.
  4. Slot tekstur warna (`pop_pattern`) belum dibagikan sebagai helper ke node vektor lain
     (`pattern`, `shape`, `lsystem`, `parametric_3d`).
  5. `reaction_diffusion` sebenarnya field analitik mirip Turing, bukan simulasi Gray-Scott
     sejati; nama/preset perlu diluruskan atau nanti di-upgrade.
- **Kandidat node baru ringan** setelah perbaikan di atas: `Truchet / Flow Tiles`,
  `Moiré / Interference`, dan `Fractal Shards / Recursive Polygon` — semuanya vektor
  stateless, O(N) dengan N kecil, 5–7 parameter Float (otomatis jadi port modulasi), plus
  slot tekstur bila perlu. Hindari menambah varian baru dari sumber yang sudah ada.

## 2. Arsitektur yang menentukan biaya & audio

- **Auto-port Float**: `visualNode()` otomatis mengubah *setiap* parameter `Float` menjadi
  port input `Float`. Parameter Choice/Color/Bool/Text **tidak** otomatis bisa dimodulasi.
- **Cara modulasi (`evalParam`)**:
  - `FFT Audio` / `Time Slider` dengan `drive = direct`: nilai 0..1 memetakan **seluruh**
    rentang parameter `[min, max]`.
  - `LFO` / `Envelope` / `Audio Analyze` / `Math`: aditif terhadap nilai base sebesar
    `±28%` rentang parameter.
- **Cache & skip**:
  - Hanya node visual yang *reachable* dari `output` yang dirender (preview editor tetap
    merender semua kartu).
  - Node visual statis + semua input (termasuk kabel Float) statis di-cache per frame.
    `nodeIsDirectlyTimeDependent()` menentukan status ini; tipe yang tidak terdaftar
    dianggap selalu dinamis.
  - `shape`/`pattern` yang hanya menyuapi `transform` digambar langsung di ruang vektor
    (tanpa rasterisasi antara); `pureVectorFinal` juga mempertahankan ketajaman.
  - Sub-grid: `reaction_diffusion` `width/6` (maks 220×130), `metaballs` `width/5`
    (maks 240×140), lalu di-upscale ke kanvas.
- **Biaya dominan**: semua source menyelesaikan `QImage` penuh via `QPainter` CPU lalu
  di-upload; yang membedakan adalah jumlah operasi gambar per frame (primitif vektor vs
  loop per-piksel vs simulasi O(n²)).

## 3. Inventaris Visual Source tampil

Kelas biaya: **A** = sangat ringan (O(1)/primitif kecil, cache-able), **B** = ringan–sedang
(vektor ratusan–ribuan primitif atau loop sub-grid kecil), **C** = berat (simulasi/loop
besar; batasi parameter).

| Node | Mode / bentuk | Biaya | Kekayaan visual | Potensi audio (parameter Float paling berdampak) | Catatan |
|---|---|---|---|---|---|
| `pop_pattern` | 5 mode pola pop-art + 3 slot warna solid/tekstur | B (vektor; `seigaiha` density tinggi paling banyak arc) | **Sangat tinggi** — satu node banyak komposisi | `density`, `warp`, `angle`, `speed`, `seed`; slot tekstur bisa diisi tekstur `audio_analyzer` | Sudah paling dekat target "ringan & kaya"; perlu LOD density ekstrem |
| `lsystem` | fractal_tree, lightning_arc, crystal_snowflake, gielis_supershape | B (cabang rekursif ≤ ~768 stroke) | **Tinggi** | `growth`, `angle`, `symmetry`, `line_width`, `speed` | Sangat responsif untuk Envelope/onset→`growth` |
| `parametric_3d` | torus_knot, gerstner_ocean, mobius_strip, supershape_3d | B (kurva wireframe + grid 18×18) | **Tinggi** | `morph`, `scale`, `rot_x`, `rot_y`, `p_wind`, `q_wind`, `speed` | `morph`/`scale` sudah jadi port eksplisit; cocok low/mid |
| `voronoi` | plexus_voronoi, voronoi_cells, plexus_only, delaunay_mesh | B (≤64 titik, pasangan O(n²) ~2k, garis dibatasi `reach`) | Tinggi | `pulse` (direct), `reach`, `points`, `line_width`, `speed` | Plexus paling bersih di `points` ≤ 32–40 |
| `hypercube` | proyeksi 4D wireframe/faces/glow | B (proyeksi 4D, jumlah edge kecil) | Tinggi (ikonik) | 13 port: `rot3d_*`, `hyper_*`, `scale`, `distance`, `glow`, `face_alpha`, `line_width` | `bpm_sync` built-in; static-cache sudah benar saat `speed=0` |
| `pattern` | lines, rings, spiral | A/B (≤96 primitif; fast-path vektor) | Sedang (tinggi bila dikomposisi `transform`/`cloner`/`kaleidoscope`) | `count` (aditif), `thickness`, `angle`, `spacing`, `speed`, `backdrop_opacity` | Modulasi langsung `count` mudah mentok; pakai additive/LFO |
| `shape` | circle, rect | A (1 primitif, fast-path vektor) | Rendah sendiri; tinggi sebagai bahan FX | `size` | Bahan untuk `cloner`, `kaleidoscope`, `comic_ink`, `transform` |
| `text` | teks + 8 motion (stagger, typewriter, wave, jitter, marquee, flip, orbit) | A/B (glyph vektor; cache saat motion none) | Sedang–tinggi | `size`, `weight`, `tracking`, `speed`, `stagger`, `amount` | Motion berbasis watak; audio→`amount`/`speed` halus |
| `reaction_diffusion` | 4 preset field analitik Turing-like | B (sub-grid ≤220×130, beberapa trig/piksel) | Tinggi (organik/cells) | `feed`, `kill`, `scale`, `sharpness`, `speed` | Bukan simulasi RD sejati; nama perlu diluruskan |
| `metaballs` | classic, liquid_chrome, ink_splatter, chrome_splatter | B (sub-grid ≤240×140 × ≤14 blob; chrome paling mahal karena trig tambahan) | **Tinggi** | `pulse`, `spread`, `radius`, `threshold`, `blobs`, `speed` | Batasi `blobs`/gaya chrome untuk layer banyak |
| `noise` | tile noise 256px + tint multiply | A (brush tile) | Rendah–sedang | `scale`, `speed` | Paling berguna sebagai tekstur hiasan (`color_map`, blend, slot tekstur) |
| `color_field` | solid, gradient, checker | A | Rendah | `angle`, `cells`, `offset`, `speed` | Pengganti resmi `solid`/`gradient`/`checker` |
| `strobe` | flash beat-locked | A | Rendah (timing layer) | `division`, `duty`, `fade` | Audio tidak perlu; sinkron beat/transport |
| `testcard` | cached test image | A (statis) | Rendah | — | Kalibrasi; biaya frame nol |
| `audio_analyzer` | bars, octave, line, radial + output Float `frequency` | A/B (≤96 band) | Rendah–sedang sebagai visual; **tinggi sebagai driver** | 10 port Float; output `low/low_mid/mid/high/level` | Render tekstur tetap jalan walau hanya Float yang dipakai (lihat §6) |
| `particle_life` | simulasi Particle Life mandiri | **C** (O(n²) partikel, count ≤1600; default 800) | **Sangat tinggi** | `speed`, `force_scale`, `damping`, `glow`, `size` | Bukan node ringan; perlu spatial grid/kapasitas lebih rendah untuk banyak layer |
| `media.video` / `media_clip` | media eksternal | Eksternal (decode/OBS) | Dari aset | timing/opacity ke media | Bukan generatif |
| `image` / `svg` | aset gambar/vektor | A/B (draw/cache aset) | Dari aset | `svg.opacity` (Float) | Sumber tekstur/palet |

### Spesifikasi tersembunyi / legacy

| Node | Status | Alasan / peluang |
|---|---|---|
| `solid`, `gradient`, `checker` | hidden | Legacy yang tetap dimuat untuk proyek lama; sudah digabung ke `color_field` |
| `particle_morph` | hidden | Renderer particle pipeline lama, belum siap |
| `audio_ribbon` | hidden | Implementasi sudah ada (`ribbon_3d`, `lissajous_xy`, `harmonic_waves`, input `audio`/`amp`, live wave) dan vektor ringan-menengah; kandidat **re-enable**, bukan node baru |
| `particle_render`, `points_generator`, `particle_simulate`, `orbit_camera` | hidden | Pipeline partikel lama menunggu backend GPU |

## 4. Audit jalur audio untuk komposisi visual

### Driver modulasi (tanpa kabel audio, ringan)

| Node | Keluaran | Perilaku | Pakai terbaik |
|---|---|---|---|
| `fft_audio` | Float | `master`/`clip`, band `low/mid/high/full`, `direct/trigger/gate`, attack/decay | **Driver utama**; `direct` memetakan band ke seluruh rentang 1 parameter, `trigger` untuk kick/onset |
| `audio_analyzer` | Texture + Float `frequency` | Band `low/low_mid/mid/high/level`, smoothing/peak/gradient | Bila butuh visual spektrum sekaligus modulator; pakai `fft_audio` bila hanya modulator |
| `lfo` | Float | sine/saw/square, rate/depth | Gerak lambat kontinu (angle, rotasi, speed) |
| `envelope` | Float | ADSR berulang per `beats` | Aksen rhythmic tanpa audio engine |
| `time_slider` | Float | ramp/pingpong/sine/square, sync beats/seconds, direct/modulate | Animasi terukur satu parameter |
| `timer` | Float | seconds/beats/pingpong | Fase/waktu linear |
| `math_op` | Float | add/sub/mul/div/pow/min/max/sin/cos/fract/sqrt/negate | Scale/quantize/clamp hasil FFT sebelum masuk parameter ekstrem (mis. `count`, `density`) |

### Driver dari lane audio (perlu kabel `Audio`)

- `audio_analyze`: band `onset/sub_bass/mid/high/rms` → Float; pembungkus langsung sinyal
  audio clip/instrumen.
- Instrumen dengan output `env` (envelope per not): `drum_player`, `synth`, `drum_synth`,
  `karplus_strong`, `model_d`, `metallic`, `wavetable`, `clip_instrument`; `bassline_generator`
  punya `mod` Float + MIDI.
- FX dengan `env`: `granulator`, `stutter`, `pumper`, `transient_shaper`.
- FX visual audio-reactive: `audio_displace` (input `audio` + Texture, mode
  `scanline_displace`, `radial_shockwave`, `radial_eq_bars`, `waterfall_spectrum`).
- `audio_ribbon` (hidden) menerima `audio` dan `amp`, mencampur live wave.
- `oscillator` / `audio_noise` hanya keluaran Audio (tanpa Float env); perlu dianalisis
  lewat `audio_analyze` atau masuk ke `audio_ribbon`/`audio_displace`.

### Catatan penting perilaku `direct`

Karena `fft_audio` mode `direct` mengisi rentang penuh `[min,max]`, kabel langsung ke
parameter berskala besar rawan "meledak" (contoh `pattern.count` 1..96 atau
`pop_pattern.density` 2..48 akan melompat penuh mengikuti band). Pola aman:
- Untuk parameter 0..1 (`warp`, `pulse`, `morph`, `growth`, `angle` yang normal): direct
  boleh, atau additive bila ingin nilai base tetap dominan.
- Untuk parameter berskala besar: lewat `math_op` (multiply/scale/min/max) dulu, atau pakai
  `lfo`/`envelope` yang aditif ±28%.

## 5. Peta "audio potential" per source (rekomendasi mapping)

| Source | Low / Sub | Mid | High | Onset / Trigger |
|---|---|---|---|---|
| `pop_pattern` | `density` (via math) atau `angle` | `warp` (direct) | `speed` (aditif) | `seed` (lompat pola) |
| `lsystem` | `angle` | `growth` | `line_width` | `growth` (direct via envelope) |
| `parametric_3d` | `morph` (direct) | `scale` | `rot_y`/`rot_x` | `scale` |
| `voronoi` | `pulse` (direct) | `reach` | `speed` | `points` (via math) |
| `metaballs` | `pulse` (direct) | `spread` | `radius` | `speed` |
| `reaction_diffusion` | `scale` | `feed` | `kill` | `speed` |
| `hypercube` | `hyper_x`/`hyper_y` | `scale`/`glow` | `rot3d_y` | `speed`/`bpm_sync` |
| `pattern` | `thickness` | `angle` | `speed` | `offset`/`spacing` |
| `shape` | `size` | — | — | `size` |
| `text` | `tracking` | `amount` | `speed` | `stagger` |
| `noise` | `scale` | — | `speed` | — |
| `color_field` | `angle` | `cells` (via math) | `speed` | `offset` |
| `audio_analyzer` | native band output → ini driver | | | |
| `particle_life` (berat) | `speed` | `force_scale` | `glow` | `damping` |

Synergy khusus: tekstur `audio_analyzer` dapat langsung masuk ke `pop_pattern`
(`color_a_tex`/`color_b_tex`/`color_c_tex` dengan mode `texture`) sehingga pola pop-art
mewarisi spektrum/energi secara visual tanpa node baru.

## 6. Temuan & prioritas sebelum membuat node baru

### P0 — perbaikan existing (dampak besar, risiko kecil)

1. **`audio_analyzer` modulation-only skip.** Saat tekstur output tidak dikonsumsi dan
   hanya port `frequency` yang dipakai, lewati rendering spektrum (tetap hitung
   `floatOutput`). Hemat CPU tanpa mengubah tampilan.
2. **Static-cache untuk sumber generatif.** Tambahkan `pop_pattern`, `lsystem`,
   `parametric_3d`, `voronoi`, `metaballs`, `reaction_diffusion` ke
   `nodeIsDirectlyTimeDependent()` dengan aturan `speed == 0` (ikuti pola `pattern`/`noise`/
   `hypercube`). Preset diam/diam-dipreview tidak dirender ulang tiap frame.
3. **Re-enable `audio_ribbon`.** Hapus `hidden`, tambah test render/preview dan pastikan
   LOD `layers`/`steps` aman. Ini memberi node audio-reactive vektor ringan tanpa node baru.
4. **LOD/guard kepadatan.** `pop_pattern` mode `seigaiha_waves` pada `density` 36
   menghasilkan ribuan arc; batasi/adaptifkan jumlah baris-kolom berdasarkan resolusi.
   `metaballs` chrome: pertimbangkan mode shading lebih murah pada `blur/glow` tinggi.
5. **Helper slot tekstur bersama.** Angkat `slotBrush`/mode `solid|texture` dari
   `pop_pattern` ke modul visual bersama; pakai di `pattern`, `shape`, `lsystem`,
   `parametric_3d` agar satu node bisa memakai palet tekstur dari node lain.

### P1 — kandidat node baru yang lolos syarat "ringan & kaya"

| Kandidat | Bentuk | Biaya | Kenapa ringan & kaya | Parameter Float kunci (audio) |
|---|---|---|---|---|
| **Truchet / Flow Tiles** | Grid ubin busur/garis Truchet dengan field arah/warp; mode `truchet_arcs`, `truchet_lines`, `maze_weave` | A/B — vektor, ≤ ~900 arc garis | Pola tak terbatas dari aturan lokal sederhana; tajam di semua resolusi; 3 warna + slot tekstur | `cells`, `bias`, `twist`, `warp`, `line_width`, `speed` |
| **Moiré / Interference** | Dua/kombinasi grid radial + linear yang berinterferensi (XOR/plus); mode `linear_moire`, `radial_beat`, `grid_beat` | A/B — vektor/analytic tanpa per-piksel penuh | Efek optik sangat kaya dari sedikit garis; sangat responsif terhadap phase/frekuensi audio | `freq_a`, `freq_b`, `phase`, `rotation`, `warp`, `contrast` |
| **Fractal Shards / Recursive Polygon** | Subdivisi poligon rekursif (segitiga/segilima) dengan rotasi/skala per level; mode `shards`, `koch_flake`, `pinwheel` | B — kedalaman dibatasi (≤6), vektor | Bentuk kompleks dari geometri sederhana, seed mengubah struktur | `depth`, `growth`, `twist`, `spread`, `line_width`, `speed` |

Catatan: sebelum menambah ketiganya, pastikan (1) audit `P0` selesai, (2) tiap node punya
minimal 5 parameter Float bermakna, (3) test render + preview PNG seperti `pop_pattern`,
(4) preset Source Family yang mengombinasikan dengan `comic_ink`/`transform`/`blend`.

### P2 — hindari / tunda

- Menambah node per-piksel penuh resolusi (shader CPU) — berat di 1080p multi-layer.
- Menambah varian `pop_pattern`/`pattern`/`shape` baru tanpa berbagi mesin yang sama.
- `particle_life` untuk banyak layer; optimalkan dulu (spatial hash/grid, batas count)
  sebelum dijadikan rekomendasi utama.
- Mengganti `reaction_diffusion` menjadi simulasi Gray-Scott penuh resolusi tanpa sub-grid
  dan batas iterasi — akan langsung menjadi kelas C.

## 7. Kesimpulan

Ekossistem Visual Source sudah punya inti node ringan-bernilai-tinggi: `pop_pattern`,
`lsystem`, `parametric_3d`, `voronoi`, `hypercube`, `pattern`/`text`/`shape`, serta
`reaction_diffusion`/`metaballs` di sub-grid. Jalur audio untuk memodulasi semuanya sudah
tersedia lewat auto-port Float + `fft_audio`/`lfo`/`envelope`/`audio_analyze`/env instrumen.

Langkah paling menguntungkan berikutnya bukan menambah node baru, melainkan:
**audit-skip `audio_analyzer` → static-cache sumber generatif → re-enable `audio_ribbon` →
helper palet tekstur bersama → baru tambah 1–2 node vektor baru (Truchet/Moiré) dengan
resep audio per-source di atas.**
