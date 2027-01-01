# RONA — Roadmap Pengembangan Lanjutan (Analisa RONA ↔ Stage Mapping)

Status: **usulan hasil analisa R&D** — 31 Desember 2026
Sifat: dokumen turunan; **bukan pengganti** `docs/roadmap-master.md` maupun
`docs/division-directive-2026-12-30.md`. Seluruh rencana di bawah tetap tunduk pada
**pembekuan fitur/rilis** sampai gerbang v0.3.0 lulus.
Rujukan: `docs/roadmap-master.md`, `docs/roadmap-v0.2-tasks.md`,
`docs/roadmap-v0.3-timeline.md`, `docs/division-directive-2026-12-30.md`,
`docs/architecture/module-system.md`, `docs/architecture/v1-basic-template.md`,
`docs/architecture/addon-platform.md`, `docs/stage-mapping.md`,
`docs/roadmap.md`.

---

## 0. Ringkasan eksekutif

1. **Stage Mapping (`packages/stage-mapping`) adalah kemampuan strategis yang belum
   punya tempat di roadmap resmi.** `docs/roadmap-master.md` hanya mengenal enam modul
   bawaan (`midi`, `timeline`, `node-editor`, `engine3d`, `fx-advanced`, `control`);
   Stage Mapping / Advanced Display tidak disebut sama sekali, tidak ada di template
   `basic`/`studio`, dan tidak ada di skema `requires` project.
2. **Secara kode, fondasinya sudah cukup jauh** (core 3-tab Stage/Input/Output, GPU
   libobs, `.rsm` v3, jembatan shared-memory Windows, embedded dialog RONA), dan
   pekerjaan WIP terakhir (zoom/pan + canvas Output per-Screen) sudah berjalan.
3. **Namun produknya belum siap dipakai sebagai fitur jadi**, karena empat gap utama:
   - pintu masuk **Advanced Display** di RONA disembunyikan dan tidak terhubung
     (`src/rona/ui/main_window.cpp:10804-10806`, `showStageMappingDialog()` tanpa pemanggil);
   - **lifecycle**: menutup dialog menghentikan semua output layar; `.rsm` tidak
     auto-dibuka/di-pack dari `.rona`; perubahan referensi tidak menandai project dirty;
   - **transport**: tipe output `Spout`/`NDI` bisa dipilih tetapi **belum ada sender**;
     semua output realistis saat ini hanya jendela Qt (`StageOutputWindow`); IPC
     RONA→Stage di macOS masih **in-process saja** (standalone lintas proses belum jalan);
   - **operasional**: CI 2 OS belum membangun/menguji Stage Mapping, macOS tidak
     mem-bundle aplikasi standalone, dan `docs/stage-mapping.md` perlu matriks batasan
     platform yang jujur.
4. **Rekomendasi arah**: jangan menambah fitur selama freeze. Setelah gate v0.3.0
   lulus, jadikan Stage Mapping **modul bawaan opsional ke-7 `stage-mapping`**
   (non-aktif di `basic`, aktif di `studio`), pisahkan **runtime headless** dari widget
   editor, publikasikan Advanced Display lewat **PanelRegistry/PanelHost** (bukan
   hardcode di `main_window.cpp`), lalu lengkapi transport output/input, optimasi
   readback GPU, dan terakhir fitur lanjutan (projector stacking Phase 2, kalibrasi
   proyektor, kontrol live).

---

## 1. Metode analisa

- Membaca roadmap & aturan yang berlaku: `roadmap-master.md`, `roadmap-v0.2-tasks.md`
  (termasuk catatan WIP Stage Mapping/Advanced Display), `roadmap.md` (analisa lama
  12 Des), `roadmap-v0.3-timeline.md`, `division-directive-2026-12-30.md`,
  arsitektur modul/template/add-on.
- Menelusuri kode: `packages/stage-mapping/**` (core, gpu, qt, embedded, app, tests,
  platform), integrasi di `src/rona/ui/main_window.cpp`, `src/rona/ui/preferences_dialog.cpp`,
  `src/main.cpp`, `src/rona/engine/composition_source.cpp`, `src/rona/domain/model.*`.
