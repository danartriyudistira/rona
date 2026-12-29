# Arsitektur — Module System RONA

Status: **desain (docs-only)** — 30 Des 2026 · target implementasi: v0.3.0 (Basic VJ)
Rujukan: `docs/roadmap-master.md`, `docs/architecture/v1-basic-template.md`,
`docs/architecture/addon-platform.md`, `docs/division-directive-2026-12-30.md`.

---

## 1. Tujuan

- Semua fitur RONA (kecuali kernel generik) adalah **modul** yang mendaftarkan
  kontribusinya lewat satu kontrak: node, effect, visual source, view, panel, command,
  event, settings, template, shortcut, project data key.
- Modul bawaan lanjutan dapat **diaktifkan/dinonaktifkan saat runtime tanpa restart**
  (hot-toggle), kecuali modul yang secara teknis memerlukan restart (engine/host khusus).
- Template `basic` hanya mengaktifkan modul inti; `studio` mengaktifkan semua modul
  bawaan. Pengguna dapat mengubahnya kapan saja.
- Modul dan add-on memakai **kontrak yang sama** (add-on = modul eksternal; lihat
  `addon-platform.md`).
- Tidak ada jalur istimewa fitur di shell: `main_window.cpp` hanya kernel; nama
  modul/fitur tidak hardcoded di shell (`hardcode-guard`).

**Bukan tujuan (v0.3.0):** hot-plug modul native eksternal dalam proses (menyusul di
v0.4+ lewat SDK add-on), marketplace, atau multi-versi modul sekaligus.

---

## 2. Istilah

| Istilah | Arti |
|---|---|
| **Kernel** | Shell/dock, PanelHost, Module Loader/Registry, Command Bus, Project, render/audio, media, update, Add-on Manager |
| **Module bawaan** (`bundled`) | Modul yang dikemas dalam paket RONA (core atau advanced) |
| **Core module** | Modul inti yang selalu aktif di semua template (`core.session`, `core.media`, `core.fx`, `core.output`, `core.project`, `core.update`, `core.help`) |
| **Advanced module** | Modul bawaan non-aktif di `basic`: `midi`, `timeline`, `node-editor`, `engine3d`, `fx-advanced`, `control` |
| **Add-on module** | Modul dari repo terpisah; lihat `addon-platform.md` |
| **Template** | Kumpulan modul aktif + layout/panel + menu/shortcut/role (`basic`, `studio`) |
| **Hot-toggle** | Aktif/non-aktif modul saat aplikasi berjalan tanpa restart |

---

## 3. Manifest modul (`module.json`)

### 3.1 Contoh — modul bawaan `timeline`

```json
{
  "schemaVersion": 1,
  "id": "timeline",
  "name": "Timeline & Arrange",
  "version": "0.3.0",
  "apiVersion": 1,
  "kind": "bundled",
  "tier": "advanced",
  "platforms": ["windows-x64", "macos-arm64"],
  "hotToggle": true,
  "requires": {
    "rona": ">=0.3.0 <1.0.0",
    "modules": ["core.session", "core.media"]
  },
  "provides": {
    "nodes": [],
    "effects": [],
    "views": ["timeline.arrange"],
    "panels": ["timeline.arrange"],
    "commands": ["timeline.*"],
    "settings": ["timeline.editorEnabled"],
    "templates": [],
    "projectData": ["timelinePages", "activeTimelineId"]
  }
}
```

### 3.2 Field

