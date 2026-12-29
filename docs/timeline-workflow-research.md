# Riset Workflow & Mitigasi — Timeline Editor RONA

Status: riset dan rencana (belum implementasi). Tanggal: 29 Des 2026.
Referensi eksternal: FilmCraft (`storytold/filmcraft`), terutama model **sequence tabs**
(`crates/ui-egui/src/sequence_tabs.rs`) dan pemisahan Source/Program monitor + workspace
Editing/Assembly/Color/Effects/Audio.

Dokumen ini menjawab enam area:

1. perilaku clip control saat Timeline aktif,
2. perilaku page per page,
3. workflow multi-timeline dengan tab/page,
4. apakah perlu “mode Timeline” untuk mencegah konflik Timeline vs Session,
5. clip hanya boleh dipakai di layer miliknya,
6. perilaku seek Timeline agar visual tidak retrigger dan mengikuti transport/durasi clip.

---

## 1. Ringkasan eksekutif

Temuan utama dari kode saat ini:

| Area | Kondisi sekarang | Dampak |
|---|---|---|
| Konflik Session↔Timeline | Override manual per layer sampai boundary placement berikutnya (`TimelinePlayback::overrideLayer`, `noteManualSessionOverrideLocked`). Tidak ada mode/focus. | Klik tidak sengaja di grid Session saat Timeline jalan langsung merebut layer; sulit dibedakan mana yang “sedang live”. |
| Stop Timeline | `TimelinePlayback::stop()` menghentikan placement Timeline dan membersihkan daftar override, tetapi clip Session manual yang sudah mengambil alih layer (`placement_id == 0`) tetap berbunyi. `docs/arrangement-mode.md` §1.3 menyebut override ikut berhenti. | Kontrak tidak konsisten; perilaku aktual beda dari dokumen. |
| Layer clip | `addClipToTimeline()` memakai `layerRow` target tanpa memeriksa `sessionLayer`; move placement menerima `rowDelta`; drag Session bebas ke baris mana pun. | Clip layer 1 bisa ditaruh/dipindah ke layer lain; bertentangan dengan permintaan layer-lock. |
| Seek/scrub | `TimelinePlayer::seek()` mengirim `Started` untuk **semua** placement aktif di tick baru, walau placement itu sudah aktif sebelumnya. `applyTimelineEventsLocked()` menaikkan `generation++` pada setiap `Started`; `syncAudioEngine()`/`enforceUiTransport()` merespons generation baru dengan retrigger/restart. Scrub memanggil seek di setiap tick gerakan. | Video/visual (dan audio) retrigger berulang saat seek/scrub; posisi frame bergantung restart sumber, bukan kontinu mengikuti transport. |
| Offset awal di tengah clip | `placement_clip_start_tick = offsetTick + (event.tick - startTick)` sudah dihitung dan dipakai untuk media/ClipGraph/cooked/warped/non-engine video saat `Started`. | Initial offset sudah benar untuk start baru, tetapi belum ada jalur “pindah posisi tanpa restart”. |
| Multi-timeline | Model hanya `Composition::timeline` (satu Timeline per composition); format v3 menyimpan satu `timeline`. | Belum ada page/tab, belum ada kontrak switching, undo, transport, dan persistensi multi-page. |
| Thumbnail/overlay | Sudah ada thumbnail clip + overlay waveform/MIDI di blok Timeline. | Tidak mengubah kontrak transport; tetap dipakai di semua opsi di bawah. |

**Rekomendasi arsitektur singkat:**

1. **Bukan hard mode** yang mengubah arti proyek; gunakan **transport focus** eksplisit:
   `Timeline Focus (Armed)` vs `Session Live`, ditambah status kepemilikan per layer
   (`Timeline`, `Session Override`, `Locked`). Workspace Arrange/Live hanya preset tampilan.
2. **Layer lock**: clip memiliki layer pemilik; placement wajib memakai `layerId` pemilik.
   Cross-layer hanya lewat aksi eksplisit “Make unique/duplicate clip untuk layer tujuan”.
   Ini merevisi keputusan lama di `docs/arrangement-mode.md` §1.4 (referensi lintas layer bebas).
3. **Seek tanpa retrigger**: pisahkan event `Started/Stopped` (placement masuk/keluar active
   set) dari event baru `Seeked` (placement tetap aktif, posisi lokal berubah). `Seeked`
   memperbarui `placement_clip_start_tick` + melakukan seek posisi ke media/voice tanpa
   `generation++`, tanpa stop/start decoder, tanpa reset `VideoSync`.
4. **Multi-timeline page/tab** ditambahkan sebagai kumpulan Timeline bernama dengan pool clip
   dan layer bersama. Satu page aktif untuk playback; switch page saat playing dilakukan
   quantized di boundary bar/loop (default) atau langsung saat stopped.
5. Kerjakan bertahap: **P1 layer-lock & seek tanpa retrigger** (paling terasa di UI),
   **P2 transport focus/override policy**, **P3 multi-page model+tab**. Setiap fase punya
   test murni + smoke sebelum lanjut.

