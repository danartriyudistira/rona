# RONA - Rencana Jangka Pendek (Sprint 1: Fondasi v0.2)

Status: 25 Desember 2026, baseline `fbc85a1`.
Horizon: **2 minggu (~10 hari kerja)**.
Fokus: menutup G1, quick win G5, mengunci desain G2.1/G3.1/G4.1, dan memulai modul
murni G3.2/G4.2/G2.2. Timeline UI (M3/M4 v0.3) **bukan** bagian sprint ini.

## Tujuan akhir sprint

1. `main` menjadi satu-satunya branch pengembangan; `macos` dibekukan/dihapus setelah CI
   macOS terbukti hijau.
2. CI benar-benar menguji aplikasi yang dirilis: Windows + macOS, Qt 6.11.1, **OBS ON**,
   `RONA_SMOKE=1`, core tests + CTest, jalan di push dan PR.
3. G5 selesai minimal G5.1-G5.2: kondisi audio idle terdokumentasi dan dilindungi unit test
   yang gagal bila regresi `f6dfa05` muncul lagi.
4. Tiga kontrak desain terkunci di `docs/arrangement-mode.md`: identitas clip/layer/placement
   (G3.1), state machine + pemilik scheduler/controller (G2.1 + G4.1), dan aturan edit/tempo.
5. Modul murni pertama lahir dengan unit test: `ClipIndex`/`Layer::id` lookup (G3.2),
   kerangka `SessionController` (G4.2/G4.4), `TransportScheduler` (G2.2), dan boundary check
   `src/rona/domain` (G4.6).

## Yang tidak dikerjakan di sprint ini

- Integrasi scheduler ke audio callback / pemindahan `tick()` (G2.3-G2.4, G4.3) - sprint
  berikutnya, berurutan setelah kontrak disetujui.
- Migrasi penuh clip pool / `Placement` / Timeline UI v0.3.
- Fitur 3D, Node Editor, Container Node, atau perubahan UI launch path.
- Refactor besar `main_window.cpp`; sprint ini hanya memetakan tanggung jawabnya (G4.1).

## Jadwal harian

### Hari 1 - G1.1 + G1.2 (branch & Qt seragam)

- Verifikasi `main` dan `macos` identik, backup/tag bila perlu, lalu bekukan/hapus branch
  `macos` di remote. Mulai sprint dari `main`.
- Perbarui `scripts/bootstrap-qt.ps1` default ke **6.11.1** (Windows).
- Perbarui `.github/workflows/ci.yml` dari Qt 6.8.3 ke **6.11.1**; pastikan build lokal
  Windows + `rona-tests` lulus dengan Qt 6.11.1.
- Samakan pemilihan Qt di `scripts/test-macos.sh` (`tail -1`, bukan `head -1`) dengan
  `scripts/build-macos.sh` supaya test tidak memakai Qt 6.8.3 saat build memakai 6.11.1.
- Update README bagian build/prasyarat Qt.

**Bukti:** `git rev-list --left-right --count main...macos` = `0 0`; CI Windows memakai
6.11.1; `test-macos.sh` memilih versi Qt yang sama dengan build script.

### Hari 2 - G1.3 + G1.4 + G1.5 (CI app Windows & macOS)

- Job `windows-core` tetap cepat: cache Qt, build `rona-tests`, `ctest` (termasuk
  `framework-boundaries`), trigger PR.
- Tambah job `windows-app`: MSVC, `RONA_WITH_OBS=ON`, build target `rona`, jalankan
  `RONA_SMOKE=1`, unggah log bila gagal.
- Aktifkan job macOS: salin `scripts/ci-macos-workflow.yml` ke
  `.github/workflows/ci-macos.yml` (butuh token dengan scope `workflow` atau commit manual
  oleh owner repo). Verifikasi runner benar-benar Apple Silicon/arm64.
- Pisahkan job macOS cepat (core tests, `--no-obs`) dan job app OBS ON + smoke; cache
  `vendor/`; timeout cukup (bootstrap pertama berat).

**Bukti:** workflow berjalan di PR untuk Windows + macOS; log `RONA_SMOKE=1` tersimpan;
tidak ada job yang diam-diam memakai OBS OFF untuk validasi app.

### Hari 3 - G1.6 + G5.1

- Aktifkan proteksi branch `main` di GitHub: wajib check CI (Windows core, Windows app,
  macOS core, macOS app); catat required checks di dokumen/issue.
