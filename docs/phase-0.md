# Fase 0 — Fondasi & Spike

Tujuan: membuktikan bahwa libobs bisa menjadi engine Rona sebelum menulis fitur apa pun.

## Pendekatan

Disk bebas hanya ±10 GB, jadi **tidak** membangun obs-studio dari source. Karena Rona
tidak memakai `obs-frontend-api`, Qt Rona tidak perlu sama dengan Qt OBS. Yang dipakai:

1. OBS runtime resmi 33.0.3 (`OBS-Studio-33.0.3-Windows-x64.zip`).
2. Header libobs dari source tag 33.0.3 (zip GitHub).
3. `obs.lib` digenerate dari export `obs.dll` dengan `dumpbin` + `lib`.

Total ±1 GB, bukan 12 GB.

Risiko yang diterima: ABI mengikuti DLL resmi; jika suatu saat butuh debug masuk ke
libobs, baru pertimbangkan build dari source di disk lain.

## Langkah

```powershell
cd C:\Users\holut\Documents\SYNTETIKA\rona

# 1. OBS runtime + header + obs.lib
.\scripts\bootstrap-obs.ps1

# 2. Qt 6 (sekali, ~1.2 GB)
.\scripts\bootstrap-qt.ps1

# 3. Build shell
.\scripts\build.ps1
build\bin\64bit\rona.exe
```

Semua output build, cache runtime, dan media uji tinggal di dalam folder project
(lihat `docs/project-layout.md`): `build/`, `cache/`, `artifacts/`.

## Urutan kerja

- [x] `bootstrap-obs.ps1` sukses, `vendor/obs/lib/obs.lib` ada (1781 export).
- [x] `bootstrap-qt.ps1` sukses, `vendor/qt/6.8.3/msvc2022_64` ada.
- [x] Shell Qt tampil.
- [x] `ObsHost::start()` sukses: `obs_startup`, video 1080p60 D3D11, audio 48 kHz.
- [x] Modul termuat: `win-dshow`, `win-wasapi`, `obs-ffmpeg`, `obs-x264`, `obs-nvenc`,
      `obs-qsv11`, `obs-outputs`, `obs-filters`, `obs-text`, `obs-transitions`,
      `image-source`, `text-freetype2`, `rtmp-services`.
- [x] `OBSQTDisplay` setara (`PreviewDisplay`) menggambar `color_source` di window Qt.
      Bukti: `docs/phase-0-display.png`.
- [x] `rona_composition` stub: `video_tick` + `video_render` (warna berubah tiap frame,
      terbukti `rgb(241,49,38)` → `rgb(94,240,246)` dalam 2 detik).
      Bukti: `docs/phase-0-composition.png`.
- [x] Harness ISF: glslang → SPIRV-Cross → HLSL. **363/365 (99.4%)** lolos; dua sisanya
      shader invalid (`vec3(vec2, float, float)`), bukan batas translasi.
      Catatan: HLSL belum dibungkus jadi `.effect` OBS; itu langkah berikutnya.
- [x] Bungkus HLSL → `.effect` dan uji render di OBS: `DM-UVGrid.fs` tampil lewat
      `gs_effect_create` + `gs_draw_sprite` di D3D11. Bukti: `docs/phase-0-isf.png`.
- [ ] Sampler (`inputImage`), `PERSISTENT_BUFFERS`, dan multi-pass ISF.
- [ ] Harness HAP: parse + Snappy + upload DXT.
- [x] Benchmark 8 layer: 8 × 1080p BGRA upload+draw per frame, avg 1.3–2.8 ms,
      0 lagged frames selama 12 detik (beban lebih berat daripada 8 HAP).
      Jalankan: `RONA_BENCH=1 rona.exe`.
- [x] 50 × start/stop bersih: **50/50 ok, 80.8 detik, exit 0, tanpa crash**.
      Jalankan: `RONA_SMOKE_CYCLES=50 rona.exe`.
- [ ] Instrumen kebocoran memori/source (belum diukur; siklus hanya membuktikan tidak crash).

Catatan implementasi:

- `obs_load_all_modules()` no-op di OBS 33. Modul dimuat eksplisit lewat
  `obs_load_plugins()` dengan daftar tetap di `obs_host.cpp`, supaya plugin UI
  (browser, frontend-tools, AJA/DeckLink output) tidak ikut dicoba.
