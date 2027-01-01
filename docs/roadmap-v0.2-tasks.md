# RONA v0.2.0 — Daftar Task Gate (Fondasi menuju v0.3 Timeline)

> **Status:** rencana task - 25 Desember 2026; status sinkronisasi per commit `7d4e61e` (belum semua gate dikerjakan)
> **Rujukan:** [roadmap-v0.3-timeline.md](roadmap-v0.3-timeline.md) §9
> **Rilis:** v0.2.0 = penyempurnaan + 3D **+ gate fondasi G1–G7 di bawah ini**
>
> Gate adalah prasyarat teknis agar Timeline/Arrange (v0.3.0) bisa dibangun tanpa
> membongkar asumsi inti. Gate dikerjakan di jalur "fondasi"; fitur 3D + polish
> berjalan paralel sebagai jalur "v0.2" dan tidak boleh mengubah kontrak yang
> ditetapkan gate.

---

## Cara pakai

- **1 Gate = 1 issue/epic** di GitHub (`gate/G1` … `gate/G7`) dengan sub-task checklist
  di body issue. Atau seluruh checklist di bawah dijadikan satu milestone `v0.2.0`.
- **Judul issue:** `[G2] Scheduler boundary sample-accurate — <task>`.
- **Label:** `v0.2`, `gate/G1..G7`, `area/ci|transport|model|audio|render|ui|docs`,
  `size/S|M|L|XL`.
- **Ukuran relatif:** S ≤ 0,5 hari · M = 1–2 hari · L = 3–4 hari · XL ≥ 5 hari
  (perkiraan kasar satu pengembang; belum termasuk review/regresi).
- Task bertanda **[W]** = wajib untuk gate; **[C]** = conditional/stretch (boleh
  dipindah ke M1 v0.3 tanpa membatalkan gate).
- Urutan pengerjaan yang disarankan ada di bagian akhir.

**Kondisi awal (snapshot historis 25 Des 2026, sebelum gate dimulai):** HEAD `f6dfa05`,
branch aktif `macos` (153 commit di depan `main`), CI hanya Windows Qt 6.8.3 +
`RONA_WITH_OBS=OFF`, `rona-tests` 139 kasus / 6.918 assertion lulus, `main_window.cpp`
22.196 baris, `Project/Rona Demo.rona` tersedia sebagai fixture.

> **Status per `7d4e61e` (25 Des 2026):**
> - **Branch:** `main` dan `macos` sudah menunjuk tree yang sama di `7d4e61e`
>   (termasuk Container Node `615e537`, Metal 3D, VST3/Website macOS, dan sinkronisasi
>   `002b581`). Kriteria `main...macos = 0 0` terpenuhi; `macos` tinggal dibekukan/dihapus
>   setelah verifikasi.
> - **G1.2 sebagian:** macOS build/paket memakai Qt **6.11.1**; Windows lokal dan
>   `.github/workflows/ci.yml` masih Qt **6.8.3** (plus `RONA_WITH_OBS=OFF`). Menyamakan
>   Windows ke 6.11.1 termasuk menyiapkan bootstrap/install Qt Windows.
> - **G1.3 sebagian:** `.github/workflows/ci.yml` sudah punya trigger `pull_request`
>   (jadi G1.6 tidak perlu menambah trigger, hanya proteksi branch di GitHub).
> - **G1.4 disiapkan:** `scripts/ci-macos-workflow.yml` ada (bootstrap + build `--no-obs` +
>   test + CTest), belum disalin ke `.github/workflows/`; pastikan runner memang arm64.
> - **G1.5, G2-G7:** belum dikerjakan.
> - **Test:** `rona-tests` 141 kasus / 6.935 assertion lulus (termasuk 4 test Container
>   dan test 3D/Metal).
> - **Ukuran kode saat ini:** `main_window.cpp` **21.215 baris**, `main_window.h` 817,
>   `node_editor_window.cpp` 8.877. Container Node sudah masuk baseline v0.2 (Node Editor:
>   nested sub-graph, exposed In/Out ports, breadcrumb, zoom-enter; lihat
>   `docs/user-guide.md`).
>
> Catatan: angka 22.196/22.201 pada teks asli di bawah adalah snapshot lama; gunakan
> angka per `7d4e61e` untuk baseline pengukuran G4.5.


---

## Ringkasan gate

| Gate | Epic | Prioritas | Estimasi | Depends on |
|---|---|---|---:|---|
| **G1** | Konsolidasi `main` + CI menguji OBS, macOS, Release | P0 | 2–4 hari | — |
| **G2** | Scheduler boundary sample-accurate (pindah dari UI tick) | P0 | 5–8 hari | G1 (CI), G4 (sebagian) |
| **G3** | Identitas clip & instance runtime (`clipId` vs `placementId`) | P0 | 4–7 hari | G1 |
| **G4** | Ekstraksi `SessionController` dari `MainWindow` | P0 | 4–6 hari | G1 |
| **G5** | Regression `audio idle fast-path` & edge transport | P1 | 2–4 hari | G2/G4 (harness) |
| **G6** | Efek layer/crossfade per-layer + keputusan `LayerGroup::effects` | P1 | 4–8 hari | G1 |
| **G7** | Smoke/integration playback di CI | P0 | 3–5 hari | G1–G5 |

**Definition of Done v0.2.0 (jalur fondasi):** G1–G5 dan G7 **[W]** selesai; G6
minimal item [W]-nya selesai; semua gate lulus di CI; `docs/framework-architecture.md`
+ `docs/arrangement-mode.md` (bagian identitas & scheduler) diperbarui; v0.2.0
dirilis dengan 3D + penyempurnaan tanpa regresi test/smoke.

---

## G1 — Konsolidasi `main` + CI

**Tujuan:** satu branch utama, satu versi Qt, dan CI yang benar-benar menguji apa yang
dirilis (OBS aktif, macOS, Release) — jaring pengaman sebelum perubahan besar.

| ID | Task | Ukuran | Alternatif / catatan |
|---|---|---|---|
| G1.1 **[W]** | Merge `macos` → `main`, push, jadikan `main` satu-satunya branch pengembangan | S | Branch `macos` dibekukan/dihapus setelah verifikasi |
| G1.2 **[W]** | Tetapkan Qt toolchain tunggal (**6.11.1**) untuk Windows + macOS, lokal + CI; perbarui `.github/workflows/ci.yml`, bootstrap/install Qt Windows, dan README bagian build | M | macOS sudah 6.11.1; Windows lokal/CI masih 6.8.3. Jangan pakai Qt 6.11 header dengan plugin 6.8 |
| G1.3 **[W]** | Rapikan job `windows-core`: cache Qt, target `rona-tests`, jalankan `ctest` (termasuk `framework-boundaries`) pada push dan PR | S | Trigger `pull_request` sudah ada; samakan Qt ke 6.11.1 (G1.2) |
| G1.4 **[W]** | Tambah job **`macos-app`**: runner Apple Silicon, bootstrap vendor (Qt, OBS frameworks/plugins, CEF, ffmpeg) dengan cache, build target `rona` **OBS ON**, jalankan `RONA_SMOKE=1`, unggah log saat gagal | L | Verifikasi label runner `macos-14` benar-benar arm64 (atau pakai matrix/self-hosted); bootstrap berat, cache `vendor/` |
| G1.5 **[W]** | Tambah job **`windows-app`**: MSVC, `RONA_WITH_OBS=ON`, build `rona`, `RONA_SMOKE=1` | M | Bisa menyusul setelah 1.4 stabil |
| G1.6 **[W]** | Proteksi `main` di GitHub: wajib check CI (trigger `pull_request` sudah ada di workflow) | S | Perlu akses admin repo; bukan perubahan file |

**Kriteria lulus G1:** `git rev-list --left-right --count main...macos` = `0 0`; CI
hijau di `main` untuk core tests + app build/smoke Windows & macOS; Qt satu versi;
pekerjaan v0.2 dimulai dari `main`.

---

## G2 — Scheduler boundary sample-accurate

**Tujuan:** keputusan mulai/berhenti clip tidak lagi bergantung QTimer UI 33 ms;
boundary dieksekusi di engine pada resolusi blok audio. Rujukan: `main_window.cpp`
`tick()` (~baris 6792–6880: `clock_.setBeat(audioEngine.transportBeat())`, cek
`queued_beat`), `audio_engine.h/.cpp`, `mix_state.h` (`LayerRuntime::queued*`).

| ID | Task | Ukuran | Alternatif / catatan |
|---|---|---|---|
| G2.1 **[W]** | Tulis desain scheduler di `docs/arrangement-mode.md` (atau `docs/transport-scheduler.md`): jenis event (`Launch`, `LaunchColumn`, `Stop`, `Clear`, `Seek`), posisi beat absolut, eksekusi pada offset sampel dalam blok, **satu pemilik antrean otoritatif** (engine scheduler vs `SessionController`), perilaku pause/seek/resync, fallback tanpa audio engine | S | Wajib disepakati bersama G4.1 sebelum coding; engine hanya eksekutor boundary, UI/controller pemilik niat pengguna |
| G2.2 **[W]** | Modul murni `TransportScheduler` di `src/syntetika/core/` (tanpa Qt/OBS): antrean perintah `{atBeat, kind, layerId, target}`, `collectDue(blockStartBeat, blockBeats)` -> event + offset blok; batalkan/geser antrean | M | Unit test: tepat di boundary, di tengah blok, terlewat, dobel, cancel, pause; `layerId` stabil dipetakan ke baris layer oleh engine/controller |
| G2.3 **[W]** | Integrasi audio engine: audio callback mengambil event due sebelum mix blok; voice/Instrument/ClipGraph audio mulai atau berhenti pada offset sampel; tambah API `AudioEngine` untuk menerima jadwal (mis. `scheduleTransportEvent`, `drainDueTransportEvents`) | L | Mulai/stop sample-accurate; tidak ada alokasi di audio thread |
| G2.4 **[W]** | Pindahkan eksekusi `queued`, `queuedClear`, `queuedColumn` dari `MainWindow::tick()` ke scheduler + event handler; UI hanya menampilkan status antrean; autopilot `Ended` konsisten | L | **Kerjakan berurutan setelah G4.3**, bukan paralel; `launchColumn()` dan trigger manual memakai jalur antrean yang sama |
| G2.5 **[W]** | Video/source start mengikuti event yang sama; dokumentasikan presisi video (≤ 1 frame) dan verifikasi lewat log timestamp | M | — |
| G2.6 **[W]** | Harness pengukuran jitter boundary: telemetry/log `boundary_error_ms`, skenario buffer 512 & 64; target ≤ 1 blok audio (10,67 ms @512) dan 0 xrun | M | Bisa memakai `RONA_PERF=1` + log |

**Kriteria lulus G2:** unit test scheduler lulus; `rona-tests` lama tetap hijau;
skenario launch terukur jitter ≤ 1 blok audio di kedua buffer; tidak ada xrun; log
menunjukkan tidak ada eksekusi launch dari `tick()`.

---

## G3 — Identitas clip & instance runtime

**Tujuan:** memisahkan identitas *sumber* (`clipId`) dari identitas *instance*
(`placementId`) sejak sekarang, tanpa mengubah perilaku Session. Rujukan:
`model.h` (`Clip`, `Layer::clips`, `Deck::clips`), `model.cpp` (repair id unik ~630–660),
`mix_state.h` (`LayerRuntime`, `activeClipFor`), `audio_engine.h` (`voiceId`),
cache sumber di `composition_source.cpp`.

| ID | Task | Ukuran | Alternatif / catatan |
|---|---|---|---|
| G3.1 **[W]** | Finalisasi model identitas di `docs/arrangement-mode.md`: `clipId` (sumber), `placementId` (instance), `slot` (kolom Session), **`Layer::id` stabil** (dirujuk `Placement.layerId`, bukan indeks baris), aturan umur/penghapusan/overlap | S | Putuskan juga formatVersion 3 untuk project bertimeline/pool |
| G3.2 **[W]** | `ClipIndex`/registry in-memory di `rona-core`: `findClipById`, `findLayerById`, `collectClipRefs`, `uniqueClipId`; dipakai internal menggantikan pencarian ad-hoc; repair `model.cpp` tetap | M | Tanpa perubahan skema JSON untuk Session; `Layer::id` additive saat pool/timeline aktif |
| G3.3 **[W]** | `InstanceKey`/`playbackId` di runtime: `LayerRuntime` menyimpan kunci instance; cache renderer & `AudioClipSpec::voiceId`/peta voice layer synth memakai kunci itu (Session: turunan `clipId`; siap `placementId`); perilaku identik | L | Refactor mekanis + test; tidak boleh mengubah output; tambah test dua placement clip sama di layer berbeda (siap overlap v0.3) |
| G3.4 **[W]** | Proteksi siklus hidup clip: hitung referensi (grid/deck/pool); hapus/timpa sel yang masih direferensikan ditolak atau minta konfirmasi; API siap dipakai Timeline | M | Unit test: hapus sel yang direferensikan, undo mengembalikan |
| G3.5 **[C]** | Pool clip additif di JSON (`composition.clips`) + dual-read (proyek lama) + roundtrip; baru disimpan bila semua jalur sudah membaca pool | L | Bila belum aman, **pindah ke M1 v0.3**; gate tetap lulus dengan G3.1–G3.4 |

