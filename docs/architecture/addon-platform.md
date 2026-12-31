# Arsitektur — RONA Add-on Platform

Status: **Phase 1 terimplementasi (v0.2.10–v0.2.12)** — 30 Des 2026 · target platform penuh: v0.4.0
Phase 1 menghadirkan Add-on Manager dasar di **Preferences > Add-ons** dengan katalog
bundled, verifikasi SHA-256, ekstrak per-pengguna, uninstall, dan add-on pertama
**P0RT4L v3.1** (ditambah **Source Grid** + install ZIP lokal di v0.2.12); kontrak
`addon-content`/`addon-service`/`addon-native` di bawah tetap menjadi target v0.4.0.
Rujukan: `docs/roadmap-master.md`, `docs/architecture/module-system.md`,
`docs/architecture/v1-basic-template.md`.

---

## 1. Definisi & batas

- **Modul bawaan** (`bundled`): dikemas di dalam instalasi RONA; aktif/non-aktif lewat
  template/modules. **Bukan add-on.**
- **Add-on**: paket dari **repo terpisah** (di luar repo RONA), **tidak terpasang saat
  instal RONA**, di-install/aktifkan dari dalam RONA lewat **Add-on Manager**.
- **Plugin (VST)**: format pihak ketiga (VST3/VST2). Bukan add-on. VST host ada di modul
  bawaan `midi`; add-on "VST pack" hanya paket integrasi/katalog/preset untuk plugin
  yang berlisensi kompatibel atau milik pengguna.
- Add-on memakai **kontrak modul yang sama** (`module-system.md`): kontribusi lewat
  `ModuleContext` (nodes, effects, views, panels, commands, settings, templates, project
  data) + manifest tambahan.

**Bukan tujuan v0.4.0:** toko berbayar/marketplace penuh, auto-update paksa, telemetry,
atau eksekusi kode komunitas tanpa peringatan.

---

## 2. Jenis add-on

| Jenis (`kind`) | Contoh | Eksekusi | Kepercayaan/keamanan | Hot-toggle |
|---|---|---|---|---|
| **`addon-content`** | Template/workspace, preset, paket aset/VJ loop, shader/preset data, bahasa, materi Learn | Data + manifest; tanpa kode | Paling aman; tanpa izin istimewa | Ya (hot) |
| **`addon-service`** (sidecar) | **Three.js Scene** (host web/Node/CEF), **Godot Scene Layer**, konverter Blender headless | **Proses terpisah** + IPC (JSON-RPC stdio/socket) + transport frame (stream/Spout/Syphon/texture share) | Terisolasi; crash add-on tidak menjatuhkan RONA | Ya (start/stop proses); restart hanya bila host butuh flag khusus |
| **`addon-native`** | Modul C++ dengan ABI stabil (mis. integrasi perangkat/engine khusus) | In-process lewat SDK C ABI | **Full trust** — hanya official/terverifikasi, ditandatangani, cek `apiVersion` ketat | Umumnya ya; boleh `hotToggle:false` |

Urutan preferensi: `content` → `service` → `native`. Add-on komunitas sebaiknya
`content` atau `service`; `native` dibatasi untuk add-on resmi/terkurasi.

---

## 3. Manifest `rona-addon.json`

```json
{
  "schemaVersion": 1,
  "id": "threejs-scene",
  "name": "Three.js Scene Renderer",
  "version": "1.2.0",
  "kind": "addon-service",
  "apiVersion": 1,
  "tier": "advanced",
  "platforms": ["windows-x64", "macos-arm64"],
  "hotToggle": true,
  "requires": { "rona": ">=0.4.0 <2.0.0", "modules": ["core.output"], "addons": [] },
  "entry": {
    "windows-x64": "bin/threejs-host.exe",
    "macos-arm64": "bin/threejs-host"
  },
  "provides": {
    "visualSources": ["threejs.scene"],
    "panels": ["panel.threejs"],
    "commands": ["threejs.*"],
    "settings": ["threejs.*"]
  },
  "capabilities": {
    "permissions": ["process:spawn:self", "filesystem:read:project-media", "network:none"]
  },
  "license": "MIT",
  "sourceRepo": "https://github.com/danartriyudistira/rona-addon-threejs",
  "homepage": "https://…",
  "checksum": "sha256:…",
  "signature": "ed25519:…"
}
```

