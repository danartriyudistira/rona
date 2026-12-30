# Catatan Sinkronisasi Divisi Windows — Rilis v0.2.2 (sebelumnya v0.2.1)

> **PERINGATAN / WARNING (28 Des 2026): Timeline UI disembunyikan sementara di `main` dan `macos`.**
> Panel Timeline, menu Panels > Timeline, drag/drop Session ke Timeline, dan aksi Add at
> Playhead dinonaktifkan lewat flag `kTimelineFeatureEnabled = false` di `main_window.cpp`.
> Model M1 (format v3/pool/placement) dan core M2 (`SongClock`/`TimelinePlayer`) tetap ada
> agar project lama aman, tetapi **jangan mengaktifkan atau merilis UI/workflow Timeline
> sebelum diskusi dan evaluasi fitur-fitur sebelumnya selesai**. Tim macOS: jangan
> menghapus flag ini saat membangun rilis berikutnya.


> **PEMBERITAHUAN TIM WINDOWS (28 Des 2026) — v0.2.10 adalah rilis FINAL lini v0.2.**
> - **Jangan menaikkan nomor versi** (`CMakeLists.txt`, `src/rona.rc`, `installer/macos/Rona.Info.plist`,
>   `installer/windows/Rona.iss`, `scripts/package-release*.ps1`, `update_checker`, `project.cpp`,
>   README) dan **jangan membuat tag/GitHub Release baru** selama pengembangan **v0.3.0 Timeline**
>   belum selesai dan disetujui bersama.
> - Untuk Windows, cukup selesaikan satu paket terakhir: build dari **`main` terbaru** (`v0.2.10` + perbaikan Freeze/Cook HAP Alpha
>   setelah `e336e84`) lalu unggah **`Rona-v0.2.10-win64-setup.exe` + `.sha256`** ke release `v0.2.10`
>   (`git pull` → `.\scripts\release-windows.ps1 -Upload`). Setelah itu **bekukan rilis**.
> - Pekerjaan berikutnya adalah **v0.3.0 mengikuti `docs/roadmap-v0.3-timeline.md`**. Semua
>   perubahan Timeline dibangun di atas versi `0.2.10` (tanpa bump versi) dan **UI/workflow
>   Timeline tetap di belakang `kTimelineFeatureEnabled = false`** sampai fungsi Timeline
>   benar-benar berfungsi sesuai mindset & workflow dan dievaluasi/disetujui bersama.
> - Rilis **v0.3.0** baru dibuat setelah seluruh milestone Timeline (M1–M4, playback song,
>   edit sequence, save/undo, integrasi AudioEngine/renderer) berfungsi penuh & lolos uji.

Dokumen ini untuk tim build Windows (`rona.exe` / `Rona-v0.2.2-win64-setup.exe`). Semua perubahan
di bawah sudah ada di `main` (dan `macos`) per commit `903a0f8` + pekerjaan v0.2.2
(`timeline_playback`, `timeline_panel`, demo `.rona`, release v0.2.1). Tujuannya agar fitur
Windows dan macOS seimbang.

## 1. Wajib di-pull & rebuild

Commit Windows terakhir yang dirilis adalah `d7e9696` (27 Des). Sejak itu `main` sudah
menerima banyak commit lintas platform (macOS + Windows). Tim Windows **harus pull `main`
terbaru** lalu rebuild `rona.exe`, `rona-tests`, `rona-bench`, dan paket ZIP.

Perubahan bersama yang belum ada di build Windows rilis lama:

- **Media storage reference/pack/unpack + cleanup** (`e5ca21a`, `d7e9696`, `22a88b5`):
  default `.rona` reference, Pack Selected/All, Unpack, Cleanup, atomic save, zip-slip guard,
  path relatif/absolut lintas OS (`C:/...`, `\\`), URL halaman browser relatif.
- **v0.3 M1 Timeline model** (`3dd876f`, `2dbd6b3`): ticks PPQ 1920, pool, placement,
  format v3, repair/validasi/snapshot; `ClipIndex` menghitung referensi Timeline/pool.