**Kriteria lulus G3:** test roundtrip proyek lama identik; test `ClipIndex`/refcount;
test delete-guard; 139 test lama + test baru lulus; smoke app mac + windows lulus.

---

## G4 — Ekstraksi `SessionController`

**Tujuan:** memindahkan logika transport/launch/autopilot dari `MainWindow::tick()`
ke unit headless yang bisa diuji, sehingga timeline nanti tinggal menjadi sumber
perintah kedua bagi controller yang sama. Rujukan: `main_window.cpp` (21.215 baris per `7d4e61e`;
`tick()` di ~6769, `launchColumn`, `applyColumnLocked`, `handleEndedLocked`,
`syncAudioEngine` ~9380), `mix_state.h`.

| ID | Task | Ukuran | Alternatif / catatan |
|---|---|---|---|
| G4.1 **[W]** | Peta tanggung jawab `tick()`: transport, antrean/quantise, autopilot/ended, event error, preview selection, error column, beat indicators — klasifikasikan mana yang pindah ke controller, mana tetap UI | S | Output: tabel di issue |
| G4.2 **[W]** | Buat `SessionController` headless di `src/rona/domain/session_controller.{h,cpp}` (target `rona-core`): state (layer runtime, quantise, `transportPaused`), command API (`launchColumn`, `triggerCell`, `scheduleAt`, `stopAll`, `clearLayer`), `advance(beat)` + emit event (`Launched`, `Ended`, `Error`, `Queued`) | L | Tanpa Qt/OBS; waktu dari luar (beat/dt) agar deterministik |
| G4.3 **[W]** | Pindahkan logika `applyColumnLocked`, pengecekan antrean, `handleEndedLocked`, perhitungan beat quantise ke controller; `MainWindow` hanya menerapkan event ke UI/preview | L | Bisa bertahap per fungsi; tidak mengubah perilaku |
| G4.4 **[W]** | Unit test controller: launch manual/beat/bar, empty column eject, autopilot off, stop/stop-all, error clip, antrean ganda, override hook (disiapkan untuk timeline) | M | — |
| G4.5 **[W]** | Kurangi `main_window.cpp` (pindahkan 1.000-1.500 baris dari baseline 21.215) & perbarui `docs/framework-architecture.md` | M | Catat baseline `main_window.cpp`/`.h` dan selisih aktual di issue |
| G4.6 **[W]** | Perluas `cmake/check_framework_boundaries.cmake` (atau test baru) agar `src/rona/domain` + `session_controller` dipastikan bebas Qt/OBS, lalu masukkan ke CTest | S | Saat ini boundary check hanya memeriksa `src/syntetika` |

**Kriteria lulus G4:** controller test lulus; smoke app identik dengan baseline;
`main_window.cpp` menyusut; tidak ada perilaku launch yang berubah.

---

## G5 — Regression `audio idle fast-path` & edge transport

**Tujuan:** memastikan jalur idle (yang baru diperbaiki di `f6dfa05`) tidak pernah
melewatkan producer baru — pondasi wajib untuk clip terjadwal timeline. Rujukan:
`audio_engine.cpp` ~899 (`engineIdle = ...`), `layer_synth_engine.cpp` ~514–520 &
`needsRender()`.

| ID | Task | Ukuran | Alternatif / catatan |
|---|---|---|---|
| G5.1 **[W]** | Karakterisasi kondisi idle: daftar semua kondisi skip vs bangun (scene kosong, layer synth tracks, master FX, metronome, test tone, ASIO, node audio producer, clip audio native) | S | Dokumentasikan di issue |
| G5.2 **[W]** | Ekstrak predikat murni `shouldSkipAudioBlock(...)` (atau setara) + unit test semua kondisi, termasuk regresi `needsRender` (bila baris fix di-revert, test gagal) | M | Bisa diletakkan di `rona-core`/modul engine headless |
| G5.3 **[W]** | Skenario runtime idle: idle → clip audio terjadwal → bunyi; idle → node MIDI clip baru → bunyi; stop → idle → start lagi; pause/resume | M | Bisa berupa bagian dari harness G7 |
| G5.4 **[W]** | Audit `transportPaused_` & fallback wall-clock saat audio engine tidak berjalan; log peringatan jelas; test pause/resume | S | — |

**Kriteria lulus G5:** test baru ada dan gagal pada kode pra-`f6dfa05` (atau setara);
lulus di CI; skenario idle→start terdokumentasi.

---

## G6 — Efek layer/crossfade per-layer & `LayerGroup::effects`

**Tujuan:** memperbaiki bug lama yang akan langsung terlihat di timeline (transisi
antar-clip): saat ini efek layer ditempel ke clip aktif sehingga selama crossfade
efek berjalan pada masing-masing clip, bukan sekali pada hasil campuran layer.
Rujukan: `composition_source.cpp` ~1554–1565 (`chain = postClip + layer.effects`
di dalam `if (layer.clip && slot.source)`).

| ID | Task | Ukuran | Alternatif / catatan |
|---|---|---|---|
| G6.1 **[W]** | Test reproduksi: 1 layer, 2 clip dengan transisi + efek layer (mis. brightness/contrast); capture frame saat crossfade; target = efek diterapkan sekali pada hasil campuran | M | Tetapkan dulu cakupan `layer.effects` vs `layer.look`/`transform`; sediakan fallback test headless bila pixel probe GPU CI flaky |
| G6.2 **[W]** | Refactor compositor: render layer (scene + crossfade) ke offscreen, terapkan `layer.effects` sekali pada tekstur layer, lalu blend ke accumulator; jaga jalur cepat bila `layer.effects` kosong | L | Mengubah `composition_source.cpp`; hati-hati budget pass |
| G6.3 **[C]** | `LayerGroup::effects`: putuskan — implementasi render group **atau** sembunyikan dari UI + dokumentasikan `passthrough` (data tetap tersimpan) | M | Implementasi penuh boleh ditunda ke v0.4 |
| G6.4 **[W]** | Cek performa setelah refactor (benchmark effect scope) — tidak regresi di luar budget | S | Bandingkan dengan baseline `docs/performance.md` |

**Kriteria lulus G6:** test G6.1 lulus; efek layer + crossfade benar; benchmark
tidak regresi berarti; keputusan group terdokumentasi.

---

## G7 — Smoke / integration playback di CI

**Tujuan:** jaring pengaman otomatis untuk playback nyata (launch audio+video
melewati boundary) di Windows dan macOS. Saat ini test kuat di model murni, belum ada
assert otomatis untuk runtime.

| ID | Task | Ukuran | Alternatif / catatan |
|---|---|---|---|
| G7.1 **[W]** | Definisikan skenario: muat fixture kecil deterministik (mis. `tests/fixtures/smoke-playback.rona` yang dibuat/di-commit, bukan demo 30 MB), launch quantised beberapa layer, jalankan minimal 15 dtk, kumpulkan fps, xrun/dropout, peak audio > ambang, error log, (jika ada) boundary jitter; verdict JSON + exit code | S | Fixture kecil menghindari artefak besar dan perubahan lokal `Project/Rona Demo.rona` |
| G7.2 **[W]** | Implementasi: mode smoke di `src/main.cpp` (mis. `RONA_SMOKE_PLAYBACK=1`) atau skrip `scripts/smoke-playback.{sh,ps1}` yang mem-parse log | L | Harus jalan di kedua OS |
| G7.3 **[W]** | Pasang di CI (job G1.4/G1.5) sebagai check wajib; simpan artifact log | S | — |
| G7.4 **[W]** | Dokumentasi cara menjalankan lokal & menambah skenario di `docs/release-checklist.md` / `docs/performance.md` | S | — |

**Kriteria lulus G7:** smoke playback hijau di CI macOS + Windows; sengaja merusak
launch/audio (uji negatif) membuat smoke gagal; log tersimpan.

---

## Urutan & jadwal yang disarankan

Total estimasi G1-G7 adalah **24-42 hari-orang**. Dengan satu pengembang, jalur gate saja
realistis **6-8 minggu**; 3D/polish paralel hanya boleh berjalan bila kapasitas tersisa atau
dikerjakan agen/kolaborator terpisah. Jangan mengunci rilis v0.2.0 ke tanggal 4 minggu.

| Fase | Isi | Hasil |
|---|---|---|
| **Minggu 1** | G1.1-G1.5 (konsolidasi + CI Windows/macOS OBS-ON, Qt 6.11.1), G5.1-G5.2 (karakterisasi idle + test regresi cepat), desain G2.1 + G3.1 + G4.1 | Satu branch + CI app; kontrak scheduler/identitas/controller disepakati; quick win G5 |
| **Minggu 2** | G4.2 + G4.4 (`SessionController` murni + unit test), G2.2 (`TransportScheduler` murni + unit test), G3.2-G3.3 (registry `clipId`/`layerId` + instance key), G6.1 | Modul inti lahir dan teruji tanpa menyentuh `tick()` |
| **Minggu 3** | G4.3 (pindahkan logika dari `tick()`), G3.4, G6.2 + G6.4 | Controller aktif; tidak ada perubahan perilaku; layer effects per-layer |
| **Minggu 4** | G2.3-G2.4 (**berurutan setelah G4.3**), G4.5-G4.6, G5.3 | Boundary pindah ke engine; `main_window.cpp` menyusut; runtime idle teruji |
| **Minggu 5** | G2.5-G2.6, G6.3 (conditional), G5.4 | Verifikasi jitter, video/event, pause/fallback; keputusan group effects |
| **Minggu 6** | G7.1-G7.4, dokumentasi, rilis v0.2.0 | Smoke playback CI Windows + macOS hijau; gate [W] selesai |
| **Buffer** | 1-2 minggu | CI/bootstrap/debug lintas OS, regresi, rilis |

**Aturan paralel:** G2.2 dan G4.2 boleh paralel karena modul murni terpisah. Integrasi
G2.4 dan G4.3 sama-sama menyentuh `tick()`/`mix_state` sehingga **wajib berurutan**
(disarankan G4.3 dulu, lalu G2.4). G1.4/G1.5 (CI app) dan G7 (smoke playback) juga sebaiknya
satu alur agar fixture/log konsisten.

**Paralel:** jalur 3D + penyelarasan/polish v0.2.0 (termasuk Node Editor Container Node yang
sudah masuk) berjalan di luar gate; batasnya: tidak mengubah kontrak scheduler/identitas yang
ditetapkan G2.1/G3.1, dan tidak menambah launch path baru di UI.

**Stop condition:** bila salah satu gate [W] belum selesai saat v0.2.0 dirilis, M1 v0.3 hanya
boleh menyentuh model murni (struct + serialisasi + test), dan M2 (playback) ditahan sampai
G2/G3/G4/G7 selesai.

## Peta task → file utama

| Gate | File yang paling sering disentuh |
|---|---|
| G1 | `.github/workflows/ci.yml`, `scripts/bootstrap-macos.sh`, `scripts/build-macos.sh`, `README.md` |
| G2 | `src/syntetika/core/transport_scheduler.{h,cpp}` (baru), `src/rona/engine/audio_engine.{h,cpp}`, `src/rona/ui/main_window.cpp`, `src/rona/engine/mix_state.h` |
| G3 | `src/rona/domain/model.{h,cpp}`, `src/rona/domain/clip_index` (baru), `src/rona/engine/mix_state.h`, `src/rona/engine/composition_source.cpp`, `src/rona/engine/audio_engine.{h,cpp}` |
| G4 | `src/rona/domain/session_controller.{h,cpp}` (baru), `src/rona/ui/main_window.{h,cpp}`, `CMakeLists.txt`, `tests/core_model_test.cpp`, `cmake/check_framework_boundaries.cmake` |
| G5 | `src/rona/engine/audio_engine.cpp`, `src/rona/engine/layer_synth_engine.{h,cpp}` |
| G6 | `src/rona/engine/composition_source.cpp`, test render/pixel probe |
| G7 | `src/main.cpp`, `scripts/smoke-playback.*`, `.github/workflows/ci.yml`, `docs/release-checklist.md` |

---

## Lampiran — Checklist ringkas (salin ke issue)

```text
G1 [ ] G1.1 merge macos→main  [ ] G1.2 Qt 6.11.1 seragam  [ ] G1.3 windows-core
   [ ] G1.4 macos-app OBS+smoke  [ ] G1.5 windows-app OBS+smoke  [ ] G1.6 proteksi main
G2 [ ] G2.1 desain scheduler  [ ] G2.2 TransportScheduler murni  [ ] G2.3 integrasi audio
   [ ] G2.4 pindah antrean dari tick()  [ ] G2.5 video/event  [ ] G2.6 harness jitter
G3 [ ] G3.1 desain identitas  [ ] G3.2 ClipIndex  [ ] G3.3 InstanceKey runtime
   [ ] G3.4 proteksi hapus  [ ] G3.5 (C) pool JSON
G4 [ ] G4.1 peta tanggung jawab  [ ] G4.2 SessionController  [ ] G4.3 pindahkan logika
   [ ] G4.4 unit test  [ ] G4.5 main_window menyusut + docs  [ ] G4.6 boundary check rona/domain
G5 [ ] G5.1 karakterisasi idle  [ ] G5.2 predikat murni + test  [ ] G5.3 skenario runtime
   [ ] G5.4 pause/fallback audit
G6 [ ] G6.1 test reproduksi  [ ] G6.2 refactor compositor  [ ] G6.3 (C) group effects
   [ ] G6.4 cek performa
G7 [ ] G7.1 definisi skenario  [ ] G7.2 implementasi  [ ] G7.3 CI  [ ] G7.4 dokumentasi
```


