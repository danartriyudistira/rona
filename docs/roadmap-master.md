# RONA — Roadmap Rilis Induk (v0.2.12 → v1.0.0)

Status: **arah resmi** — 30 Desember 2026
Pemilik: Owner RONA · Dirumuskan: R&D RONA
Rujukan: `docs/division-directive-2026-12-30.md`, `docs/roadmap-v0.2-tasks.md`,
`docs/roadmap-v0.3-timeline.md`, `docs/timeline-collab-guide.md`,
`docs/architecture/module-system.md`, `docs/architecture/v1-basic-template.md`,
`docs/architecture/addon-platform.md`, `docs/UI-SPEC.md`.

---

## 0. Ringkasan arah

1. **v1.0.0 = rilis resmi RONA.** Semua rilis 0.x sebelumnya (termasuk v0.3.0, v0.4.0,
   v0.5.0, dan RC) tetap **pre-release**.
2. **Goal "RONA Basic VJ" = v0.3.0** — *sebelum* fitur add-on. Instalasi baru
   menampilkan aplikasi VJ dasar (visual, audio, video, effect); fitur lanjutan
   **terpasang tetapi non-aktif**.
3. **Enam modul bawaan non-aktif di template `basic`:** `midi`, `timeline`,
   `node-editor`, `engine3d`, `fx-advanced`, `control`. Aktif/non-aktif **tanpa restart**
   (kecuali modul/engine khusus yang mendeklarasikan `restartReason`).
4. **Add-on = repo terpisah** (tidak terpasang saat instal RONA), di-install dari dalam
   RONA lewat Add-on Manager: jenis `content`, `service` (sidecar), `native`. Dimulai
   **v0.4.0**.
5. **v1.0.0** dirilis setelah Basic VJ + add-on platform terbukti, installer
   signed/notarized, auto-update stabil, format project & API add-on 1.0, dan gerbang
   mutu terpenuhi.

```text
v0.2.12 (patch lini v0.2, sekarang)  →  v0.3.0 Basic VJ  →  v0.4.0 Add-on Platform
        →  v0.5.0 Ekosistem & RC  →  v1.0.0 Rilis Resmi  →  v1.x
        (semua 0.x & RC = pre-release; v1.0.0 = stable)
```

---

## 1. Prinsip rilis

- **Gate sebelum fitur.** Pekerjaan yang belum on track (`docs/roadmap-v0.2-tasks.md`
  gate G1–G7, 3D P0, hardcode-guard, Timeline P4, N1) diselesaikan lebih dulu sesuai
  `docs/division-directive-2026-12-30.md`. v1.0 adalah destinasi, bukan alasan menunda gate.
- **Satu rilis = satu tag annotated = satu commit = build kedua OS dari commit itu.**
  Aset yang sudah terbit tidak boleh diganti; perbaikan = rilis baru. Nomor rilis tidak
  melompat. Semua 0.x ditandai **Pre-release** di GitHub.
- **Rilis bertahap untuk milestone besar:** `vX.Y.0-alpha.N` → `-beta.N` → `-rc.N` →
  `vX.Y.0` (semua pre-release sampai v1.0.0).
- **Versi beku selama pengembangan milestone.** v0.2.12 adalah patch rilis lini v0.2 di
  atas final v0.2.10; setelah v0.2.12 beku, tidak ada bump versi/tag/rilis sampai v0.3.0
  disetujui bersama. Versi satu sumber: CMake → generate
  `Info.plist`, `rona.rc`, `RONA_VERSION`, `createdBy`, MCP, default script.
- **Zero-Hardcode / Node-First.** Kernel generik; fitur = modul + kontribusi registry
  (nodes, effects, views, panels, commands, settings); panel = Container `data.panel`
  yang dipublish lewat PanelRegistry/PanelHost; aplikasi default = App Template.
  `main_window.cpp` hanya kernel; `hardcode-guard` di CI (budget baris tidak boleh naik).
- **Konten = Definition of Done.** Fitur yang terlihat wajib punya halaman Help/Guide dan
  tutorial di RONA Learn. Fitur di balik flag tidak didokumentasikan sebagai fitur jadi.
- **Lisensi:** RONA core GPL-3.0; SDK/add-on SDK permisif (MIT/Apache-2.0) + RONA Module
  Exception; add-on berlisensi sendiri; tidak membundel plugin proprietary.
