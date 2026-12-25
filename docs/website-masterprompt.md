# MASTER PROMPT — DIVISI WEBSITE: Migrasi Landing Syntetika Engine → RONA

> **Serahkan seluruh dokumen ini ke divisi website / agen yang mengerjakan repositori
> situs.** Sifatnya instruksi kerja yang mengikat: ruang lingkup terkunci, fakta teknis
> sudah diverifikasi, dan kriteria penerimaan ada di bagian 9.
>
> **Repo target:** `syntetikaproject/syntetikaproject.github.io` (branch `main`, GitHub Pages)
> **URL live:** https://syntetikaproject.github.io/
> **Tanggal brief:** 25 Desember 2026

---

## 0. PERAN & TUJUAN

Kamu adalah engineer web yang mengelola situs statis **Syntetika Project**
(`syntetikaproject.github.io`). Saat ini halaman utamanya adalah landing page
**Syntetika Engine**. Produk itu **dihentikan dan diarsipkan**; penerusnya adalah
**RONA** — Live VJ Mixer open source (GPL-3.0) dari penulis yang sama
(`github.com/danartriyudistira/rona`).

**Tujuan tugas ini:**

1. Mengubah halaman utama menjadi **landing page RONA** yang jujur, akurat, dan rapi.
2. Memindahkan seluruh jalur unduhan, tautan repo, dokumentasi, dan kredit ke RONA.
3. **Mempertahankan layout, struktur, dan gaya desain situs yang sudah ada persis apa
   adanya** — yang berubah hanya konten, tautan, dan aset gambar (jangan redesign, jangan
   restyle, jangan ganti stack).
4. Menyisakan **tepat satu tautan arsip** ke Syntetika Engine (rilis stabil terakhir
   v1.0.2). Tidak perlu membuat halaman arsip terpisah.

> **ATURAN MUTLAK — TAMPILAN TIDAK BERUBAH.** Ini adalah *content & link swap*, bukan
> redesign. Layout, urutan & jumlah seksi, grid, ukuran kartu, tipografi, palet warna,
> ikon, animasi, kanvas dekoratif, dan breakpoint responsif **harus sama** dengan situs
> sekarang. `css/engine.css` dan `js/engine-visual.js` idealnya **tidak disentuh sama
> sekali**. Detail di §5 dan uji non-regresi di §7C.

---

## 1. BATAS KERAS (SCOPE TERKUNCI)

**Boleh diubah** (di repo `syntetikaproject/syntetikaproject.github.io`):

- `index.html` — hanya isi teks/atribut; markup & kelas CSS tetap
- `css/engine.css` — **idealnya tidak diubah sama sekali** (lihat §5; jangan restyle)
- `js/engine.js` — tetap nama file; cukup ubah isi (API, filter, pemilih aset, hook)
- `js/engine-visual.js` — **tidak diubah** (kanvas dekoratif dipertahankan)
- `images/rona/…` (aset baru), `images/engine/…` (boleh diganti/dihapus bila tidak
  direferensikan lagi)
- `README.md` situs, `sitemap.xml`, `robots.txt`, `404.html` (teks/URL saja)
- `js/blog.js` hanya bila benar-benar diperlukan (mekanisme Journal tidak berubah)

**DILARANG disentuh tanpa izin eksplisit:**

- `editor/` (Syntetika Shader Editor — aplikasi terpisah, tidak terkait tugas ini)
- Repositori produk `danartriyudistira/rona` dan `danartriyudistira/syntetika-engine`
  (tugas produk, bukan tugas situs)
- `LICENSE` situs, `assets/Danar Syntetika Profile.pdf`, `images/performance.jpg`
- Struktur mekanisme Journal (fetch issues dari repo situs) — tetap seperti sekarang

**DILARANG secara mutlak:**

- **Mengubah layout atau gaya desain** — tema/warna, font, grid, spacing, ukuran kartu,
  border/radius/shadow, ikon, animasi, urutan atau jumlah seksi, kelas CSS `eng-`,
  breakpoint responsif. Termasuk niat "sekalian merapikan" atau "sedikit improve tampilan".
- Menambah atau menghapus seksi, kartu, tombol, tab, atau elemen dekoratif.
- Menambah library/framework CSS/JS baru, build step, bundler, atau dependency npm.
- Menambah analytics, telemetry, pixel, atau script pihak ketiga baru.
- Mengarang URL aset, versi, ukuran file, atau klaim fitur yang tidak ada di RONA.
- Memasang token/secret/kredensial apa pun di repo.
- Menghapus atau memindahkan rilis/aset Syntetika Engine di GitHub.