---

## Status implementasi Sprint 1 (26 Des 2026)

- **G1.2 (lokal siap, push workflow pending):** `scripts/bootstrap-qt.ps1` default dan
  README memakai Qt **6.11.1**; `scripts/test-macos.sh` memakai Qt tertinggi (tail -1).
  Workflow CI Windows yang sudah diperbarui (Qt 6.11.1, `windows-core` + `windows-app`
  OBS-ON smoke) disimpan di `scripts/ci-windows-workflow.yml`; `.github/workflows/ci.yml`
  belum bisa di-push karena token OAuth lokal tidak punya scope `workflow`
  (`refusing to allow an OAuth App to create or update workflow`). Owner perlu menyalin
  file via commit ber-scope `workflow`/GitHub UI.
- **G1.3/G1.4/G1.5 (siap):** workflow macOS ada di `scripts/ci-macos-workflow.yml`;
  workflow Windows lengkap di `scripts/ci-windows-workflow.yml`. Keduanya perlu disalin
  ke `.github/workflows/` oleh owner/token ber-scope `workflow`, lalu diverifikasi di
  runner (terutama bootstrap OBS/Qt Windows).
- **G4.1/G2.1/G3.1:** kontrak dikunci di `docs/arrangement-mode.md`.
- **G3.2:** `src/rona/domain/clip_index.{h,cpp}` (`ClipIndex`, `ClipRef`,
  `ensureLayerIds`; `Layer::id` additive) + test di `tests/foundation_test.cpp`.
- **G4.6:** `cmake/check_framework_boundaries.cmake` memeriksa `src/syntetika/**` dan
  `src/rona/domain/**`; CTest `framework-boundaries`.
- **G2.2:** `src/syntetika/core/transport_scheduler.h` (dedupe, offset sampel, catch-up,
  pause, cancel, shift) + test.
- **G4.2/G4.4:** kerangka `src/rona/domain/session_controller.{h,cpp}` + test manual,
  quantise beat/bar, empty column, toggle, stop/stop-all, ended/error, pause, override
  hook, `scheduleAt`.
- **G5.1/G5.2:** `src/rona/domain/audio_idle.h` (`shouldSkipAudioBlock`) dipakai
  `audio_engine.cpp`; test regresi `layerSynthNeedsRender` (`f6dfa05`).
- **G4.3 (sebagian, 26 Des):** `launchColumn`, `trigger`, dan eksekusi boundary antrean
  di `tick()` sudah memakai `SessionController` via bridge `LayerRuntime` mirror; autopilot
  walk + `handleEndedLocked` masih di host.
- **G3.3/G3.4 (fondasi):** `instance_key.h` + `LayerRuntime.instance_key` + `ClipIndex::canDeleteReference`/`referenceCountAfterRemoving`; test InstanceKey & delete guard. Migrasi penuh cache/voice ke `placementId` + guard UI menyusul M1.
- **G5.3 (temuan & fix):** fast-path audio idle kini tetap memajukan `transportBeat_`
  (kecuali pause) sehingga launch ber-quantise dari idle mengenai boundary; diverifikasi
  runtime (`launch_quantise=beat` dari idle → clip aktif).
- **Sisa sprint 2:** G4.3 sisa (autopilot/ended penuh + pengurangan `main_window.cpp`),
  G2.3-G2.4 integrasi scheduler ke audio callback sample-accurate, G3.3-G3.4 `InstanceKey`
  + delete guard, G5.3/G5.4 harness formal, G6, G7 smoke playback CI, lalu M1 v0.3.

- **Penyesuaian pra-rilis (Transform node, 26 Des):** hanya ada satu modul transform, yaitu
  node `transform` di Node Editor (default graph `source -> transform -> output`, ClipGraph
  v5 + `rona_nodes`). Kartu Transform clip-level dihapus untuk clip ber-node; semua slider
  transform otomatis ter-pin (checkbox aktif) sehingga langsung muncul di Clip > Parameters
  untuk setiap source yang memiliki Transform node (termasuk Test Card yang baru di-drop);
  pin tetap bisa dilepas manual. Node
  transform dieksekusi graph renderer (atau dibaca `solveClipTransform` untuk media native)
  sehingga transform diterapkan sekali. Detail kontrak di `docs/arrangement-mode.md` §8.

- **Audit pasca Transform node (26 Des):** perbaikan bug: (1) `updateNodeParamStream` untuk
  ClipGraph visual kini memakai ukuran komposisi & speed clip (bukan fallback 1280×720/100%)
  saat mengirim `param_patch` modulasi; (2) Undo/Redo edit Transform kanonik pada ClipGraph
  visual mengirim `param_patch`; (3) target dashboard clip transform mengirim `param_patch`
  untuk clip yang dirender node; (4) clip ber-node kembali menampilkan Opacity, Flip H/V,
  dan Blend di section Source setelah kartu Transform dihapus; section Transport non-media
  dihapus. Test tetap 7969 assertions / 173 test cases.

- **G2.3/G2.4 (26 Des):** scheduler audio realtime (`collectDueInto`, ring SPSC
  `takeDueTransportEvents`, `replaceTransportEvents`) + `SessionController::applyTransportEvent`
  + publish antrean dari UI; runtime quantised launch terverifikasi (`offset_ms` 6.67 ms,
  telemetry MCP). **G4.3:** autopilot walk, OnceClear/Ended dan durasi autopilot Beats/Seconds
  pindah ke `SessionController`; test 8006 assertions / 176 kasus. **G3.4:** guard
  `clearClip` memakai `ClipIndex`. **G7 lokal (macOS):** `scripts/smoke-playback.sh` +
  fixture `tests/fixtures/smoke-playback.rona` lulus (audioPeak>0, frames>0, 1 boundary
  event, 0 drop). **Sisa:** G6 compositor per-layer + `LayerGroup::effects`, smoke Windows/
  CI, G1 workflow token.

- **Audit bug edit Node tidak berdampak (26 Des):** akar masalah pada clip yang tidak
  merender lewat node graph: (1) clip MIDI murni (`source` `midi_clip`) yang ClipGraph-nya
  diberi node visual tidak pernah dianggap OBS clip (`isObsClip`) sehingga `sourceForClip`
  selalu `nullptr`; kini clip dengan `clipGraphUsesNodeVisuals` dirender lewat `rona_nodes`
  (termasuk preview, thumbnail, program, selection) dan `renderCanvas`/`renderProgram`
  memakai id sumber OBS aktual; (2) konversi MIDI murni ke Node Instrument meninggalkan
  ClipGraph lama (`midi_clip -> clip_output`) di samping graph `rona_nodes`, sehingga Node
  Editor mengedit graph yang tidak dirender; kini ClipGraph lama dibuang saat konversi,
  pembersihan hybrid legacy saat load/open editor, dan editor beralih ke graph sumber;
  (3) `fillMediaParams` tidak lagi mereset `muted` node `media.audio` saat sync mirror Clip
  Panel (edit mute dari Node Editor tidak hilang). Test 8039 assertions / 177 test cases.

- **Envelope Synth Macros di MIDI editor (26 Des):** menu **Envelope Synth Macros** di strip
  Synth Macros membuka editor envelope per-clip di area piano roll (keyframe beat/nilai
  ternormalisasi 0..1, interpolasi linear, `Alt` bebas grid, klik tambah, drag pindah,
  right-click/Delete hapus, Esc kembali ke Notes). Keyframe disimpan di
  `MidiClipData.synth_macro_envelopes` (additive JSON, ikut ClipGraph `midi_clip` node dan
  `duplicateMidiClipLoop`), dipetakan lewat katalog `midi_macro.h` untuk 7 instrumen built-in
  (poly_synth, model_d, wavetable, drum_player, drum_synth, karplus_strong, metallic).
  `LayerSynthEngine` mengevaluasi envelope pada sub-blok 32 sampel (cutoff/reso/env/release/
  drive/wave_pos/warp dan macro drum) sehingga tiap clip pada layer/instrumen yang sama
  memiliki suara berbeda; saat clip tanpa envelope aktif, config instrumen layer dikembalikan
  ke nilai dasar. Slider macro yang ter-automasi menampilkan nilai berjalan dan di-lock selama
  envelope aktif. Test 8337 assertions / 178 test cases.

- **Audit & perbaikan FFT (26 Des):** (1) Clip FFT tidak lagi lengket pada clip aktif:
  peta native probe OBS dipisah (`MixState::nativeClipFft` + `nativeFftMutex`, audio callback
  tidak lagi memegang `mix_.mutex`), tick hanya menggabungkan FFT engine fresh + native probe
  (tanpa `max` dengan frame sebelumnya), menganalisa ulang decay/erase map, dan analyzer voice
  media/synth men-decay saat pause/delay/silence; (2) External FFT tidak lagi fallback ke
  Composition FFT saat tidak ada audio input clip/hening — tetap `0`; (3) FFT GAIN sekarang
  diskalakan seragam ke Clip/Composition/Externalants di tick setelah analyzer bus raw, dan
  nilainya dipulihkan dari `comp_.reactivity` saat buka project/reset + slider tersinkron;
  (4) UI Layer Effect Clip FFT memakai FFT clip aktif layer (sama dengan renderer), bukan
  composition FFT; (5) kontrol Smoothing FFT yang mati dihapus dari UI (field tetap
  diserialisasi untuk kompatibilitas); (6) `FftAnalyzer::analyzeWindow()` kini benar-benar
  unsmoothed dan komentar rentang band diperbaiki (Low 46.9–234.4 Hz, Mid 281–2484 Hz,
  High 2531–16500 Hz). Test 8341 assertions / 178 test cases.

- **Audit pin parameter / slider Clip panel (26 Des):** (1) clip non-media dengan
  `clip_graph` visual (mis. pure MIDI clip + 3D composite `gltf_mesh/geo3d/camera3d/light3d/
  render3d/transform`) sebelumnya tidak pernah membangun `Clip > Parameters` karena panel
  hanya membaca `source.settings.graph` untuk `rona_nodes` dan `clip_graph` hanya untuk media
  clip; kini graph kanonik ClipGraph dipakai untuk semua tipe clip dan section Parameters
  menampilkan slider yang di-pin, plus tombol **Edit Nodes...** di Source. (2) Pin pada
  dropdown animasi `gltf_mesh` tidak menambah hitungan `pinned` sehingga section bisa
  tersembunyi bila hanya parameter itu yang di-pin — diperbaiki. (3) Edit parameter node
  visual/3D lewat slider Clip panel atau Node Editor kini memakai `param_patch` umum (angka,
  bool, string/choice/color) tanpa recreate source; identitas source ClipGraph hanya
  memperhitungkan topologi/tipe/data/cable (bukan params/layout/pan), sehingga drag slider
  tidak me-reload glTF atau mereset waktu animasi. `applyParamPatch` menerima parameter string.
  (4) Sync mirror MIDI ClipGraph tidak lagi menulis ulang `data.notes`/`data.midi_clip` jika
  nilai MIDI tidak berubah, sehingga edit properti/parameter lain tidak mengubah signature
  data dan tidak memicu source recreate. Test 8346 assertions / 179 test cases.

- **Audit stabilitas route Node Editor (26 Des):** (1) menghapus auto-splice saat drag node:
  melepas node di atas kabel tidak lagi menyisipkan node ke kabel/merubah rantai aktif
  (`insertNodeOnCable` dihapus); (2) drop media file (video/audio/glTF) ke Node Editor
  tidak lagi auto-wire ke Clip Output atau auto-link timeline — node media diletakkan
  terpisah dan wiring eksplisit; (3) rewire kabel hanya menghapus segmen lama bila koneksi
  baru lolos kompilasi graph (kegagalan tidak membuat source unwired); (4) bersihkan field
  tidak terpakai (`cableDragMoved_`, `NativeFftProbe::source`, lambda `findNodeByType`).
  Test 8346 assertions / 179 test cases.

- **G6 — Compositor per-clip post effect + layer effect sekali (26 Des):** `renderPostFxLayers`
  kini me-render item clip keluar dan masuk secara terpisah saat crossfade, menerapkan
  masing-masing rantai post-transform clip pada clip-nya sendiri, menggabungkan keduanya
  (alpha-over premultiplied) ke satu tekstur layer, lalu menerapkan `layer.effects` sekali
  pada hasil campuran tersebut sebelum compositing ke accumulator. Snapshot ringan effect
  clip (`ClipFxSnapshot`) disimpan per `LayerSlot` sehingga clip lama tetap membawa post
  effect-nya selama transisi; layer effect juga tetap berlaku saat clip aktif sudah null
  tetapi item lama masih fade-out. `LayerGroup::effects` tetap passthrough (disimpan, tanpa
  UI/render group) untuk v0.3+. Runtime smoke layer effect + crossfade multi-trigger lulus
  tanpa error shader/crash. G6.4 benchmark formal masih dapat dijalankan terpisah.

- **Container pinned parameters (26 Des):** pin parameter di dalam Container sekarang muncul
  di `Clip > Parameters`: `collectPinnedGraph` mengumpulkan node/exposed dari nested graph,
  edit nested memakai `setNodeParamAt` (path container -> child), deteksi perubahan pin
  memakai signature exposed rekursif. `nodeParamPatchBetween` dan normalisasi identitas
  source kini rekursif ke `container.data["graph"]`, sehingga edit parameter skalar di
  dalam Container juga dikirim sebagai `param_patch` tanpa recreate source; perubahan
  topologi/data nested tetap recreate source. Test 8346 assertions / 179 test cases.