- **glTF drop → 3D clip** (`651a07a`, `63a3f56`): background transparan default
  (`render3d.clear_alpha=0`), 10 slider transform `geo3d` di Clip > Parameters, tombol
  **Open Camera View...** & **Open Light Editor...** di Clip panel.
- **3D Camera/Light Editor** (`75f5a0d`, `1b19a99`, `a84dfcd`, `af9e94e`, `7d6d4fd`,
  `1ab52e7`, `e588ad0`): right-drag pan, Light POV (preview dari posisi/arah light),
  orbit/pan/dolly kamera-like untuk light spot/point, wheel dolly, Shift+wheel intensity,
  Ctrl+wheel range, slider ParamSlider untuk Intensity/Range/Spot/FOV/Near/Far, dropdown
  **Light** untuk switch antar beberapa `light3d` dalam satu clip.
- **Custom theme + Save Layout** (`63a3f56`): tema custom 27 role warna,
  `themes.json`, `View > Save Layout`.
- **UI anti-terpotong** (`4671f97`, `8698740`): Preferences Audio scrollable, tab tidak
  elide, label `setMinimumWidth`.
- **v0.2.1 M2/M3**: `SongClock` + `TimelinePlayer` (`src/rona/domain/timeline_playback.*`)
  dan dock **Timeline** (`src/rona/ui/timeline_panel.*`, klik ruler seek, Add at Playhead,
  drag clip dari grid Session ke baris Timeline, zoom).

## 2. Build & packaging Windows yang perlu disesuaikan

| Item | Aksi untuk Windows |
|---|---|
| CMake sources | Pastikan project VS/CMake Windows mengompilasi source baru: `src/rona/domain/timeline_playback.cpp`, `src/rona/ui/timeline_panel.cpp`, `src/rona/domain/cook.cpp`, `src/media/{cook_job,optimize_job,media_probe}.cpp`, `src/syntetika/media/media_optimize.cpp`. `CMakeLists.txt` sudah memuat semuanya. |
| Demo project | `library/projects/Rona Demo V020.rona` (825 KB, media **packed** di dalam arsip) sudah dibuat ulang lewat `tools/demo_project.cpp --assets tools/demo_assets --out ...`. Salin ke `resources/projects/` di paket Windows (bukan `Project\\` terpisah) agar auto-open pertama kali & test hook `RONA_TEST_DECK` menemukannya. |
| Demo assets | `media/demo/` (audio/video HAP/glTF/image/svg) harus ada di `resources/demo/` dalam paket Windows. Jangan menaruh folder demo di luar folder app. |
| ffmpeg | `HapConvertJob::ffmpegExecutable()` cross-platform: Windows mencari `ffmpeg.exe` di `Contents/MacOS`/`resources`/PATH; pastikan `ffmpeg.exe` + `ffprobe.exe` bundled di folder `rona.exe`. Pesan error OptimizeJob/CookJob sudah netral. |
| Fixture smoke | `tests/fixtures/smoke-playback.rona` sudah dikembalikan; `scripts/smoke-playback.sh` / `smoke-release.ps1` harus bisa menjalankannya. |
| Version | Versi saat ini `0.2.10`: CMake `project(rona VERSION 0.2.10)`, `src/rona.rc` `FileVersion`/`ProductVersion` `0.2.10` (numeric `0,2,10,0`), `update_checker` fallback `0.2.10`, `scripts/package-release.ps1` default `0.2.10`. Pastikan resource `.rc` Windows ikut ter-update. |
| Release asset | Mulai v0.2.10 Windows dirilis sebagai **installer Inno Setup** `Rona-v0.2.10-win64-setup.exe` + `.sha256` (`installer/windows/Rona.iss`, dikompilasi `scripts/package-release.ps1`), bukan ZIP portable. Upload ke release `v0.2.10` dan update release notes Windows agar sejajar dengan catatan macOS. |

## 3. Perbedaan platform yang perlu dicek visual di Windows

