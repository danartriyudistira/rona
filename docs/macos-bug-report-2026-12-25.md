# Laporan Analisa & Pencarian Bug — macOS

Tanggal: 25 Des 2026
Commit yang dianalisa: `5f6e41a` (`macos`); perbaikan ditindaklanjuti pada commit setelah
laporan ini (lihat bagian "Tindak lanjut perbaikan").
Mesin uji: Mac mini (M1, 2020 / Macmini9,1), 8 core (4P+4E), GPU M1 8-core, RAM 8 GB,
macOS 27.2.1 (26B131), Metal 4, sisa disk ~12 GB.

## Ruang lingkup & metode

- Review kode perubahan macOS terbaru: `engine3d` Metal, effect/blend sRGB, obs-browser/CEF
  staging & threading, VST3/VST2 macOS, packaging/signing, source picker.
- Build & jalankan unit test: Debug (`build`) dan UBSan (`-fsanitize=undefined`,
  `/tmp/rona-ubsan`).
- Smoke test aplikasi terpaket (`dist/Rona.app`) lewat MCP + Syphon probe:
  Website inline (`website-code.rona`), Website HTTPS (`https://example.com`), Cloner
  effect, `Project/Rona Demo.rona`, update checker HTTPS, Syphon 1920×1080.
- Uji VST3 nyata dengan Dexed 1.1.1 universal (arm64) di `/tmp`: load, parameter, audio
  MIDI, state save/restore, scan folder, attach editor NSView.
- Audit konfigurasi packaging, signing/entitlement, dan konsistensi dokumentasi.
- Keterbatasan: AddressSanitizer dari Apple Clang 14.0.3 tidak bisa jalan di macOS 27
  (`Interceptors are not working`), jadi pemeriksaan memori difokuskan ke UBSan + review
  kode + smoke test; belum ada leak check menyeluruh.

## Ringkasan temuan

| ID | Temuan | Tingkat | Status |
|----|--------|---------|--------|
| BUG-01 | Signed integer overflow (UB) di Bungee `Stretch.h` saat warp cache audio | Sedang | **Diperbaiki** |
| BUG-02 | CEF diinisialisasi eager saat startup: +~207 MB RAM idle + 3 helper proses walau tanpa Website | Sedang | **Diperbaiki** (lazy init) |
| BUG-03 | Profil CEF dipakai bersama semua instance Rona (`obs-modules/obs-browser`) — risiko bentrok `SingletonLock` pada multi-instance/smoke | Rendah–Sedang | **Diperbaiki** (flock + profil per PID) |
| BUG-04 | Runtime Qt 6.11.1 (OBS) dipakai dengan binary yang di-build pakai header/toolchain Qt 6.8.3; plugin TLS tetap 6.8.3 | Sedang (risiko maintainability) | **Diperbaiki** (build + runtime Qt 6.11.1) |
| BUG-05 | `docs/macos-port.md` masih menulis requirement macOS 12+ padahal app/README 13.0+ | Rendah (dokumentasi) | **Diperbaiki** |
| BUG-06 | `scripts/package-macos.sh` masih punya pola glob `Rona Helper*.app` (kapital) yang tidak pernah cocok; pola benar `*" Helper"*.app` | Rendah (kebersihan kode) | **Diperbaiki** |
| BUG-07 | Website source menampilkan frame hitam ~1–3 detik sampai CEF selesai paint pertama setelah ganti project | Rendah (UX) | Sebagian (lazy init di project open; placeholder belum) |
| BUG-08 | Membuat/trigger MIDI Clip baru di cell tidak berbunyi (playhead tidak jalan): `AudioEngine` idle skip mengabaikan `LayerSynthEngine` | Tinggi | **Diperbaiki** |
| BUG-09 | Dialog Browse VST di Mac memakai path default Windows `C:/Program Files/Common Files/VST3` dan file-dialog untuk bundle `.vst3` | Sedang | **Diperbaiki** |
| BUG-10 | `RONA_SMOKE=1` cek source id Windows (`dshow_input`/`wasapi_input_capture`) sehingga camera/audio_in selalu 0 di Mac | Rendah | **Diperbaiki** |
| BUG-11 | Preferences Mac menampilkan pilihan ASIO dan teks WASAPI; membingungkan karena Mac memakai CoreAudio | Rendah | **Diperbaiki** |
| BUG-12 | Item sumber `Media (native)` (`rona_media`) tidak muncul di picker Mac | Rendah | **Diperbaiki** |
| BUG-13 | Build `--no-obs` (dipakai CI `macos-core`) gagal: `compositionCanvasIdle()` tanpa guard `RONA_HAVE_OBS` | Sedang (CI/build) | **Diperbaiki** |
| BUG-14 | Build `--no-obs` gagal lebih lanjut: `spout_sender.mm` include `graphics/graphics.h` tanpa guard, `main_window.cpp` memakai `obs_source_t` tanpa guard, stub `releaseNodeGraphPreviewFeeds()` hilang | Sedang (CI/build) | **Diperbaiki** |
| BUG-15 | `NodeGraphSource::destroy` memanggil `gs_texture_destroy()` tanpa graphics context → texture 1280×720 (2 GPU texture) bocor tiap ganti project setelah clip pernah aktif; log `gs_texture_destroy: called while not in a graphics context` | Sedang (kebocoran memori GPU) | **Diperbaiki** |
| BUG-16 | `VstPluginInstance::loadStateBase64()` VST2 menganggap state gagal di-restore bila plugin mengembalikan 0 dari `effSetChunk` (konvensi VST2 SDK) padahal state sudah diterapkan | Rendah (API state VST2) | **Diperbaiki** |
| BUG-17 | `NodeEditorWindow::refreshNodePanel()` memanggil `QFormLayout::takeAt(0)` saat form kosong → warning `QFormLayout::takeAt: Invalid index 0` setiap Node Editor dibuka tanpa node terpilih | Rendah (log/UI) | **Diperbaiki** |
| BUG-18 | `media.audio` yang di-mute tidak lagi menjadi timeline driver: lane muted dibuang dari `clipGraphAudioLanes`, sehingga `media.video` linked kehilangan transport dan membeku | Sedang (timeline cable) | **Diperbaiki** |
| BUG-19 | Parameter `Beat Loop` (`beat_loop`) dan `Beats` pada `media.audio` (ClipGraph) diabaikan oleh lane AudioEngine | Rendah–Sedang (fitur node) | **Diperbaiki** |
| BUG-20 | Setelah trim/edit dari Panel Audio Clip, slider pada node `media.audio` di Node Editor tampak tidak berubah: `NodeEditorWindow::setGraph()` memakai `canvas_->setGraph()` yang menghapus seleksi node & mereset panel Properties | Sedang (sinkronisasi UI panel ↔ node) | **Diperbaiki** |
| BUG-21 | Pada ClipGraph AV, `syncClipFromClipGraph()` mengambil parameter audio dari node `media.video` (primary) sehingga edit node `media.audio` di Node Editor tidak tercermin di Clip/Audio Clip panel; lane `media.audio` kedua juga selalu menulis ke node audio pertama | Sedang (sinkronisasi node ↔ panel, multi-lane) | **Diperbaiki** |
| BUG-22 | Video di balik node visual (`NodeVideoFeed::frameAt`) membeku setelah trim dari Audio Clip panel (terutama trim yang mulai jauh dari awal file): origin PTS diambil dari frame pertama setelah seek, sehingga target bergeser 2× dan mencapai EOF | Tinggi (video freeze) | **Diperbaiki** |
| BUG-23 | Setelah kabel timeline dilepas, video tetap membeku: `NodeVideoFeed` tidak pernah keluar dari mode target, dan `effectiveSourceKey`/`clipUsesNativeMediaVideo` belum mengikuti status kabel sehingga source cache tidak berganti ke free-running | Tinggi (video freeze setelah unlink) | **Diperbaiki** |
| BUG-24 | Lebar panel Preview/Composition Monitor ikut melebar mengikuti panjang nama file/clip yang tampil di footer Preview | Sedang (layout monitor) | **Diperbaiki** |
| BUG-25 | Glitch/kedip satu frame saat monitor di-resize/di-dock: draw callback mencampur ukuran widget terbaru dengan ukuran swap chain lama; `restartDisplay()` selalu menghancurkan & membuat ulang display | Sedang (flicker/glitch monitor) | **Diperbaiki** |
| BUG-26 | Composition Monitor berkedip gelap sesekali (dan Syphon client menerima frame hitam acak): publikasi Syphon memanggil `gs_flush()` di tengah draw callback monitor (`renderCanvas`), memecah command buffer display sebelum sprite monitor digambar; copy Syphon di queue terpisah juga tidak menunggu render OBS selesai | Tinggi (flicker Composition Monitor + Syphon) | **Diperbaiki** |
| BUG-27 | Drag video ke cell yang sudah berisi video tidak mereplace audio+video sekaligus; lane video berganti tetapi audio lama tetap, dan penggantian clip utuh membuang effect/transform | Sedang (drag-drop cell) | **Diperbaiki** |
| BUG-28 | Panel/dock punya batasan resize: monitor dikunci rasio tinggi, Layer Control auto-snap tinggi & grid tak bisa melebar, MIDI/Audio Clip punya minimum width ~638 px (lock lebar window), Dashboard min 475×235, tab dock min-width 96 px memaksa lebar grup, status hint ~900 px | Sedang (layout freedom) | **Diperbaiki** |
| RISK-01 | Jalur VST2 macOS sudah diuji dengan test synth VST2 2.4 buatan sendiri (load, audio, parameter, state); plugin VST2 pihak ketiga nyata, plugin x86_64/Rosetta, dan crash isolation plugin belum | Rendah | Sebagian teruji |
| RISK-02 | Cakupan unit test Metal 3D belum mencakup skinning, morph target, dan PBR map selain base color | Rendah | Catatan uji |

