# Arsitektur — Template `basic` (RONA Basic VJ) & Onboarding

Status: **desain (docs-only)** — 30 Des 2026 · target: v0.3.0
Rujukan: `docs/roadmap-master.md`, `docs/architecture/module-system.md`,
`docs/architecture/addon-platform.md`, `docs/UI-SPEC.md`.

---

## 1. Definisi

- **`basic` ("RONA Basic VJ")** — template default untuk instalasi baru: aplikasi VJ
  dasar (visual, audio, video, effect) yang bersih untuk pemula. Hanya core module yang
  aktif; enam modul bawaan lanjutan terpasang tetapi **non-aktif**.
- **`studio`** — semua modul bawaan aktif (core + 6 modul advanced), pengalaman lengkap
  seperti pengguna lama.
- Template **bukan aplikasi/instalasi terpisah**. Template = set modul aktif + layout/
  panel + menu/shortcut/role. Berganti template tidak perlu reinstal/restart (modul
  hot-toggle).
- **Add-on** bukan bagian template: tidak terpasang di instalasi; dipasang lewat Add-on
  Manager (v0.4.0+).

---

## 2. Onboarding (keputusan: Opsi A)

Layar pertama setelah instalasi (boleh dilewati/diingat di preferensi):

```text
Selamat datang di RONA

[ Mulai ]            → langsung memakai Basic VJ (disarankan)

Punya pengalaman? Aktifkan mode Studio    (tautan kecil, tidak dipilih default)
```

- Tombol **Mulai** → template `basic`; onboarding selesai.
- Tautan **"Punya pengalaman? Aktifkan mode Studio"** → membuka `Preferences → Modules`
  (semua modul bawaan ditampilkan dengan tombol "Aktifkan semua / Studio").
- Tidak ada checkbox/pilihan fitur yang membingungkan pemula di layar awal.
- Setelahnya, `Preferences → Modules` selalu tersedia untuk menyalakan/mematikan modul
  satu per satu atau semua ("Studio").

**Alternatif yang ditolak (untuk catatan):** dua kartu Basic/Studio di onboarding
(Opsi B) dan tanpa pilihan sama sekali (Opsi C).

---

## 3. Modul bawaan di `basic`

**Core module (aktif):** `core.session` (grid/clip/layer/kolom/Live-Studio/Take/
transport), `core.media` (video/audio, trim/warp/loop on-beat, HAP, Clip panel dasar,
Files; runtime ClipGraph internal tetap jalan), `core.fx` (efek dasar), `core.output`
(Preview/Program, fullscreen, Spout/Syphon), `core.project` (`.rona`, autosave,
pack/unpack, recover), `core.update` (updater), `core.help` (Help/Learn).

**Enam modul bawaan non-aktif (terpasang di paket, offline, hot-toggle):**

| Modul | Isi |
|---|---|
| `midi` | MIDI DAW, MIDI clip/sequencer, instrumen internal, **VST host**, clip instrument, MIDI Learn |
| `timeline` | Panel Timeline/pages, playback & editing Timeline, command `timeline.*`, MCP timeline |
| `node-editor` | Node Editor/authoring graph (editor UI, palette, container); runtime ClipGraph clip media tetap di `core.media` |
| `engine3d` | Engine 3D (D3D11/Metal) + semua node 3D (mesh, gltf, material, geo, camera, light, render) + editor kamera/cahaya |
| `fx-advanced` | Efek lanjutan (lihat §4) |
| `control` | Dashboard, OSC/Resolume Link, MCP server, modulasi lanjutan (LFO/envelope/audio mapping) |

Di `basic`, keenam modul **tidak aktif**: tidak ada node/efek/panel/menu/command/
preferences tab-nya yang diregistrasi atau tampil.

---

## 4. Efek & opsi lanjutan yang disembunyikan di `basic`

Prinsip: **`basic` = pengalaman VJ pemula yang bersih**; semua yang lanjutan tersembunyi
sampai modul/paket terkait diaktifkan. Pemetaan akhir ditinjau saat implementasi; daftar
awal:

| Area | Tampil di `basic` (core) | Disembunyikan di `basic` |
|---|---|---|
| Efek (Effects panel) | Transform, opacity/blend, brightness/contrast/saturation/hue, blur, transisi/mask dasar | **`fx-advanced`**: glitch/halftone, luma/chroma key, color map, feedback/trail/tunnel, kaleidoscope, cloner, drop shadow, audio displace, efek berbasis shader/ISF, dan efek lanjutan lain yang ditandai `tier: advanced` |
| Kontrol & modulasi | Slider parameter clip dasar | **`control`**: Dashboard, OSC/Resolume Link, MCP server, modulasi lanjutan (LFO/envelope/audio mapping) |
| MIDI/DAW | — | **`midi`** (termasuk MIDI Learn, VST host, instrument) |
| Node Editor | — | **`node-editor`** |
| 3D | — | **`engine3d`** |
| Timeline | — | **`timeline`** |
| Output | Fullscreen, Spout/Syphon, monitor Preview/Program | (tidak ada yang disembunyikan di v0.3.0) |
| Preferences | Audio/Video/Appearance dasar + Modules | Tab/opsi DAW, Fitur lanjutan, kontrol lanjutan, dsb. |
| Menu | Menu inti (File/Edit/View/Layer/Transport/Help) + entri terkait modul aktif | Menu/entri modul non-aktif (mis. Timeline, MIDI DAW) |
| Shortcut | Shortcut inti | Shortcut modul non-aktif |