1. **High-DPI / font**: perbaikan label `setMinimumWidth` dan `QScrollArea` Preferences
   sudah lintas platform; capture ulang Preferences & Theme Editor di Windows pada skala
   100%, 125%, 150%. Hook `RONA_PREF_CAPTURE=<prefix>` (macOS/Linux & Windows) menghasilkan
   PNG tiap tab.
2. **Tab bar Preferences**: stylesheet tab eksplisit (`QTabWidget#preferencesTabs`) harus
   tetap menampilkan label penuh di style Windows (Fusion/WindowsVista).
3. **Timeline dock**: `QMainWindow` dock & `QSplitter`/tabify bottom (Dashboard + Timeline)
   sama; cek layout tersimpan lama (`layout.ini`) otomatis menambahkan dock Timeline lewat
   fallback `restoreLayout`.
4. **Shortcut**: `Ctrl+Alt+L` (Save Layout) dan shortcut timeline mengikuti Qt `Ctrl` yang
   dipetakan ke Cmd di macOS; di Windows tetap Ctrl.
5. **HAP encoder**: build Windows harus menyertakan FFmpeg dengan encoder `hap` + snappy
   (sudah ada di paket lama); smoke `RONA_COOK_SMOKE=1`, `RONA_COOK_AUDIO_SMOKE=1`,
   `RONA_THEME_SMOKE=1`, `RONA_SMOKE=1` harus lulus di runner Windows.
6. **Spout/Syphon**: hanya label platform (Spout2 di Windows, Syphon di macOS); tidak ada
   perubahan API Spout di commit terbaru.

## 4. Verifikasi minimal sebelum rilis Windows v0.2.2

- [ ] `cmake --build build --target rona rona-tests rona-bench rona-demo-project`
- [ ] `rona-tests` (target ≥ 9046 assertions / 210 test cases) lulus
- [ ] `ctest --output-on-failure` lulus (termasuk `framework-boundaries`)
- [ ] `RONA_SMOKE=1` → `obs=1 camera=1 audio_in=1 image=1 media=1 composition=1`
- [ ] `RONA_THEME_SMOKE=1` → `theme smoke ok=1` (set `APPDATA` ke temp agar tidak mengubah tema user)
- [ ] `RONA_UPDATE_SMOKE=1` → `update smoke ok=1 staged=1`
- [ ] `RONA_COOK_SMOKE=1` → `cook smoke ok=1 hap=1 frames=15`
- [ ] `RONA_COOK_AUDIO_SMOKE=1` → `cook audio smoke ok=1 ... recook=1 ...`
- [ ] `scripts/smoke-playback.sh` / `smoke-release.ps1` → `ok=true`, `transport_events_dropped=0`
- [ ] `scripts/package-release.ps1` menghasilkan ZIP + docs + demo project di dalam resources
- [ ] Visual check Preferences/Theme Editor/Timeline/Light Editor pada DPI 100%/125%/150%

## 5. Catatan status fitur (per 28 Des 2026)

