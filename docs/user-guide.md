# RONA — Panduan Pengguna Singkat

Panduan ini untuk pengguna yang baru pertama kali menjalankan RONA (Early Alpha).
RONA ? Live VJ Mixer ? menggabungkan clip grid, monitor preview &
program, Node Editor, efek, audio, MIDI, dan output layar/Spout.

## Kebutuhan sistem

- Windows 10/11 64-bit.
- Build Release resmi saat ini memakai optimasi AVX2; gunakan CPU Intel/AMD yang
  mendukung AVX2 (mis. Intel Core generasi 4 ke atas / AMD Ryzen).
- RAM minimal 8 GB (16 GB disarankan, terutama jika memakai source Website/browser).
- GPU dengan driver D3D11 (Intel UHD/AMD/NVIDIA).
- Spout2 bersifat opsional untuk mengirim output ke aplikasi lain.

## Menjalankan

- **Rilis portable:** ekstrak folder RONA, lalu jalankan `rona.exe`.
- **Dari source:** lihat bagian Build di `README.md` (`scripts/build.ps1` untuk Windows,
  `scripts/build-macos.sh Debug` untuk macOS), lalu jalankan `run-rona.cmd` /
  `build\bin\64bit\rona.exe` di Windows, atau double-click `run-rona.command`
  (menjalankan `build/bin/rona` dengan cache `./cache`) di macOS.
- Saat pertama kali membuka, RONA menampilkan splash screen dan memeriksa update dari
  GitHub. Jika tidak ada koneksi, aplikasi tetap bisa dipakai.

## Layar utama

- **Layer Control (kiri):** grid clip per layer dan kolom. Klik header kolom untuk
  men-trigger seluruh layer pada kolom tersebut; klik cell thumbnail untuk trigger satu
  clip; klik cell kosong untuk meng-eject layer yang sedang aktif. Tampilan Layer Control
  bisa diatur lewat `View -> Layer Control Display`: toggle `Show Sliders (M/A/V)`,
  `Show X/B/S + Blend/Name/Lock` (kontrol kiri), dan `Show Monitor/SYNC/Transport/Transition`
  (kontrol kanan), plus preset `Full`, `Sliders + X/B/S/Blend`, `Cells + Sliders Only`,
  `Cells + Controls Only`, dan `Cells Only`. `CLEAR ALL` dan `MASTER` tetap di header corner
  dengan ukuran adaptif; crossfader A/B ada di sisi paling kiri deck bar (`A [crossfader] B -> deck tabs / +`); setiap tombol deck selebar satu kolom (88 px) sehingga Deck N sejajar dengan Column N.
  Preset `Cells Only` menyembunyikan strip layer, kontrol corner, dan crossfader A/B;
  column header dan deck bar (deck tabs + tombol `+`) tetap tampil. Preferensi disimpan di
  `layout.ini`.
- **Preview & Program Monitor (kanan):** Preview menampilkan clip terpilih/terakhir;
  Program/Composition menampilkan output komposisi.
- **Clip panel (bawah):** editor untuk clip terpilih (transport, trim, cue, audio, video,
  transform, effect).
- **Node Editor:** buka lewat klik kanan cell → `Edit Nodes...` untuk semua clip media
  video/audio dan MIDI (otomatis punya ClipGraph), atau `Open Node Editor...` untuk clip
  Nodes. Double-click thumbnail cell juga membuka Node Editor. Warp/Audio Editor dan MIDI
  Clip Panel sekarang adalah editor cepat untuk node `media.audio` dan `midi_clip` di
  dalam graph clip yang sama.
- **Browser Sources / Effects / Files:** panel kanan untuk menambah source, efek, dan file
  media.

## Alur cepat pertama

1. Drag file video/audio/image ke cell kosong, atau klik kanan cell → `Add source`.
   Drag file `.glb` / `.gltf` ke cell (dari panel **Files** atau Finder/Explorer) untuk
   langsung membuat clip **node composition 3D**: `gltf_mesh → geo3d → camera3d + 2 light3d
   + environment → render3d → transform → output` (material glTF tersambung, background
   transparan secara default, slider **3D Object** position/rotation/scale otomatis tampil
   di Clip > Parameters, tombol **Open Camera View...** dan **Open Light Editor...** aktif di
   Clip panel untuk clip yang memiliki node `camera3d` / `light3d`). Double-click file `.glb`/`.gltf` di
   panel Files juga menambahkan clip 3D ke sel kosong berikutnya.
2. Klik thumbnail cell untuk trigger clip. Output muncul di Program monitor.
3. Klik header kolom untuk trigger semua layer pada kolom itu.
4. Tekan `1`–`9` untuk trigger kolom 1–9 lewat keyboard.
5. Save project lewat `File > Save` menjadi file `.rona`.
6. `File > Open...` untuk membuka project (mis. `Project\Rona Demo V020.rona`, yang juga
   otomatis dibuka sebagai project default saat instalasi baru).

## Live vs Studio

- **Live:** perubahan langsung mengikuti output/komposisi.
- **Studio:** program memakai snapshot; tekan `Take` (`Ctrl+Enter`) untuk mengirim
  preview/program ke output. Gunakan Studio jika ingin menyiapkan perubahan dulu.

## Audio

- Buka `Settings/Preferences` (`Ctrl+,`) untuk memilih device output/monitoring dan
  mengatur backend audio.
- Gunakan tombol `M` (mute), `A` (solo/audio), dan fader layer di Layer Strip.
- Di Clip panel, atur `Volume`, `Sample Gain`, dan `Pan`.
- Di editor **Audio Clip**, saat waveform di-zoom, **klik-tengah lalu drag kiri/kanan**
  untuk pan horizontal (konten mengikuti cursor); scrollbar horizontal dan ruler ikut
  bergerak. Shift+wheel juga pan, wheel biasa zoom di posisi cursor.
- Jika clip tidak berbunyi: cek mute layer/clip, volume `-60 dB`, device monitoring, dan
  file log audio di `%LOCALAPPDATA%\Rona\Cache\logs\audio.log`.
- Di editor **Audio Clip**, BPM Snap memakai **Auto** sebagai default: trim In/Out di mode Sample dan bracket loop di mode Warp men-snap ke grid yang sedang terlihat di ruler editor (mengikuti zoom/scroll dan peta marker warp). Pilih nilai tetap (1/32 beat s/d 1 bar) untuk mengunci grid. BPM Snap di panel Clip tetap memakai grid tetap terpisah.

## Warp & loop on-beat

Saat **Warp** diaktifkan pada clip (panel Audio Clip -> Warp -> Enable Warp):

- Clock clip otomatis terkunci ke **BPM** proyek; Speed dan Multiplier tidak dipakai.
- Durasi dan trim mengikuti beat: **1 bar = 4 beat (4/4)**.
- Pilih **Loop** cycle: Whole window, 1/4 bar (1 beat), 1/2 bar (2 beat), 1 bar (4 beat),
  2 bar (8 beat), 4 bar (16 beat), atau 8 bar (32 beat).
- Start loop selalu di-snap ke whole beat dan panjang loop selalu kelipatan beat, sehingga
  setiap putaran loop selalu on-beat. Jika sisa marker tidak cukup, loop di-clamp ke jumlah
  whole beat yang tersedia.
- Nilai loop di panel Audio Clip dan panel Clip (Warp loop) tersinkron. Durasi tampil dalam
  bar/beat dan detik pada BPM proyek; mengubah BPM hanya mengubah kecepatan, jumlah beat
  loop tetap sama.
- Trim bracket di mode Warp ikut snap ke whole beat. Mode Play (Loop, Ping-Pong, Reverse)
  tetap berlaku di dalam window loop.
- Tombol Duration `/2` dan `x2` pada clip biasa mengubah speed (2x / 0.5x) tanpa memotong trim; pada clip Warp tombol ini nonaktif karena tempo dikunci ke BPM proyek.

## 3D Engine di Node Editor (PBR Lite)

RONA memiliki engine 3D mandiri (`rona-engine3d`) untuk modul 3D di Node Editor: Direct3D 11
di Windows dan Metal di macOS (Apple Silicon).
Engine ini bisa diaktifkan/dinonaktifkan lewat **Preferences > Features > Enable 3D Engine
(Node Editor 3D modules)**. Tab **Features** menggabungkan **Appearance** (tema),
**Core Foundation** (Audio & Video Mixer + Visual Effects, selalu aktif), toggle fitur
tambahan (**3D Engine**, **MIDI DAW**), dan area **Performance & Add-ons** untuk analisis
sistem serta add-on/plugin di masa depan:

- Saat **aktif**, kategori **3D** muncul di palette Node Editor dan node `render3d`
  merender scene dengan PBR-lite + hingga 8 direct light.
- Saat **nonaktif**, modul 3D disembunyikan dari palette (termasuk daftar Recent), drag-drop
  `.glb/.gltf` dan template 3D tidak menambah node, `gltf_mesh` tidak memuat file, dan
  `render3d` menjadi transparan; graph lama yang berisi node 3D tetap aman dibuka dan bisa
  diaktifkan lagi.

Modul 3D yang tersedia untuk tahap primitif ini:

- `3D Mesh Primitive` ? box, sphere, torus, plane, cylinder, cone, capsule, disc, grid.
- `3D glTF / GLB Mesh` (`gltf_mesh`) ? mesh dari file `.gltf` / `.glb` (embedded atau
  external image, PBR map, node hierarchy). Semua node instance dari mesh yang dipilih
  dirender dengan transform hierarki masing-masing. `Animation Clip` memilih animasi glTF
  (0 = clip pertama, -1 = rest pose) dan `Animation Speed` mengatur kecepatan playback
  (clock clip komposisi); animasi node TRS (`LINEAR`, `STEP`, `CUBICSPLINE`), skinning
  (`JOINTS_0`/`WEIGHTS_0`), dan morph targets (`weights`) didukung. Slider material
  langsung di node glTF: **Base Color Tint**, **Metallic**, **Roughness**, **Emission**,
  **Opacity**, **Normal Strength**, **Occlusion Strength**, **Use Texture**. Nilai
  default-nya netral (mewarisi nilai glTF); ubah slider untuk override. Drag-drop file
  `.glb`/`.gltf` ke kanvas Node Editor untuk membuat node ini otomatis, atau pilih lewat
  tombol **Choose glTF/GLB...** di panel properti node. `Mesh Index` / `Primitive Index`
  tidak ditampilkan di UI (default mesh/primitive pertama; nilai lama di graph tetap
  dibaca). Panel properti juga menampilkan dropdown **Clip** berisi nama dan durasi
  animasi yang ada di file; jika file tidak punya animasi (export statis), panel
  menampilkan peringatan **No animation clips in this file**. Material bersifat opt-in:
  output `material` dari node ini harus
  disambungkan ke `geo3d.material` (langsung, atau lewat `material3d.base` untuk override)
  agar material/texture glTF dipakai. Jika `geo3d.material` tidak disambung, object memakai
  material netral default tanpa texture glTF. Path kosong/tidak ditemukan ditandai badge
  error di node. Panel properti node menampilkan ringkasan **PBR Material (glTF)**: nama
  material, base color, metallic/roughness, emissive, serta status dan resolusi kelima map
  PBR (base color, metallic-roughness, normal, occlusion, emissive). Ringkasan yang sama
  juga muncul di panel `3D Material` saat input `base` tersambung ke node glTF.

Mengeluarkan material dari glTF/GLB:

- Node `3D glTF / GLB Mesh` punya dua output: `out` (Mesh) dan `material` (Material).
  Output `material` membawa material embedded glTF (base color factor + texture,
  metallic, roughness, emissive, alpha/unlit) sesuai `Mesh Index` / `Primitive Index`.
- Sambungkan `material` langsung ke `geo3d.material` untuk memakai material asli glTF.
- Untuk mengubah sebagian nilainya, sambungkan `material` ke `material3d.base`, centang
  `Override ...` untuk field yang ingin diubah, lalu `material3d.out ? geo3d.material`.
- `3D Material` ? base color, metallic, roughness, emission, opacity, normal scale,
  occlusion strength, unlit, plus input texture PBR:
  - `texture` ? base color map
  - `metallic_roughness` ? map PBR (G = roughness, B = metallic)
  - `normal` ? normal map tangent-space
  - `occlusion` ? occlusion map
  - `emissive` ? emissive map
  Semua input texture menerima output node 2D seperti `checker`, `gradient`, `image`,
  `media.video`. Input `base` menerima Material lain (mis. material glTF): semua field
  termasuk map diwarisi dari `base`, lalu tiap field hanya dioverride jika checkbox
  `Override ...` dicentang. Texture input yang disambung menggantikan map `base` yang
  sesuai; texture Input `normal`/`occlusion` memakai `Normal Strength`/`Occlusion
  Strength`.
- `3D Object` (`geo3d`) ? mesh + material + posisi/rotasi/scale, plus **Scale X/Y/Z**
  untuk non-uniform scale (dikalikan dengan `Scale` dan ukuran mesh).
- `3D Instancer` (`geo_instancer3d`) ? menduplikasi input `geometry` menjadi array
  **grid**, **linear**, atau **radial** (parameter Count X/Y, Spacing X/Y/Z, Radius,
  Start Angle, Arc). Output `out` menerima geometry yang sama seperti `geo3d` dan bisa
  disambungkan ke `render3d.geo1..geo8`.
- `3D Camera` ? posisi, target, FOV, near/far.
- `3D Light` ? directional, point, spot, ambient; color + intensity, plus **Cast Shadow**
  (default aktif untuk directional/spot; hanya light pertama yang cast shadow yang dipakai
  untuk shadow map 1024?1024 dengan PCF 3?3).
- `3D Render` (`render3d`) ? input `geo1..geo8`, `light1..light8`, `camera`, dan
  `environment` (texture equirectangular opsional); output `Texture` dengan background
  transparan (`clear_alpha`) agar bisa masuk ke node `blend`.
  Pencahayaan sepenuhnya opt-in: tanpa `light1..light8` dan dengan `Ambient` = 0 (default)
  scene gelap; sambungkan minimal satu `light3d` (directional/point/spot) atau node
  `light3d` tipe `ambient`, atau naikkan parameter `Ambient` pada `render3d`. Parameter
  kualitas: **Shadows** + **Shadow Strength**, **Environment Background**,
  **Environment Intensity**, **Environment Rotation**, **MSAA 4x**, dan **Tone Mapping**
  (`aces` default, `reinhard`, `linear`). `environment` juga memberi image-based lighting
  (diffuse irradiance + specular reflection) ke material PBR.

Editing scene 3D interaktif di Node Editor:

- **Klik kanan node `camera3d` -> Open Camera View...** (atau tombol **Open Camera View...**
  di Clip panel) membuka window sudut pandang camera:
  drag kiri untuk orbit mengelilingi target, **klik kanan + drag untuk pan/pedestal-truck**
  (camera + target bergeser bersama, bukan orbit; Shift+drag juga pan), wheel untuk dolly (maju/mundur),
  plus kontrol Field of View / Near / Far dan tombol **Look at Origin**. Semua perubahan
  mengubah parameter node secara live dan tercatat sebagai satu langkah undo per gesture.
- **Open Light Editor...** (tombol di Clip panel atau klik kanan node `light3d` di Node Editor)
  membuka editor lighting interaktif. **Preview-nya adalah sudut pandang lighting itu sendiri**
  (light POV: posisi light = kamera, arah aim light = arah pandang, FOV spot mengikuti
  Spot Outer), sama seperti 3D Camera View yang melihat dari camera yang sedang diedit.
  Kontrol transform/sudut pandang sama seperti Camera View: untuk light **spot** dan
  **point**, **drag kiri** mengorbit lokasi light mengelilingi target tetap (cone/aim
  diarahkan ulang ke target), **klik kanan + drag** atau **Shift+drag** pan (memindah lokasi
  light + target, arah tetap), **wheel** dolly maju/mundur sepanjang arah aim, **Shift+scroll
  mouse** mengatur intensity lampu, Ctrl+scroll mengatur range; light `directional` memakai
  drag kiri untuk memutar sudut pandang/aim; `ambient` hanya intensity/range. Parameter
  lainnya memakai slider seperti panel Clip (drag, double-click ketik angka, klik kanan
  reset): **Intensity**, **Range**, **Spot Inner/Outer**, plus Type, Shadow, Aim at Origin.
  Bila clip punya lebih dari satu node `light3d` (mis. clip glTF dengan key light +
  fill light), dialog menampilkan dropdown **Light** di atas preview untuk berpindah /
  switch lighting yang sedang diedit; preview Light POV dan semua slider ikut berganti.
  Alternatif: klik kanan node `light3d` tertentu di Node Editor → **Open Light Editor...**.
- Pada node `gltf_mesh`, dropdown **Clip** animasi punya tombol pin (centang) di samping
  labelnya. Saat dicentang, selector clip muncul di **Clip panel** sebagai dropdown
  **Clip** (Rest Pose / daftar animasi dari file glTF) sehingga pergantian animasi bisa
  dilakukan langsung dari Clip panel tanpa membuka Node Editor.
- **Klik kanan node `light3d` -> Open Light Editor...** membuka window lighting interaktif:
  drag untuk memindahkan light (point/spot) atau mengarahkan light (directional), Shift+drag
  untuk mengarahkan spot/directional, wheel untuk intensity (Ctrl+wheel untuk range), plus
  kontrol Type / Intensity / Range / Spot Inner-Outer / Cast Shadow dan tombol **Aim at Origin**.
- Perubahan dari viewport/dialog tetap menulis ke parameter node 3D biasa, jadi graph lama,
  serialisasi project, dan playback komposisi tetap kompatibel.

Workflow dasar:

```text
mesh_primitive ? geo3d ??
material3d (dari checker/image) ? geo3d ?? render3d ? blend ? output
camera3d ? render3d                     ?
light3d ? render3d light1..8 ????????????
```

### Generative Geometry 3D (Voxel → Space Colonization → SDF + AO)

Modul 3D generatif mengikuti komposisi node-editor *generative geometry*: base geometry
diubah menjadi voxel, daftar titik, cabang space colonization, signed distance field,
mesh 3D, lalu ambient occlusion yang di-bake ke vertex:

- `3D Voxelize` (`voxelize`) — input `mesh` (dari `mesh_primitive`, `gltf_mesh`, atau mesh
  custom), output `voxels`. Parameter **Resolution** (4–64) dan **Fill Interior** (solid
  voxel via flood-fill; matikan untuk shell/surface saja).
- `Voxel Points` (`voxel_points`) — input `voxels`, output `points`. Mengubah voxel solid
  menjadi point cloud dengan **Point Stride** (subsampling per sumbu), **Jitter**, dan
  **Seed** deterministik.
