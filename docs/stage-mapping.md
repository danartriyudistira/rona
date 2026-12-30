# Rona Stage Mapping

Rona Stage Mapping adalah modul display management & video mapping di dalam repository
`rona` (`packages/stage-mapping`). Alur 3 tab mengikuti pipeline:

```
RONA Composition / Dummy / Spout
        ▼
[Tab Stage]   Stage Composition — canvas & layer/instance sendiri
        ▼
[Tab Input]   Input Selection — slice memilih region dari raster Stage
        ▼
[Tab Output]  Output Transformation — warp/mask/blend ke raster Screen
        ▼
Display / Spout / NDI / Virtual Output
```

Saat project baru dibuka, Stage **kosong** (tidak ada layer/source dummy bawaan). Tersedia
dua centang input default di toolbar:
- **Rona (default)** *(aktif saat project baru dan default untuk `.rsm` lama tanpa field ini)*
  — input RONA Output via shared-memory IPC; gambar di-**stretch** mengikuti ukuran canvas
  Stage bila aspect/resolusi berbeda. User **uncheck Rona** bila ingin memakai
  **+ Add Source** (Spout/NDI/Media/Web/Rona). Agar RONA mengirim output, aktifkan
  **Edit → Settings → Video → Output to Stage** (di atas Spout2/Syphon); receiver Rona di
  Stage Mapping (standalone maupun Advanced Display) langsung menangkap frame tersebut.
- **Test Card (Dummy)** — test card bawaan untuk kondisi belum ada source.
Keduanya saling eksklusif (mencentang salah satu mematikan yang lain). Saat tidak ada
source dan Rona belum running, Stage menampilkan background kosong dengan status
"waiting for RONA Output".

Source nyata: **Spout** via SpoutDX; **NDI** via runtime NDI dinamis; **Media (Video/Image)**
via FFmpeg/Qt image; **Web** via HTTP snapshot/MJPEG; **Rona** via shared-memory IPC.

## 1. Mode Instalasi

| Mode | Target build | Cara jalan |
|---|---|---|
| **Standalone Mode** | `rona-stage-mapping` (`build/bin/64bit/rona-stage-mapping.exe`) | Jalan mandiri tanpa RONA |
| **Bundled Installer** | `rona` + `rona-stage-mapping` | `package-release.ps1` menyalin seluruh `bin/64bit`; `Rona.iss` menambah shortcut **Rona Stage Mapping** |
| **Embedded / Advanced Display** | `rona-stage-embedded` | RONA: **Output → Advanced Display...** memakai editor/tabs yang sama dan menyimpan referensi `.rsm` di `.rona` |

Build standalone:

```powershell
cmake --build build-release --target rona-stage-mapping
.\build-release\bin\64bit\rona-stage-mapping.exe [--project show.rsm]
```

Tes:

```powershell
.\build-release\bin\64bit\rona-tests.exe "*rsm*"
.\build-release\bin\64bit\rona-tests.exe "*stage*"
```

## 2. Tiga Tab

### Tab **Stage** — Stage Composition (OBS-style Scenes)
- **Multiple Stage scenes**: combo **Stage** untuk switch antar Stage (seperti Scene OBS);
  tombol **Add Stage**, **Duplicate Stage**, **Delete Stage**; edit nama combo untuk rename
  Stage aktif. Setiap Stage punya canvas resolution, background, dan layer stack sendiri,
  berbagi source pool project.
- **Add Source** ada di **pojok kiri bawah di bawah daftar layer/source** (panel kiri,
  seperti workflow OBS); **Add Instance** dan **Delete Layer** berada tepat di bawahnya:
  klik **+ Add Source** → popup pilihan jenis source:
  - **Rona (default)** — Rona Output via shared memory IPC (`Local\RonaStageMapping_RonaOutput`);
    aktif saat RONA/Advanced Display mem-publish output.
  - **Spout** — menerima sender Spout asli via SpoutDX (daftar sender otomatis, atau nama
    manual; kosong = sender aktif).
  - **NDI** — menerima sumber NDI asli dengan memuat `Processing.NDI.Lib.x64.dll` (NDI
    runtime) secara dinamis; daftar sumber dideteksi otomatis. Jika runtime tidak ada,
    locator `shm:<channel>` tetap tersedia sebagai bridge.
  - **Media (Video/Image)** — file lokal: gambar via image loader Qt, video via decoder
    FFmpeg (loop playback, frame pacing mengikuti frame rate video).
  - **Web** — URL HTTP(S) gambar/snapshot (polling) atau stream **MJPEG**
    (`multipart/x-mixed-replace`) via Qt Network.
  Source baru otomatis ditambahkan sebagai layer di Stage aktif; source berikutnya
  ditempatkan cascade inset agar tidak saling menutupi.