- **Demo v2 + default project + benchmark (27 Des 2026):** `library/projects/Rona Demo V020.rona`
  dibuat ulang lewat generator `tools/demo_project.cpp` (`rona-demo-project`, `EXCLUDE_FROM_ALL`):
  4 layer global × 8 kolom dibagi 5 halaman berbasis genre (Tech House, Acid Trance, Dubstep, Drum & Bass, Gamelan Fusion) — 160 clip per halaman, semua source family, 8 template Hybrid AV, engine 3D
  (mesh/instancer/glTF tertanam), Media MP4/WAV, Website inline code, SVG, Image, Audio Analyzer,
  Container pinned params (modulasi nested), semua VFX/utility/audio/MIDI node, 6 layer instrumen
  dengan MIDI Clip + Synth Macro envelopes, 6 layer audio FX, audio bus, groups, crossfade, Dashboard
  panel, dan Deck. Project dibundel ke `resources/projects` dan dibuka otomatis sekali pada launch
  pertama instalasi baru (disalin ke `Documents/Rona` agar Save tidak menulis ke bundle; flag
  `defaultProjectOpened` di preferences; override `RONA_DEFAULT_PROJECT` / `RONA_NO_DEFAULT_PROJECT`).
  Packaging macOS menyalin project ke `Project/Rona Demo V020.rona` + aset rilis
  `Rona-Demo-V020.rona`. Script `scripts/benchmark-macos.sh` (micro + live MCP + budget JSON)
  memakai project ini sebagai default; `benchmark.ps1` juga diarahkan ke project yang sama.
  **G6.4** dijalankan: layer 1 (layer effect + clip effect) 60.1 fps PASS; stress 11 layer 46.5 fps
  (`comp` p95 14.11 ms FAIL, `frame` p95 22.96 ms WARN, audio/xrun sehat) — baseline terdokumentasi
  di `docs/performance.md` §8. Versi project/rilis dinaikkan ke **0.2.0**; test 8354 assertions /
  180 test cases (termasuk packaging aset glTF/Image node).

- **Drag glTF/GLB ke cell → node composition 3D (27 Des):** `core::makeGltf3DClip()`
  (`src/rona/domain/gltf_clip.{h,cpp}`) membangun clip `rona_nodes` 3D lengkap:
  `gltf_mesh` → `geo3d` (mesh + material glTF), `camera3d`, 2 `light3d` (directional +
  point), `color_field` environment gradien → `render3d` → `transform` kanonik → `output`,
  dengan pin `animation`/`emission`/`exposure` dan pin Transform default. `addFilesAt()`
  menerima `.glb/.gltf` (drag dari panel **Files** atau Finder/Explorer ke cell grid / Clip
  panel), double-click file glTF di Files juga menambahkan clip; panel Files menampilkan
  `.glb/.gltf`; path asset ikut dipaket saat Save (packaging glTF node). Test total
  **8477 assertions / 186 test cases**.

- **Fix Node Editor edits ignored setelah pin slider (27 Des):** `param_patch` lama yang
  tertinggal di stored settings source `rona_nodes` membuat `applySettings()` selalu
  memilih `applyParamPatch` dan mengabaikan graph baru dari Node Editor (perubahan kamera/
  lighting/topologi tampak tidak berfungsi setelah slider di-pin dan dipakai). Perbaikan:
  `applySourceUpdates` menghapus `param_patch` pada update graph penuh; `applySettings`
  memprioritaskan graph baru bila teks graph berubah (compile + reset `lastParamPatch`),
  baru fallback ke patch bila graph sama/tidak ada. Test 8477 assertions / 186 test cases.

- **Audit bug M1/pool (27 Des):** (1) `ClipIndex` kini menghitung referensi placement
  Timeline (grid + dek + timeline) sehingga delete guard G3.4 tidak membiarkan clip yang
  masih dipakai Timeline terhapus; `findClipById`/`uniqueClipId` juga mengenal clip pool
  (`Composition::clips`) walau tidak ada di grid/dek. (2) Loader proyek memeriksa
  `formatVersion`/`compatibility.minReader` secara aman (angka/string) dan menolak format
  > 3 tanpa exception. Test **8494 assertions / 187 test cases**, `ctest` 2/2.

- **Audit media storage (28 Des):** (1) `saveProject` menulis ke arsip sementara lalu
  mengganti `.rona` hanya setelah finalize sukses (save gagal tidak lagi merusak project
  lama). (2) `autoPack`/Pack dengan file media yang hilang tidak lagi menggagalkan seluruh
  save: resource tetap disimpan sebagai referensi `missing` (halaman HTML juga). (3)
  `loadProject` menolak entry zip-slip (`..`, path absolut, drive/UNC) dan tidak pernah
  me-resolve `packedEntry` manifest di luar folder cache. (4) URL halaman browser packed
  disimpan sebagai path relatif (`folder/index.html`), bukan `file:///folder/...`; path
  relatif Windows (`\\`) dinormalisasi saat dibuka di POSIX. (5) `packPaths` relatif
  di-resolve terhadap folder project. (6) Preferensi `project/autoPack` dibaca saat startup
  (tidak hanya saat dialog Project Media dibuka). (7) Unpack "Original Locations" untuk path
  absolut platform lain (mis. `C:/...` di macOS) tidak lagi membuat folder `C:` palsu; entry
  unpack divalidasi dan copy ke file yang sama dilewati. Test **8587 assertions / 192 test
  cases**, `ctest` 2/2.

- **Audit v3/model & cleanup (28 Des):** (1) Cleanup Unused Media kini memakai snapshot
  `buildSaveSnapshot()` yang sama dengan Save (sync deck, ClipGraph hasil konversi, state VST,
  dokumen SVG, transform node) dan mereset baseline autosave setelah sukses. (2) Load v3:
  id clip pool ikut diperhitungkan sebelum repair id grid yang hilang/duplikat sehingga id
  hasil repair tidak bertabrakan dengan clip pool. (3) `ensureLayerIds` memperbaiki id layer
  duplikat (layer pertama dipertahankan, duplikat diberi id unik baru). (4) Metadata resource
  manifest (mediaMode/originalPath/packedEntry/packed/size) dibaca type-safe; tipe JSON salah
  tidak lagi memicu exception saat membuka project. Test **8620 assertions / 195 test cases**,
  `ctest` 2/2.

- **glTF drop UX (28 Des):** `makeGltf3DClip()` kini default background transparan
  (`render3d.clear_alpha = 0`, `clear_color = #000000`, `environment_background = false`)
  sehingga objek 3D langsung menyatu di atas layer; seluruh transform `geo3d` (pos_x/y/z,
  rot_x/y/z, scale, scale_x/y/z) di-expose sehingga muncul sebagai slider di Clip >
  Parameters; Clip panel punya tombol **Open Camera View...** (aktif bila graph punya
  `camera3d`) yang membuka dialog 3D Camera View interaktif tanpa perlu membuka Node Editor
  lewat `openScene3DEditorDialog()` dan `MainWindow::mutateClipNodeGraph()`.

- **Sinkron fitur Windows `f63f96f` (28 Des):** MIDI DAW toggle, audio cook/Freeze-Cook,
  utility node Time Slider & FFT Audio, Batch Optimize Media sudah ikut di-rebase ke branch
  macOS dan lolos build + test; penyesuaian macOS: pesan ffmpeg di `OptimizeJob`/`CookJob`
  dinetralkan (bukan `ffmpeg.exe`/`rona.exe`, lookup lewat `HapConvertJob::ffmpegExecutable`
  yang cross-platform), path relatif backslash Windows dinormalisasi saat cook & Batch
  Optimize, catatan lokasi cache macOS diperbarui. Smoke `RONA_COOK_SMOKE=1` dan
  `RONA_COOK_AUDIO_SMOKE=1` lulus di macOS (HAP 15 frame + audio f32 48 kHz).

- **Light Editor dari Clip panel + right-drag pan (28 Des):** tombol **Open Light Editor...**
  aktif di Clip panel (rona_nodes & ClipGraph) bila graph punya node `light3d`, membuka
  dialog 3D Light Editor yang sama dengan Node Editor. Di Light Editor, **klik kanan + drag**
  untuk light `spot`/`point` menggeser posisi light sejajar bidang pandang preview camera
  (pan lokasi, arah `dir_*` tetap) — analog camera pan di 3D Camera View; drag kiri tetap
  orbit, Shift+drag spot tetap aim.

- **Light/Camera editor slider controls (28 Des):** kontrol numerik 3D Camera View (FOV,
  Near, Far) dan 3D Light Editor (Intensity, Range, Spot Inner/Outer) kini memakai
  `ParamSlider` seperti panel Clip — cukup drag slider untuk Intensity (angka live, double-click
  untuk ketik, klik kanan reset) dan satu gesture drag = satu langkah undo. Wheel/Ctrl+wheel
  tetap bisa mengubah Intensity/Range dan tersinkron dengan slider.

- **Light intensity via Shift+wheel (28 Des):** di 3D Light Editor, **Shift+scroll mouse**
  (dan wheel biasa) menaikkan/menurunkan intensitas lampu; Ctrl+scroll tetap Range; slider
  Intensity ikut tersinkron.

- **Light Editor camera-like controls (28 Des):** kontrol preview Light Editor dibuat
  analog 3D Camera View: light `spot` — drag kiri orbit lokasi + re-aim cone ke target
  tetap, right-drag / Shift+drag pan lokasi (arah tetap), wheel dolly sepanjang arah aim,
  Shift+wheel intensity, Ctrl+wheel range; `point` — drag kiri orbit origin, right/Shift
  pan, wheel dolly radial; `directional` — drag kiri aim sudut; slider Intensity/Range/
  Spot tetap tersinkron.

- **Light Editor preview = light POV (28 Des):** preview 3D Light Editor kini dirender dari
  posisi & arah aim light yang diedit (spot: FOV mengikuti Spot Outer; point/directional:
  FOV 60), bukan dari camera scene — analog Camera View. Implementasi lokal di
  `node_editor_window.cpp` (`applyLightPreviewCamera` meng-override camera node hanya di
  graph preview sementara; tidak menyentuh engine3d, format project, atau graph clip).
  Drag kiri/kanan/wheel light spot & point kini identik dengan orbit/pan/dolly Camera View
  pada light-POV preview; overlay light arrow diganti reticle tengah.

- **Switch antar lighting di Light Editor (28 Des):** bila graph punya >1 node `light3d`,
  dialog 3D Light Editor menampilkan dropdown **Light** (mis. `Light 1 - directional (id 4)`,
  `Light 2 - point (id 5)`) untuk berpindah light tanpa menutup dialog; `nodeId_` aktif
  dipakai untuk param, preview Light POV, dan slider. Berlaku dari Clip panel maupun Node
  Editor.

- **UI anti-terpotong / anti-menumpuk (28 Des):** tab **Preferences > Audio** dibungkus
  `QScrollArea` (sebelumnya konten setinggi >600px dipaksa masuk dialog 480px sehingga baris
  tertekan/terpotong) dan ukuran default dialog diperbesar (760x600, min 640x480); form
  Audio/Appearance/Video memakai `QFormLayout::WrapLongRows`; pesan monitoring tidak lagi
  menyebut "Windows output device" dan catatan audio input yang usang diperbarui. Label-label
  nilai di panel Composition/Layer/Clip/MIDI/Warp/Transisi/Inspector yang sebelumnya
  `setFixedWidth` (mis. "Master Output", "Instrument", "Blend Mode", "Duration", value label)
  kini `setMinimumWidth` sehingga melebar bila font butuh ruang dan teks tidak terpotong.
  Theme Editor diberi lebar minimum 620 + default 660x660 agar grid 2 kolom tidak menekan
  label/swatch.

- **Fix Preferences overlap/terpotong (28 Des):** akar masalah setelah dicek visual via
  capture PNG per-tab: (1) `QFormLayout` Audio diisi baris sebelum layout dipasang ke
  halaman → widget (combo "Audio backend"/"512 samples") sempat tampil di (0,0) menumpuk
  label; form kini dimasukkan ke layout lebih dulu, widget ASIO yang tak dipakai di macOS
  di-hide (dan kotak Input/Output Configuration kosong tidak ditampilkan), tab Audio
  dibungkus scroll; (2) label tab "Au.../Featur.../Vid..." ter-elide karena mewarisi
  stylesheet tab dock MainWindow → `tabs_` diberi stylesheet sendiri + `ElideNone` +
  `setExpanding(false)`; (3) teks "?" pada Core Foundation diganti em dash. Hook
  `RONA_PREF_CAPTURE` menangkap tiap tab Preferences ke PNG untuk verifikasi.

- **Eksekusi P1/P2 (28 Des):** demo `library/projects/Rona Demo V020.rona` dibuat ulang
  825 KB packed via `tools/demo_project.cpp` (autoPack), fixture `smoke-playback.rona`
  dikembalikan; `scripts/ci-local-macos.sh` 7 gate lulus; benchmark v0.2.1 PASS (page0
  layer0 54.4 fps, p95 frame 17.32 ms, JSON di `artifacts/benchmarks/benchmark-v0.2.1-*`);
  versi dinaikkan 0.2.1; `docs/windows-parity-v0.2.1.md` dibuat; Timeline M2 core
  (`SongClock`/`TimelinePlayer`) + M3 panel (`TimelinePanel` dock, seek/add/drop/zoom)
  ditambahkan dengan test total 8981 assertions / 207 test cases. CI GitHub Actions tetap
  terblokir token scope `workflow` (dijalankan lokal).

