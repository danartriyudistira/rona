# Rona examples

## `cables-gltf-loader.syntetika`

Contoh integrasi Cables di Rona, memakai patch publik
[GltfLoader Example](https://cables.gl/edit/Wy3aN4) karya `pandur`.

- Satu clip Cables pada Layer 1 / Column 1.
- Project sudah membawa **export HTML** Cables beserta `DamagedHelmet.glb`, `js/patch.js`,
  dan aset lainnya di dalam paket `.syntetika`.
- Jadi contoh ini **offline**: tidak perlu internet dan tidak perlu plugin Cables untuk
  memutar clip.
- Plugin Cables Standalone hanya dibutuhkan untuk mengedit patch lewat tombol **Editor**
  (setelah file `.cables` di-attach di panel Clip > Patch).

Cara mencoba:

1. Buka file `.syntetika` ini di Rona.
2. Trigger clip `GltfLoader Example` di Layer 1 / Column 1.
3. Preview dan Composition Monitor langsung menampilkan model 3D.
4. Panel **Clip > Virtual Input** menyediakan Scroll, Mouse X/Y, dan tombol klik
   seperti clip HTML; nilainya bisa dianimasikan lewat modulasi.
5. Panel **Clip > Source** menampilkan **Export** ke file HTML yang sudah diekstrak Rona
   ke cache project.

Untuk mengedit patch:

1. Buka `GltfLoader.cables` dari folder patch Cables Anda di Cables Standalone.
2. Simpan/ekspor ulang ke HTML.
3. Di Rona, panel Clip > **Patch** untuk attach file `.cables`, dan **Export** untuk
   attach HTML hasil ekspor.