| Field | Wajib | Keterangan |
|---|---|---|
| `schemaVersion` | ya | versi skema manifest (1) |
| `id` | ya | unik, huruf kecil-titik/strip (mis. `timeline`, `core.media`, `threejs-scene`) |
| `name`, `version` | ya | label & SemVer modul |
| `apiVersion` | ya | versi kontrak registry/loader yang dipakai modul |
| `kind` | ya | `bundled` (v0.3) · `addon-content` / `addon-service` / `addon-native` (v0.4+) |
| `tier` | ya | `core` (selalu aktif di semua template) · `advanced` (default-off di `basic`) |
| `platforms` | ya | `windows-x64`, `macos-arm64` (mungkin berbeda per modul/add-on) |
| `hotToggle` | tidak (default `true`) | `false` bila teknis mengharuskan restart |
| `restartReason` | jika `hotToggle:false` | alasan singkat yang ditampilkan ke pengguna |
| `requires.rona` | ya | rentang SemVer RONA |
| `requires.modules` | tidak | modul lain yang wajib aktif; dependency diselesaikan loader |
| `provides` | ya | daftar kontribusi yang diregistrasi/diregister saat enable |
| `permissions` | add-on | izin yang diminta (lihat `addon-platform.md`) |
| `license`, `sourceRepo`, `entry`, `checksum`, `signature` | add-on | metadata add-on |

**Aturan dependency:**
- `core` module tidak boleh bergantung pada `advanced`/add-on.
- `advanced` module boleh bergantung pada `core`; bila membutuhkan modul advanced lain,
  cantumkan di `requires.modules` — enabling otomatis menyalakan dependency atau
  menampilkan konfirmasi; disabling dependency yang masih dipakai modul aktif ditolak.
- Modul unknown/tidak tersedia → status `missing`/`incompatible`, tidak menggagalkan
  aplikasi; fitur terkait tidak muncul + pesan jelas.

---

## 4. Registry, status & resolusi

### 4.1 Status modul

`bundled-disabled` · `bundled-enabled` · `installed-enabled` · `installed-disabled` ·
`missing` · `incompatible` · `pending-restart` · `error` (gagal load; pesan tercatat).

### 4.2 Resolusi saat startup

1. Baca modul bawaan yang dikemas (`modules/*/module.json`) + add-on terpasang
   (`addons.json`) + template aktif (`basic`/`studio`/custom) + override pengguna
   (`preferences.json`: `modules.enabled/disabled`).
2. Hitung set aktif = (modul template ∪ override enable) − override disable; validasi
   dependency + `requires.rona` + platform.
3. Untuk tiap modul aktif: panggil `init()` lalu `register(ModuleContext&)` **sebelum**
   panel/UI dibangun; untuk modul non-aktif: **jangan panggil init/register**, jangan
   buat resource, jangan panggil kode modul sama sekali.
4. Template resolver menyiapkan layout/panel/menu/shortcut/role sesuai template + modul
   yang benar-benar aktif.

**Catatan kemasan v0.3.0:** modul bawaan boleh masih statically linked dalam executable
tetapi **wajib tidak diregistrasi/diinisialisasi** saat non-aktif (tidak ada node, panel,
command, thread, resource). Target jangka panjang (v0.4+): paket modul bawaan dimuat lewat
loader/ABI yang sama dengan add-on. Yang penting: kontrak & perilaku observable sama.

---

## 5. Kontrak registrasi (`ModuleContext`)

Modul tidak menerima pointer `MainWindow`; hanya `ModuleContext` generik:

```cpp
struct ModuleContext {
  void registerNodeType(const NodeTypeSpec&, NodeEvaluator evaluator);
  void registerEffect(const EffectSpec&);              // efek GPU / FX chain
  void registerView(const ViewSpec&, ViewFactory);     // view template untuk panel
  void registerPanel(const PanelTemplate&);            // panel published via Container data.panel
  void registerCommand(const CommandSpec&, CommandHandler);
  void registerSettings(const SettingsSpec&);          // schema untuk Preferences
  void registerTemplateContribution(const TemplateSpec&);
  void registerProjectData(const char* key, PresenceDetector, DataPreserver);
  void unregisterAll(ModuleId);                        // dipanggil loader saat disable
};
```