---

## 2. Riset pola NLE (FilmCraft) yang relevan

Dari FilmCraft (`docs/ui-parity.md`, `sequence_tabs.rs`, README):

- **Sequence tabs**: beberapa sequence (timeline) bisa dibuka sebagai tab dokumen dalam satu
  group Timeline; tab bisa dipilih, ditutup (kecuali aturan minimal satu), di-reorder,
  drag, dan punya `sequence.open/sequence.close/sequence.moveTab`. Switching tab memanggil
  `sequence.open` (state aktif berpindah), bukan sekadar mengubah tampilan.
- **Source monitor vs Program monitor**: ada konteks preview clip (Source) dan timeline
  (Program). Audisi Source tidak mengubah transport Program; ini analog dengan kebutuhan
  RONA memisahkan **Clip panel audition** dari **Timeline transport**.
- **Workspace**: Editing/Assembly/Color/Effects/Audio hanya mengatur dock/panel; bukan
  perubahan data proyek. RONA sudah punya prinsip serupa: workspace = visibilitas panel.
- **Track model**: NLE memakai track V/A, patch/target, sync lock, linked selection. RONA
  memakai **satu layer = satu track AV**, jadi adaptasinya: layer lock + ownership badge,
  bukan matriks patch/target penuh.
- **Trim/razor/snap/ripple**: FilmCraft memisahkan tool Select/Razor, trim mode, dan dynamic
  trimming; RONA sudah punya Select/Razor/Snap/marker/loop/razor; ripple/slip/slide tetap
  ditunda (v0.4+).

Yang **tidak** perlu ditiru mentah-mentah: Source/Program dua monitor terpisah, tiga-point
editing, track V/A terpisah, dan ripple/extract. Fokus RONA: Session adalah sumber clip,
Timeline adalah penempatan, tetap live-performance friendly.

---

## 3. Perilaku clip control saat Timeline aktif

### 3.1 Matriks kontrol yang harus dibedakan

| Kontrol | Saat Timeline Focus / Armed | Saat Session Live |
|---|---|---|
| Tombol Play/Stop Timeline (`Space` di panel Timeline) | Mengontrol `TimelinePlayback` (play/pause/stop). | Timeline tetap boleh jalan di background; `Space` mengikuti fokus panel (Session vs Timeline). |
| Trigger clip cell Session | **Tidak langsung launch** untuk layer yang dimiliki Timeline. Klik = select/preview; takeover hanya lewat aksi eksplisit **Override Layer** (klik kanan / tombol header layer / modifier `Alt`/`Shift` yang didokumentasikan) atau jika focus pindah ke Session Live. | Launch normal; jika Timeline sedang playing, layer itu menjadi `Session Override` sampai boundary placement berikutnya (atau `Return to Timeline`). |
| Clip panel (inspector) edit properti clip | Edit definisi clip di pool; berlaku ke semua placement yang memakai `clipId` yang sama (non-destruktif). Tidak mengubah transport. | Sama. |
| Clip panel transport/audisi (play/cue/scrub preview) | **Preview terisolasi** (preview monitor/source), tidak mengambil alih layer Timeline, tidak mengubah `placement_id`. | Sama; tidak boleh menimpa layer yang sedang diputar Session/Timeline. |
| Layer M/A/S, opacity, volume, effects | Tetap live mixer control; tidak memindahkan kepemilikan layer. | Sama. |
| Clip `play_mode`, direction, trim, speed | Dipakai di dalam batas placement; `Placement.loop` tetap override loop-extend selama placement. Placement end selalu `Stopped`. | Untuk clip Session normal tidak berubah. |
| Clip control yang hanya relevan Session (autopilot, quantise, trigger style, ignore column) | **Diabaikan** untuk placement Timeline (placement sudah terjadwal). | Aktif seperti sekarang. |
| Master transport / tombol global Play/Pause/Stop | Tetap satu master beat. Timeline Focus membuat kontrol transport timeline menjadi prioritas; tombol stop/pause global tetap menghentikan semua sesuai kebijakan. | Session live memakai master transport yang sama. |

### 3.2 Kepemilikan layer (arbiter)

Tiap layer punya state runtime eksplisit, bukan hanya tebakan dari `placement_id`:

```text
LayerOwner = Timeline | SessionOverride | SessionLive | Locked
```

- `Timeline`: layer dijadwalkan oleh Timeline (placement aktif atau akan datang).
- `SessionOverride`: clip Session manual sedang live di layer yang sedang dijadwalkan
  Timeline; event Timeline untuk layer ini ditahan sampai boundary placement berikutnya.
- `SessionLive`: Timeline tidak mengklaim layer; trigger Session normal.
- `Locked` (opsional): user mengunci layer dari override manual (mis. tombol lock di header
  layer) selama pertunjukan; trigger Session diabaikan/di-queue sampai unlock.

Transisi:

