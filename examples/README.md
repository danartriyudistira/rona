> **Status:** fitur Cables sedang diparkir (`src/ui/feature_flags.h`, `kCablesEnabled = false`).
> Project contoh tetap disimpan untuk pengembangan berikutnya; clip Cables lama masih
> dirender, tetapi entry Sources/Editor/plugin disembunyikan.

# Rona examples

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

## `cables-gltf-loader.syntetika`

Contoh integrasi Cables di Rona, memakai patch publik
[GltfLoader Example](https://cables.gl/edit/Wy3aN4) karya `pandur`.

- Satu clip Cables pada Layer 1 / Column 1.
- Project sudah membawa **export HTML** Cables beserta `DamagedHelmet.glb`, `js/patch.js`,
  dan aset lainnya di dalam paket `.syntetika`.
- Jadi contoh ini **offline**: tidak perlu internet dan tidak perlu plugin Cables untuk
  memutar clip.
- Patch `.cables` juga ikut dipaketkan, jadi tombol **Editor** langsung membuka
  `GltfLoader.cables` dengan semua node-nya di Cables Standalone.
- Plugin Cables Standalone dibutuhkan untuk mengedit patch tersebut.

Cara mencoba:

1. Buka file `.syntetika` ini di Rona.
2. Trigger clip `GltfLoader Example` di Layer 1 / Column 1.
3. Preview dan Composition Monitor langsung menampilkan model 3D.
4. Panel **Clip > Virtual Input** menyediakan Scroll, Mouse X/Y, dan tombol klik
   seperti clip HTML; nilainya bisa dianimasikan lewat modulasi.
5. Panel **Clip > Source** menampilkan **Export** ke file HTML yang sudah diekstrak Rona
   ke cache project.

Untuk mengedit patch:

1. Klik **Editor** di panel Clip. Cables Standalone terbuka dengan patch yang sudah
   diekstrak dari project.
2. Edit node, lalu simpan/ekspor ulang ke HTML.
3. Di Rona, **Reload export** memuat ulang hasil ekspor.

Catatan: patch asli menunjuk `DamagedHelmet.glb` di folder
`Visual Asset/GLTF` pada mesin ini. Kalau project dipindah ke mesin lain, buka patch
di Cables dan arahkan ulang port `glb File` ke `GltfLoaderPatch/assets/DamagedHelmet.glb`.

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