Aturan field:
- `id` unik (huruf kecil, strip/titik), tidak boleh sama dengan id modul bawaan.
- `version` SemVer; `apiVersion` = versi kontrak SDK; `requires.rona` rentang SemVer.
- `platforms` → artefak hanya tersedia untuk platform yang didukung; UI menandai
  "tidak tersedia untuk OS ini".
- `permissions` deklaratif (mis. `filesystem:read:project-media`, `filesystem:write:addon-data`,
  `process:spawn:self`, `network:out:<host>`, `audio:input`, `ui:panel`). Untuk `content`
  = kosong. Untuk `service`/`native` ditampilkan saat instalasi; pelanggaran oleh
  `service` dibatasi host/protokol.
- `checksum` SHA-256 artefak; `signature` tanda tangan (kunci penulis/indeks);
  `sourceRepo` wajib untuk katalog resmi/komunitas yang ditampilkan.

---

## 4. Kemasan, lokasi & state

```text
<data-pengguna>/Rona/
├── addons.json                     # state terpasang: id, versi, path, enabled, source, hash
└── addons/
    └── <id>/<version>/             # hasil ekstrak artefak
        ├── rona-addon.json
        └── … (bin/, content/, assets/)
```

- Artefak rilis per platform: ZIP (`rona-addon-<id>-<version>-<os>-<arch>.zip`) +
  `.sha256` + manifest; dipublikasikan di GitHub Release repo add-on.
- Instalasi bersifat **per-pengguna** (tidak menulis ke folder aplikasi); uninstall
  menghapus folder versi + state (data pengguna terkait tidak dihapus tanpa konfirmasi).
- State `addons.json` menyimpan `enabled`, `previousVersion` (untuk rollback), `hash`,
  `installedAt`.

---

## 5. Katalog / index (`rona-addons-index`)

- Repo terpisah berisi `index.json` (dilayani via GitHub Pages/raw) + aturan kurasi.
- Struktur ringkas:

```json
{
  "schemaVersion": 1,
  "updatedAt": "2026-…",
  "addons": [
    {
      "id": "threejs-scene",
      "name": "Three.js Scene Renderer",
      "summary": "…",
      "kind": "addon-service",
      "trust": "official",              // official | verified | community
      "license": "MIT",
      "sourceRepo": "https://…",
      "releases": [
        { "version": "1.2.0", "requiresRona": ">=0.4.0 <2.0.0", "apiVersion": 1,
          "platforms": ["windows-x64","macos-arm64"],
          "url": "https://github.com/…/Rona-Addon-threejs-1.2.0.zip",
          "checksum": "sha256:…", "signature": "ed25519:…", "size": 12345678 }
      ]
    }
  ]
}
```

- Ada tiga tingkat kepercayaan: **official** (dibuat owner RONA), **verified** (ditinjau,
  ada sumber & lisensi, ditandatangani), **community** (belum ditinjau — selalu tampil
  dengan peringatan; `native` komunitas tidak ditampilkan di indeks resmi).
- Katalog diambil **hanya saat Add-on Manager dibuka** (atau klik "Segarkan"), tidak
  ada polling/telemetry. Katalog kustom (URL lain) boleh ditambahkan manual oleh pengguna
  dengan peringatan.
- Tanpa auto-install/auto-update tanpa persetujuan pengguna.

**Phase 1 (v0.2.10) — katalog bundled:** `resources/addons/catalog.json` (skema
`schemaVersion: 1`, `updatedAt`, `addons[]`) dengan `kind: "addon-archive"` dan peta
`assets` per platform (`windows-x64`, `macos`, `linux-x64`). Tiap aset mem-pin `file`,
`url`, `size`, dan `sha256` (rilis GitHub add-on). Parser Qt-free ada di
`src/rona/domain/addon_catalog.{h,cpp}` dan memilih aset sesuai OS/arch host
(`macos-arm64` → fallback `macos`, `windows-arm64` → `windows-x64`, dst.).

---

## 6. Add-on Manager (UI)

Lokasi: **Preferences > Add-ons** (Phase 1 v0.2.10; menu terpisah **Add-ons → Add-on
Manager…** dan tipe `addon-service`/`addon-native` menyusul di v0.4.0).