- `Space Colonization` (`space_colonization`) — input `points`, output `branches`
  (skeleton pohon). Parameter **Root X/Y/Z**, **Step Size**, **Influence Radius**,
  **Kill Distance**, dan **Max Nodes**. Algoritma Runions-style memakai spatial hash
  sehingga tetap cepat untuk ribuan attractor.
- `Branches to SDF` (`branch_sdf`) — input `branches`, output `sdf`. Setiap segmen cabang
  menjadi kapsul; gabungannya di-blend halus menjadi grid signed distance field
  (**Resolution**, **Branch Radius**, **Smooth Blend**).
- `SDF to 3D Mesh` (`sdf_mesh`) — input `sdf`, output `mesh` custom (Surface Nets) dengan
  normal dari gradien SDF dan winding mengarah keluar. Parameter **Iso Level**.
- `Mesh Ambient Occlusion` (`mesh_ao`) — input `mesh`, output `mesh` dengan nilai AO
  per-vertex. Memakai sampling SDF di sekitar normal jika upstream menyediakan SDF
  (pipeline branch SDF), atau fallback voxel occupancy untuk mesh umum. Parameter
  **AO Strength**, **AO Radius**, **AO Samples**. Vertex AO dikalikan ke ambient/diffuse
  di shader D3D11/Metal.

Semua hasil berat (voxel grid, point cloud, skeleton, SDF, mesh, AO) di-cache per node
berdasarkan signature parameter + upstream, jadi graph statis hanya menghitung sekali.

Template siap pakai: **Templates ? Generative Geometry: Voxels -> Space Colonization ->
SDF + AO (3D)** (merangkai `mesh_primitive → voxelize → voxel_points →
space_colonization → branch_sdf → sdf_mesh → mesh_ao → geo3d → render3d → output`).

Template siap pakai: di Node Editor pilih **Templates ? ? Basic 3D Scene (PBR Lite + Blend)**.
Gunakan **Render Scale** pada `render3d` (0.25?1.0) untuk menurunkan biaya GPU/readback di
mesin hemat daya. Semua parameter Float (rotasi, FOV, intensity, metallic, dll.) dapat
dimodulasi oleh node audio/LFO seperti node visual lain. Thumbnail kartu `render3d` (dan
node hilir seperti `blend`/`output`) ikut merender scene 3D di dalam Node Editor; node
deskriptor (`mesh_primitive`, `gltf_mesh`, `material3d`, `geo3d`, `camera3d`, `light3d`)
hanya membawa data lewat port.

PBR-lite sekarang men-sample map glTF: base color texture, metallic-roughness
(G = roughness, B = metallic), normal map tangent-space (konvensi OpenGL +Y), occlusion
map (R, dengan occlusion strength), emissive factor + emissive texture, alpha/opacity,
unlit, dan alphaMode MASK/cutoff. Material3d dengan `base` glTF tetap mewarisi map
tersebut; texture yang disambung ke input `texture` hanya menggantikan base color map.
Mesh glTF tanpa `NORMAL` memakai flat normal. Output warna melalui tone mapping ACES
(default), Reinhard, atau linear + gamma 2.2. Shadow map dan environment/IBL berjalan
di D3D11 (Windows) dan Metal (macOS); MSAA 4x otomatis fallback ke 1x bila tidak didukung
GPU/backend. Batasan yang tersisa: KHR_texture_transform, lebih dari 4 bobot skinning per
vertex, dan mesh glTF skinned/morphed belum ikut cast shadow (primitive dan glTF statis
sudah).

Animasi di preview Node Editor: aktifkan **Options ? live node previews**; graph yang
time-dependent (termasuk animasi glTF 3D) terus berjalan selama preview aktif meskipun
opsi dekoratif *Disable card animations* dicentang. Animasi di output komposisi selalu
berjalan mengikuti clock clip.

Tahap berikutnya: loader FBX dan texture dari output komposisi RONA.

## Particle Life (source visual mandiri)

**Particle Life** adalah source visual mandiri (bukan bagian dari pipeline partikel 3D lama):
satu node `particle_life` menjalankan simulasi stateful + renderer sekaligus, lalu output
`Texture` bisa masuk `output`/`blend` seperti source visual lain.

- Muncul di menu **Video Source -> Particle Life** dengan preset `Classic`, `Cells`, `Swarm`,
  dan `Nebula`; node `Particle Life` juga tersedia di palette kategori Visual Source.
- Simulasi memakai fixed timestep (1/60 s), spatial grid untuk interaksi antar partikel,
  toroidal wrap, force matrix acak deterministik dari `Seed`, serta density limit.
- Parameter: Particles, Types, Speed, Damping, Repulsion Radius, Interaction Radius, Density
  Limit, Force Scale, Seed, Point Size, Opacity, Glow, Additive Blend, Backdrop Opacity, dan
  Background. Semua parameter otomatis muncul di Clip Panel saat source diambil dari menu.
- **Seed/count/types/radius/force** yang berubah akan me-reset simulasi (dengan pre-roll
  singkat agar pola langsung terlihat). Scrub waktu mundur atau lompatan waktu besar juga
  reset ke state awal seeded.
- Renderer saat ini adalah **CPU reference backend** (grid + falloff LUT); belum butuh 3D
  Engine dan tetap aktif walau 3D Engine dinonaktifkan. Backend GPU compute (D3D11/Metal)
  direncanakan sebagai tahap berikutnya dengan parameter/port yang sama.

## Penyimpanan project & manajemen media

Sejak versi ini project `.rona` memakai mode **reference** secara default: file video/audio/
image/glTF tidak disalin ke dalam arsip saat **Save**, jadi ukuran `.rona` tetap kecil dan
media tetap memakai path aslinya.

- **File > Project Media...** menampilkan daftar resource: status `External`, `Packed`,
  atau `Missing`, beserta ukuran dan path/entry. Dari dialog ini tersedia:
  - **Pack Selected / Pack All** ? menyalin media terpilih/semua ke dalam `.rona`
    (`visuals/media/...`), sehingga project tetap utuh walau file asli dipindah/dihapus.
  - **Unpack Selected / Unpack All...** ? mengekstrak media packed ke lokasi asli atau
    folder pilihan, lalu path project dikembalikan ke file eksternal.
  - **Cleanup Unused** ? membangun ulang arsip tanpa entry media/thumbnail yang tidak
    direferensikan lagi dan melaporkan ukuran yang dibebaskan.
  - **Automatically pack resources on save** ? opsional (default OFF) untuk berperilaku
    seperti versi lama (semua media ikut di-pack saat Save).
- Menu **File** juga menyediakan akses cepat: **Pack All Media**, **Unpack All Media...**,
  dan **Cleanup Unused Media**.
- File yang hilang ditandai `Missing` di dialog Project Media dan muncul peringatan di
  status bar saat project dibuka/disimpan. Project bisa disimpan dalam mode reference
  meski ada media yang sedang hilang (path tetap dicatat).
- Project `.rona` lama yang sudah berisi media embedded tetap dibaca sebagai resource
  `Packed`; gunakan **Unpack All...** bila ingin mengubahnya menjadi referensi eksternal.

## Utility node: Time Slider & FFT Audio

Semua parameter `Float` pada node visual otomatis punya port input di kartu node (nama
port = nama parameter, mis. `amount`, `size`, `rotation`, `scale`). Hubungkan output
`Float` dari dua utility node berikut ke port tersebut:

- **Utility > Time Slider** — sumber nilai 0..1 yang bergerak mengikuti waktu.
  - `Drive Mode`: `direct` memetakan output 0..1 ke seluruh rentang parameter target
    (gerakan penuh, base diabaikan); `modulate` memakai perilaku additive di sekitar base
    seperti LFO/Timer lama.
  - `Timebase`: `beats` (sinkron BPM, `Cycle (beats)`) atau `seconds` (`Cycle (s)`).
  - `Curve`: `pingpong`, `ramp`, `sine`, `square`; `Phase`, `Min`, `Max` untuk offset dan
    membatasi rentang output.
- **Utility > FFT Audio** — membaca FFT live tanpa perlu kabel audio.
  - `Source`: `master` (FFT komposisi) atau `clip` (FFT clip aktif).
  - `Band`: `low`, `mid`, `high`, `full`.
  - `Response`: `direct` (mengikuti level), `trigger` (pulse 1 lalu decay saat level
    melewati `Threshold`), `gate` (1/0 di atas threshold).
  - `Gain`, `Threshold`, `Attack (s)`, `Decay (s)`.
  - `Drive Mode`: `direct` memetakan pulse/level 0..1 ke seluruh rentang parameter target
    (cocok untuk "trigger slider"); `modulate` additive di sekitar base.

Contoh: `Time Slider (direct) -> Transform.rotation` dengan `Curve=pingpong`, atau
`FFT Audio (low, trigger, direct) -> Colorize.amount` untuk efek pump mengikuti kick.
Catatan: mode `direct` hanya berlaku saat output utility terhubung langsung ke port
parameter; bila lewat node `Math / Vector`, gunakan skala output sesuai rentang target.

## Batch Optimize Media (dua jalur media)

Menu **File > Batch Optimize Media...** menganalisa semua media yang direferensikan project
(codec, resolusi, FPS, bitrate, audio, ukuran) tanpa decode frame, lalu mengonversi file
terpilih ke preset yang dipilih. Operasi bersifat **non-destruktif**: file asli tidak
dihapus/ditimpa; hasil ditulis ke folder output dan path project diarahkan ke hasil
optimasi. Klik **File > Save** setelah selesai.

