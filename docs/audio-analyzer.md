# Audio Analyzer Node

Modul baru Node Editor: **Audio Analyzer** (kategori Visual Source, tipe `audio_analyzer`).

## Audit: audioMotion-analyzer

Referensi: <https://github.com/hvianna/audioMotion-analyzer>

- audioMotion-analyzer adalah modul **JavaScript/ES6** yang berjalan di **Web Audio API +
  Canvas 2D**. Fiturnya: spectrum real-time, skala log/linear/Bark/Mel, mode discrete/octave
  bands/graph, dB/linear amplitude, weighting filter, LED/luminance/outline bars, mirror,
  radial, gradient, peak hold, dan FPS cap.
- Lisensi: **AGPL-3.0**. RONA sendiri GPL-3.0. Menggabungkan kode/runtime AGPL ke aplikasi
  menambah kewajiban lisensi dan network-source yang tidak perlu untuk fitur visual ini.
- Secara arsitektur RONA adalah aplikasi C++/Qt/libobs native. Menjalankan audioMotion
  berarti harus menghidupkan browser/CEF atau WebEngine, lalu menyambungkan audio RONA ke
  Web Audio lewat jembatan lokal (WebSocket/AudioWorklet). CEF saja sudah memakan ratusan MB
  RAM dan proses helper, jauh melampaui budget stabilitas yang diinginkan.

## Keputusan implementasi

Tidak mengembed runtime JS/CEF. Modul **Audio Analyzer** diimplementasikan native di RONA
dengan feature set inti audioMotion (log-spaced bands, dB scaling, smoothing, peak hold,
LED bars, mirror, radial, line/graph, gradient) di atas PFFFT dan telemetry lock-free yang
sudah dipakai engine. Tidak ada kode audioMotion yang disalin; ini implementasi ulang
fitur/visual dengan lisensi RONA.

### Pipeline

```text
AudioEngine master mix (L/R, 48 kHz)
  -> media::SpectrumTap::pushStereoPlanar()
       - mono mix
       - ring buffer 4096 sample + Hann window (preallocated)
       - PFFFT real 4096 hanya tiap 1024 sample (~23 Hz)
       - 120 band log 20 Hz..20 kHz -> dBFS (-120..0)
       - publish lock-free (atomic per band + serial)
  -> renderVisual() node `audio_analyzer`
       - copy snapshot (retry sekali bila frame baru masuk)
       - mapping ke band 8..96 sesuai min/max freq
       - smoothing/attack + peak gravity di state per-node
       - QPainter bars / octave / line / radial / LED / mirror / gradient
```

### Kenapa ini ringan dan stabil

- Audio thread hanya menyalin sampel dan menjalankan satu FFT 4096 tiap ~43 ms (~23 Hz);
  tidak ada alokasi heap, lock, Qt, atau OBS di jalur audio.
- Visual thread hanya membaca 120 atomic float dan menggambar QPainter; jumlah bar dibatasi
  96, segmen LED maksimal 22 per bar.
- Tidak ada CEF, WebView, JavaScript engine, proses helper, atau file audio tambahan.
- Saat engine idle, `SpectrumTap::pushSilence()` memublikasikan floor sehingga bar memudar
  ke nol. Bila engine berhenti lebih dari 0.5 detik, Node Editor memakai fallback sintetis
  ringan agar kartu preview tetap hidup tanpa membaca data basi.
- Semua parameter analyzer berada di node; tidak mengubah jalur playback audio/video.

## Kontrol node

| Parameter | Nilai | Keterangan |
|---|---|---|
| Style | `bars`, `octave`, `line`, `radial` | Tampilan analyzer |
| Frequency Output (`output_band`) | `low` (20-250 Hz), `low_mid` (250-1k), `mid` (1k-4k), `high` (4k-20k), `level` (20-20k) | Band yang dikirim ke output port `frequency` |
| Band Count | 8..96 | Jumlah band untuk bars/line/radial |
| Min/Max Frequency | 20..22000 Hz | Rentang frekuensi log-spaced |
| Min/Max dB | -110..0 dB | Skala sensitivitas |
| Sensitivity | 0.25..4 | Pengali tinggi bar |
| Smoothing | 0..0.95 | Attack/release halus |
| Peak Hold | bool | Garis/titik puncak dengan gravity fall |
| LED Bars | bool | Bar tersegmen seperti LED |
| Mirror | none/center/right | Duplikasi cermin untuk tampilan center/tepi |
| Gradient | prism/classic/orangered/rainbow/steelblue/custom | Palet warna |
| Custom Low/High Color | warna | Dipakai saat gradient `custom` |
| Background / Opacity | warna + 0..1 | `0` membuat output transparan (overlay) |
| Bar Gap | 0..0.6 | Jarak antar bar |
| Line Width | 0.5..8 px | Lebar garis/peak/segmen |

## Output modul

- `out` (Texture): gambar spectrum analyzer.
- `frequency` (Float, 0..1): nilai band yang dipilih lewat parameter `output_band`,
  memakai skala dB, sensitivity, dan smoothing yang sama dengan tampilan. Output ini dapat
  di-wire ke parameter Float node visual lain (misalnya `transform.rotation`,
  `transform.scale`, `blend.opacity`, `cloner.clones`, atau `math_op`) sebagai sinyal
  modulasi audio-reaktif. Untuk beberapa band sekaligus, tambahkan beberapa node Audio
  Analyzer dengan `output_band` berbeda.

## Cara memakai

1. Buka Node Editor, tekan `Tab`, cari **Audio Analyzer**, tambahkan ke kanvas.
2. Hubungkan output `out` ke node `Output` (atau campurkan lewat `blend` dengan source lain).
3. Putar audio composition; bar mengikuti master mix secara real-time.
4. Untuk modulasi, hubungkan output `frequency` ke input parameter Float node lain dan pilih
   band di parameter **Frequency Output**.
5. Atur style/gradient/peaks/mirror/radial sesuai kebutuhan. Preview Node Editor tetap
   menampilkan animasi sintetis saat tidak ada audio master yang aktif.

## Verifikasi

- `SpectrumTap` diuji di `tests/syntetika_media_test.cpp`: nada 1 kHz 0.5 amplitude
  menghasilkan band sekitar 1 kHz di atas -18 dBFS, band jauh di bawah -55 dB, dan silence
  memublikasikan floor -120 dB.
- Registry test memastikan tipe `audio_analyzer` terdaftar di Visual Source.