### Phase 1 (v0.2.10) — implementasi saat ini

- **UI:** tab **Add-ons** di `PreferencesDialog` menampilkan kartu tiap add-on (ikon/nama,
  versi, penulis, lisensi, deskripsi, ukuran, platform, nama paket, sumber, path
  terpasang) dengan tombol aksi lebar tetap di sisi kanan: **Install** → **Cancel** saat
  proses → **Uninstall** saat terpasang, plus **Open** bila executable/app terdeteksi.
  Progress bar + baris status memperlihatkan tahap `Menyiapkan unduhan…` → `Mengunduh…` →
  `Memverifikasi paket…` → `Mengekstrak paket…` → `Terpasang`, atau pesan kesalahan.
- **Manager:** `src/rona/platform/addon_manager.{h,cpp}` (`AddonManager`, QObject).
  Unduhan HTTP(S) asinkron via `QNetworkAccessManager` ke
  `<cacheDir>/Addons/<file>.part`; katalog `file://` didukung untuk katalog offline/test.
  Satu job aktif; **Cancel** menghentikan unduhan dan membersihkan file sementara/staging.
- **Verifikasi & ekstrak:** ukuran + SHA-256 wajib cocok; daftar entri ZIP divalidasi
  dengan `miniz` (termasuk direktori) dan TAR.GZ dengan `tar -tzf`; path absolut,
  `..`, drive letter, karakter ilegal, dan nama reserved Windows ditolak. Ekstrak ke
  `<settingsDir>/addons/.staging-<id>-<pid>` lalu rename atomik ke
  `<settingsDir>/addons/<id>/<version>/`; arsip sementara dihapus setelah selesai/gagal.
  Ekstraksi memakai `ditto` (ZIP macOS), `tar` (TAR.GZ), dan `tar.exe`/bsdtar (ZIP dan
  TAR.GZ di Windows — bukan PowerShell `Expand-Archive`, yang menolak ekstensi `.part`).
  Di macOS `com.apple.quarantine` dibersihkan dari hasil ekstrak.
- **State & uninstall:** `<settingsDir>/addons.json` (`schemaVersion`, `addons.<id>`:
  `version`, `directory`, `executable`, `installedAt`, `source`, `hash`, `enabled`) ditulis
  via `QSaveFile`. Uninstall hanya menghapus `<settingsDir>/addons/<id>/` + entri state;
  tidak menyentuh folder sistem, plugin VST3/AU, atau data pengguna lain. Path state
  divalidasi ulang saat dimuat agar tidak bisa keluar dari folder add-on.
- **Add-on pertama — P0RT4L v3.1** (MPL-2.0, plugin hub SWTD AUDIO): tiga aset platform
  (Windows ZIP, macOS ZIP, Linux TAR.GZ; `.pkg` tidak dipakai). Tombol **Open** menjalankan
  app/executable hasil ekstrak; plugin VST3/AU yang dipasang P0RT4L kemudian terdeteksi
  oleh `VstPluginManager` yang sudah ada. Add-on katalog lain: **Source Grid v0.1.0**
  (`addon-content`, lihat bagian 12).
- **Tanpa installer sistem:** tidak ada `.pkg`/MSI, tidak ada prompt admin/UAC, tidak ada
  penulisan ke folder aplikasi atau folder sistem.
- **Test:** `tests/addon_manager_test.cpp` (parse katalog + pemilihan aset platform,
  katalog bundled, install/uninstall ZIP lokal, checksum salah, zip-slip, cancel) dan
  smoke `RONA_ADDON_SMOKE=1` (unduh → verifikasi → ekstrak → uninstall).

### Target v0.4.0 (belum diimplementasikan)

1. **Jelajahi**: daftar dari katalog (filter: jenis, platform, trust, terpasang);
   kartu: nama, ringkasan, versi, kompatibilitas RONA, platform, ukuran, lisensi, repo,
   badge trust; tombol **Install** / **Update** / **Uninstall** / **Enable-Disable**.
2. **Terpasang**: daftar add-on terpasang + status + toggle enable (hot) + Update bila
   ada versi kompatibel + Uninstall.
