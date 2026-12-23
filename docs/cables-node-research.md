# Riset modul node: Cables (op) vs RONA (Node Editor)

Status: **riset awal**, ditulis 22 Desember 2026.
Sumber yang diperiksa:

- `cables-cli` 0.26.0 (repo `cables-gl/cables-cli`, folder `Riset Node Base/cables-cli`)
- Cables Standalone 0.12.1 Windows (`resources/app.asar`: `dist/ops/base` 1797 core op,
  `dist/ops/extensions` 29 koleksi / 972 op, `dist/ui/js/cables.ui.js`)
- Patch `Array fun` (`cables_Array_fun_patch_2/Array_fun.cables`, 43 op, 58 link) dan
  project hasil rebuild di `projects/array_fun_rebuild/`
- RONA commit `1ffad95` + perubahan kerja yang ada di working tree

Dokumen ini membandingkan cara Cables menyusun "modul" (op) dengan sistem node RONA
saat ini, lalu merumuskan celah dan rekomendasi arsitektur modul node RONA.

---

## 1. Anatomi modul Cables (op)

### 1.1 Satu op = satu folder

```
dist/ops/base/Ops.Gl.ImageCompose.DrawImage_v3/
    Ops.Gl.ImageCompose.DrawImage_v3.js      logika op (JS)
    Ops.Gl.ImageCompose.DrawImage_v3.json    metadata + layout port
    att_drawimage.frag                       attachment shader (GLSL)
    att_drawimage.vert
    screenshot.png                           thumbnail editor
```

Nama folder = nama op. Sufiks `_vN` menandai versi op (konstanta
`CABLES.OP_VERSION_PREFIX = "_v"`). Op lama tetap tersedia berdampingan dengan versi
barunya (`Ops.Gl.ImageCompose.DrawImage_v2`, `_v3`, ...).

### 1.2 Metadata JSON (`*.json`)

Field yang lazim (contoh `DrawImage_v3.json`, `Timer_v2.json`, `MeshInstancer_v4.json`):

| Field | Isi |
|---|---|
| `id` | UUID op (dipakai project untuk `opId`) |
| `summary` | deskripsi satu baris untuk editor |
| `layout.portsIn` / `layout.portsOut` | daftar port: `type`, `name`, `subType`, `objType`, `values`, `group` |
| `author`, `authorName`, `created` | kepemilikan |
| `coreLibs` | library inti yang dibutuhkan (`cgl`, ...) |
| `changelog`, `docs`, `issues`, `youtubeids`, `exampleProjectId`, `license`, `isReleased` | dokumentasi & rilis |

Kode tipe port di layout (`CABLES.OP_PORT_TYPE_*`):

| Kode | Konstanta | Arti |
|---|---|---|
| `0` | `VALUE` / `NUMBER` | skalar; `subType`: `number`, `integer`, `boolean` |
| `1` | `FUNCTION` / `TRIGGER` | trigger / aliran eksekusi |
| `2` | `OBJECT` / `TEXTURE` | objek; `objType`: `texture`, `geometry`, `shader` |
| `3` | `ARRAY` | array angka (mis. posisi, rotasi, warna) |
| `4` | `DYNAMIC` | port dinamis (mis. `Ops.Ui.PatchInput`) |
| `5` | `STRING` | teks |

Di file `.js`, port dibuat lewat API `op.in*` / `op.out*`; layout JSON hanyalah cermin
statis untuk editor dan dokumentasi.

### 1.3 API op di JavaScript

Contoh `Ops.Anim.Timer_v2.js` (nilai + trigger + anim frame):

```js
const
    inSpeed = op.inFloat("Speed", 1),
    playPause = op.inBool("Play", true),
    reset = op.inTriggerButton("Reset"),
    inSyncTimeline = op.inBool("Sync to timeline", false),
    outTime = op.outNumber("Time");

op.setPortGroup("Controls", [playPause, reset, inSpeed]);
const timer = new CABLES.Timer();
playPause.onChange = setState;          // callback saat nilai port berubah
op.patch.addOnAnimFrame(op);            // didaftarkan ke loop animasi patch
```

Contoh texture effect `Ops.Gl.ImageCompose.DrawImage_v3.js`:

```js
const
    render = op.inTrigger("render"),
    blendMode = CGL.TextureEffect.AddBlendSelect(op, "blendMode"),
    amount = op.inFloatSlider("amount", 1),
    image = op.inTexture("Image"),
    inAlphaMask = op.inBool("Alpha Mask", false),
    alphaSrc = op.inDropDown("Mask Src", ["alpha channel", "luminance", "luminance inv"], "luminance");
```

Contoh geometri + array `Ops.Gl.Meshes.SimpleSpline.js`:

```js
const
    render = op.inTrigger("Render"),
    inPoints = op.inArray("Points"),
    numPoints = op.inInt("Num Points"),
    strip = op.inBool("Line Strip", true),
    outGeom = op.outObject("Geometry"),
    texCoords = op.inSwitch("TexCoords", ["0", "0-1", "Random", "Fill"], "0"),
    next = op.outTrigger("Next");

const cgl = op.patch.cgl;
const geom = new CGL.Geometry("simplespline");
outGeom.set(geom);
const mesh = new CGL.Mesh(cgl, geom);
```

Contoh instancing `Ops.Gl.MeshInstancer_v4.js` (potongan):

```js
const
    exe = op.inTrigger("exe"),
    geom = op.inObject("geom", null, "geometry"),
    inScale = op.inFloat("Scale", 1),
    inTranslates = op.inArray("positions", 3),
    inRot = op.inArray("Rotations", 3),
    inBlendMode = op.inSwitch("Material blend mode", ["Multiply", "Add", "Normal"], "Multiply");
```

Pola yang terbaca dari op-op tersebut:

- **Port masuk**: `inTrigger`, `inFloat`, `inFloatSlider`, `inInt`, `inBool`, `inTexture`,
  `inArray(name, dimensi)`, `inObject(name, default, objType)`, `inDropDown`, `inSwitch`,
  `inTriggerButton`.
- **Port keluar**: `outTrigger`, `outNumber`, `outTexture`, `outObject`, `outArray`.
- **Callback**: `port.onChange` untuk nilai, `trigger.onTriggered` untuk eksekusi.
- **Grup port**: `op.setPortGroup(label, ports)` → panel parameter berkelompok.
- **Akses engine**: `op.patch.cgl` (context WebGL), `CGL.TextureEffect`,
  `CGL.Geometry`, `CGL.Mesh`, `op.shader`/ShaderGraph.
- **Shader sebagai attachment**: file `.frag`/`.vert` di folder op yang sama
  (`att_drawimage.frag`, `att_instancer_body.vert`, ...).
- **Animasi**: `op.patch.addOnAnimFrame(op)`.
- **Lifecycle**: op punya `init`/`onDelete` dsb. (dipakai untuk melepas buffer/mesh).

### 1.4 Model eksekusi Cables

- **Data flow**: nilai/objek/array/texture mengalir lewat port dari output ke input.
- **Control flow (trigger)**: op yang "dieksekusi" punya port `inTrigger` (mis.
  `render`, `exe`) dan `outTrigger` (`Next`, `trigger`, `Trigger Out`). Trigger induk
  memanggil `onTriggered` anak secara berurutan → membentuk rantai render.
  `Ops.Trigger.Sequence` memecah satu trigger menjadi `trigger 0..N` berurutan;
  `TriggerOnce`, `GateTrigger`, `TriggerLimiter` mengatur kapan cabang dijalankan.
- **Texture effect chain**: `ImageCompose_v2` (inTrigger `Render`, outTrigger `Next`,
  inInt `Width`/`Height`, outObject `texture_out`) merender ke tekstur lalu memanggil
  `Next`; `DrawImage_v3` menerima `Image` (texture) dan `render`, memproses lewat shader
  attachment, lalu meneruskan trigger. Efek berantai = pipeline multi-pass.
- **Render-to-texture & mesh**: `RenderToTexture` (render → `texture`), `CablesLogo`
  (mesh), `MeshInstancer_v4` (menggambar `geom` di banyak `positions`), `SimpleSpline`
  (membangun `Geometry` dari array `Points`).