- G5.1: daftar lengkap kondisi `engineIdle` vs bangun di `audio_engine.cpp` dan
  `layer_synth_engine.cpp`; dokumentasikan di issue/`docs/performance.md` atau
  `docs/arrangement-mode.md` bagian audio idle.

**Bukti:** G1 selesai (checklist roadmap dicentang); daftar kondisi idle ditinjau.

### Hari 3-4 - G5.2 (quick win regresi)

- Ekstrak predikat murni `shouldSkipAudioBlock(...)` (atau setara) ke target headless
  yang bisa dites tanpa Qt/OBS.
- Unit test semua kondisi: scene kosong, layer synth tracks/`needsRender`, master Audio FX,
  metronome, test tone, ASIO/non-ASIO, node audio producer, clip audio native.
- Pastikan test gagal bila baris fix `needsRender` di-revert (uji regresi nyata).

**Bukti:** `rona-tests` tetap hijau; test baru mencakup regresi `f6dfa05`.

### Hari 4-5 - G4.1 + G2.1 + G3.1 (kontrak desain)

Tulis `docs/arrangement-mode.md` berisi:

- **G4.1:** tabel tanggung jawab `MainWindow::tick()` - transport/beat, antrean &
  quantise, autopilot/ended, error clip, preview selection, error column, beat indicator:
  mana pindah ke `SessionController`, mana tetap UI.
- **G2.1:** kontrak scheduler: jenis event, posisi beat/tick, eksekusi offset sampel,
  pemilik antrean (engine scheduler = eksekutor boundary; controller = niat pengguna),
  transport command lock-free/no-allocation di audio thread, pause/seek/resync, fallback
  wall-clock tanpa audio engine.
- **G3.1:** `clipId` vs `placementId` vs `Layer::id`/`layerId`; pool vs embedded; aturan
  umur/hapus/overlap; format `formatVersion` 3/minReader 3; ticks 1920 PPQ; aturan tempo.
- Konfirmasi seluruh keputusan default roadmap §12; tidak ada pertanyaan terbuka tanpa
  pemilik.

**Bukti:** dokumen disetujui; tidak ada kontradiksi dengan `roadmap-v0.3-timeline.md`;
menjadi acuan G4.2/G2.2/G3.2.

### Hari 6-7 - G3.2 + G4.6

- `ClipIndex`/registry in-memory di `rona-core`: `findClipById`, `findLayerById`,
  `collectClipRefs`, `uniqueClipId`; dipakai internal tanpa mengubah perilaku Session.
- Tambah `Layer::id` stabil secara additive sesuai kontrak G3.1 (jika disetujui) atau
  siapkan field/repair tanpa mengubah skema proyek lama; test roundtrip proyek lama.
- Perluas `cmake/check_framework_boundaries.cmake` ke `src/rona/domain` (dan
  `session_controller`) lalu daftarkan di CTest.

**Bukti:** unit test registry/refcount/roundtrip lulus; CTest boundary baru lulus.

### Hari 8-9 - G4.2/G4.4 (kerangka) + G2.2

- Kerangka `SessionController` headless di `src/rona/domain/session_controller.{h,cpp}`:
  state, command API (`launchColumn`, `triggerCell`, `scheduleAt`, `stopAll`,
  `clearLayer`), `advance(beat)` + event (`Launched`, `Ended`, `Error`, `Queued`).
- Unit test dasar: launch manual/beat/bar, empty column eject, stop/stop-all, antrean ganda.
- `TransportScheduler` murni di `src/syntetika/core/`: antrean perintah, `collectDue`,
  cancel/geser; unit test boundary (tepat di boundary, tengah blok, terlewat, dobel,
  cancel, pause).

**Bukti:** modul baru teruji tanpa Qt/OBS; `rona-tests` + CTest hijau; belum ada
perubahan pada `MainWindow::tick()`.

### Hari 10 - Review, dokumentasi, handoff

- Jalankan `rona-tests` + CTest di Windows dan macOS (via CI/manual Mac).
- Update checklist `docs/roadmap-v0.2-tasks.md`: tandai G1, G5.1-G5.2, G4.6, G3.2,
  G4.2/G4.4 (sesuai hasil aktual), catat sisa.
- Tulis catatan handoff untuk sprint berikutnya: G4.3 (pindah logika `tick()`), lalu
  G2.3-G2.4 (integrasi scheduler), G3.3-G3.4, G6.1-G6.2, G5.3-G5.4.