3. **Install dari file…**: pilih ZIP/manifest untuk offline; verifikasi sama.
4. **Detail**: deskripsi, izin yang diminta, sumber, checksum, tanda tangan, perubahan
   versi.
5. **Pengaturan**: sumber katalog, tombol segarkan (manual), hapus cache katalog.

**Alur instalasi (state machine):**

```text
idle → download(staging) → verify(checksum+sig+manifest+compat+platform+apiVersion)
     → extract(atomik ke addons/<id>/<version>) → registerState(addons.json)
     → enable (hot / restart bila manifest) → [gagal: rollback ke versi sebelumnya]
```

- Verifikasi wajib: SHA-256 artefak, tanda tangan, `apiVersion`, `requires.rona`,
  platform, ukuran wajar, tidak ada path traversal saat ekstrak.
- Bila load gagal: rollback otomatis (kembali ke versi sebelumnya / non-aktif) + pesan
  jelas; tidak crash.
- Update: hanya versi yang kompatibel; simpan versi lama sampai versi baru sukses
  dimuat (rollback).
- Uninstall: matikan add-on → hapus folder versi + state; tanya konfirmasi bila data
  pengguna terkait ada.
- **Tanpa restart** untuk `content` & `service`; `native` dengan `hotToggle:false`
  menampilkan "Perlu restart".

---

## 7. Sidecar host protocol (`addon-service`)

- Host process dijalankan RONA saat add-on diaktifkan (dan dihentikan saat dinonaktifkan
  / aplikasi keluar), dengan working dir & argumen sesuai manifest.
- **Control channel**: JSON-RPC 2.0 line-delimited via stdio (default) atau local
  socket/pipe (opsional); handshake `hello {apiVersion, addonId, version}`, `register`
  kontribusi (mis. visual source id, panel, parameter schema), `start`/`stop`,
  `settings`, `ping`, event `frame`/`log`.
- **Transport frame** (untuk add-on renderer): pilihan berbasis platform:
  - shared texture/handle (bila memungkinkan), atau
  - streaming frame (RGBx/BGRA) via shared memory/socket, atau
  - Spout/Syphon (Windows/macOS) ke RONA source penerima (paling sederhana dan sudah
    ada di RONA).
- **Isolasi**: sidecar berjalan di proses sendiri; crash/timeout → RONA menandai add-on
  `error`, hentikan proses, tampilkan pesan/fallback checker; tidak menjatuhkan RONA.
- **Izin**: manifest `permissions`; sidecar tidak menerima akses jaringan/filesystem
  istimewa dari RONA; apa yang bisa diakses adalah yang diizinkan OS atas namanya.
- **Three.js** diimplementasikan sebagai sidecar host (Node/CEF/WebView lokal) yang
  merender scene Three.js dan mengirim frame ke RONA visual source; parameter (scene,
  kamera, material, uniform) diekspos lewat command/parameter add-on.

---

## 8. SDK, ABI & versi

- **Repo:** `rona-addon-sdk` — header/kontrak (`apiVersion` 1), protokol sidecar, CLI
  `rona-addon` (validator, packer, checksum/signature helper), template repo
  (`create-rona-addon`), contoh (`content` & `service`), dokumentasi.
- **Lisensi SDK:** permisif **MIT/Apache-2.0** + **RONA Module Exception** (memungkinkan
  add-on berlisensi berbeda dari GPL-3.0 tanpa menularkan GPL ke bagian yang tidak
  terkait). RONA core tetap GPL-3.0; add-on yang menaut/menyertakan kode GPL RONA tetap
  wajib mematuhi GPL.
- **`apiVersion`**: integer naik bila ada perubahan breaking; RONA menolak add-on dengan
  `apiVersion` tak didukung. Kompatibilitas minor/major RONA dicek via `requires.rona`
  (SemVer). Kebijakan deprecation: minimal satu minor cycle sebelum dihapus; LTS 1.x
  menjaga API 1 stabil.
- **Native ABI:** C ABI stabil (tanpa STL/ABI compiler-specific di batas), versi dicek
  saat load; hanya official/verified; tanda tangan + checksum wajib.
- Add-on **tidak** di-commit ke repo RONA; tidak ada kode add-on dalam installer inti.

---

## 9. Repo & add-on pertama