- **Konversi nama saat load**: standalone 0.12.1 masih bisa memuat `.cables` hasil export
  editor web yang memakai nama op lebih baru dan memetakannya otomatis ke op standalone,
  mis. `Ops.Gl.TextureEffects.ImageCompose_v2` → `Ops.Gl.ImageCompose.ImageCompose_v2`,
  `Ops.Sequence` → `Ops.Trigger.Sequence`, `Ops.Value.Number` → `Ops.Number.Number`,
  `Ops.Gl.Matrix.Transform` → `Ops.Graphics.Transform`,
  `Ops.Deprecated.Anim.RelativeTime` → `Ops.Extension.Deprecated.RelativeTime`.
- **Op pengguna**: `Ops.User.<nama>.<Op>` ikut disimpan di folder project (`ops/users/...`)
  dan dimuat bersama project; tidak ada di katalog inti.

### 1.5 Format project Cables

- Export patch (`.cables` dari web): `{ _id, shortId, name, ops[], ui, export }`; tiap op
  `{ opId, objName, id, uiAttribs, portsIn[{name,value,links}], portsOut[{name,value,links}] }`;
  link ditulis di port penerima: `{ portIn, portOut, objIn, objOut }`.
- Project native standalone: `{ _id, shortId, name, ops[], ui, summary, opsHash, buildInfo,
  created, updated, screenshot }`; tiap op `{ opId, id, attribs, uiAttribs, portsIn, portsOut }`
  dengan `opId` = id op di katalog standalone dan `id` pendek (mis. `2gw3xthtg`).

---

## 2. Sistem node RONA saat ini

### 2.1 Model graph & metadata (`src/nodes/core/`)

```cpp
enum class NodePortType { Texture, Audio, Float, Midi };
enum class NodeDomain   { Visual, Audio };
enum class NodeCategory { VisualSource, VisualEffect, AudioInstrument, AudioEffect, Utility, Midi };

struct NodePortSpec  { std::string name; NodePortType type; };
struct NodeParamSpec { enum class Type { Float, Color, Choice, Bool, Text };
                       std::string key, label; Type type;
                       float minimum, maximum, default_value; bool default_bool;
                       std::string default_text; std::vector<std::string> choices; };
struct NodeTypeSpec  { std::string type, label; NodeDomain domain; NodeCategory category;
                       std::vector<NodePortSpec> inputs, outputs;
                       std::vector<NodeParamSpec> params; };
```

- `NodeGraph { version=1, nodes[], cables[], exposed[], view }`
  - node `{ id, type, x, y, width, height, params(json), data(json) }`
  - cable `{ from, from_port, to, to_port }`
  - exposed `{ node, key }` → parameter Float yang dipin ke Clip panel
- `compileNodeGraph()` memvalidasi kabel (tipe port harus sama, id valid, tidak ada
  cycle), menyusun urutan topologis `CompiledGraph::order`, dan me-rewire kabel melewati
  node `bypass`.
- `NodeRegistry`: katalog global. Registrar bawaan didaftarkan eksplisit di
  `node_registry.cpp`: `visual.source`, `visual.fx`, `visual.particles`,
  `audio.instrument`, `audio.fx`, `utility`, `midi`. Ada boundary
  `registerSpecModule(moduleId, registrar)` untuk modul masa depan.
- `node_spec_builder.h`: `visualNode()` / `audioNode()` + `floatParam`, `boolParam`,
  `textParam`, `colorParam`, `choiceParam`. `visualNode()` otomatis menambahkan input port
  Float untuk setiap param Float (modulasi).
- `nodeGraphIsStatic(graph)`: daftar putih tipe node statis + pengecekan parameter
  (`speed <= 0` untuk `noise`/`checker`/`pattern`/`hypercube`, animasi tidak aktif untuk
  `animation_transform`). Tipe yang tidak dikenal dianggap time-dependent.

### 2.2 Implementasi modul (`src/nodes/modules/`)

```
visual/source/   generator & sumber visual (hypercube, particle_morph, typography, ...)
visual/fx/       prosesor visual (visual_fx_nodes.cpp)
visual/particles/ particle pipeline (particle_nodes.cpp, particle_pipeline.cpp)
audio/instrument/, audio/sequencer/, audio/fx/, audio/shared/
midi/
utility/         utility_nodes.cpp (output, timer, math_op, envelope, lfo, audio_output,
                 audio_analyze, frame)
```