Preset:
- **HAP (DXT1)** / **HAP Alpha (DXT5)** / **HAP Q** — jalur native `rona_media`
  (texture-friendly). Gunakan HAP Alpha untuk clip dengan transparansi; HAP Q paling besar.
- **H.264 Hardware 720p/1080p 30/60fps (short GOP)** — file kecil, keyframe tiap 0,5 detik,
  audio terpisah. Clip video ditandai `rona_hw_decode` dan memakai jalur hardware video
  (`ffmpeg_source` + `hw_decode=true`), sementara audio tetap dimainkan `AudioEngine` dan
  VideoSync UI menjaga posisi video mengikuti playhead audio.
- **WAV 48 kHz stereo PCM** — untuk lane audio.
- Tombol **Unpack / Reference...** memindahkan media packed ke folder eksternal supaya
  project tidak mengekstrak ulang ratusan MB setiap kali dibuka.

Analisa juga menandai rekomendasi: DXV (software decode, berat), bitrate tinggi, >30fps,
downscale, audio bukan 48 kHz, atau media missing.

## Layout Timeline — header collapse & kepadatan track

- Tombol **▾/▸** di toolbar Timeline meng-collapse header (menyembunyikan baris timecode
  dan tab page) sehingga hanya satu baris toolbar yang tersisa; tab page juga otomatis
  tersembunyi saat hanya ada satu Timeline page.
- Tombol **Rows 36/28/50** menggilir kepadatan track Timeline seperti After Effects:
  - **Normal** 50 px, gutter 176 px, ruler 30 px
  - **Compact** 36 px, gutter 132 px, ruler 26 px (default)
  - **Slim** 28 px, gutter 112 px, ruler 22 px
- Pilihan collapse & density disimpan di `layout.ini` (`timeline/headerCollapsed`,
  `timeline/trackDensity`) dan dipulihkan saat aplikasi dibuka.
- **Enable/disable Timeline Editor:** buka **Preferences > Features** lalu centang/hapus
  **Enable Timeline Editor (Timeline dock, transport & MCP timeline commands)**. Saat
  dinonaktifkan, dock Timeline & item **View > Panels > Timeline** disembunyikan, Timeline
  transport dihentikan, dan command `timeline.*` (UI/MCP) ditolak; Session grid, layer, clip,
  audio/video tetap berjalan. Berlaku langsung setelah Preferences ditutup tanpa restart dan
  disimpan di `preferences.json` (`timeline.editorEnabled`). `RONA_TIMELINE_UI=0` tetap
  menjadi override hard-hide untuk test/support.
- **Urutan track Timeline dari bawah ke atas:** Layer 1 berada di baris paling bawah, layer
  yang lebih tinggi ditumpuk di atasnya (seperti DAW/After Effects); drop Session clip dan
  Add at Playhead tetap memetakan baris ke layer asalnya.
- **Collapse track:** klik tombol **TRACKS ▾** di kiri atas gutter track (tulisan "TRACKS"
  di atas daftar layer) untuk meng-collapse semua track layer menjadi **satu baris
  "COMPOSITION ▸"** (semua placement dari semua layer ditampilkan di baris itu; badge
  `ALL`); klik lagi untuk expand. Pilihan disimpan di `layout.ini`
  (`timeline/tracksCollapsed`).

## Freeze / Cook Clip (visual + audio)

Freeze merender output berat clip sekali ke cache lalu memutarnya kembali saat live tanpa
mengevaluasi graph/instrumen tiap frame:

- **Visual**: node graph visual (glTF + 3D + SVG + text + drop shadow) dibake ke file
  **HAP Alpha** (`<clipId>-<key>.mov`, fourcc `Hap5`, alpha DXT5) di cache sehingga
  background transparan clip tetap transparan saat diputar di atas layer lain (tidak lagi
  menjadi hitam opaque). Clip lama yang di-cook sebelum perubahan ini berstatus
  **Needs Recook** dan otomatis fallback ke graph live sampai klik **Recook**.
- **Audio**: node graph audio (`audio_output`), MIDI clip + Layer Instrument (internal
  synth/drum atau VST), dan Clip Instrument dibake ke sidecar PCM 48 kHz stereo
  (`<clipId>-<key>.f32`). Clip bisa visual saja, audio saja, atau keduanya.
- Clip effect chain dan Layer Audio FX tetap live di atas hasil cook.

1. Pilih clip node graph (`rona_nodes` / ClipGraph dengan node visual atau audio) atau
   MIDI clip yang sudah punya instrumen (Layer Instrument aktif atau Clip Instrument).
2. **Klik kanan cell clip** lalu pilih **Freeze & Cook** (atau **Recook** bila clip
   sudah pernah di-cook). Progress dialog menampilkan frame/total dan bisa dibatalkan.
3. Setelah selesai, clip berstatus **Frozen / Cooked** dan node graph/instrumen-nya
   terkunci: kontrol node/source di panel Clip disembunyikan dan **Edit Nodes...** ditolak
   sampai di-unlock. **Effect chain clip tetap tampil dan bisa diedit** karena cook hanya
   membekukan output node; efek diterapkan live di atasnya. Trigger, layer fader,
   crossfader, dan operator live lain tetap berjalan.
4. **Klik kanan cell clip** lalu pilih **Unlock & Edit** untuk kembali live dan
   mengedit graph/parameter, atau **Recook** untuk bake ulang definisi terbaru lalu
   freeze kembali.
5. Jika file cache hilang, definisi/instrumen layer berubah, atau resep berubah, status
   menjadi **Missing / Needs Recook** dan runtime otomatis fallback ke graph/instrumen
   live.
6. **File > Cleanup Cook Cache** menghapus cache cook (visual + audio) yang tidak lagi
   dipakai project.

Cache disimpan di `<cacheDir>/Cooked/<project>/` (`%LOCALAPPDATA%\Rona\Cache` di Windows,
`~/Library/Caches/Rona` di macOS, atau `RONA_CACHE_DIR`). Project `.rona` hanya
menyimpan metadata cook; file project tetap kecil. Project yang di-Freeze sebelum Save
pertama akan membawa cache-nya (termasuk sidecar audio) saat Save/Save As.

## Tab Features: Appearance, Fitur Tambahan & Performa

Semua pengaturan fitur RONA dikumpulkan di **Preferences > Features**:

- **Appearance** - pilih tema aplikasi (default Rona Monochrome, Resolume Arena, Ableton
  Live Slate, TouchDesigner Dark, Cyberpunk Neon, Carbon Mono OLED, Daylight Studio, atau
  tema custom Anda).
- **Core Foundation - always on** - Audio & Video Mixer dan Visual Effects adalah fondasi
  dasar RONA dan tidak bisa dinonaktifkan.
- **Additional Features** - toggle **Enable 3D Engine**, **Enable Timeline Editor**,
  **Enable Node Editor**, dan **Enable MIDI DAW** untuk menyesuaikan performa mesin.
- **Performance & Add-ons** - area untuk sistem analisis komputer (CPU/RAM/GPU/audio) dan
  ringkasan add-on/plugin; analyzer akan merekomendasikan fitur tambahan mana yang
  sebaiknya aktif/nonaktif sesuai spesifikasi laptop. Manajemen add-on ada di tab
  **Add-ons** (lihat bagian *Preferences > Add-ons — P0RT4L* di bawah).

### Custom Theme (warna tema milik pengguna)

1. Buka **Preferences > Features > Appearance**.
2. Pilih tema bawaan sebagai basis, lalu klik **Customize Theme...** (atau pilih tema
   custom yang sudah ada untuk mengeditnya).
3. Isi **Theme name**, lalu klik tombol warna untuk tiap peran (window, panel, header,
   border, text, accent, preview/queue/error, fader, dll) dan pilih warna lewat color
   picker. Preview strip di atas daftar warna ikut berubah.
4. Klik **Save Theme** untuk menyimpan tema baru, **Save as New** untuk membuat salinan
   dari tema custom yang sedang diedit, atau **Delete Theme** untuk menghapus tema custom.
5. Tema custom langsung muncul di dropdown Appearance dan menu **View > Theme**, tersimpan
   di `<settingsDir>/themes.json` (`%APPDATA%\Rona\themes.json` di Windows), dan tema
   bawaan tidak diubah. Pilihan tema aktif tetap disimpan di `preferences.json`.

## Preferences > Add-ons — P0RT4L

Tab **Add-ons** di Preferences mengelola add-on langsung di dalam RONA (tanpa installer
sistem, tanpa `.pkg`/MSI, tanpa izin admin):

- Setiap add-on tampil sebagai kartu berisi nama, versi, penulis, lisensi, deskripsi,
  ukuran paket, platform, nama file paket, URL sumber, lokasi terpasang, progress bar,
  dan status. Tombol aksi berada di sisi kanan kartu: **Install**, **Cancel** saat proses
  berjalan, **Uninstall** saat terpasang, serta **Open** bila add-on punya app/executable
  (mis. `P0RT4L.app` di macOS atau `P0RT4L.exe` di Windows).
- **P0RT4L v3.1** (plugin hub SWTD AUDIO, lisensi MPL-2.0) adalah add-on pertama. RONA
  otomatis memilih paket sesuai platform: `P0RT4L-3.1-Windows.zip` di Windows,
  `P0RT4L-3.1-macOS.zip` di macOS (Universal), atau `P0RT4L-3.1-Linux.tar.gz` di Linux.
  File `.pkg` tidak dipakai.