Tidak ditemukan crash/memory corruption pada smoke test aplikasi terpaket. Semua unit test
lulus (`6918 assertions / 139 test cases`, `ctest 2/2`).

---

## Detail temuan

### BUG-01 — Signed integer overflow di Bungee `Stretch.h` (UB)

- **Lokasi:** `vendor/bungee/src/Stretch.h:54-55` (dipakai `audio/warp cache`).
- **Bukti:** UBSan melaporkan beberapa overflow pada test
  `"Warp cache renderer maps markers, windows and warp modes"`
  (`tests/core_model_test.cpp:5390`). Dengan `UBSAN_OPTIONS=halt_on_error=1`, test berhenti
  dengan `SIGABRT` di `Stretch.h:54:45`. Contoh pesan:
  - `signed integer overflow: 38 * -536870912 cannot be represented in type 'int'`
  - `signed integer overflow: -1073741824 - 1904082944 cannot be represented in type 'int'`
  - `signed integer overflow: -60490 * 65536 cannot be represented in type 'int'`
  Dengan `halt_on_error=0`, seluruh 6918 assertion tetap lulus; ini murni UB bahasa C++
  (fixed-point phase arithmetic), belum tentu salah hasil di arm64, tetapi bisa berubah
  perilaku bila compiler mengoptimalkan berdasarkan asumsi no-overflow.
- **Dampak:** jalur audio time-stretch/warp (warp cache, marker, BPM sync) berisiko
  menghasilkan sampel/posisi salah pada build/compiler tertentu.
- **Rekomendasi:** ubah operasi `delta()`/phase difference ke unsigned (`uint32_t`) atau
  `int64_t` dengan wrap eksplisit, atau tambahkan `-fwrapv` khusus `bungee` sebagai
  mitigasi cepat; tambahkan test UBSan ke CI.

### BUG-02 — CEF eager init menambah konsumsi RAM idle

- **Lokasi:** `src/rona/platform/obs_host.cpp` (`ObsHost::start` memanggil
  `ensureBrowserReady()` kapan pun `browser_source` terdaftar).
- **Bukti pengukuran di Mac mini 8 GB (idle, tanpa project/Website):**
  - `Rona` main process RSS ~244 MB, CPU ~4.3%.
  - Tiga helper CEF (`rona Helper` gpu/network/storage) total RSS ~207 MB.
  - Total overhead CEF idle ~207 MB + 3 proses; saat Website aktif, dua proses renderer
    tambahan masing-masing ~96 MB dan ~136 MB (total Rona + CEF bisa >750 MB).
- **Dampak:** di mesin 8 GB, membuka Rona + Chrome + browser source mudah memicu swap;
  startup juga lebih lama karena CEF diinisialisasi walau tidak ada Website.
- **Rekomendasi:** inisialisasi CEF secara lazy di **Qt main thread** sebelum browser source
  pertama dibuat (mis. hook di `MainWindow::openProjectPath`/`addSource` saat project
  mengandung `browser_source`), bukan di `ObsHost::start`; jangan panggil dari video thread
  saat graphics lock dipegang (terbukti deadlock pada percobaan sebelumnya).

### BUG-03 — Profil CEF bersama antar instance

- **Lokasi:** `src/rona/platform/obs_host.cpp` —
  `Paths::cacheDir() + "/obs-modules"` untuk `obs_startup`.
- **Bukti:** Chromium membuat `SingletonLock` / `SingletonSocket` di dalam
  `<cache>/obs-modules/obs-browser` (terlihat pada profil uji). Dua instance Rona
  (mis. instance utama + instance uji dengan `RONA_MCP_PORT`/`RONA_CACHE_DIR` sama) berbagi
  user-data-dir yang sama.
- **Dampak:** instance kedua bisa gagal membuat browser/renderer atau berebut lock profil
  CEF; belum diuji eksplisit, tetapi merupakan perilaku standar Chromium.
- **Rekomendasi:** gunakan subdirektori profil per PID/instance (atau ikuti `RONA_CACHE_DIR`
  yang sudah terpisah), dan lewati inisialisasi CEF pada mode `RONA_SMOKE`.

### BUG-04 — Ketidakcocokan versi build Qt vs runtime Qt

- **Lokasi:** `scripts/package-macos.sh`, `scripts/bootstrap-macos.sh`.
- **Fakta:** `build-macos.sh` mengompilasi dengan Qt 6.8.3 (`vendor/qt/6.8.3`), lalu
  `package-macos.sh` mengganti framework `Qt*.framework` di `Rona.app` dengan runtime
  Qt 6.11.1 dari OBS agar `obs-browser.plugin` bisa dimuat. Plugin TLS yang tersisa berasal
  dari macdeployqt Qt 6.8.3.
- **Bukti:** aplikasi terpaket berjalan dan update checker HTTPS sukses (`state=2`), UI,
  video, Website, dan 3D berfungsi pada smoke test. Namun kombinasi minor version beda
  (6.8 vs 6.11) dan plugin TLS beda versi belum diuji untuk semua fitur (mis. dialog,
  clipboard, network access manager, dll).
- **Dampak:** risiko regresi jangka panjang/ABI saat fitur baru memakai API Qt > 6.8 atau
  plugin lain; build berikutnya bisa diam-diam rusak.
- **Rekomendasi:** upgrade toolchain build macOS ke Qt 6.11.1 (header + macdeployqt) agar
  satu versi dengan runtime OBS, atau rebuild `obs-browser` terhadap Qt 6.8.3; dokumentasikan
  keputusan ini di `docs/macos-port.md`.

### BUG-05 — Dokumentasi requirement macOS tidak konsisten

- `installer/macos/Rona.Info.plist` dan `README.md` menyebut macOS 13.0+, sedangkan
  `docs/macos-port.md:3` masih menulis `macOS 12+`.
- **Rekomendasi:** samakan menjadi 13.0+ di `docs/macos-port.md`.

### BUG-06 — Pola glob signing helper yang tidak terpakai