Contoh spec (`utility_nodes.cpp`):

```cpp
out.push_back(audioNode(
    "timer", "Timer", {}, {{"out", NodePortType::Float}},
    {choiceParam("mode", "Mode", {"seconds", "beats", "pingpong"}, "seconds"),
     floatParam("speed", "Speed", -20.0f, 20.0f, 1.0f), ...}));

out.push_back(visualNode(
    "frame", "Group Frame", {}, {},
    {textParam("title", "Title", "Group"), colorParam("color", "Color", "#3A7F6E"), ...}));
```

Node yang saat ini punya implementasi runtime (dari dispatch `node_graph_source.cpp`):
`animation_transform`, `arpeggiator`, `audio_analyze`, `audio_displace`, `audio_output`,
`audio_ribbon`, `bassline_generator`, `blend`, `bouncing_balls`, `bright_contrast`,
`checker`, `cloner`, `color_map`, `colorize`, `drop_shadow`, `drum_player`,
`drum_sequencer`, `drum_synth`, `envelope`, `euclidean_sequencer`, `frame`, `fx_glitch`,
`gradient`, `granulator`, `hypercube`, `image`, `kaleidoscope`, `karplus_strong`, `lfo`,
`lsystem`, `m185_sequencer`, `math_op`, `metaballs`, `metallic`, `midi_clock_out`,
`midi_in`, `midi_layer`, `midi_out`, `model_d`, `noise`, `orbit_camera`, `output`,
`parametric_3d`, `particle_morph`, `particle_render`, `particle_simulate`, `pattern`,
`points_generator`, `pumper`, `reaction_diffusion`, `sequencer`, `shape`, `solid`,
`strobe`, `stutter`, `svg`, `switcher`, `synth`, `testcard`, `text`, `timer`, `trails`,
`transform`, `transient_shaper`, `voronoi`, `wavetable`, dll.

### 2.3 Runtime visual (`src/nodes/runtime/node_graph_source.cpp`)

- **Pull-based, topologis**: `renderVisual()` mengiterasi `compiled.order`; tiap node
  visual menulis `QImage` ke `VisualRenderPool::slotImages[index]`, lalu
  `pool.nodeOutputs[index]` menunjuk hasilnya. Tidak ada trigger/exec chain.
- **Input dibaca dengan lambda lokal**: `inputImage("in")` / `inputImagePtr(port)` untuk
  Texture, `evalParam(key, default)` untuk param yang bisa dimodulasi Float, serta
  `inputParticlePtr(port)` untuk payload partikel.
- **Satu `if/else if` raksasa** berdasarkan `node.type` (± 3500 baris) — semua tipe visual
  dan modulator audio bercampur di satu fungsi.
- **Biaya per frame**: tiap node visual merender satu `QImage` penuh
  (`Format_ARGB32_Premultiplied`, ukuran frame output). `prepareVisualPlan()` menandai
  node visual yang tidak reachable dari `output` agar dilewati, dan meng-cache rencana per
  `graphVersion`. Ada fast-path vektor (`shape`/`pattern` → `transform`) dan
  `pureVectorFinal`.
- **Node audio di jalur visual**: `timer` dan `math_op` dievaluasi di clock visual; node
  audio lain memakai `LiveAudioTelemetry` (hasil DSP 48 kHz) bila graph audio aktif, atau
  fallback engine (`VisualFallbackModulator`) bila tidak. Nilainya masuk `floatOutputs`.
- **Audio thread** (`audioThreadMain`): 48 kHz, blok `kNodeGraphAudioBlockFrames = 512`
  frame, memanggil `renderAudioBlock()` (didefinisikan di file yang sama,
  `node_graph_source.cpp`), lalu `obs_source_output_audio`.
- **Preview editor**: `renderNodeGraphPreview(..., previewAll=true)` merender semua node
  visual agar tiap kartu bisa menampilkan outputnya sendiri.
- **Payload non-gambar lewat port Texture**: pipeline partikel (`ParticleState`)
  "menumpang" port Texture agar compiler tetap strict; komentar di `utility_nodes.cpp`
  menjelaskan pola ini.
- **Interaksi dengan OBS**: `nodeRender` mengunggah frame ke tekstur OBS (`GS_BGRA`).