- **Layer list (kiri)**: urutan atas = paling depan (OBS). **Drag layer ke atas/bawah**
  untuk reorder/swap stack (mengubah `zOrder`). **Klik kanan layer** → **Replace Source...**
  (ganti source layer dari pool project) atau **Duplicate Layer (Instance)** (duplikat layer
  dengan source sama) atau Delete Layer.
- **Menata source di canvas (workflow OBS)**:
  - Klik layer/source → muncul kotak transform dengan **8 handle** (4 sudut + 4 tengah sisi).
  - Drag badan kotak = pindah; drag handle = resize; **Shift + drag sudut** = jaga aspect
    ratio; **Alt + drag handle** = **Crop** sisi source (mengurangi piksel source, kotak
    menyusut ke dalam).
  - Panel **Stage Layer — Transform (OBS)**: Position X/Y (px canvas), Width/Height (px),
    Opacity, Rotation, Crop Left/Right/Top/Bottom (%), Blend, Visible; tombol cepat **Fit**,
    **Stretch**, **Center**, **Rotate 90°**, **Flip H**, **Reset Crop**.
  - Klik kanan layer: menu **Transform** (Fit/Stretch/Center/Rotate/Flip), **Crop** (Reset
    Crop), **Order** (Bring to Front/Forward, Send Backward/Back), **Replace Source...**,
    **Duplicate Layer (Instance)**, **Rename...**, **Delete Layer**.
  - Source baru dari **+ Add Source** ditempatkan di tengah canvas (80%) agar mudah
    diatur dengan transform/crop.
- **Add Instance**: menduplikasi source dari layer terpilih (atau source pertama) sebagai
  layar instance baru di Stage aktif; semua instance berbagi satu frame cache per source
  (`frameCopies = 0`).
- **Aspect ratio & auto-size**: pilih/tulis aspect ratio (`16:9`, `16:10`, `4:3`, `1:1`,
  `21:9`, `9:16`, atau desimal/rasio bebas seperti `1.777`). Cukup ubah **Width** atau
  **Height** salah satu; dimensi lainnya terisi otomatis mengikuti aspect ratio
  (mis. Height 1080 pada 16:9 → Width 1920; Height 720 → Width 1280).
- Sources: status `live`/`stale`/`disconnected` dan fallback `hold_last_frame`/`black`.
- Output tab ini: satu raster Stage aktif yang dipakai tab Input/Output.

### Tab **Input** — Input Selection (dari Stage)
- Kanvas menampilkan raster **Stage**; slice digambar di atasnya.
- Slice memilih region Stage: **Region Mode** Rect (`X/Y/Width/Height/Rotation`, kotak
  berputar digambar sesuai rotasi) atau Polygon (konversi dari rect lalu drag vertex di
  kanvas), input mask (preset/freeform polygon/bezier + invert), bypass/solo.
- **Take directly from Stage layer** + combo **Stage Layer**: routing langsung dari satu
  layer Stage yang dirender terisolasi (melewati komposisi/blend Stage), atau fallback ke
  raster Stage penuh bila layer tidak tersedia.
- Panel kiri: tree `Screens → Slices`, add screen/slice/delete.
- Interaksi kanvas: drag region/polygon, drag corner handle (termasuk rect berotasi),
  drag vertex polygon, numeric fields.

### Tab **Output** — Output Transformation + Screen
- Kanvas menampilkan raster **Screen** terpilih; overlay kalibrasi dipisah dari clean live
  output (`StageOutputWindow`).