- **Lokasi:** `scripts/package-macos.sh` blok signing helper:
  `for helper in "$APP/Contents/Frameworks/"*" Helper"*.app "$APP/Contents/Frameworks/Rona Helper"*.app`.
  Helper dipasang dengan nama lowercase (`rona Helper*.app`), sedangkan pola kedua kapital
  dan tidak pernah cocok. Pola pertama sudah menangani semua helper.
- **Dampak:** tidak ada (hanya dead code/membingungkan saat maintenance).
- **Rekomendasi:** hapus pola kedua; pertahankan `*" Helper"*.app`.

### BUG-07 — Frame hitam sementara pada Website source

- **Bukti:** setelah `project.open` + `composition.launch_column` pada
  `library/projects/website-code.rona`, frame Syphon sempat hitam (`nonblack=0`) pada
  pengukuran ~3 detik pertama; setelah menunggu beberapa detik frame ter-render
  (`nonblack≈47k`, warna `#80FFD2`/`#8E8E93` muncul). Hal yang sama terlihat saat ganti
  project; URL HTTPS butuh ~8 detik sampai contoh.com ter-render.
- **Dampak:** clip Website yang di-trigger langsung setelah buka project bisa tampil hitam
  sesaat (dianggap bug oleh pengguna).
- **Rekomendasi:** pre-warm CEF page saat project dibuka/`createSource` selesai, atau
  tampilkan placeholder/status loading sampai paint pertama; pertahankan frame terakhir
  saat reload bila memungkinkan.

## Catatan uji & risiko yang belum tercakup

- **RISK-01 (VST macOS):** Dexed 1.1.1 VST3 arm64 berhasil diuji untuk load, 64 parameter,
  audio MIDI (rms 0.057, peak 0.126), state 16.9 KB save/restore, scan folder, dan attach
  editor NSView 866×674. Yang belum diuji: VST2 `.vst` macOS nyata, plugin x86_64-only via
  Rosetta, plugin yang crash di dalam proses host (belum ada crash isolation), dan dialog
  editor di dalam UI penuh (baru diuji lewat harness Qt).
- **RISK-02 (Metal 3D):** unit test baru mencakup primitive sphere + glTF sederhana
  (base-color texture + animasi translasi). Belum ada test otomatis untuk skinning, morph
  target, normal/metallic-roughness/occlusion/emissive map, dan multi-light di Metal.
- **UBSan/ASan:** UBSan menemukan BUG-01; ASan tidak bisa dijalankan dengan toolchain
  Apple Clang 14.0.3 pada macOS 27 saat ini (`Interceptors are not working`), jadi belum ada
  pemeriksaan address/leak menyeluruh. Disarankan menjalankan ASan/leaks dengan toolchain
  Clang yang lebih baru.
- **Catatan build:** warning yang masih muncul saat build antara lain
  `AssetMetadata::operator==` implicitly deleted, `obs_source_set_monitoring_type`
  deprecated, dan unused-parameter; tidak ada yang menggagalkan build/test.

## Rekomendasi prioritas

1. **Perbaiki BUG-01** (unsigned/int64 arithmetic di Bungee) dan tambahkan UBSan ke CI.
2. **Lazy-init CEF (BUG-02) + profil per-instance (BUG-03)** untuk menghemat ~207 MB RAM
   idle dan menghindari konflik multi-instance di Mac 8 GB.
3. **Selaraskan Qt build/runtime (BUG-04)** ke Qt 6.11.1 atau rebuild obs-browser untuk
   Qt 6.8.3; uji ulang TLS/update checker dan dialog setelahnya.
4. **Rapikan dokumen/skrip (BUG-05, BUG-06)** dan tambahkan loading state Website
   (BUG-07).
5. Tambah test Metal 3D untuk skinning/morph/PBR map dan uji VST2/crash isolation.

## Tindak lanjut perbaikan (25 Des 2026)

- **BUG-01**: `patches/bungee-stretch-overflow.patch` (unsigned wrap di
  `vendor/bungee/src/Stretch.h`) diterapkan lokal dan otomatis oleh
  `scripts/bootstrap-macos.sh`. Verifikasi: seluruh `rona-tests` (6918 assertions / 139 test
  cases) lulus di build `-fsanitize=undefined` tanpa runtime error.
- **BUG-02**: eager init dihapus dari `ObsHost::start`; `MainWindow` memanggil
  `ObsHost::ensureBrowserReady()` di Qt main thread saat project dengan `browser_source`
  dibuka, source Website ditambahkan, preset/paste Website. Terukur pada app terpaket:
  startup idle **0 helper CEF**, RSS main ~222 MB, CPU ~3.2%; helper baru muncul setelah
  project Website dibuka dan render Website tetap Berhasil (47k pixel non-hitam).
- **BUG-03**: `flock` non-blocking pada `<cache>/.obs-modules.lock`; instance pertama pakai
  `obs-modules`, instance kedua memakai `obs-modules-<pid>`. Diuji dua instance bersamaan
  (port MCP 17890 + 17891): instance kedua membuat `obs-modules-32035`, Website ter-render.
  `RONA_SMOKE=1` selesai exit 0 tanpa inisialisasi CEF.
- **BUG-04**: Qt 6.11.1 di-install via `aqtinstall` (`vendor/qt/6.11.1`);
  `bootstrap-macos.sh`, `build-macos.sh`, `package-macos.sh` memilih versi tertinggi dan
  package tidak lagi menukar Qt framework dari OBS. Debug/Release di-build ulang dengan Qt
  6.11.1; app terpaket memuat Qt 6.11.1 + TLS 6.11.1; update checker HTTPS sinkron;
  Website & VST3 (Dexed load/audio/state/editor attach) lulus ulang.
- **BUG-05/BUG-06**: dokumentasi macOS 13+ disamakan; glob signing mati dihapus.
- **BUG-07**: lazim inisialisasi CEF dipindahkan ke saat project dibuka (mengurangi
  keterlambatan), tetapi placeholder/loading state visual untuk Website belum dibuat; masih
  terbuka sebagai pekerjaan UX rendah.

## BUG-08 — MIDI Clip baru tidak berjalan/berbunyi (25 Des 2026)

- **Gejala:** setelah membuat MIDI Clip baru (Empty/Bassline/Drum/Pad/Melody) di cell dan
  men-trigger-nya, tidak ada suara dan playhead tidak maju; video/effect tetap normal.
- **Bukti:** project autosave berisi clip `Bassline - Dubstep - Half-Time Growl` (10 note) dan
  `Drum Groove` (31 note) dengan layer instrument `model_d`. `audio.log` menunjukkan
  `need=0 specs=0 voices=0 peak=0.000` terus-menerus meskipun clip aktif.
- **Akar masalah:** fast path idle di `AudioEngine::threadMain` (`src/rona/engine/audio_engine.cpp`)
  hanya memeriksa `scene->clips`, node-graph producers, ASIO, metronome, dan test tone. Clip
  MIDI murni (DAW) dirender oleh `LayerSynthEngine::renderBlock()` pada layer instrument, bukan
  scene media; karena `scene->clips` kosong, `engineIdle` bernilai true sehingga layer synth,
  transport beat, dan output audio dilewati.
- **Perbaikan:** tambah `LayerSynthEngine::needsRender()` yang di-set atomik di `setTracks()`
  ketika ada track layer (instrument aktif / MIDI out / audio FX) atau master Audio FX aktif;
  `engineIdle` sekarang menyertakan `!layerSynth_.needsRender()`.
- **Verifikasi:** trigger layer 0 column 0 pada project autosave → `audio.log` mencatat
  `voices=1 peak=0.179` (sebelumnya `voices=0 peak=0.000`); unit test 6918 assertions / 139
  test cases tetap lulus; project kosong tanpa instrument tetap idle.

## Temuan tambahan pass 2 (25 Des 2026)