| Repo | Isi | Status |
|---|---|---|
| `rona-addon-sdk` | SDK, validator/packer, template, contoh, docs | Disetujui |
| `rona-addons-index` | Katalog + kurasi + kunci verifikasi | Disetujui |
| `rona-addon-threejs` | Add-on `service`: Three.js Scene Renderer | Disetujui |
| `rona-addon-godot-scene` | Add-on `service`: Godot Scene Layer (1 layer/project, clip=cue) | Menyusul |
| `rona-addon-vst-packs` | Add-on integrasi: katalog/preset VST terpilih | Menyusul |
| `rona-addon-shaders` | Add-on content: preset shader GLSL/ISF + metadata | Menyusul |
| `rona-addon-content-*` | Template/workspace, VJ loop/aset berlisensi | Menyusul |

**Catatan lisensi per add-on:**
- **Three.js** MIT — wrapper/host milik proyek; dikembangkan di repo `rona-addon-threejs`.
- **Godot** MIT — sidecar Godot headless; scene layer.
- **VST** — Steinberg VST3 SDK dual-license (GPLv3/proprietary); add-on tidak membundel
  plugin proprietary; hanya open-source berlisensi kompatibel atau plugin milik pengguna
  (manifest menyediakan daftar/preset/integrasi).
- Konten (loop, aset) wajib berlisensi jelas (CC/royalty-free/milik proyek).

---

## 10. Keamanan, privasi & kebijakan

- Tanpa telemetry; RONA tidak mengirim data instalasi. Add-on Manager hanya menghubungi
  URL katalog saat dibuka/disegarkan.
- Trust tiers (official/verified/community) tampil jelas; `native` komunitas tidak
  ditampilkan di katalog resmi.
- Verifikasi wajib: SHA-256 + tanda tangan sebelum ekstrak; tolak manifest tidak valid,
  path traversal, ukuran tidak wajar, kompatibilitas gagal.
- Tidak ada auto-install/auto-update; pengguna menyetujui tiap pemasangan/izin.
- Pelaporan kerentanan: jalur kontak di repo `rona-addon-sdk`/`rona-addons-index`;
  add-on bisa ditarik dari indeks (delisting) tanpa menghapus instalasi pengguna.
- `permissions` ditampilkan saat instalasi; `service` diisolasi proses; `native` hanya
  official/verified.

---

## 11. Pengujian & kriteria penerimaan v0.4.0

**Unit/headless:** validasi manifest, parses `index.json`, kompatibilitas SemVer &
`apiVersion`, verifikasi checksum/tanda tangan (baik & buruk), path traversal, resolusi
dependency.

**Integration (macOS + Windows):**
- [ ] `Add-on Manager` menampilkan katalog; install `threejs-scene` → aktif tanpa restart
      RONA; panel/visual source muncul; render frame ke RONA berjalan.
- [ ] Install content pack → konten muncul; uninstall bersih.
- [ ] Add-on dengan checksum salah / signature salah / `apiVersion` salah / `requires.rona`
      tidak cocok → ditolak dengan pesan jelas; tidak ada file tertinggal di folder aktif.
- [ ] Update versi → rollback otomatis saat versi baru gagal dimuat.
- [ ] Uninstall → folder + state terhapus; data pengguna tidak ikut terhapus tanpa
      konfirmasi.
- [ ] Service crash → RONA tetap hidup; add-on ditandai error; bisa di-restart/disable.
- [ ] `content`/`service` hot enable/disable; `native` sesuai `hotToggle`/`restartReason`.
- [ ] Install dari file (offline) bekerja.
- [ ] Installer inti RONA tidak memuat kode add-on; ukuran & startup Basic tidak
      bertambah karena add-on (kecuali Manager UI).
- [ ] Dokumentasi penulis add-on + template repo + minimal 2 add-on contoh (content &
      service/Three.js) berfungsi.

---

## 12. Implementasi saat ini: Install from ZIP lokal + declarative visual source (di atas 0.2.10)

Vertical slice pertama dari bagian 11 sudah berjalan di core RONA:

### 12.1 Format manifest lokal (`rona-addon.json`)