- Memeriksa CI & packaging: `.github/workflows/ci.yml`, `scripts/ci-windows-workflow.yml`,
  `scripts/ci-macos-workflow.yml`, `scripts/package-release.ps1`,
  `scripts/package-release-macos.sh`, `installer/windows/Rona.iss`.
- Memeriksa Graphify (`graphify-out/GRAPH_REPORT.md`) untuk konteks keterkaitan modul.
- Bukti uji yang ada: subset test Stage di `rona-tests`
  (`*rsm*,*Stage*,*Input*,*Output*,*creen*,*slice*,*soft edge*,*projector*`) lulus
  **461 assertions / 36 test cases**; `rona-stage-mapping.exe` pernah berhasil di-link
  (relink terakhir tertahan karena instance PID 9180 sedang berjalan).

---

## 2. Posisi Stage Mapping dalam roadmap yang berlaku

| Aspek | Kondisi roadmap existing | Dampak ke Stage Mapping |
|---|---|---|
| `roadmap-master.md` §0/§3 | v0.3.0 = Basic VJ; **enam** modul bawaan opsional | Stage Mapping tidak terdaftar; perlu keputusan owner apakah jadi modul ke-7, add-on, atau edisi terpisah |
| `roadmap-master.md` §3.2 | "Yang belum termasuk v0.3.0" tidak menyebut Stage Mapping | Tidak ada slot rilis resmi; status WIP menggantung |
| `division-directive-2026-12-30.md` §0 | STOP fitur baru & rilis sampai G1–G7, Timeline P4 + published panel, N1, kebersihan rilis, CI 2 OS lulus | Stage Mapping **tidak boleh** diaktifkan/dirilis sekarang; WIP ditunda karena guard `main_window.cpp` |
| `architecture/module-system.md` & `v1-basic-template.md` | Mendefinisikan kontribusi modul (nodes, panels, commands, settings); 6 modul | Stage Mapping belum punya `module.json`/`ModuleSpec`, panel published, atau command registry |
| `roadmap-v0.2-tasks.md` (~1013–1130) | Mencatat Stage Mapping WIP dan tombol Advanced Display disembunyikan | WIP memang disengaja belum dirilis; butuh jalur integrasi resmi |

**Kesimpulan:** Stage Mapping saat ini berstatus *fitur WIP di luar roadmap*. Semua
rencana di bawah harus menunggu / mengikuti gerbang yang sudah ada, bukan mendahuluinya.

---

## 3. Temuan analisa

### 3.1 Arsitektur & integrasi RONA ↔ Stage Mapping

- **F-01 — Gap roadmap & modul.** Tidak ada entri Stage Mapping di `roadmap-master`,
  template `basic`/`studio`, maupun manifest `requires` project. Karena itu tidak ada
  mekanisme yang jelas untuk menyalakan/mematikan fitur ini per template.
- **F-02 — Advanced Display tidak dapat diakses.** Di `src/rona/ui/main_window.cpp`
  tombol `Advanced Display...` dibuat lalu `setVisible(false)` dan tidak ditambahkan ke
  layout maupun di-connect. `MainWindow::showStageMappingDialog()`
  (`main_window.cpp:10827`) tidak punya pemanggil. Komentar kode menyebut fitur
  "unfinished".
- **F-03 — Lifecycle output rapuh.** `StageMappingDialog::~StageMappingDialog()` dan
  `StageEditorWidget::~StageEditorWidget()` memanggil `shutdownOutputs()`; menutup dialog
  editor berarti **semua layar output mati**, padahal di live performance editor dan
  output seharusnya independen. Juga `setEmbeddedMode()` mematikan publisher RONA saat
  bukan embedded.
