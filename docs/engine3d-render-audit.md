# Audit Engine 3D — Fitur Render & Kualitas Realtime

Tanggal: 31 Des 2026 (di atas v0.2.11)
Sumber: `src/engine3d/engine3d.h`, `src/engine3d/engine3d.cpp` (D3D11),
`src/engine3d/engine3d_metal.ipp` (Metal), `src/nodes/modules/visual/3d/engine3d_nodes.cpp`,
`node_graph_source.cpp` (jalur `render3d`).

## 1. Ringkasan

- Engine 3D adalah **forward renderer satu pass** (D3D11 di Windows, Metal di macOS)
  dengan output **RGBA8 UNORM (LDR/premultiplied)** lalu di-readback ke CPU (`QImage`).
- Fitur yang sudah ada: **PBR metallic-roughness** (GGX + Fresnel + Lambert), hingga
  **8 direct light** (directional/point/spot; ambient light dilipat ke ambient), **normal
  map**, **AO map + vertex AO**, **emissive map**, **opacity/alpha mask**, **unlit**,
  **environment map equirectangular** (IBL aproksimatif + skybox), **1 shadow map**
  (1024², PCF 3×3), **MSAA 4x opsional**, **tone mapping ACES/Reinhard/linear**,
  **exposure**, **render scale 25–100%**, glTF/GLB (hierarki node, animasi, skinning,
  morph target, material PBR) dan custom mesh (voxel/SDF/space-colonization).
- Yang **belum ada**: **fog** (semua jenis), **depth of field / bokeh**, **SSAO/GTAO**,
  **bloom/glare in-engine**, **HDR render target**, **TAA/FXAA/SSAA >1×**, **motion blur**,
  **color grading/LUT/vignette/grain**, **SSR/GI**, **cascaded/multi shadow map**, mipmap
  tekstur, dan transparency sorting.

## 2. Fitur yang sudah ada

| Kategori | Fitur saat ini | Detail / batasan |
|---|---|---|
| Renderer | Forward single-pass, D3D11 + Metal | Satu render target RGBA8; tonemap+gamma dilakukan di pixel shader per material (dan sky) |
| Output | BGRA8 premultiplied → `QImage` | Readback via staging texture + `memcpy`; bila `render_scale < 1`, node meng-upscale dengan Qt smooth scaling |
| Lighting | PBR-lite: GGX specular, Fresnel-Schlick, Lambert diffuse | Maks **8 light** aktif; directional, point (attenuation `(1-x²)²`), spot (smoothstep cone), ambient (folded); tidak ada area light/rect light |
| Material | Base color (+texture), metallic/roughness (+MR texture G/B), normal map, occlusion map (R), emissive map, opacity/alpha mask cutoff, unlit | Normal map pakai turunan (cotangent frame, tanpa vertex tangent), konvensi OpenGL +Y; `CullMode = NONE` (double-sided); opacity = alpha blending, belum ada sorting transparan |
| Vertex AO | `MeshVertex.ao` (baked per-vertex) | Dipakai shader; dihasilkan `mesh_ao` (SDF/voxel AO) di pipeline generative geometry |
| Shadow | 1 shadow map 1024², PCF 3×3, depth pass khusus | **Hanya light shadow-casting pertama** (directional/spot) yang dipakai; bias tetap 0.002 (tidak diekspos di node); skinned/morphed glTF **tidak** cast shadow; tidak ada CSM |
| Environment | Equirectangular env texture (port `environment`), IBL aproksimatif (diffuse + 1-sample specular), skybox (`environment_background`), intensity & rotation | Belum prefiltered cubemap/PMREM, belum BRDF LUT, belum SSR/probe lokal |
| Geometry | 9 primitive (box, sphere, torus, plane, cylinder, cone, capsule, disc, grid), glTF/GLB, custom mesh, instancer `geo_instancer3d` | glTF mendukung node hierarchy, animasi, skinning, morph target, material + 5 map PBR; instance dari instancer dikirim sebagai GeometryDesc terpisah (bukan GPU instancing) |
| Camera | Perspective, FOV 10–120°, near/far | Transform kamera dari node `camera3d`; tidak ada DoF, orthographic, atau kamera shake bawaan |
| Anti-aliasing | MSAA 4x opsional (didukung D3D11 & Metal) | Tidak ada FXAA/TAA/SMAA; `render_scale` maksimum 1.0 (belum ada supersampling >1×) |
| Tone/Color | Tone map ACES / Reinhard / linear, exposure 0.05–5.0 | Gamma 2.2 manual; belum ada color grading, LUT, vignette, grain, CA |
| Textures | Sampler min/mag/mip linear | Tekstur dibuat **1 mip level** (tanpa mipmap) → berpotensi shimmer/aliasing di jarak jauh |
| Post-FX | Tidak ada di engine | Bisa disusulkan di luar engine: clip effect chain (mis. `bloom`) atau node FX (`bright_contrast`, `colorize`, `color_map`, `comic_ink`, `fx_glitch`, `blend`) setelah `render3d` |