- Alur **Install**: unduh ke `<cacheDir>/Addons/*.part` → verifikasi ukuran + SHA-256 →
  ekstrak ke folder sementara → pindahkan atomik ke `<settingsDir>/addons/p0rt4l/3.1/` →
  catat di `<settingsDir>/addons.json`. Di Windows `%APPDATA%\Rona`, di macOS
  `~/Library/Application Support/Rona`. Selama proses, tombol berubah menjadi **Cancel**.
- **Uninstall** menghapus hanya folder add-on milik RONA (`<settingsDir>/addons/p0rt4l/`)
  dan entri di `addons.json`; plugin VST3/AU yang sudah dipasang P0RT4L di folder plugin
  pengguna tidak ikut dihapus, dan RONA tidak pernah menulis ke folder sistem.
- Setelah terpasang, klik **Open** untuk menjalankan P0RT4L. Plugin yang dipasang lewat
  P0RT4L akan terdeteksi oleh browser VST RONA.
- Verifikasi keamanan: checksum SHA-256 dan ukuran wajib cocok; arsip dengan path tidak
  aman (`..`, path absolut, drive letter) ditolak sebelum ekstrak. Jika unduhan/verifikasi
  gagal, pesan kesalahan tampil di kartu dan tidak ada file setengah terpasang yang
  tertinggal.

### Install from ZIP (add-on lokal) & visual source node

- Tombol **Install from ZIP...** di bagian atas tab **Add-ons** memasang add-on dari file
  `.zip` lokal (seperti add-on Blender). ZIP harus berisi `rona-addon.json` di root atau
  di dalam satu folder teratas. RONA menghitung SHA-256 sendiri, memvalidasi path arsip,
  mengekstrak atomik ke `<settingsDir>/addons/<id>/<version>/`, lalu mencatatnya di
  `addons.json` dengan flag `local`.
- Setiap kartu add-on terpasang punya tombol **Disable** / **Enable**. Status disabled
  tampil di kartu, dan semua kontribusi runtime add-on dilepas tanpa menghapus file.
- Add-on dapat mendeklarasikan node **visual source** baru lewat
  `provides.visualSources[]` (field `id`, `type` wajib diawali `addon.`, `label`,
  `renderer`, `params`). Node terdaftar dinamis di `NodeRegistry` dengan kategori
  **Visual Source** dan langsung muncul di search palette Node Editor saat add-on
  enabled.
- Add-on **Source Grid** sudah tersedia di katalog **Preferences > Add-ons** dan disimpan
  di repository (`addons/source-grid/`, paket `addons/source-grid-0.1.0.zip`). Klik
  **Install** pada kartu Source Grid untuk mengunduh dari repository, verifikasi SHA-256,
  dan mendaftarkan node **Source Grid** (`addon.source_grid`) dengan renderer grid
  prosedural (cells, line width, background, line color, accent, scroll speed, offset).
  Build ulang paket dengan
  `powershell -ExecutionPolicy Bypass -File scripts\pack-addon.ps1 addons\source-grid`.
  Detail format ada di `addons/source-grid/README.md` dan
  `docs/architecture/addon-platform.md`.
- Disable/uninstall menghapus node dari palette; graph yang pernah memakai node tersebut
  tetap bisa dibuka dan tersimpan karena spec lama tetap bisa di-lookup dari project.

## Layout: Save Layout & Reset

- **View > Save Layout** (`Ctrl+Alt+L`) menyimpan posisi panel/dock, susunan tab, ukuran
  jendela, dan state workspace saat ini ke `<settingsDir>/layout.ini` tanpa harus menutup
  aplikasi. Layout juga tetap otomatis disimpan saat aplikasi ditutup.
- **View > Reset Layout** menghapus layout tersimpan dan mengembalikan susunan panel
  default pabrik; layout baru akan tersimpan lagi saat Anda menekan **Save Layout** atau
  menutup aplikasi.

## Enable / Disable MIDI DAW

Fondasi MIDI DAW (MIDI clip, instrumen internal, VST instrument) bisa dinonaktifkan tanpa
mematikan video, audio FX, atau 3D Engine:

- **Preferences > Features > Enable MIDI DAW** (toggle MIDI DAW tidak lagi berada di menu View).
- Di tab **Features** yang sama juga tersedia **Appearance** (tema), toggle **3D Engine**,
  dan area **Performance & Add-ons** (tempat sistem analisis komputer dan manajemen
  add-on/plugin akan ditambahkan).
- Saat **nonaktif**:
  - Panel **MIDI Clip**, menu **MIDI Source / Add MIDI Clip**, dan item **MIDI CLIPS**
    di panel Sources disembunyikan;
  - kontrol **Instrument**, **MIDI Out**, dan browse VST instrument di panel Layer
    dinonaktifkan;
  - modul instrumen/MIDI (synth, drum, sampler, clip instrument, sequencer, MIDI In/Out,
    dll) hilang dari palette Node Editor (termasuk Recent); generator audio dasar
    (`oscillator`, `audio_noise`) dan `media.audio` tetap tersedia karena bagian dari
    fondasi audio mixer. Graph lama tetap aman dibuka;
  - runtime tidak memproses MIDI clip, instrumen layer/clip, atau node MIDI/instrument;
  - video, media playback, audio FX layer/composition, efek, dan 3D tetap berjalan.
- Preferensi disimpan di `preferences.json` (`daw.enabled`) dan project `.rona` tidak
  diubah; mengaktifkan kembali langsung memulihkan fitur.
- Saat nonaktif, item **MIDI Clip** juga disembunyikan dari **View > Panels**; saat aktif,
  panel **MIDI Clip** selalu dikembalikan ke grup tab panel kiri (Composition / Layer /
  Clip / Audio Clip), tidak lagi terlepas sebagai floating window dari layout lama.

## Enable / Disable Node Editor

Node Editor (authoring graph) bisa dinonaktifkan tanpa mengganggu pemutaran clip:

- Buka **Preferences > Features** lalu centang/hapus **Enable Node Editor (node graph
  authoring)**.
- Saat **nonaktif**:
  - window Node Editor yang sedang terbuka ditutup;
  - aksi **Open Node Editor...**, **Edit Nodes...**, **Convert to Node**, dan
    **Customize Visual in Node Editor...** disembunyikan dari context menu;
  - tombol **Edit Nodes...** di Clip panel serta tombol **Node Editor** dan
    **+ MIDI In** di MIDI Clip panel disembunyikan;
  - double-click clip Nodes/ClipGraph dan percobaan membuka Node Editor ditolak dengan
    status "Node Editor dinonaktifkan";
  - clip node/ClipGraph yang sudah ada tetap dirender dan diputar normal (runtime
    ClipGraph tidak dihapus/diubah), dan project `.rona` tidak dimodifikasi.
- Preferensi disimpan di `preferences.json` (`nodeEditor.enabled`), berlaku langsung tanpa
  restart, dan mengaktifkan kembali memulihkan semua entry point Node Editor.

## Timeline (disembunyikan sementara)

Fitur panel dan alur kerja Timeline **dinonaktifkan sementara** dan tidak muncul di menu
maupun dock. Model data Timeline, format project v3, dan API internalnya tetap dipertahankan
agar project lama tetap aman dibuka; aktivasi kembali menunggu diskusi dan evaluasi
fitur-fitur sebelumnya.

## Update aplikasi (in-app — macOS & Windows)

> Catatan menu: di **View**, item **MIDI DAW**, **Studio mode**, dan **Safe Area Guide** sudah
> dihapus. MIDI DAW diatur lewat **Preferences > Features > Enable MIDI DAW**; mode
> Studio/Live lewat tombol **Live / Studio** di footer monitor Preview; Safe Area Guide
> tersedia di menu klik kanan monitor Preview/Program. Menu **Edit** berisi **Undo**,
> **Redo**, dan **Settings...** (Cmd+,); item sistem macOS *Writing Tools*, *Start Dictation*,
> dan *Emoji & Symbols* dihapus otomatis dari menu Edit.

- Saat start, splash memeriksa **GitHub Releases** terbaru. Jika ada versi lebih baru,
  kartu update menampilkan tombol **Update Sekarang** (tanpa tombol buka GitHub).
- Menu **Help > Check for Updates...** menjalankan pemeriksaan yang sama kapan saja,
  menampilkan versi terbaru + catatan rilis, lalu cukup tombol **Update Sekarang** dan **Cancel** (tanpa tombol buka GitHub).
- Alur update otomatis: download paket rilis platform + `.sha256` → verifikasi **ukuran &
  SHA-256** → verifikasi versi paket → pasang lewat helper lalu restart. Jika gagal, helper
  me-rollback versi lama.
  - **macOS:** paket `Rona-<tag>-macos-arm64.zip`; ekstrak `Rona.app` dengan `ditto`,
    verifikasi `codesign` + versi `Info.plist`, lalu swap atomik bundle.
  - **Windows:** paket installer Inno Setup `Rona-<tag>-win64-setup.exe`; versi file
    installer diverifikasi, lalu helper PowerShell menunggu proses keluar, mem-backup folder
    lama, menjalankan installer senyap (`/VERYSILENT /DIR=<folder aplikasi>`), memverifikasi
    versi `rona.exe` baru dan menjalankannya; bila gagal folder lama dikembalikan. Paket ZIP
    Windows lama (`-win64.zip`) tetap didukung: ekstrak anti zip-slip, cek `rona.exe`,
    `ffmpeg.exe`, `obs.dll`, `Qt6Core.dll`, folder `resources`/`core`/`data`/`platforms`,
    lalu swap folder dengan rollback.
