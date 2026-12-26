# RONA Default / Demo Assets

Folder ini adalah **folder asset default/demo RONA** yang ikut dipaket dan diinstal:

- Di paket rilis (ZIP/DMG): terinstal **di dalam** aplikasi sebagai
  `Rona.app/Contents/Resources/resources/demo/` (dan `resources/demo/` di build Windows),
  dibaca lewat `Paths::demoAssetsDir()` — tidak ada folder `media/demo` terpisah di luar app.
- Di build development: `media/demo/` di repo disalin ke `build/bin/resources/demo/`.
- Di panel **Files**, folder ini otomatis muncul di **Favorites** sebagai *Demo Assets*.

Struktur yang disarankan:

```text
media/demo/
├── audio/   .wav .mp3 .ogg .flac .m4a   (loop, one-shot, stem)
├── video/   .mp4 .mov (H.264 / HAP)     (loop, footage pendek)
├── image/   .png .jpg                   (badge, texture, overlay)
├── gltf/    .glb (disarankan texture embedded) atau .gltf + file pendukung
├── svg/     .svg statis / animasi SMIL (node SVG)
└── web/     opsional HTML/CSS/JS lokal
```

Catatan:

- Saat project `.rona` disimpan, media yang direferensikan tetap ikut dibundel ke
  `visuals/media/` di dalam paket project, jadi project tetap portabel.
- Untuk glTF gunakan `.glb` self-contained bila memungkinkan.
- SVG node dan Website inline code tersimpan langsung di dalam graph/source JSON.
- Override path untuk test/portable run: `RONA_DEMO_ASSETS_DIR=/path/ke/demo`.

## Isi aset saat ini

- `audio/` — 6 loop MP3 (`loop-amen-120bpm`, `loop-bass-125bpm`, `loop-drum-100bpm`,
  `loop-guitar-b-minor-120bpm`, `loop-pluck-g-minor-124bpm`, `loop-trap-140bpm`) +
  `rona-pulse.wav`.
- `video/` — 6 video **HAP** siap pakai (`.mov`): `kayyisa*.mov` (Hap1, 1280×720, 24 fps,
  audio AAC) dan `rona-loop-hapq.mov` (HAP Q, 640×360).
- `image/` — 5 aset PNG (`asset-*.png`) + `rona-badge.png`.
- `gltf/` — 3 model GLB bertekstur (Monitor Head, GRL PWR on Toes, Tower of Televisions).
- `svg/` — `rona-orbit-animated.svg`, SVG animasi SMIL (orbit, morph path, pulse opacity/
  scale, title float) 1280×720 untuk node `svg`.
- `web/` — placeholder untuk halaman HTML/CSS/JS lokal.