---

## 2. FAKTA REPO SITUS (jangan menebak — ini hasil audit)

Repo: `syntetikaproject/syntetikaproject.github.io`, branch `main`, GitHub Pages,
lisensi GPL-3.0, **HTML/CSS/JS statis tanpa build**. Jalankan lokal dengan
`python3 -m http.server 8000`.

```
index.html          # landing Syntetika Engine (hero, showcase, features, performance,
                    # download, about, footer; ~35 KB)
404.html
artwork.html / contact.html / lab.html / projects.html   # redirect stub ke "/"
blog/               # stub
editor/             # Syntetika Shader Editor (terpisah — jangan disentuh)
css/style.css       # reset, skip link, focus, back-to-top
css/engine.css      # gaya landing (prefix kelas "eng-")
css/blog.css        # tipografi body post di modal Journal
js/engine.js        # subnav scrollspy, reveal, release fetch + render, journal, modal
js/engine-visual.js # Canvas 2D dekoratif (hero waveform terrain + flow field)
js/blog.js          # fetch open issues repo situs + markdown renderer aman
js/script.js, js/artwork.js, dll.  # sisa halaman lama
images/engine/      # screenshot Engine + favicon
images/performance.jpg
assets/Danar Syntetika Profile.pdf
robots.txt, sitemap.xml, README.md, AGENTS.md
```

**Perilaku `js/engine.js` saat ini (yang harus diubah):**

- `RELEASE_API = 'https://api.github.com/repos/danartriyudistira/syntetika-engine/releases?per_page=8'`
- Cache `sessionStorage` key `syntetika_engine_releases_v2`, TTL 10 menit.
- **Filter rilis:** hanya `!release.draft && !release.prerelease` (stable saja).
- **Pemilih aset:**
  - Windows: cari `.exe` dengan `x64|amd64`, fallback `.exe` `setup`, fallback `.exe`.
  - macOS: cari `.dmg` dengan `arm64|aarch64`, fallback `.dmg`.
- Menulis ulang: `href` pada `[data-download="windows"]` / `[data-download="macos"]`,
  teks `[data-engine-version]`, ukuran `[data-engine-size="windows|macos"]`, panel
  rilis `[data-release]` (versi, tanggal, release notes Markdown subset aman, tautan
  "Full release notes", daftar "Previous releases").
- Fallback: bila API gagal/limit, tombol tetap memakai `href` statis di HTML.
- Journal: `js/blog.js` mengambil **open issues** dari repo situs
  (`syntetikaproject/syntetikaproject.github.io/issues`); tetap dipertahankan.
- Bahasa: copy utama **Inggris**; meta description dan sebagian catatan **Indonesia**.
  Pertahankan pola dwibahasa ini.

**Layout & desain yang TIDAK boleh berubah (dipertahankan 100%):** tema gelap `#050705`,
aksen hijau mint, font Space Grotesk (display) + Inter (body) + IBM Plex Mono (meta),
seluruh kelas prefix `eng-` dan nama kelasnya, urutan & jumlah seksi (`hero → showcase →
features → performance → download → about → journal → footer`), jumlah kartu (3 fitur,
2 platform), grid & lebar kolom, spasi, ukuran font, radius/border/shadow, ikon SVG yang
sudah ada, animasi reveal `[data-reveal]`, kanvas dekoratif `engine-visual.js`,
`prefers-reduced-motion`, skip link, fokus keyboard, heading hierarkis, `aria-label`
pada tombol ikon.

---

## 3. FAKTA PRODUK RONA (sumber kebenaran konten)

Repo: `https://github.com/danartriyudistira/rona` — branch `main`, lisensi **GPL-3.0**,
deskripsi: *"Rona - realtime visual composition / VJ workstation"*.
Docs: `https://github.com/danartriyudistira/rona/tree/main/docs`
Releases: `https://github.com/danartriyudistira/rona/releases`
Screenshot utama: `docs/assets/rona-screenshot.png` (salin ke `images/rona/`).

**Status:** `v0.1.0 — Early Alpha` (rilis 23 Des 2026, ditandai **pre-release** di GitHub).
Format proyek `.rona`, node graph, dan perilaku ClipGraph masih bisa berubah.