- Instalasi Windows memakai installer `Rona-v<versi>-win64-setup.exe` (per-user di
  `%LOCALAPPDATA%\Programs\RONA`, shortcut Start Menu/Desktop opsional, uninstaller di
  Settings > Apps), bukan ZIP portable.
- Pengaturan (`preferences.json`, `themes.json`), project (`Documents/Rona`), dan cache
  tidak berada di dalam folder aplikasi/bundle sehingga tidak terhapus saat update. Update
  dibatalkan bila folder aplikasi tidak bisa ditulis, checksum tidak cocok, atau paket tidak
  lengkap.
- Build/rilis macOS saat ini ad-hoc signed; update dari dalam app tetap memverifikasi
  signature paket. Build Windows saat ini unsigned; integritas paket diverifikasi lewat
  SHA-256 dan pemeriksaan isi/versi sebelum swap.

## MIDI Clip Editor: Generate — Genre Arabic & Bali (padat)

Rail **Generate** di panel MIDI Clip (Part Bassline/Pad/Melody maupun Drum) sekarang
memiliki dua genre tambahan di dropdown **Genre A** dan **Mix With**:

- **Arabic** (`arabic`) — pola 16th-note padat bergaya maqsum/darbuka: bass dan melodi
  nyaris menerus dengan aksen ganda, pad 4 ketukan per bar, kick/snare/ghost/rim/hat/
  open-hat/perc yang semuanya aktif.
- **Bali** (`bali`) — pola kotekan/gamelan padat: bass dan melodi 16th rapat dengan
  range lebih lebar, pad 5 suara, serta kendang/rim/hat/perc interlocking 16th.

Keduanya dirancang lebih padat daripada House pada setting Density/Variation yang sama.
Untuk nuansa tangga nada, pilih **Pelog/Slendro** di dropdown Scale untuk Bali, atau
**Phrygian/Harmonic Minor** untuk Arabic.

## 3D Engine: Render Pipeline Switch (Legacy / Fast / Balanced / Cinematic / Custom)

Node **3D Render** (`render3d`) kini punya parameter `render_mode` untuk memilih jalur render
sesuai kemampuan komputer:

- **`legacy`** (default) ? pipeline lama: forward pass langsung ke target LDR, tonemap di
  shader material. Paling ringan dan kompatibel dengan proyek lama.
- **`fast`** ? pipeline HDR linear + tonemap pass + **FXAA** + fog. Tanpa SSAO/bloom/DoF.
- **`balanced`** ? HDR + **SSAO** + **bloom** + FXAA + fog.
- **`cinematic`** ? HDR + SSAO + bloom + **depth of field** + FXAA + post grade ringan
  (vignette, grain, saturation/contrast).
- **`custom`** ? aktifkan sendiri lewat toggle `enable_ssao`, `enable_bloom`, `enable_dof`,
  `enable_fxaa` dan atur semua intensitas.

Kontrol kualitas tambahan (berlaku sesuai mode/feature):
- **Fog** universal (legacy & HDR): `fog_mode` (`off`/`linear`/`exponential`/`exp2`),
  `fog_color`, `fog_density`, `fog_start`, `fog_end`, `fog_height_falloff`,
  `fog_height_base`.
- **SSAO**: `ssao_strength`, `ssao_radius` (otomatis dilewati saat MSAA aktif).
- **Bloom**: `bloom_threshold`, `bloom_intensity`, `bloom_radius`.
- **Depth of Field**: `dof_focus_distance`, `dof_focus_range`, `dof_strength` (otomatis
  dilewati saat MSAA aktif).
- **Post**: `post_vignette`, `post_grain`, `post_chromatic`, `post_saturation`,
  `post_contrast`.
- **Supersampling**: `render_scale` diperluas hingga **2.0x** (SSAA, di-downscale halus
  ke kanvas); nilai <1 untuk performa.
- **Shadow**: `shadow_bias` diekspos; PCF shadow map diperhalus ke kernel 5x5.
- **Mipmap + anisotropic filtering** aktif otomatis untuk tekstur material/glTF/environment.

Catatan: pipeline post HDR (SSAO/bloom/DoF/FXAA/post color) saat ini diimplementasikan di
backend D3D11 (Windows); backend Metal (macOS) menerima fog, shadow 5x5, mipmap, dan SSAA,
sedangkan fitur post lanjutan menyusul.

## Node Editor Visual — Batch 1: Pop-Art, Comic Ink & Acid Chrome

Node dan preset visual maximalist (referensi graphic-design pop/street/comic):

- **`Pop Pattern` (`pop_pattern`)** — generator pola penuh vektor tajam:
  - `comic_sunburst` — ledakan sinar radial dengan warna CMYK/neon + ben-day dot halo dan bintang portal di tengah.
  - `seigaiha_waves` — gelombang sisik Jepang berlapis dengan cincin konsentris dan scroll animasi.
  - `hazard_stripes` — pita bahaya diagonal kuning-hitam + zona halftone magenta/cyan + pecahan panah komik.
  - `radial_city_bokeh` — perspektif kota/baji melingkar + portal inti + lingkaran bokeh warna-warni.
  - `warped_op_grid` — grid kotak melengkung organik dengan polkadot/eye glyph dan outline tinta.
  - Parameter: `color_a/color_b/color_c`, `ink_color`, `background`, `density`, `speed`, `angle`, `warp`, `seed`, `backdrop_opacity`.
  - **Slot warna bisa di-switch ke tekstur dari node lain**: tiap slot (Primary/Secondary/Accent) punya switch `color_a_mode`, `color_b_mode`, `color_c_mode` dengan pilihan `solid` (warna solid) atau `texture` (mengambil gambar dari port input `color_a_tex`, `color_b_tex`, `color_c_tex` yang dihubungkan ke output Texture node lain — mis. `gradient`, `noise`, `voronoi`, video, atau `render3d`). Tekstur dipetakan memenuhi kanvas sehingga tiap bentuk pola menampilkan potongan tekstur di posisinya; bila mode `texture` aktif tapi port belum terhubung, otomatis fallback ke warna solid.
- **`Comic Ink & Halftone` (`comic_ink`)** — FX print-processor untuk input texture apa pun (termasuk `render3d`, video, `pop_pattern`, `metaballs`):
  - Posterize warna (`posterize`), ben-day halftone dots (`halftone`, `dot_size`), Sobel ink outline (`ink`, `edge_width`, `threshold`), RGB misregistration (`misregistration`), neon rim (`rim_color`), ink (`ink_color`), tint shadow/highlight (`tint_a`, `tint_b`).
  - Mode: `comic_ink`, `ben_day_only`, `acid_posterize`.
- **`Metaballs / Liquid Blobs`** mendapat `style`: `classic`, `liquid_chrome` (refleksi logam keras hitam/silver/kuning), `ink_splatter` (blob tinta + tetesan satelit), `chrome_splatter` (chrome + cipratan warna). Parameter tambahan: `accent`, `splat_color`.

Source Family / preset siap pakai di panel Sources:
- **Pop Patterns** (`pop_pattern`): Spider-Verse Sunburst, Seigaiha Ink Waves, Acid Hazard Stripes, Radial City Bokeh, Warped Pop Grid.
- **Spider-Verse Portal** (`spider_verse_portal`): komposit `pop_pattern comic_sunburst → lsystem gielis_supershape → blend screen → comic_ink` (preset `spider-burst`, `neon-manga`).
- **Acid Chrome Alert** (`acid_chrome`): komposit `pop_pattern hazard_stripes → blend dengan metaballs chrome/splatter → comic_ink` (preset `acid-alert`, `hazard-splatter`).

Batch 2 (berikutnya): `sticker_cutout`, `collage_patchwork`, `diagram_hud`, dan preset Mural/Sticker Patchwork + Cosmic Astrolabe.

- **`Sticker Cutout` (`sticker_cutout`)** - Membuat efek "potongan sticker" dari input texture atau warna solid. Tersedia mode tata letak: `grid` (grid tertata), `random` (pemasangan acak berdasarkan seed), dan `aligned` (sebaran staggered seperti tembok bata). Parameter utama: `spacing` (jarak antar sticker), `size` (ukuran sticker), `mode` (tata letak), serta warna/stroke untuk border dan ink. Cocok untuk membuat efek lembar sticker, badge, atau overlays dekoratif.

- **`Collage Patchwork` (`collage_patchwork`)** - Membuat pola patchwork/collage dari beberapa warna atau tekstur. Mode tata letak: `grid` (grid seragam dengan variasi ukuran), `random` (patch acak), `brick` (layout batabalok berdampingan), dan `organic` (bentuk organik yang tumpang tindih). Setiap patch bisa terisi warna atau tekstur dari node lain, dengan variasi ukuran dan rotasi yang dikontrol melalui `variation`, `rotation`, dan `spacing`. Cocok untuk latar belakang artistik, tekstur kain, atau desain komposit.

- **`Diagram HUD` (`diagram_hud`)** - Menampilkan diagram overlay HUD informasi seperti resolusi canvas, rasio aspek, dan swatch warna. Mode tampilan: `resolution` (menampilkan W x H dan rasio aspek), `colour_swatch` (menampilkan swatch warna A, B, dan BG), serta `frame_info` (menampilkan informasi frame lengkap termasuk placeholder FPS dan jumlah node). Cocok untuk debug node graph, menampilkan metadata compositie, atau overlay informasi di viewport.

Source Family / preset siap pakai di panel Sources:
- **Sticker Cutout** (`sticker_cutout`): Grid Sticker, Random Sticker, Aligned Sticker.
- **Collage Patchwork** (`collage_patchwork`): Grid Patches, Random Patches, Brick Wall, Organic Shapes.
- **Diagram HUD** (`diagram_hud`): Resolution, Colour Swatch, Frame Info.