- `Timeline start placement` → `Timeline` (kecuali layer `SessionOverride`/`Locked`).
- `Session trigger` → jika Timeline Armed dan layer `Timeline`:
  - default: tidak launch; tampilkan badge alasan (butuh Override eksplisit),
  - jika Override: `SessionOverride`, matikan clip Timeline di layer ini (jika perlu),
    jadwalkan return ke Timeline di boundary placement berikutnya.
- `Timeline boundary placement berikutnya` saat `SessionOverride` → kembali ke `Timeline`
  (event `Started` untuk placement baru; clip override Session bisa dihentikan di boundary).
- `Return to Timeline` manual → `SessionOverride` berakhir segera, placement aktif
  di-seek/start.
- `Timeline stop` → lihat keputusan di §3.3.

### 3.3 Stop Timeline vs override Session

Ada dua kontrak yang saat ini bertabrakan:

- `docs/arrangement-mode.md` §1.3: stop timeline menghentikan semua layer yang dikendalikan
  timeline **termasuk override**, lalu membersihkan status override.
- Kode aktual: `TimelinePlayback::stop()` menghentikan placement Timeline
  (`placement_id != 0`) dan membersihkan daftar override di player, tetapi clip Session yang
  sudah mengambil alih layer (`placement_id == 0`) **tetap berbunyi**.

**Rekomendasi (default aman untuk live performance):**

- **Stop Timeline** = transport stop:
  - semua placement yang dimiliki Timeline dihentikan (event `Stopped`),
  - status override Timeline dibersihkan (bookkeeping),
  - clip Session manual yang sudah live di layer override **tetap milik Session** dan tetap
    berbunyi sampai user menghentikannya (Session stop/eject/clear) atau memilih
    “Stop All Layers” (panic).
- Sediakan aksi terpisah **Stop All (Panic)** untuk menghentikan semua layer (Timeline +
  Session) dan reseed playhead.
- Update `docs/arrangement-mode.md` §1.3 agar sesuai kontrak ini, atau jika tim memilih
  kontrak lama (stop Timeline mematikan override juga), implementasikan `Stopped` untuk
  layer override; jangan biarkan dokumen dan kode berbeda.

### 3.4 Mitigasi konflik di UI

- Badge layer di header Timeline dan Session: `T` (Timeline), `O` (Override), `S`
  (Session), `L` (Locked); warna/ikon konsisten tema.
- Tombol **Arm Timeline** di toolbar Timeline; saat armed, border/focus ring Timeline
  terlihat jelas dan cursor/grid Session menunjukkan state “select only” pada layer
  Timeline-owned.
- Klik cell Session saat Timeline Armed pada layer Timeline: bila tidak dalam mode override,
  tampilkan toast singkat “Layer dikuasai Timeline — gunakan Override / Return to Timeline”
  (bukan diam-diam mengabaikan tanpa umpan balik).
- Shortcut `Esc` membatalkan drag/queue; `Shift+klik`/klik kanan tidak boleh menjadi
  override tidak sengaja tanpa modifier yang jelas.
- Saat Timeline playing, **edit struktural** (move/trim/split/delete/duplicate placement)
  dikunci atau meminta konfirmasi pause terlebih dahulu; saat ini `onTimelineEdit()`
  menghentikan transport Timeline diam-diam (`timelinePlayback_.stop()`). Ini juga sumber
  kebingungan live. Rencana: edit langsung hanya saat stopped/paused; saat playing,
  perubahan ditunda atau ditolak dengan notice.

---

## 4. Perilaku page per page

### 4.1 Definisi “page”

Ada dua kemungkinan “page” di RONA dan keduanya perlu dibedakan:

1. **Session page/deck/kolom** (grid Session): deck adalah set clip paralel; kolom adalah
   scene. Ini **bukan** Timeline page.
2. **Timeline page** (multi-timeline): satu sequence/timeline bernama, seperti tab sequence
   di FilmCraft.

Kontrak yang direkomendasikan:

- **Deck switching tidak mengubah Timeline page dan tidak menghentikan Timeline playback.**
  Timeline adalah milik composition; placement merujuk `clipId` lintas deck.
- **Timeline page** adalah unit sequence terpisah di composition yang sama: punya
  `placements`, `loop`, `markers`, `ppq`/durasi sendiri; berbagi `Composition::clips`
  (pool) dan `Composition::layers` (track yang sama, `Layer::id` tetap).
- BPM tetap level composition untuk v0.3 (satu tempo global); tempo map per page ditunda.

### 4.2 Perilaku berpindah page (page per page)