### 2.4 Editor & persistensi

- Editor (`node_editor_window.cpp`) membaca metadata dari `core::findNodeType()` dan
  `defaultParams()`, tidak menduplikasi definisi.
- Graph disimpan sebagai JSON di `clip.source.settings.graph` dan round-trip `.rona`;
  field `params`/`data` yang tidak dikenal dipertahankan.
- Setiap node visual baru: metadata + render + test + dokumentasi (lihat
  `docs/node-editor-masterprompt.md`).

---

## 3. Perbandingan konsep

| Konsep | Cables | RONA sekarang | Selisih |
|---|---|---|---|
| Unit modul | folder op: `*.js` + `*.json` + attachment `.frag/.vert` | file C++ per keluarga + entri di `register*NodeSpecs` + cabang `if/else` di runtime | Rona belum punya kontrak modul mandiri (spec + runtime + aset dalam satu unit) |
| Metadata | `*.json` (`layout`, `summary`, `coreLibs`, `changelog`, ...) | `NodeTypeSpec` (`label`, `domain`, `category`, ports, params) | Metadata Rona lebih ringkas; belum ada versi op (`_vN`), deskripsi, dokumentasi, ikon |
| Tipe port | Trigger, Value (number/int/bool), Object (texture/geometry/shader), Array, Dynamic, String | Texture, Audio, Float, Midi | Rona belum punya Bool/Int/String/Trigger/Object/Array |
| Kontrol eksekusi | Trigger chain (`inTrigger` → `onTriggered` → `outTrigger`) + `Sequence`/`Gate`/`TriggerOnce` | Urutan topologis pull; tidak ada exec flow | Tidak ada padanan `Sequence`, `TriggerOnce`, `GateTrigger`, `TriggerLimiter` |
| Texture | `inTexture`/`outTexture`, efek berantai multi-pass, `RenderToTexture` dengan resolusi sendiri | `QImage` penuh per node, ukuran = frame output | Belum ada tekstur beresolusi bebas / render-to-texture / multi-pass |
| Shader | attachment GLSL + `CGL.TextureEffect` + `op.shader` | CPU `QPainter`/loop piksel | Belum ada GPU shader di node graph |
| Geometri / instancing | `CGL.Geometry`, `CGL.Mesh`, `inArray(name, dim)`, `MeshInstancer`, `SimpleSpline` | Pipeline partikel internal (`ParticleState` lewat port Texture) | Belum ada tipe port Array/Geometry umum |
| Parameter | port nilai + `setPortGroup` + `inSwitch`/`inDropDown` | `NodeParamSpec` Float/Color/Choice/Bool/Text + input Float otomatis untuk modulasi | Cukup dekat; Rona tidak punya Int/String/Trigger button |
| Op pengguna/plugin | `Ops.User.*` di folder project; user op dari katalog | boundary `registerSpecModule`, `.ronaplugin` masih rencana | Belum ada format plugin |
| Animasi | `op.patch.addOnAnimFrame(op)`, `Timer`, `SineAnim`, `AnimNumber` | `animation_transform` keyframe; `timer`/`lfo`/`envelope` | Belum ada animasi angka umum (`AnimNumber`), `SineAnim`, `Sequence` |
| Staticness | tiap op tahu kapan dirinya animasi | daftar putih hard-coded di `nodeGraphIsStatic()` | Node baru wajib didaftarkan manual di daftar statis |
| Preview | thumbnail `screenshot.png` + texture preview | kartu node menampilkan output via `previewAll` | Rona sudah setara/lebih baik untuk preview live |

---

## 4. Gap analysis (apa yang perlu ditiru, apa yang tidak)

### 4.1 Yang layak ditiru

1. **Kontrak modul mandiri**: satu node = metadata + implementasi runtime + (opsional)
   aset + test, terdaftar lewat satu registrar. Ini memutus monolit `if/else` di
   `node_graph_source.cpp` dan membuka jalan `.ronaplugin`.
2. **Deskripsi & versi op**: `description`, `version`/suffix, `icon`/kategori, changelog
   ringkas di `NodeTypeSpec`; membantu editor, dokumentasi, dan migrasi.
3. **Tipe data yang kurang**: minimal `Bool`, `Int`, `String` (atau perluas `NodeParamSpec`),
   lalu `Array` (vector float/vec3) untuk pola instancing/points.