**Bukti:** status roadmap sinkron dengan kode; daftar blocker/pekerjaan sprint 2 jelas.

## Risiko dan jalur keluar

| Risiko | Mitigasi |
|---|---|
| Token GitHub belum punya scope `workflow` untuk menambah `.github/workflows/ci-macos.yml` | Owner repo menambahkan workflow via UI/commit terpisah; sementara job macOS tetap diuji manual di Mac fisik dan log ditempel ke issue |
| Runner `macos-14` bukan arm64 | Cek arsitektur runner di log CI; gunakan label arm64 yang tersedia atau self-hosted Mac |
| Bootstrap Qt 6.11.1 Windows berat / aqt lambat | Cache `vendor/qt` di CI; dokumentasikan langkah bootstrap; jangan fallback diam-diam ke 6.8.3 |
| Job macOS OBS-ON lama | Pisahkan fast core job dan app smoke job; cache `vendor/`; naikkan timeout; unggah artifact log |
| Desain G2/G3/G4 berubah saat implementasi | Kontrak ditulis dan disetujui sebelum integrasi; perubahan kontrak harus update `arrangement-mode.md` + roadmap |
| `Project/Rona Demo.rona` besar/berubah lokal | Fixture smoke kecil deterministik di repo; jangan pakai file demo 30 MB untuk CI |

## Checklist sprint

```text
[ ] G1.1 macos dibekukan/dihapus; main satu-satunya branch
[ ] G1.2 Qt 6.11.1 Windows + macOS; bootstrap/CI/README sinkron
[ ] G1.3 windows-core: cache Qt + rona-tests + ctest + PR
[ ] G1.4 macos-app OBS ON + RONA_SMOKE=1
[ ] G1.5 windows-app OBS ON + RONA_SMOKE=1
[ ] G1.6 proteksi branch main (required checks)
[ ] G5.1 daftar kondisi audio idle
[ ] G5.2 predikat shouldSkipAudioBlock + unit test regresi f6dfa05
[ ] G4.1 peta tanggung jawab tick()
[ ] G2.1 kontrak scheduler (satu pemilik antrean)
[ ] G3.1 kontrak identitas clip/layer/placement + format v3
[ ] G3.2 ClipIndex/Layer::id lookup + test
[ ] G4.6 boundary check src/rona/domain
[ ] G4.2/G4.4 kerangka SessionController + unit test
[ ] G2.2 TransportScheduler murni + unit test
[ ] Review + update checklist roadmap + handoff sprint 2
```


---

## Status Sprint 1 (26 Des 2026)

- [x] G1.2 bootstrap Qt Windows 6.11.1 + README (lokal); workflow Windows siap di `scripts/ci-windows-workflow.yml`
- [〜] G1.2/G1.3/G1.4/G1.5 push file `.github/workflows/*` **pending owner** — token OAuth lokal tidak punya scope `workflow` (file siap: `scripts/ci-windows-workflow.yml`, `scripts/ci-macos-workflow.yml`)
- [x] G1.3 windows-core: target rona-tests + ctest (sudah ada; Qt diperbarui di workflow siap)
- [x] G1.5 windows-app OBS-ON + smoke disiapkan di `scripts/ci-windows-workflow.yml` (verifikasi runner menyusul)
- [x] G5.1 daftar kondisi idle (`docs/arrangement-mode.md` §5)
- [x] G5.2 `shouldSkipAudioBlock` + test regresi `f6dfa05`
- [x] G4.1 peta tanggung jawab `tick()` (`docs/arrangement-mode.md` §4)
- [x] G2.1 kontrak scheduler (`docs/arrangement-mode.md` §3)
- [x] G3.1 kontrak identitas + format v3 (`docs/arrangement-mode.md` §2)
- [x] G3.2 `ClipIndex` + `ensureLayerIds` + test
- [x] G4.6 boundary check `src/rona/domain`
- [x] G4.2/G4.4 kerangka `SessionController` + unit test
- [x] G2.2 `TransportScheduler` murni + unit test
- [〜] G4.3 bridge launch/trigger/queue ke `SessionController` sudah aktif; sisa autopilot/ended + G2.3-G2.4 scheduler audio sample-accurate (sprint 2)
- [x] G5.3 temuan idle beat: `transportBeat_` tetap maju di fast-path idle (kecuali pause); launch ber-quantise dari idle sudah terverifikasi