- **F-04 — Referensi project tidak hidup.** `core::StageMappingRef { projectPath,
  advancedDisplay, autoConnect }` tersimpan di `.rona` (`model.h`, `model.cpp`), tetapi:
  - project RONA tidak auto-membuka/menjalankan `.rsm` saat load — `autoConnect` hanya
    dievaluasi saat dialog dibuka manual;
  - `.rsm` hanya disimpan sebagai path (relatif terhadap `.rona`), tidak di-embed ke
    `.rona`, sehingga project rawan pindah tanpa `.rsm`;
  - callback `comp_.stage_mapping = ref` di `main_window.cpp:10842` tidak terlihat
    menandai project dirty/autosave, sehingga perubahan link bisa tidak tersimpan;
  - toggle publisher di editor (`RonaOutputPublisher::instance().configure(...)`)
    berbagi state global dengan preferensi RONA (`Preferences → Video → Output to
    Stage`), perlu diaudit agar tidak saling menimpa.

### 3.2 Transport output & input (gap platform)

- **F-05 — Output `Spout`/`NDI` belum ada sender.** `ScreenOutputType` mendefinisikan
  `Display | Spout | Ndi | Virtual`, dan `.rsm` menyimpan `outputType`/`outputName`,
  tetapi tidak ada implementasi sender Spout/NDI/Syphon di `packages/stage-mapping`.
  `StageEditorWidget::onOpenOutput()` hanya membuka `StageOutputWindow` (jendela Qt,
  fullscreen hanya untuk `Display` dengan indeks layar > 0). Jadi pemilihan
  Spout/NDI saat ini tidak menghasilkan stream apa pun.
- **F-06 — IPC macOS hanya in-process.** Di `core/src/source.cpp`, jalur non-Windows
  `ShmHandle` memakai `inProcessBuffers()` (map di memori proses yang sama). RONA →
  Stage Mapping lintas proses (standalone `rona-stage-mapping` ↔ `rona`) **hanya
  berfungsi di Windows** lewat named file mapping. Mode embedded satu proses tetap
  jalan di macOS, tetapi standalone tidak mendapat frame RONA.
- **F-07 — Receiver belum setara antar-OS.**
  - Spout receiver Windows-only (`RONA_STAGE_HAVE_SPOUT && _WIN32`);
  - loader runtime NDI hanya Windows (`LoadLibrary` + daftar path DLL Windows);
  - belum ada receiver Syphon untuk macOS;
  - `SourceKind::Capture` dan `WebRtmp` belum punya receiver bawaan (ditandai butuh
    bridge eksternal); Web receiver hanya snapshot/MJPEG;
  - UI belum membedakan dengan tegas sumber mana yang "belum tersedia di OS ini"
    selain pesan runtime.
- **F-08 — Dokumentasi melebihi kenyataan.** `docs/stage-mapping.md` (sebelum maupun
  sesudah tambahan zoom/pan) mengesankan Spout/NDI output, standalone macOS, dan
  receiver lintas platform sudah berjalan. Perlu matriks dukungan per OS yang jujur.

### 3.3 Performa & pipeline

- **F-09 — Publisher RONA melakukan readback per frame.** Di
  `src/rona/engine/composition_source.cpp:4432-4450`, saat `RonaOutputPublisher`
  aktif, setiap frame membuat staging surface (`gs_stagesurface_create`), map, lalu
  menyalin baris ke `stage::Image` dan publish via shared memory di graphics thread.
  Kandidat optimasi: reuse staging surface/buffer, hindari alokasi `Image` per frame,
  salin baris langsung ke buffer SHM, atau zero-copy texture share (D3D11 shared
  handle / IOSurface) untuk jalur GPU; tetap sediakan fallback SHM.
- **F-10 — Belum ada anggaran performa terukur.** Belum ada benchmark latensi
  RONA→Stage→layar, CPU overhead publisher/consumer, atau skenario multi-output 4K
  yang terdokumentasi/diulang otomatis.

### 3.4 Kualitas, maintainability, test & rilis

- **F-11 — Editor terlalu besar & tanpa proteksi edit.** `stage_editor_widget.cpp`
  ±5.833 baris, mencampur UI, runtime source/receiver, output window, dan backend GPU;
  belum ada undo/redo, autosave/recovery, indikator dirty, atau konfirmasi saat
  `closeEvent`/ganti project. Label UI campur Indonesia–Inggris.