4. **Tekstur beresolusi node**: di Cables, `ImageCompose_v2` punya `Width`/`Height`
   sendiri (patch Array fun memakai `texture size = 640` dibagi 6 → tekstur kecil), lalu
   di-upscale oleh `DrawImage`. Di Rona semua node visual merender frame penuh; menambah
   "texture kecil" + operasi sampling/resize akan menghemat CPU dan membuka efek tekstur
   (grid, circle, gradient, dither, compose).
5. **State machine/animasi kecil**: `Sequence`, `TriggerOnce`, `GateTrigger`,
   `TriggerLimiter`, `Toggle`, `AnimNumber`, `SineAnim` — di Rona bisa diwujudkan sebagai
   node stateful tanpa trigger chain (state per node di pool runtime, dipicu waktu/beat).
6. **Pipeline geometri/instancing** untuk efek seperti Array fun (MeshInstancer + spline):
   di Rona bisa memakai ulang pola `ParticleState` (payload di port Texture) atau menambah
   port `Array`/`Geometry`.
7. **Metadata staticness di spec** (`bool timeDependent` atau `bool isStatic(params)`),
   bukan daftar putih terpisah di `node_graph.cpp`.

### 4.2 Yang tidak perlu ditiru mentah-mentah

- **Trigger chain penuh**: Rona sudah punya urutan topologis + `bypass`; menambah exec
  flow akan menduplikasi compiler dan membingungkan editor. Cukup node stateful yang
  dievaluasi berbasis waktu/beat.
- **JS + GLSL attachment**: Rona C++20/Qt6; shader bisa ditambahkan nanti sebagai
  attachment `.frag`/`.vert` bila runtime pindah ke GPU, bukan bagian fase awal.
- **Sub-patch (`Ops.Ui.SubPatch`)** dan `PatchInput`/`PatchOutput` dinamis: belum perlu
  sebelum plugin system ada.
- **Katalog 2700+ op**: fokus ke node yang dipakai patch nyata (lihat bagian 5).

---

## 5. Peta op patch `Array fun` → node RONA

Patch Array fun (43 op, 58 link) adalah studi kasus bagus karena memakai hampir semua
pola Cables: texture effect chain, geometri, instancing, array, trigger, animasi.

| Op Cables di patch | Fungsi | Padanan RONA | Status |
|---|---|---|---|
| `Ops.Gl.MainLoop` | loop frame | playhead/transport OBS Rona | tidak perlu node |
| `Ops.Trigger.Sequence` | memecah trigger berurutan (16 langkah) | belum ada | **baru** (state/order node) |
| `Ops.User.ratsnake.PerformanceNoselect` | overlay FPS | perf internal Rona (`RONA_PROF`) | tidak perlu |
| `Ops.Gl.ImageCompose.ImageCompose_v2` (×2) | render texture dengan ukuran sendiri | belum ada (setara `RenderToTexture` beresolusi) | **baru** |
| `Ops.Gl.ImageCompose.GridTexture` | tekstur grid | `checker`/`pattern` (pola 2D langsung ke frame) | sebagian |
| `Ops.Gl.ImageCompose.WaveformGradient_v2` | gradient bergelombang | `gradient` (linear) | sebagian |
| `Ops.Gl.ImageCompose.DrawImage_v3` (×2) | gambar tekstur ke frame (blend/transform) | `blend` + `transform` | sebagian |
| `Ops.Gl.ImageCompose.CircleTexture_v3` (×2) | tekstur lingkaran | `shape` (vektor) | sebagian |
| `Ops.Gl.ImageCompose.Dither` | dithering | belum ada | **baru** |
| `Ops.Gl.ImageCompose.Noise.PerlinNoise` | Perlin noise | `noise` (tile noise sederhana) | sebagian |
| `Ops.Gl.RenderToTexture` | render mesh ke tekstur | belum ada | **baru** |
| `Ops.Graphics.Meshes.CablesLogo` | mesh logo | belum ada | **baru** |
| `Ops.Graphics.Meshes.Circle` | mesh lingkaran | `shape` (2D) | beda domain |
| `Ops.Gl.TextureToPointArray3` | tekstur → array posisi 3D | pipeline partikel internal | belum umum |
| `Ops.Gl.MeshInstancer_v4` | instancing mesh di array posisi | `particle_render`/`particle_simulate` (khusus) | **baru** (umum) |
| `Ops.Gl.Meshes.SimpleSpline` | spline dari array titik | belum ada | **baru** |
| `Ops.Gl.Shader.BasicMaterial_v3` (×2) | material + render mesh | belum ada | **baru** |
| `Ops.Graphics.Transform` | matriks transform | `transform` | ada |
| `Ops.Gl.ShaderEffects.AreaTranslateFBMNoise` | distorsi FBM | belum ada | **baru** |
| `Ops.Array.Array3Multiply`, `Ops.Array.Math.ArraySin` | operasi array | belum ada | **baru** |
| `Ops.Anim.Timer_v2` (×3) | timer | `timer` | ada |
| `Ops.Anim.SineAnim` (×2) | animasi sinus | `lfo` (sine) | mendekati |
| `Ops.Anim.AnimNumber` | tween angka | keyframe `animation_transform` | sebagian |
| `Ops.Extension.Deprecated.RelativeTime` | waktu relatif | `timer` | ada |
| `Ops.Math.Divide` (×2), `Ops.Math.Sum`, `Ops.Math.Compare.GreaterThan` | matematika | `math_op` (satu node, pilihan `op`) | ada |
| `Ops.Number.Number` (×2) | konstanta angka | param Float | ada |
| `Ops.Boolean.ToggleBool`, `Ops.Boolean.BoolToNumber_v2` | toggle | belum ada | **baru** |
| `Ops.Trigger.TriggerOnce`, `TriggerLimiter`, `GateTrigger` | kontrol trigger | belum ada | **baru** |
| `Ops.Value.ToggleNumber` | pilih nilai saat toggle | belum ada | **baru** |