| Fitur | macOS | Windows (rilis lama `d7e9696`) | Status target |
|---|---|---|---|
| Media reference + Pack/Unpack/Cleanup | ✅ | ❌ belum di build lama | synced via shared code |
| Timeline M1 model + format v3 | ✅ | ❌ | synced |
| glTF drop 3D + transparent + slider transform | ✅ | ❌ | synced |
| Open Camera View + Light Editor, Light POV, multi-light switch | ✅ | ❌ | synced |
| MIDI DAW toggle, Freeze/Cook audio, Batch Optimize Media | ✅ (sync `f63f96f`/`14c0c30`) | ✅ mulai `f63f96f`/`14c0c30` (perlu rebuild) | rebuild dengan fix terbaru |
| Custom theme + Save Layout | ✅ (`63a3f56`) | ✅ kode sama, perlu rebuild | rebuild |
| UI anti-terpotong Preferences | ✅ (`4671f97`,`8698740`) | perlu verifikasi DPI | visual check |
| Add-on Manager Phase 1 (**Preferences > Add-ons**, P0RT4L v3.1, SHA-256, ZIP/TAR.GZ, uninstall, ZIP lokal, Source Grid) | ✅ kode + test + smoke `RONA_ADDON_SMOKE=1` | ✅ kode sama di `main` (paket `P0RT4L-3.1-Windows.zip`), perlu rebuild + verifikasi | rebuild dengan `main` terbaru |
| v0.2.1 M2 core (`SongClock`,`TimelinePlayer`) + M3 dock Timeline | ✅ core + panel (UI Timeline **disembunyikan via `kTimelineFeatureEnabled=false`** di `main_window.cpp`; M1/M2 tetap utuh) | ❌ | synced; jangan tampilkan panel sebelum flag dibuka |
| In-app updater | ✅ macOS (`v0.2.2`) | ✅ kode Windows di `main` (download/verifikasi/ekstrak/versi + helper swap/rollback) | build & upload paket ZIP Windows |

## 6. Yang belum selesai di kedua platform (jangan diasumsikan sudah ada)

- M2 live integration penuh ke AudioEngine callback + renderer override (core `SongClock`/
  `TimelinePlayer` + test sudah ada; wiring audio callback/automation masih bertahap).
- M3 editing penuh (move/trim/split/loop-extend/delete/nudge, undo timeline) dan M4/M5.
- CI GitHub Actions `.github/workflows/` belum bisa di-push dari mesin ini (token tidak
  punya scope `workflow`); jalankan `scripts/ci-local-macos.sh` / `scripts/ci-windows-workflow.yml`
  secara lokal, lalu owner repo perlu menyalin workflow ke `.github/workflows`.

## 7. In-app updater — macOS (v0.2.2) & Windows (paritas di `main`)

Update in-app tanpa instal ulang tersedia di kedua platform: `UpdateChecker` membaca GitHub
Releases + aset ZIP/`.sha256`, UI splash/About punya tombol **Update Sekarang**, menu
**Help > Check for Updates...**, dan `UpdateInstaller` melakukan download → verifikasi
ukuran & SHA-256 → ekstrak → validasi paket/versi → swap aplikasi → relaunch/rollback.
Smoke: `RONA_UPDATE_SMOKE=1` (kini berjalan di macOS dan Windows).

Implementasi Windows (sudah ada di `main`):
- `UpdateChecker` memilih aset `Rona-<tag>-win64-setup.exe` + `.sha256` pada build Windows
  (`_WIN32`), dengan fallback ke aset `-win64.zip` lama bila nama persis tidak ada.
- `UpdateInstaller` mengekstrak ZIP memakai `miniz` dengan validasi path anti zip-slip
  (termasuk komponen berakhiran titik/spasi dan nama device Windows), memeriksa kelengkapan
  `rona.exe`, `ffmpeg.exe`, `obs.dll`, `Qt6Core.dll`, dan folder `resources`, `core`,
  `data`, `platforms`, lalu mencocokkan versi file `rona.exe` (WinAPI
  `GetFileVersionInfoW` / `VerQueryValueW`, link `version`) dengan `info_.releaseVersion`.
- Swap memakai helper PowerShell detached (`powershell.exe -File ...`): menunggu PID
  `rona.exe` keluar, memindahkan folder lama ke backup, memindahkan folder staging ke
  lokasi aplikasi, menjalankan `rona.exe`, menghapus backup/staging/script; bila gagal,
  folder backup dikembalikan dan `rona.exe` lama dijalankan ulang.
- Paket installer Windows (`Rona-<tag>-win64-setup.exe`): SHA-256 + ukuran diverifikasi,
  versi file installer (`VersionInfoVersion`, `GetFileVersionInfo`) dicocokkan dengan versi
  rilis, lalu helper PowerShell menunggu RONA keluar, mem-backup folder aplikasi, menjalankan
  installer senyap (`/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /DIR=<folder aplikasi>`),
  memverifikasi `rona.exe` baru + versinya, menjalankan ulang, dan menghapus backup; bila
  gagal folder lama dikembalikan. Update checker tetap menerima ZIP Windows lama sebagai
  fallback.
