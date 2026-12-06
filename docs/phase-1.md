# Fase 1 — Core C++ & project

Tujuan: memindahkan perilaku `openvj-core` (Rust) ke C++ murni, mengunci paritas dengan
unit test, dan menjaga `.syntetika` tetap kompatibel.

Target `rona-core` tidak menyentuh Qt maupun libobs, sehingga bisa diuji headless.

## Peta modul

| Rust (`openvj-core/src`) | C++ (`src/core`) | Status |
|---|---|---|
| `composition.rs` | `model.h/.cpp` | sebagian: Composition, Layer, Clip, Deck, Column, LayerGroup, Crossfader, Transform |
| `playback.rs` | `playback.h/.cpp` | belum |
| `tempo.rs` | `tempo.h/.cpp` | belum |
| `modulation.rs` | `modulation.h/.cpp` | struct `Param`/`Modulation` + JSON; evaluasi belum |
| `effect.rs` | `effect.h/.cpp` | tipe `Effect` + JSON; library efek belum |
| `isf.rs` | `isf.h/.cpp` | belum |
| `library.rs` | `library.h/.cpp` | belum |
| `playlist.rs` | `playlist.h/.cpp` | belum |
| `output.rs` | `output.h/.cpp` | belum |
| `midi.rs` | `midi_map.h/.cpp` | passthrough JSON |
| `generator.rs` | `generator.h/.cpp` | enum + nama |
| app `project.rs` (v2) | `project.h/.cpp` | belum |

## Kontrak kompatibilitas

- Nama field dan nilai enum disalin dari `composition.rs` (`serde` snake_case).
- `source`, `macros`, `overlay`, dan `midi` disimpan sebagai JSON apa adanya, sehingga
  bagian yang belum dipetakan tidak hilang saat round-trip.
- `null` untuk `Option` dipertahankan; nilai default dipakai saat field hilang.
- Default `Composition` mengikuti Rust: 1280x720, 120 BPM, 4 layer, 8 kolom, satu deck.

## Test

`scripts/test.ps1` membangun `rona-tests` (Catch2) dan menjalankannya.

```
All tests passed (33 assertions in 5 test cases)
```

Yang diuji: nama enum, default composition, round-trip JSON dengan clip/efek/group,
fallback field hilang, dan `null` opsional.

## UI pertama (bisa dicoba)

`rona.exe` sekarang membuka jendela mixer, bukan shell:

- Grid 4 layer × 8 kolom. Klik sel untuk launch clip; header kolom untuk launch kolom.
- Layer strip: opacity, blend mode, B (bypass), S (solo), X (clear).
- Toolbar: BPM, TAP, master, **Add Videos…** (atau jalankan `rona.exe "video.mov"`).
- Output/preview live dari libobs.

Clip video diputar lewat `ffmpeg_source` milik OBS yang di-host sebagai sumber private:
`restart_on_activate`, looping, `hw_decode`. Sumber di-`inc_showing`/`inc_active` saat
clip tampil dan dilepas saat layer dikosongkan.

Bukti: `docs/phase-1-ui.png`.

### Batasan yang diketahui (jujur)

- Video digambar **langsung** ke display, jadi opacity, blend mode, dan komposisi antar
  layer belum berlaku untuk video. Solid fallback memakai blend, video belum.
- Jalur texrender per layer sudah ditulis tetapi belum berfungsi di callback display
  (gambar setelah `gs_texrender_end` tidak muncul); ini pekerjaan berikutnya.
- Preview masih menampilkan output, belum clip yang di-preview (pilar 4).
- Hanya satu video per layer, belum ada ISF/generator di UI, belum ada audio.

## Pondasi playback (pilar 1–2) — selesai

**Safety & lifecycle**
- State renderer memakai snapshot di bawah `std::recursive_mutex`; UI dan graphics thread
  tidak lagi membaca/menulis bersamaan.
- `stopShown()` memanggil `obs_source_media_stop`, `dec_showing`, `dec_active`.
- Sumber video yang tidak dipakai >30 detik dilepas otomatis (eviction tiap 5 detik).
- Event `Ended`/`Error` dari renderer diantrekan dan dikuras UI tiap tick.

**Playback**
- `generation` per layer: trigger ulang clip yang sama **merestart** video.
- Play mode: Loop, Once & hold, Once & clear (lewat setting `looping` + event `Ended`).
- Autopilot: Off / Next / Previous / Random / First / Last, dijalankan saat clip berakhir.
- Trigger style Normal/Toggle (Toggle = trigger clip aktif mengosongkan layer).
- Quantize **Off / Beat / Bar**: launch masuk antrean dan dieksekusi pada boundary beat;
  grid menandai sel queued (kuning), aktif (cyan), error (merah).
- Menu klik-kanan pada sel: Trigger now, Play mode, Trigger style, Autopilot, Clear layer.

**Test**: 58 assertion / 10 test case (`next_launch_beat`, `autopilot_column`, model,
tempo).

**Belum**: speed/reverse/ping-pong (butuh decoder sendiri), opacity/blend video (pilar 3),
preview clip (pilar 4), save/load (pilar 5).

## Berikutnya

1. `tempo`: beat clock, BPM, tap tempo, konversi beat/detik (dengan test).
2. `playback`: state machine loop/bounce/random/once, beat sync, transisi.
3. `modulation`: evaluasi audio band, hits, tempo shape, phase, restart.
4. `project` v2: container zip (`composition.json`, `layout.json`, `media/`).
5. Port sisa unit test Rust sebagai spesifikasi paritas.