- Slice output: placement X/Y/scale/rotation, perspective 4-corner (drag handle), warp mesh
  grid (linear / **Bezier** cubic patch atau Catmull-Rom, offset per node), output masks
  (polygon/bezier + invert), flip H/V, color correction RGB/brightness/contrast,
  **Soft Edge** (edge blend kiri/kanan/atas/bawah manual, atau **Auto Overlap** yang
  menghitung lebar fade dari overlap region Input antar-slice memakai kurva Paul Bourke
  dengan Power/Luminance/Gamma), black BG, is key.
  > Soft Edge auto-overlap & warp Bezier diadaptasi dari **openVJ** (GPL-3.0-or-later,
  > `openvj-core/src/output.rs`), lihat `THIRD_PARTY_NOTICES.md`.
- Screen: output type Display/Spout/NDI/Virtual Output, device/sender name, resolusi,
  enabled, opacity/brightness/contrast/RGB, delay 0–1000 ms (benar-benar menunda frame
  output window; screen disabled langsung dikosongkan/black), opacity diterapkan terakhir
  sehingga opacity 0 selalu hitam.
- Global toolbar: **Calibration Overlay** dan **Test Card (Dummy)** untuk input Stage.
- **Screen Patching (klik kanan Screen di daftar Screens→Slices)**: menu menampilkan
  **Virtual Output**, **Spout**, **NDI**, lalu daftar display fisik yang terdeteksi
  (**Display 1**, **Display 2**, dst beserta resolusi) dan **Refresh Displays**.
  - **Default output Screen adalah Virtual Output** (baik screen bawaan project baru maupun
  hasil **Add Screen**). Layar fisik hanya dipakai setelah user mem-patch lewat klik kanan
  → Display 1/Display 2/dst; Refresh Displays tidak membuat screen baru otomatis.
  - Memilih **Display N** menetapkan geometri/resolusi layar fisik itu ke screen; jika
    screen lain masih memakai display yang sama, screen tersebut otomatis dikembalikan
    ke Virtual Output (satu output fisik = satu screen).
  - **Spout/NDI** memakai nama screen sebagai nama sender default (bisa diedit di kolom
    Device / Sender).
  - Klik kanan juga tersedia di daftar Input dan Output.
- **Test Pattern per Screen (WATCHOUT-style, runtime-only)**: di panel Screen Output tab
  tersedia mode **None / Muted / White / Masked / Pattern** + toggle **Render Info Overlay**.
  - `None` output normal; `Muted` hitam (source/timeline tetap jalan); `White` field putih
    penuh melewati warp/mask (tetap terkena adjustment/white point layar); `Masked` field
    putih melalui warp/mask/soft-edge pipeline; `Pattern` alignment chart (grid
    high-frequency, major lines, center cross, lingkaran, diagonal, border) melalui
    pipeline penuh termasuk warp/mask/soft-edge.
  - Mode diagnostik dan Render Info **tidak disimpan** di `.rsm` (reset ke None saat
    project dibuka ulang), sesuai perilaku WATCHOUT.
  - **Render Info Overlay** menampilkan nama display, resolusi, mode, dan **Draw FPS** rata-rata
    terukur di atas preview Screen dan jendela output (clean output).

## 3. Arsitektur Core

```
packages/stage-mapping/
  core/include/stage_mapping/
    types.h              SourceDef, LayerDef, ScreenDef, SliceDef{input,output}, MaskDef
    defaults.h           konstanta terpusat (canvas, clamp, IPC channel, preview/UI cadence)
    project.h            .rsm v2 JSON + migrasi v1, save atomik, resolve .rona
    source.h             shared-memory IPC, status/fallback, SourceRuntime
    compositor.h         renderStage -> renderScreen (Input + Output)
    projector_stacking.h stub Fase 2 + manual fine-tune lock
  core/src/              implementasi core headless
  qt/                    StageEditorWidget (3 tab), StageCanvasWidget, StageOutputWindow
  platform/              SpoutReceiver
  embedded/              StageMappingDialog (Advanced Display)
  app/                   standalone main
  tests/                 Catch2
```

Pipeline renderer:
1. `StageCompositor::renderStage(project, sources)` → raster Stage.
2. `StageCompositor::renderScreen(project, stageRaster, screen, calibration)`:
   - Output pixel UV → output masks → inverse placement transform → inverse perspective
     homography → local slice UV.
   - Input mask → mesh offset → flip → Input Selection region/polygon → sample Stage raster.
   - Color correction, is key, edge blend, composite ke raster Screen.
   - `applyScreenAdjustments` (opacity/brightness/contrast/RGB).
   - `calibration=true` menggambar grid/outline/mesh; `false` = clean output.

