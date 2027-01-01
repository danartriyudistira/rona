# RONA — Live VJ Mixer

RONA adalah aplikasi **Live VJ Mixer** untuk live performance dan eksperimen audio visual:
clip grid gaya VJ, monitor Preview/Program, Live/Studio, pemutar video/audio, Node Editor,
efek, MIDI/Dashboard, dan output layar penuh atau Spout.

RONA dikembangkan untuk kebutuhan personal saya dalam berkarya dan bereksperimen di
wilayah audio visual. Software ini dibuka untuk publik agar bisa dipelajari, dicoba, dan
dikembangkan, tetapi tetap merupakan proyek eksperimen berstatus **Early Alpha**.

> **Status:** v0.2.13 - Early Alpha. **v0.2.13 adalah rilis patch lini v0.2 di atas final
> v0.2.10 (melanjutkan v0.2.11/v0.2.12); pengembangan berikutnya tetap v0.3.0 (Timeline).** Fitur inti sudah bisa dipakai,
> tetapi format project dan perilaku node/ClipGraph masih bisa berubah.

![RONA - Live VJ Mixer](docs/assets/rona-screenshot.png)

## Video demo

- [Video warp & trim](https://www.youtube.com/watch?v=lJZu8kGBsfI)
- [MIDI Sequencer](https://www.youtube.com/watch?v=KLLbj3Xn5AE)
- [Node Editor & SVG Tools](https://www.youtube.com/watch?v=D-jH1LOLoGA)

## Disclaimer

RONA dikembangkan untuk kebutuhan personal saya dalam berkarya dan bereksperimen di
wilayah audio visual. Software ini disediakan **apa adanya (as-is)**, tanpa jaminan
tersurat maupun tersirat.

Saya tidak bertanggung jawab atas penggunaan di luar kapasitas atau kebutuhan saya,
termasuk tetapi tidak terbatas pada kerugian, kehilangan data/project, gangguan
perangkat, masalah performa saat live, atau konsekuensi hukum dari penggunaan,
penggandaan, atau distribusi pihak lain. Gunakan dengan risiko sendiri dan selalu backup
project penting Anda.

*English summary: RONA is a personal audio-visual tool shared publicly for learning and
experimentation. It is provided as-is, without warranty, and the author is not responsible
for uses outside its intended personal capacity.*

## Fitur utama

- **Clip grid & trigger:** cell clip, trigger kolom (`1`–`9`), trigger per cell, eject
  layer lewat cell kosong.
- **Preview & Program Monitor:** Live dan Studio dengan `Take`.
- **Media video/audio:** trim, cue point, loop, speed, pitch, arah playback, dan
  time-stretch.
- **Audio:** volume, pan, mute/solo layer, audio bus, mixing beberapa lane `media.audio`.
- **Node Editor:** graph visual/audio/MIDI, preview node, undo/redo, copy/paste, palette
  (`Tab`), Convert to Node untuk clip media.
- **Convert to HAP:** klik kanan clip video, atau klik kanan file video di panel Files
  (file explorer) → `Convert to HAP...` untuk mengubah ke MOV HAP Q / HAP yang stabil
  untuk trim, warp, dan reverse.
- **Efek:** efek shader clip/layer/composition + modulation.
- **MIDI DAW:** MIDI clip/looping, internal synth/drum, VST instrument, dan toggle
  **Preferences > Features > Enable MIDI DAW** untuk menonaktifkan fondasi MIDI/instrumen
  tanpa mematikan video, audio FX, atau 3D.
- **Freeze / Cook:** bake visual node graph ke HAP dan audio (node graph audio, MIDI +
  instrumen internal/VST) ke sidecar PCM 48 kHz; clip effect tetap live.
- **Layout & tema:** **View > Save Layout** (`Ctrl+Alt+L`) untuk menyimpan workspace;
  **Preferences > Features > Appearance > Customize Theme** untuk membuat tema warna
  custom sendiri (tersimpan di `themes.json`) di samping tema bawaan.
- **Add-ons:** **Preferences > Add-ons** untuk install/uninstall add-on langsung di dalam
  RONA (tanpa installer sistem/admin) — mulai dengan **P0RT4L v3.1** (plugin hub SWTD
  AUDIO, MPL-2.0): unduh otomatis paket platform (Windows/macOS/Linux), verifikasi
  SHA-256, ekstrak ke folder pengguna RONA, lalu tombol **Open**.
- **Kontrol live:** MIDI, Dashboard, OSC/Resolume Link, MCP lokal.
- **Output:** monitor layar penuh, multi-output, Spout2.
- **Rona Display (terpisah di `packages/stage-mapping`):** display management &
  video mapping `.rsm` (canvas multi-layer, slice quad/warp/edge-blend, multi-display,
  dummy/Spout source) berjalan standalone lewat `rona-display.exe` (target CMake
  `rona-stage-mapping`), plus **Advanced Display** di dialog Output. Detail:
  [docs/stage-mapping.md](docs/stage-mapping.md).
- **Project `.rona`:** paket project + media, autosave, recovery, crash log.

## Kebutuhan sistem

- Windows 10/11 64-bit.
- CPU dengan dukungan **AVX2** untuk build Release resmi (Intel Core gen 4+ / AMD Ryzen).
  Untuk CPU lama, build sendiri dengan `-DRONA_NATIVE_OPT=OFF`.
- RAM minimal 8 GB (16 GB disarankan, terutama untuk source Website/browser).
- GPU/driver dengan Direct3D 11.
- Opsional: penerima Spout2, device audio/MIDI.

## Download & menjalankan

1. Download installer rilis `Rona-v0.2.13-win64-setup.exe` dari GitHub Releases.
2. Jalankan installer. RONA dipasang per-user ke `%LOCALAPPDATA%\Programs\RONA` (tanpa
   prompt admin), membuat shortcut Start Menu, opsi shortcut Desktop, dan uninstaller
   di **Settings > Apps**; folder data/settings pengguna tidak disentuh.
3. Jalankan RONA dari shortcut **RONA**; pada instalasi baru RONA otomatis membuka project
   default `Rona Demo V020.rona` (semua modul dalam satu project).
4. Buka `File > Open...` jika ingin membuka project lain.
5. Buka `Settings/Preferences` (`Ctrl+,`) untuk memilih device audio jika perlu.

Paket rilis sudah menyertakan runtime OBS, Qt, FFmpeg CLI, demo project, sample drum 808,
dan lisensi pihak ketiga. Windows SmartScreen bisa menampilkan peringatan karena binary
belum ditandatangani secara digital.

### macOS (Apple Silicon)

1. Download `Rona-v0.2.13-macos-arm64.zip` dari GitHub Releases.
2. Ekstrak, lalu buka `Rona.app` (klik kanan → `Open` saat pertama kali karena build
   ditandatangani ad-hoc/unsigned). Pada instalasi baru RONA otomatis membuka project
   default `Rona Demo V020.rona`; file project juga tersedia sebagai aset rilis
   `Rona-Demo-V020.rona` dan di `Project/Rona Demo V020.rona`.
3. Output video memakai **Syphon** (bukan Spout2).
4. Node Editor 3D modules (mesh primitive, glTF/GLB, PBR lite) memakai backend Metal.
5. Website/Browser source (obs-browser + CEF) dan VST3/VST2 instrument/audio FX tersedia
   di paket `Rona.app` (scan folder standar `~/Library/Audio/Plug-Ins/VST3` dan
   `/Library/Audio/Plug-Ins/VST3`). Audio memakai CoreAudio OBS (tanpa ASIO).
6. Kebutuhan: macOS 13+, Apple Silicon (arm64), Metal.

## Mulai cepat

1. Drag file video/audio ke cell grid, atau klik kanan cell → `Add source`.
2. Klik thumbnail cell untuk trigger clip.
3. Klik header kolom atau tekan `1`–`9` untuk trigger seluruh kolom.
4. Klik cell kosong di layer yang sama untuk meng-eject clip yang sedang aktif.
5. Klik kanan clip media → `Convert to Node` → `Edit Nodes...` untuk mengedit graph
   `media.video` + `media.audio`.
6. Simpan project dengan `File > Save` (`.rona`). Autosave ada di
   `File > Recover Autosave`.

Panduan lengkap: [docs/user-guide.md](docs/user-guide.md).

Benchmark & analisa performa: [docs/performance.md](docs/performance.md).

## Shortcut penting

| Aksi | Shortcut |
|---|---|
| Trigger kolom 1–9 | `1`–`9` |
| Undo / Redo | `Ctrl+Z` / `Ctrl+Y` atau `Ctrl+Shift+Z` |
| New / Open / Save / Save As | `Ctrl+N` / `Ctrl+O` / `Ctrl+S` / `Ctrl+Shift+S` |
| Take (Studio) | `Ctrl+Enter` |
| Preferences | `Ctrl+,` |
| Node Editor palette | `Tab` atau double-click kanvas kosong |

## Privasi & jaringan

- Tidak ada telemetry atau analytics.
- Splash/About hanya memeriksa commit terbaru repo GitHub publik untuk info update;
  tidak mengirim data project/pribadi. Lewati dengan `RONA_NO_SPLASH=1`.
- Server lokal (HTML browser-source, Dashboard, MCP) hanya bind ke `127.0.0.1`;
  MCP default `127.0.0.1:17890` (`RONA_MCP_PORT`).
- Settings, autosave, dan log tersimpan di `%APPDATA%\Rona` dan
  `%LOCALAPPDATA%\Rona\Cache`.

## Batasan versi Early Alpha

- Format `.rona`, node graph, dan perilaku ClipGraph masih bisa berubah.
- Node visual/effect graph dan source Node memakai render CPU; graph berat atau banyak
  layer 1080p bisa menurunkan FPS.
- Source Website/browser memakai CEF dan bisa memakan RAM besar.
- Node audio-FX di dalam ClipGraph belum dieksekusi penuh; lane `media.audio` sudah di-mix
  dan effect visual sudah berjalan.
- Build rilis publik tidak menyertakan ASIO (opsional untuk build lokal dengan lisensi
  Steinberg sendiri).
- Belum ada installer/uninstaller otomatis dan belum ada code signing bawaan.

## Rencana pengembangan

Rilis saat ini: **v0.2.13** (Early Alpha, pre-release) - patch lini v0.2 di atas final
v0.2.10 (Add-on Manager lokal + Source Grid, perbaikan default UI, Generative Geometry 3D).
Roadmap rilis lengkap: [docs/roadmap-master.md](docs/roadmap-master.md).

- **v0.3.0 — RONA Basic VJ** *(pre-release, bertahap alpha/beta/rc)*: Module System +
  App Template `basic`/`studio`; modul bawaan `midi`, `timeline`, `node-editor`,
  `engine3d`, `fx-advanced`, `control` terpasang tetapi **non-aktif** di `basic`
  (hot-toggle tanpa restart); efek/opsi lanjutan tersembunyi di `basic`; onboarding
  pemula; Timeline P4 + published panel; gate G1–G7 + 3D P0.
- **v0.4.0 — Add-on Platform 1.0** *(pre-release)*: SDK add-on (`content`/`service`/
  `native`), Add-on Manager + katalog, add-on pertama (Three.js, VST pack, content).
  Phase 1 sudah tersedia sejak v0.2.10 dan diperluas di v0.2.11: **Preferences > Add-ons**
  dengan P0RT4L v3.1, install ZIP lokal, dan Source Grid.
- **v0.5.0 — Ekosistem & RC** *(pre-release)*: hardening, signing, API stabil, RC.
- **v1.0.0 — Rilis Resmi RONA** (stable): Basic VJ default + add-on platform terbukti +
  installer signed + format/API 1.0.

Dokumen terkait:
[roadmap-master.md](docs/roadmap-master.md) ·
[module-system.md](docs/architecture/module-system.md) ·
[v1-basic-template.md](docs/architecture/v1-basic-template.md) ·
[addon-platform.md](docs/architecture/addon-platform.md) ·
[division-directive-2026-12-30.md](docs/division-directive-2026-12-30.md) ·
[roadmap-v0.3-timeline.md](docs/roadmap-v0.3-timeline.md) ·
[roadmap-v0.2-tasks.md](docs/roadmap-v0.2-tasks.md).

## Build dari source

Kebutuhan: Windows 10/11 x64, Visual Studio 2022 Build Tools (MSVC), CMake ≥ 3.24, Ninja,
Python (untuk bootstrap Qt 6.11.1 via `scripts/bootstrap-qt.ps1`) atau Qt 6.11.1 yang sudah terpasang.

```powershell
.\scripts\bootstrap-audio.ps1
.\scripts\fetch-ffmpeg.ps1
.\scripts\bootstrap-ffmpeg-dev.ps1
.\scripts\bootstrap-obs.ps1
.\scripts\bootstrap-qt.ps1
.\scripts\build.ps1
```

Perintah lain:

```powershell
.\scripts\test.ps1                 # build + test inti
.\run-rona.cmd                     # jalankan dari build tree
.\scripts\smoke-release.ps1        # smoke test build
.\scripts\package-release.ps1      # buat ZIP rilis bersih + SHA-256
.\scripts\release-windows.ps1 -Upload  # satu perintah: bootstrap + build Release + test + package + smoke + upload ke GitHub Release
```

> **Rilis Windows saat ini (v0.2.13, installer):** di mesin Windows 10/11 x64 jalankan dari `main` terbaru:
> ```powershell
> git pull
> .\scripts\release-windows.ps1 -Upload
> ```
> Script membaca versi dari `CMakeLists.txt`, build Release OBS ON + test, mengemas installer
> Inno Setup `dist\Rona-v0.2.13-win64-setup.exe` + `.sha256` (bukan ZIP portable), lalu
> mengunggahnya ke GitHub Release `v0.2.13` (`gh release upload --clobber`). Inno Setup 6
> dipasang otomatis via winget/choco bila `ISCC.exe` belum ada.

### macOS (Apple Silicon)

See `docs/macos-port.md`. Short version:

```bash
./scripts/bootstrap-macos.sh     # once: Qt 6, OBS frameworks/plugins, DSP deps, ffmpeg
./scripts/build-macos.sh Debug   # build/bin/rona
./scripts/test-macos.sh          # Catch2 unit tests
./run-rona.command [project.rona]  # dev run: build/bin/rona + cache/ dalam project
./scripts/package-macos.sh       # dist/Rona.app
```

Catatan build:
- `RONA_WITH_OBS=OFF` untuk build UI shell tanpa OBS.
- `-DRONA_NATIVE_OPT=OFF` untuk CPU tanpa AVX2.
- `-DRONA_SPOUT_SDK=<Spout2>` untuk mengaktifkan Spout2.
- `-DRONA_ASIO_SDK=<ASIOSDK>` hanya untuk build lokal dengan lisensi Steinberg.

## Lisensi & kredit

- Kode RONA: **GPL-3.0** — lihat [LICENSE](LICENSE).
- Notices lengkap: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) dan
  [licenses/](licenses/).
- RONA memakai/menyertakan OBS Studio, Qt 6, FFmpeg, CEF, Bungee, Eigen, PFFFT, Spout2,
  dan komponen lain sesuai lisensi masing-masing.
- Sample drum 808 (`resources/drums/808kit/`): dari **Syntetika Engine** → **Bespoke
  Synth** (GPL-3.0); lihat `licenses/BespokeSynth-NOTICE.txt`.
- Checklist rilis & verifikasi: [docs/release-checklist.md](docs/release-checklist.md).
