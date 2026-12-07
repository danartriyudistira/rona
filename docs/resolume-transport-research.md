# Riset Transport Resolume vs Rona

Sumber: referensi GUI/transport bawaan Resolume Arena (MCP) dan kode Rona saat ini.
Instance Resolume tidak sedang berjalan, jadi layout di bawah diambil dari referensi
GUI Resolume, bukan screenshot langsung.

## 1. Layout Clip panel Resolume

Urutan section dari atas ke bawah:

1. **Dashboard** — 8 dial yang bisa di-assign ke parameter.
2. **Autopilot** — target, duration, random mode.
3. **Transport**
   - tombol arah putar (maju / mundur / pause)
   - dropdown tipe transport: Timeline, BPM Sync, SMPTE 1/2, Denon DJ, Pioneer DJ,
     Denon/Pioneer DJ (BPM)
   - slider posisi (scrub) + posisi waktu
   - Speed (Timeline) atau Multiplier (BPM Sync)
   - Play mode
   - Cue Points
   - Beat Looper (hanya BPM Sync)
4. **Transition** — Duration + Blend Mode.
5. **Audio**
   - waveform, nama file, tombol strip audio
   - codec, sample rate, channel, durasi, BPM terdeteksi
   - Volume (-192 s/d +12 dB), Pan
   - Audio effects (Bitcrusher, Distortion, EQ-3, Flanger, HighPass, LowPass, VST/AU)
6. **Video**
   - thumbnail, nama file, tombol strip video
   - codec, alpha, resolusi, FPS, durasi
   - channel R/G/B/A
   - Opacity, Width, Height
   - Blend Mode, Alpha Type
   - Video effects (Transform selalu ada, lalu effect lain)

Catatan: Audio berada **di atas** Video. Section bisa collapse dan state-nya diingat.

## 2. Semantik transport Resolume

| Fitur | Perilaku Resolume |
|---|---|
| Transport type | Timeline, BPM Sync, SMPTE 1/2, Denon/Pioneer DJ, Denon/Pioneer (BPM) |
| Speed Timeline | 0–10, kurva eksponensial; 0 = freeze; reverse lewat arah putar, bukan speed negatif |
| BPM Sync | Speed diganti **Multiplier** pangkat 2: 0, 1/16, 1/8, 1/4, 1/2, 1, 2, 4, 8, 16 |
| Beat count BPM Sync | Otomatis dari panjang clip, dibulatkan ke pangkat 2 terdekat |
| Beat Looper | Hanya tersedia di BPM Sync; loop sebagian clip, mis. 1/4, 1/8, 1/16 beat |
| Sync mode audio | `Beats`: trim mengubah speed, bukan durasi; `BPM`: trim mengubah durasi, global speed mati |
| Play mode | Loop, Bounce, Random, Play Once & Clear; Play Once & Hold hanya untuk transport |
| Play mode away | Restart (lompat ke awal/akhir), Continue (lanjut posisi), Relative (transport-only) |
| Cue points | Marker posisi; bisa jadi titik lompat |
| Trigger | Trigger style (Normal/Piano/Toggle), beat snap, target, fader start, ignore column trigger |
| Autopilot | Per clip/layer/group/column; duration beats/detik/transport loops/shortest/longest/top/bottom; random any/other/bag; loop; tunggu transisi selesai |
| Transisi | Duration + Blend Mode; kedua clip render bersamaan; perubahan live |
| Composition | BPM pie 4 bagian + outline frase 16 beat, Tap, +/-, Resync, Nudge, composition speed, prev/next column, panic/bypass/master |

## 3. Layout transport Rona sekarang

Clip tab Rona saat ini:

1. **Transport**
   - TrimBar: In/Out, playhead, cue marker, drag seek
   - In/Out numerik, Reset, Cue, readout posisi
   - Clock: Timeline / BPM / Slider-Manual
   - Cycle (beat)
   - Speed 0.1–2.0x (tanpa modulasi)
   - Play mode: Loop / Ping-Pong / Once Hold / Once Clear
   - Direction: Forward / Reverse / Pause / Random
   - Beat loop: Off / 1/1 … 1/16
   - Transition duration
2. **Autopilot** — Action saja (Off/Next/Previous/Random/First/Last)
3. **Video** / **Audio** / **Source**
   - Resize, Flip H/V, R/G/B/A, Box W/H, Blend
   - file, restart on activate, hardware decode, close when inactive