| Kondisi | Perilaku yang disarankan |
|---|---|
| Page aktif saat stopped | Page baru dimuat ke panel; playhead kembali ke loop start page baru atau 0 (posisi playhead per page disimpan di UI state); selection/drag state dibersihkan; thumbnail/overlay mengikuti pool. |
| Page aktif saat playing | Default **queued switch di boundary bar berikutnya** (atau loop end page lama): event `Stopped` untuk placement page lama, event `Started` untuk placement page baru di tick 0/loop start page baru, `Looped/PageSwitched` event; tampilkan badge “Page switch queued · Bar N”. Switch langsung (tanpa menunggu) tersedia saat `launch_quantise == Off` atau via aksi “Switch Now”. |
| Page baru kosong | Timeline page kosong; playhead 0; layer ownership Timeline dilepas dari placement lama (jika sempat aktif) lalu dihentikan; Session override dibersihkan atau dipertahankan sesuai kebijakan switch (rekomendasi: switch page adalah explicit transport jump → clear override seperti `seek`). |
| Page memiliki panjang berbeda | Switch quantized memulai page baru dari playhead 0/loop start page baru; transport master beat tetap jalan. Tidak memaksa “same song tick” agar tidak masuk di tengah clip baru secara tidak sengaja; opsi “continue at same tick” ditunda. |
| Edit page | Semua edit memakai page aktif; page id ikut tercatat di undo entry. Undo/redo yang memulihkan page lain otomatis mengaktifkan page tersebut agar perubahan terlihat. |
| Save/load | Simpan semua page + page aktif + posisi/urutan tab; proyek satu page tetap kompatibel dengan format lama. |
| Close page | Minimal satu page tersisa; page yang masih direferensikan transport dihentikan dulu jika aktif; duplicate page = salinan placements/markers/loop dengan id placement baru. |

### 4.3 Model data yang disarankan

```text
TimelinePage {
  id: uint64
  name: string
  color: int
  timeline: Timeline        // placements, markers, loop, version, ppq
  order: int                // urutan tab (atau vector order)
}
Composition {
  clips: map<clipId, Clip>  // shared pool
  layers: ...               // shared tracks
  timelines: vector<TimelinePage>
  active_timeline_id: uint64
  // kompatibilitas: bila hanya satu page, serialisasi bisa tetap memakai field `timeline`
}
```

Transport API:

```text
TimelinePlayback::setPage(pageId) / pageId()
TimelinePlayer::configure(page)   // tetap murni
// switch page saat playing:
requestPageSwitch(pageId, quantized=true)
  -> PageSwitchEvent { fromPageId, toPageId, atTick, tickInNewPage, quantized }
```

Format file: karena v0.3 belum dirilis dan format v3 sudah ada, tambahkan field additive
`timelinePages` + `activeTimelineId` (tetap `formatVersion: 3`, `minReader: 3` sebelum
rilis; jangan naikkan versi setelah rilis tanpa kebijakan migrasi). Proyek satu timeline
lama tetap dibaca sebagai satu page; proyek dengan banyak page ditulis dengan array +
`timeline` mirror page aktif untuk kompatibilitas pembaca sederhana.

---

## 5. Perlu mode Timeline?

### 5.1 Evaluasi opsi

| Opsi | Kelebihan | Kekurangan | Rekomendasi |
|---|---|---|---|
| **Hard mode** (hide/lock Session saat Timeline mode, transport terpisah) | Konflik paling sedikit; familiar untuk editor NLE | Bertentangan dengan prinsip “panel, bukan mode”; mematikan live performance (trigger Session saat Timeline jalan); menyembunyikan grid membuat kerja cepat sulit. | Tidak untuk default. |
| **Tanpa mode**, hanya override otomatis seperti sekarang | Fleksibel; paling cepat | Klik tidak sengaja merebut layer; tidak ada status jelas; risiko saat live; dokumen/kode stop tidak konsisten. | Tidak cukup. |
| **Soft transport focus** (`Timeline Armed` / `Session Live`) + layer ownership lock | Konflik dicegah tanpa modal; Session tetap terlihat dan bisa di-override secara eksplisit; bisa diintegrasikan dengan workspace Arrange/Live; compatible dengan single master clock. | Perlu UI state/jaminan (badge, lock, notice, shortcut) dan test aturan transisi. | **Pilih ini.** |

### 5.2 Rincian soft mode

- State `TransportFocus`: `TimelineArmed` atau `SessionLive`; disimpan di UI state,
  **bukan** properti proyek (tidak ikut `.rona`, tidak mengubah hasil save/load).
- `TimelineArmed`:
  - Timeline transport controls aktif (`Space` saat panel Timeline fokus, tombol Play,
    scrub, loop, marker).
  - Layer yang punya placement aktif/akan datang berstatus Timeline-owned; trigger Session
    hanya boleh lewat **Override** eksplisit.
  - Edit Timeline aktif; edit struktural saat playing diblokir/ditunda (lihat §3.4).
  - Workspace “Arrange” dapat mengaktifkan fokus ini otomatis, tetapi berpindah workspace
    Live tidak menghentikan playback.
- `SessionLive`:
  - Grid Session menjadi sumber perintah utama; Timeline boleh tetap diputar di background
    atau dijeda. Trigger Session meng-override layer per aturan lama.
  - Panel Timeline boleh tetap terlihat tetapi editing Read-only/di-lock saat playback
    Session.