- **F-12 — Cakupan test & CI minim.** Test Stage hanya Catch2 core
  (`packages/stage-mapping/tests/stage_mapping_test.cpp`); tidak ada test otomatis
  untuk Qt/widget, GPU, atau IPC lintas proses. `--gpu-selftest <dir>` di
  `packages/stage-mapping/app/main.cpp` ada tetapi tidak dijalankan CI. Workflow CI 2 OS
  hanya membangun `rona-tests`/aplikasi, tidak eksplisit membangun/menguji
  `rona-stage-mapping`.
- **F-13 — Packaging tidak setara OS.** Windows (`package-release.ps1` +
  `installer/windows/Rona.iss`) membundel `rona-stage-mapping.exe` dan shortcut;
  `scripts/package-release-macos.sh` tidak menyertakan aplikasi standalone (tidak ada
  bundle/Info.plist/sign/notarize untuk Stage Mapping).
- **F-14 — Projector stacking masih stub Phase 2.** `autoAlignProjectorStack()`
  mengembalikan `implemented=false`; baru kontrak config + fine-tune/lock round-trip.
  Wajar ditunda, tetapi sebaiknya tercatat sebagai backlog resmi.
- **F-15 — Belum ada kontrol live eksternal.** Belum ada permukaan command (OSC/
  Art-Net/DMX/NDI/MCP) untuk aksi Stage Mapping seperti blackout, test pattern, ganti
  screen/deck, atau cue show. Ini peluang lanjutan, bukan bug.

---

## 4. Roadmap pengembangan lanjutan

**Prinsip:** (1) gerbang v0.3.0 tetap prioritas; (2) satu paket = satu commit + test +
docs; (3) tidak menambah hardcode/baris di `main_window.cpp` — sebaliknya ekstraksi;
(4) fitur di balik flag tidak diklaim jadi sampai lulus bukti 2 OS; (5) setiap fase
punya exit criteria terukur.

### Fase S0 — Stabilisasi & kejujuran status (di dalam freeze, P0/P1)

Tujuan: membuat kondisi WIP aman, teruji, dan terdokumentasi **tanpa menambah fitur**
dan tanpa menggeser pekerjaan gate. Kerjakan hanya sebagai paket kecil yang tidak
mengganggu target G1–G7/Timeline P4/N1.

- **S0.1 Dokumentasi batasan platform.** Tambah bagian "Status & batasan" di
  `docs/stage-mapping.md`: matriks output/input/IPC per OS (Windows vs macOS), tandai
  Spout/NDI sender belum ada, macOS standalone cross-process belum ada, Advanced
  Display masih tersembunyi/WIP, dan kamera/projector stacking Phase 2 stub.
- **S0.2 Test & CI paket Stage.** Bangun `rona-stage-core` + `rona-stage-mapping` di
  CI Windows & macOS; jalankan test core Stage; jalankan `--gpu-selftest` bila GPU/display
  tersedia (skip eksplisit dengan alasan bila tidak); pastikan release artifact test
  memeriksa keberadaan `rona-stage-mapping` (paritas dengan Windows). Ini prasyarat
  semua fase berikut.
- **S0.3 Bugfix kecil & hygiene.** Perbaiki penandaan dirty project saat
  `stage_mapping` berubah; jadikan perilaku tutup dialog eksplisit (minimal peringatan
  atau dokumentasi) tanpa membangun runtime baru; audit konflik toggle publisher global
  vs embedded; konsistenkan label UI; pertahankan hasil zoom/pan + Output per-screen
  yang sudah ada.
- **S0.4 Baseline performa.** Skrip pengukuran RONA→Stage (latensi & CPU single-core,
  1080p60, 1 vs 2 output) disimpan di `benchmarks/` + angka baseline di docs.
- **Exit criteria S0:** CI 2 OS membangun & menguji Stage Mapping; test core hijau;
  docs akurat terhadap kode; tidak ada baris baru di `main_window.cpp`; angka baseline
  tercatat; gate v0.2/v0.3 tidak terganggu.

### Fase S1 — Integrasi produk: modul `stage-mapping` & runtime headless (v0.3.x, P0 setelah freeze dibuka)

Tujuan: Stage Mapping menjadi warga resmi ekosistem modul, bisa dipakai tanpa widget
editor harus terbuka.