4. **Opacity**

Trigger, Audio (untuk video), Transform, dan Effects masih disembunyikan.

## 4. Gap analysis

Prioritas: **P0** = inti transport/performance, **P1** = penting untuk parity, **P2** = lanjutan.

| Area | Resolume | Rona sekarang | Gap | Prioritas |
|---|---|---|---|---|
| Tombol transport | Maju/mundur/pause di panel clip | Direction combo + Play/Pause monitor | Tidak ada kontrol transport langsung di panel | P0 |
| Position slider | Slider posisi terpisah + scrub | TrimBar playhead | Bisa, tapi bercampur trim dan kurang jelas | P0 |
| BPM multiplier | 1/16 … 16 | Speed 0.1–2x | Tidak ada multiplier BPM | P0 |
| Speed | 0–10, 0 freeze, reverse via arah | 0.1–2x native | Freeze, >2x, dan reverse belum parity | P0/P1 |
| Play mode | Loop/Bounce/Random/OnceClear + OnceHold | Loop/Bounce/OnceHold/OnceClear | Random playmode belum ada | P1 |
| Play mode away | Restart/Continue/Relative | Tidak ada | Belum ada field/UI | P1 |
| Cue points | Section cue + lompat | Marker + tombol Cue | Belum ada daftar/next-prev cue | P1 |
| Beat looper | Hanya BPM Sync | Combo selalu tampil, bisa dipakai di Timeline | Perlu aturan visibilitas/perilaku | P1 |
| Trigger | Style, beat snap, target, fader start, ignore column | Disembunyikan; model sebagian ada | Menu/trigger block hilang | P0 |
| Autopilot | Target + duration + random + loop per lane | Action saja | Durasi/random/loop/lane belum ada | P0/P1 |
| Transition | Duration + blend mode + live | Duration saja | Blend mode clip tidak tampil; renderer fade saja | P1 |
| Audio clip | Volume/pan/waveform/BPM/codec/effects/strip | Belum ada (baru master audio) | Gap besar | P1 |
| Video info | Codec/alpha/res/FPS/durasi/alpha type/effects | Hanya kontrol presentasi | Info & effects belum ada | P1 |
| Dashboard | 8 dial assignable | Model `dashboard[8]`, tanpa UI | Belum ada UI | P2 |
| Composition transport | Resync, nudge, phrase 16 beat, speed, prev/next | BPM/tap/beat dots/quantise | Sebagian belum ada | P1 |
| Clip visual state | Connected magenta, selected green, waveform, missing file, color tag | Border/playing dot/queue/preview | Belum ada state warna dan waveform | P1 |
| Layer strip | V/A/M fader, audio volume/pan, mask | Opacity video, blend, B/S/X, crossfade, transition | Audio fader/master/mask belum ada | P1 |
| Timecode/DJ | SMPTE, Denon/Pioneer | Tidak ada | Di luar scope engine saat ini | P2 |

## 5. Menu yang belum ada di Rona

### Clip context menu
Resolume memiliki aksi yang belum ada di Rona:

- Eject / stop clip
- Clear clip (bukan clear layer)
- Copy / paste / duplicate clip
- Rename clip
- Color tag
- Reveal / relocate missing file
- Strip audio / strip video
- Trigger style **Piano**
- Play mode **Random** dan **Bounce**
- Beat snap, target, fader start, ignore column trigger
- Reset speed / reset position

Menu Rona sekarang: Preview, Trigger now, Play mode (Loop/Once Hold/Once Clear),
Trigger style (Normal/Toggle), Autopilot (6 mode), Clear layer.

### Composition/header menu
Belum ada:

- Resync tempo
- Nudge BPM +/-
- Indikator frase 16 beat (outline)
- Composition speed
- Tombol prev/next column
- Panic eject semua
- Bypass output
- Master audio (V/A/M terpisah)

### Autopilot
Belum ada:

- Duration type (beats/detik/transport loops/shortest/longest/top/bottom)
- Duration value
- Random mode (any/other/bag)
- Loop on/off
- Parent determined / specific target / do nothing
- Autopilot per layer/group/column

## 6. Usulan layout Transport Rona (target)