- **BUG-09 (VST browse dialog):** tiga dialog browse VST di `main_window.cpp`
  (`browseCompVstFx`, `browseLayerVstFx`, `browseLayerVstInstrument`) memakai path
  `C:/Program Files/Common Files/VST3` dan `QFileDialog::getOpenFileName` untuk `.vst3`
  yang di macOS berupa bundle direktori. Diganti helper `pickVstPluginPath()`: di macOS
  memakai `QFileDialog::getExistingDirectory` dengan default
  `~/Library/Audio/Plug-Ins/VST3` (fallback `/Library/Audio/Plug-Ins/VST3`), di Windows
  tetap alur file+direktori; tooltip/label diperbarui `.vst3 / .vst / .dll`.
- **BUG-10 (smoke diagnostics):** `main.cpp` mencetak `camera=0 audio_in=0` di Mac karena
  memeriksa `dshow_input`/`wasapi_input_capture`. Sekarang memakai
  `platform_sources::kCamera`/`kAudioInput`; hasil `RONA_SMOKE=1` di Mac:
  `camera=1 audio_in=1`.
- **BUG-11 (Preferences audio):** combo backend di Mac kini hanya
  `OBS / CoreAudio (native)`; baris ASIO (device/sample rate/buffer) tidak ditampilkan di
  Apple; semua status/latency memakai nama platform (`CoreAudio/OBS` di Mac,
  `WASAPI/OBS` di Windows).
- **BUG-12 (picker):** `Media (native)` (`rona_media`) ditambahkan ke curated sources macOS
  agar sama dengan Windows (sebelumnya hanya dipakai internal untuk warp).
- **Idle dengan layer instrument:** setelah fix BUG-08, project dengan layer instrument
  tanpa clip aktif terukur ~4.2–5.3% CPU (main) di Mac mini M1 8 GB; masih wajar.

## Status saran prioritas (pass 2)

| Saran | Status |
|---|---|
| QA izin Screen Capture/Camera/Mic + MIDI hardware + interactive Website | Sebagian: checklist manual dibuat (`docs/macos-qa-checklist.md`), smoke source id diperbaiki; pengujian perangkat fisik tetap butuh akses hardware |
| Loading placeholder Website (BUG-07) + ukur idle CPU instrument | Idle CPU terukur ~4–5%; placeholder visual belum diimplementasikan (residual) |
| CI macOS + notarization/Developer ID + DMG | CI macOS disiapkan di `scripts/ci-macos-workflow.yml` (salin ke `.github/workflows/ci-macos.yml`; push workflow butuh token GitHub dengan scope `workflow`); DMG dibuat otomatis di `package-release-macos.sh`; signing/notarization opsional via `RONA_CODESIGN_IDENTITY` + `RONA_NOTARY_PROFILE` (berlaku bila sertifikat/profile tersedia) |
| Perluas test Metal 3D (skinning/morph/PBR map) + VST2/crash isolation | Test morph target, skinning, dan PBR map (MR/normal/occlusion/emissive) ditambahkan (6935 assertions / 141 test cases); VST2 nyata & crash isolation belum |
| Opsional Window Capture (ScreenCaptureKit) + `rona_media` picker | `rona_media` picker selesai; Window Capture ScreenCaptureKit belum |


## Pass 3 — stabilitas build & regresi Metal (25 Des 2026, `816f27b`)

- **BUG-13 (`compositionCanvasIdle` tanpa guard OBS):** fungsi di
  `src/rona/engine/composition_source.cpp` memanggil `primaryContext()`/`CompositionStub`
  yang hanya ada saat `RONA_HAVE_OBS`; build `--no-obs` (job CI `macos-core`) gagal
  kompilasi. Ditambahkan guard `#if defined(RONA_HAVE_OBS)` + `return false` fallback.
- **BUG-14 (sisa guard `--no-obs`):**
  - `src/rona/platform/spout_sender.mm`: `#include <graphics/graphics.h>` dan jalur
    Syphon/OBS kini di-guard `RONA_HAVE_OBS && RONA_HAVE_SYPHON`; build tanpa OBS
    melaporkan `supported=false` dan `send()` mengembalikan `false`.
  - `src/rona/ui/main_window.cpp`: `clipTransformRectFor()` dan `writeTransform()` memakai
    `acquireSource`/`obs_source_get_width` tanpa guard; sekarang di-guard `RONA_HAVE_OBS`
    (fallback ukuran komposisi).
  - `src/nodes/runtime/node_graph_source.cpp`: ditambahkan stub
    `releaseNodeGraphPreviewFeeds()` di cabang `#else` sehingga `node_editor_window.cpp`
    tetap link saat OBS OFF.
  - Hasil: `RONA_BUILD_DIR=/tmp/rona-noobs ./scripts/build-macos.sh Debug --no-obs` dan
    `cmake --build /tmp/rona-noobs --target rona` sukses; `rona-tests` (OBS ON & OFF) lulus.
- **Regresi Metal 3D:** ditambahkan test
  `engine3d stays stable across combined MSAA, shadows, environment and target churn`
  (8 direct light + shadow directional/spot, skybox/IBL, MSAA 4x, 3 tone-map, 12 ukuran
  target untuk eviction cache, `shutdown()` lalu render ulang) — 64 assertion.
- **Verifikasi:** `rona-tests` **7401 assertions / 152 test cases** lulus; `ctest` 2/2;
  UBSan (`-fsanitize=undefined`) bersih untuk seluruh suite; build Debug/Release macOS
  sukses; smoke `obs=1 camera=1 audio_in=1 image=1 media=1 composition=1`; semua project
  `library/projects/*.rona` + `Project/Rona Demo.rona` dibuka via MCP dan di-trigger tanpa
  error/crash.
- **Performa terukur (Mac mini M1 8 GB):** Metal 3D 640×360 + 9 geometri + shadow + MSAA
  + IBL ~1.68 ms/frame; idle app terpaket ~3.7–4.4% CPU (RSS ~238 MB); playback demo
  ~51–60% CPU / ~550 MB (dekode libavcodec/swscale); tidak ada pertumbuhan RSS berarti
  dalam 40 detik playback (`rona-complete-av-demo`).
- **Residual:** BUG-07 placeholder Website belum; VST2 nyata/crash isolation plugin,
  QA hardware TCC/MIDI/multi-monitor, dan Window Capture ScreenCaptureKit belum.


## Pass 4 — kebocoran GPU texture saat ganti project (26 Des 2026, `2037967`)

- **Gejala:** membuka project yang punya clip aktif lalu membuka project lagi berulang kali
  membuat RSS naik linier ~3,6–3,7 MB per siklus (12 siklus: 241 MB → 298 MB). `vmmap`
  menunjukkan `IOAccelerator (graphics)` bertambah 2 region per siklus, masing-masing
  ~3600K dan ~3904K (ukuran texture 1280×720), dan log libobs berisi
  `debug: gs_texture_destroy: called while not in a graphics context` setiap kali project
  diganti. Clicking/trigger biasa tanpa ganti project tidak membocorkan.
- **Akar masalah:** `nodeDestroy()` di `src/nodes/runtime/node_graph_source.cpp`
  (`rona_nodes` source, dipakai clip Text/Node Graph/3D) memanggil
  `gs_texture_destroy(data->texture)` saat source di-release. Saat project diganti,
  `releaseVideoSources()` melepas source dari thread non-main/graphics cleanup dan
  destroy terjadi tanpa graphics context; libobs-metal menolak destroy dan texture GPU
  (serta resource terkait) tidak pernah dibebaskan.
- **Perbaikan:** bungkus `gs_texture_destroy(data->texture)` dengan
  `obs_enter_graphics()` / `obs_leave_graphics()` di `nodeDestroy()` (dan set pointer
  `nullptr`). Pola yang sama sudah dipakai `media_source.cpp` dan `compositionDestroy`.
- **Verifikasi:** 8 siklus open→trigger→open pada `text.rona`: RSS stabil di ~252 MB
  (sebelumnya +~3,7 MB/siklus), warning `gs_texture_destroy ... not in a graphics context`
  hilang (0 occurrence), log `private source 'Text' destroyed` normal. Audit
  `gs_texture_destroy`/`gs_texrender_destroy` lain: `media_source.cpp` dan
  `compositionDestroy` sudah memegang graphics context; `effect_filter.cpp` mask cache
  dipanggil dari render context; sisa destroy di `nodeRender` saat resize juga di render
  callback.