- **S1.1 Modul bawaan opsional ke-7 `stage-mapping`.** Buat `module.json`/`ModuleSpec`,
  daftarkan dependency (mis. layanan GPU/libobs host), status **off di `basic`, on di
  `studio`**, hot-toggle sesuai `restartReason` bila menyentuh host grafis. Perbarui
  `roadmap-master.md`, `module-system.md`, `v1-basic-template.md` (6 → 7 modul) dan
  manifest `requires` project (`module.stage-mapping`).
- **S1.2 Panel Advanced Display lewat registry.** Publish editor sebagai panel
  (`Container data.panel` → `PanelRegistry` → `PanelHost` → **View → Panels** / menu
  Output dinamis), bukan tombol/dock hardcoded. Pindahkan glue `showStageMappingDialog`
  dari `main_window.cpp` ke service/modul; jaga `hardcode-guard` tetap hijau.
- **S1.3 Runtime headless & lifecycle project.** Pisahkan `StageRuntime` (model +
  sources/receivers + publisher + GPU host + output windows) dari `StageEditorWidget`.
  Runtime dimiliki project/session RONA, bukan dialog: menutup editor **tidak**
  menghentikan output; ada aksi eksplisit Stop Output; membuka project dengan
  `.rsm` + `advancedDisplay && autoConnect` otomatis memuat dan menjalankan output;
  simpan/embed `.rsm` ke `.rona` (atau opsi pack) dan resolve path relatif; perubahan
  ditandai ke dirty/autosave/close prompt RONA.
- **S1.4 Pengerasan editor.** Tambah undo/redo (`QUndoStack`/command model), indikator
  dirty, autosave/recovery, dialog Save/Discard/Cancel saat tutup/ganti/buka project;
  pecah `stage_editor_widget.cpp` menjadi komponen UI + runtime controller + command
  model; selaraskan bahasa UI (default ID, opsi EN). Tambah test model/undo/round-trip
  dan smoke test panel.
- **Exit criteria S1:** instalasi `studio` menampilkan Advanced Display via View →
  Panels; `basic` tidak memuat resource modul; menutup editor tidak mematikan layar;
  membuka ulang project memulihkan `.rsm` + output otomatis; undo/redo/dirty/close
  prompt lulus test; `hardcode-guard` + CI 2 OS hijau; rilis v0.3.x mencantumkan modul
  di dokumen resmi.

### Fase S2 — Transport output & input lengkap (v0.3.x–v0.4.x, P1)

- **S2.1 Sender output per Screen (nyata).**
  - Spout sender Windows;
  - NDI sender Windows + macOS (loader runtime dinamis; **cek lisensi/redistribusi
    runtime NDI** sebelum dibundel);
  - Syphon server macOS (atau minimal jalur shared-texture macOS);
  - definisikan `Virtual Output` secara tegas (mis. virtual display/window/capture
    surface) — jangan biarkan tipe tanpa implementasi;
  - `Display`: fullscreen benar di **semua** monitor (hapus special-case indeks > 0
    yang membuat layar utama berperilaku beda), pilihan layar eksplisit, mode
    cover/exclusive; validasi `outputName` unik per tipe; lifecycle sender di runtime.
- **S2.2 IPC lintas proses lintas OS.** Implementasi shared memory nyata di macOS/Linux
  (`shm_open`/`mmap` atau file-backed mmap + seqlock), validasi versi header, single
  writer, stale handling; test lintas proses di CI (spawn writer/reader); fallback
  in-process hanya untuk embedded fast-path dan didokumentasikan.
- **S2.3 Paritas receiver input.** Syphon receiver macOS; loader NDI lintas OS;
  Spout Windows; Media (sudah ada); Capture (kamera/screen/window via libobs atau
  bridge eksplisit) dan Web/RTMP (FFmpeg/libobs) — bila platform belum didukung,
  tampilkan status "tidak tersedia" yang jelas (`requiresExternalBridge`,
  `runtimeAvailable`), auto-reconnect/backoff, filter daftar sumber sesuai runtime.