```
TRANSPORT
  [◀] [⏸/▶] [▶]     Clock: [Timeline ▼]       0:03.42 / 0:10.00
  [==========●================]  position / scrub
  In [0.00]  Out [10.00]  [Reset] [Cue <] [Cue >]
  Speed / Multiplier  [ 1.00x ▼ ]  (BPM Sync: 1/16 … 16)
  Play mode [Loop ▼]   Away [Continue ▼]
  Beat looper [Off ▼]  (BPM Sync only)
  Cue points: [1] 2.50  [2] 5.00  [+ Add]  [x Hapus]
  Transition [0.50 s]  Blend [Layer Determined ▼]

TRIGGER (buka kembali)
  Style [Normal ▼]  Beat snap [None ▼]
  Target [Composition Determined ▼]  Ignore column [ ]
  Fader start [Layer Determined ▼]

AUTOPILOT
  Action [Next ▼]  Duration [8 beats ▼]  Random [Other ▼]  Loop [ ]
```

Catatan: In/Out trim tetap dipertahankan karena Rona memakai model trim yang
berbeda dari Resolume; posisi/scrub dipisah agar tidak tertukar dengan handle trim.

## 7. Pemetaan ke engine Rona/OBS

- **Speed**: `ffmpeg_source` hanya menerima `speed_percent` 1–200%. 0.1–2x native.
  0 freeze bisa dengan pause. >2x dan reverse halus butuh decoder/proxy khusus;
  reverse sekarang memakai seek per tick (proxy ~0.25 s), belum mulus.
- **BPM multiplier**: 1/8–2x masih bisa dipetakan ke `speed_percent`; 1/16 (6.25%)
  di bawah batas OBS dan perlu stepping manual atau ditandai tidak tersedia.
- **Beat looper**: loop segmen dengan `in + beats` seperti sekarang; batasi tampil
  hanya saat Clock = BPM agar sesuai Resolume.
- **Cue points**: model `cue_points` sudah ada; tambah daftar + next/prev.
- **Play mode away**: perlu field baru di `core::Clip` + logika restart/continue.
- **Trigger**: `trigger`, `beat_snap`, `clip_target`, `ignore_column` sudah ada di
  model; tinggal UI/menu. `faderstart` belum ada.
- **Autopilot**: model sekarang hanya enum; perlu duration type/value, random mode,
  loop, dan lane (clip/layer/group/column).
- **Transition blend**: `transition_blend` sudah ada di model tetapi UI disembunyikan;
  renderer baru melakukan fade opacity. Blend transition penuh butuh render pass/shader.
- **Audio clip**: `volume_db`, `pan` sudah ada di model; bisa diterapkan lewat volume
  source dan audio filter/balance. Waveform dan BPM detection perlu analisis file.
- **Composition speed**: parameter `comp_.master`/speed belum ada sebagai speed global;
  bisa ditambahkan sebagai pengali speed semua clip.
- **SMPTE/DJ**: butuh timecode/Link integration; jangan dijanjikan di tahap ini.

## 8. Roadmap singkat

**P0 — parity transport inti**
1. Tombol maju/mundur/pause + position slider terpisah.
2. BPM Sync multiplier + Resync/Nudge.
3. Trigger block/menu: beat snap, target, ignore column, trigger style Piano.
4. Play mode Random + Play mode away.
5. Cue list + next/prev cue.
6. Autopilot duration + random mode + loop.
7. Context menu: eject, clear clip, copy/paste/duplicate, rename, color.

**P1 — audio/video/visual parity**
1. Clip audio volume/pan, waveform, codec/duration/BPM.
2. Video info: codec/alpha/res/FPS/duration/alpha type.
3. Transition blend mode UI + minimal transition implementations.
4. Composition resync/nudge/phrase indicator/speed/prev-next column.
5. Clip grid: connected/selected colors, waveform thumbnail, missing-file relocate, color tags.
6. Layer strip V/A/M faders + audio volume/pan.

**P2 — lanjutan**
1. SMPTE 1/2 dan Denon/Pioneer DJ.
2. Dashboard 8 dial + assign.
3. Audio effects/VST dan video effects/masks.
4. Autopilot per layer/group/column.
5. MIDI/OSC/DMX mapping.
6. Transition presets (Cube, Push, Wipe, Zoom, dll).