- **Catatan:** test suite tetap **7401 assertions / 152 test cases**, `ctest` 2/2; build
  Debug/Release/`--no-obs` dan smoke diverifikasi ulang setelah perbaikan.


## Pass 5 — verifikasi jalur VST2 macOS (26 Des 2026, `3d740ea`)

Pertanyaan tim: apakah VST2 dianggap tidak didukung? **Tidak** — host macOS tetap
mendukung VST2 2.4 (`.vst` bundle): `VSTPluginMain`/`main_macho` via `dlopen`, `AEffect`
`dispatcher`/`processReplacing`, MIDI events (`effProcessEvents`), parameter, chunk state,
dan editor NSView. Yang belum adalah verifikasi dengan plugin VST2 nyata.

- **Harness verifikasi:** dibuat test synth VST2 2.4 mandiri (tanpa SDK Steinberg; struct
  `AEffect` publik) sebagai bundle macOS arm64 `TestSynth.vst`, lalu diuji lewat
  `VstPluginInstance` (object host + Qt 6.11.1, sama seperti aplikasi):
  - `load("/tmp/vst2_test/TestSynth.vst")` → valid, `name='Rona VST2 Test Synth'`,
    `instrument=1`, `editor=0`, `params=2` (`Gain`, `Waveform`).
  - `setParameter/getParameter` bekerja (gain 0.5 → 1.0, wave 0.0).
  - `processAudio` dengan NoteOn (layers 0..9, 512 frame): `rms=0.3564` (bersuara);
    NoteOff + blok berikutnya: `rms=0.00000` (hening).
  - `saveStateBase64()` (12 char, 8 byte chunk) → ubah gain → `loadStateBase64()` →
    gain kembali `1.000`.
- **BUG-16 ditemukan & diperbaiki:** `loadStateBase64()` VST2 mengembalikan
  `dispatcher(effSetChunk) != 0`; padahal VST2 SDK `AudioEffect` mengembalikan 0 setelah
  `setChunk` berhasil, jadi state yang sudah diterapkan dilaporkan gagal. Kini dispatcher
  dipanggil lalu `return true` (plugin sudah divalidasi punya `kEffFlagsProgramChunks`);
  harness berubah dari `load=0` → `load=1`, `VST2_TEST PASS`.
- **Catatan:** perubahan `vst_host.cpp` berlaku untuk Windows juga. Belum teruji: plugin
  VST2 pihak ketiga nyata (mis. Dexed v1 tidak menyertakan VST2 di rilis 1.1.1 macOS),
  plugin x86_64-only via Rosetta, editor VST2 NSView nyata, dan crash isolation plugin.
  `rona-tests` tetap 7401 assertions / 152 test cases; `ctest` 2/2.


## Pass 6 — verifikasi menyeluruh fitur (26 Des 2026, `224c837`)

- **BUG-17:** `NodeEditorWindow::refreshNodePanel()` (`src/nodes/editor/node_editor_window.cpp`)
  memakai `while (paramForm_->takeAt(0))` pada `QFormLayout`; saat form kosong (Node Editor
  dibuka tanpa seleksi), Qt mencetak `QFormLayout::takeAt: Invalid index 0`. Diperbaiki
  dengan `while (paramForm_->count() > 0)`. Diverifikasi lewat hook `RONA_NODES_OPEN=1` pada
  `hypercube.rona` (3D): warning 0, tidak ada error/crash, frame Syphon jalan.
- **Unit test & CTest:** `rona-tests` **7401 assertions / 152 test cases** lulus; `ctest`
  2/2. Smoke native: `obs=1 camera=1 audio_in=1 image=1 media=1 composition=1`.
- **Semua project:** 10 project `library/projects/*.rona` + `Project/Rona Demo.rona` dibuka
  lewat MCP, semua kolom di-trigger: `ALL_PROJECTS_OK` — frame Syphon maju di tiap project,
  audio berjalan, tidak ada error/warning tak wajar di log.
- **Website/inline HTML:** `website-code.rona` → CEF lazy init bekerja (0 helper saat idle,
  5 proses setelah trigger), inline page disajikan di `http://127.0.0.1:<port>/code/...`,
  video frames maju, RSS ~329 MB, tanpa error.
- **Node Editor + 3D Metal:** hook `RONA_AUTOTRIGGER=1 RONA_NODES_OPEN=1` pada
  `hypercube.rona` membuka editor + render 3D Metal tanpa crash/error; 1280×720 @ Syphon
  frames maju. Catatan performa: 3D node graph (hypercube) ~105–117% CPU satu core di M1
  (render 3D 1280×720 + readback + upload + Syphon, juga tanpa editor terbuka).
- **VST3:** harness Dexed 1.1.1 (`/tmp/vst_harness611`) → `reload with state ok=1`,
  `reload params=64`, cartridge checksum OK.
- **VST2:** harness test synth VST2 (`TestSynth.vst`) → `VST2_TEST PASS` (load, param,
  audio rms 0.356, note-off hening, state restore).
- **HAP:** FFmpeg CLI bundel (`dist/Rona.app/Contents/MacOS/ffmpeg`) memiliki encoder HAP;
  encode uji 160×96 `hap_q` (23.324 B) dan `hap` (13.691 B) berhasil (resolusi harus
  kelipatan 4).
- **Update checker:** log `update check state=2 latest=224c837 message=Sudah sinkron dengan
  branch macos GitHub.`
- **Stabilitas ganti project:** soak test 12 siklus lintas project (1280×720/1920×1080,
  text/sparks/effects) → RSS plateau ~281–287 MB setelah proyek 1080p dimuat (tidak ada
  pertumbuhan linier; perbandingan sebelum BUG-15: +3,7 MB/siklus).
- **Residual manual (butuh hardware/izin):** TCC Screen Recording/Camera/Microphone,
  MIDI controller fisik, interaksi keyboard/mouse di Interactive Website window,
  multi-monitor/projector + Syphon receiver eksternal, plugin VST2 pihak ketiga nyata,
  crash isolation plugin, notarization, placeholder Website (BUG-07).


## Pass 7 — Timeline cable `media.audio → media.video` di Node Editor (26 Des 2026)

Fitur baru (kode bersama macOS/Windows) sesuai rencana
`/Users/3day/.opencode/plan/media-warp-timeline-cable.md`:

- **Port baru `NodePortType::Timeline`**: `media.audio` punya output `timeline` di samping
  `out` (Audio); `media.video` punya input `timeline`. Kabel `media.audio.timeline →
  media.video.timeline` menjadi satu-satunya sumber sinkronisasi audio→video; tanpa kabel
  video **free-running**. Port/kabel berwarna cyan dan bergaya putus-putus; footer kartu
  menampilkan `TL linked` / `free-running` / `TL out`; Properties node video punya baris
  Timeline dengan tombol Select / Disconnect / Connect timeline serta field transport
  di-dim saat linked.
- **ClipGraph v4 + migrasi**: default graph AV menyertakan kabel timeline; project v3
  dimigrasi otomatis satu kali (`ensureClipGraph`), sedangkan graph v4 yang kabelnya
  sengaja dilepas tidak disambung ulang. Helper `clipGraphTimelineLinks()` /
  `clipGraphTimelineDriverFor()`.
- **Transport per voice**: `AudioEngine` menerbitkan `MediaTransport` per `voiceId`
  (`clipId << 32 | audioNodeId`): `timelineSeconds`, `sourceSeconds` (warp: invers marker
  map), `beat`, `velocity`, `playing`, `generation`. `rona_media` membacanya lewat setting
  `transport_key`; `main_window` memilih native transport berdasarkan kabel.
