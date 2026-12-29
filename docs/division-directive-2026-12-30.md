# PERINTAH KERJA BERSAMA — DIVISI MAC & DIVISI WINDOWS RONA

**Tanggal:** 30 Desember 2026
**Dari:** Owner RONA (dirumuskan R&D)
**Untuk:** Divisi Mac (`3day` / branch `macos`) dan Divisi Windows (`syntetika` / branch `main`)
**Sifat:** WAJIB dibaca sebelum melakukan perubahan apa pun; berlaku sampai gate ditutup dan
v0.3.0 disetujui bersama.

> **Baseline saat perintah ini dikeluarkan (30 Des 2026, 00:15 WIB):**
> `origin/main` = `origin/macos` = `499661c` (30 Des 2026 00:29 WIB; termasuk
> `c752c66` Timeline P1 provider lane dan `499661c` reorder tab panel) · `v0.2.10` = rilis final lini v0.2 (beku) · suite
> **16.785 assertions / 229 test cases**, `ctest` 2/2, `ci-local-macos.sh` 8/8, release
> smoke Windows lulus · `main_window.cpp` **28.084 baris** · belum ada `PanelRegistry`,
> `ModuleSpec`, node `notes`, `data.panel`, hardcode-guard, atau dokumen arsitektur
> Node-First/Zero-Hardcode di repo. Dokumen arsitektur/roadmap awal sudah ditambahkan:
> `docs/roadmap-master.md`, `docs/architecture/module-system.md`,
> `docs/architecture/v1-basic-template.md`, `docs/architecture/addon-platform.md`.

---

## 0. Ringkasan perintah (baca ini dulu)

1. **STOP menambah fitur baru dan STOP rilis versi baru.** `v0.2.10` dibekukan sebagai
   rilis final lini v0.2. Tidak ada bump versi, tag, maupun GitHub Release baru sampai
   Timeline lulus acceptance bersama **dan** pekerjaan yang belum on track di bawah selesai
   (kecuali owner memerintahkan lain secara tertulis).
2. **Fokus 100% menutup yang belum on track, dengan urutan:**
   **A. Gate v0.2 (G1–G7)** → **B. Timeline P4 + migrasi ke published panel** →
   **C. Node-First / Zero-Hardcode slice minimal (N1)** → **D. Kebersihan rilis & dokumen**.
3. **Setiap perubahan:** paket kecil (1 paket = 1 commit/PR), ada test, dokumentasi
   diperbarui, diverifikasi di macOS **dan** Windows bila menyentuh lintas platform.
   Sertakan angka bukti (assertion/test, hasil ctest, smoke) di laporan.
4. **Aturan koordinasi:** sebelum mulai kerja `git fetch origin` lalu rebase/merge ke
   `origin/main`. `main` = satu-satunya branch kanonik; `macos` hanya mirror (jangan
   membuat commit unik di `macos`; owner akan membekukan/menghapusnya).
5. **Dilarang:** menambah baris fitur/hardcode baru di `src/rona/ui/main_window.cpp`,
   menambah dock/menu fitur baru hardcoded di shell, mengubah aset rilis yang sudah
   dipublikasikan, mengklaim gate selesai tanpa bukti test/commit, meng-commit file
   user-local (`AGENTS.md`, `DESIGN.md`, `Project/`, `media/audio/`).

---

## A. GATE v0.2 (G1–G7) — PRIORITAS P0, PIC: KEDUA DIVISI

Rujukan: `docs/roadmap-v0.2-tasks.md`, `docs/arrangement-mode.md`,
`docs/windows-parity-v0.2.1.md`. **Bukti harus dicentang di dokumen roadmap** (centang +
commit/test yang membuktikan). Jangan menganggap gate selesai hanya karena kode ada.