**Aset rilis saat ini (v0.1.0, dari GitHub API):**

| Aset | Platform | Ukuran | Keterangan |
|---|---|---:|---|
| `Rona-v0.1.0-win64.zip` | Windows x64 | 342.533.202 B (~327 MB) | ZIP portabel, ekstrak → jalankan `rona.exe` |
| `Rona-v0.1.0-macos-arm64.dmg` | macOS Apple Silicon | 262.526.528 B (~250 MB) | DMG, drag `Rona.app` ke Applications |
| `Rona-v0.1.0-macos-arm64.zip` | macOS Apple Silicon | 254.857.036 B (~243 MB) | ZIP alternatif |
| `*.sha256` | — | — | checksum; **jangan tampil sebagai tombol** |

**Pola nama aset yang akan datang** (dipakai pemilih aset):
`Rona-v<versi>-win64.zip`, `Rona-v<versi>-macos-arm64.dmg`,
`Rona-v<versi>-macos-arm64.zip`, `…sha256`.

**Kebutuhan sistem (tulis apa adanya):**

- Windows 10/11 64-bit; CPU dengan **AVX2** (build Release resmi; CPU lama perlu build
  sendiri `-DRONA_NATIVE_OPT=OFF`); RAM min 8 GB (16 GB disarankan); GPU dengan
  **Direct3D 11**; opsional penerima Spout2 + device audio/MIDI.
- macOS **13+**, **Apple Silicon (arm64)**, Metal. Build lisensi **ad-hoc signed, belum
  notarized** → saat pertama: klik kanan `Rona.app` → **Open** (atau System Settings →
  Privacy & Security → **Open Anyway**). Windows: belum ditandatangani → SmartScreen
  **More info → Run anyway**.
- **Belum ada installer otomatis** (Windows = ZIP portabel, macOS = DMG/ZIP).

**Fitur nyata RONA yang boleh ditulis (dari README repo):**

- **Clip grid & trigger:** sel clip, trigger kolom `1`–`9`, klik cell, eject layer
  lewat cell kosong.
- **Preview & Program monitor:** Live dan Studio + `Take`.
- **Media video/audio:** trim, cue point, loop, speed, pitch, arah playback, time-stretch.
- **Convert to HAP:** MOV HAP Q / HAP untuk trim, warp, dan reverse yang stabil (klik
  kanan clip / file di panel Files).
- **Audio:** volume, pan, mute/solo layer, audio bus, mixing beberapa lane `media.audio`.
- **Node Editor:** graph visual/audio/MIDI, preview node, undo/redo, copy/paste, palette
  `Tab`, *Convert to Node*; modul 3D (mesh primitive, glTF/GLB, PBR lite, animasi) —
  backend Metal di macOS, Direct3D 11 di Windows.
- **Website/browser source (CEF)** dan **host VST3/VST2** (macOS; tersedia di build
  macOS — jangan klaim Windows bila ragu).
- **Efek:** shader efek clip/layer/composition + modulasi.
- **Kontrol live:** MIDI, Dashboard, OSC/Resolume Link, MCP lokal.
- **Output:** monitor layar penuh, multi-output; **Spout2** di Windows, **Syphon** di macOS.
- **Proyek `.rona`:** paket proyek + media, autosave, recovery, crash log.

**JANGAN mengklaim (itu milik produk lain / belum ada):**

- Jangan sebut Nota, openVJ, DAW, Arrangement, atau beat-synced launch.
- Jangan sebut **timeline/arrange** — itu rencana v0.3, belum ada di aplikasi.
- Jangan sebut **projection mapping** — belum ada di RONA.
- Jangan sebut installer, auto-update, code signing/notarized, atau status "stable".
- Jangan menyalin angka/performa/klaim dari landing Syntetika Engine lama.

**Lisensi & kredit footer (ganti total dari teks Engine):**

- RONA: **GPL-3.0** — `https://github.com/danartriyudistira/rona/blob/main/LICENSE`.
- Komponen pihak ketiga yang dibundel/dipakai: **OBS Studio, Qt 6, FFmpeg, Chromium
  Embedded Framework (obs-browser), Bungee, Eigen, PFFFT, Spout2, Syphon** — rincian
  di `https://github.com/danartriyudistira/rona/blob/main/THIRD_PARTY_NOTICES.md`.