- **Node graph path**: `NodeVideoFeed` diubah menjadi seekable/target-time
  (`frameAt(seconds, playing, generation)` dengan seek/preroll FFmpeg, cache frame, feed per
  `(asset, transportKey)`); `NodeGraphSource` menerima `clip_id` dan `renderVisual` membaca
  transport untuk node `media.video` yang punya kabel timeline, sehingga warp/loop ikut
  bekerja walau video melewati node efek visual.
- **Drop AV di Node Editor**: probe stream audio via FFmpeg; video ber-audio membuat/mengganti
  pasangan `media.video` + `media.audio` + kabel timeline; video-only hanya `media.video`
  (lane audio pasangan lama dibersihkan); audio-only tetap `media.audio` (lane ekstra
  Ctrl/Shift dihormati).
- **Verifikasi runtime (macOS, build Debug):**
  - Project uji AV + warp (`/tmp/av_warp.rona`, 6 dtk 640×360 + sine 440 Hz, 12 beat @120
    BPM, loop 4 beat): source `rona_media` dibuat dengan `transport_key=clipId<<32|3`,
    `follows=1`, `sourceSeconds` maju mengikuti peta warp (0 → 0.77 → 1.77 → 2.77 dtk),
    audio `warp=1`, `voices=1`, `peak=0.089`, frames Syphon maju.
  - Project uji warped + visual chain (`media.video → colorize → clip_output.video`):
    source `rona_nodes`; log `rona-nodes: media.video ... source=0.267 timeline=0.533
    beat=1.07 playing=1` → `source=0.768 timeline=1.536 beat=3.07` (peta marker 6 dtk = 24
    beat), membuktikan video di balik node efek mengikuti timeline warp audio.
  - Kabel timeline dilepas (v4): visual chain menjadi free-running (tidak ada log transport
    `rona-nodes`), video tetap berjalan mandiri; project v3 tanpa kabel dimigrasi otomatis
    → `rona_media` + transport aktif.
  - Unit test baru `ClipGraph timeline cable links media.audio to media.video and migrates
    v3`: **7571 assertions / 154 test cases** lulus; `ctest` 2/2; smoke native lulus;
    build Debug, Release, `Debug --no-obs` sukses.
- **Residual:** pengujian visual manual drag kabel/drop AV di UI Node Editor dan benchmark
  fps untuk visual chain + warp belum diukur formal; tetap disarankan QA manual + Windows
  build check.


## Pass 8 — Audit fitur `media.audio` & `media.video` (26 Des 2026, `d110747`)

Cakupan: seluruh parameter & perilaku node `media.audio` / `media.video` (ClipGraph v4,
timeline cable, jalur langsung `rona_media`, jalur visual chain `rona_nodes`, warp cache,
engine clock, UI Node Editor, drop AV). Diuji dengan project uji AV 6 dtk 640×360
(video + sine 440 Hz) untuk tiap skenario.

| Fitur | Hasil audit |
|---|---|
| Timeline cable linked (direct `rona_media`) | ✅ `transport_key=clipId<<32|3`, `follows=1`, `sourceSeconds` mengikuti transport |
| Timeline cable linked lewat node visual (`colorize`) | ✅ `rona_nodes` + `NodeVideoFeed::frameAt`, `sourceSeconds`/`beat` mengikuti peta warp |
| Kabel timeline dilepas (v4) | ✅ video free-running, tidak ada log transport; audio tetap berjalan |
| Migrasi project v3 tanpa kabel | ✅ otomatis dapat kabel + `rona_media` transport aktif |
| Warp `stretch` (cache Bungee) | ✅ `warp=1`, `voices=1`, `peak=0.089`; `sourceSeconds` mengikuti marker (6 dtk = 24 beat) |
| Warp loop dalam beat (4 beat) | ✅ `sourceSeconds` berputar dalam window loop yang benar (0–1 dtk pada uji) |
| Trim + loop non-warp (in 1 dtk, out 3 dtk) | ✅ `published` bergerak dalam 1..3 dtk dan wrap |
| Beat loop (`beat_loop=2`, `beats=4` → 2 beat = 1 dtk) | ✅ loop 1..2 dtk terverifikasi; **BUG-19** ditemukan & diperbaiki (`PlaybackPolicy::beat_loop_beats`) |
| Pause (`direction=pause`) | ✅ `published` tetap di posisi awal, velocity 0; audio hening |
| Reverse (`direction=reverse`) | ✅ `published` menurun (2.968 → 1.965 dtk) dengan wrap |
| Audio di-mute | ✅ **BUG-18** ditemukan & diperbaiki: lane muted dikompilasi sebagai voice senyap (`volume=0`) sehingga timeline tetap jalan; `peak=0.000`, video tetap mengikuti transport 1..3 dtk wrap |
| Audio gain/pan/volume | ✅ dihitung di `buildGraphLaneSpec` (volume node, sample gain, pan, layer/bus/master); tidak berubah |
| Pitch / `stretch_mode` | ✅ `PlaybackPolicy` pitch/stretch diteruskan ke `StretchVoice` (test unit existing) |
| Unlinked visual chain / BPM sync / offset/av_offset | ⚠️ jalur linked terverifikasi; free-running `NodeVideoFeed` belum menerapkan trim/speed/direction/play_mode node (hanya forward loop) — residual; `direction=random_direction` untuk lane engine saat ini diperlakukan forward |
| Unit test / CTest / smoke | ✅ **7581 assertions / 155 test cases**; `ctest` 2/2; smoke native lulus; build Debug/Release/`--no-obs` |
- **Catatan audit:** semua skenario di atas dijalankan lewat build Debug macOS dengan
  `RONA_TIMELINE_DEBUG=1` (log `rona-media`/`rona-nodes`) dan `audio.log`; tidak ada
  error/warning tak wajar (selain peringatan libobs lama).


## Pass 9 — Sinkronisasi Panel Audio Clip ↔ node `media.audio` (26 Des 2026, `616f6c2`)

- **BUG-20 (slider trim node tidak berubah setelah trim dari Audio Clip panel):**
  - Panel `onEdit` sudah menulis `in_point`/`out_point`/audio_edit ke node `media.audio`
    lalu memanggil `nodeEditor_->setGraph(editorGraph)` saat gesture selesai.
  - `NodeEditorWindow::setGraph()` memakai `canvas_->setGraph()` yang **menghapus
    `selection_`/`selected_`** dan memanggil `onSelection_` → panel Properties kembali ke
    "Select a node" (slider node `media.audio` tidak menampilkan nilai baru).
  - Diperbaiki: `setGraph()` memakai `canvas_->applyGraphContent(graph)` yang
    mempertahankan node terpilih, pan/zoom, lalu `refreshNodePanel()`; node terpilih tetap
    `media.audio` dan slider trim (`in_point`/`out_point`) langsung menampilkan nilai baru.
- **BUG-21 (mirror Node Editor → Clip/Audio Clip panel pada AV ClipGraph):**
  - `syncClipFromClipGraph()` sebelumnya memakai `media.video` sebagai primary untuk
    semua parameter; akibatnya edit `in_point`/`out_point`/`direction`/`sample_gain_db`/
    `pitch`/audio_edit pada node `media.audio` tidak tercermin di `clip.*` yang dibaca
    Audio Clip panel.
  - Diperbaiki: untuk AV ClipGraph, `media.video` hanya memasok identitas visual
    (`source`/asset, `opacity`, `cue_points`, `media_secs`), sedangkan `media.audio`
    memasok transport/trim/warp/audio (`in_point`, `out_point`, `cue_point`, `play_mode`,
    `direction`, `transport_mode`, `speed`, `bpm_multiplier`, `beat_loop`, `beats`,
    `volume_db`, `sample_gain_db`, `pan`, `pitch`, `stretch_mode`, `av_offset_ms`,
    `audio_edit`). Test baru memverifikasi mirror ini.
  - Multi-lane: tombol **Edit Warp / Audio…** pada node `media.audio` sekarang membawa
    `nodeId`; `refreshAudioClipPanel()` memilih node target berdasarkan `nodeId` +
    `clipId` (fallback node audio pertama). Panel `onEdit` memanggil
    `clipGraphSetAudioLaneState(..., audioNodeId)` ke node target saja (lane lain tidak
    tertimpa); helper `clipGraphAudioFileForNode` / `clipGraphAudioEditForNode`. Panel
    tidak lagi memanggil `syncClipGraphFromClip` penuh untuk ClipGraph v4 agar lane lain
    dan parameter video node tidak tertimpa.