| Item | Kondisi 30 Des | Perintah | PIC | Bukti yang diminta |
|---|---|---|---|---|
| **G1.2/G1.4/G1.5 CI 2 OS** | `.github/workflows/ci.yml` masih workflow lama: Windows core, Qt 6.8.3, OBS OFF. Workflow siap di `scripts/ci-windows-workflow.yml` & `scripts/ci-macos-workflow.yml` | **Owner**: push kedua workflow via GitHub UI / token ber-scope `workflow` **paling lambat 1×24 jam** (blokir token tidak boleh menunda gate). **Tim Windows**: pastikan job `windows-app` (Qt 6.11.1, OBS ON, `RONA_SMOKE=1`) hijau. **Tim Mac**: pastikan job `macos-app` hijau. | Owner + Win + Mac | Link run GitHub Actions hijau untuk push/PR; `ci.yml` memuat 2 OS, Qt 6.11.1, OBS ON |
| **G1.3/G1.6** | Trigger PR ada; proteksi branch belum | Aktifkan required check `main` di GitHub (owner) | Owner | Screenshot/setting branch protection |
| **G7.3 smoke playback di CI** | `scripts/smoke-playback.sh` ada; belum di CI | Pasang di job `macos-app` & `windows-app` (fixture `tests/fixtures/smoke-playback.rona`) | Win + Mac | Run CI hijau dengan langkah smoke playback |
| **G4.5 `main_window.cpp`** | **28.084 baris** (naik dari 23.661 pada 28 Des; baseline gate 21.215). Tidak ada ekstraksi berarti | **Bekukan pertumbuhan.** Pindahkan minimal **1.000 baris** dari `main_window.cpp` ke modul/service/domain (mulai dari kode Timeline/panel builder yang bukan UI shell). Tambah cek budget di CI: **jumlah baris tidak boleh naik** di PR. Target akhir G4.5: ≤ baseline − 1.000 (≤ 20.215) — laporkan progres per minggu. | Mac + Win | Commit ekstraksi + angka baris sebelum/sesudah + cek budget aktif |
| **G2.5/G2.6** | Integrasi scheduler ada; presisi video & harness jitter belum ada bukti | Dokumentasikan presisi video (≤1 frame) + verifikasi log; harness `boundary_error_ms` skenario buffer 512 & 64, target ≤1 blok (10,67 ms @512), 0 xrun | Win (engine) + Mac (verifikasi) | Skrip/harness + log hasil + catatan di docs |
| **G5.3/G5.4** | Predikat idle ada; skenario runtime & audit `transportPaused_` belum lengkap | Skenario idle→clip audio→bunyi, idle→MIDI clip→bunyi, stop→idle→start, pause/resume; audit fallback wall-clock + log | Win | Test/smoke yang bisa dijalankan ulang + hasil |
| **G6.3/G6.4** | Compositor post-FX ada; keputusan `LayerGroup::effects` belum | Putuskan: implementasi render group ATAU sembunyikan dari UI + dokumentasikan `passthrough`. Sertakan benchmark effect scope vs baseline | Win + Mac | Keputusan tertulis di `docs/roadmap-v0.2-tasks.md` + benchmark |
| **3D P0 (audit)** | Belum ada bukti: sRGB eksak + linear `baseColorFactor`, shadow bounds dari glTF/pose, cache upload tekstur per-frame, GPU skinning/readback | Selesaikan 4 item audit di engine3d (D3D11 Windows & Metal macOS) + test regresi. Bila ada yang ditunda: keputusan owner tertulis, bukan didiamkan. | Win (D3D11) + Mac (Metal) | Commit + test (golden/regression) + catatan audit ditutup |

**Aturan gate:** satu item hanya boleh dicentang bila ada bukti di repo/CI. Item yang
blocked harus dilaporkan ke owner di hari yang sama, bukan didiamkan.

---

## B. TIMELINE — SELESAIKAN P4 & MIGRASI KE PUBLISHED PANEL — PRIORITAS P0

Rujukan wajib: `docs/timeline-workflow-research.md` (§10 keputusan), `docs/timeline-collab-guide.md`,
`docs/timeline-handoff.md`, `docs/roadmap-v0.3-timeline.md`, `docs/UI-SPEC.md`.

1. **Selesaikan P4 (acceptance v0.3.0):**
   - User guide Timeline di `docs/user-guide.md` (semua gestur & shortcut yang sudah ada).
   - Benchmark performa: seek/scrub, switch page terkuantisi, play multi-layer, stress
     looped playback; catat p95 & budget (rujuk benchmark UI yang sudah ada).
   - Acceptance checklist v0.3.0 + laporan ke owner. **Belum ada bump versi/tag/rilis**
     sampai owner menyetujui.
