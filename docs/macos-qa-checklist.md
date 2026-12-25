# macOS Manual QA Checklist

Dijalankan di Mac fisik (Apple Silicon) setelah build/paket `dist/Rona.app`.

## Izin TCC & hardware
- [ ] **Screen Capture**: tambah source `Screen Capture`; macOS meminta Screen Recording;
      izinkan di System Settings → Privacy & Security → Screen Recording, restart Rona;
      frame layar tampil dan berganti saat jendela lain digerakkan.
- [ ] **Camera**: tambah source Camera (`macos-avcapture`); izinkan kamera; preview tampil.
- [ ] **Microphone**: tambah source Audio Input (`coreaudio_input_capture`); izinkan mic;
      level meter bergerak dan audio masuk ke mixer.
- [ ] **CoreAudio output**: Preferences → pilih device output; audio MIDI clip & video
      terdengar; ganti device saat Rona berjalan (CoreAudio/OBS switch live).
- [ ] **MIDI hardware**: colok controller MIDI; Layer selected → mainkan note: instrument
      berbunyi dan rekam Overdub menangkap note; set MIDI Out ke device CoreMIDI, cek note
      terkirim (mis. ke synth eksternal/loopback).

## Konten & editor
- [ ] **Website inline** (`library/projects/website-code.rona`): trigger clip; teks RONA
      muncul setelah loading; tidak hitam permanen.
- [ ] **Website URL HTTPS** (`https://example.com`): halaman tampil.
- [ ] **Interactive Website**: buka Interactive window; klik/ketik/scroll bekerja.
- [ ] **Website audio reroute**: aktifkan reroute audio; audio halaman masuk mixer.
- [ ] **HAP conversion**: klik kanan video → Convert to HAP; file `.mov` `_hapq`/`_hap`
      terbentuk dan dapat diputar di Rona.
- [ ] **VST3/VST2**: browse `~/Library/Audio/Plug-Ins/VST3` (dan `.vst` VST2); load
      instrument/FX; editor NSView membuka & parameter berubah; save project, tutup, buka
      ulang, state tetap.
- [ ] **3D/glTF**: render primitive, glTF dengan skinning/morph/animation, dan PBR maps.
- [ ] **Audio Analyzer**: tambah node Audio Analyzer (Visual Source), hubungkan ke output;
      bar spectrum log-spaced bergerak mengikuti master bus; output FM memodulasi parameter.
- [ ] **ClipGraph canonical**: convert clip media/MIDI ke node graph, ubah routing/trim,
      simpan, tutup, buka ulang — clip & node graph tetap konsisten; clip instrument
      berbunyi bersamaan dengan audio media.
- [ ] **Looping video**: clip video `Loop` dengan audio diputar berulang (> 8 siklus);
      gambar dan audio tidak drift/makin tertinggal.
- [ ] **Container Node**: tambah Container, isi sub-graph, uji exposed In/Out port, masuk via
      scroll-zoom/double-click dan keluar via breadcrumb/Esc, collapse/expand, lalu save/load `.rona`.
- [ ] **Multi-monitor/projector**: Output window di monitor kedua; frame rate tetap ~60 fps;
      Syphon receiver di Resolume/OBS menerima frame benar.

## Performa & stabilitas
- [ ] 1080p60: beberapa layer video + effect + Website; cek CPU/GPU di Activity Monitor.
- [ ] 4K: gunakan proxy/HAP, Render Scale 3D 0.5/0.25; tidak ada audio drop-out.
- [ ] Idle: tanpa clip aktif, CPU rendah dan Syphon `frames=1`; buka project MIDI tanpa
      trigger: audio thread ~4–5% CPU.
- [ ] Buka/tutup project berulang; tidak ada crash/log error di
      `~/Library/Caches/Rona/Cache/logs/crash.log`.

## Distribusi
- [ ] `codesign --verify --deep --strict dist/Rona.app`.
- [ ] ZIP/DMG dapat diekstrak/di-mount dan dibuka dari lokasi lain (klik kanan → Open bila
      ad-hoc).
- [ ] Dengan Developer ID + notary profile: `RONA_CODESIGN_IDENTITY=... RONA_NOTARY_PROFILE=... ./scripts/package-release-macos.sh`,
      lalu `spctl -a -vv dist/Rona.app` dan `xcrun stapler validate dist/Rona.app`.