## 3. Fog, Depth of Field, Ambient Occlusion

| Kualitas | Status | Yang tersedia sekarang | Catatan implementasi |
|---|---|---|---|
| **Fog** | **Belum ada** | Tidak ada field fog di `RenderRequest`, shader, atau node `render3d` | Paling murah: tambahkan fog analitik di pixel shader (linear/exp/exp²) berbasis jarak kamera + `fog_color`, `density`, `start`, `end`, `height_falloff` opsional; sky bisa ikut di-fog. Volumetric/ray-marched fog butuh pass terpisah |
| **Depth of Field (DoF)** | **Belum ada** | Tidak ada depth buffer yang diekspos sebagai SRV, tidak ada pass post | Butuh render target warna + depth SRV, hitung Circle of Confusion dari linear depth, blur gather/bokeh (idealnya half-res) lalu composite. Bisa dimulai mode murah: blur berdasarkan jarak fokus + aperture, lalu tingkatkan ke bokeh disc |
| **Ambient Occlusion** | **Sebagian (baked/map saja)** | (1) `mesh_ao` menghitung AO per-vertex via sampling SDF/voxel, (2) `occlusion_texture` (R) di material dengan `occlusion_strength`, (3) `MeshVertex.ao` dipakai di shader | **Belum ada SSAO/GTAO real-time** (screen-space). Untuk SSAO perlu depth buffer sebagai SRV + normal (bisa dari depth reconstruct) + pass half-res + blur bilateral; material AO/vertex AO tetap berguna sebagai detail lokal |

## 4. Hal lain yang mendukung/menghambat kualitas realtime

### Sudah mendukung
- **MSAA 4x** (resolve otomatis di D3D11/Metal).
- **Render scale** 25–100% untuk menjaga FPS di mesin lemah.
- **Tone mapping + exposure** (ACES sudah filmic).
- **Environment map** untuk refleksi/diffuse IBL + background skybox dengan rotasi.
- **PBR map lengkap** untuk glTF dan `material3d`.
- **Shadow map** dengan PCF 3×3 dan shadow strength.
- **Draw call per instance** sudah ada cache GPU mesh/tekstur; material texture di-cache per frame.

### Belum ada / perlu perhatian
1. **HDR pipeline**: render target 8-bit `RGBA8_UNORM` — bloom halus, highlight roll-off, dan post grading terbatas. Perlu `RGBA16F` + pass tonemap terpisah.
2. **Post-processing stack**: bloom/glare, DoF, vignette, grain, chromatic aberration, color grading/LUT, motion blur belum ada di engine.
3. **AA temporal**: belum ada TAA/FXAA; MSAA hanya membantu edge geometri, bukan shading/tekstur.
4. **Supersampling**: `internalScale` di-clamp 1.0; menaikkan batas ke >1 (mis. 1.5–2×) memberi kualitas turun-sampel tanpa pass baru.
5. **Mipmap tekstur**: belum ada mip generation → tekstur bergerak/skala jauh bisa berkedip; tambahkan mip chain + anisotropic sampler.
6. **Shadow**: hanya satu light, resolusi tetap 1024, tanpa cascade/soft shadow lebar, skinned/morphed tidak cast shadow, bias tidak terekspos.
7. **Transparansi**: alpha blended double-sided tanpa sorting/depth pre-pass → urutan objek transparan bisa salah.
8. **Multi-light**: batas 8 light tanpa clustering/forward+; untuk banyak lampu perlu batasan/culling.
9. **IBL**: sampel env tunggal (bukan prefiltered PMREM) → roughness tinggi kurang akurat; belum ada SSR.
10. **Cost readback**: `render3d` menyalin GPU→CPU tiap frame ke `QImage`; di 1080p banyak layer bisa terasa. Static cache belum otomatis untuk `render3d` (dianggap dinamis).
11. **Instancing**: belum GPU instancing; jumlah instance besar menjadi banyak draw call.
12. **Kamera**: belum orthographic, near/far precision standar (bukan reversed-Z).