- Sample drum 808: dari **Syntetika Engine → Bespoke Synth (GPL-3.0)**.
- Hak cipta: `© <tahun dinamis> RONA — Syntetika Project`.

---

## 4. TUGAS

### Tugas 1 — `js/engine.js`: release picker RONA (nama file tetap, tanpa rename)

1. Ganti konfigurasi:
   ```js
   const RELEASE_API = 'https://api.github.com/repos/danartriyudistira/rona/releases?per_page=8';
   const RELEASE_CACHE_KEY = 'rona_releases_v1';
   ```
2. **Aturan pemilihan rilis (wajib, karena v0.1.0 RONA saat ini pre-release):**
   - Ambil rilis `!draft`.
   - `stable = releases.filter(r => !r.prerelease)`.
   - `latest = stable[0] ?? releases[0]` (kalau belum ada rilis stabil, **tampilkan
     pre-release terbaru**).
   - Tandai `isPrerelease = latest.prerelease === true` → tampilkan badge
     **"Early Alpha"** (atau "Pre-release") di kartu unduhan; sembunyikan badge itu
     bila nanti sudah ada rilis stabil.
   - `history` = maksimal 3 rilis berikutnya dari daftar yang sama (non-draft), tautan
     ke `html_url` masing-masing.
3. **Pemilih aset:**
   - Windows: kandidat nama yang **tidak** berakhiran `.sha256`; utamakan `.zip`
     dengan `win64|windows|x64|amd64`; fallback `.zip` apa pun; fallback `.exe`
     `x64|amd64|setup`.
   - macOS: utamakan `.dmg` dengan `arm64|aarch64|apple`; fallback `.dmg`; fallback
     `.zip` arm64.
   - Jangan pernah memilih `.sha256` sebagai tombol unduh.
4. **Yang diperbarui dari API (pakai hook `data-*` yang sudah ada — JANGAN rename):**
   `href` pada `[data-download="windows"]` dan `[data-download="macos"]`; teks versi pada
   `[data-engine-version]`; ukuran pada `[data-engine-size="windows|macos"]` =
   `Math.round(asset.size / 1048576) + ' MB'`; panel rilis `[data-release]` (versi,
   tanggal, release notes, tautan "Full release notes", riwayat).
   Release notes tetap memakai renderer Markdown subset yang sudah ada (aman, tanpa
   `innerHTML` mentah).
5. **Fallback:** semua `href` statis di HTML harus menunjuk ke
   `https://github.com/danartriyudistira/rona/releases/latest` (bukan repo engine).
   Bila API gagal/rate-limit/JS mati, panel rilis tetap tersembunyi dan tombol tetap
   membuka halaman rilis RONA. Jangan pernah "menebak" URL aset.
6. Hapus total sisa Engine: `RELEASE_API` lama, cache key lama, filter stable-only
   yang menyembunyikan pre-release, pola `.exe`/`.dmg` lama yang tidak relevan.

### Tugas 2 — `index.html`: konten landing RONA

Tulis ulang **isi** `index.html` mengikuti struktur seksi yang ada (hero → showcase →
core features → performance → download → about → journal → footer). **Markup, kelas CSS
`eng-*`, id anchor, urutan & jumlah seksi, jumlah kartu, dan hook `data-*` tidak
berubah.** Yang diganti hanya: teks copy, `href`/`src`/`alt`, meta/OG/JSON-LD, angka
versi/ukuran, dan nilai `data-*` — bukan elemen, kelas, urutan, atau tata letaknya.
Panduan per bagian:

- **`<head>`:**
  - `<title>RONA — Live VJ Mixer</title>` (boleh variasi, maks. ±60 karakter).
  - `meta description` (Indonesia, ±150–160 karakter): contoh — *"RONA adalah live VJ
    mixer open source: clip grid, Node Editor + 3D, efek, Website source, output
    Spout/Syphon. Tersedia untuk Windows x64 dan macOS Apple Silicon."*
  - OG/Twitter: `og:site_name` RONA, `og:title`, `og:description`, `og:image`
    (`images/rona/rona-screenshot.png` — unduh/dimensi 16:9), `twitter:card`
    `summary_large_image`, `twitter:image`. `canonical` tetap
    `https://syntetikaproject.github.io/`.
  - `theme-color` boleh tetap `#050705`. Favicon: boleh tetap (atau buat dari ikon RONA
    bila tersedia di repo RONA — jangan mengarang).
  - **JSON-LD** `SoftwareApplication`: `name` "RONA", `alternateName` "RONA Live VJ
    Mixer", `applicationCategory` "MultimediaApplication", `operatingSystem` "Windows
    10, Windows 11, macOS 13+ (Apple Silicon)", `softwareVersion` "0.1.0",
    `description`, `url` https://syntetikaproject.github.io/, `downloadUrl`
    `https://github.com/danartriyudistira/rona/releases/latest`, `license`
    `https://www.gnu.org/licenses/gpl-3.0.html`, `author` "Danartri".
