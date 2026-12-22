# Arsitektur audio-video: satu master playhead, pitch terjaga

Status: **spike pertama selesai** (Windows x64). Dokumen ini menjelaskan kontrak,
alur data, batas yang masih ada, dan cara mengujinya.

## Standar yang dituju

1. Video dan audio membaca **playhead yang sama**. Tidak ada dua clock yang saling
   mengejar; perubahan rate/tempo, loop, ping-pong, trim, dan scrub tidak boleh membuat
   keduanya drift.
2. Perubahan rate/tempo mempertahankan pitch. `pitch` adalah parameter terpisah.
3. Time-stretch bersifat **opsional dan lazy per clip**: tidak ada alokasi kalau clip
   tidak butuh, dan semua buffer/state dibersihkan saat clip clear/ganti/evict.
4. Ada kalibrasi offset A/V +/-200 ms untuk menyerap latensi buffer.

## Lapisan

```
              +------------------------------+
UI tick 33ms  |  MainWindow::syncAudioEngine |
              +--------------+---------------+
                             | AudioClipSpec (posisi, rate, pitch, trim, offset)
                             v
              +------------------------------+        +------------------+
              |  render::AudioEngine         |<-------| decode worker    |
              |  (thread 48 kHz, blok 512)   |  PCM   | ffmpeg.exe ->    |
              |                              |        | Audio/*.f32      |
              |  Voice = TransportClock      |        +------------------+
              |        + StretchVoice        |
              +--------------+---------------+
                             | obs_source_output_audio (48k stereo float)
                             v
              +------------------------------+        +------------------+
              |  OBS source "rona_audio_bus" |------->| device/monitoring|
              +------------------------------+        +------------------+
```

- `core::TransportClock` (`src/rona/domain/transport_clock.h`) adalah matematika murni untuk
  playhead: posisi, rate, arah, trim, Loop/Bounce/Random/OnceHold/OnceClear.
- `media::PcmClip` (`src/media/audio_pcm.*`) memetakan cache PCM 48 kHz stereo float ke
  memori, sehingga stretcher bisa melompat ke mana saja tanpa memuat seluruh track.
- `media::StretchVoice` (`src/media/audio_stretch.*`) membungkus Bungee. Rate dan pitch
  independen; rate 0 membekukan frame, rate negatif memutar balik.
- `render::AudioEngine` (`src/rona/engine/audio_engine.*`) mencampur voice, menerapkan
  volume/pan/master, dan mendorong hasilnya ke satu source OBS.

## Kenapa Bungee

Bungee adalah stretcher granular (MPL-2.0) yang menerima `position`, `speed`, dan `pitch`
per grain. Bentuk API itu yang membuat loop, ping-pong, freeze, dan reverse bisa memakai
jalur DSP yang sama tanpa menggeser pitch. Alternatif (Signalsmith Stretch, MIT) lebih
ringan tetapi praktis hanya untuk laju positif 0.75-1.5x, sehingga tidak dipakai sebagai
jalur utama.

Dependensi (di-fetch `scripts/bootstrap-audio.ps1`, tidak di-commit):

| Paket | Lisensi | Dipakai untuk |
|---|---|---|
| Bungee | MPL-2.0 | granular time-stretch + pitch shift |
| Eigen 3.4 | MPL2/BSD | array/matriks Bungee |
| PFFFT | BSD-like | FFT Bungee |

## Siklus hidup voice

- `MainWindow::syncAudioEngine()` mengirim daftar clip yang **butuh** stretch
  (`core::clipNeedsStretch`: rate != 1 atau pitch != 1, atau `stretch_mode == 2`).
  Rate 1 + pitch 1 + mode auto = jalur OBS native, engine tidak menyentuh apa pun.
- Begitu sebuah clip butuh stretch, source native langsung di-mute, termasuk selama
  decode. Jadi tidak ada bagian audio yang terdengar dengan pitch bergeser; paling lama
  hanya senyap singkat sampai cache PCM siap.
- Clip pertama kali muncul -> `AudioEngine` meminta decode ke worker thread. Sampai PCM
  siap, voice belum dibuat dan engine melaporkan `pending`.