- **Privasi:** tanpa telemetry; katalog add-on hanya diambil saat Add-on Manager dibuka;
  tidak ada auto-install.

---

## 2. Peta rilis

| Rilis | Status | Tema | Isi pokok | Exit criteria |
|---|---|---|---|---|
| **v0.2.10** | Sudah terbit (pre-release) | Final lini v0.2 | Node-based alpha, 3D, updater, installer Windows | Arsip; tidak ada perubahan aset |
| **v0.2.11** | Rilis patch lini v0.2 (pre-release) | Patch di atas v0.2.10 | Add-on ZIP lokal + Source Grid, default UI, Generative Geometry 3D | Beku setelah aset 2 OS diunggah |
| **v0.3.0** | Berikutnya — pre-release (`alpha.N`/`beta.N`/`rc.N`) | **RONA Basic VJ** | Module System + App Template `basic`/`studio`; 6 modul bawaan non-aktif; onboarding Opsi A; `Preferences → Modules` hot-toggle; efek/opsi lanjutan tersembunyi di `basic`; project `requires`; Timeline P4 + published panel N1; gate G1–G7; 3D P0; hardcode-guard; versi/rilis bersih | Fresh-install `basic` bersih; 6 modul aktif/non-aktif **tanpa restart** (kecuali `restartReason`); project round-trip aman; CI 2 OS + gate hijau; rilis 2 OS |
| **v0.4.0** | Pre-release | **Add-on Platform 1.0** | Add-on SDK (`rona-addon.json`, `apiVersion`, `content`/`service`/`native`); Add-on Manager (katalog, install/update/uninstall/rollback, SHA-256 + tanda tangan, install file); repo `rona-addons-index`; sidecar host; add-on pertama: `rona-addon-threejs`, VST pack, content pack; docs penulis add-on | Install Three.js add-on dari dalam RONA di Windows & macOS; add-on gagal/versi salah ditolak; uninstall bersih; tidak ada kode add-on di installer inti |
| **v0.5.0** | Pre-release (boleh `beta.N`/`rc.N`) | **Ekosistem & RC** | Katalog komunitas + kurasi; signing/attestation; API/ABI stabil + deprecation policy; audit performa & keamanan; uji upgrade project v0.2–v0.4; dokumentasi & RONA Learn; `v1.0.0-beta.N`/`-rc.N` | Semua gerbang v1.0 (§5) terpenuhi; tidak ada blocker ABI/format |
| **v1.0.0** | **Rilis resmi (stable)** | **RONA — Basic VJ** | Basic VJ default; 6 modul bawaan opsional; Add-on Manager + curated add-ons; installer signed/notarized Windows & macOS; auto-update channel `stable`; format `.rona` & API add-on 1.0; docs & kurikulum | Checklist §5 lulus; rilis pertama non-pre-release |
| **v1.x** | Patch/minor | Ekosistem & LTS | Perbaikan, add-on baru, konten, LTS; (opsional) RONA Media Server sebagai edisi terpisah | — |

**Indikatif waktu** (dengan disiplin gate; geser tanggal bila kapasitas kurang, jangan
lewati gerbang): v0.3.0 Q1 2027 · v0.4.0 ±4–8 minggu setelahnya · v0.5.0/RC ±4–6 minggu ·
**v1.0.0 sekitar pertengahan–akhir 2027**.

---

## 3. v0.3.0 — RONA Basic VJ (detail)

### 3.1 Isi

1. **Module System** — `ModuleSpec`/`module.json`, Module Registry, dependency resolution,
   status modul, hot enable/disable, contribution registry generik (lihat
   `docs/architecture/module-system.md`).
2. **App Template** — `basic` (default) & `studio` (semua modul bawaan aktif); lihat
   `docs/architecture/v1-basic-template.md`.