- Smoke Windows (`RONA_UPDATE_SMOKE=1`) membangun ZIP palsu `Rona-v9.9.9-win64.zip`
  berisi `rona.exe` build saat ini + file dummy, `.sha256`, dan folder app sementara
  lewat `RONA_UPDATE_TEST_APP_DIR`, lalu memverifikasi mode ZIP lama (`staged=1`) dan
  mode installer `Rona-v9.9.9-win64-setup.exe` (`installer=1`, verifikasi checksum +
  versi file installer): `update smoke ok=1 staged=1 installer=1`.

Yang masih perlu dilakukan divisi Windows:
- Build & upload installer `Rona-v0.2.10-win64-setup.exe` + `.sha256` ke GitHub Release yang
  sama (aset Windows belum ada di rilis v0.2.2-v0.2.8). Di mesin Windows cukup jalankan
  `.\scripts\release-windows.ps1 -Upload` (bootstrap + build Release OBS ON + test + ctest +
  package installer Inno Setup + smoke + verifikasi SHA-256 + upload `gh release upload
  --clobber`; Inno Setup 6 dipasang otomatis via winget/choco).
- Uji manual **Help > Check for Updates...** dan tombol **Update Sekarang** di splash/About
  pada DPI 100/125/150%, termasuk skenario gagal (folder tidak writable, checksum salah,
  versi tidak cocok) untuk memastikan rollback.
- Pastikan `src/rona.rc` (`FileVersion`/`ProductVersion`) dan `scripts/package-release.ps1`
  mengikuti versi rilis.

## 8. v0.2.3 — MIDI panel / View > Panels

- `applyMidiDawEnabled` dipanggil ulang di akhir `buildUi()` setelah dock dibuat; saat MIDI
  DAW off, aksi **MIDI Clip** di **View > Panels** ikut disembunyikan (bukan cuma disabled),
  dan panel MIDI Clip disembunyikan. Saat on, `midiClipDock_` dipaksa docked di
  `LeftDockWidgetArea` dan di-tabify dengan `clipDock_` (rollback layout floating/terlepas).
- Windows: sinkronkan perubahan ini (shared code di `main_window.cpp`), rebuild ZIP
  installer `Rona-v0.2.10-win64-setup.exe` + updater helper; uji toggle MIDI DAW dan layout lama.

## 9. Freeze/Cook — output HAP Alpha (transparency fix, setelah v0.2.10)

- **Gejala di Windows:** hasil Freeze & Cook berlatar hitam opaque karena pipeline cook
  lama mem-flatten frame ke hitam (`NodeGraphFrameRenderer::render`) dan encoder memakai
  `hap_q`/`hap` (opaque). Diperbaiki lintas platform di `main` (tanpa bump versi; tetap
  `0.2.10`):
  - `NodeGraphFrameRenderer::render()` mempertahankan alpha (tidak `fill(Qt::black)`).
  - `CookJob` mengonversi frame ke `QImage::Format_RGBA8888` (straight alpha) dan selalu
    memakai **HAP Alpha** (`-format hap_alpha`, fourcc `Hap5`); `CookMeta.codec =
    "hap_alpha"`.
  - `cookRecipeFromMeta()` memetakan resep visual lama `"hap"`/`"hapq"` ke `"hap_alpha"`
    sehingga cook opaque lama menjadi **NeedsRecook** (runtime fallback ke graph live)
    sampai di-`Recook`.
  - `RONA_COOK_SMOKE=1` kini juga men-decode frame pertama via FFmpeg dan memverifikasi
    `corner_a=0`, `center_a>=200` (alpha=1).
- Tim Windows: pastikan build `Rona-v0.2.10-win64-setup.exe` diambil dari `main` setelah
  commit perbaikan ini; uji Freeze clip transparan (PNG/Shape/3D) di atas layer lain.