2. **Selesaikan gap di `timeline-collab-guide.md` §6:**
   - Provider lane yang tersisa / edge case; P2 sisa kecil (bila masih ada).
   - Semua aksi Timeline (UI, Node Editor, MCP) lewat `TimelineCommandRegistry`;
     ClipGraph = source of truth edit clip.
   - Timeline **tidak boleh** mengenal tipe node/clip (`ClipRuntimePlan` +
     `ClipLaneRegistry`); tidak ada `if (type == ...)` baru di Timeline/MainWindow.
3. **Migrasi arsitektur wajib setelah acceptance (sebelum v0.3.0 dirilis):**
   - Timeline **wajib menjadi published panel**: Container + `data.panel` → PanelRegistry
     → PanelHost (dock dinamis `panel.timeline` / `timeline.arrange`) → muncul di
     **View → Panels**. **Bukan** `makePanelDock("Timeline", ...)` di `main_window.cpp`.
   - Hapus dock/menu Timeline hardcoded dari `main_window.cpp` setelah migrasi; sisakan
     feature flag (`Preferences > Features → Enable Timeline Editor`,
     `RONA_TIMELINE_UI=0`).
   - Sampai migrasi selesai: jangan menambah dock/menu/fitur hardcoded baru di
     `main_window.cpp`.
4. **Aturan kerja Tim Mac ↔ Windows:** ikuti pembagian paket di
   `docs/timeline-collab-guide.md` §5; perubahan kontrak (`TransportContext`,
   `ClipRuntimePlan`, `ClipLane`, `TimelinePage`, schema project) wajib kecil, additive,
   ada test, dan dicatat di `docs/timeline-handoff.md`. Sinkron `main` & `macos` setelah
   push (owner akan membekukan `macos`).

---

## C. NODE-FIRST / ZERO-HARDCODE — SLICE MINIMAL N1 — PRIORITAS P0

Rujukan: `docs/architecture/node-first.md` dan `docs/architecture/zero-hardcode.md`
(**buat kedua dokumen ini lebih dulu** — saat ini belum ada di repo; ringkas dari
keputusan owner: kernel generik vs modul; semua fitur = modul + command + panel + view +
test + docs; panel = Container yang dipublish; aplikasi = template; `main_window` hanya
kernel).

**Slice vertikal wajib (satu modul contoh, jangan lebih):**
1. `NodeCategory::Module` + node **`notes`** (`data.text`, 0 port AV) + command minimal
   `notes.get` / `notes.set` lewat Command Registry minimal.
2. **Workspace graph** proyek: file additive `panels/workspace.json` di `.rona`
   (`{version:1, graph:{...}}`); proyek lama tanpa file → workspace kosong; simpan/muat
   round-trip; tidak di-compile sebagai graph AV.
3. **Container `data.panel`**: `{id, view, title, sourceNode}` + aksi
   **Publish as Panel… / Unpublish / Edit Panel Settings…** di Node Editor; validasi
   (view tak dikenal, source hilang, id ganda → badge `!`); duplikat container membuang
   `data.panel`; hapus container menghapus panel; undo/redo mengikuti snapshot graph.
4. **PanelRegistry + PanelHost**: `QDockWidget` dinamis `objectName = panel.<id>`; menu
   **View → Panels** dibangun dinamis dari registry (tidak hardcoded); `saveLayout` /
   `restoreLayout` tetap bekerja (buat semua dock sebelum restore, default hidden);
   panel pertama: **Note** (`view: panel.note`, isi `QPlainTextEdit` terikat ke node
   `notes` via command). Edit teks → `notes.set` → ikut dirty/autosave/undo graph.
5. **`hardcode-guard` CI** (skrip di `cmake/` atau `scripts/` + CTest): gagal bila
   - ada `new QDockWidget` / `makePanelDock` dengan judul fitur baru di `main_window.cpp`
     di luar PanelHost, atau `menuBar()->addMenu` fitur baru;
   - `main_window.cpp` bertambah baris (budget hanya boleh turun);
   - string nama panel/command fitur baru hardcoded di shell tanpa registry.
   Laporkan ukuran `main_window.cpp` di setiap PR.
6. **Larangan:** jangan mengubah perilaku live/Timeline saat menambah slice ini; semua
   test & smoke tetap hijau; jangan memindahkan Timeline ke registry sekaligus — Timeline
   dimigrasi di paket B setelah acceptance, memakai PanelRegistry yang sama.