## 5. Rekomendasi prioritas (real-time quality)

### P0 — murah, dampak besar, tidak mengubah arsitektur fundamental
1. **Fog analitik in-shader**: tambah `fog_color`, `fog_density`, `fog_start`, `fog_end`,
   `fog_height_falloff` ke `RenderRequest` + node `render3d`; hitung di pixel shader dan
   sky. Biaya ~nol, langsung menambah kedalaman visual.
2. **SSAA render scale >1** (0.25–2.0): longgarkan clamp `internalScale`; downscale smooth
   di node. Kualitas naik untuk pengguna GPU kuat.
3. **Mipmap + anisotropic filtering** untuk tekstur material/glTF: hilangkan shimmer.
4. **Perbaiki shadow**: ekspos `shadow_bias`, tambah PCF 5×5 / soft radius, izinkan
   skinned/morphed cast shadow (pakai vertex pose yang sama), dan opsi 2 shadow map
   (directional + spot).
5. **HDR offscreen + tonemap pass**: siapkan `RGBA16F` intermediate agar bloom dan post
   chain berikutnya masuk akal; pertahankan fallback RGBA8 bila format tidak didukung.

### P1 — kualitas sinematik (butuh pass tambahan)
6. **SSAO/GTAO half-res**: depth+normal reconstruction, 8–16 sampel + bilateral blur;
   ekspos `ao_strength`, `ao_radius`, `ao_samples`; gabung dengan AO map/vertex AO.
7. **Bloom/glare in-engine**: threshold + downsample chain (5–6 mip) + upsample additive,
   ekspos `bloom_threshold`, `bloom_intensity`, `bloom_radius`.
8. **Depth of Field**: half-res gather bokeh dari depth + fokus/aperture; mode `auto_focus`
   opsional; mulai dari blur sederhana lalu bokeh disc.
9. **Post color**: vignette, grain, chromatic aberration, lift/gamma/gain atau LUT.
10. **FXAA/FXAA+TAA**: FXAA murah sebagai fallback MSAA off; TAA butuh motion vector
    (bisa dari reprojection kamera/objek statis dulu).

### P2 — lanjutan
11. **Volumetric fog/light shafts** (ray-march half-res, noise 3D).
12. **SSR / reflection probe**, **cascaded shadow maps**, **light clustering** (>8 light),
    **GPU instancing**, **OIT/transparent sorting**, **motion blur**, **physical sky**.

## 6. Kesimpulan

Engine 3D saat ini adalah **forward PBR-lite yang solid untuk realtime** (lighting GGX,
8 light, environment IBL, shadow map, MSAA, tone mapping, glTF lengkap), tetapi belum
memiliki **fog, depth of field, maupun SSAO real-time** — AO yang ada baru AO map/vertex
AO baked (`mesh_ao`). Untuk lompatan kualitas realtime paling efisien: mulai dari
**fog analitik**, **mipmap + SSAA**, **perbaikan shadow**, lalu **HDR pass + bloom**,
**SSAO half-res**, dan **DoF**.

## 7. Status implementasi (31 Des 2026, di atas v0.2.11)

Sudah diimplementasikan di engine (D3D11; Metal sebagian):
- **P0**: fog analitik (linear/exp/exp2 + height falloff) di material & sky shader; SSAA
  `render_scale` 0.25-2.0; mipmap GPU + anisotropic 8x untuk tekstur; `shadow_bias`
  terekspos + PCF 5x5; HDR scene target RGBA16F + pass tonemap terpisah.
- **P1**: SSAO half-res (12 sampel + separable blur); bloom half-res (bright-pass +
  blur H/V); depth of field berbasis depth (blur half-res + CoC); FXAA; post color
  (vignette, grain, chromatic aberration, saturation, contrast).
- **P2 belum**: volumetric fog/light shafts, SSR/probe, CSM, light clustering, GPU
  instancing, OIT/transparent sorting, motion blur, TAA, shadow untuk skinned/morphed,
  multi shadow map. Backend Metal baru mendapat fog/shadow/mip/SSAA; rantai post HDR
  lanjutan masih D3D11.

Selector performa di node `render3d`: `render_mode` = `legacy` / `fast` / `balanced` /
`cinematic` / `custom`, dengan toggle dan intensitas per fitur.