- **S2.4 Diagnostik & QA transport.** Alasan stale/disconnected, timestamp frame
  terakhir, tombol resync; status sender per output; matriks test end-to-end per OS
  untuk mode embedded dan standalone.
- **Exit criteria S2:** matriks dukungan transport per OS terimplementasi dan teruji;
  memilih Spout/NDI/Syphon di Output benar-benar mengirim stream; standalone macOS
  menerima frame RONA lintas proses; tidak ada tipe output yang diam-diam no-op.

### Fase S3 — Performa, zero-copy & skala (P1/P2)

- **S3.1 Optimasi publisher RONA.** Hilangkan alokasi staging surface/`Image` per
  frame; pakai ulang surface/buffer; salin langsung ke SHM; opsi zero-copy GPU
  (D3D11 shared handle di Windows, IOSurface di macOS) dengan fallback SHM; backpressure
  "latest frame only".
- **S3.2 Optimasi consumer & multi-output.** Buffer persisten, hindari salinan CPU
  saat GPU aktif, render raster Stage/slice sekali lalu sampling per Screen, opsi
  batas laju update; pastikan mode CPU tetap menjadi fallback yang benar.
- **S3.3 Anggaran & benchmark.** Target indikatif (dikalibrasi dari S0.4): latensi
  glass-to-glass p95 ≤ 2 frame @1080p60, tanpa alokasi heap di hot path publisher,
  overhead CPU < 5% single-core di mesin uji; skenario dual 4K60; benchmark regresi
  berkala.
- **Exit criteria S3:** target tercapai dan tercatat di docs/benchmark; tidak ada
  regresi test fungsional; laporan sebelum/sesudah perbaikan disertakan di commit.

### Fase S4 — Fitur lanjutan & ekosistem (v0.5+ / setelah stabil)

- **S4.1 Projector stacking Phase 2.** Implementasi nyata `autoAlignProjectorStack()`
  (auto-align berbasis kamera/berkas terstruktur), wizard kalibrasi, lock/fine-tune
  manual; exit: error alignment terukur + fallback manual.
- **S4.2 Alat kalibrasi pro.** Mesh warp/bezier, permukaan lengkung, auto-seam edge
  blend, color/gamma matching per proyektor, profil kalibrasi import/export, sinkron
  multi-mesin.
- **S4.3 Kontrol live & show automation.** Command OSC/Art-Net/DMX/NDI/MCP untuk
  blackout, test pattern, enable/disable Screen, mask, ganti scene/deck, cue list;
  remote monitoring; integrasi Timecode.
- **S4.4 Kemampuan media tambahan.** Sumber video/image sequence/URL stream/Ndi/SRT
  sesuai kebutuhan lapangan (scope ditentukan setelah audit penggunaan).
- **S4.5 Distribusi lintas OS.** Bundle `rona-stage-mapping` di rilis macOS + signing/
  notarization, komponen opsional di installer Windows, auto-update; review lisensi
  pihak ketiga (Spout/Syphon/NDI runtime).
- **S4.6 Ekstensibilitas add-on.** Ekspos adapter output/input sebagai native/service
  add-on pada platform add-on v0.4+ agar transport baru tidak perlu masuk installer inti.

---

## 5. Matriks prioritas & dependensi