## MIDI Clip Editor: Scale Arabic, Persian Dastgah & Indian Raga

Dropdown **Scale** di MIDI Clip Editor (dan generator Bass/Pad/Melody/Drum) memuat
adaptasi 12-TET dari scale Timur Tengah, Persia, dan India. Semua tersedia sebagai
12-TET agar kompatibel dengan instrumen digital/VST:

- **Arabic maqamat:** `Maqam Hijaz` (0,1,4,5,7,8,10 — Phrygian dominant/augmented
  second), `Maqam Nahawand` (0,2,3,5,7,8,11 — harmonic minor ascending),
  `Maqam Kurd` (0,1,3,5,7,8,10 — Phrygian), `Maqam Bayati` (0,2,3,5,7,8,10 — natural
  minor 12-TET; quarter-tone ke-2 dibulatkan).
- **Persian dastgah:** `Dastgah Shur` (0,1,3,5,7,8,10), `Dastgah Mahur`
  (0,2,4,5,7,9,11 — major), `Dastgah Chahargah` (0,2,4,5,7,8,11 — harmonic major).
- **Indian raga:** `Raga Bhairav` (0,1,4,5,7,8,11), `Raga Bhairavi` (0,1,3,5,7,8,10),
  `Raga Yaman` (0,2,4,6,7,9,11 — Lydian), `Raga Bhupali` (0,2,4,7,9 — pentatonic
  major), `Raga Kafi` (0,2,3,5,7,9,10 — Dorian), `Raga Kirwani` (0,2,3,5,7,8,11 —
  harmonic minor).

Semua scale juga dipetakan ke `custom_scale_mask` 12-bit untuk Bassline Generator /
sequencer. Catatan: nilai enharmonik 12-TET dipakai sebagai pendekatan; maqam/dastgah/
raga asli memakai intonasi mikrotonal (koron/sori/quarter-tone).

## MIDI Clip Editor: Genre Psychedelic Jazz Fusion

Genre **Psychedelic Jazz Fusion** (`psychedelic-jazz-fusion`) ditambahkan ke dropdown
Genre A / Mix With untuk Part Bass/Pad/Melody dan Drum:

- Groove hipnotik dengan aksen syncopated 3+3+2, melodi motif 2 bar dengan range luas.
- Lapisan harmoni pad 5 suara + seventh, dua perubahan akor per bar (baroque/atmosferik).
- Drum padat dengan kick syncopated, ghost snare, rim/hat/perc 16th, dan crash aksen.
- Cocok dipadukan dengan scale `Dastgah *` / `Raga *` di atas untuk nuansa east-meets-west.

Untuk timbre lead seperti ney, bamboo flute, atau saxophone ekspresif, pilih **Layer
Instrument** atau **VST** di combo instrumen MIDI Clip Editor; generator MIDI hanya
menulis note/pattern, bukan sampel instrumen.

## MIDI Clip Editor: seleksi & pindah note

- **Click-drag di area kosong piano roll** untuk membuat marquee selection (bekerja di mode
  Draw maupun Select; di mode Draw klik tanpa drag tetap menaruh note).
- **Alt + Click pada tombol piano** (kolom hitam/putih di kiri) memilih semua note dengan
  pitch tersebut. Tambahkan `Shift` untuk menambah ke seleksi yang ada.
- **Tombol panah** menggerakkan note terpilih: `Kiri/Kanan` menggeser per langkah grid,
  `Atas/Bawah` transpose 1 semitone, `Shift+Atas/Bawah` transpose 1 oktaf, `Alt` memakai
  langkah 1/4 grid, `Delete` menghapus note terpilih.

## ClipGraph otomatis, Warp/MIDI, dan Clip Instrument

1. Input video/audio/MIDI langsung membuat ClipGraph v4 secara otomatis:
   - video/audio: `media.video` + `media.audio` → `clip_output` (`video`/`audio`);
   - **kabel Timeline**: `media.audio.timeline → media.video.timeline` (kontrol, bukan sinyal
     audio). Selama tersambung, timeline & perilaku video (play/pause, loop/ping-pong/
     reverse, seek, trim, speed/BPM, draw) mengikuti `media.audio`; tanpa kabel video
     **free-running** dengan clock sendiri. Kartu node menampilkan `TL linked` /
     `free-running` (video) dan `TL out` (audio). Panel Properties node video punya baris
     **Timeline** dengan tombol Connect timeline / Disconnect / Select.
   - MIDI: `midi_clip` → `clip_output.midi`;
   - hybrid: media + `midi_clip` dalam satu clip.
   Project lama (ClipGraph v3) dimigrasi otomatis ke v4 + kabel timeline default; field
   `Clip` lama tetap menjadi mirror sehingga build lama dan playback engine tetap kompatibel.
   Kabel timeline bisa dilepas/di-rewire; saat dilepas field transport video (trim, cue,
   play mode, direction, transport, speed/BPM, beat loop, pitch/stretch) kembali aktif dan
   nilainya tidak dihapus. Saat tersambung field tersebut di-dim karena mengikuti audio.
2. Klik kanan → `Edit Nodes...` untuk membuka Node Editor (tidak perlu Convert to Node lagi).
3. Panel **Audio Clip / Warp** mengedit data `audio_edit` pada node `media.audio`; panel
   **MIDI Clip** mengedit node `midi_clip`. Di Node Editor, node `media.audio` punya tombol
   **Edit Warp / Audio...** dan node `midi_clip` punya tombol **Edit MIDI...**.
4. **Instrument default = milik Layer.** MIDI clip tanpa instrument internal otomatis
   memutar Layer Instrument. Jika ingin instrument khusus clip, pilih node `midi_clip` di
   Node Editor → **Add Clip Instrument (Synth)** (atau tambah node synth/instrument lalu
   hubungkan `midi_clip -> instrument -> clip_output.audio`). Kabel otomatis
   `midi_clip -> clip_output.midi` dilepas supaya Layer Instrument tidak dobel-trigger;
   Layer Instrument tetap ada untuk clip lain di layer tersebut. Sambungkan kembali kabel
   itu secara manual jika ingin split routing ke keduanya.
5. Untuk mengganti sumber lama, menu `Convert to Node` tetap tersedia sebagai fallback;
   ClipGraph lama v2 (`media_graph`) otomatis di-upgrade ke v3 saat dibuka/diedit.
6. Drag file media ke canvas Node Editor:
   - satu file audio biasa → mengganti lane audio yang ada (dan menyambungkan kabel
     timeline bila clip sudah punya `media.video`);
   - **Ctrl/Shift + drop** atau beberapa file audio sekaligus → menambah lane audio baru
     untuk mixing (tidak merebut kabel timeline yang ada);
   - video berisi audio (AV) → membuat/mengganti pasangan `media.video` + `media.audio`
     dengan asset yang sama, terhubung otomatis oleh kabel Timeline;
   - video tanpa audio → hanya `media.video` (free-running); jika menggantikan video AV
     lama, lane `media.audio` pasangan lama dibersihkan;
   - `.glb/.gltf` → node `gltf_mesh`.
7. Untuk effect graph visual, sisipkan node visual (mis. `colorize`, `transform`, `blend`)
   di antara `media.video` dan `clip_output`. Graph ini dirender lewat node renderer CPU,
   jadi lebih berat dibanding clip natural; clip biasa tetap memakai jalur native cepat.
8. Perubahan graph di Node Editor (termasuk melepas/menyambung kabel) langsung berlaku
   ke output: kabel video/audio yang dilepas dari `clip_output` menghentikan lane
   tersebut, dan kabel timeline yang dilepas membuat video kembali free-running.
   Perubahan topologi ClipGraph dikirim ke source `rona_nodes` tanpa perlu menutup
   editor atau trigger ulang clip.

### Opsi tampilan & performa Node Editor

Tombol **Options ?** di pojok kiri bawah kanvas membuka popup checkbox untuk menyesuaikan
tampilan editor sesuai kebutuhan tanpa mengubah graph:

- **Hide cables while dragging nodes** ? sembunyikan kabel statis saat node dipindah;
  kabel digambar ulang saat mouse dilepas. Kabel bantu saat menarik kabel baru tetap muncul.
- **Disable live node previews** ? matikan thumbnail node ber-flag `V` dan timer preview.
- **Disable card animations** ? kartu audio/sequencer berhenti beranimasi; preview hanya
  diperbarui saat graph berubah.
- **Labels only on hover/selected** ? label port hanya tampil pada node yang dipilih/di-hover.
- **Show grid** ? tampilkan/sembunyikan grid kanvas.
- **Compact cards** ? kartu node diringkas ke tinggi minimum port.
- **Reset to defaults** ? kembalikan semua opsi ke default.

Default awal: **Hide cables while dragging nodes**, **Disable live node previews**,
**Disable card animations**, **Show grid**, dan **Compact cards** aktif; **Labels only on
hover/selected** nonaktif.

Semua opsi disimpan sebagai preferensi global Node Editor (`QSettings`), bukan di file
`.rona`, dan tidak memicu rebuild/source update graph.

### Audio Analyzer Node (spectrum visualizer)