- **Subnav:** brand `RONA` (boleh dengan penanda kecil `LIVE VJ MIXER`); link anchor
  `#rona` (atau `#engine` bila mempertahankan id), `#features`, `#performance`,
  `#download`, `#about`; tombol `Download`.
- **Hero:** pertahankan struktur `eng-hero` (canvas + grid + meta + h1 + deskripsi +
  CTA). Contoh copy:
  - meta: `01 / Live VJ mixer` · `Windows x64 · macOS Apple Silicon`
  - H1: `YOUR SET,` / `IN FULL` / `COLOR.` — atau copy lain yang setara; hindari
    warisan "Audio and visuals, on the same beat" milik Engine.
  - deskripsi: *"A live VJ mixer and realtime visual workstation. Trigger clips,
    shape visuals with nodes, and send the picture anywhere."*
  - CTA: `Download RONA` (solid) + `Explore RONA` (ghost, ke `#showcase`).
  - corner text: `LIVE VJ MIXER / REALTIME VISUALS` (ganti "SIGNAL / AUDIOVISUAL").
- **Showcase:** `figure.eng-app` dengan screenshot RONA
  (`images/rona/rona-screenshot.png`, `width`/`height` disesuaikan ukuran asli, `alt`
  deskriptif berbahasa Indonesia/Inggris, `loading="lazy"`). Bar jendela: `rona` ·
  `Session + Node Editor` (sesuaikan dengan isi screenshot). Caption `FIG. 01 — …` +
  label `EARLY ALPHA BUILD`. Spec chips: mis. `1–9` Trigger kolom · `Node Editor`
  Visual / audio / MIDI · `1 file` `.rona` project bundle.
- **Core features (3 kartu):** pertahankan ikon SVG/struktur kartu; ganti judul, isi,
  dan bullet dengan fitur nyata RONA, misalnya:
  1. **Live Clip Grid** — sel clip, trigger kolom `1`–`9`, Preview/Program, Live/Studio + Take.
  2. **Node Editor + 3D** — graph visual/audio/MIDI, glTF/GLB PBR, modul 3D Metal/D3D11.
  3. **Realtime Output & Effects** — shader efek + modulasi, Spout/Syphon, multi-output,
     Website source (CEF), VST3/VST2 (macOS).
- **Performance:** ganti tag menjadi yang benar untuk RONA: `Live VJ`, `Club & stage
  visuals`, `Generative visuals`, `Interactive installation`. Jangan pakai "Projection
  mapping" atau "Immersive installation" milik Engine.
- **Download:**
  - Kartu Windows x64: platform `Windows 10 / 11`, versi dinamis, badge `Early Alpha`,
    meta `Windows 10 / 11` · ukuran dinamis (`[data-engine-size="windows"]`, fallback
    statis `±327 MB`) · `Portable ZIP`; tombol `Download for Windows` →
    `https://github.com/danartriyudistira/rona/releases/latest`; catatan: ekstrak ZIP,
    jalankan `rona.exe`; butuh CPU AVX2 + GPU Direct3D 11; belum ditandatangani →
    SmartScreen **More info → Run anyway**.
  - Kartu macOS Apple Silicon: versi dinamis, badge `Early Alpha`, meta `macOS 13+` ·
    ukuran dinamis (`[data-engine-size="macos"]`, fallback statis `±250 MB`) · `DMG (arm64)`;
    tombol `Download for macOS`; catatan: buka DMG, drag `Rona.app` ke Applications;
    build ad-hoc signed belum notarized → klik kanan `Open` / **Open Anyway**; sebut
    ZIP alternatif tersedia di halaman rilis.
  - Panel release: tetap `[data-release]` dsb.; label `Latest release` boleh tetap;
    bila pre-release, judulnya `Early Alpha` — bukan "Stable".
  - Tautan bawah: `GitHub Repository` → repo RONA, `Documentation` →
    `https://github.com/danartriyudistira/rona/tree/main/docs`, `Release Notes` →
    `https://github.com/danartriyudistira/rona/releases`. Hapus teks "Links resolve to
    the latest stable release" bila rilis masih pre-release — ganti dengan kalimat
    netral, mis. *"Links resolve to the latest RONA release."*
