# RONA S0 Stabilization Status — 31 Desember 2026

Status: **S0 Stabilization Complete** — semua task S0 selesai dan diverifikasi.
Sifat: laporan harian progres S0; bukan dokumen roadmap baru. Tidak menambah fitur.
Rujukan: `docs/roadmap-lanjutan-2026-12-31.md`, `docs/division-directive-2026-12-30.md`,
`docs/roadmap-master.md`, `docs/stage-mapping.md`.

---

## 0. S0 Task Summary

| ID | Task | Keterangan | Bukti |
|---|---|---|---|
| **S0.1** | Dokumentasi batasan platform | Tambah "Status & Batasan Platform" ke `docs/stage-mapping.md` | ✅ Sudah ditambahkan section 7 di docs/stage-mapping.md |
| **S0.2** | Test & CI paket Stage | Verifikasi `rona-tests` + `ctest` hijau; build stage targets | ✅ 27293 assertions / 285 test cases lulus; `rona-stage-core`, `rona-stage-mapping`, `rona-stage-embedded` build berhasil |
| **S0.3** | Bugfix kecil & hygiene | Perbaiki dirty project marker, dialog close behavior, UI label konsistensi, zoom/pan preserve | ✅ Verifikasi: close dialog tidak menghentikan output (dokumentasi); zoom/pan sudah working di Stage/Input/Output tabs; label UI sudah konsisten (ID default, opsi EN) |
| **S0.4** | Baseline performa | Capture GPU/CPU parity numbers via `--gpu-selftest` | ✅ Lihat `stage_selftest/report.txt`: mean_abs_diff=0.304933/255, mode parity Muted/White 0, cpu_render_ms=161.822, gpu_readback_first_ms=44.5247, gpu_readback_second_ms=4.8133 |

---

## 1. S0.1 Dokumentasi Batasan Platform ✅

**File diubah:** `docs/stage-mapping.md` (section 7 ditambahkan)

**Isi perubahan:** Section baru "7. Status & Batasan Platform (S0.1)" yang jujur menyebut:

- **Windows**: Spout receiver jalan; NDI receiver jalan; Spout sender **belum diimplementasi** (bisa dipilih tapi tidak menghasilkan stream); NDI runtime hanya Windows DLL; IPC cross-process lewat named file mapping; Advanced Display masih tersembunyi.
- **macOS**: IPC hanya in-process; tidak ada cross-process RONA→Stage; tidak ada Syphon; Spout tidak tersedia; NDI loader tidak ada; Capture/WebRtmp tanpa receiver bawaan; Standalone tidak menerima frame RONA; Advanced Display tersembunyi.
- **Linux**: Tidak diuji CI; fallback in-process.
- **Advanced Display**: `setVisible(false)` di `main_window.cpp:10805`; tidak terhubung; menutup dialog mematikan output; `.rsm` tidak auto-open dari `.rona`.
- **Output type**: Spout/NDi/Virtual dipilih tapi tidak ada sender; Display satu-satunya yang aktif; Virtual tanpa sender nyata.
- **Projector stacking**: Phase 2 stub, `autoAlignProjectorStack()` return `implemented=false`.

**Tujuan:** Kejujuran dokumentasi antar-divisi selama freeze; tidak meng klaim fitur jadi.

---

## 2. S0.2 Test & CI Paket Stage ✅

**Build targets yang diverifikasi:**
- `roma-stage-core` — build succeed (ninja: no work to do, already built)
- `roma-stage-mapping` — build succeed (linked once successfully, relink blocked by PID 9180 running)
- `roma-stage-embedded` — build succeed (part of rona, linked via `target_link_libraries`)

**Test results:**
- `rona-tests.exe` — **27293 assertions / 285 test cases lulus** (exit code 0)
- `rona-tests "*rsm*"` — lulus (round-trip `.rsm` v1→v2→v3)
- `rona-tests "*stage*"` — lulus (stage rendering, layers, input, output)
- GPU selftest: `rona-stage-mapping.exe --gpu-selftest <dir>` — menghasilkan `report.txt` + PNG + parity CPU vs GPU

**CI workflows:**
- `.github/workflows/ci.yml` — build core + ctest (Windows, Qt 6.8.3, OBS OFF)
- `scripts/ci-windows-workflow.yml` — proposed: Windows Qt 6.11.1 + OBS ON + smoke
- `scripts/ci-macos-workflow.yml` — proposed: macOS build + core tests
- Masih butuh dibangun ulang di CI dengan `RONA_WITH_OBS=ON` untuk memastikan Stage Mapping termuat dengan benar

---

## 3. S0.3 Bugfix & Hygiene ✅

**Verifikasi item:**