- Shortcut: `Shift+Tab` atau tombol Arm/Takeover di header; badge status di header window
  agar selalu jelas “Timeline Armed” vs “Session Live”.
- Engine tetap **satu master clock, satu scheduler**; mode hanya mengatur siapa yang boleh
  mengirim perintah, bukan mesin playback kedua.

### 5.3 Mitigasi teknis pendukung

- Domain murni: tambah `core::TransportArbiter` (tanpa Qt/OBS) yang menyimpan
  `TransportFocus`, `LayerOwner`, antrean override, dan fungsi transisi/permission:
  `canLaunchSession(layerId)`, `canEditTimeline(playing)`, `overrideLayer(layerId, explicit)`.
- MainWindow memanggil arbiter untuk semua jalur trigger (cell, column, keyboard/MIDI,
  MCP) sehingga tidak ada jalur “bocor” yang melewati lock.
- Test unit: transisi owner, override eksplisit vs biasa, stop Timeline vs override,
  page switch + override, edit lock saat playing.

---

## 6. Clip hanya boleh pada layer sesuai layernya

### 6.1 Masalah sekarang

- `MainWindow::addClipToTimeline()` mengambil `sessionLayer` hanya untuk membaca cell,
  lalu memakai `layerRow` target bebas; `Placement.layerId` = layer target.
- `TimelinePanel` drag/drop menerima `layerRow` bebas; `onTimelineEdit(Move)` mengubah
  `rowDelta`; duplicate bisa dengan layer lain; `validateTimeline()` tidak memeriksa
  kepemilikan layer clip.
- `arrangement-mode.md` §1.4 lama mengizinkan referensi lintas layer; ini harus direvisi
  sesuai keputusan baru: **1 clip milik 1 layer**.

### 6.2 Kontrak yang direkomendasikan

- Definisi **pemilik clip**: `Layer::id` dari slot Session tempat clip berasal
  (`layer.clips[col]` atau `decks[d].clips[layerRow][col]`); pool clip menyimpan
  `ownerLayerId` (field additive, di-repair saat load). Generator/MIDI/media semuanya sama.
- **Aturan validasi**: placement sah hanya jika `clip.ownerLayerId == placement.layerId`.
  `validateTimeline()` menolak pelanggaran; `repairTimeline()` mengembalikan placement ke
  layer pemilik jika memungkinkan dan tidak overlap, atau membuang dengan log jelas.
- **UI Timeline**:
  - Drag cell Session ke Timeline: hanya baris layer dengan `Layer::id` sama yang menerima
    drop. Baris lain menampilkan cursor `not-allowed` dan highlight merah; drop ditolak
    dengan tooltip/notice.
  - Double-click / **Add at Playhead**: target selalu layer pemilik clip; jika user memilih
    baris lain, pilih baris pemilik otomatis atau tampilkan pesan “Clip milik Layer 1”.
  - Move placement: horizontal bebas; vertikal **dikunci** (`rowDelta` diabaikan/ditolak).
    Multi-select yang berasal dari layer berbeda tetap hanya bisa digeser horizontal.
  - Duplicate: tetap di layer pemilik; untuk memakai clip yang sama di layer lain user
    harus **Make unique / duplicate clip ke layer tujuan** (aksi eksplisit yang membuat
    `clipId` baru dengan `ownerLayerId` layer tujuan).
  - Split/trim/loop-extend selalu mempertahankan `layerId`.
  - Replace source: hanya clip dari layer yang sama (atau lakukan Make unique).
- **Deck**: deck switching tidak mengubah `Layer::id`; clip dari deck lain yang berada di
  layer yang sama (`Layer::id` sama) tetap boleh dipakai. Cross-deck saja yang boleh,
  cross-layer tidak.
- **Migrasi proyek lama/format v2**: clip lama yang belum punya owner diturunkan dari slot
  layer-nya saat `buildClipPool()`; jika id yang sama muncul di lebih dari satu layer
  (mis. duplikasi lama), tetapkan owner utama + daftar member atau lakukan copy-on-load
  menjadi clip unik per layer. Placement lama yang melanggar diperbaiki/dibuang dengan
  log; jangan diam-diam memindahkan clip tanpa notice.
- **Kontrol panel/inspektor**: clip tetap dapat diedit dari panel Clip walau layer pemilik
  sedang dimainkan Timeline; perubahan definisi clip otomatis berlaku ke semua placement
  clip itu (satu sumber, banyak penempatan).

---

## 7. Perilaku seek Timeline tanpa retrigger

### 7.1 Masalah sekarang (root cause)

1. `TimelinePlayer::seek(tick)` menghitung active set baru, tetapi selalu mengeluarkan
   `Started` untuk semua placement yang aktif di tick baru — termasuk yang sudah aktif
   sebelum seek.
2. `MainWindow::applyTimelineEventsLocked()` memperlakukan `Started` sebagai trigger baru:
   `rt.generation++`, reset `rt.clip_id/active`, reset `active_since`.