- **About:** pertahankan narasi Danar Triyudistira / Syntetika Performance / field /
  based in Indonesia / Instagram `@synt.etika` / tombol Profile PDF; ubah baris yang
  menyebut "Instrument: Syntetika Engine" menjadi **RONA**, dan tambahkan satu kalimat
  arsip: *"Syntetika Engine (2026) diarsipkan; rilis stabil terakhir v1.0.2."* dengan
  tautan ke `https://github.com/danartriyudistira/syntetika-engine/releases/tag/v1.0.2`.
  Jangan menulis ulang cerita pribadi Danar kecuali perlu penyesuaian nama produk.
- **Journal:** biarkan mekanisme `js/blog.js` dan markup `[data-journal]` apa adanya.
- **Footer:** wordmark `RONA` + `// LIVE VJ MIXER`; tagline *"An open live VJ mixer."*;
  link `Journal`, `GitHub` (RONA), `Documentation` (RONA docs), `Releases` (RONA),
  `Instagram`; legal: RONA **GPL-3.0**, daftar komponen (OBS Studio, Qt 6, FFmpeg, CEF,
  Bungee, Eigen, PFFFT, Spout2, Syphon) + tautan `THIRD_PARTY_NOTICES.md` repo RONA,
  kredit 808 sample (Syntetika Engine → Bespoke Synth, GPL-3.0), dan baris arsip
  Engine (lihat butir About). **Hapus total** paragraf AGPL-3.0/Nota/openVJ milik Engine.
- **`404.html`** (bila menyebut Engine) dan **`sitemap.xml`** (lastmod) — perbarui.

### Tugas 3 — aset gambar

- Unduh `docs/assets/rona-screenshot.png` dari repo RONA → simpan sebagai
  `images/rona/rona-screenshot.png` (pertahankan resolusi; jangan re-encode berlebihan).
- Bila ingin gambar tambahan (mis. Node Editor/3D), **hanya** dari `docs/` repo RONA
  dengan persetujuan pemilik produk; jangan memakai gambar referensi Resolume
  (`docs/ref/*`) atau screenshot Syntetika Engine.
- Hapus `images/engine/*` hanya jika sudah tidak direferensikan file mana pun.
- Perbarui `width`/`height` sesuai ukuran asli (mencegah layout shift), `alt` deskriptif.

### Tugas 4 — dokumentasi situs

- Perbarui `README.md` repo situs: deskripsi "landing page for RONA — Live VJ Mixer",
  struktur file, cara update screenshot, cara kerja link download (API + fallback),
  catatan bahwa rilis pre-release tetap ditampilkan dengan badge Early Alpha.
- Pastikan `AGENTS.md` situs (bila ada) tidak bertentangan.

---

## 5. GUARDRAIL DESAIN & AKSESIBILITAS

- **Layout dan gaya desain tidak boleh berubah (aturan nomor satu).** Ini *content &
  link swap*, bukan redesign. Yang harus identik dengan situs sekarang: urutan & jumlah
  seksi, jumlah kartu (3 fitur, 2 platform), grid/kolom, lebar & tinggi elemen, spacing,
  ukuran & keluarga font, palet warna (tema `#050705`, aksen mint), border/radius/shadow,
  ikon SVG, animasi reveal, kanvas dekoratif `engine-visual.js`, dan breakpoint responsif.
  `css/engine.css` dan `js/engine-visual.js` **idealnya 0 baris berubah**.
- **Bila copy baru lebih panjang/lebih pendek dan merusak pembungkusan baris atau tinggi
  kartu: pendekkan/sesuaikan copy-nya — jangan mengubah CSS, ukuran, atau layout.**
  Perubahan CSS hanya boleh bila benar-benar terpaksa (mis. satu nilai yang tidak bisa
  dihindari) dan harus disebutkan alasannya di PR.
- **Tanpa build step & tanpa library baru**; Canvas 2D saja (jangan Three.js).
- Hormati `prefers-reduced-motion` (sudah ada di `engine.js`/`engine-visual.js`).
- Semua gambar punya `alt`; tombol ikon punya `aria-label`; skip link tetap bekerja;
  modal Journal & fokusnya tidak rusak; heading tidak melompat level.