- PCM siap -> voice dibuat di **audio thread** (decoder handle, Bungee stretcher, clock).
- Clip hilang dari scene -> voice dihancurkan di audio thread pada blok berikutnya.
  Tidak ada buffer atau state yang tersisa.
- Ganti media pada clip yang sama -> voice dibangun ulang.
- Project baru/load -> `AudioEngine::clearCache()` membuang PCM lama, jadi id clip dari
  project lain tidak mungkin memakai media lama.

## Sinkronisasi

Untuk clip yang di-stretch, **engine yang memegang playhead**, bukan OBS:

- UI hanya mengirim posisi awal saat trigger (dari media time OBS saat itu) dan setiap
  seek eksplisit (`requestSeek` saat scrub, cue, restart, perubahan trim).
- Engine menaikkan `TransportClock` per blok dan mempublikasikan posisinya
  (`AudioEngine::playhead`). Loop/bounce/trim ditangani clock, bukan UI.
- UI lalu **menyetir video**: kalau video melenceng lebih dari 150 ms dari playhead
  engine, source OBS di-seek ke posisi itu. Karena OBS melaporkan waktu per frame dan
  output audio punya buffer sendiri, offset konstan beberapa frame diukur sekali per
  trigger dan dijadikan baseline, jadi yang dikoreksi hanya selisih yang benar-benar
  bergerak.
- Hasil ukur di mesin ini (clip 25 fps, speed 0.5): selisih video-vs-playhead stabil
  **26 ms** selama 30 detik, tanpa seek berulang. Audio tetap 440 Hz.

`av_offset_ms` positif menunda audio terhadap video (read head dimundurkan sebesar
`offset * rate`), untuk menggeser baseline itu kalau telinga/ruang butuh koreksi.

Clip yang tidak di-stretch (rate 1, pitch 1) tetap memakai jalur OBS native: audio dan
video berasal dari decoder yang sama, jadi tidak ada dua clock untuk disinkronkan.

## Model & serialisasi

Field baru di `core::Clip` (tersimpan di project):

| Field | Arti |
|---|---|
| `pitch` | pengali pitch, 1.0 = terkunci ke sumber, 0.25-4.0 |
| `stretch_mode` | 0 auto, 1 off (native), 2 always |
| `av_offset_ms` | -200..200 ms, positif = audio lebih lambat |

`clipNeedsStretch()` dan `clipPlaybackRate()` adalah satu-satunya tempat aturan ini
didefinisikan, dipakai UI dan engine.

## Syarat source bus (jangan diubah tanpa alasan)

Tiga hal ini pernah membuat audio engine senyap padahal ia menghasilkan sampel:

1. **Timestamp wajib dari `os_gettime_ns()`.** `std::chrono::steady_clock` punya titik nol
   berbeda dari jam audio libobs, sehingga blok audio dianggap di masa depan/lalu dan
   dibuang. Akibatnya: senyap total.
2. **Bus harus ada di scene aktif**, sama seperti source clip. Source privat yang tidak
   menjadi bagian dari scene tidak selalu ikut dimix/monitor.
3. **Ada fallback**: kalau libobs tidak pernah mengonsumsi bus (`obs_source_audio_pending`
   tetap true > 2 s), source native tidak dimute, supaya pengguna tidak ditinggal senyap.

Diagnostik di `cache/logs/audio.log`:

```
bus device=Default pending=0 pushed=...ms source=...ms lag=-10ms
```

`pending=0` berarti libobs memakai audio kita; `device=` menunjukkan device tujuan
monitoring. `RONA_MONITOR_DEVICE="<potongan nama device>"` memaksa device tertentu
(berguna untuk mengirim ke virtual cable yang bisa direkam).

## Verifikasi

Unit test (`rona-tests`, 178 assertion / 23 test case):

- `TransportClock`: loop dengan overshoot, bounce dua arah, once-hold berhenti, reverse.
- `StretchVoice` pada tone 440 Hz: rate 0.5/1/1.5/2 tetap 440 Hz (toleransi 6 Hz),
  durasi output sesuai `1/rate`, pitch 2.0 menghasilkan 880 Hz, rate negatif berbunyi
  dan pitch tetap, posisi di luar media senyap.