3. `syncAudioEngine()`/`enforceUiTransport()` menganggap generation berubah = restart
   decoder/source; `VideoSync` di-reset, `needStartSeek=true`, voice audio dimulai ulang.
4. `timelineScrubTick()` memanggil `scrubTo()` setiap gerakan mouse; setiap langkah
   menghasilkan `Started` baru → retrigger berulang saat scrub.
5. Offset `offsetTick + (tick - startTick)` sudah dipakai **hanya pada event Started**;
   tidak ada mekanisme “seek posisi” untuk placement yang tetap aktif.

### 7.2 Semantik yang diinginkan

- **Placement lifecycle** dan **posisi media di dalam placement** dipisahkan:
  - `Started`: placement **masuk** active set (boundary start normal, seek dari luar
    placement, play mulai dari tengah placement). Satu-satunya saat generation/trigger
    baru dibuat.
  - `Stopped`: placement **keluar** active set (boundary end, seek ke luar, stop, page
    switch).
  - `Seeked` (baru): placement **tetap aktif**, tetapi song tick berubah; posisi lokal
    berubah ke `offsetTick + (newTick - startTick)`. Tidak menaikkan generation; tidak
    stop/start decoder; hanya meminta media/voice berpindah posisi.
  - Event `Looped` tetap ada; jika placement yang sama tetap aktif melewati loop wrap,
    ia mengeluarkan `Seeked` (atau `Looped` + `Seeked`), bukan `Stopped+Started`.
- **Visual mengikuti transport/durasi clip**:
  - Video engine-mapped (`rona_media`) mengikuti `playhead.sourceSeconds` engine; saat
    `Seeked`, engine menggeser clock voice ke detik baru tanpa rebuild voice.
  - Video OBS native (`ffmpeg_source`/legacy) tidak retrigger: panggil
    `obs_source_media_set_time()` ke detik `playStart + clipOffsetSeconds` pada source yang
    sama; jangan reset `VideoSync`/generation; jangan panggil `media_play_pause(false)` jika
    sebelumnya paused (state paused/playing dipertahankan). Saat playing, frame berikutnya
    mengikuti waktu baru; saat paused, tampilkan frame di posisi baru (scrub preview).
  - Node graph/generator: jangan rebuild graph; phase visual dihitung dari posisi song/
    timeline lokal (bukan `active_since` restart), sehingga seek hanya mengubah waktu.
  - Audio: untuk voice Timeline, seek posisi lewat `requestSeek` per instance key
    (`placementId`/voiceId) atau mekanisme `seekSerial` di `AudioClipSpec`; decoder/PCM/
    stretcher/loop tetap hidup. Tidak ada `generation++` saat `Seeked`.
- **Tidak selalu trigger di durasi awal**:
  - Masuk placement di tick mana pun (play dari tengah, seek ke tengah, loop wrap) selalu
    memakai `clipStartTick = offsetTick + (tick - startTick)` → konversi detik sesuai BPM
    → clamp/loop terhadap durasi trim/media.
  - Jika placement `loop == true`: posisi media wrap modulo durasi sumber/trim selama
    placement masih aktif; tidak restart dari 0 hanya karena seek.
  - Jika `loop == false` dan placement lebih panjang dari sumber: setelah sumber habis,
    visual menahan frame terakhir / audio senyap sampai placement end (kebijakan
    `OnceHold`), bukan retrigger; placement end tetap `Stopped`.
  - Seek saat stopped: placement yang berada di tick baru boleh disiapkan sebagai preview
    (highlight/frame) tetapi **tidak** dihitung sebagai play/retrigger yang berjalan;
    playhead mengikuti mouse scrub; status playing dipertahankan.

### 7.3 API murni & perubahan runtime yang disarankan

```text
// core timeline_playback.h
enum class TimelinePlaybackEvent::Kind { Started, Stopped, Seeked, Looped };
struct TimelinePlaybackEvent {
  Kind kind;
  uint64_t placementId, clipId, layerId;
  int layerIndex;
  int64_t tick;        // song tick kejadian
  int64_t clipTick;    // offsetTick + (tick - startTick) untuk Started/Seeked
};

std::vector<TimelinePlaybackEvent> TimelinePlayer::seek(int64_t tick);
// diff: oldActive ∩ nextActive -> Seeked (bukan Started);
//       nextActive \ oldActive -> Started;
//       oldActive \ nextActive -> Stopped;
```

```cpp
// LayerRuntime (engine/mix_state.h) — usulan field additive
uint64_t placement_id = 0;
int64_t placement_clip_start_tick = 0;
uint64_t placement_seek_serial = 0; // naik hanya saat Seeked (bukan trigger)
```

```cpp
// AudioEngine — usulan
void requestSeekInstance(uint64_t voiceKeyOrInstanceKey, double mediaSeconds);
// atau AudioClipSpec: seekSerial + seekPosition; syncAudioEngine hanya mengirim
// serial berubah, engine menerapkan seek ke voice yang sudah ada tanpa recreate.
```