- Responsif di 360 px, 768 px, 1280 px, 1440 px — **tata letak di tiap breakpoint sama
  seperti sebelumnya**, hanya teks/gambar yang berbeda. Uji juga mode keyboard-only.
- Jangan memuat aset eksternal baru selain font/FontAwesome yang sudah dipakai.

---

## 6. YANG TIDAK BOLEH DILAKUKAN (RINGKASAN LARANGAN)

1. Mengganti hanya URL Engine → RONA tanpa mengubah konten/filter/aset (pasti rusak:
   v0.1.0 pre-release akan tersaring habis, aset Windows `.zip` tidak terpilih).
2. Menampilkan `*.sha256` sebagai tombol unduh.
3. Mengklaim fitur/angka milik Syntetika Engine (Nota, openVJ, beat-synced, projection
   mapping, timeline, installer, stable).
4. Menghapus tautan arsip Engine untuk rilis v1.0.2.
5. Menyentuh `editor/`, repo produk, atau menambah analytics/dependency/secret.
6. **Mengubah layout atau gaya desain** — tema, font, warna, grid, spacing, ikon, animasi,
   urutan/jumlah seksi, ukuran kartu, kelas CSS `eng-*` — termasuk alasan "sekalian
   merapikan/improve tampilan". Copy yang kepanjangan diselesaikan dengan memendekkan
   copy, bukan mengubah CSS.

---

## 7. UJI WAJIB SEBELUM DELIVER

**A. Uji logika rilis (lakukan di lokal dengan `python3 -m http.server`):**

| Skenario | Harapan |
|---|---|
| API live RONA (v0.1.0 pre-release) | Tombol Windows → `…/download/v0.1.0/Rona-v0.1.0-win64.zip`, macOS → `…/download/v0.1.0/Rona-v0.1.0-macos-arm64.dmg`; versi `0.1.0`; ukuran ±327 MB / ±250 MB; badge Early Alpha; panel rilis + riwayat tampil; tidak ada `.sha256` terpilih |
| API diblokir / gagal / JS mati | Tombol memakai fallback statis ke `https://github.com/danartriyudistira/rona/releases/latest`; panel rilis tersembunyi; tidak ada error merusak |
| Simulasi rilis stabil (mock JSON: satu rilis `prerelease:false` + satu pre-release) | Rilis stabil dipilih lebih dulu; badge Early Alpha tidak muncul untuk stabil |
| Cache | Cache key baru `rona_releases_v1`; tidak menarik cache Engine lama |

**B. Uji konten & tautan:**

- `grep -ri "syntetika-engine" .` → hanya boleh muncul di **satu** tautan arsip
  (About/footer ke `releases/tag/v1.0.2`) dan catatan README situs.
- Tidak ada kata `Nota`, `openVJ`, `AGPL`, `releases/latest` repo engine, atau
  `engine/` image yang masih direferensikan di halaman utama.
- Semua tautan eksternal 200: repo RONA, docs, releases/latest, release tag v1.0.2,
  THIRD_PARTY_NOTICES, Instagram, PDF profil.
- Validasi JSON-LD (Rich Results/validator) tanpa error; OG image dapat diakses.
- `sitemap.xml` dan `robots.txt` valid.

**C. Uji visual, non-regresi layout & teknis:**

- **Uji non-regresi layout (wajib):** ambil screenshot halaman **lama** dan **baru** pada
  viewport yang sama (360×800, 768×1024, 1280×800). Bandingkan: urutan & tinggi tiap
  seksi, posisi/ukuran kartu dan grid, font, warna latar/aksen, bentuk tombol, animasi
  reveal, dan kanvas dekoratif harus **identik**; perbedaan hanya pada teks, gambar, dan
  `href`. `git diff --stat` harus menunjukkan `css/engine.css` dan `js/engine-visual.js`
  **0 baris berubah** (atau alasan tertulis bila ada pengecualian yang disetujui).
- Screenshot RONA tampil tajam, rasio benar, tidak ada layout shift; mobile 360 px tidak
  overflow; tablet & desktop rapi **tanpa perubahan tata letak**.
- Tidak ada error di console; tidak ada request ke `api.github.com/repos/danartriyudistira/syntetika-engine`.
- `prefers-reduced-motion` → animasi kanvas/reveal berhenti; Journal masih tampil;
  modal buka/tutup dengan keyboard (Esc/Tab trap).