- **Verifikasi:** unit test baru `ClipGraph AV mirror takes audio params from media.audio
  and targets one lane` → **7605 assertions / 156 test cases** lulus; `ctest` 2/2; build
  Debug/Release/`Debug --no-obs`; smoke native lulus.


## Pass 10 — Fix video freeze setelah trim & lepas timeline cable (26 Des 2026, `24ba54d`)

Laporan pengguna: setelah trim dari Panel Audio Clip, slider node sudah ikut berubah dan
audio loop sesuai, tetapi video membeku — dan tetap beku setelah kabel timeline dilepas.

- **BUG-22 (freeze video di visual chain setelah trim):**
  - `NodeVideoFeed::frameAt` memakai `firstPts` yang diisi dari frame pertama **setelah
    seek**. Untuk trim yang mulai di `in` (mis. 2.5 dtk), seek ke 2.5 dtk lalu frame
    pertama dianggap rel 0 sehingga target 2.5..5.5 dtk dicari 2.5 dtk lebih jauh
    (file 5..8 dtk → EOF pada file 6 dtk) → frame terakhir tertahan (beku).
  - Diperbaiki: origin presentasi memakai `stream->start_time × time_base` bila tersedia
    (fallback frame pertama hanya bila stream tidak punya start_time); perhitungan seek
    `fileTime = target + origin` dan rel PTS konsisten. Diverifikasi dengan trim 2.5–5.5 dtk
    pada `media.video → colorize → clip_output`: frame Syphon berubah terus dan loop sesuai.
- **BUG-23 (freeze setelah kabel timeline dilepas):**
  - `NodeVideoFeed` yang pernah menerima `frameAt` tetap `hasTarget_ = true`; `renderVisual`
    saat tanpa kabel hanya memanggil `latest()`, sehingga worker tetap parkir di target
    terakhir → gambar beku.
  - `clipUsesNativeMediaVideo()` / `effectiveSourceKey()` juga masih memakai predikat lama
    (`clipVideoFollowsWarp`/`clipUsesEngineLoopVideo`) sehingga perubahan status kabel tidak
    mengganti source key (direct lane tetap `rona_media` ber-transport).
  - Diperbaiki: `NodeVideoFeed::setFreeRunning()` dipanggil saat `media.video` tidak punya
    input timeline (worker kembali ke loop lokal dari awal); `clipUsesNativeMediaVideo()`
    timeline-aware: clip AV dengan `media.audio` hanya memakai native transport saat kabel
    timeline tersambung; tanpa kabel direct lane menjadi `ffmpeg_source` free-running (source
    key berubah → source diganti), visual chain memakai `NodeVideoFeed` free-running.
- **Verifikasi:** `T_FxLate` (trim 2.5–5.5 dtk, `colorize` chain) frame berubah kontinu;
  `T_DirectLinked`/`T_FxLinked` loop 1–3 dtk tetap sinkron; `T_DirectUnlinked`/
  `T_FxUnlinked` free-running berjalan; unit test **7605 assertions / 156 test cases**;
  `ctest` 2/2; build Debug/Release/`Debug --no-obs`; smoke native lulus.


## Pass 11 — Layout monitor & glitch/kedip (26 Des 2026, `d552082`)

Laporan pengguna: kadang layout Composition Monitor bermasalah dan sempat glitch/kedip;
penyebab layout yang terkonfirmasi: **lebar monitor ikut melebar mengikuti panjang nama
file** yang ditampilkan di footer.

- **BUG-24 (monitor melebar karena nama file panjang):**
  - Footer Preview Monitor memakai `QLabel` biasa untuk `previewInfo_`
    (`PREVIEW - Selection - <clip name> - WxH`). `sizeHint`/`minimumSizeHint` QLabel
    mengikuti panjang teks, sehingga nama file yang panjang memaksa dock kanan melebar dan
    ikut melebarkan Preview Monitor + Composition Monitor (satu kolom dock kanan).
  - Diperbaiki: `previewInfo_` memakai `ElidedLabel` (elide kanan sesuai lebar tersedia,
    `QSizePolicy::Ignored`, tooltip berisi teks lengkap). Diverifikasi dengan hook ukur:
    teks 180 karakter tidak mengubah lebar `previewDock`/`programDock` (tetap 676 px).
- **BUG-25 (glitch/kedip saat resize / pindah dock):**
  - `PreviewDisplay::drawCallback` memakai `viewW_`/`viewH_` milik widget Qt, padahal
    libobs memanggil callback dengan ukuran swap chain frame itu (`cx`, `cy`). Saat resize,
    satu frame bisa memakai ukuran widget baru di swap chain lama → gambar bergeser/gepeng
    sekejap (kedip). Sekarang callback memakai `cx`/`cy` dari libobs untuk semua layout.
  - `restartDisplay()` dulu selalu `obs_display_destroy` + create ulang; dipanggil pada
    dock move/float/visibility dan `WinIdChange` → flash hitam. Sekarang swap chain dipakai
    ulang bila native window (`WId`) sama (hanya resize + re-enable), recreate hanya bila
    `WId` benar-benar berubah; restart dari `WinIdChange` di-coalesce.
- **Verifikasi:** runtime `RONA_DOCK_FLOAT=program` + project AV (`Pending`) → log `rona-fit`
  menunjukkan region fit mengikuti ukuran swap chain baru (526x120 → 526x218 → 676x294),
  output Syphon tetap hidup, tanpa crash; test **7607 assertions / 156 test cases**;
  `ctest` 2/2; build Debug/Release/`Debug --no-obs`; smoke native lulus.


## Pass 12 — Composition Monitor berkedip & Syphon frame hitam (26 Des 2026, `1fbed8e`)

Laporan pengguna: layout sudah lebih baik, tetapi Composition Monitor berkedip.

- **BUG-26 (kedip gelap Composition Monitor + Syphon black frames):**
  - `renderCanvas()` memanggil `platform::SpoutSender::instance().send()` di akhir render
    kanvas. `SpoutSender::send` memanggil `gs_flush()` untuk memastikan tekstur siap, padahal
    `renderCanvas` dipanggil dari dalam draw callback monitor: flush memecah command buffer
    display (clear + render kanvas di buffer A, sprite monitor di buffer B) sehingga blit
    swap chain (CVDisplayLink) bisa menyalin render target sebelum sprite tergambar → monitor
    menampilkan frame gelap sekejap. Hanya Composition Monitor yang selalu memanggil
    `renderCanvas` tiap frame, jadi hanya monitor itu yang berkedip.
  - Copy Syphon memakai `MTLCommandQueue` terpisah tanpa sinkronisasi dengan queue OBS;
    pengukuran client Syphon kontinu menemukan **19 dari 61 frame hitam**.
  - Diperbaiki: publikasi dipindah ke setelah sprite monitor selesai di-encode
    (`drawCompositionFrame` / `compositionRender`), dideduplikasi per video frame; di
    `SpoutSender::send` (macOS) ditambahkan sinkronisasi ringan 2×2 region copy +
    synchronous stage readback sebelum publish sehingga queue OBS sudah selesai.
  - Verifikasi: client Syphon kontinu 4 dtk → **241 frame, 0 hitam**, ~60 fps; project AV
    pengguna 3 dtk → **181 frame, 0 hitam**, 73 hash frame berbeda; log tanpa error
    `device_copy_texture_region`; test 7607 assertions / 156 test cases; `ctest` 2/2; build
    Debug/Release/`Debug --no-obs`; smoke native lulus.


