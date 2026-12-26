# Rona examples

## `Rona Demo V020.rona` (default project & benchmark)

Project showcase tunggal dengan **4 layer global** dan **5 halaman (Deck/Page) berbasis
genre musik** — maksimal 4 layer aktif agar ringan. Setiap halaman memakai satu genre yang
sama di semua layer/clip: audio (AV template, wavetable layer instrument, clip instrument)
dan visual (source, generative, VFX, 3D, media, web). Tab halaman ada di bawah grid clip
(`Page 1 · Tech House` … `Page 5 · Gamelan Fusion`).

- **Page 1 · Tech House:** Bassline Generator Tech House, Drum Visual Cyber Grid,
  Euclidean Percussion 808 (AV) + source families (Solid/Gradient/Checker, Lines, Rings,
  Spiral, Text), generative & modular (Parametric 3D, Particle Life, Voronoi & Plexus,
  Metaballs, Reaction Diffusion, L-System, Hyper Cube + MIDI In, graph modular VFX/audio/
  Container), engine 3D (torus PBR + environment, instancer grid, glTF/GLB tertanam,
  blend + mask, animated transform), Media MP4 + pre/post FX, Container pinned params, dan
  musik Layer 4: Wavetable Tech House Stabs + Clip Instruments (Karplus, Drum Synth, Synth,
  Metallic).
- **Page 2 · Acid Trance:** Acid Model-D Tunnel Berlin 303, Berlin Arp Superformula,
  Bouncing Plucks & Ribbon + Static/Strobe/Test Card/Gradient/Lines, Website inline code,
  SVG, Image PNG, WAV loop, Audio Analyzer, Media, 3D, dan Wavetable Trance Pluck Arp +
  Clip Instruments.
- **Page 3 · Dubstep:** Wavetable Sub Bass Cyber Reese, Bassline Generator Dubstep, Drum
  Visual Industrial + generative/3D/media, dan Wavetable Dubstep Growl (envelope wave_pos/
  warp/cutoff) + Drum Synth/Synth/Metallic Clip Instruments.
- **Page 4 · Drum & Bass:** Bassline Generator Drum & Bass, Euclidean Percussion Tribal,
  Drum Visual Industrial, generative, 3D, Website/SVG/Image, dan Wavetable DnB Stabs +
  Clip Instruments.
- **Page 5 · Gamelan Fusion:** Euclidean Gamelan Pelog Bronze & Tibetan Mandala, Bouncing
  Plucks, generative, 3D, Website/SVG/Image/Audio Analyzer/Container, dan Wavetable Gamelan
  Plucks + Metallic/Karplus/Drum Synth/Synth Clip Instruments.
- **Sistem (global):** 4 layer (AV Scene/Base + layer effect + dashboard modulation untuk
  G6 crossfade; Visual FX; 3D/Media/Web; Top/Wavetable + Clip Instruments), 6 audio FX
  layer (pumper, transient shaper, stutter, granulator, reverb, multitap delay), 2 audio
  bus, layer groups, master audio FX, clip/layer/composition effects, Dashboard panel
  (rotary/matrix/piano monitor), dan Deck/Page tabs.

Project ini dibundel ke aplikasi sebagai **project default** saat instalasi baru
(dibuka otomatis sekali pada launch pertama, disalin ke `Documents/Rona`) dan dipakai
sebagai bahan benchmark: `scripts/benchmark-macos.sh` (macOS/Linux) atau
`scripts/benchmark.ps1` (Windows). Regenerasi deterministik:
`rona-demo-project --out "library/projects/Rona Demo V020.rona"` (aset kecil di
`tools/demo_assets/`).

## `effect-scopes.rona`

Satu clip Test Card dengan efek di tiga scope sekaligus:

- **Clip**: Blur radius 3.
- **Layer**: Bright.Contrast mono (berlaku untuk clip apa pun di layer itu).
- **Composition**: Bloom + Colorize (pass terakhir di atas seluruh komposisi).

Panel Clip, Layer, dan Composition masing-masing punya section **Effects**; tombol
**Add effect...** di sana menetapkan target, lalu dobel-klik efek di tab Effects.

## `effects.rona`

Enam clip Test Card di satu layer, masing-masing memakai satu efek clip:

- Color Punch (Bright.Contrast), Blur Wide, Bloom Subtle, Displace, Delay RGB, Colorize.
- Pilih clip, buka tab **Effects** di kanan, dobel-klik efek lain untuk menambah; rantai efek
  dan slider-nya ada di section **Effects** pada panel Clip.
- Bypass lewat checkbox di kartu efek, atur urutan dengan tombol panah, hapus dengan x.

## `video-sources.rona`

Empat generator native di satu layer (kolom 1-4), mengikuti gaya browser source Resolume:

- **Lines** (45/90 derajat, count, thickness) - node `pattern`.
- **Checker** - node `checker`.
- **Test Card** - node `testcard` (bars, grid, lingkaran, label resolusi).
- **Strobe** - node `strobe`, fase mengikuti beat project.
- Canvas contoh 1920x1080, tetapi clip disimpan 1280x720: saat dibuka RONA menaikkan
  ukuran source ke resolusi composition (tanpa upscale) dan Clip panel menampilkan
  1920x1080.

Buka tab **Sources**: family yang sama (Solid Color, Gradient, Checker, Lines, Rings,
Spiral, Test Card, Strobe, Static, Text) bisa dipakai langsung, lengkap dengan preset.
Tombol **Save as preset...** di panel Clip menyimpan graph ke **MY SOURCES**.

## `website-code.rona`

Contoh sumber **Website** mode kode (HTML/CSS/JS di dalam project, tanpa file di disk).

- Satu clip Website pada Layer 1 / Column 1 dengan jam besar dan `console.log`.
- Buka Source > **Settings**: tab **Code** berisi tiga editor (HTML, CSS, JS), tab
  **URL / File** tetap tersedia untuk halaman eksternal.
- **Live** menerapkan perubahan 450 ms setelah berhenti mengetik; **Run** (Ctrl+Enter di
  editor) memuat ulang sekarang. Halaman disajikan dari memori lewat server lokal Rona
  (`/code/<token>`), jadi tidak ada file sementara.
- **Console** di bawah editor menampilkan `console.log`, warning, dan error halaman.


## `svg-live.rona`

Dua clip sumber **Nodes** dengan node **SVG** di Layer 1 / Column 1-2:

- **SVG Circle** — dokumen SVG bawaan node (latar `#101314`, lingkaran mint bergaris pink).
- **SVG Bars** — empat bar warna + teks, untuk menguji `fit = contain` dan rendering `QSvgRenderer`.

Cara mencoba:

1. Buka `examples/svg-live.rona`, lalu launch Column 1 atau 2.
2. Untuk mengedit live: buka Node Editor clip tersebut, pilih node SVG, klik **Edit SVG** —
   Rona menulis dokumen ke `node-<id>.svg` (macOS: `~/Library/Application Support/Rona/Rona/svg-live/`)
   dan menjalankan jembatan SVG-Edit (`scripts/launch-svg-live.sh` di Mac, `launch-svg-live.ps1` di
   Windows). Simpan perubahan di SVG-Edit dan frame Rona ikut berubah.
3. Kalau SVG-Edit belum terpasang di Mac, jalankan `scripts/setup-svg-editor-macos.sh` sekali.