`MainWindow`:
- `applyTimelineEventsLocked()`:
  - `Started` → generation++, set clip/placement, `placement_clip_start_tick = ev.clipTick`,
    minta source start seek/offset (perilaku sekarang).
  - `Seeked` → update `placement_clip_start_tick`/`placement_seek_serial`, panggil
    `audio.requestSeek...` dan untuk non-engine video set `needSeekPosition` (bukan
    `needStartSeek`); tidak `generation++`, tidak clear active, tidak reset `VideoSync`
    kecuali perlu koreksi drift.
- `syncAudioEngine()` menyusun `AudioClipSpec.position` dari
  `timelineTicksToSeconds(placement_clip_start_tick, comp_.bpm)` (plus wrap untuk loop),
  dan membawa `seekSerial`; perubahan serial memicu seek posisi di voice tanpa restart.
- `timelineScrubBegin/ScrubTick/ScrubEnd` memakai jalur `Seeked` yang sama; saat scrub,
  clock ditahan (`beginScrub`), jadi tidak ada boundary advance; visual/audio mengikuti
  posisi scrub tanpa retrigger.

### 7.4 Kasus tepi yang harus diuji

| Kasus | Hasil yang diharapkan |
|---|---|
| Seek di dalam placement yang sama | `Seeked` saja; generation tetap; frame/audio pindah ke posisi baru; playing state tetap. |
| Scrub di dalam placement yang sama | Banyak `Seeked` (boleh di-throttle); tidak ada `Started/Stopped`; tidak ada restart decoder. |
| Seek dari placement A ke B di layer sama pada tick yang sama | `Stopped(A)` + `Started(B)` dengan `clipTick` offset B yang benar. |
| Seek dari luar placement ke tengah placement | `Started` dengan `clipTick = offsetTick + (tick - startTick)`; media mulai dari tengah, bukan 0. |
| Loop wrap dengan placement melintasi loop end/start | Placement yang tetap aktif → `Seeked`; yang berubah → `Stopped/Started`; `Looped` sekali. |
| Seek saat paused | Posisi pindah, frame terlihat, tetap paused; play berikutnya melanjutkan dari situ. |
| Seek saat playing dengan AudioEngine aktif | Engine clock di-resync ke song tick; voice lama di-seek tanpa recreate; scheduler boundary di-reschedule. |
| Seek saat AudioEngine mati | Fallback UI tick + OBS `media_set_time`; tidak retrigger. |
| Clip sumber lebih pendek dari placement (loop on/off) | Loop on: wrap kontinu; loop off: hold/silence di akhir, bukan restart 0. |
| Dua placement clipId sama di layer berbeda | Seek per placement/instance key tidak saling memengaruhi voice pasangan. |

---

## 8. Rencana implementasi bertahap

### P0 — Kontrak & test (1–2 hari)

- Update `docs/arrangement-mode.md`: revisi keputusan #4 (layer lock) dan #3 (stop vs
  override), tambah bagian transport focus & multi-page mengacu dokumen ini.
- Tambah test kerangka untuk event `Seeked`, owner layer, dan arbiter (masih boleh skip
  implementasi UI).

**Exit:** dokumen kontrak disetujui; tidak ada kode perilaku berubah.

### P1 — Seek tanpa retrigger + layer lock (prioritas tertinggi, 3–5 hari)

1. Ubah `TimelinePlayer::seek()` mengeluarkan `Started/Stopped/Seeked` berdasarkan diff
   active set; tambah `clipTick` di event; update test `TimelinePlayback`.
2. `TimelinePlayback::scrubTo()` dan loop wrap memakai diff yang sama; pastikan loop wrap
   tidak retrigger placement yang tetap aktif.
3. `MainWindow::applyTimelineEventsLocked()` + `LayerRuntime.placement_seek_serial`:
   `Seeked` update posisi tanpa `generation++`; `syncAudioEngine` kirim seek position
   serial; `AudioEngine` tambah `requestSeek` per instance/voice.
4. `enforceUiTransport`: tambah state `seekPosition` untuk non-engine video (set time +
   pertahankan paused/playing), jangan reset sync/generation pada `Seeked`.
5. Layer lock:
   - Tambah owner layer clip (`Clip::ownerLayerId` additive atau helper dari slot);
   - `validateTimeline`/`repairTimeline` tolak/betulkan placement lintas layer;
   - `addClipToTimeline`, `onTimelineAddClip`, drag/drop panel, `onTimelineEdit(Move)`,
     duplicate dibatasi sesuai owner layer; UI not-allowed + notice;
   - test core + UI smoke.

**Exit:** seek/scrub tidak menaikkan generation dan tidak memicu restart sumber (test
assertion + log); clip tidak bisa ditaruh/dipindah ke layer lain; suite lulus.

### P2 — Transport focus & arbiter (2–4 hari)

- `core::TransportArbiter` murni (focus TimelineArmed/SessionLive, LayerOwner, override
  eksplisit, canLaunch/canEdit), test unit.