3. **Enam modul bawaan non-aktif di `basic`** (terpasang di paket, offline, dapat
   diaktifkan tanpa internet tanpa restart):
   - `midi` — MIDI DAW, MIDI clip/sequencer, instrumen, VST host, clip instrument, MIDI Learn.
   - `timeline` — panel Timeline/pages, command `timeline.*`, MCP timeline.
   - `node-editor` — Node Editor/authoring graph; runtime ClipGraph internal clip media
     tetap di core.
   - `engine3d` — engine 3D (D3D11/Metal) + seluruh node 3D.
   - `fx-advanced` — efek lanjutan (glitch/halftone, luma/chroma key, color map,
     feedback/trails/tunnel, kaleidoscope, cloner, drop shadow, audio displace, shader/ISF, dll.).
   - `control` — Dashboard, OSC/Resolume Link, MCP server, modulasi lanjutan
     (LFO/envelope/audio mapping).
4. **Onboarding Opsi A** — satu tombol **"Mulai"** → `basic`; tautan kecil *"Punya
   pengalaman? Aktifkan mode Studio"* (tidak dipilih default). Studio juga di
   `Preferences → Modules` (sakelar per modul / "Aktifkan semua").
5. **`Preferences → Modules`** — daftar modul bawaan + add-on terpasang, status, toggle
   hot; status "Perlu restart" hanya bila modul mendeklarasikan `restartReason`.
6. **Efek/opsi lanjutan tersembunyi** di `basic` via tier/capability + filter template
   (bukan `if` hardcoded di shell).
7. **Project `requires`** — manifest `.rona` mencatat modul/add-on yang dipakai; dialog
   saat membuka project dengan modul non-aktif: aktifkan (hot) / install add-on / buka
   tanpa aktivasi tanpa kehilangan data.
8. **Timeline P4 + published panel (N1)** — Timeline menjadi published panel melalui
   Container `data.panel` → PanelRegistry → PanelHost → View→Panels, bukan dock hardcoded.
9. **Gate & kebersihan** — G1–G7, 3D P0, hardcode-guard, versi satu sumber (hapus sisa
   `0.1.0`), dokumentasi sinkron, README/website.

### 3.2 Yang belum termasuk v0.3.0

- Add-on SDK, Add-on Manager, katalog/index, sidecar host, add-on (Three.js, VST pack,
  content pack) → **v0.4.0**.
- `RONA Media Server` sebagai produk terpisah → setelah v1.0.
- Modul shader/GLSL mandiri → backlog setelah v0.3 (lihat catatan R&D terpisah).

### 3.3 Exit criteria v0.3.0

- [ ] Instalasi baru → onboarding Opsi A → hanya fitur Basic VJ yang tampil; enam modul
      bawaan terdaftar tetapi tidak aktif/tidak memuat resource.
- [ ] Toggle on/off berulang tanpa restart untuk keenam modul (atau bukti `restartReason`
      untuk yang menolak); palette/efek/View→Panels/command/Preferences berubah benar;
      tidak ada bocor resource; idle & startup tidak terpengaruh saat modul off.
- [ ] Project round-trip dengan modul off/on tidak kehilangan data; dialog `requires`
      berfungsi untuk project berisi Timeline/Node Editor/MIDI/3D.
- [ ] `basic` vs `studio` dapat diganti kapan saja tanpa reinstall.
- [ ] Timeline P4 acceptance + Timeline berjalan sebagai published panel; gate G1–G7,
      3D P0 tercentang dengan bukti; `hardcode-guard` aktif di CI; `main_window.cpp`
      turun ≥1.000 baris dari puncak dan tidak naik lagi.
- [ ] CI 2 OS (Qt 6.11.1, OBS ON, smoke playback) hijau; `rona-tests` + `ctest` hijau;
      tidak ada string `0.1.0`; README/roadmap/user-guide/website sinkron.
- [ ] Rilis `v0.3.0` (setelah `v0.3.0-alpha/beta/rc`) tag annotated = commit = aset 2 OS,
      pre-release, checksum.

---

## 4. v0.4.0 — Add-on Platform 1.0 (detail)

Rincian arsitektur: `docs/architecture/addon-platform.md`.

- **Jenis add-on:** `content` (data/preset/template/aset/bahasa, paling aman) ·
  `service` (sidecar proses terpisah + IPC, mis. **Three.js**, Godot Scene Layer, konverter
  Blender) · `native` (C++ ABI stabil in-process, hanya official/terverifikasi).
- **Manifest `rona-addon.json`:** id, versi, `kind`, `apiVersion`, `requires`
  (`rona` SemVer + modul/add-on lain), `platforms`, `entry`, `capabilities`,
  `permissions`, `license`, `sourceRepo`, `checksum`, `signature`.