## Pass 13 — Drag video ke cell berisi video: replace audio+video, effect tetap (26 Des 2026, `92f2ebf`)

Laporan pengguna: drag video ke cell yang sudah ada video tidak mereplace; minta replace
audio+video tanpa mengubah effect.

- **BUG-27 (drop media ke cell terisi):**
  - Sebelumnya drop video ke clip split-graph hanya memanggil
    `clipGraphSetMediaAsset(clip, audio=false, ...)` sehingga `media.audio` tetap memakai
    file lama (audio lama terus berbunyi); fallback `placeClipAt` mengganti seluruh clip
    sehingga effect/transform hilang.
  - Diperbaiki: domain `clipGraphReplaceMediaAsset(clip, asset, hasAudio, duration)`
    mengganti asset + `data.source` (`local_file`) + `media_secs` pada lane `media.video`
    dan `media.audio` terkait, mereset `audio_edit`/`cue_points` file lama, dan menghapus
    lane audio pasangan bila file baru tanpa audio (lane audio dibuat lagi bila file AV
    menggantikan clip video-only). Node effect visual di ClipGraph, cable ke `clip_output`,
    `clip.effects`, transform, pos/scale, opacity, blend, modulasi dan audio mix tidak
    disentuh.
  - `MainWindow::replaceClipMediaPreservingEffects` membangun clip pengganti dari clip lama
    (nama otomatis mengikuti nama file baru bila nama lama = base nama file lama; nama
    custom dipertahankan) lalu `placeClipAt` memberi clip id baru (thumbnail & decoder
    baru); cell yang sedang aktif langsung diputar dengan media baru (`fire=wasActive`).
    Drop file audio-only pada cell video tetap mengganti lane audio saja.
  - Verifikasi runtime hook: clip dengan effect clip `bloom`, transform `pos_x=42`,
    `scale_x=120`, dan node graph `colorize`; drop `/tmp/rona_av_test2.mp4` →
    `effects=1 bloom`, `pos_x=42`, `scale_x=120`, `fxNodes=1 colorize`,
    `videoAsset=audioAsset=/tmp/rona_av_test2.mp4`, cell tetap `active=1`, audio baru
    berjalan (`peak=0.09`), Syphon 20 frame / 20 hash berbeda / 0 hitam tanpa error.
  - Test baru `ClipGraph replace media asset swaps audio+video and keeps effects` →
    **7659 assertions / 157 test cases**; `ctest` 2/2; build Debug/Release/`Debug --no-obs`;
    smoke native lulus.


## Pass 14 — Audit layout: semua panel bebas di-resize (26 Des 2026, `4154927`)

Audit `minimumSizeHint` semua `QDockWidget` dan content-nya menemukan batasan berikut:

| Panel | Minimum sebelum | Minimum sesudah | Perubahan |
|---|---:|---:|---|
| Preview Monitor | 276×169 | 189×94 | max-height rasio dihapus, footer ElidedLabel, tombol footer tidak fixed width, min display 80×45 |
| Composition Monitor | 244×169 | 80×94 | max-height rasio dihapus, `outputRes_`/`monitorFps_` ElidedLabel |
| Layer Control | 265×165 (tapi auto-snap) | 265×165 | snap-back tinggi dihapus; grid body melebar/mengecil mengikuti dock |
| MIDI Clip | 638×264 | ~54–80×184–210 | toolbar jadi strip scroll horizontal; tools rail + macro strip di-scroll/di-splitter; canvas min 80 |
| Audio Clip | 636×253 | 126×132 | header jadi strip scroll horizontal; rail + canvas pakai QSplitter; rail di-scroll; canvas min 80 |
| Dashboard | 475×235 | 120×141 | toolbar scroll horizontal; canvas min 120×68 |
| Layer / Composition | 80×59 / 171×173 | 42×59 | dibungkus QScrollArea (`widgetResizable`) |
| Window minimum | 989×761 (936×613 fresh) | 550×587 | min-width tab dock 96 px dihapus (elide), status hint jadi ElidedLabel |
| Clip / Sources / Effects / Files | 108×129 / 264×129 / 285×138 / 153×125 | tetap | sudah scroll/tree-based dan bebas resize |
| Group | 113×65 (placeholder) | tetap | tersembunyi |

- Semua dock memakai `Movable | Floatable | Closable` dan `Qt::AllDockWidgetAreas`; nesting/tab/float didukung. Dashboard kini ikut di `refreshDockHeaders`, restyle tema, dan hook `RONA_DOCK_FLOAT` (`dashboard`, juga `midi`, `audio`).
- Verifikasi runtime: fresh layout minimum window **550×587**; resize ke 760×600 berhasil, semua dock ditampilkan bergantian (Audio/MIDI/Clip/Dashboard), monitor tetap fit (`rona-fit view=378x50 canvas=640x360`), Syphon kontinu 0 frame hitam, tanpa crash. Test 7659 assertions / 157 test cases; `ctest` 2/2; build Debug/Release/`Debug --no-obs`; smoke native lulus.


## Pass 15 — Dock drag preview & guide (26 Des 2026, `ad58336`)

Permintaan pengguna: saat click-drag panel untuk memindahkannya, tidak ada preview/guide
sehingga tidak terlihat apakah panel berhasil dipilih/dipindah.

- **Drag ghost**: begitu drag melewati ambang (tab panel atau title bar dock tunggal),
  muncul pill mengambang yang mengikuti kursor berisi judul panel + panah + aksi yang akan
  terjadi (mis. `Clip → Tab with Preview Monitor`, `Clip → Split left of Preview Monitor`,
  `Dashboard → Float panel`, `Composition Monitor → Release to keep in place`).
- **Drop-zone preview**: window overlay transparan di atas MainWindow (top-level agar berada
  di atas view Metal libobs yang berupa NSView native) menggambar kotak preview accent +
  border + label aksi sesuai zona:
  - tengah panel target (area 28%..72%) → **Tab with <panel>**, preview = rect panel target;
  - tepi kiri/kanan/atas/bawah panel target (28%) → **Split left/right/above/below <panel>**,
    preview = setengah rect target di sisi tersebut;
  - area kosong/window edge → **Dock left/right/top/bottom**, preview = setengah area dock;
  - di luar window → **Float panel** (preview disembunyikan, ghost tetap mengikuti kursor);
  - di atas panel sendiri/tab sendiri → **Release to keep in place** (tidak ada perubahan).
- **Drop semantics**: Tab → `addDockWidget` + `tabifyDockWidget`; Split → `splitDockWidget`
  relatif ke panel target (urutan diverifikasi: kiri/kanan/atas/bawah mendarat di sisi yang
  benar); Edge → `addDockWidget` area; Float → `setFloating(true)` + posisi cursor.
  Setelah drop: `setStatusNotice("Panel ...")`, overlay/ghost disembunyikan, cursor override
  dipulihkan, header dock di-refresh. Escape membatalkan drag.
- **Verifikasi**: simulasi event drag pada tab bar & title bar (fresh layout): tab drop Clip
  ke Preview Monitor → `Tab with Preview Monitor`, `clipTabbedWithPreview=1`, preview overlay
  676×258, ghost tampil; split-left Layer ke Preview Monitor → `layerLeftOfPreview=1`;
  split-right Audio Clip ke Preview Monitor → `audioRightOfPreview=1`; title-bar drag
  Composition Monitor ke luar window → floating & overlay tersembunyi. Test 7659 assertions
  / 157 test cases; `ctest` 2/2; build Debug/Release/`Debug --no-obs`; smoke native lulus.

- **Tuning visual (lanjutan):** highlight drop-zone + ghost dipergelap — accent asli
  `#80FFD2` di-`darker(185)` untuk preview dan `darker(175)` untuk ghost, alpha fill/glow/
  border diturunkan (fill 34, glow 40, border 2.0 px), teks pill memakai accent yang lebih
  redup (`lighter(125)`) dan teks ghost `#D9E0E0`.