## 4. Kontrak `.rsm` v3

JSON `format: "rona-stage-mapping"`, `formatVersion: 3`:

- `settings`: `showCalibration`, `holdLastFrameOnExit`
- `sources[]`: shared source pool (`id`, `name`, `kind`, `locator`, `fallback`,
  `staleTimeoutMs`, `enabled`)
- `stages[]`: OBS-style scenes — `id`, `name`, `width`, `height`, `background`,
  `layers[]` (`id`, `name`, `sourceId`, `zOrder`, `opacity`, `blend`, `dest`, `rotationDeg`,
  `visible`)
- `activeStageId`: Stage yang sedang aktif
- `screens[]`: `id`, `name`, `index`, geometry, `enabled`, `primary`,
  `output{type,name}`, `adjustments{opacity,brightness,contrast,r,g,b}`, `delayMs`
- `slices[]`: `id`, `name`, `screenId`, `zOrder`, `enabled`
  - `input`: `mode` (`rect`/`polygon`), `region`, `polygon`, `rotationDeg`,
    `mask{enabled,invert,bezier,points}`, `useStageLayer`, `stageLayerId`, `bypass`, `solo`
  - `output`: `x`, `y`, `scaleX`, `scaleY`, `rotationDeg`, `perspective[4]`,
    `mesh{cols,rows,offsets}`, `masks[]`, `flipH`, `flipV`,
    `color{brightness,contrast,r,g,b}`, `blend{left,right,top,bottom,gamma,power,luminance}`,
    `blackBg`, `isKey`
- `projectorStacking`: kontrak Fase 2
- `nextId`

Dokumen lama tetap bisa dibaca dan otomatis dimigrasikan ke v3:
- **v2**: `stage` tunggal → `stages[0]` (sources/settings lama dipindahkan ke top-level),
  slice `input`/`output` tetap.
- **v1**: `canvas`/`displays`/slice `quad` → satu Stage, `quad` → region polygon Input,
  `mesh`/`blend` → Output.

Referensi `.rona`: field aditif `stage_mapping{project, advanced_display, auto_connect}` di
`Composition`; path relatif `.rsm` di-resolve terhadap folder `.rona`.

Preferensi global `video.stageOutputEnabled` (`preferences.json`) mengaktifkan **Output to
Stage** di RONA: frame program dikirim lewat shared-memory channel Rona Output dan diterima
oleh Stage Mapping tanpa perlu membuka Advanced Display.

## 5. Fase 2 (Stub)
`ProjectorStackingConfig` + manual fine-tune/lock round-trip di `.rsm`;
`autoAlignProjectorStack()` mengembalikan `implemented=false`.

## 5b. GPU Pipeline (libobs / arsitektur RONA)

Stage Mapping memakai pipeline GPU milik RONA (libobs) untuk Stage, Input Selection, dan
Output Transformation. `StageCompositor` CPU di `rona-stage-core` tetap ada sebagai
referensi headless untuk unit test/self-test parity dan fallback UI saat GPU tidak
tersedia.

- **Adapter GPU** ada di `packages/stage-mapping/gpu/`:
  - `stage_gpu_host` — memakai `rona::ObsHost` yang sama dengan RONA (target `rona-obs-host`).
    Di embedded Advanced Display, libobs RONA yang sudah berjalan langsung dipakai; di
    standalone, `rona-stage-mapping` men-start `ObsHost` sendiri (runtime OBS ikut di-stage
    oleh CMake untuk Windows D3D11 dan macOS Metal).
  - `stage_gpu_display` — `obs_display` pada HWND/NSView native Qt (pola yang sama dengan
    `PreviewDisplay` RONA); callback gambar berjalan di graphics thread libobs.
  - `stage_gpu_renderer` — mengubah snapshot `StageProject` menjadi pass `gs_effect`:
    - Stage: `gs_texrender_t` ping-pong; tiap layer di-draw quad penuh dengan shader
      transform (posisi, rotasi, crop, flip, opacity, blend Normal/Add/Multiply/Screen).
    - Screen: pass per slice mengeksekusi output mask, inverse placement + rotasi,
      homografi perspektif, input mask, warp mesh (LUT float tekstur), flip, mapping
      region/polygon Input, color correction, is-key, soft-edge Bourke, lalu screen
      adjustments. Test pattern None/Muted/White/Masked/Pattern dan delay queue per screen
      juga dirender di GPU.
    - Mask/polygon validity/warp LUT di-bake sekali dan di-cache per hash; homografi
      dihitung di `rona-stage-core` (helper geometri yang sama dengan CPU).