Kesimpulan peta: inti matematika/waktu sudah tercover Rona; yang hilang adalah
**lapisan tekstur/efek, geometri/instancing, array, dan state/trigger**.

---

## 6. Rekomendasi arsitektur modul node RONA

Prinsip: pertahankan keunggulan Rona (satu `NodeTypeSpec`, compiler topologis, preview
per node, audio realtime) sambil mengambil modularitas Cables.

### 6.1 Kontrak modul

Usulkan setiap keluarga node menjadi satu modul dengan dua sisi terdaftar:

```cpp
// core (sudah ada)
void registerVisualFxNodeSpecs(std::vector<NodeTypeSpec>& out);

// baru: runtime registry, satu tempat per tipe
struct NodeRenderContext {
    const core::NodeGraphNode& node;
    const core::NodeTypeSpec& spec;
    const core::json& params;
    double time, beat;
    int width, height;
    // akses input/output generik: image, float, particle/array, scratch
};
using NodeRenderFn = void (*)(NodeRenderContext& ctx);
void registerVisualNodeRenderers(std::unordered_map<std::string, NodeRenderFn>& out);
```

- `node_graph_source.cpp` berubah dari `if/else` raksasa menjadi lookup
  `renderers.find(node.type)`; node khusus yang butuh akses penuh (transform vektor,
  output, switcher, particle) tetap punya jalur khusus terdokumentasi.
- Satu folder modul (`src/nodes/modules/visual/fx/texture/`) berisi spec + renderer +
  helper + test; `CMakeLists.txt` menambah file lewat daftar modul.

### 6.2 Metadata yang ditambah ke `NodeTypeSpec`

- `std::string description;` (satu baris, untuk tooltip/picker)
- `int version = 1;` atau konvensi tipe `_v2` bila perlu migrasi
- `bool timeDependent = false;` (menggantikan daftar putih di `nodeGraphIsStatic`)
- opsional `std::string icon;`
- perluas `NodeParamSpec::Type` dengan `Int`, atau tambahkan `NodePortType::Bool/Int/String`
  bila nilai perlu mengalir lewat kabel (bukan hanya param).

### 6.3 Tipe data & tekstur

- **Tahap 1 (murah, berdampak)**: texture effect node dengan resolusi internal tetap
  (mis. 256/512/640) disimpan di `VisualRenderPool` sebagai `QImage` tambahan per node;
  node hilir (`draw_image`, `blend`, `transform`) sudah bisa mengambil `QImage` ukuran
  berapa pun (lihat `inputImage` yang mengembalikan `const QImage&`).