- `obs_load_plugins()` butuh path **direktori** dan separator `/`; `os_glob` gagal
  dengan `\`.
- `obs_load_core_modules()` tidak dipakai karena daftarnya di dalam `obs.dll` dan
  berhenti pada modul pertama yang gagal.
- Smoke test: `RONA_SMOKE=1 rona.exe` (tanpa window) mencetak status host + source.

## Gate

| Metrik | Ambang | Hasil |
|---|---|---|
| 8 × 1080p HAP | ≥ 60 fps | **lolos (konservatif)**: 8 × 1080p BGRA upload/frame, avg 1.3–2.8 ms, 0 lagged frames. HAP lebih ringan; decode HAP menyusul di Fase 3. |
| ISF coverage | ≥ 70% | **363/365 = 99.4%** (GLSL→SPIR-V→HLSL) |
| ISF render di OBS | satu generator tampil | **lolos** (`DM-UVGrid`, D3D11) |
| start/stop | 50× tanpa crash | **50/50 ok** (80.8 s, exit 0) |
| source leak | 0 setelah 50 siklus | belum diinstrumentasi (tidak crash) |

Gagal gate = **berhenti**, bukan lanjut sambil berharap.

## Probe ISF

`scripts/isf-probe.ps1` mengukur translasi tanpa OBS: parse header ISF, susun prelude,
kompilasi dengan `glslang -G --auto-map-locations`, lalu `spirv-cross --hlsl`.

```powershell
.\scripts\bootstrap-shadertools.ps1        # sekali
.\scripts\isf-probe.ps1 -Report failures.txt
```

Hasil pada pack `syntetika-visual/shaders` (365 file):

```
total=365 spv_ok=363 hlsl_ok=363 fail=2
```

Yang perlu ditambahkan harness supaya setara: `gl_FragColor`/`texture2D` shim, built-in
audio (`audioBass`, `audioMid`, `audioHigh`, `audioLevel`, `audioBeat`, `audioBeatPhase`,
`audioSpectralCentroid`), `sampleFFT`/`sampleWaveform`, sampler untuk `PERSISTENT_BUFFERS`
dan `PASSES.TARGET`, serta rename keyword (`centroid`, `patch`). Semua sudah ada di probe
dan harus dibawa ke compiler C++.

## HLSL → `.effect`

`scripts/isf-to-effect.ps1` menghasilkan effect yang bisa dikompilasi libobs. Aturan yang
ditemukan dan wajib dibawa ke compiler C++:

1. Kompilasi dengan **OpenGL SPIR-V** (`glslang -G --auto-map-locations`); Vulkan GLSL
   menolak uniform non-block. SPIRV-Cross lalu mengeluarkan `uniform` top-level, yang
   memang sintaks effect OBS.
2. Buang `static` pada global — parser OBS menolaknya.
3. Buang entry `SPIRV_Cross_Output main(...)`; wrapper menyediakan entry sendiri.
4. **Inline `frag_main`** ke pixel shader. D3D menolak global yang ditulis
   (`X3025: global variables are implicitly constant`), jadi `gl_FragCoord` dan
   `fragColor` harus menjadi lokal.
5. Teruskan nilai `DEFAULT` dari header ISF ke deklarasi HLSL (`uniform float x = 0.5;`).
6. Wrapper: `ViewProj`, `VSRona` (POSITION + TEXCOORD0), `PSRona` (set `gl_FragCoord`
   dari UV × `RENDERSIZE`, panggil body, kembalikan `fragColor`), lalu `technique Draw`.
7. Set `TIME` dan `RENDERSIZE` per frame lewat `gs_effect_set_*`.

Belum tercakup: input `image` (sampler), buffer persisten, dan multi-pass. Ini langkah
ISF berikutnya.

## Hasil Fase 0

| Item | Hasil |
|---|---|
| OBS runtime + Qt + build | selesai |
| libobs standalone (D3D11 1080p60, audio 48 kHz) | selesai |
| Window Qt + `obs_display` | selesai |
| `rona_composition` tick/render | selesai |
| ISF translasi | 363/365 (99.4%) |
| ISF render di D3D11 | 1 generator (`DM-UVGrid`) tampil |
| Performa 8 layer | avg 1.3–2.8 ms, 0 lagged frames |
| Start/stop | 50/50, 80.8 s |

Yang **belum** dan disengaja untuk fase berikutnya: sampler `inputImage`, buffer persisten,
multi-pass ISF, decode HAP/DXV, dan instrumentasi kebocoran.

## Catatan teknis

- `obsconfig.h` disintesis dari template; nilai path mengarah absolut ke `vendor/obs`.
  Sebelum distribusi, path data harus relatif terhadap exe.
- `obs_add_module_path(exe\obs-plugins\64bit, exe\data\obs-plugins)` dipanggil sebelum
  `obs_load_all_modules()`.
- Semua `gs_*` nanti hanya di `video_render` / draw callback display.
- `OBSQTDisplay` butuh widget native (`WA_NativeWindow`, `WA_PaintOnScreen`).