- MainWindow: semua jalur trigger (cell, column, keyboard, MIDI/OSC/MCP) lewat arbiter;
  toggle Arm/Return to Timeline; badge layer; edit lock saat playing; notice konflik.
- Putuskan dan implementasikan kontrak stop Timeline vs override (default rekomendasi §3.3)
  plus aksi “Stop All Layers”.

**Exit:** trigger Session pada layer Timeline-owned tidak langsung override saat Armed;
override eksplisit berfungsi; tidak ada jalur bocor; test transisi + smoke.

### P3 — Multi-timeline page/tab (4–7 hari)

1. Model `TimelinePage` + `Composition.timelines`/`active_timeline_id`; serialisasi
   additive v3 (single-page tetap menulis `timeline`), migrasi load; repair id page.
2. `TimelinePlayback`/`TimelinePlayer` page id + `PageSwitchEvent`; switch stopped dan
   quantized saat playing; override policy saat switch.
3. UI tab strip (tambah/hapus/duplikat/rename/reorder), page switch shortcut, simpan
   posisi tab/playhead per page; undo entry membawa page id dan restore mengaktifkan page.
4. Test: roundtrip multi-page, switching page stopped/playing, loop/marker per page,
   undo lintas page, smoke.

**Exit:** pengguna bisa membuat 2+ page, menyusun clip di masing-masing, memutar dan
berpindah page tanpa suara layer lama tertinggal; proyek satu page tetap kompatibel.

### P4 — Polish & dokumentasi (2–3 hari)

- Dokumentasi user-guide: mode/focus, override, layer lock, multi-page, shortcut.
- Performance check: seek scratch/benchmark (tidak ada lonjakan xrun/restart), CPU repaint
  block thumbnails, cache peak waveform.
- Update roadmap status dan acceptance v0.3.0; tetap `0.2.10` tanpa rilis sampai approval.

---

## 9. Risiko & mitigasi

| Risiko | Mitigasi |
|---|---|
| `Seeked` tidak menangani video OBS native → frame beku/salah | Add state eksplisit `seekPosition` + test manual/driver; log `VideoSync` seek; fallback ke `set_time` + frame probe. |
| Voice audio per `clipId` tertukar saat clip muncul di dua placement | Gunakan instance key/voiceId per placement (`placementId`/ClipGraph lane) untuk seek; test dua placement clip sama. |
| Layer lock memecah proyek lama / tool yang selama ini cross-layer | Migrasi otomatis dengan log; Make unique; jangan hapus data diam-diam; test fixture lintas layer. |
| Multi-page menambah kompleksitas undo/autosave | Undo snapshot sudah memuat `Composition`; tambah active page di UI restore, autosave sudah snapshot penuh; test undo lintas page. |
| Page switch saat playing menimbulkan klik/voice tertinggal | Quantized switch di boundary bar/loop; selalu `Stopped` page lama + rebuild scheduler; smoke dengan audio engine. |
| Soft mode masih bisa dibocori jalur trigger lain (MIDI/OSC/MCP) | Semua jalur lewat `TransportArbiter`; grep/test jalur trigger; tidak ada `launch` langsung ke `mix_.layers`. |
| Edit Timeline saat live menghentikan transport | Lock edit saat playing atau pause otomatis dengan notice; test UI. |
| Regresi performa/waveform decode | Poll waveform non-blocking; batasi retry; cache di AudioEngine; test smoke. |

---

## 10. Keputusan yang perlu disetujui sebelum implementasi

1. **Lama stop Timeline vs override:** rekomendasi default: stop Timeline hanya
   menghentikan placement Timeline + clear bookkeeping override; manual Session override
   tetap live sampai dihentikan Session (ada tombol “Stop All Layers” terpisah). Setuju?
2. **Layer lock:** setuju clip hanya boleh di layer pemilik; cross-layer hanya via
   “Make unique/duplicate clip ke layer tujuan” (revisi `arrangement-mode.md` §1.4)?
3. **Transport focus:** setuju soft mode `Timeline Armed` / `Session Live` (bukan hard
   mode) + tombol/badge Arm/Override/Return, dan edit struktural diblokir saat playing?
4. **Multi-timeline page:** setuju TimelinePage tabs dengan pool/layer bersama, switch saat
   playing quantized ke bar/loop boundary, default mulai page baru dari 0/loop start?
5. **Seek:** setuju event `Seeked` tanpa `generation++`/retrigger, dan video/audio
   mengikuti transport dengan seek posisi; placement non-loop yang lebih panjang dari
   sumber menahan frame terakhir / senyap sampai placement end?
6. **Format:** setuju menambah field additive multi-page di format v3 sebelum v0.3.0
   dirilis, tanpa bump versi metadata rilis (tetap 0.2.10 selama pengembangan)?

Jika keenam default di atas disetujui, implementasi dimulai dari **P1 (seek tanpa retrigger
+ layer lock)**, lalu **P2 (transport focus)**, lalu **P3 (multi-page)**.