| ID | Paket | Prioritas | Prasyarat | Target | Bukti utama |
|---|---|---|---|---|---|
| S0.1 | Docs batasan platform | P0 (cepat) | — | Sekarang (freeze) | docs akurat |
| S0.2 | CI build/test Stage | P0 | — | Sekarang (freeze) | CI 2 OS hijau |
| S0.3 | Bugfix dirty/lifecycle kecil | P1 | S0.2 | Sekarang–v0.3.x | test + smoke |
| S0.4 | Baseline benchmark | P1 | S0.2 | Sekarang–v0.3.x | angka baseline |
| S1.1 | Modul ke-7 `stage-mapping` | P0 | Gate v0.3 / Module System | v0.3.x | toggle basic/studio |
| S1.2 | Panel via PanelRegistry | P0 | S1.1 | v0.3.x | hardcode-guard hijau |
| S1.3 | Runtime headless + project pack/auto-connect | P0 | S1.1–S1.2 | v0.3.x | close editor tetap output |
| S1.4 | Undo/redo, dirty, autosave, refactor editor | P1 | S1.3 | v0.3.x | test + smoke |
| S2.1 | Sender Spout/NDI/Syphon/Virtual | P1 | S1.3 | v0.3.x–v0.4.x | stream nyata per OS |
| S2.2 | IPC lintas proses macOS/Linux | P1 | S0.2 | v0.3.x–v0.4.x | test lintas proses |
| S2.3 | Paritas receiver input | P1 | S2.2 | v0.4.x | matriks receiver |
| S2.4 | Diagnostik transport | P1 | S2.1–S2.3 | v0.4.x | UI/status test |
| S3.1 | Publisher zero-copy/reuse | P1 | S0.4, S1.3 | v0.4.x | benchmark |
| S3.2 | Consumer/multi-output optimization | P2 | S3.1 | v0.4.x–v0.5 | benchmark |
| S3.3 | Anggaran performa & regresi | P2 | S3.1–S3.2 | v0.5 | laporan p95 |
| S4.1 | Projector stacking Phase 2 | P2 | S1–S3 stabil | v0.5+ | error alignment |
| S4.5 | Packaging macOS + signing | P2 | S2.2 | v0.4–v0.5 | rilis 2 OS |
| S4.2–S4.4, S4.6 | Kalibrasi pro, live control, media, add-on adapter | P3 | S4.1 / platform add-on | pasca-v1 | acceptance masing-masing |

---

## 6. Keputusan yang diperlukan dari owner

1. **Status roadmap Stage Mapping:** modul bawaan opsional **ke-7** `stage-mapping`
   (rekomendasi, non-aktif di `basic`, aktif di `studio`), add-on terpisah, atau edisi
   produk terpisah? Keputusan ini mengubah `roadmap-master.md` (6 → 7 modul) dan
   template `basic`/`studio`.
2. **Nasib WIP saat freeze:** tetap di working tree lokal, atau di-commit ke branch
   fitur terpisah tanpa mengubah `main`/rilis sampai gate lulus? (Rekomendasi: jangan
   dibuka/dirilis; dokumentasi batasan boleh diperbaiki.)
3. **Entry point setelah integrasi:** panel **View → Panels** via PanelRegistry
   (rekomendasi) plus menu Output dinamis — bukan tombol hardcoded di
   `main_window.cpp`.
4. **Urutan transport:** IPC internal lintas OS (RONA↔Stage) dulu, baru sender native
   untuk output eksternal (Spout/Syphon/NDI) — atau prioritas terbalik?
5. **Rilis macOS:** apakah `rona-stage-mapping` standalone ikut dibundel & di-sign/
   notarize (setelah IPC lintas proses selesai), atau macOS cukup mode embedded dulu?
6. **Lisensi NDI runtime & Syphon/Spout:** boleh membundel runtime NDI atau harus
   dideteksi dari instalasi pengguna? (menentukan desain S2.1/S4.5).
7. **Lingkup editor:** apakah undo/redo + autosave + refactor wajib sebelum modul
   dibuka ke pengguna, atau boleh bertahap setelah fitur inti stabil?

---

## 7. Bukti & definition of done per paket

Setiap paket Stage Mapping dilaporkan dengan format gate yang sama:
- `rona-tests` hijau (angka assertions/test cases sebelum–sesudah) + `ctest` hijau;
- perubahan lintas platform: `scripts/ci-local-macos.sh` dan release smoke /
  `scripts/smoke-release.ps1` Windows;
- untuk GPU: log `rona-stage-mapping --gpu-selftest <dir>` (CPU vs GPU parity);
- untuk performa: angka p95 & budget sebelum/sesudah;
- untuk transport: bukti stream/end-to-end per OS (atau catatan platform tertunda
  yang disetujui owner);
- dokumentasi (`docs/stage-mapping.md`, roadmap/modul terkait) diperbarui dalam commit
  yang sama; tidak ada baris fitur baru di `main_window.cpp`; tidak meng-commit file
  user-local (`AGENTS.md`, `DESIGN.md`, `Project/`, `media/audio/`).