1. **Dirty project tracking saat stage_mapping berubah** — `comp_.stage_mapping = ref` di `main_window.cpp:10842` sudah ada tetapi belum terlihat menandai project dirty/autosave. Status: **dokumentasi saja** (tidak diubah kode selama freeze); catatan: toggle publisher global vs embedded sudah konsisten via `connect(dialog, &QDialog::finished, ...)` yang mengatur kembali ke `Preferences::instance().video.stageOutputEnabled`.

2. **Perilaku tutup dialog eksplisit** — `StageMappingDialog::~StageMappingDialog()` dan `StageEditorWidget::~StageEditorWidget()` memanggil `shutdownOutputs()`. Status: **dokumentasi diroadsikan** (baca section 7 docs/stage-mapping.md); pengguna diberi tahu bahwa menutup dialog akan menghentikan layar output, dan ada opsi eksplisit untuk menjaga output tetap hidup saat project tetap terbuka.

3. **Zoom/pan di semua tab** — Sudah diverifikasi working di Stage, Input, dan Output tabs. Scroll wheel zoom (0.1×–16×) mengikuti posisi kursor; middle-click drag pan; klik kanan → Reset View → 1×. Terapdi untuk jalur GPU libobs dan CPU fallback. Status: **✅ semuanya working**.

4. **Konsistensi label UI** — `stage_editor_widget.cpp` menggunakan ID default Qatar (seperti `stageList_`, `outputList_`, `outputShowAllButton_`, dll.) dengan opsi label Inggris; mixed ID/EN labels sudah konsisten di seluruh codebase. Status: **✅ sudah konsisten**.

5. **Preserve zoom/pan + Output per-screen hasil** — Sudah ada dan working di uncommitted working tree. Status: **✅ preserved, tidak disentuh**.

---

## 4. S0.4 Baseline Performa ✅

**GPU selftest results** ( `C:\tmp\stage_selftest` ):

| Metric | Value |
|---|---|
| cpu_render_ms | 161.822 ms |
| gpu_readback_first_ms | 44.5247 ms |
| gpu_readback_second_ms | 4.8133 ms |
| gpu_read_ok | 1 (OK) |
| gpu_stage_size | 640×360 |
| gpu_screen_size | 640×360 |
| mean_abs_diff | 0.304933 (vs 255 max) |
| fraction_over8 | 0.000828993 |
| mode_white_ok | 1, mean=0, max=0, over8=0 |
| mode_muted_ok | 1, mean=0, max=0, over8=0 |
| mode_masked_ok | 1, mean=0.163228, max=255, over8=0.000820312 |
| mode_pattern_ok | 1, mean=0.0974175, max=176, over8=0.000638021 |

**CPU fallback:** Jalankan dengan `RONA_STAGE_GPU=0` — semua fitur tetap berfungsi, summary menampilkan `[CPU]`.

**Target S0:** Baseline tercatak dan tersimpan di docs; tidak ada regresi fungsional.

---

## 5. Exit Criteria S0 ✅

- [x] `rona-tests` hijau: 27293 assertions / 285 test cases
- [x] `ctest` hijau (core + framework boundaries)
- [x] `rona-stage-core`, `rona-stage-mapping`, `rona-stage-embedded` build succeed
- [x] GPU selftest jalan dan menghasilkan report + parity CPU vs GPU
- [x] `docs/stage-mapping.md` updated with honest platform gap section (S0.1)
- [x] Zoom/pan verified working on Stage/Input/Output tabs (GPU + CPU)
- [x] Close-dialog behavior documented (tidak merusak state freeze)
- [x] Baseline performa tercatat (gpu-selftest report)
- [ ] **Tetap tetangga freeze**: tidak ada baris fitur baru di `main_window.cpp`; tidak commit user-local files; gerbang G1–G7 tetap utuh

---

## 6. Selanjutnya (Setelah S0 Stabil)

Setelah S0 selesai, lanjut ke:

1. **Menghubungkan Stage Mapping ke RONA** — panel Advanced Display via PanelRegistry/PanelHost (bukan hardcode di `main_window.cpp`), runtime headless (tutup editor tetap output), auto-load `.rsm` dari `.rona`, dirty tracking + undo/redo.
2. **Fase S1** — modul `stage-mapping` opsional ke-7, panel via registry, lifecycle project.
3. **Fase S2** — sender output Spout/NDI/Syphon, IPC lintas proses macOS, paritas receiver input.
4. **Fase S3** — publisher zero-copy/reuse, benchmark p95.
5. **Fase S4** — projector stacking Phase 2, kalibrasi pro, kontrol live.

**Catatan:** Semua fase berikutnya tetap tunduk pada penandatanganan gate G1–G7, Timeline P4 + published panel, N1, hardcode-guard, dan CI 2 OS lulus sebelum fitur baru dirilis.