- **Add-on Manager** (di dalam RONA): katalog resmi + manual file; Install/Update/
  Uninstall/Enable-Disable + rollback; verifikasi SHA-256 + tanda tangan; cek kompatibilitas;
  Install dari file untuk offline; tanpa auto-install; tanpa telemetry.
- **Repo terpisah:** `rona-addon-sdk` (SDK, validator, template), `rona-addons-index`
  (katalog), `rona-addon-threejs`; menyusul `rona-addon-godot-scene`,
  `rona-addon-vst-packs`, `rona-addon-shaders`, `rona-addon-content-*`.
- **SDK permisif** (MIT/Apache-2.0) + **RONA Module Exception**; RONA core tetap GPL-3.0.
- **VST pack** = add-on integrasi (open-source berlisensi kompatibel atau plugin milik
  pengguna); tidak membundel plugin proprietary.

**Exit criteria v0.4.0:** Add-on Manager memasang/mengaktifkan `rona-addon-threejs` dari
katalog di Windows & macOS (tanpa restart RONA, kecuali service mendeklarasikan restart);
update/uninstall/rollback bersih; manifest/checksum salah ditolak dengan pesan jelas;
tidak ada add-on di installer inti; SDK + template + ≥2 add-on contoh tersedia dan
terdokumentasi.

---

## 5. v1.0.0 — Gerbang rilis resmi

**Arsitektur & modul**
- [ ] Module System stabil: manifest, registry, dependency, hot-toggle, template; enam
      modul bawaan non-aktif di `basic`; `main_window.cpp` hanya kernel; hardcode-guard
      ketat (tidak ada nama modul/add-on di shell).
- [ ] Fresh-install audit otomatis: `basic` bersih; modul non-aktif tidak mendaftar
      apa pun; tidak ada beban resource; aktif offline.

**Add-on platform**
- [ ] SDK add-on v1 stabil (`apiVersion` 1, deprecation policy); Add-on Manager lengkap;
      indeks resmi + komunitas; ≥3 add-on kurasi (Three.js, VST pack/open-source, content);
      signing/attestation; laporan keamanan.
- [ ] Add-on `content`/`service` umumnya hot-toggle; `native` hanya official/terverifikasi.

**Rilis & mutu**
- [ ] Installer signed/notarized Windows & macOS; auto-update channel `stable` dengan
      verifikasi SHA-256 + rollback; versi satu sumber; tag = commit = aset 2 OS.
- [ ] `.rona` format final + migrasi dari project v0.2–v0.5 diuji; tidak ada data hilang.
- [ ] CI 2 OS (OBS ON, Qt 6.11.1, smoke playback) + `ctest` hijau; benchmark performa &
      startup Basic vs Studio; audit keamanan add-on.
- [ ] Dokumen: README, roadmap, user guide, Help/Guide/Tutorial & kurikulum RONA Learn
      (Basic VJ, Modules, Add-on Manager, penulis add-on); notices/SBOM/lisensi lengkap.
- [ ] Persetujuan owner; rilis `v1.0.0` bukan pre-release.

---

## 6. Perubahan dari roadmap sebelumnya

| Sebelumnya (Des 2026 awal) | Arah baru (30 Des 2026) |
|---|---|
| v0.3.0 = Timeline | **v0.3.0 = RONA Basic VJ** (termasuk Timeline P4/published panel + Module System + template) |
| Module System/App Template di v0.4 | Dipindah ke **v0.3.0** (prasyarat Basic) |
| Add-on SDK/ekosistem di v0.5–v0.6 | **v0.4.0 Add-on Platform 1.0**; **v0.5.0 Ekosistem & RC** |
| v1.0.0 = target fitur | **v1.0.0 = rilis resmi/stabil** setelah Basic + add-on terbukti |
| Fitur lanjutan aktif default | Enam modul bawaan **non-aktif di `basic`**; aktif/non-aktif hot-toggle |
| Semua fitur di core | Fitur eksternal (Three.js, VST pack, Godot, content) = **add-on repo terpisah** |

Gerbang v0.2 (G1–G7) dan Timeline P4/N1 tidak berubah — tetap mengikuti
`docs/division-directive-2026-12-30.md` dan `docs/roadmap-v0.3-timeline.md`.