Capture runtime (pipeline nyata: decode AAC -> PCM -> Bungee -> mix):

```powershell
$env:RONA_AUDIO_LOG='1'
$env:RONA_AUDIO_STRETCH='1'          # paksa semua clip lewat stretcher
$env:RONA_AUDIO_RATE='0.5'           # override rate untuk uji
$env:RONA_AUDIO_DUMP="$env:TEMP\dump.f32"
rona.exe tone440.wav
```

`dump.f32` adalah f32le stereo 48 kHz tepat seperti yang dikirim ke OBS. Analisis
bandpass pada dump (rate 0.5, sumber 440 Hz):

| Band | RMS |
|---|---|
| 220 Hz | -41.9 dB |
| **440 Hz** | **-24.3 dB** |
| 880 Hz | -41.9 dB |

Pitch terjaga end-to-end. Beban CPU engine berada di bawah noise renderer: 30 detik
runtime ~15.3 s CPU dengan engine vs ~16.2 s tanpa engine (satu voice aktif, 1080p60).

### Membaca log

`RONA_AUDIO_LOG=1` mencetak satu baris per detik dan setiap perubahan handover:

```
rona-audio bus ready monitoring=1              # 0 = tidak ada device output
rona-audio decode <file> -> ok                 # atau: no audio track / ffmpeg.exe missing
rona-audio clip=1 native muted=1               # source native diambil alih engine
rona-audio need=1 specs=1 voices=1 peak=0.071   # clip butuh stretch, voice berbunyi
```

Kalau `need=1` tetapi `voices=0` terus dan tidak ada `decode ... -> ok`, penyebabnya
decode (ffmpeg tidak ada di samping exe, atau audio tidak terbaca). Kalau `need=0`,
clip memang tidak memakai stretch (rate 1 + pitch 1 + mode auto).

Proyek bisa dibuka dari command line: `rona.exe project.syntetika`.

## Batas yang masih ada (jujur)

- **Video masih dikendalikan OBS** (`ffmpeg_source`), jadi hybrid: audio mengikuti
  posisi video, bukan sebaliknya. Seek video tetap ke keyframe; proxy rapat membantu.
- Loop point clip yang memakai looping native OBS memicu seek keras (error ~durasi clip),
  sehingga ada kemungkinan klik halus di batas loop. Solusi penuh menunggu custom clip
  media source yang memilih frame dari playhead.
- Decode adalah **pra-pass** (ffmpeg menulis cache `.f32`), bukan streaming: clip pertama
  kali butuh ~1 detik sebelum audio stretched tersedia, dan selama itu clip senyap
  (native di-mute supaya pitch tidak sempat bergeser). File sangat panjang memperbesar
  jendela ini.
- Voice dibuat di audio thread; alokasi Bungee bisa menimbulkan jitter beberapa ms pada
  trigger pertama. Pooling voice adalah optimisasi berikutnya.
- Belum ada UI untuk `pitch`, `stretch_mode`, `av_offset_ms`. Nilainya bisa diatur lewat
  project JSON; speed clip di Inspector sudah otomatis memicu stretcher.
- macOS/Apple Silicon belum tersambung: host masih Windows (`libobs-d3d11`, WASAPI).
  Lapisan `TransportClock`/`StretchVoice`/`PcmClip` sendiri tidak memakai API Windows
  kecuali mapping file di `audio_pcm.cpp`.

## Langkah berikutnya

1. Custom clip media source: satu source memilih frame video dari `TransportClock` dan
   mengirim audio dari stretcher yang sama -> frame-accurate, tanpa hybrid.
2. Streaming decode (ring buffer per clip) untuk menghilangkan pra-pass dan memori cache.
3. UI Audio section: pitch slider, stretch mode, A/V offset, indikator voice/peak.
4. Pooling voice + prioritas thread audio, ukur di 2 output proyektor.
5. Port host macOS (Metal/OpenGL + CoreAudio) setelah jalur audio-video stabil.