**Bukti selesai:** node `notes` → Container (publish `panel.note`) → **View → Panels →
Note** → dock Note terbuka di macOS & Windows; edit teks tersimpan di `.rona` dan
bertahan setelah buka ulang; `hardcode-guard` aktif di CI; `main_window.cpp` turun.

---

## D. KEBERSIHAN RILIS, VERSI & DOKUMEN — PRIORITAS P1

**PIC: Owner (rilis/website) + kedua divisi (kode/dokumen).**

1. **Rilis beku:** `v0.2.10` final lini v0.2. Tidak ada tag/rilis/upload aset baru sampai
   approval v0.3.0. Aset yang sudah terbit **tidak boleh** diganti.
2. **Satu sumber versi:** CMake = sumber; turunkan ke `Info.plist`, `rona.rc`,
   `RONA_VERSION`, `createdBy`, MCP, default script. **Hapus sisa `0.1.0`** di
   `src/extensions/source/source_catalog.cpp` dan `tools/rona_mcp_server.py` (dan cek
   semua string versi lain). Tambah cek CI: gagal bila versi tag ≠ CMake ≠ plist ≠ rc.
3. **Aturan rilis berikutnya (v0.3.0):** tag annotated `v0.3.0` dibuat **setelah**
   commit rilis; **tag = commit = build kedua OS dari commit yang sama**; aset Windows
   wajib ada untuk setiap rilis publik (v0.2.9–v0.2.10 sudah `setup.exe`; pertahankan);
   nomor rilis tidak boleh melompat (v0.2.7 dilewati — catat di changelog, jangan
   diulang); rilis tetap pre-release; checksum SHA-256 untuk tiap aset.
4. **Perbaiki dokumen yang stale:**
   - `README.md` bagian "Rencana pengembangan" masih menulis "v0.2.0 (sekarang)" dan
     "v0.3.0 (ditunda…)" → perbarui: v0.2.10 final lini v0.2; v0.3.0 Timeline.
   - `docs/roadmap-v0.2-tasks.md`: centang/status gate sesuai bukti nyata (jangan
     biarkan status lama).
   - `docs/user-guide.md`: pastikan fitur baru 29–30 Des (Timeline, Layer Control display,
     toggle Timeline, Inno Setup/updater Windows) terdokumentasi.
5. **Website & rilis:** website masih menampilkan `0.2.0`/`softwareVersion 0.1.0` →
   owner/website update ke `0.2.10` (cache `rona_releases` + fallback statis + JSON-LD).
6. **Laporan harian:** setiap divisi melaporkan di commit message/issue: item gate yang
   disentuh, angka test, blocker. Owner membaca laporan sebelum menyetujui langkah
   berikutnya.

---

## E. ATURAN KERJA WAJIB KEDUA DIVISI

1. **Urutan mulai kerja:** `git fetch origin` → `git rebase origin/main` (atau merge) →
   buat perubahan kecil → jalankan gate lokal → commit → push ke `main` (lalu
   `git push origin main:macos` agar mirror sama) → perbarui dokumen status.
2. **Gate lokal minimum sebelum push:**
   - `rona-tests` hijau (baseline **16.785 assertions / 229 test cases**; tambah test
     untuk setiap fitur/bugfix);
   - `ctest --output-on-failure` hijau (termasuk `framework-boundaries`);
   - perubahan lintas platform: `scripts/ci-local-macos.sh` 8/8 (Mac) dan release smoke /
     `scripts/smoke-release.ps1` (Windows);
   - benchmark bila menyentuh render/Timeline/UI (sertakan p95, budget).
3. **Definisi selesai tiap perubahan:** kode + test + docs + kedua OS (atau alasan
   tertulis) + tidak ada hardcode baru di shell + tidak mengubah aset rilis.
4. **Dilarang:** push paksa ke `main`; mengubah riwayat yang sudah di-push tanpa
   koordinasi; meng-commit `AGENTS.md`, `DESIGN.md`, `Project/`, `media/audio/`;
   mengaktifkan fitur eksperimen baru tanpa persetujuan owner.
5. **Konsekuensi:** commit/PR fitur non-gate atau yang menambah hardcode di
   `main_window.cpp` **ditolak/dikembalikan**; rilis **tidak disetujui** sampai gate
   selesai.