```json
{
  "schemaVersion": 1,
  "id": "source-grid",
  "name": "Source Grid",
  "version": "0.1.0",
  "kind": "addon-content",
  "apiVersion": 1,
  "author": "RONA",
  "description": "...",
  "license": "MIT",
  "provides": {
    "visualSources": [
      {
        "id": "source_grid",
        "type": "addon.source_grid",
        "label": "Source Grid",
        "renderer": "grid",
        "params": [
          { "key": "cells", "label": "Cells", "type": "float", "min": 2, "max": 64, "default": 8 }
        ]
      }
    ]
  }
}
```

Aturan validasi (`AddonManager`):
- `schemaVersion` dan `apiVersion` harus `1`.
- `id` add-on: huruf kecil/angka/`.`/`_`/`-`, diawali alfanumerik, maks 64, tanpa `..`.
- `version` wajib; `kind` default `addon-content`.
- `provides.visualSources[]`: `type` wajib diawali `addon.` (maks 96, karakter valid),
  `renderer` yang didukung saat ini hanya `grid`, `params[]` bertipe `float`, `color`,
  `choice`, `bool`, `text`. Jika `params` kosong pada renderer `grid`, dipakai parameter
  grid default.

### 12.2 Pemasangan & state

- `AddonManager::installLocalZip(zipPath, &error)` membaca manifest langsung dari arsip
  (miniz), menghitung SHA-256, memvalidasi seluruh entri lewat `validateArchive`
  (zip-slip guard), mengekstrak ke folder staging, memverifikasi manifest hasil ekstrak,
  lalu memindahkan atomik ke `<settingsDir>/addons/<id>/<version>/` dan menghapus versi
  lama. State disimpan di `addons.json` (`name`, `description`, `author`, `license`,
  `homepage`, `kind`, `local`, `enabled`).
- `setEnabled(id, bool)` menyimpan state dan memanggil `syncAddonVisualSources()`.
- `syncAddonVisualSources()` mengumpulkan `visualSources` dari semua add-on terpasang
  yang enabled, dedup berdasarkan `type`, lalu memanggil
  `core::setAddonVisualSources()`. Dipanggil saat load catalog, load state, install
  katalog, install lokal, enable/disable, dan uninstall.

### 12.3 Node dinamis

- `core::NodeRegistry` menyimpan `dynamicModules_` dan daftar `AddonVisualSourceDesc`.
  `registerAddonVisualSourceSpecs()` membuat `NodeTypeSpec` kategori `VisualSource`
  untuk tiap source dan mengisi `NodeTypeSpec::renderer`.
- `src/nodes/runtime/node_graph_source.cpp` memiliki cabang generik `spec->renderer == "grid"`
  yang menggambar grid prosedural (cells, line_width, background, line_color, accent,
  speed, offset). Node add-on mendapat input float otomatis dari params float plus `alpha`.
- Node masuk ke palette search Node Editor (`nodeTypeSpecs()` dibaca dinamis) dan aman
  di-disable/uninstall; graph lama tetap dapat di-load.

### 12.4 Contoh & packaging

- `addons/source-grid/` (`rona-addon.json`, `README.md`) adalah sumber add-on; paket siap
  pasang disimpan di repo sebagai `addons/source-grid-0.1.0.zip`.
- `resources/addons/catalog.json` memuat entri `source-grid` yang menunjuk ke paket
  tersebut di repository (`raw.githubusercontent.com/.../main/addons/source-grid-0.1.0.zip`)
  dengan ukuran + SHA-256, sehingga Source Grid bisa di-install langsung dari tombol
  **Install** di Preferences > Add-ons.
- `scripts/pack-addon.ps1 <addonDir> [-OutDir addons]` membuat `<id>-<version>.zip`
  dengan manifest di root dan mencetak SHA-256.
- Kode add-on tidak dikompilasi ke installer rona; yang ikut hanya metadata katalog dan
  file paket tetap disimpan di repo.

### 12.5 Belum termasuk (lanjutan)

- Panel parameter custom & node editor manual di manifest.
- Tanda tangan kriptografis & dependency/SemVer (bagian 3–6).
- Refresh langsung dropdown `typeCombo_` pada window Node Editor yang sedang terbuka
  (search palette sudah dinamis saat dibuka).
- Repositori distribusi terpisah (`rona-addon-*`, `rona-addons-index`).