- Uji offline/JS mati: halaman tetap terbaca dan tombol mengarah ke halaman rilis RONA.

---

## 8. ALUR KERJA & DELIVERABLE

1. Buat branch `website/rona-landing` dari `main`; kerjakan di situ.
2. Commit dengan pesan jelas (mis. `Rebrand landing page from Syntetika Engine to RONA`).
3. Ajukan PR ke `main` berisi:
   - ringkasan perubahan + daftar file (sebutkan bila ada file CSS yang tersentuh & alasannya),
   - hasil uji A/B/C (termasuk output mock API),
   - **screenshot before/after pada viewport yang sama** sebagai bukti layout & desain tidak berubah,
   - konfirmasi tidak ada sisa Engine/Nota/openVJ/AGPL di halaman utama.
4. Setelah merge ke `main`, verifikasi live di `https://syntetikaproject.github.io/`
   (cache-bust dengan hard reload) dan pastikan tombol mengarah ke aset RONA.

**Checklist akhir (centang sebelum menyatakan selesai):**

- [ ] `index.html` sudah sepenuhnya landing RONA (judul, meta, OG, JSON-LD, hero,
      showcase, fitur, performance, download, about, footer)
- [ ] **Layout & gaya desain tidak berubah:** `css/engine.css` & `js/engine-visual.js`
      0 baris berubah; struktur/seksi/kartu/grid/font/warna/ikon/animasi sama; screenshot
      before/after identik selain teks/gambar/tautan
- [ ] Semua hook lama dipertahankan (`[data-download]`, `[data-engine-version]`,
      `[data-engine-size]`, `[data-release*]`, `[data-reveal]`, `[data-journal]`)
- [ ] `js/engine.js` (nama file tetap) memakai API RONA, cache key baru, aturan
      pre-release + badge Early Alpha, pemilih aset `.zip win64` & `.dmg arm64`
- [ ] Fallback statis ke `releases/latest` RONA; tidak ada URL Engine sebagai jalur utama
- [ ] Screenshot RONA terpasang (`images/rona/…`) dan aset Engine tak terpakai bersih
- [ ] Kredit footer: RONA GPL-3.0 + komponen pihak ketiga + kredit 808 + 1 tautan arsip v1.0.2
- [ ] Journal & modal tetap berfungsi; tidak ada error console
- [ ] Responsif 360/768/1280/1440; `prefers-reduced-motion`; alt/aria lengkap
- [ ] `README.md` situs, `sitemap.xml`, `robots.txt`, `404.html` diperbarui
- [ ] `editor/` dan repo produk tidak disentuh; tidak ada dependency/analytics baru
- [ ] PR + verifikasi live selesai

---

## Lampiran — Fakta cepat yang sering salah

- **Layout dan gaya design tidak boleh diubah.** Tugas ini hanya mengganti isi (teks,
  angka, tautan, gambar, metadata, kredit) — bukan tampilan. Bila ragu antara "copy pas"
  dan "layout utuh": **layout utuh yang menang**; pendekkan copy-nya.
- **Jangan rename file, kelas CSS, atau hook `data-*`** (`js/engine.js`, `css/engine.css`,
  `[data-engine-version]`, `[data-engine-size]`, `[data-release*]`, `[data-download]`).
  Cukup ubah isi/nilai di dalamnya. Ini menjaga diff kecil dan mencegah regresi.
- **RONA v0.1.0 adalah pre-release.** Jangan pakai filter `!prerelease` seperti situs
  Engine dulu; kalau dipakai, tidak ada rilis yang tampil.
- **Windows RONA = `.zip`** (bukan `.exe`/installer). macOS = `.dmg` (utama) + `.zip`.
- **Aset `.sha256` bukan tombol unduh.**
- **Dokumentasi RONA** ada di repo RONA (`/tree/main/docs`), bukan repo Engine.
- **Engine arsip** = `https://github.com/danartriyudistira/syntetika-engine/releases/tag/v1.0.2`
  (satu-satunya tautan Engine yang boleh tersisa di halaman utama).
- **Jangan menyebut timeline/arrange/projection mapping** sebagai fitur RONA saat ini.
- **Rate limit GitHub API** 60 req/jam per IP tanpa token; cache 10 menit di
  `sessionStorage` sudah cukup. Jangan menambah token ke kode front-end.