6. **Eskalasi blocker** (mis. token scope GitHub) ke owner di hari yang sama; jangan
   menunggu.

---

## F. TARGET 5 HARI KERJA (30 Des 2026 – 3 Jan 2027)

| Hari | Tim Mac | Tim Windows | Output harian |
|---|---|---|---|
| **H1 (30 Des)** | Sync `499661c`; buat `docs/architecture/node-first.md` + `zero-hardcode.md`; audit & centang status gate | Sync; hapus sisa `0.1.0` + single-source version; siapkan/verifikasi workflow CI 2 OS; update README/roadmap stale | Dokumen arsitektur ada; versi bersih; daftar gate tercentang dengan bukti |
| **H2 (31 Des)** | G4.5: ekstraksi ≥500 baris dari `main_window.cpp`; mulai `hardcode-guard` | G4.5: ekstraksi ≥500 baris; G2.5/G2.6/G5.3/G5.4/G6.3; 3D P0 D3D11 | `main_window.cpp` mulai turun; item gate bertambah bukti |
| **H3 (1 Jan)** | Node-First: `NodeCategory::Module` + node `notes` + Command minimal + workspace graph | G4.5 lanjutan; 3D P0; G7.3 smoke di CI; review kontrak | Slice N1 berjalan di test; CI 2 OS aktif |
| **H4 (2 Jan)** | Container `data.panel` + Publish/Unpublish + validasi + duplikat aman | `PanelRegistry` + `PanelHost` + View→Panels dinamis (`panel.note`) | Note panel tampil di View → Panels (macOS + Windows) |
| **H5 (3 Jan)** | Timeline P4 (user guide + benchmark + acceptance) ; migrasi Timeline ke published panel dimulai | Verifikasi 2 OS, `hardcode-guard` di CI, laporan akhir; migrasi Timeline lanjut | Semua gate punya bukti; Note panel lulus; rencana/eksekusi migrasi Timeline; laporan ke owner |

> Target dapat disesuaikan jika ada blocker; **blocker wajib dilaporkan di hari yang sama**,
> bukan menjadi alasan diam. Bila salah satu tim selesai lebih cepat, ambil item gate yang
> belum selesai — jangan menambah fitur baru.

---

## G. DEFINISI SELESAI (gerbang menuju rilis v0.3.0)

- [ ] Semua gate `[W]` G1–G7 tercentang dengan bukti (test/commit/CI) di
      `docs/roadmap-v0.2-tasks.md`; CI 2 OS (OBS ON, Qt 6.11.1) + smoke playback hijau.
- [ ] 3D P0 selesai atau ada keputusan defer tertulis dari owner.
- [ ] `hardcode-guard` aktif di CI; `main_window.cpp` turun ≥1.000 baris dari puncak
      28.084 dan tidak pernah naik lagi.
- [ ] Node-First slice: `notes` → Container publish → **View → Panels → Note** berfungsi
      di macOS & Windows, teks tersimpan di `.rona`, undo/redo, layout restore aman.
- [ ] Timeline P4 lulus (user guide, benchmark, acceptance) **dan** Timeline menjadi
      published panel melalui PanelRegistry (bukan dock hardcoded di `main_window.cpp`).
- [ ] Tidak ada sisa string versi `0.1.0`; README/roadmap/user-guide/website sinkron
      dengan v0.2.10; aturan rilis (tag=commit=aset 2 OS, annotated, pre-release,
      checksum, tanpa nomor melompat) terdokumentasi di `docs/release-checklist.md`.
- [ ] Laporan akhir kedua divisi + persetujuan owner → **baru** rilis `v0.3.0` disiapkan
      (tag annotated, build 2 OS dari commit yang sama, aset immutable).

**Rujukan:** `docs/roadmap-v0.2-tasks.md`, `docs/roadmap-v0.3-timeline.md`,
`docs/timeline-workflow-research.md`, `docs/timeline-collab-guide.md`,
`docs/timeline-handoff.md`, `docs/UI-SPEC.md`, `docs/arrangement-mode.md`,
`docs/user-guide.md`, `docs/windows-parity-v0.2.1.md`.

*Perintah ini menggantikan kebiasaan "kerja fitur baru dulu" sampai gerbang di §G lulus.*