- Klasifikasi memakai `tier`/capability di manifest modul (atau efek) + filter template;
  **bukan** daftar nama hardcoded di `main_window.cpp`.
- `studio` menampilkan semua (core + keenam modul). Pengguna yang mengaktifkan modul
  individual melihat kontribusi modul itu saja.

---

## 5. `Preferences → Modules`

- Daftar semua modul bawaan (6 advanced) + add-on terpasang (v0.4+): nama, deskripsi
  singkat, status (`Aktif` / `Non-aktif` / `Perlu restart` / `Error`), asal (`Bawaan` /
  `Add-on`), versi.
- Toggle per modul + tombol **"Aktifkan semua (Studio)"** dan **"Kembalikan ke Basic"**.
- Toggle berlaku **hot** (tanpa restart) — kecuali modul dengan `hotToggle:false`
  menampilkan "Perlu restart" + alasan.
- Menonaktifkan modul yang sedang dipakai (mis. Timeline sedang play) → konfirmasi;
  aktivitas dihentikan aman; data project tidak dihapus.
- Menonaktifkan modul yang dibutuhkan modul aktif lain → ditolak dengan pesan dependency.
- Template (`basic`/`studio`/custom) ditampilkan di atas daftar; mengganti template =
  mengubah toggle terkait + layout/menu, tanpa restart.
- Tidak ada tab Preferences lanjutan untuk modul yang non-aktif.

---

## 6. Project `.rona` & modul non-aktif

Manifest project menambah (additive, tidak mengubah `formatVersion`):

```json
{
  "formatVersion": 3,
  "requires": {
    "modules": ["core.session", "core.media", "timeline", "node-editor"],
    "addons": []
  }
}
```

- `requires.modules` dideteksi dari data project (mis. `timelinePages`, node MIDI/3D di
  graph, panel published modul) — tanpa memanggil kode modul yang non-aktif bila
  memungkinkan (key data dikenal kernel).
- **Membuka project dengan modul non-aktif** → dialog:
  - *"Proyek ini memakai: Timeline, Node Editor, MIDI."*
  - Tombol: **Aktifkan** (hot; untuk modul bawaan) · **Aktifkan & Restart** (bila
    `hotToggle:false`) · **Install Add-on** (bila `requires.addons` belum ada) ·
    **Buka tanpa aktivasi** (data modul tersebut tidak dijalankan/ditampilkan tetapi
    **dipertahankan utuh** di memori dan saat save).
- **Tidak ada kehilangan data**: save saat modul non-aktif tetap menulis bagian data
  modul apa adanya; membuka kembali setelah modul aktif → semua kembali.
- Proyek `studio` yang dibuka di `basic` tanpa aktivasi → tampil sebagian (core) +
  peringatan; tidak ada data hilang.

---

## 7. Kasus tepi

| Kasus | Perilaku |
|---|---|
| Toggle off saat modul sedang aktif dipakai (Timeline playing, panel terlihat) | Konfirmasi; stop aktivitas aman; tutup panel; unregister; data utuh |
| Toggle on modul saat project terbuka | Modul register; panel/menu/node muncul; data project yang relevan langsung terbaca (bila ada) |
| Toggle on/off berulang | Harus idempoten; tidak ada duplikasi registrasi atau bocor resource |
| Modul gagal load / error | Status `error` + pesan; modul lain & aplikasi tetap jalan; tawarkan "Nonaktifkan & Restart" bila perlu |
| Modul dependency dimatikan | Ditolak (atau tawarkan mematikan dependent sekaligus dengan konfirmasi) |
| Ganti template `basic` ↔ `studio` | Terapkan set modul + layout/menu; tanpa restart; data project aman |
| Instalasi baru tanpa internet | `basic` jalan; keenam modul dapat diaktifkan offline (tidak butuh unduh) |
| Pengguna lama upgrade dari v0.2.x ke v0.3.0 | Default template tetap `basic` pada instalasi baru; pengguna lama yang sudah punya `preferences.json`/layout dihormati — ditawarkan `studio` agar fitur lama tetap tampil (keputusan saat implementasi) |

---

## 8. Kriteria penerimaan v0.3.0 (fresh-install audit)

- [ ] Instalasi baru (hapus `preferences.json`/cache) → onboarding menampilkan tombol
      **Mulai** + tautan kecil Studio.
- [ ] Klik **Mulai** → hanya UI/shortcut/efek Basic VJ yang tampil; tidak ada Node
      Editor, Timeline, MIDI/DAW, 3D, efek lanjutan, Dashboard/OSC/MCP, atau tab
      Preferences lanjutan.
- [ ] `Preferences → Modules` → aktifkan `timeline` → panel/menu/command Timeline muncul
      **tanpa restart**; matikan → hilang tanpa restart; ulangi untuk `midi`,
      `node-editor`, `fx-advanced`, `control`; `engine3d` sesuai `hotToggle` yang
      dibuktikan spike.
- [ ] "Aktifkan semua (Studio)" → setara `studio`; "Kembalikan ke Basic" → setara
      `basic`.
- [ ] Buka project `studio` (Timeline/Node Editor/MIDI/3D) di `basic` → dialog yang
      benar; buka tanpa aktivasi → save → aktifkan modul → data kembali utuh.
- [ ] Tidak ada nama modul/fitur advanced yang hardcoded di `main_window.cpp`;
      `hardcode-guard` lulus; budget baris `main_window.cpp` turun.
- [ ] Bukti di macOS & Windows (screenshot/log fresh-install, `rona-tests`, ctest, smoke).