- **Panel**: modul menyediakan View Template (`view: "timeline.arrange"` dsb.) dan
  template panel; panel tetap dibangun lewat Container `data.panel` → PanelRegistry →
  PanelHost. Tidak ada `makePanelDock` baru di `main_window.cpp`.
- **Command**: semua aksi modul lewat Command Registry (UI, shortcut, MCP, palette).
  Saat modul non-aktif, command-nya tidak terdaftar/tidak ditemukan.
- **Settings**: schema modul muncul di `Preferences → Modules` (dan tab terkait bila ada);
  tab advanced hanya tampil bila modulnya aktif.
- **Project data**: modul mendeklarasikan key data proyeknya; loader dapat mendeteksi
  `requires` tanpa memanggil kode modul (detektor ringan yang aman saat modul off).

---

## 6. Hot enable / disable (tanpa restart)

### 6.1 Enable

1. Validasi dependency + kompatibilitas + izin (add-on).
2. Status `enabling` → `init()` (inisialisasi lazy; untuk engine: buat device/resource
   saat pertama dipakai) → `register(context)`.
3. Refresh UI generik: node palette & kategori, daftar efek, `View → Panels`, menu
   kontribusi modul, command registry, Preferences tabs, shortcut map, template state.
4. Status `enabled`; layout tetap dihormati (panel yang belum pernah tampil default
   hidden, kecuali template mengaturnya).
5. Jika `hotToggle:false`: status `pending-restart`, UI memberi tahu "aktif setelah
   RONA dijalankan ulang"; tidak ada perubahan runtime.

### 6.2 Disable

1. Cek pemakaian: modul sedang aktif (mis. Timeline playing, panel terlihat, editor
   terbuka) → minta konfirmasi atau hentikan dulu dengan aman.
2. Modul harus menangani `deactivate()`: stop timer/thread/playback, lepas resource GPU,
   simpan state preferensi yang perlu; loader memanggil `unregisterAll(moduleId)`.
3. Refresh UI generik → node/effect/panel/command/menu/preferences/shortcut modul hilang.
4. **Data project tidak dihapus**: bila project memakai modul, data tetap utuh di memori
   & saat save (`DataPreserver`); UI menampilkan notice bahwa bagian tersebut sedang
   non-aktif dan akan kembali saat modul diaktifkan.
5. `hotToggle:false` → `pending-restart` (berlaku setelah restart).
6. Gagal disable/teardown → status `error`, resource dibersihkan sebisanya; jangan crash.

### 6.3 Batasan & pengecualian restart

`hotToggle:false` hanya boleh untuk alasan teknis nyata, misalnya:
- engine/host yang harus mengikat API/flag/host proses saat startup (mis. backend GPU
  tertentu atau sidecar dengan environment khusus);
- library yang tidak aman di-unload/di-reload dalam proses.

Target v0.3.0: `midi`, `timeline`, `node-editor`, `fx-advanced`, `control` **hot**;
`engine3d` diupayakan hot (inisialisasi D3D11/Metal lazy saat node 3D pertama dipakai).
Bila spike membuktikan `engine3d` butuh restart pada salah satu OS, set `hotToggle:false`
+ `restartReason` dan catat di dokumen ini. Add-on `native` boleh `hotToggle:false`.

### 6.4 Data & UI saat modul non-aktif

- Node type modul non-aktif tidak dikenali graph runtime → ketika project dibuka tanpa
  modul, data node tetap disimpan mentah dan **tidak dijalankan**; saat modul aktif,
  graph dikompilasi dan berjalan kembali.
- `requires.modules` dideteksi dari key data/project (mis. `timelinePages`, graph node
  3D/MIDI, panel published modul) tanpa mengeksekusi kode modul non-aktif.
- Dialog: **Aktifkan (hot)** · **Aktifkan & Restart** (bila perlu) · **Install Add-on** ·
  **Buka tanpa aktivasi** (data aman, tidak ditampilkan).

---

## 7. App Template