- **Tahap 2**: `NodePortType::Array` (vector<float> + dimensi) dan/atau `ParticleState`
  generik (`PointCloud`) untuk posisi 3D, spline, instancing.
- **Tahap 3 (opsional)**: GPU path/shader attachment bila CPU jadi bottleneck; kontrak
  modul tetap sama (spec + renderer + attachment).

### 6.4 Node stateful tanpa trigger chain

Untuk `Sequence`, `TriggerOnce`, `GateTrigger`, `TriggerLimiter`, `Toggle`, `AnimNumber`,
`SineAnim`: simpan state kecil per node di `VisualRenderPool` (di-reset saat
`graphVersion` berubah atau saat clip restart), evaluasi berdasarkan `time`/`beat`.
`timer`, `lfo`, `envelope`, dan sequencer yang ada sudah memakai pola ini.

### 6.5 Plugin & op pengguna

- `NodeRegistry::registerSpecModule()` sudah menjadi boundary yang tepat; tambahkan
  pasangan `registerRenderModule()` dan (nanti) pemuat `.ronaplugin` yang mendaftarkan
  keduanya dari satu paket.
- Jangan meniru format folder `ops/users/...` Cables; cukup satu format paket Rona.

### 6.6 Konvensi penamaan & kategori

- `type` snake_case (`grid_texture`, `circle_texture`, `draw_image`, `image_compose`,
  `dither`, `perlin_noise`, `mesh_instancer`, `simple_spline`, `array_sin`, ...).
- Kategori mengikuti `NodeCategory` yang ada; node tekstur/efek masuk `VisualEffect`,
  generator masuk `VisualSource`, kontrol waktu/logika masuk `Utility`.
- Setiap node baru: spec + renderer + test pixel-probe + entri di dokumen ini/README modul.

---

## 7. Urutan implementasi yang disarankan

| Fase | Isi | Alasan |
|---|---|---|
| A | Registry renderer modul + `description`/`timeDependent` di spec + lookup menggantikan sebagian `if/else` | fondasi, tanpa mengubah perilaku node lama |
| B | Generator tekstur beresolusi node: `grid_texture`, `circle_texture`, `waveform_gradient`, `perlin_noise`, `dither` | bahan dasar efek; CPU-friendly karena tekstur kecil |
| C | Efek tekstur: `image_compose` (resolusi + clear/transparent), `draw_image` (blend/transform/crop), `render_to_texture` | meniru texture effect chain Cables |
| D | Logika & animasi: `sequence`, `trigger_once`, `gate`, `toggle`, `anim_number`, `sine_anim` | menggantikan bagian trigger di patch Array fun |
| E | Array & geometri: `array_math`, `simple_spline`, `circle_mesh`, `mesh_instancer`, `basic_material`, `transform_matrix` | efek 3D/instancing seperti Array fun |
| F | Paket plugin `.ronaplugin` | membuka modul pihak ketiga |

---

## 8. Catatan praktis (cara mengintip op Cables)

- Semua source op standalone ada di `cables-standalone-0.12.1/resources/app.asar`
  (arsip; bisa dibaca manual dengan header asar atau diekstrak).
- Op contoh yang representatif:
  - nilai + trigger + anim frame: `Ops.Anim.Timer_v2`
  - texture effect + shader attachment: `Ops.Gl.ImageCompose.DrawImage_v3`
  - render target berukuran sendiri: `Ops.Gl.ImageCompose.ImageCompose_v2`
  - geometri + array: `Ops.Gl.Meshes.SimpleSpline`
  - instancing: `Ops.Gl.MeshInstancer_v4`
  - material/shader: `Ops.Gl.Shader.BasicMaterial_v3`
  - mesh statis: `Ops.Graphics.Meshes.CablesLogo`, `Ops.Graphics.Meshes.Circle`
- Katalog nama op standalone ada di `%APPDATA%\cables_electron\gen\oplookup.json`
  (`names`: nama → id, `ids`: id → nama).
- Patch Array fun yang sudah jalan di standalone: `projects/array_fun_rebuild/`.