- **Presentasi**: kanvas Stage/Input/Output dan `StageOutputWindow` menjadi native libobs
  display (tanpa readback piksel). Gizmo/handle/kalibrasi/Render Info digambar Qt sebagai
  tekstur overlay transparan lalu dikomposisikan GPU di atas texture scene.
- **Interaksi**: drag transform hanya mengubah model + revision scene + overlay; tidak ada
  render raster CPU di UI thread. Render berjalan di graphics thread libobs dan di-cache
  per revision scene/screen. Snapshot scene hanya di-publish ulang bila isi project/frame
  berubah (hash), sehingga cache revision tidak churn tiap tick. Outline/handle layer
  mengikuti rotasi source; tahan **Shift** saat scale corner/edge untuk mengunci aspect
  ratio (berlaku juga untuk layer terotasi).
- **Fallback**: `RONA_STAGE_GPU=0`, build tanpa libobs, atau kegagalan start runtime OBS
  membuat editor kembali memakai `StageCompositor` CPU (summary `[CPU]` vs
  `[GPU libobs]`).
- **Diagnostik parity**: `rona-stage-mapping.exe --gpu-selftest <folder>` merender scene uji
  di CPU (core) dan GPU, menulis `report.txt` + PNG (`cpu_screen.png`, `gpu_screen.png`,
  mode `gpu_mode_*.png`). Scene uji dengan mask, perspektif, mesh, polygon, soft-edge, blend,
  dan screen adjustments menghasilkan mean absolute difference ±0.3/255 dan mean selisih
  mode Muted/White 0.

## 6. Uji Manual

1. **Standalone tanpa RONA**: jalankan `rona-stage-mapping.exe`; tab Stage menampilkan
   Dummy Pattern; tab Input memilih region Stage; tab Output menampilkan Screen; Open Output
   Window menampilkan clean output.
2. **Stage layout**: ubah canvas size, Add Source Spout (isi sender) / Add Instance;
   cek summary `instances > unique sources` dan `frameCopies == 0`.
3. **Input Selection**: pilih slice di list/kanvas, drag region/corner atau ubah X/Y/W/H/
   rotasi, coba Region Mode Polygon + drag vertex, aktifkan Take directly from Stage layer
   pilih layer, terapkan Input Mask Circle + Invert, cek preview Stage/Output.
   Semua drag (layer/frame/handle, slice region/polygon, perspektif) harus mengikuti kursor
   tanpa menunggu render CPU; summary menampilkan `[GPU libobs]`.
4. **Output Transformation**: drag corner perspektif di kanvas Output, ubah edge blend /
   auto overlap, warp mesh/Bezier, flip, color correction, output mask, screen delay dan
   enabled; toggle Calibration Overlay vs clean window; toggle Test Card untuk alignment.
5. **Multi-screen**: Add Screen, set type Virtual/Spout/NDI/Display, Add Slice, pilih region
   Stage berbeda; Save `.rsm`, tutup, buka lagi → semua field round-trip.
6. **Migrasi**: buka `.rsm` v1 lama → tampil di 3 tab dan tersimpan sebagai v3.
7. **Transform Stage**: layer dengan rotasi menampilkan garis tepi + 8 handle mengikuti
   rotasi source; tahan **Shift** saat drag corner/edge → aspect ratio tetap terkunci.
   Summary menampilkan `[GPU libobs]`.
8. **Fallback CPU**: jalankan standalone dengan `RONA_STAGE_GPU=0` (PowerShell:
   `$env:RONA_STAGE_GPU="0"`); summary `[CPU]` dan semua fitur tetap berfungsi.