- **In-app updater macOS Phase 1+2 (28 Des, v0.2.2):** `UpdateChecker` kini membaca GitHub
  Releases API (`/releases?per_page=20`), memilih rilis semver tertinggi (termasuk
  pre-release), membaca aset `*-macos-arm64.zip` + `.sha256`, dan fallback ke commit check
  bila tidak ada release. Splash/About card menampilkan versi + tombol **Update Sekarang**;
  menu **Help > Check for Updates...** ditambahkan. `UpdateInstaller` mengunduh `.sha256`
  + ZIP (progress/cancel), verifikasi SHA-256 + ukuran, ekstrak dengan `ditto`, verifikasi
  `codesign --verify --deep --strict` + `CFBundleShortVersionString`, lalu swap atomik
  `Rona.app` via helper script detached + relaunch/rollback. Hook `RONA_UPDATE_SMOKE=1`
  diuji lulus (fake signed app 9.9.9 via file:// URL). Catatan: `RONA_UPDATE_SMOKE` masuk
  `scripts/ci-local-macos.sh` gate 8/8.

- **v0.2.3 — View > Panels / MIDI Clip dock fix (28 Des):** `applyMidiDawEnabled()` kini
  menyembunyikan toggleViewAction MIDI dari View > Panels saat MIDI DAW off dan saat on
  memaksa `midiClipDock_` kembali docked di LeftDockArea + tabify dengan Clip/Audio Clip
  (layout lama yang floating/terlepas diperbaiki otomatis); state DAW diterapkan ulang di
  akhir buildUi setelah semua dock ada (sebelumnya call awal terjadi sebelum dock dibuat).
  Evaluasi updater: rilis v0.2.3 disiapkan agar app v0.2.2 bisa auto-update nyata via
  Help > Check for Updates / splash; gate lokal `scripts/ci-local-macos.sh` 8/8 lulus.

- **v0.2.4 — Splash lebih besar (28 Des):** ukuran splash dinaikkan dari 30% → 60% layar
  (cap ukuran desain 1376×768, tetap menjaga aspek rasio) dan tombol kartu update
  diperbesar (tinggi 38, font 13) agar tombol **Update Sekarang** / **Buka Repo** mudah
  dilihat & diklik di display besar/hi-DPI. Capture splash 1152×643 terverifikasi tanpa
  teks tumpang tindih.

- **Paritas updater Windows (28 Des, `main`):** `UpdateChecker` memilih aset
  `Rona-<tag>-win64.zip` + `.sha256` di Windows. `UpdateInstaller` kini mendukung Windows:
  ekstrak ZIP dengan `miniz` + validasi path anti zip-slip (batas ukuran hasil ekstrak),
  verifikasi kelengkapan (`rona.exe`, `ffmpeg.exe`, `obs.dll`, `Qt6Core.dll`, `resources`)
  dan versi file `rona.exe` via WinAPI (`GetFileVersionInfoW`/`VerQueryValueW`, link
  `version`), lalu swap folder aplikasi lewat helper PowerShell detached yang menunggu PID
  keluar, rename lama → backup, pindahkan staging, jalankan `rona.exe`, hapus backup;
  rollback bila gagal. `RONA_UPDATE_SMOKE=1` kini juga jalan di Windows (fake ZIP 9.9.9 +
  `.sha256` via `file://`, override `RONA_UPDATE_TEST_APP_DIR`) dan lulus `ok=1 staged=1`.
  Teks UI update dinetralkan untuk kedua platform. `src/rona.rc` numeric version
  disamakan ke `0.2.8.0`. Sisa: build/upload `Rona-v0.2.8-win64.zip` + `.sha256` dan uji
  manual end-to-end di DPI 100/125/150%.

- **M4 core timeline editing (28 Des):** fungsi edit murni di `timeline.{h,cpp}` (snap, move,
  trim head/tail, loop-extend, split, duplicate, delete, nudge) + test regresi; UI Timeline
  tetap tersembunyi via `kTimelineFeatureEnabled=false`. Sinkron Windows `b5f5470`
  (in-app updater parity) sudah di-pull, build + test macOS lulus (9040 assertions / 209 test
  cases, ctest 2/2).

- **v0.2.5 - View menu cleanup + M4 core (28 Des):** item **MIDI DAW** dan **Studio mode**
  dihapus dari menu **View** (MIDI DAW tetap di Preferences > Features; Studio/Live tetap
  lewat tombol footer Preview; `midiDawAction_`/`studioAction_` dihapus). Core M4 timeline
  edit commands (snap/move/trim/loop-extend/split/duplicate/delete/nudge) ditambahkan di
  `timeline.{h,cpp}` + test; UI Timeline tetap di belakang `kTimelineFeatureEnabled=false`.
  Test suite 9040 assertions / 209 test cases.

- **v0.2.6 — Pesan MIDI DAW dirapikan (28 Des):** semua tooltip/status "View > MIDI DAW"
  diganti menjadi **Preferences > Features > Enable MIDI DAW**; tidak ada lagi rujukan ke
  item View yang sudah dihapus. Studio/Live tetap hanya di tombol footer Preview.

- **Update UI tanpa tombol GitHub (28 Des):** dialog **Help > Check for Updates...** kini
  hanya menampilkan **Update Sekarang** + **Cancel** (tombol "Buka di GitHub" dihapus);
  kartu splash juga hanya menampilkan **Update Sekarang** (tombol "Buka Repo" dihapus).

- **Perbaikan bug pra-rilis (28 Des, v0.2.6):** helper `replaceFilePreservingOld`
  (`MoveFileExW(MOVEFILE_REPLACE_EXISTING)` di Windows) dipakai untuk save project,
  `preferences.json`, dan `themes.json` agar kegagalan replace tidak menghapus file lama;
  ditambah test regresi. Updater Windows: validasi ZIP menolak komponen berakhiran
  titik/spasi dan nama device Windows, paket wajib memuat folder `resources`, `core`,
  `data`, `platforms`, helper memverifikasi `rona.exe` baru tetap berjalan sebelum
  menghapus backup, Cancel tidak lagi memunculkan warning gagal, dan tag pre-release
  dinormalisasi ke versi numerik untuk verifikasi paket. Reset Layout menerapkan ulang
  status MIDI DAW (dock tidak bocor saat DAW off); `PreferencesDialog::showAppearanceTab`
  memilih tab Features dengan benar; fallback `Rona.Info.plist` disamakan ke `0.2.6`.
  Test suite total 9046 assertions / 210 test cases.

- **v0.2.7 — Safe Area Guide dihapus dari menu View:** toggle Safe Area tetap ada di menu
  klik kanan monitor Preview/Program (`PreviewDisplay`), tidak lagi di View.

- **v0.2.7 — Edit menu dirapikan (28 Des):** menu **Edit** kini berisi **Undo**, **Redo**,
  dan **Settings...** (shortcut `Ctrl+,`/Cmd+,; tombol toolbar Settings tidak lagi memegang
  shortcut ganda). Item sistem macOS yang disuntikkan AppKit ke menu Edit (*Writing Tools*,
  *Start Dictation*, *Emoji & Symbols*) dihapus otomatis saat menu dibuka.

- **v0.2.8 - Preferences > Video: Composition Canvas (28 Des):** tab Video mendapat bagian
  **Composition Canvas** (preset 16:9/9:16/4:3/1:1/21:9 + Custom, spin width 16-7680 px /
  height 16-4320 px). Apply/OK memanggil `MainWindow::setCanvasSize()` untuk project aktif
  lewat callback `onCanvasChanged`; Cancel tidak mengubah canvas. Tab Video dibungkus
  QScrollArea agar tetap muat di jendela kecil.

- **v0.2.9 - Windows installer (Inno Setup) + updater setup.exe (28 Des):** rilis Windows
  kini berupa installer per-user `Rona-v<versi>-win64-setup.exe` (`installer/windows/Rona.iss`,
  dikompilasi `scripts/package-release.ps1` lewat ISCC; shortcut Start Menu + opsi Desktop +
  uninstaller; data pengguna tidak disentuh), bukan ZIP portable. `scripts/release-windows.ps1`
  otomatis memasang Inno Setup 6 via winget/choco, build, test, package installer, verifikasi
  SHA-256, dan upload ke GitHub Release. In-app updater Windows kini memilih aset
  `-win64-setup.exe` (fallback `-win64.zip` lama): verifikasi versi file installer, lalu helper
  PowerShell menjalankan installer senyap dengan backup/rollback folder aplikasi.
- **Windows parity v0.2.9 (28 Des):** `scripts/release-windows.ps1` diperbaiki untuk Windows
  PowerShell (named splatting hashtable untuk `build.ps1`/`test.ps1`/`package-release.ps1`,
  `gh release view` tidak lagi melempar exception saat release belum ada sehingga `gh release
  create` jalan); `Edit > Settings...` memakai fallback `Ctrl+,` karena
  `QKeySequence::Preferences` kosong di Qt Windows; `RONA_UPDATE_SMOKE=1` menguji mode ZIP
  dan `setup.exe` (`installer=1`). Installer `dist/Rona-v0.2.9-win64-setup.exe` berhasil
  dibangun dan diuji silent install/uninstall di Windows.

- **Paritas Windows shortcut Settings (28 Des):** `QKeySequence::Preferences` kosong di Qt
  Windows (hanya terisi `Cmd+,` di macOS), sementara shortcut tombol toolbar sudah dihapus
  pada penyesuaian menu Edit. `Edit > Settings...` kini memakai fallback eksplisit `Ctrl+,`
  bila standard key kosong, dan tooltip tombol Settings menampilkan native shortcut.

- **v0.2.10 — Perbaikan Fit clip to canvas (28 Des):** helper domain `core::applyClipFitMode`
  dipakai tombol Fit header media card, tombol Fit baru di header Clip panel non-media,
  tombol Fit footer preview, dan dropdown Resize (media Advanced + generik): membersihkan
  Resize box/scale/pos/anchor serta me-reset base modulasi legacy `transform/*` **dan**
  kanal Transform node `param/<nodeId>:*` (sebelumnya Fit tidak berefek setelah slider
  Scale/Position di Clip > Parameters dipakai). `fillMediaParams` menyimpan `resize_mode`,
  `box_width`, `box_height` pada lane `media.video`; renderer node visual kini menghormati
  Fill/Fit/Stretch/Original/box (sebelumnya selalu cover). Test regresi baru di
  `tests/core_model_test.cpp`; suite 9091 assertions / 212 test cases.

- **Kebijakan rilis (28 Des):** **v0.2.10 = rilis FINAL lini v0.2.** Pengembangan
  selanjutnya masuk **v0.3.0 Timeline** (`docs/roadmap-v0.3-timeline.md`). **Jangan bump
  versi, tag, atau GitHub Release baru** sebelum fungsi Timeline benar-benar berfungsi
  sesuai mindset & workflow dan disetujui bersama; `kTimelineFeatureEnabled` tetap `false`.
  Tim Windows: selesaikan hanya installer `Rona-v0.2.10-win64-setup.exe` dari commit
  `e336e84` untuk release `v0.2.10`, lalu bekukan rilis.

- **v0.3 Timeline M2 milestone 1 (28 Des, di atas 0.2.10):** `core::TimelinePlayback`
  (SongClock + TimelinePlayer: play/pause/stop/seek/loop/override dengan aturan Session ↔
  Timeline terkunci), `LayerRuntime.placement_id` + resolusi clip pool di
  `activeClipFor`, bridge `MainWindow` (delta master beat, apply event Started/Stopped/
  Looped, override Session, reset saat load/undo), test regresi TimelinePlayback + pool
  runtime; `offsetTick`/seek offset dipetakan ke playhead media lewat
  `placement_clip_start_tick` + `timelineTicksToSeconds()` (audio biasa, ClipGraph lane,
  cooked sidecar, warped cache, video non-engine); boundary Timeline dijadwalkan ke
  `TransportScheduler` audio callback (`TimelineStart`/`TimelineStop` + `offsetSamples`);
  loop-extend placement (`LayerRuntime.placement_loop` + `timelineEffectivePlayMode()`
  memaksa loop untuk audio dan video); scrub UI Timeline (`beginScrub/scrubTo/endScrub` +
  drag ruler, tombol Play/Stop dan `Space` di panel, bridge `timelineScrub*` di MainWindow);
  suite **9188 assertions / 216 test cases**, `ctest` 2/2, smoke release lulus. UI Timeline
  tetap di belakang `kTimelineFeatureEnabled=false`; belum ada bump versi.

- **v0.3 Timeline M3/M4 siap uji lokal (28 Des, di atas 0.2.10):** panel Timeline lengkap
  dengan editing (multi-select, move lintas layer atomik via
  `timelineApplyPlacementEdits`, trim head/tail + loop-extend, razor/Ctrl+K split,
  duplicate auto-slot, delete, nudge, snap, marker, loop region draggable, ruler bar+detik,
  badge LOOP), shortcut `Space/C/S/M/L/F/+/−/Home/End/Ctrl+K/Ctrl+D/Del/panah/Esc`, dan
  `onTimelineEdit()` di MainWindow dengan satu gestur = satu undo step + refresh setelah
  undo/redo. `kTimelineFeatureEnabled=true` (dock di-raise saat startup; `RONA_TIMELINE_UI=0`
  menyembunyikan) agar langsung bisa dicoba; versi tetap 0.2.10 beku. Suite **9198
  assertions / 217 test cases**, `ctest` 2/2, release/theme/update smoke lulus. Polish UI
  Timeline bergaya NLE/FilmCraft: timecode besar, tool Select/Razor/Snap/Loop/Marker, track
  header + badge AV, ruler dual + pin marker, clip berpita label dengan motif filmstrip/
  waveform/MIDI/generator, context menu, snap guide, zoom di cursor + scrollbar horizontal;
  playhead diam saat Timeline stop. Preview blok clip kini memakai thumbnail asli clip
  (filmstrip tile) + overlay waveform dari `AudioEngine::waveformPeaks()` untuk clip ber-audio
  dan overlay note MIDI asli untuk clip ber-MIDI; klasifikasi MIDI palsu diperbaiki. Belum:
  command registry UI+MCP, Add scene to timeline, voice audio-block sync, rilis v0.3.0.

- **Freeze/Cook HAP Alpha (setelah v0.2.10, tanpa bump versi):** perbaikan cook tidak
  memiliki alpha/berlatar hitam. `NodeGraphFrameRenderer::render()` mempertahankan alpha;
  `CookJob` mengirim straight RGBA (`Format_RGBA8888`) dan memakai `HapPreset::HapAlpha`
  (`-format hap_alpha`); resep visual lama `hap`/`hapq` dipetakan ke `hap_alpha` agar cook
  opaque menjadi `NeedsRecook` + fallback live; `RONA_COOK_SMOKE` memverifikasi corner
  alpha 0 / center alpha 255. Test suite 9224 assertions / 218 test cases (setelah
  milestone workflow P1 Timeline).

- **v0.3 Timeline P1 workflow (29 Des, di atas 0.2.10):** seek tanpa retrigger
  (`TimelinePlaybackEvent::Seeked` + `clipTick`; `TimelinePlayer::seek` diff active set),
  `AudioClipSpec.seekSerial` / `LayerRuntime.placement_seek_serial` (audio/stretcher
  seek in-place), `needTimelineSeek` untuk OBS native video + `VideoSync.timelineSeekSerial`
  untuk engine video (tanpa `generation++`/rebuild); layer lock clip
  (`clipAllowedOnLayer`, validasi `validateTimeline`, add/drop/move UI); compiler modular
  `ClipRuntimePlan` (`clip_runtime_plan.{h,cpp}`) dipakai preview Timeline untuk capability
  visual/audio/MIDI/transport. P2 awal: `TransportArbiter` (soft `TimelineArmed` /
  `SessionLive`, ownership layer, override `Alt+klik`, lock layer, guard trigger/column/
  dashboard, edit lock saat playing) + tombol Arm di toolbar Timeline. Versi tetap 0.2.10;
  suite **9245 assertions / 219 test cases**, `ctest` 2/2, release smoke lulus. Belum:
  ClipLane/PlacementRuntimeService penuh, command registry UI/Node Editor/MCP,
  multi-timeline page.

- **v0.3 Timeline fondasi kolaborasi Windows-Mac (29 Des, di atas 0.2.10):**
  `ClipRuntimePlan` + `ClipLaneSpec`/`clipPlanPreviewKind()`; `PlacementRuntimeService` +
  `ClipLane`/`ClipLaneRegistry` headless (Started/Seeked/Stopped/Looped, seek tanpa
  recreate lane, `releaseLayer` untuk Session takeover) dipakai
  `MainWindow::applyTimelineEventsLocked()`; `TimelineCommandRegistry` (validasi tipe,
  katalog JSON) + `MainWindow::executeTimelineCommand` satu pintu untuk UI, Node Editor
  bridge, dan MCP (`timeline.commands`, `timeline.command`); panduan kolaborasi
  `docs/timeline-collab-guide.md`. Versi tetap 0.2.10; suite **9335 assertions / 222 test
  cases**, `ctest` 2/2, release smoke lulus. Belum: provider lane engine nyata di host,
  bridge Node Editor, multi-page.

- **v0.3 Timeline multi-page core (29 Des, di atas 0.2.10):** `TimelinePage` +
  `Composition.timeline_pages`/`active_timeline_id` (mirror `timeline`), helper
  migrate/add/duplicate/remove/move/switch/validate/repair, serialisasi additive v3
  `timelinePages`/`activeTimelineId` (single-page lama tetap `timeline`), repair lintas
  page, undo snapshot menyimpan pages, command/MCP `timeline.page.*`; edit Timeline
  meng-commit mirror ke page aktif dan playback config membandingkan page id. Versi tetap
  0.2.10; suite **9413 assertions / 223 test cases**, `ctest` 2/2, release smoke lulus.
  Belum: tab strip UI page, switch quantized saat playing, provider lane engine nyata.

- **v0.3 Timeline P3 page switch + tab strip (29 Des, di atas 0.2.10):**
  `TimelinePlayback` multi-page (`requestPageSwitch`/`switchPage`, `PageSwitched` event,
  quantized di bar/loop boundary, immediate saat stopped/`quantized=false`),
  `TimelinePlayer::configureTimeline`, `PlacementRuntimeService`/`TransportContext.pageId`,
  MainWindow apply/reseat page switch, command `timeline.page.switch` dengan status
  pending, dan tab strip halaman di panel Timeline (`+ Page`/`Dup`/`Del`/klik tab/
  `Ctrl+Cmd+PageUp/Down`). Versi tetap 0.2.10; suite **9482 assertions / 224 test cases**,
  `ctest` 2/2, release smoke lulus. Belum: provider lane engine nyata, bridge Node Editor.

- **v0.3 Timeline P3 polish (29 Des, di atas 0.2.10):** `renameTimelinePage` + command
  `timeline.page.rename`; context menu page tab (Rename/Duplicate/Move Left/Move
  Right/Remove); badge pending switch di caption panel; rename/move tidak reset playhead;
  Add at Playhead/drop Session lewat command `timeline.clip.add`. Versi tetap 0.2.10;
  suite **9486 assertions / 224 test cases**, `ctest` 2/2, release smoke lulus.

- **v0.3 Timeline provider lane nyata (29 Des, di atas 0.2.10):** modul
  `rona/engine/timeline_lanes.{h,cpp}` + `registerBuiltinTimelineLanes()` mendaftarkan
  provider `midi.clip` (`MidiClipLane` -> `AudioEngine::seekLayerClipBeat` pada
  Started/Seeked, phase-lock ke `ctx.localBeat`), dipilih via `ClipRuntimePlan.lanes`;
  command `timeline.lanes` untuk daftar provider/active placements. Versi tetap 0.2.10;
  suite **9505 assertions / 225 test cases**, `ctest` 2/2, release smoke lulus.

- **v0.3 Timeline P2 Stop All Layers (29 Des, di atas 0.2.10):** `globalTransportStop()`
  menghentikan Timeline playback/placements, reset `PlacementRuntimeService`/lane,
  `TransportArbiter::resetOverrides()` (lock tetap), reset field placement di LayerRuntime;
  tombol Stop Layer Control lewat command `timeline.stop_all_layers` (MCP tersedia). Versi
  tetap 0.2.10; suite **9507 assertions / 225 test cases**, `ctest` 2/2, release smoke lulus.

- **P1 lane provider media/graph/generic (29 Des, di atas 0.2.10):** `timeline_lanes.cpp`
  mendaftarkan provider `media.video`, `media.audio`, `graph.visual`, `graph.audio`,
  `generic.visual` (`TrackedTransportLane`: context/loop/playing/active) di samping
  `midi.clip` sehingga semua key `ClipRuntimePlan::lanes` punya factory; `timeline.lanes`
  melaporkan 6 provider. Compiler `ClipRuntimePlan` kini memetakan `rona_nodes` ke
  `graph.visual` (bukan `generic.visual`). Test baru
  `ClipRuntimePlan lane providers cover media, MIDI, graph, 3D and HTML clips` (audio-only,
  HTML, 3D glTF graph, ClipGraph visual+audio). Suite **9529 assertions / 226 test cases**,
  `ctest` 2/2, `ci-local-macos.sh` 8/8 PASS. Pemindahan aksi engine seek/loop media dari
  bridge `LayerRuntime` host ke provider masih lanjut.

- **P1 lane context service (29 Des, di atas 0.2.10):** `PlacementRuntimeService::activeContext
  (layerId)` mengembalikan `TransportContext` terakhir yang dikirim ke lane providers
  (`clipTick`/`seekSerial`/`placementLoop`). `MainWindow::syncAudioEngine()` dan
  `enforceUiTransport()` untuk layer live kini membaca state Timeline dari service ini
  (bukan field duplikat `LayerRuntime`); `Entry.timelineClipStartTick` disnapshot sekali
  per pass. Studio program snapshot tetap memakai bookkeeping program. Test `activeContext`
  di `PlacementRuntimeService creates lanes...`; suite **9539 assertions / 226 test cases**,
  `ctest` 2/2, `ci-local-macos.sh` 8/8 PASS.

- **P2 lock UI + badge ownership (29 Des, di atas 0.2.10):** `LayerStrip` mendapat ikon
  gembok clickable (`lockToggled`, region Lock) + badge ownership di area monitor (`TL`,
  `OVR`, `LOCK`; warna dari token tema) yang di-refresh dari `TransportArbiter::owner()`;
  context menu layer **Lock Layer (Timeline)**; command/MCP `timeline.layer.lock` (params
  `layer`, `locked`). Audit trigger: `triggerCells` (Dashboard matrix) dan trigger cue di
  Clip panel kini lewat `TransportArbiter::noteSessionLaunch` (locked layer ditolak);
  `trigger()`, `launchColumn()`, MCP/OSC/keyboard sudah melalui arbiter. Suite
  **9539 assertions / 226 test cases**, `ctest` 2/2, `ci-local-macos.sh` 8/8 PASS.

- **P3 polish multi-timeline + tes kinerja (29 Des, di atas 0.2.10):** `MainWindow`
  menyimpan playhead per page di `timelinePagePlayheads_` (play/stop/seek/scrub/tick/switch;
  dibersihkan saat reset/load) dan restore posisi halaman target saat switch stopped;
  `PageTabButton` drag-drop reorder tab (`timeline.page.move`); command/MCP
  `timeline.page.cancel_switch`; memilih halaman aktif saat pending membatalkan queued
  switch; test undo/redo lintas page + cancel pending. Benchmark Timeline ditambahkan ke
  `benchmarks/rona_bench.cpp` (Release Apple Silicon): plan compile 1000× 4.186 ms,
  playback seek/scrub 1000× 0.398 ms, placement apply seek 1000× 0.915 ms
  (`artifacts/benchmarks/micro-20261229-150842.json`). Suite **9562 assertions / 227 test
  cases**, `ctest` 2/2, `ci-local-macos.sh` 8/8 PASS.

- **Node Editor & ClipGraph bridge (29 Des, di atas 0.2.10):** callback `setOnChanged`
  Node Editor diekstrak ke `MainWindow::applyClipGraphEdit` (satu adapter untuk ClipGraph
  source of truth + mirror Clip + update renderer); command/MCP baru
  `timeline.clip.graph.node_param`, `set_exposed`, `add_node`, `remove_node`, `connect`,
  `set` memanggil adapter + `commitUndo(true)`. Test baru `ClipGraph edit affects every
  Timeline placement and undo restores it`. Suite **9575 assertions / 228 test cases**,
  `ctest` 2/2, `ci-local-macos.sh` 8/8 PASS.

- **Audit stabilitas & performa playback Timeline (29 Des, di atas 0.2.10):** audit jalur
  `TimelinePlayback`/`PlacementRuntimeService`/`syncAudioEngine`/`enforceUiTransport`;
  perbaiki `rememberTimelinePlayhead()` di tick agar hanya menulis saat Timeline aktif
  (sebelumnya unconditional tiap tick), tambah stress test
  `TimelinePlayback advances a dense looped timeline without dropping boundaries`
  (4 layer × 16 placement, 60 s @ 60 Hz, multiple loop wraps); benchmark baru
  `timeline.playback_advance` (0.126 ms/3600 tick) dan `timeline.page_switch`
  (0.954 ms/1000 queued switch) di `benchmarks/rona_bench.cpp`. Live benchmark Apple
  Silicon 8 s: 60.1 fps, p95 frame 16.72 ms, ui p95 0.36 ms, audio p95 0.10 ms, xrun 0
  (PASS). Suite **16782 assertions / 229 test cases**, `ctest` 2/2, `ci-local-macos.sh`
  8/8 PASS. Artefak: `artifacts/benchmarks/micro-20261229-154212.json`,
  `benchmark-20261229-154220.json`.

- **Layout Phase 0 — Timeline compact (29 Des, di atas 0.2.10):** `TimelinePanel` mendapat
  tombol **Collapse header** (menyembunyikan baris timecode/caption + tab page; tab page
  otomatis tersembunyi saat 1 page) dan tombol density track **Rows 50/36/28** (Normal /
  Compact / Slim; gutter 176/132/112 px, ruler 30/26/22 px) yang dipakai `TimelineCanvas`
  secara runtime (bukan konstanta paint statis), minimum tinggi canvas 150→80; default
  **Compact + header collapsed** agar dock 240 px menampilkan ±4 track tanpa memakan ruang
  grid; state tersimpan di `layout.ini`. Suite 16782 assertions / 229 test cases, ctest
  2/2, `ci-local-macos.sh` 8/8 PASS.

- **Timeline layer order bottom-up (29 Des, di atas 0.2.10):** `TimelinePanel::setComposition`
  membangun `rows_` terbalik sehingga **Layer 1 di baris paling bawah** dan layer lebih
  tinggi di atas (`LayerRow.layerIndex` menyimpan indeks asli); `setSelectedRow`, `Add at
  Playhead`, dan `dropClip` memetakan baris tampilan ↔ indeks layer sehingga drop/command
  layer lock tetap benar. Suite 16782 assertions / 229 test cases, ctest 2/2.

- **Timeline collapse track (29 Des, di atas 0.2.10):** tombol **TRACKS ▾ / COMPOSITION ▸**
  di label sudut kiri atas gutter track (bukan toolbar; `timeline/tracksCollapsed` di `layout.ini`) meng-collapse multitrack
  menjadi satu baris **Composition** (badge `ALL`) yang menampilkan seluruh placement dari
  semua layer; expand mengembalikan baris per layer (Layer 1 tetap di bawah). Drop Session
  clip pada mode collapsed dipetakan ke layer asal clip. Suite 16782 assertions / 229 test
  cases, ctest 2/2, `ci-local-macos.sh` 8/8 PASS.


- **Layer Control cells+sliders mode (29 Des, di atas 0.2.10):** View ->
  `Layer Control: Cells + Sliders Only` menyembunyikan chrome strip (X/B/S, blend,
  monitor, SYNC/gear/autopilot/transport, T/transition blend, nama/lock/crossfader,
  CLEAR ALL/master/crossfader header) dan memadatkan strip jadi 3 slider M/A/V saja
  (`LayerStrip::setCompactMode`, lebar 70 px, `MiniFader` full-height); grid cell dan
  header kolom tetap sejajar. Preferensi disimpan di `layout.ini` (`layerControl/compact`).
  Versi tetap 0.2.10; suite tetap **16782 assertions / 229 test cases**, `ctest` 2/2,
  release smoke lulus.

- **Layer Control display options (29 Des, di atas 0.2.10):** View -> `Layer Control
  Display` dengan toggle independen `Show Sliders (M/A/V)` dan `Show Layer Controls` serta
  preset `Full`, `Cells + Sliders Only`, `Cells + Controls Only`, `Cells Only`. Strip
  mendukung 4 kombinasi (`LayerStrip::setDisplayOptions`, controls-only menyembunyikan
  fader dan menggeser blok kanan; cells-only menyembunyikan strip+divider); pengaturan
  disimpan di `layout.ini` (`layerControl/showSliders`, `layerControl/showControls`, migrasi
  `layerControl/compact`). Versi tetap 0.2.10; suite **16782 assertions / 229 test cases**,
  `ctest` 2/2, startup GUI untuk ketiga mode baru lulus.

- **Layer Control mode Sliders + X/B/S/Blend (29 Des, di atas 0.2.10):**
  `LayerStrip::setDisplayOptions(showSliders, showLeftControls, showRightControls)` +
  `preferredWidth`; toggle kiri/kanan dipisah di `View -> Layer Control Display`
  (`Show X/B/S + Blend/Name/Lock`, `Show Monitor/SYNC/Transport/Transition`) dan preset
  `Preset: Sliders + X/B/S/Blend` (lebar 209 px: X/B/S/Normal, nama/lock/A/B, M/A/V tanpa
  blok kanan). Preferensi `layerControl/showLeftControls`/`showRightControls` (migrasi dari
  `showControls`/`compact`). Versi tetap 0.2.10; suite **16782 assertions / 229 test cases**,
  `ctest` 2/2, startup GUI mode baru lulus.

- **Fix trigger rejected pada project legacy v2 (29 Des, di atas 0.2.10):** project v2
  (termasuk Rona Demo V020) tidak punya `Layer::id`; `TransportArbiter::noteSessionLaunch`
  lama menolak layer id 0 sehingga cell tidak jalan dan Composition/Preview Monitor gelap.
  Fix: `ensureLayerIds(comp_)` di constructor/reset/openProject/restoreUndo, defensive
  `noteSessionLaunch(0)` mengikuti fokus/override, `MainWindow::trigger()` mengembalikan
  bool dan MCP `composition.trigger` melaporkan hasil sebenarnya (bukan selalu true), pesan
  notice membedakan layer terkunci vs Timeline Armed. Suite **16785 assertions / 229 test cases**, `ctest` 2/2, release smoke lulus.

- **Layer Control controls di header corner (29 Des, di atas 0.2.10):** `CLEAR ALL`,
  `MASTER`, dan crossfader A/B tetap di header corner aslinya (tanpa bar tambahan/extra
  tinggi) dan selalu tampil di semua preset dengan layout adaptif wide/compact/tiny;
  `gridStartX` minimum 80 px dan cells-only memakai row spacer agar header kolom tetap
  sejajar dengan cell. Versi tetap 0.2.10; suite **16785 assertions / 229 test cases**,
  `ctest` 2/2.

- **Layer Control crossfader di deck bar + Cells Only murni (29 Des, di atas 0.2.10):**
  crossfader A/B dipindah dari header corner ke sisi paling kiri deck bar (`A [crossfader] B ->
  deck tabs / tombol +`); header corner tinggal `CLEAR ALL` +
  `MASTER` adaptif. Preset `Cells Only` menyembunyikan strip/divider, kontrol corner, dan
  crossfader A/B, tetapi column header dan deck bar (tab deck + tombol `+`) tetap tampil
  (gridStartX=0, selaras dengan header).
  Versi tetap 0.2.10; suite **16785 assertions / 229 test cases**, `ctest` 2/2, release
  smoke lulus.

- **Deck bar sejajar column (29 Des, di atas 0.2.10):** tombol deck memakai lebar cell 88 px
  + gap 2 px dan mulai di offset `gridStartX` yang sama dengan Column 1; area crossfader
  mengisi offset kiri tersebut (lebar `gridStartX`, tersembunyi di Cells Only). Versi tetap
  0.2.10; suite **16785 assertions / 229 test cases**, `ctest` 2/2, release smoke lulus.

- **Bugfix UI (29 Des, di atas 0.2.10):** dashboard target `comp.crossfader` mengonversi
  nilai 0..1 ke slider 0..100 (sebelumnya ×1000 sehingga slider langsung mentok 100 untuk
  nilai >0.1); `TimelinePanel` mempertahankan layer terpilih saat rebuild baris (urutan
  bottom-up) dan saat toggle collapse/expand track (`selectedLayerHint_`).


- **UI performance pass (29 Des, di atas 0.2.10):** hilangkan spike live trigger &
  playhead: thumbnail PNG di-encode secara lazy saat save (bukan di tick), thumbnail hanya update
  cell/strip/timeline block yang berubah (tanpa rebuild Timeline/inspector penuh), painter
  Timeline cache font + partial repaint strip playhead, palette token & `themedCss` di-cache
  per revisi tema, konfigurasi `SessionController`/timeline tidak dibangun ulang tiap tick.
  Layout, tema, dan perilaku UI tidak berubah. Versi tetap 0.2.10; suite **16785 assertions
  / 229 test cases**, `ctest` 2/2, release smoke lulus; benchmark UI p95 3.86 ms (budget 5 ms).

- **Feature toggle Timeline Editor (29 Des, di atas 0.2.10):** `TimelinePreferences
  { editorEnabled = true }` di `preferences.json` (`timeline.editorEnabled`); checkbox
  **Enable Timeline Editor (Timeline dock, transport & MCP timeline commands)** di
  Preferences > Features; `timelineUiEnabled()` kini membaca preferensi runtime (env
  `RONA_TIMELINE_UI=0` tetap hard-hide). `MainWindow::applyTimelineEditorEnabled()` hide/show
  dock + `View > Panels > Timeline`, stop Timeline bila sedang jalan, tampilkan Dashboard,
  dan `executeTimelineCommand` menolak command `timeline.*` saat nonaktif. Suite 16785
  assertions / 229 test cases, ctest 2/2.


- **P1 Timeline selesai — provider `ClipLane` nyata (29 Des, di atas 0.2.10):**
  provider `media.video`, `media.audio`, `graph.visual`, `graph.audio`, `generic.visual`,
  `midi.clip` mempublikasikan `TimelineLaneState` miliknya (keyed `placementId`) dan
  menjalankan aksi engine langsung: `AudioEngine::setTimelineClipState()` menerapkan
  offset/warp/loop/seek di `AudioEngine::setScene()`, `midi.clip` memanggil
  `seekLayerClipBeat()`. `MainWindow::syncAudioEngine()` dan `enforceUiTransport()` tidak
  lagi membaca `PlacementRuntimeService::activeContext()` atau field placement duplikat di
  `LayerRuntime`/`program.layers`; `LayerRuntime::placement_clip_start_tick`,
  `placement_seek_serial`, `placement_loop` dihapus. State retired dipertahankan agar
  snapshot Studio tetap sinkron; dibersihkan saat reset/load/undo/Stop All. Layout/tema
  tidak berubah; suite lulus, `ctest` 2/2, release smoke lulus.

- **Fix drag reorder tab panel bertumpuk (30 Des, di atas 0.2.10):** saat beberapa panel
  menjadi multi-tab dalam satu dock group, drag tab ke tab lain kini menampilkan preview
  posisi target dan memanggil `QTabBar::moveTab()` saat dilepas (urutan tab ikut tersimpan
  di layout). Drag tab ke tab bar group lain menabify ke group tersebut. Build, suite,
  `ctest` 2/2, dan release smoke lulus.

- **Hapus Dashboard Links 1-8 dari tab Composition (30 Des, di atas 0.2.10):** section
  `Dashboard (Links 1-8)` beserta 8 rotary knob dihapus dari panel Composition; data
  `comp_.dashboard` dan Dashboard dock tetap dipertahankan. Binding knob lama dan array
  `dashboardSliders_`/`dashboardLabels_` dibersihkan. Build, suite, `ctest` 2/2, release
  smoke lulus.

- **Audit stabilitas & bugfix menyeluruh (30 Des, di atas 0.2.10):**
  Timeline/playback: wrap loop memproses boundary tail dan timestamp stop di loop end,
  page switch quantized di loop end tidak double-wrap, play ulang setelah akhir non-loop
  restart dari 0, `advanceTo` unseeded tidak melompat ke 0, pending page switch tetap
  mengikuti boundary meski melewati durasi non-loop, seek setelah override Session
  memulai ulang lane, lookup placement lintas page, fallback offset tick 0.
  Session/lock: kolom menghormati layer lock dan queue lama dibersihkan; LaunchColumn
  memvalidasi target; autopilot bag tidak memilih clip aktif berulang.
  Timeline edit: move/duplicate/apply menolak clip lintas layer dan repair membuang
  placement yatim; next_id di-advance setelah split/duplicate/marker.
  Audio/provider: offset Timeline memakai BPM terkini, hash scene menyertakan placementId,
  state provider diamankan mutex, dead fields di `TimelineLaneState`/lane dibersihkan,
  restore undo tidak meninggalkan placement yatim, clear/eject/clear-all melepas lane.
  UI: reorder tab multi-panel memakai langkah adjacent (QMainWindow bookkeeping benar),
  PNG thumbnail basi dihapus saat capture baru, inspector & Timeline ikut update untuk
  thumbnail baru/custom, ClipCell Piano hanya release jika trigger benar-benar ditekan,
  waveform cache diinvalidasi saat path audio berubah, caption beat update, clipping
  rounded clip dipertahankan, cache resolume token custom theme di-rebind, hash dock
  header per-window, reset project me-refresh Timeline. Ditambah 5 regression test
  (`247 test cases`, `16977 assertions`). Build/link, suite, `ctest` 2/2, release smoke
  lulus. (Catatan: copy staging build sempat tertutup proses `rona-stage-mapping.exe`
  milik worktree lain; link `rona.exe` sukses dan smoke lulus.)

- **WIP Rona Display (30 Des, di atas 0.2.10; dulu bernama Rona Stage Mapping):** paket in-repo
  `packages/stage-mapping` ? core headless `.rsm` v3 (multi-Stage, Input/Output slice,
  warp/mask/edge-blend, migrasi v1/v2), editor 3 tab Qt, receiver Spout/NDI/Media/Web,
  publisher shared-memory Rona Output, standalone `rona-stage-mapping.exe`, serta
  embedded **Advanced Display** di dialog Output (referensi aditif `stage_mapping` di
  `.rona`). Ditambahkan ke build, installer/packaging, `run-stagemapping.cmd`, dan
  `docs/stage-mapping.md`. Suite (**17034 assertions / 251 test cases**), `ctest` 2/2,
  release smoke lulus. Catatan: masih WIP untuk pengembangan fitur lanjutan; aturan
  `hardcode-guard`/budget `main_window.cpp` akan diterapkan setelah WIP ini stabil.

- **Output to Stage + receiver Stage Mapping (30 Des, di atas 0.2.10):** preferensi
  `video.stageOutputEnabled` ditambah di Preferences > Video sebagai centang **Output to
  Stage** di atas Spout2/Syphon; `RonaOutputPublisher` di-configure saat startup dan Apply
  sehingga frame program RONA dikirim via shared memory ke Rona Display (standalone
  maupun Advanced Display) tanpa membuka dialog. Receiver Rona di Stage Mapping aktif
  default (`useRonaDefault = true`, termasuk `.rsm` lama tanpa field settings). Suite
  **17046 assertions / 252 test cases**, `ctest` 2/2, release smoke lulus.

- **Fix pipeline input/output Stage Mapping (30 Des, di atas 0.2.10):** input: layer
  opacity Stage kini diterapkan, routing `useStageLayer`/`stageLayerId` dari layer
  terisolasi (core + UI combo), Region Mode Rect/Polygon dengan vertex editing, rect
  berotasi digambar/di-resize sesuai rotasi, `SourceRuntime` retry membuka shared-memory
  channel untuk sender yang mulai belakangan, referensi layer yatim dibersihkan saat
  layer/stage dihapus, polygon mode triangle (>=3 titik) diperbaiki. Output: opacity screen
  diterapkan terakhir (opacity 0 selalu hitam), solo yang di-bypass tidak menyembunyikan
  slice lain, soft-edge auto-overlap menghormati solo/bypass, screen disabled/langsung
  dikosongkan, delay screen 0?1000 ms benar-benar menunda frame output window, ukuran
  maksimum screen disamakan (8192), output window ditutup saat ganti project, guard
  double-click window tanpa handle. Ditambah test input/output baru; suite
  **17097 assertions / 261 test cases**; build 2 target, `ctest` 2/2, release smoke lulus.

- **Screen patching + diagnostik output Stage Mapping (30 Des, di atas 0.2.10):**
  menu klik kanan Screen (Virtual/Spout/NDI/Display + Refresh Displays) dengan aturan satu
  display fisik untuk satu screen; Test Pattern per screen runtime-only (None/Muted/White/
  Masked/Pattern alignment chart) + Render Info Overlay (resolusi, mode, Draw FPS);
  `patchScreenDisplay` melepas screen lain dan membersihkan flag primary, nama Virtual
  konsisten, Pattern tetap menggambar chart saat Stage raster kosong, FPS preview memakai
  jam monotonic dan aman dari pembagian nol, caption overlay multi-baris, state diagnostik
  di-reset saat ganti project, frame timer output di-reset saat clear. Suite
  **17151 assertions / 265 test cases**, `ctest` 2/2, release smoke lulus.

- **GPU pipeline Stage Mapping + CPU fallback (30 Des, di atas 0.2.10):** paket
  `packages/stage-mapping/gpu` (StageGpuHost/StageGpuDisplay/StageGpuRenderer libobs),
  refactor `rona-obs-host`, kanvas/editor dan output window memakai obs_display native
  dengan overlay Qt (gizmo/handle/kalibrasi/mesh/Render Info), `--gpu-selftest` parity
  CPU vs GPU (mean abs diff ~0.30/255), cache scene per revision + hash (tidak push tiap
  tick), delay/test-pattern di GPU. Perbaikan integrasi: CPU fallback dipulihkan penuh
  (`paintEvent` kanvas + output window, render CPU preview/output, label `[CPU]` vs
  `[GPU libobs]`), `RONA_STAGE_GPU=0` dihormati, frame CPU fallback memakai overlay
  kalibrasi Qt tanpa duplikasi, fingerprint overlay menyertakan mesh, timer FPS/delay
  aman, framework macOS (IOKit/CoreFoundation) ditautkan ke `rona-obs-host`. Suite
  **17176 assertions / 266 test cases**, `ctest` 2/2, release smoke lulus, gpu-selftest
  lulus.

- **Toggle Enable/Disable Node Editor (30 Des, di atas 0.2.10):** preferensi baru
  `nodeEditor.enabled` (default true, `preferences.json`) + checkbox **Enable Node Editor
  (node graph authoring)** di Preferences > Features. Saat nonaktif: window Node Editor
  ditutup, `openNodeEditor()` ditolak dengan status notice, aksi Open/Edit Nodes, Convert
  to Node, Customize Visual in Node Editor, tombol Edit Nodes di Clip panel, serta tombol
  Node Editor / + MIDI In di MIDI Clip panel disembunyikan. Runtime ClipGraph/node clip
  tetap render & play dan project tidak berubah. Berlaku tanpa restart. Suite & `ctest`
  2/2, release smoke lulus.

- **Audio Clip editor: middle-click drag pan (30 Des, di atas 0.2.10):** pada kanvas
  waveform Audio Clip, klik-tengah + drag kiri/kanan melakukan pan horizontal saat ter-zoom
  (konten mengikuti cursor, dibatasi 0..max scroll, sinkron dengan `hScroll_`/label zoom),
  cursor ClosedHand saat drag, dan state pan di-reset saat ganti clip/mode.

- **Install from ZIP lokal + declarative visual source node (30 Des, di atas 0.2.10):**
  Add-on Manager membaca `rona-addon.json` dari arsip ZIP lokal (miniz), menghitung
  SHA-256, memvalidasi entri via zip-slip guard, ekstrak atomik ke
  `<settingsDir>/addons/<id>/<version>/`, menyimpan metadata `local`/`enabled` di
  `addons.json`; tombol **Install from ZIP...** dan **Enable/Disable** per kartu di
  Preferences > Add-ons. Manifest `provides.visualSources[]` mendaftarkan dynamic
  `NodeTypeSpec` (kategori Visual Source, renderer `grid`) lewat `NodeRegistry` +
  `setAddonVisualSources`; renderer grid generik di `node_graph_source.cpp`; enable/disable/
  uninstall menyinkronkan node palette. Add-on Source Grid (`addon.source_grid`) disimpan
  di repo (`addons/source-grid/`, paket `addons/source-grid-0.1.0.zip`) dan tercantum di
  `resources/addons/catalog.json` sehingga bisa di-install langsung lewat tombol Install
  Add-on Manager; `scripts/pack-addon.ps1` + dokumentasi format di
  `addons/source-grid/README.md`, `docs/architecture/addon-platform.md`,
  `docs/user-guide.md`. Suite **17295 assertions / 273 test cases**, `ctest` 2/2,
  release smoke lulus.

- **Default UI & Source Grid catalog (30 Des, di atas 0.2.10):** dialog Output
  menyembunyikan tombol **Advanced Display...** sementara fitur Stage Mapping belum selesai;
  default `preferences.json` v3 menonaktifkan MIDI DAW dan Timeline Editor (toggle tetap
  bisa diaktifkan dari Preferences > Features); Dashboard dock hidden/tidak tercentang di
  View > Panels secara default dan layout state version dinaikkan ke 6. Add-on Source Grid
  dipindah ke `addons/source-grid/`, paket `addons/source-grid-0.1.0.zip` disimpan di repo,
  dan `resources/addons/catalog.json` memuat entri `source-grid` (ukuran + SHA-256) sehingga
  Source Grid bisa di-install langsung dari tombol **Install** di Preferences > Add-ons.
  Test katalog + install Source Grid lewat Add-on Manager ditambahkan. Suite
  **17331 assertions / 274 test cases**, `ctest` 2/2, release smoke lulus.

- **Generative Geometry 3D node family (30 Des, di atas 0.2.10):** enam modul 3D baru
  (`voxelize`, `voxel_points`, `space_colonization`, `branch_sdf`, `sdf_mesh`, `mesh_ao`)
  + port types baru (`Voxels`, `Points`, `Branches`, `Sdf`) + library CPU
  `generative_geometry` (surface voxelization + flood-fill interior, voxel point sampler,
  Runions-style space colonization dengan spatial hash, smooth capsule-union SDF, Surface
  Nets meshing, SDF/voxel ambient occlusion). `engine3d` mendukung `CustomMesh` (CPU)
  dengan layout vertex +AO dan shader D3D11/Metal mengalikan baked AO; `buildCpuMesh`
  mengekstrak mesh primitive/glTF/custom untuk voxelize/AO. Runtime Node Editor men-cache
  hasil generatif per signature; template menu
  **Generative Geometry: Voxels -> Space Colonization -> SDF + AO (3D)**. Test baru di
  `tests/generative_geometry_test.cpp` + engine3d custom mesh/AO. Suite
  **26231 assertions / 278 test cases**, `ctest` 2/2, release smoke lulus.

- **Bump versi rilis 0.2.11 (30 Des, disetujui owner):** metadata rilis dinaikkan dari
  0.2.10 ke **0.2.11** - `CMakeLists.txt`, `src/rona.rc` (FileVersion/ProductVersion
  0.2.11, numeric 0,2,11,0), fallback `update_checker`, `installer/macos/Rona.Info.plist`,
  default `scripts/package-release.ps1` dan `scripts/package-release-macos.sh`, README,
  release checklist, roadmap master. Lini fitur: Add-on Manager lokal + Source Grid,
  default MIDI/Timeline off + Dashboard hidden + Output Advanced Display disembunyikan,
  dan pipeline Generative Geometry 3D.

- **MIDI Clip Editor: genre Arabic & Bali padat (30 Des, di atas 0.2.11):** dua entri baru
  di `genreBook()` (`arabic` "Arabic", `bali` "Bali") otomatis muncul di dropdown Genre A /
  Mix With untuk generator Bassline, Pad, Melody, dan Drum. Pola 16th-note padat: bass/
  melodi hampir kontinu, pad 4 ketukan/bar (Arabic 4 suara, Bali 5 suara), dan seluruh role
  drum (kick/snare/ghost/clap/rim/hat/open-hat/perc) aktif. Test memverifikasi jumlah genre
  (23), note drum/bass/melodi Arabic & Bali lebih padat dari House pada setting sama, serta
  tetap deterministik/in-scale. Suite **26271 assertions / 280 test cases** lulus.

- **MIDI Scale Arabic, Persian Dastgah & Indian Raga + Psychedelic Jazz Fusion (31 Des,
  di atas 0.2.11):** `kScales` diperluas ke 23 scale 12-TET: Maqam Hijaz/Nahawand/Kurd/
  Bayati, Dastgah Shur/Mahur/Chahargah, Raga Bhairav/Bhairavi/Yaman/Bhupali/Kafi/Kirwani;
  semua dipetakan ke `custom_scale_mask` (`clipScaleToSequencer` case 10-22) untuk
  Bassline/sequencer. Genre baru `psychedelic-jazz-fusion` ("Psychedelic Jazz Fusion")
  menambahkan groove hipnotik syncopated 3+3+2, motif melodi 2 bar, pad 5 suara + seventh
  dengan 2 perubahan akor/bar, dan drum padat. Label tool `Random Drum Groove` kini
  menghitung jumlah genre dinamis. Test scale/mode baru + genre ditambahkan. Suite
  **26883 assertions / 281 test cases** lulus.

- **Visual Batch 1: Pop-Art, Comic Ink & Acid Chrome (31 Des, di atas 0.2.11):** node
  `pop_pattern` (mode `comic_sunburst`, `seigaiha_waves`, `hazard_stripes`,
  `radial_city_bokeh`, `warped_op_grid`), FX `comic_ink` (posterize + ben-day halftone +
  Sobel ink outline + RGB misregistration, mode `comic_ink`/`ben_day_only`/
  `acid_posterize`), upgrade `metaballs` dengan `style` (`classic`, `liquid_chrome`,
  `ink_splatter`, `chrome_splatter`) + `accent`/`splat_color` + droplet satelit.
  Source Family/preset baru: `pop_pattern` (5 preset), `spider_verse_portal`
  (`spider-burst`, `neon-manga`), `acid_chrome` (`acid-alert`, `hazard-splatter`), plus
  preset metaballs `liquid-chrome`/`ink-splatter`. Test node/preset/graf komposit
  ditambahkan; suite **27064 assertions / 282 test cases** lulus. Batch 2 menyusul
  (`sticker_cutout`, `collage_patchwork`, `diagram_hud`).

- **Pop Pattern finalisasi ? texture slot switch (31 Des, di atas 0.2.11):** renderer `pop_pattern`
  dipisah ke modul Qt `src/nodes/modules/visual/source/pop_pattern.{h,cpp}` + test render
  nyata 5 mode dan preview PNG opsional (`RONA_POP_PREVIEW_DIR`). Tiap slot Primary/Secondary/
  Accent kini punya switch mode `solid`/`texture` (`color_a_mode`, `color_b_mode`,
  `color_c_mode`) dan port input Texture `color_a_tex`, `color_b_tex`, `color_c_tex`; gambar
  dari node Texture lain di-map ke kanvas sebagai warna slot, fallback ke warna solid bila
  belum terhubung. Mode `hazard_stripes` memakai slot Primary sebagai ground. Suite
  **27099 assertions / 283 test cases** lulus.

- **Engine 3D - render pipeline switch + kualitas realtime (31 Des, di atas 0.2.11):**
  node `render3d` mendapat `render_mode` (`legacy`/`fast`/`balanced`/`cinematic`/`custom`),
  fog analitik (linear/exp/exp2 + height falloff), SSAO half-res, bloom, depth of field,
  FXAA, post color (vignette/grain/CA/saturation/contrast), HDR RGBA16F + pass tonemap,
  SSAA `render_scale` 0.25-2.0, `shadow_bias` + PCF 5x5, mipmap GPU + anisotropic 8x.
  Backend Metal menerima fog, shadow 5x5, mipmap, SSAA; rantai post lanjutan D3D11-first.
  Test render baru (fog, SSAO, bloom, DoF, FXAA, SSAA, MSAA+HDR, custom) lulus.