Node **Audio Analyzer** (kategori Visual Source) menampilkan spectrum master audio secara
real-time: style `bars`, `octave`, `line`, atau `radial`; jumlah band 8-96; rentang
frekuensi log dan dB; smoothing; peak hold; LED bars; mirror; gradasi warna
`prism/classic/orangered/rainbow/steelblue/custom`; serta background transparan untuk
overlay. Output `frequency` (Float 0..1) mengirim band terpilih (`low`, `low_mid`, `mid`,
`high`, atau `level`) untuk di-wire ke parameter Float node visual lain sebagai modulasi.
Implementasinya native PFFFT + telemetry lock-free (tanpa CEF/JavaScript runtime), jadi
ringan dan tidak mengganggu audio thread. Detail teknis: `docs/audio-analyzer.md`.

### Container Node (sub-graph / nested Container COMP)

Node **Container** (kategori Utility) menyimpan graph node & wire internal di dalam satu
node, mirip Container COMP. Container memiliki batas/ukuran sendiri (`x`, `y`, `width`,
`height`), bisa di-collapse/expand lewat chevron header atau menu klik kanan, dan
mendukung flag **B** (bypass), **V** (view preview), dan **L** (lock) seperti node lain.

- **Membuat Container:** tambahkan node `Container` dari palette (`Tab` / double-click
  kanvas kosong) atau tombol Add di toolbar Node Editor.
- **Masuk ke dalam Container:**
  - scroll-zoom ke arah node Container sampai zoom tinggi (>= 2x), atau
  - double-click node Container, atau
  - klik kanan node -> **Enter Container**, atau tombol **Enter** di panel properti.
- **Navigasi level:** breadcrumb `Root / Container_A / ...` tampil di kiri atas kanvas.
  Klik segmen breadcrumb untuk kembali ke level tersebut. `Esc` atau klik kanan kanvas
  lalu **Exit Container (Up)** juga keluar satu level. ID node di level lain tidak berubah.
- **Exposed In/Out Ports:** pilih node Container di level luar, lalu buka panel properti:
  klik **+ Add Input Port** / **+ Add Output Port**, beri nama, dan pilih target node+port
  internal lewat combo. Port input meneruskan wire luar ke port input child yang dipilih;
  port output mengekspor output child yang dipilih ke wire luar. Mapping yang belum
  lengkap ditandai peringatan di panel dan ditolak saat wire dihubungkan.
- **Interaksi kanvas:** drag header/kartu memindahkan Container beserta socket dan wire
  yang terhubung; resize dari sudut kanan bawah; collapse menyisakan header ringkas.
  Klik vs drag dipisahkan sehingga tidak bentrok dengan pan, marquee, atau wire drag.
- **Preview:** aktifkan flag **V** pada Container untuk menampilkan preview dari exposed
  output pertama (atau node Output internal jika ada).
- **Penyimpanan `.rona`:** hierarki Container, exposed port, bounds, collapse, dan state
  bypass/aktif disimpan di data node Container dan ikut round-trip saat project dibuka
  ulang. Menghapus Container atau reload graph membersihkan cache/preview seluruh child.

## Convert to HAP (disarankan untuk trim/warp/reverse)

Untuk video yang akan sering di-trim, di-warp, di-reverse, atau diubah tempo, format paling
stabil di RONA adalah **MOV + HAP Q** (atau **HAP** untuk file lebih kecil).

1. Klik kanan cell clip video, atau klik kanan file video di panel **Files** (file explorer) → **Convert to HAP...**
2. Pilih preset:
   - **HAP Q ? Standard (Recommended):** kualitas lebih baik, file lebih besar.
   - **HAP ? Performance:** file lebih kecil.
3. Tentukan lokasi output `.mov` (default di folder file asli dengan suffix `_hapq` /
   `_hap`).
4. Klik **Convert**. Proses berjalan di background dengan progress dan tombol Cancel.
5. Setelah selesai, clip otomatis memakai file HAP; trim, cue, warp, envelope, dan ADSR
   tetap dipertahankan. File asli tidak dihapus. Konversi dari panel Files hanya membuat
   file `.mov` baru tanpa mengubah clip yang ada.

Catatan:
- File HAP berukuran besar; gunakan SSD/NVMe dan pastikan ruang disk cukup.
- Video > 1920?1080 di-downscale ke 1080p; audio dikonversi ke AAC 48 kHz stereo.
- HAP Alpha belum tersedia di menu ini karena output RONA saat ini SDR 8-bit.
- RONA tidak membuat proxy H.264 tambahan untuk file HAP (sudah intra-frame).
- `ffmpeg.exe` yang dibundel harus build full (dengan `libsnappy`) agar encoder HAP
  tersedia; script `scripts/fetch-ffmpeg.ps1` sudah mem-pin build tersebut.

## Output eksternal

- Fullscreen output: gunakan tombol/menu output layar di monitor atau menu View.
- Spout2: aktifkan di Preferences/Video atau lewat MCP `video.set_output`; nama sender
  dapat diatur. Pastikan aplikasi penerima Spout berjalan di mesin yang sama.

## Project, autosave, dan crash log

- Project disimpan sebagai paket `.rona` (media ikut dipaketkan).
- **Autosave:** RONA menyimpan snapshot otomatis berkala ketika project berubah ke
  `%LOCALAPPDATA%\Rona\Cache\autosave\pending.rona`. Jika aplikasi crash, buka RONA lagi
  lalu pilih `File > Recover Autosave`. Setelah dipulihkan, gunakan `Save As...`.
- **Crash log:** kejadian crash ditulis ke
  `%LOCALAPPDATA%\Rona\Cache\logs\crash.log`.
- Tetap lakukan `File > Save` manual secara berkala, terutama sebelum live performance.

## Shortcut penting

| Aksi | Shortcut |
|---|---|
| Trigger kolom 1–9 | `1`–`9` |
| Undo / Redo | `Ctrl+Z` / `Ctrl+Y` atau `Ctrl+Shift+Z` |
| New / Open / Save / Save As | `Ctrl+N` / `Ctrl+O` / `Ctrl+S` / `Ctrl+Shift+S` |
| Take di Studio | `Ctrl+Enter` |
| Preferences | `Ctrl+,` |
| Node Editor: palette node | `Tab` atau double-click kanvas kosong |
| Node Editor: copy/cut/paste/duplicate | `Ctrl+C` / `Ctrl+X` / `Ctrl+V` / `Ctrl+D` |
| Node Editor: nudge node | Panah (1 px), `Shift+Panah` (10 px) |
| Node Editor: frame all / selected | `F` / `H` |
| Node Editor: masuk Container | scroll-zoom di atas node, double-click, atau klik kanan -> Enter Container |
| Node Editor: keluar Container | klik breadcrumb, `Esc`, atau klik kanan -> Exit Container (Up) |

## Privasi & layanan lokal

- RONA tidak mengirim telemetry/analytics. Splash/About hanya memeriksa commit terbaru
  repo GitHub publik (bisa dilewati dengan `RONA_NO_SPLASH=1`).
- Server HTML browser-source, Dashboard, dan endpoint kontrol MCP hanya bind ke
  `127.0.0.1` (MCP default port `17890`, override `RONA_MCP_PORT`) dan tidak terbuka ke
  jaringan luar.
- Pengaturan dan cache tersimpan di `%APPDATA%\Rona` dan `%LOCALAPPDATA%\Rona\Cache`.

## Batasan versi Early Alpha

- Fokus rilis awal adalah pondasi: format project, ClipGraph, audio, dan Node Editor bisa
  berubah pada versi berikutnya.
- Node visual/effect graph di ClipGraph dan source Node memakai render CPU; beberapa layer
  di 1080p bisa menurunkan FPS, terutama di GPU/CPU terbatas.
- Source Website/browser memakai CEF dan memakan RAM besar per halaman.
- Node audio-FX di dalam ClipGraph belum dieksekusi penuh (lane `media.audio` sudah
  di-mix; effect visual sudah dieksekusi).
- Belum ada installer/uninstaller otomatis dan belum ada code signing; Windows SmartScreen
  dapat menampilkan peringatan saat pertama kali membuka `rona.exe`.

## Troubleshooting singkat

- **Output hitam / clip tidak muncul:** pastikan layer tidak di-bypass/mute, cell sudah
  di-trigger, source memiliki file yang valid, dan tidak ada clip layer di atasnya yang
  menutupi.
- **Tidak ada suara:** cek device monitoring di Preferences, mute/solo layer, volume clip,
  dan `audio.log`.
- **Node video tidak muncul:** cek node `media.video` tersambung ke `Output`/`clip_output`
  dan file asset masih ada.
- **Aplikasi menutup tak terduga:** buka kembali RONA, cek `crash.log`, dan pilih
  `File > Recover Autosave` bila tersedia.

## Preferences > Video — Composition Canvas

Tab **Video** di Preferences kini punya bagian **Composition Canvas**:

- **Preset**: 16:9 Full HD 1920x1080, HD 1280x720, QHD 2560x1440, 4K UHD 3840x2160,
  9:16 Vertical 1080x1920, 4:3 1440x1080, 1:1 Square 1080x1080, 21:9 Ultrawide 2560x1080,
  dan Custom.
- **Resolution**: width (16–7680 px) dan height (16–4320 px) bisa diisi manual; preset otomatis
  menjadi *Custom* bila ukuran tidak cocok dengan preset.
- Klik **Apply** atau **OK** untuk menerapkan ukuran ke canvas **project yang sedang aktif**
  (sama dengan Composition > Canvas): posisi/scale layer tetap ternormalisasi, sumber live
  yang mengikuti canvas langsung di-resize, dan ukuran tersimpan di file `.rona` saat project
  disimpan. **Cancel** tidak mengubah canvas.