`templates/basic.json` (default) dan `templates/studio.json`:

```json
{
  "id": "basic",
  "name": "Basic VJ",
  "enabledModules": [],                 // selain core
  "disabledModules": ["midi","timeline","node-editor","engine3d","fx-advanced","control"],
  "layout": "workspace/default-layout.json",
  "menus": "template/basic-menus.json",
  "role": "basic"
}
```

- `basic`: core saja → panel/menu/shortcut inti (lihat `v1-basic-template.md`).
- `studio`: semua modul bawaan aktif; layout lengkap.
- Template bisa diganti kapan saja; mengganti template = mengubah set modul aktif +
  layout/menu; tidak perlu reinstal. Custom template disimpan di preferensi/pengguna.
- Onboarding pertama: **Opsi A** (lihat `v1-basic-template.md`).

---

## 8. Struktur kode & kemasan (usulan)

```text
src/modules/
├── module_manifest.h        # parser module.json (headless, tanpa Qt)
├── module_registry.{h,cpp}  # status, dependency, resolusi template, hot-toggle
├── module_context.h         # ModuleContext (registry generik)
├── core/...                 # core.session, core.media, core.fx, core.output, core.project, core.update, core.help
├── midi/                    # modul midi (dipindah dari nodes/modules/midi, dll.)
├── timeline/                # TimelinePlayback, TimelinePanel, timeline_commands, dsb.
├── node_editor/             # NodeEditorWindow, editor/registry yang dapat dimatikan
├── engine3d/                # engine3d + node 3D
├── fx_advanced/             # efek lanjutan (dipisah dari core.fx)
└── control/                 # Dashboard, OSC/Resolume Link, MCP server, modulasi lanjutan

modules/                     # manifest + paket modul bawaan (dibundel saat packaging)
├── core.session/module.json ... (atau satu manifest gabungan)
├── timeline/module.json
├── midi/module.json
├── node-editor/module.json
├── engine3d/module.json
├── fx-advanced/module.json
└── control/module.json
templates/
├── basic.json
└── studio.json
```

- `module_manifest`/`module_registry` **headless** (tanpa Qt/OBS) → bisa diuji di
  `rona-tests`; `ModuleContext` diimplementasikan kernel dengan registry yang sudah ada
  (NodeRegistry, EffectCatalog, CommandRegistry, PanelRegistry, SettingsRegistry).
- **Tidak boleh** ada include langsung dari modul ke `main_window.h`; modul hanya tahu
  `ModuleContext` + domain/core service lewat antarmuka sempit.

---

## 9. Pengujian & definition of done

**Unit/headless (`rona-tests`):**
- parse manifest & validasi schema; resolusi dependency; konflik enable/disable;
  template → set modul; `requires` detection tanpa memanggil modul non-aktif;
  registry kontribusi (register/unregister idempoten).

**Integration:**
- startup `basic`: enam modul advanced tidak `init`/`register` (dites via spy/hook);
  tidak ada node/panel/command/effect advanced yang muncul.
- hot-toggle on/off berulang ≥5× untuk `midi`, `timeline`, `node-editor`, `fx-advanced`,
  `control` (dan `engine3d` bila hot) tanpa restart: UI refresh benar, command hilang/muncul,
  palette/efek/View→Panels berubah, tidak ada leak thread/memori/GPU; startup/idle sama
  seperti sebelumnya saat modul off.
- project berisi data modul non-aktif: buka → peringatan → aktifkan → data kembali utuh;
  save saat non-aktif tidak menghilangkan data; test undo/redo.
- template switch `basic` ↔ `studio` tanpa restart; layout/template restore.
- `hardcode-guard`: shell tidak menyebut id/nama modul; budget `main_window.cpp`.

**Bukti rilis v0.3.0:** fresh-install audit (screenshot/log) untuk `basic` dan `studio`
di macOS + Windows, checklist `docs/roadmap-master.md` §3.3.
