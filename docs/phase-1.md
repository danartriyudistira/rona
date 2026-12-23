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

- Layer video kini dikomposit lewat **scene OBS**: opacity, blend 7 mode, fit/letterbox,
  dan crossfade bekerja. Efek/transform rantai penuh dan blend Overlay/Difference belum.
- Preview menampilkan clip yang di-cue secara terpisah (sumber libobs kedua), tetapi masih
  render langsung tanpa efek/transform layer.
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

**Belum**: speed/reverse/ping-pong (butuh decoder sendiri), preview clip (pilar 4),
save/load (pilar 5).

## OBS sources (fase A–B) — selesai

- Model sumber generik: `{ "type": "obs", "id": "<obs_source_id>", "settings": {...} }`;
  `video`/`image`/`camera` lama tetap dibaca dan dipetakan ke id OBS.
- Renderer membuat sumber lewat `obs_source_create` berdasarkan id + settings, mute audio
  (`obs_source_set_volume(0)`), dan memakai scene fit yang sama.
- Modul OBS yang dimuat kini termasuk `obs-browser` dan `win-capture`.
- Deployment Qt: app dibangun dengan Qt 6.8, tetapi **runtime memakai Qt 6.11.1 milik OBS**
  (forward compatible) karena `obs-browser` diimpor terhadap Qt 6.11. `obs-frontend-api.dll`
  ikut dibawa. `scripts/bootstrap-obs.ps1` mengekstrak `vendor/obs/qt`; CMake menyalinnya
  setelah stage.
- Tab **Sources** adalah tree bergaya browser source VJ: **VIDEO SOURCES** (family
  generator native), **CAPTURE DEVICES**, **OTHER SOURCES** (Website, Nodes), dan
  **MY SOURCES** (preset simpanan user). Family bisa dibuka untuk preset-nya. Dobel-klik
  atau drag item menambahkan clip ke layer terpilih; kotak **Search sources** memfilter
  family dan preset.
- Tab **Files** memuat video, audio (mp3/wav/ogg/aac/flac/m4a/opus), gambar, dan `.html`:
  dobel-klik atau drag ke sel. File `.html` dibuka sebagai browser clip dengan URL file
  lokal. Entri **Website** di Sources menawarkan **Kode (HTML/CSS/JS)**, **File .html**,
  **URL**, atau halaman kosong; mode kode menyimpan ketiga bagian di dalam project.
- Browser default memakai `data:text/html,...` sehingga langsung tampil.
- Gate: media, image, text, color, browser semuanya tampil dan tidak gagal modul.

Catatan: audio sumber di-mute untuk v1; property editor penuh menyusul (fase C).
Env bantu: `RONA_ADD_SOURCE=browser_source` menambahkan sumber saat start.

## Clip tab: patch file + parameter per tipe — selesai

Tab **Clip** menampilkan editor sesuai `id` sumber OBS, dengan tombol **Patch file**
sebagai aksi utama:

| Sumber | Patch file | Parameter |
|---|---|---|
| Website | `.html` / URL / kode | tab Code (HTML, CSS, JS) + URL, CSS, width/height, FPS, custom FPS, restart, shutdown |
| Media | video | path, loop, restart, hardware decode, clear on end, close when inactive |
| Image | gambar | path, unload |
| Text | font (TTF/OTF) | teks, font face, ukuran, warna |
| Color | — | warna, width/height |
| Camera | — | device id (stopgap) |
| Window capture | — | window id (stopgap) |
| Monitor capture | — | monitor id, capture cursor |
| VLC | — | path, loop |

Semua perubahan dikirim lewat `SourceUpdate` dan diterapkan dengan `obs_source_update`
secara live. Font yang di-patch didaftarkan ke `QFontDatabase` lalu keluarganya dipakai.

Bukti: `docs/phase-1-clip-tab.png`.

## Clip tab: layout ala Resolume — selesai

Riset panel clip VJ (Resolume memakai header thumbnail + nama, lalu kartu seksi yang bisa
dilipat) diterapkan ke tab **Clip**:

- **Header**: thumbnail live 104×58 dari capture renderer, badge tipe (BRO/VID/TXT/...),
  posisi Layer/Column, dan ringkasan URL/path.
- **SOURCE** (kartu bisa dilipat): tombol **Patch file** sebagai aksi utama, lalu parameter
  khusus tipe sumber; Browser mendapat **Open interactive window**.
- **PLAYBACK**: mode Loop / Once & hold / Once & clear, trigger Normal / Toggle, dan
  Autopilot (Off, Next, Previous, Random, First, Last) — nilainya tersimpan di
  `.syntetika` dan dipakai playback saat clip ditrigger.
- **INFO**: source id, resolusi live, durasi live (media), posisi, dan clip id.
- Tab Clip otomatis terbuka saat clip dipilih; scroll selalu kembali ke atas.
- Env bantu: `RONA_BROWSER_URL=file:///...` memuat halaman uji saat start.

## UI minimalism - selesai

Pembersihan tampilan sebelum melanjutkan audio loop/warp:

- **Toolbar**: pil `AUDIO/MIDI/MAP/LINK/CLOCK` yang disabled dan tombol `Mapping` dihapus.
  `New/Open/Save/Save As` hanya ada di menu **File** (Ctrl+N/O/S). `Output`, `Fullscreen`
  (F11), dan `Settings` (Ctrl+,) tetap satu-satunya aksi toolbar di kanan.
- **Clip tab**: ringkasan klip di atas (nama, Layer/Column, tipe sumber), seksi **Source**
  terbuka default, **Transport** dan **Transform** tetap terlipat. Tab tidak lagi terlihat
  kosong saat dibuka.
- **Clip Source**: kontrol video generik (Resize, Flip, R/G/B/A, Box W/H, Blend)
  dipindah ke drawer **Transform** yang terlipat, jadi Source tetap ringkas.
- **Dock**: tidak ada judul ganda. Panel yang di-tab memakai tab bar sebagai satu-satunya
  header; drag tab memindah panel ke area lain (tabify dengan panel di bawah kursor) atau
  melepasnya jadi jendela bila dilepas di luar window. Panel yang berdiri sendiri (tanpa
  tab) memakai title bar sebagai header/drag handle. Group dan Effects (masih placeholder)
  tidak dimasukkan ke layout atau menu **Panels**, tetapi dock-nya tetap ada agar layout
  lama dan test float tidak rusak.
- **Monitor**: tombol Play dan Cue dihapus; strip preview tinggal waktu + scrub.
- **Layer Control**: sel header kiri kini berisi **CLEAR ALL**, **MASTER**, dan
  **Crossfader A/B** dalam satu baris, sejajar dengan header kolom. Lebar sel tetap
  sama dengan kolom strip supaya header kolom dan cell di bawahnya tidak bergeser.
- **Clip transport**: baris timeline dibuat setinggi track (30 px); playhead menempel di
  tepi atas track, tidak lagi melayang di baris kosong. In/Out dan cue tetap di tempat.

## Node editor visual pass - selesai

Mengadopsi bahasa visual TouchDesigner tanpa menyalin kepadatannya:

- **Keluarga node** diberi warna: MIDI ungu, audio amber, control biru, output teal,
  audio loop merah muda. Border dan header memakai warna keluarga.
- **Header** berisi judul, tiga flag kecil **B/V/L** (bypass, view, lock), dan aksen
  kiri. Flag bisa diklik; bypass meredupkan node, lock mencegah drag.
- **Port** digambar sebagai soket kotak: terisi bila terhubung, kosong bila belum.
  Label port hanya muncul saat node dipilih atau di-hover agar canvas tidak ramai.
- **Footer** menampilkan tipe operator (`midi_clip`) dan jumlah port (`1 in ? 0 out`).
- **Kabel** memakai underlay gelap + warna tipe, lebih tebal untuk audio/video,
  putus-putus untuk float/control. Hover menebalkan kabel; klik memilih kabel,
  Delete menghapusnya.
- Grid minor/major lebih halus; node terpilih mendapat glow tipis.

## Node dikelompokkan per domain - selesai

Node sekarang punya kategori eksplisit di core (`NodeCategory`: Visual, Audio, MIDI), jadi
editor tidak lagi menebak warna dari nama tipe.

- **Warna aksen** per domain, dipakai di strip kiri, tint header, border saat hover/select,
  dan glow seleksi: Visual amber `#FFB454`, Audio biru `#6EA8FF`, MIDI ungu `#B18CFF`.
  Badan kartu tetap gelap supaya teks dan port tetap terbaca.
- **Badge kategori** di footer kartu (`VIS` / `AUD` / `MIDI`) sewarna aksen, di samping id
  tipe. Port tetap memakai warna tipe port (video/audio/midi).
- **Picker bergrup**: combo di toolbar menampilkan header grup Visual/Audio/MIDI (tidak
  bisa dipilih) dengan titik warna, dan menu klik kanan **Add node** berisi submenu per
  domain, masing-masing dengan ikon warna yang sama.
- **Perbaikan id ganda**: node audio noise kini `audio_noise` ("Noise (Audio)"). Sebelumnya
  id `noise` dipakai dua kali sehingga `findNodeType("noise")` selalu mengembalikan node
  visual dan Noise audio tidak pernah bisa dipakai. Project lama tidak terpengaruh karena
  node `noise` lama memang selalu ter-resolve ke node visual.
- **Test**: setiap tipe punya kategori yang cocok dengan domainnya, semua id unik, tiga
  node MIDI berkategori MIDI, dan `audio_noise` terpisah dari `noise`.
- Kategori tidak disimpan ke `.rona` (turunan dari tipe node), jadi format project tetap.

## Node Editor: viewport & interaksi - selesai

Kontrol mouse dan viewport disamakan dengan ritme TouchDesigner:

- **Pan**: drag kiri di kanvas kosong; middle-drag; atau Space + drag kiri. 1:1 mengikuti
  kursor dan tidak menggeser node.
- **Zoom**: wheel di kanvas, berpusat di kursor (`0.25x`?`2.5x`). Rumus anchor menjaga
  titik di bawah kursor tetap.
- **Frame**: tombol **Home** / `H` untuk semua node, **Frame** / `F` untuk node terpilih.
- **Seleksi**: klik kiri memilih; Shift/Ctrl + klik menambah/mengurangi; shift-drag kiri
  di area kosong atau right-drag untuk marquee.
- **Drag node**: node terpilih bergerak bersama; snap posisi disimpan di graph. Flag
  `lock` mencegah drag.
- **Kabel**: drag output ke input, atau klik output lalu klik input. Hover menebalkan,
  klik memilih, `Delete` menghapus. Middle-click kabel memutus; context menu wire juga
  menyediakan Disconnect.
- **Rewire**: menekan kabel lalu men-drag akan menarik ujung sumbernya; lepas di input
  lain untuk memindahkan koneksi, lepas di area kosong tidak mengubah apa pun. Klik tanpa
  drag hanya memilih.
- **Seleksi kabel** memakai garis putih tipis (2.6 px) dengan glow sewarna kabel, bukan
  slab putih lebar, supaya tidak terlihat seperti bentuk asing di canvas.
- **Perbaikan koneksi**: pencarian port sumber kini membandingkan **id node**, bukan
  index. Sebelumnya drop ke node yang kebetulan index-nya sama dengan id sumber ditolak
  diam-diam.
- **Context menu**: right-click node untuk Bypass/Lock/Duplicate/Disconnect/Delete;
  right-click kanvas kosong untuk Add node di posisi kursor.
- **Insert operator**: drag satu node ke atas kabel lalu lepas; node disisipkan ke jalur
  sinyal jika ada port input/output yang kompatibel.
- **Persistence**: posisi `x/y`, kabel, dan viewport (`view.pan_x`, `view.pan_y`,
  `view.zoom`) disimpan di graph JSON. File proyek bisa `.rona` (alias lama
  `.syntetika`); keduanya dibuka oleh Rona.

### Panel parameter (inspector kanan)

- Parameter angka memakai slider + angka di kanan, bukan spin box permanen.
- Drag di mana pun pada bar mengubah nilai secara relatif (tidak melompat saat
  diklik), sehingga double-click tidak mengubah nilai lebih dulu.
- **Double-click** pada bar/angka membuka editor angka sebaris; `Enter` menyimpan,
  `Esc` membatalkan. Pemisah desimal selalu titik, apa pun locale Windows.
- **Klik kanan** mengembalikan parameter ke nilai default (angka, pilihan, warna).
- Wheel di panel tidak mengubah nilai, jadi scroll tidak pernah "merusak" preset.

## Node Editor: search palette - selesai

Palette pencarian node (backlog P0-2), gaya TouchDesigner/Blender:

- **Buka**: double-click kanvas kosong, atau tekan `Tab` (shortcut window-level — Qt
  men-route Tab ke focus navigation sebelum kanvas melihatnya). Posisi palette mengikuti
  kursor terakhir di kanvas.
- **Filter fuzzy** atas label dan type id, dengan bonus prefiks dan run berurutan; satu
  huruf ketiksalah ditoleransi pada prefiks, sehingga `blu` menemukan **Blend**.
- **Grup**: Recent (8 jenis terakhir dari `QSettings`, terbaru di atas) lalu grup kategori
  (Visual, Audio, ...). Item diurutkan menurut skor; tanpa query, Recent + katalog penuh.
- **Enter** menyisipkan node lewat satu jalur `NodeEditorWindow::addNodeAt` di posisi
  kursor graph; node langsung terpilih dan inspector terisi. **Esc** menutup palette tanpa
  menutup dialog editor (fokus kembali ke kanvas lewat `hideEvent`).
- Buka palette di dalam `mouseDoubleClickEvent` langsung akan kalah: release yang
  menyelesaikan double-click datang sesudahnya dan menutup `Qt::Popup` yang press-nya
  berasal dari kanvas — jadi buka ditunda ke `mouseReleaseEvent` lewat flag
  `palettePending_`.
- Test hook: `RONA_NODES_PALETTE="blu"` (buka palette berisi query), `RONA_NODES_OPEN=1`
  (buka editor pada clip `rona_nodes` pertama).

## Node Editor: undo/redo lokal - selesai

Undo/redo lokal di editor (backlog P0-1), snapshot-per-aksi, gaya TouchDesigner:

- **Tumpukan snapshot**: `undostack_`/`redostack_` berisi salinan `core::NodeGraph`.
  Setiap edit user merekam keadaan *sebelumnya* (`recordHistory`); baseline dibedakan
  lewat perbandingan konten `sameContent` yang mengabaikan viewport (pan/zoom), sehingga
  pan dan zoom bebas tanpa mencemari riwayat.
- **Coalescing**: drag node dan drag slider membuka grup riwayat (`beginHistoryGroup` /
  `endHistoryGroup`) — se-gesture = satu langkah undo. `endHistoryGroup` baru menulis
  snapshot bila konten benar-benar berubah dari baseline.
- **Shortcut**: `Ctrl+Z` (Undo), `Ctrl+Y` (Redo), dan `Ctrl+Shift+Z` (sama dengan Redo)
  lewat `QShortcut` window-level plus fallback `keyPressEvent`/`eventFilter`. Kenapa
  `eventFilter`: `QComboBox` yang fokus menelan huruf Z, sementara peta shortcut Qt di
  Windows hanya mengikat Ctrl+Y untuk redo — filter menangkap pasangan tombol di mana pun
  fokus duduk. `QLineEdit`/`QAbstractSpinBox` tetap memakai Ctrl+Z untuk teks sendiri.
- **Apply menjaga konteks**: `applyGraphContent` menukar konten tapi mempertahankan
  pan/zoom aktif dan memangkas selection ke id node yang masih ada; tombol Undo/Redo di
  toolbar aktif/nonaktif mengikuti kedalaman tumpukan.
- **Tidak bentrok dengan undo aplikasi**: `MainWindow::commitUndo(bool force)` di-skip
  selama editor terbuka dan di-commit sekali saat editor `finished`, jadi seluruh sesi
  editor menyusut jadi satu snapshot app-level.
- **Perbaikan kabel tarik**: sebelum menggambar cubic drag-preview, `setBrush(
  Qt::NoBrush)` dulu — sisa brush warna endpoint sebelumnya tidak lagi mengisi path
  menjadi bidang vektor solid saat menyeret kabel.
- Test hook: `RONA_NODES_HISTORY=1` menjalankan 6 add + 1 move + 20-tick slider group +
  1 delete, lalu undo-semua/redo-semua dan memeriksa jumlah entri, keunikan id, dan
  pembersihan redo.

## Node Editor: copy / cut / paste / duplicate dengan kabel - selesai

Copy, cut, paste, dan duplicate subgraph (backlog P0-3):

- **Shortcut & menu konteks**: `Ctrl+C` (Copy), `Ctrl+X` (Cut), `Ctrl+V` (Paste), dan
  `Ctrl+D` (Duplicate) lewat `QShortcut`, `keyPressEvent`, dan `eventFilter` aplikasi
  (tetap meneruskan ke `QLineEdit`/spinbox saat mengetik angka/teks), serta aksi di menu
  klik kanan node dan kanvas kosong (**Paste** di posisi klik).
- **ID unik & kabel internal**: `pasteSelection` dan `duplicateSelection` mengalokasikan
  id berurutan mulai dari `graph_.nextNodeId()` tanpa duplikasi, menggeser posisi
  `+28 px` per paste beruntun (`serial`), memetakan ulang kabel internal (`from` dan `to`
  keduanya berada di dalam seleksi), dan mengabaikan kabel ke node luar/terhapus.
- **Parameter exposed**: pin parameter (`exposed`) ikut digandakan ke id node baru; saat
  node dihapus atau di-cut (`deleteSelected`), entri `exposed` milik node tersebut ikut
  dibersihkan.
- Test hook: `RONA_NODES_CLIPBOARD=1` membangun subgraph 3 node + 2 kabel + 1 exposed,
  menjalankan copy → paste → cut → paste, dan memverifikasi jumlah node/kabel/exposed
  serta kompilasi graph.

## Node Editor: snap, align & distribute, arrow-key nudge - selesai

Snap to grid, align/distribute, dan nudge (backlog P0-4):

- **Snap to Grid**: tombol toggle **Snap** di toolbar mengunci pergeseran drag node ke grid
  minor `24 px` (menahan `Alt` saat drag mengabaikan snap sesaat).
- **Arrow-Key Nudge**: tombol panah (`←` `→` `↑` `↓`) menggeser semua node yang dipilih
  (kecuali node yang di-lock) sebesar `1 px`, atau `10 px` saat menahan `Shift`.
- **Align & Distribute**: menu **Align** di toolbar dan submenu **Align & Distribute** pada
  klik kanan multi-seleksi menyediakan 6 aksi perataan (**Align Left / Horizontal Center /
  Right / Top / Vertical Center / Bottom**) dan 2 aksi pemerataan jarak (**Distribute
  Horizontally / Vertically** untuk 3+ node) dalam satu langkah undo.
- Test hook: `RONA_NODES_ALIGN=1` menyisipkan 5 node pada koordinat acak, menjalankan
  `Align Top`, `Distribute Horizontally`, serta nudge `1 px` dan `10 px`, lalu memverifikasi
  kelima node sejajar dan berjarak sama.

## Node Editor: status badge & preview thumbnail per node - selesai

Badge status/error dan preview thumbnail per node (backlog P0-5):

- **Deteksi error (`rebuildStatuses`)**: dijalankan hanya ketika graph berubah (bukan di
  `paintEvent`), memeriksa:
  1. Kabel tidak valid (endpoint tidak ada atau tipe port tidak cocok — digambar merah
     putus-putus).
  2. Siklus koneksi (cycle) lewat topological pass Kahn.
  3. Resource hilang: node `image` atau `audio_loop` tanpa path atau file tidak ditemukan
     di disk, serta `midi_out` / `midi_clock_out` tanpa device.
- **Visualisasi badge**: node bermasalah menampilkan badge merah `!` di sebelah kiri tombol
  `B V L`, border merah `#FF453A`, tooltip pesan error saat di-hover, serta banner merah di
  bagian atas panel inspector kanan.
- **Preview thumbnail per node (`tickPreviews`)**: memakai renderer asli `renderVisual()`
  melalui `renderNodeGraphPreview()` (`render/node_graph_preview.h`) pada resolusi
  `160×90` dengan throttle `120 ms` (`~8.3 fps`) dan mode preview yang merender semua node
  visual (termasuk Output) di luar optimasi skip, lalu diratakan di atas hitam. Jadi
  thumbnail kartu node — bentuk, warna, efek, dan Output — selalu sama dengan output
  komposisi `rona_nodes`. Melewatkan re-render bila graph statis dan belum berubah
  (`!previewsDirty_`), serta otomatis berhenti menggambar dan me-render saat `zoom_ < 0.55`.
  Tombol `V` (View) pada kartu node memperbesar preview di dalam body kartu. Cache gambar
  renderer diberi mutex agar aman dipanggil dari UI thread bersamaan dengan video thread.
- Test hook: `RONA_NODES_STATUS=1` memverifikasi badge pada image node tanpa path, path
  hilang, pembersihan badge saat path valid, dan pembuatan preview thumbnail.

## Node Editor: modul Animation Transform - selesai

Animasi keyframe dimensi dipisahkan dari node SVG menjadi node visual terpisah
`animation_transform` (**Animation Transform**), sehingga node `svg` kembali statis:

- **Core** (`core/node_graph.{h,cpp}`): node `animation_transform` dengan input `in`
  (Texture), output `out` (Texture), dan slider base transform `pos_x`, `pos_y`
  (%), `scale` (%), `rotation` (derajat), serta `opacity` (0..1, default 1). Animasi
  tersimpan di `node.data["animation"]` tanpa format file eksternal memakai
  `NodeAnimation`, `NodeAnimationTrack`, `NodeKeyframe`, dan `NodeAnimationValues`.
  Properti track numerik: `x`, `y` (% frame), `scale` (%), `rotation` (derajat),
  `opacity` (%). Durasi (detik), loop, easing per segmen: linear, ease, ease-in,
  ease-out, ease-in-out, hold. Tidak ada lagi track warna `fill`/`stroke` atau target
  elemen SVG.
- **Renderer** (`render/node_graph_source.cpp`): node `animation_transform` membaca
  animasi dan mengevaluasinya pada waktu global komposisi (loop memutar ulang per
  durasi; non-loop menahan nilai akhir). Slider param menjadi pose dasar; begitu suatu
  properti punya track keyframe, nilai track menggantikan slider properti itu
  (semantik absolut, bukan offset), sehingga nilai di slider dan keyframe sama dengan
  hasil render. Transform dan opacity diterapkan di sekitar tengah frame melalui
  `QPainter`, lalu texture input digambar. Node `svg` hanya merender dokumen/berkas
  SVG statis (dengan param opacity) tanpa patch warna atau animasi. Preview Node
  Editor dan output memakai pipeline `renderVisual` yang sama.
- **UI** (`ui/node_editor_window.cpp`): panel node `animation_transform` punya tombol
  **Edit Animation...** yang membuka dialog non-modal berisi:
  - transport Play/Pause (otomatis mulai memutar saat dialog dibuka), readout waktu,
    durasi, Loop, Clear;
  - slider transform (`Position X`, `Position Y`, `Scale`, `Rotation`, `Opacity`)
    langsung di dalam dialog yang menampilkan nilai efektif pada playhead. Tanpa track,
    slider mengubah param dasar node. Jika properti sudah punya track, menggeser slider
    melakukan auto-key: membuat/memperbarui keyframe di playhead (playback dihentikan),
    sehingga object langsung teranimasi tanpa langkah tambahan. Tombol Add key /
    double-click lane memakai nilai efektif saat ini sebagai nilai awal key;
  - timeline 5 lane (`x`, `y`, `scale`, `rotation`, `opacity`) dengan ruler, playhead
    scrub, diamond keyframe yang bisa di-drag, double-click lane untuk menambah key,
    klik kanan / Delete untuk menghapus;
  - editor nilai key numerik, easing untuk segmen keluar, tombol Add/Delete;
  - preview real-time `240x135` dari `renderNodeGraphPreview` (renderer asli).
- Panel node `svg` hanya menyediakan **Edit SVG...** (SVG-Edit eksternal) dan
  **Import SVG...**; tidak ada tombol Animate SVG.
- Perubahan dialog ditulis ke graph live lewat `NodeCanvas::notify()` sehingga undo/redo,
  preview monitor, dan output ikut update.
- Hook uji: `RONA_NODES_ANIM=1` membuka dialog animasi untuk node `animation_transform`
  pertama saat Node Editor dibuka.
- Test: **2940 assertion / 79 test case** (termasuk evaluasi keyframe, loop, hold, easing,
  round-trip JSON, deteksi track, status static/non-static, dan default slider base
  transform di `tests/core_model_test.cpp`).

## Node Editor: mask pada Blend node - selesai

Node `blend` punya input texture ketiga `mask` dan mask prosedural bawaan:

- **Core** (`core/node_graph.cpp`): port `mask` (Texture) dan param `mask_scope`
  (`output` default / `blend`), `mask_shape` (`none`, `circle`, `rect`, `linear`),
  `mask_x`/`mask_y` (% offset dari tengah), `mask_size` (0..200%), `mask_feather`
  (0..100%), `mask_angle` (derajat untuk linear), `mask_invert`, `mask_channel`
  (`auto` default / `luma` / `alpha`), serta `mask_fit` (`stretch` / `cover` /
  `contain`) untuk texture mask.
- **Renderer** (`render/node_graph_source.cpp`):
  - `mask_scope=output` (default): mask memotong **hasil akhir** gabungan `a + b`;
    area luar mask transparan. `mask_scope=blend`: mask hanya membatasi kontribusi
    `b` di atas `a`.
  - Bentuk `circle`/`rect` dihitung per piksel dengan feather smoothstep. `linear`
    adalah gradient/wipe satu arah mengikuti `Mask Angle` (0° = sisi kanan terlihat,
    membesar ke kiri), dengan X/Y sebagai pusat transisi, Size sebagai skala pita,
    Feather sebagai kelembutan; Invert membalik arah.
  - Texture mask `mask_channel=auto` memakai alpha jika gambar punya transparansi
    nyata (shape/PNG alpha), dan luminance murni jika gambar opaque. `luma` dan
    `alpha` bisa dipilih manual.
  - Jika bentuk prosedural dan input mask aktif bersamaan, keduanya dikalikan lalu
    `mask_invert` diterapkan pada hasil akhir. Tanpa bentuk dan tanpa input mask,
    perilaku blend sama seperti sebelumnya.
  - `mask_fit` mengatur pemetaan texture mask ke frame (`stretch` default, `cover`,
    `contain`; area letterbox contain dianggap mask 0).
- **Panel node**: semua param mask otomatis muncul sebagai kontrol di panel Blend
  dengan label `Mask Scope`, `Mask Shape`, `Mask Channel`, `Mask Fit`, dll.
- Test: **2956 assertion / 80 test case** (termasuk cek port `mask`, default param
  mask, migrasi channel legacy, dan seluruh suite sebelumnya lulus).

## Node Editor: polish kabel - selesai

Polish kabel dan port (backlog P0-6):

- **Warna per tipe port**: Texture (`#80FFD2` mint), Audio (`#FF9F0A` oranye), MIDI
  (`#B18CFF` ungu), Float (`#B8B8C0` abu-abu putus-putus), serta merah putus-putus
  (`#FF453A`) untuk kabel yang tidak valid.
- **Toggle Bezier vs Orthogonal (`Ortho`)**: tombol checkable **Ortho** di toolbar
  mengganti geometri seluruh kabel dan drag preview antara kurva Bezier mulus dan jalur
  orthogonal 90° (`buildWirePath`, lengkap dengan detour 5-segmen saat target berada di
  sebelah kiri source). Hit-testing (`cableAt`) mengikuti path aktif.
- **Highlight jalur saat hover & label port saat hover saja**: mengarahkan mouse ke sebuah
  node menyalakan glow pada seluruh kabel yang keluar/masuk node tersebut; mengarahkan
  mouse ke sebuah kabel menyalakan soket dan label port di kedua ujungnya. Label port hanya
  ditampilkan saat di-hover (bukan terus-menerus pada semua node yang dipilih) agar kartu
  tetap bersih.
- Test hook: `RONA_NODES_CABLES=1` membangun graph 50 node + 48 kabel dan mengukur waktu
  render per frame pada mode Orthogonal dan Bezier (`< 16.6 ms` / 60 fps).

## Node Editor: group/comment frame + collapse node body - selesai

Group Frame dan collapse body kartu node (backlog P0-7):

- **Group Frame (`type = "frame"`)**: node frame berlatar semi-transparan dengan parameter
  `title`, `color`, dan `comment`, dapat dibuat lewat tombol **Group** di toolbar (otomatis
  membungkus bounding box node yang sedang dipilih dengan margin rapi), menu klik kanan
  **Group in frame** / **Add Group Frame**, atau Search Palette.
- **Ikut menggeser isi**: frame digambar pada pass paling belakang (di bawah kabel dan
  operator), dapat di-resize dari sudut kanan bawah, dan saat di-drag atau di-nudge dengan
  tombol panah otomatis membawa semua node yang titik tengahnya berada di dalam area frame.
- **Collapse node body**: setiap kartu operator memiliki tombol chevron (`▾`/`▸`) di sisi
  kiri header (dan opsi klik kanan **Collapse body**) yang menyimpan `data["collapsed"]`.
  Saat terlipat, tinggi kartu menyusut menjadi strip header `34 px`, soket port merapat ke
  tengah tepi kiri/kanan sehingga kabel tetap terhubung, dan seluruh parameter di inspector
  tetap utuh.
- Test hook: `RONA_NODES_FRAME_GROUP=1` membungkus 2 node ke dalam Group Frame, me-nudge
  frame untuk memverifikasi kedua node ikut bergeser, serta melipat body node dan
  memverifikasi parameter tetap tersimpan.

## Node Editor: port parameter modulasi Float in-graph - selesai

Port parameter Float in-graph (backlog P1-9):

- **Auto-ekspos port `Float` pada node visual (`visualNode`)**: setiap `NodeParamSpec::Type::Float`
  pada operator visual (`gradient.angle`, `shape.size`, `transform.pos_x/pos_y/scale/rotation`,
  `blend.opacity`, `checker.cells/offset/speed`, `pattern.*`, `strobe.*`, `hypercube.*`,
  `text.*`, `particle_morph.*`) otomatis terdaftar sebagai input port bertipe
  `NodePortType::Float`, sehingga output `LFO` atau `Envelope` dapat langsung disambungkan
  ke parameter visual dan tervalidasi oleh `compileNodeGraph()`.
- **Evaluasi modulasi di renderer & preview thumbnail**: `renderVisual()` di
  `src/nodes/runtime/node_graph_source.cpp` serta `tickPreviews()` di `src/nodes/editor/node_editor_window.cpp`
  mengevaluasi sinyal `lfo` (sine/saw/square) dan `envelope` (attack/decay/sustain sinkron
  beat) lalu memetakan sinyal ke rentang `[minimum, maximum]` parameter (`base + signal * span * 0.5`).
  `nodeGraphIsStatic()` menandai graph yang berisi `lfo`/`envelope` sebagai dinamis agar
  cache statis tidak menahan animasi.
- **Visibilitas port pintar (`visibleInputs`)**: agar kartu node dengan banyak parameter
  (seperti `hypercube` atau `particle_morph`) tidak membengkak di kanvas, port parameter
  `Float` yang belum terhubung hanya ditampilkan saat user menyeret kabel `Float`, saat
  me-hover node kompak (`<= 8` input), atau saat opsi klik kanan **Show parameter ports**
  diaktifkan pada node tersebut. Port yang sudah terhubung kabel selalu tampil.
- Test hook: `RONA_NODES_PARAM_PORTS=1` menyambungkan `LFO` ke `Shape.size` dan
  `Transform.rotation`, lalu memverifikasi kompilasi graph, status non-static, dan
  render preview thumbnail.

## Node Editor: Multi-Mode MIDI Sequencer - selesai

Modul tunggal **Multi-Mode MIDI Sequencer** (`type = "sequencer"`, kategori `MIDI`,
`src/nodes/modules/midi/midi_sequencer.h` & `src/nodes/modules/midi/midi_sequencer.cpp`):

- **Struktur Data Inti & Evaluasi Zero-Allocation**:
  - `ClockContext` (`bpm`, `ppq = 960`, `current_tick`, `step_index`, `bar_phase`,
    `is_playing`, `swing_amount`), `StepSignal` (`active`, `trigger`, `ratchet_count`,
    `pitch_normalized`, `midi_note`, `velocity`, `gate_ticks`, `micro_offset_ticks`,
    `mod_value`), `ScheduledMidiEvent` (`execute_tick`, `type`, `channel`, `data1`, `data2`,
    `voice_id`), dan `ModulationPacket` (`param_hash`, `value`, `midi_cc`, `midi_channel`).
  - `MidiSequencerEngine::evaluateTickRange()` memakai tabel *fixed-capacity* tanpa alokasi
    heap dinamis di dalam loop audio/tick, lengkap dengan pelacakan `voice_id`, antrean
    `NoteOff` otomatis saat gate selesai / retrigger / stop transport (`flushActiveNotes`),
    serta *CC throttling* (`cc_throttle_ticks`).
- **4 Mode Real-Time dalam 1 Node (`Drum`, `Bassline`, `Melody`, `Experimental`)**:
  - **2D Spatial Density & Fill Map (`pad_x`, `pad_y`)**, *bounded randomization*
    (`pitch_min..max`, `vel_min..max`, `gate_min..max`, `micro_timing`), probabilitas
    trigger, ratchet (`1..8`), dan *cycle/rotation*.
  - **Scale & Harmonic Quantizer (`quantizePitchToScale`)**: mendukung tangga nada Barat
    (`minor`, `major`, `dorian`, `phrygian`, `pentatonic`, `blues`, `chromatic`), tangga nada
    nusantara **`pelog`** dan **`slendro`**, serta mask 12-bit **`custom`**.
  - **Lock / Freeze per Jalur (`lock_rhythm`, `lock_pitch`, `lock_mod`)**: menjaga jalur
    yang dikunci tetap utuh saat berganti mode atau mengganti *seed*.
- **UI Node Editor & Koneksi Multi-Port**:
  - Menyediakan port input `pad_x`, `pad_y`, `rate_mod`, `pitch_mod` (`Float`) serta port
    output `midi` (`Midi` → `Synth` / `MIDI Out`), `mod` (`Float` → parameter visual/audio),
    dan `audio` (`Audio` → preview voice).
  - Kartu node merender visualisasi bar step live + indikator ratchet + badge mode/scale/lock;
    panel inspector menampilkan *segmented mode selector* 4 tombol, *lock bar*, dan menyaring
    visibilitas parameter sesuai mode aktif.
- **Instrumen Pendamping (`Poly / Acid Synth` & `Drum Machine`)** (`src/nodes/modules/audio/shared/instrument_dsp.h`
  & `src/nodes/modules/audio/shared/instrument_dsp.cpp`):
  - **`Poly / Acid Synth` (`type = "synth"`)**: 8-voice polyphonic / mono-glide synthesizer
    dengan osilator `saw`, `square`, `sine`, `triangle`, `super_saw`, dan `fm_bell`,
    sub-oscillator `-1 oktaf`, detune unison, filter resonan Chamberlin SVF 2-pole (`cutoff`,
    `resonance`, `env_mod`, merespons `CC 74` dari sequencer dan *accent velocity* `> 0.82`),
    amplop ADSR, glide/portamento, soft-clip analog drive, serta output `out` (`Audio`) dan
    `env` (`Float` envelope follower).
  - **`Drum Machine` (`type = "drum_synth"`)**: 8-pad synthesizer perkusi (`BD` Kick, `SD`
    Snare, `CH` Closed Hat yang otomatis men-choke `OH` Open Hat, `CP` multi-burst Clap, `TM`
    Tom, `RM` Rimshot, `CY` Cymbal/Ride) dengan 4 karakter kit (`analog_808`, `punch_909`,
    `industrial`, `gamelan_perc`), serta output `out` (`Audio`) dan `env` (`Float` envelope
    follower).
  - Trigger MIDI dikirim secara *sample-accurate* (`SampleMidiEvent::sample_offset`) di dalam
    blok audio 48 kHz sehingga sub-ketukan *ratchet* cepat (`1..8`) terartikulasi tajam.
- Test hook: `RONA_NODES_SEQUENCER=1`.

## Preview interaktif (Browser) — selesai

- `PreviewDisplay` meneruskan mouse press/release/move, wheel, keyboard, dan focus ke sumber
  OBS lewat `obs_source_send_mouse_*` / `obs_source_send_key_click` / `obs_source_send_focus`.
- Sumber interaktif dipilih otomatis dari clip yang sedang di-preview; referensinya diambil
  lewat `render::acquireSource` (registry context komposisi), dan source harus punya flag
  `OBS_SOURCE_INTERACTION`.
- Koordinat dipetakan dengan memperhitungkan letterbox `SCALE_INNER`, sehingga klik jatuh
  tepat di area video.
- Klik pada preview memberi fokus Qt, lalu mengirim fokus ke OBS; mengetik langsung masuk ke
  halaman.
- Popup **Open interactive window** (1280×720) memakai widget yang sama untuk interaksi
  besar tanpa mengubah layout.
- Verifikasi: halaman uji berubah menjadi **CLICKED 1** dan input berisi **Rona VJ** setelah
  klik dan ketik pada preview.

Bukti: `docs/phase-1-interact.png`.

## Clip Inspector: urutan ala Resolume untuk media/video — selesai

Audit: `core::Clip` sudah menyimpan `play_mode`, `speed`, `sync_*`, `transform`, `effects`,
`autopilot`, dan `trigger`; renderer baru memakai `play_mode` (looping) dan parameter sumber.
Inspector lama menaruh Source → Playback → Info, sehingga nama, info teknis, transport, dan
autopilot tersebar.

Urutan panel sekarang mengikuti panel Clip Resolume (atas → bawah):

1. **Autopilot** — Off / Next / Previous / Random / First / Last.
2. **Transport** — Play mode (Loop / Play once & hold / Play once & clear), Speed
   (0,1–4,0x, live ke `speed_percent`), Trigger (Normal/Toggle), Beat snap per clip
   (Composition / 1 Beat / 1 Bar / 2 Bars / 4 Bars), dan Ignore column trigger.
3. **Transition** — Duration per clip; nilai minimum menampilkan **Layer default**.
4. **Video** — Opacity (slider live) berada **di luar** drawer Video sehingga tetap terlihat
   saat seksi ditutup; di dalam drawer: Width/Height (Auto = fit; satu axis mengikuti
   rasio sumber, dua axis = stretch), Blend Mode (Layer Determined + 9 mode), lalu
   parameter sumber (patch file, File, Restart, Hardware decode, Close when inactive).

Header identitas (nama/thumbnail/info) dan seksi Trigger terpisah sudah dihapus; kontrol
trigger dipindah ke dalam Transport sesuai permintaan.

State baru pada `core::Clip` dan `.syntetika`:
- `beat_snap` (0 = ikut komposisi, 1 = 1 beat, 2 = 1 bar, 3 = 2 bars, 4 = 4 bars).
  Dipakai `trigger()` untuk menentukan boundary antrean clip.
- `ignore_column` — clip dilewati saat column trigger, baik langsung maupun antrean.
- `opacity`, `width`, `height`, `blend` — video per clip. Renderer mengalikan opacity ke
  filter warna, memakai `obs_sceneitem_set_bounds` untuk ukuran, dan
  `obs_sceneitem_set_blending_mode` untuk blend.
- `transition_secs`, `transition_blend` — transisi per clip; durasi dipakai saat clip
  berganti, blend disimpan untuk binding berikutnya.

Test round-trip `.syntetika` diperluas: seluruh field di atas kembali utuh
(75 assertion / 11 test).

Catatan dukungan engine (belum ditampilkan karena belum ada binding-nya):
Audio per clip (sumber masih di-mute untuk v1), Effects stack/masks, in/out & cue points,
direction, BPM sync media, transition blend, dan transform kanal. Format proyek tetap
**`.syntetika`**.

Bukti: `docs/phase-1-clip-media.png`, `docs/phase-1-clip-transport.png`,
`docs/phase-1-clip-video.png`.

## Clip foundation: schema, ids, cache, resource — selesai

Audit clip sebagai fondasi sumber:

- **Satu skema sumber.** Sumber lama `{type:"video"|"image"|"camera", path}` dimigrasi saat
  load ke `{type:"obs", id, settings}` (ffmpeg/image/dshow). Clip baru dari **Add Videos**
  langsung memakai skema OBS. Renderer dan Clip panel tidak lagi bergantung pada format lama.
- **Packaging media ikut schema baru.** `collectMediaPaths` / `rewriteSourcePaths` sekarang
  membaca `settings.local_file` dan `settings.file`, bukan hanya `source.path`. Sebelumnya
  clip OBS tidak akan ikut tersimpan ke `.syntetika`.
- **ID clip diperbaiki saat load.** ID 0 atau duplikat diberi ID baru; `next_id` dinaikkan
  melewati ID tertinggi. Cache sumber renderer memakai ID, jadi ini mencegah dua clip
  berbagi sumber yang sama.
- **Cache sumber di-reset saat project diganti.** `MixState::resetGeneration` dinaikkan pada
  Open/New; renderer menjatuhkan semua sumber, filter, dan item sehingga tidak ada tabrakan
  ID antar-project (dulu clip baru bisa memakai sumber project lama).
- **Preview tidak lagi menumpuk sumber.** Konteks preview sekarang ikut menjalankan eviction
  (30 detik idle), sama seperti output. Sebelumnya setiap clip yang pernah di-preview
  tertahan di memori.
- **Waktu renderer diperbaiki.** `ctx->time` sebelumnya selalu 0; sekarang diisi dari
  `MixView`/`PreviewView`. Thumbnail di-throttle 5 detik dan cache `captured` dibersihkan
  saat reset.
- **Update GPU hanya saat berubah.** Ukuran dan blend clip di-cache di `LayerSlot`
  (`clipW/clipH/lastBlend`) dan hanya dipanggil ke OBS jika nilainya berubah; opacity sudah
  memakai cache `lastOpacity`.

Test: **91 assertion / 12 test case** lulus, termasuk migrasi sumber, ID unik, dan
round-trip `.syntetika` dengan media.

## Modulasi slider 9 mode — fondasi selesai

`core::ModConfig` menyimpan base/range, depth, polaritas, dan parameter semua mode.
`core::evaluateModulation()` deterministik dan selalu clamp ke `[min,max]`.

| Mode | Perilaku |
|---|---|
| Basic | base manual, tanpa modulasi |
| Timeline | fase jam global komposisi berulang tiap `timelineSeconds`, window start/end, ping-pong; menyapu penuh rentang modulasi |
| BPM Sync | fase beat / `beats` + phase, shape sine/saw/triangle/square/random; menyapu penuh rentang modulasi |
| Envelope | AR/ADSR (attack, decay, sustain, release), elapsed sejak clip start |
| External FFT | band low/mid/high dari input eksternal (adapter; 0 sampai capture ada) |
| Composition FFT | band dari master komposisi (adapter) |
| Clip FFT | band dari audio clip (adapter) |
| Dashboard | 8 macro global di `Composition::dashboard` |
| MIDI/OSC/DMX | config channel/CC/address/DMX; nilai 0 sampai listener ada |

- **Context adapter**: `ModContext` membawa time, beat, clip progress, envelope elapsed,
  tiga set FFT, dashboard, dan external control. Semua sumber yang belum tersedia tetap 0,
  jadi evaluasi tidak acak dan mudah disambungkan nanti.
- **Renderer**: opacity clip dihitung per frame lewat engine; trigger time disimpan di
  `LayerSlot` untuk envelope; progress media memakai posisi/durasi OBS.
- **UI**: `ModSlider` adalah satu baris padat:
  - kiri: tombol `>`/`v` (menyala cyan saat mode aktif),
  - tengah: bar gelap dengan nama parameter, fill base, **garis live + needle effective**
    real-time dan **handle range modulasi** yang bisa digeser (modMin/modMax),
  - kanan: readout nilai + satuan (double-click untuk ketik angka) dan tombol reset `R`;
    double-click pada bar juga mereset ke default.
  Laci modulasi (indent) berisi tombol mode ringkas (`Map v`) dengan menu terkelompok
  (Time / FFT / Global / External) + tombol polaritas, lalu kontrol kontekstual:
  **depth bipolar (AmountBar)**, start/end/ping-pong, tombol cepat cycle 1/4–4 dan phase
  0/1/4/1/2/3/4, kurva mini envelope + A/D/S/R + preset length, band/gain/smoothing +
  meter 3-band, dial dashboard, atau channel/CC/address.
- **Mode switching**: base dan min/max tidak pernah ditimpa; pindah ke Basic mematikan
  needle dan effective kembali ke base; pindah antar-mode hanya membangun ulang body
  (callback lama dilepas bersama widget, tanpa listener global).
- **Persistence**: state laci (`drawer_open`), modMin/modMax, dan seluruh setelan mode
  tersimpan di `Clip::modulation` → `.syntetika`.
- **Persistence**: `Clip::modulation` (map path parameter → `ModConfig`) dan
  `Composition::dashboard` diserialisasi ke `.syntetika`. Round-trip diuji
  (**105 assertion / 14 test case**).

Belum aktif: capture FFT nyata, listener MIDI/OSC/DMX, dan panel Dashboard untuk mengubah
8 dial. Format proyek tetap **`.syntetika`**.

## Clip Inspector: pemisahan Slider vs Non-Slider — selesai

Urutan blok aktif sekarang: **Transport → Autopilot → Video → Opacity**. Header &
Trigger serta Audio dinonaktifkan sementara; Transform tetap disembunyikan.

**Slider (ModSlider + laci modulasi):**
- Opacity (di luar drawer Video, setelah Video).
- Audio: Volume/Pan ada di state tetapi seksinya dinonaktifkan sementara.
- Speed hanya saat Transport Clock = Timeline.
- Transform (Position/Scale/Rotation/Anchor) **disembunyikan dulu**; state-nya sudah
  tersimpan dan UI-nya tinggal diaktifkan kembali saat masuk ke tahap transform.

**Non-slider:**
- Header: nama inline, metadata read-only (source/resolusi/durasi), Target, Trigger style,
  Beat snap, Ignore column.
- Video: Resize (Fill/Fit/Stretch/Original), Flip H/V, channel R/G/B/A, Width/Height,
  Blend, serta parameter sumber (patch file, dsb).
- Transport: Clock (Timeline/BPM/Manual), Play mode (Loop/Ping-Pong/Once Hold/Once Clear),
  Direction, Beat loop, dan Transition duration.

State baru yang tersimpan di `.syntetika`: seluruh field transform (pos/scale/rotation/
anchor/flip/resize/channels), audio volume/pan, clip target, transport mode, direction,
beat loop, plus konfigurasi modulasi per slider. Round-trip diuji
(**116 assertion / 14 test case**).

Catatan: binding renderer untuk transform/audio/beat-loop belum ada; pada tahap ini
kontrol menyimpan dan memuat state sesuai batas tugas (tanpa mengubah modul di luar
Clip Inspector/state/serialisasi).

## Transport trim & playhead — selesai

- **State Clip** baru: `in_point`, `out_point` (detik, −1 = awal/akhir media), `cue_points`,
  `playhead`, dan `beats` (cycle BPM). Semua tersimpan di `.syntetika`.
- **UI**: `TrimBar` di atas seksi Transport — track gelap, region trim, handle **In (cyan)**
  dan **Out (magenta)** yang bisa digeser, playhead real-time, dan marker cue
  (double-click menambah/menghapus, klik marker untuk lompat). Di bawahnya ada field
  numerik **In/Out** (presisi 0,01 s), tombol **Reset**, tombol **Cue**, dan readout
  playhead `pos / durasi`. Drag handle memperbarui tampilan secara langsung; tick
  inspector tidak menimpa posisi selama drag.
- **Renderer/transport**: trim di-clamp ke durasi media. libobs `ffmpeg_source` melakukan
  seek ke **keyframe sebelumnya**. UI melakukan **snap In ke posisi keyframe aktual**
  setelah seek (nilai In di field/trim bar berubah ke posisi yang benar-benar diputar),
  lalu playback berjalan mulus. Seek hanya dilakukan sekali per batas.
  Loop/ping-pong/BPM/manual memakai playhead sendiri di UI thread (media dipause + seek)
  karena libobs tidak punya reverse/trim API. Preview memakai instance sumber output bila
  clip juga aktif agar trim/scrub tetap sinkron.

Test: **122 assertion / 14 test case** lulus.

## Proxy trim presisi (keyframe-dense) — selesai

`ffmpeg_source` hanya bisa seek ke keyframe, jadi In tidak presisi. Sekarang tiap media
clip membuat **proxy H.264 dengan keyframe tiap 250 ms**:

- `src/media/proxy.*` menjalankan `ffmpeg.exe` (di samping `rona.exe`) secara background:
  `-an -c:v libx264 -preset ultrafast -crf 20 -force_key_frames expr:gte(t,n_forced*0.25)`.
- Cache: `%LOCALAPPDATA%\Rona\Cache\Proxies\<hash>.mp4` (hash path + mtime + size).
- `render::setProxy(clipId, path)` menyimpan path dan mengganti `local_file` sumber yang
  hidup; clip yang dibuat setelahnya langsung memakai proxy.
- UI menampilkan status “Building proxy…” / “Proxy ready”, lalu In di-snap ke keyframe
  proxy (~0.25 s) sehingga jauh lebih presisi.
- `scripts/fetch-ffmpeg.ps1` mengunduh `ffmpeg.exe` ke `vendor/ffmpeg` sekali; CMake
  menyalinnya ke folder build. Tanpa ffmpeg, aplikasi tetap berjalan dengan sumber asli.

Catatan: proxy video-only (audio tetap di-mute), dan pembuatan proxy untuk file panjang
memakan waktu/disk pada pemakaian pertama.

## Grid column trigger + viewport (Layer × Column) — selesai

**Column trigger**
- Klik header kolom memicu seluruh layer pada kolom itu secara serentak.
- Dengan quantise aktif, clip terisi dan **slot kosong** (clear) dijadwalkan pada boundary
  yang sama; header berubah amber saat queued, cyan saat aktif.
- Trigger kolom tidak menyentuh Preview Monitor.
- Klik manual pada clip/layer membatalkan antrean kolom (last click wins), dan
  `activeColumn`/`queuedColumn` dibersihkan.

**Viewport**
- Header kolom berada di luar scroll vertikal (sticky), discroll horizontal bersama body.
- Baris layer tinggi tetap 96 px; tidak ada stretching.
- Underflow: baris menumpuk dari atas, sisa ruang menjadi area `empty track space`.
- Overflow: hanya daftar layer yang discroll; header tetap terlihat.
- Indikator tepi atas/bawah menampilkan jumlah layer aktif yang berada di luar viewport.
- `RONA_LAYERS=16 rona.exe` membuat komposisi 16 layer untuk menguji overflow.

Bukti: `docs/phase-1-grid-overflow.png`, `docs/phase-1-grid-underflow.png`.

## Layout L3 (monitor kanan) — selesai

- **Preview transport**: Play/Pause, Cue (restart), scrub + waktu `x.xs / y.ys`, tombol
  **Live** (preview mengikuti clip yang di-trigger). Perintah dikirim lewat antrean
  `PreviewCommand`; renderer melaporkan waktu/durasi/state tiap frame.
- **Output**: label resolusi dinamis dari komposisi.
- **Master**: fader + persentase.
- **Crossfader A/B**: slider aktif, gain dihitung per layer di snapshot dan diterapkan ke
  opacity renderer; double-click mengembalikan ke tengah.
- **Layer strip**: pilihan sisi crossfader (`-`, `A`, `B`).

Bukti: `docs/phase-1-monitors.png`.

## Layout L2 (grid) — selesai

- Sel klip `ClipCell` 132×96 dengan dua target terpisah: **thumbnail = Play**,
  **title bar = Preview** (label `PREVIEW` di kanan).
- Thumbnail diambil dari renderer: scene satu-item 160×90 yang di-fit, di-readback, lalu
  dikirim ke UI lewat antrean `ThumbEvent` (maks. tiap 2 detik per klip).
- Badge kind: GEN/IMG/VID/CAM/SYP/RTR dengan warna acuan.
- Dot playing (cyan), badge `Q` (amber), border status: aktif cyan, queued amber,
  preview magenta putus-putus, selected putih, error merah.
- Slot kosong: recessed dengan `+`.
- Preview monitor memakai scene sendiri dengan `SCALE_INNER`, jadi letterbox benar.

Bukti: `docs/phase-1-grid.png`.

## Layout L1 (dockable) — selesai

- Shell `QMainWindow` dengan dock: **Monitors** (kanan, 360 px) dan **Panels**
  (bawah, 318 px: Properties | Browser dengan splitter 480 px).
- Dock bisa dipindah, ditab, di-float; ukuran diatur dengan drag.
- Default persis: jendela 1600×1000, monitor 360, bawah 318, browser 480.
- `View → Reset layout` mengembalikan default; layout disimpan di
  `%APPDATA%\Rona\layout.ini` dan dipulihkan saat start.
- Toolbar sesuai acuan: brand **Rona** (Zen Dots), alpha, nama komposisi, toggle
  AUDIO/MIDI/MAP/LINK/CLOCK (placeholder), BPM −/+, TAP, 4 beat dot, quantise, layer,
  Add Videos, New/Open/Save/Save As, Output/Fullscreen/Mapping/Settings (placeholder).
- Monitor kanan: PREVIEW + transport (placeholder), OUTPUT + resolusi, MASTER + %,
  CROSSFADER (placeholder).
- Status bar: pesan, hint shortcut, fps dari `obs_get_average_frame_time_ns()`.
- Grid: tombol CLEAR ALL (Esc×2), header kolom, strip layer 220 px, sel 132×96,
  indikator aktif/queued/preview/error.
- Font: Inter (tabular `tnum`) + Zen Dots, dimuat dari `resources/fonts`; fallback Segoe UI.
- Tema: token warna acuan (bg #0E0E10, panel #1A1A1C, cyan #4FE6DA, amber #FF9F0A).

Bukti: `docs/phase-1-layout.png`.

## Compositor layer (pilar 3) — selesai

- Tiap layer adalah `obs_sceneitem` di satu `obs_scene` private; item diurutkan sesuai
  urutan layer (bawah → atas).
- **Fit**: `OBS_BOUNDS_SCALE_INNER` + alignment center → video letterbox, bukan crop.
- **Opacity**: filter `color_filter_v2` per sumber, nilai opacity diperbarui hanya saat
  berubah.
- **Blend**: Normal/Add/Screen/Multiply/Lighten/Darken/Subtract dipetakan ke mode OBS.
- **Crossfade**: saat clip berganti, item lama dipertahankan sebagai "outgoing", opacity
  item lama 1→0 dan item baru 0→1 selama `layer.transition_secs`.
- **Bypass/Solo**: layer yang tidak lolos di-fade keluar dan item-nya dilepas.
- Sumber yang tidak dipakai >30 detik dilepas beserta filternya.

Bukti: `docs/phase-1-scene.png` (video letterbox di output).

## Preview vs Play (pilar 4) — selesai

- Monitor **Preview** kedua memakai instance `rona_composition` terpisah dengan setting
  `preview=true`; hanya menggambar clip yang di-cue, tidak pernah menyentuh output.
- Interaksi: **Shift+klik** sel, menu klik-kanan **Preview clip**, atau tombol **P**
  (clip terakhir yang diklik). **Esc** mengosongkan preview.
- Grid membedakan: aktif (cyan), queued (kuning), preview (magenta putus-putus),
  error (merah).
- Menambah video lewat **Add Videos** langsung mem-preview clip tersebut (tanpa
  mengubah apa pun selain preview).
- Preview memakai decoder sendiri, jadi bisa restart/berhenti independen dari output.

Bukti: `docs/phase-1-preview.png`.

## Project `.syntetika` (pilar 5) — selesai

- Container ZIP: `.package/manifest.json`, `visuals/composition.json`, dan salinan media
  di `visuals/media/` (format v2, sama seperti app lama).
- **File → Open / Save / Save As** (`Ctrl+O`, `Ctrl+S`, `Ctrl+Shift+S`).
- Saat save: media yang direferensikan disalin ke dalam project; path di JSON diubah ke
  nama file di `visuals/media/`.
- Saat open: media diekstrak ke `%LOCALAPPDATA%\Rona\Cache\Projects\<nama-project>` dan
  path clip ditulis ulang ke lokasi cache.
- Semua parameter clip (play mode, trigger, autopilot, speed, sync, transform, effects)
  ikut tersimpan. State runtime (aktif/preview/antre) tidak disimpan.
- Test round-trip dengan media: **67 assertion / 11 test case** lulus.

## Load source per kotak clip — selesai

- **Klik kanan sel kosong → Add source** menampilkan tipe yang sama dengan tab Sources;
  file dialog menaruh clip langsung di sel itu, bukan di kolom kosong pertama layer aktif.
- **Drag dari tab Sources** ke sel kosong: item daftar membawa MIME
  `application/x-rona-source` berisi id OBS; sel kosong menerimanya dan memanggil
  `addCuratedSourceAt`. Media/gambar tidak ada di daftar itu, jadi file tetap masuk lewat
  drag dari Explorer atau tab Files. Sel yang sudah terisi menolak drop source agar tidak
  menimpa clip.
- **Drag & drop** file dari Explorer ke sel mana pun: video
  (`mov/mp4/m4v/mkv/webm/avi/mxf`) menjadi `ffmpeg_source`, gambar
  (`png/jpg/jpeg/gif/webp/bmp`) menjadi `image_source`. File tambahan mengisi sel kosong
  berikutnya, tidak menimpa clip lain.
- Sel diberi border cyan putus-putus saat file diseret di atasnya; clip yang dijatuhkan
  langsung ditrigger dan video tetap membangun proxy seperti **Add Videos**.
- Implementasi: `MainWindow::placeClipAt`, `addCuratedSourceAt`, `addFilesAt`, dan
  `ClipCell::filesDropped`.

## Audit tab Clip — perbaikan

Semua kontrol yang tampil di tab Clip sekarang benar-benar dipakai oleh renderer.

- **Transport (Loop / Once Hold / Once Clear / Ping-Pong)** — state machine diperbaiki:
  Loop memakai native looping OBS dan seek sekali di batas Out; Once Hold pause tepat di
  Out tanpa seek berulang; Once Clear mengosongkan layer sekali; Ping-Pong berbalik arah
  tanpa lompatan acak. State di-reset saat generasi trigger, play mode, arah, atau clock
  berubah.
- **Speed** — sebelumnya tidak berpengaruh karena slider mengirim nilai di luar rentang
  OBS (maksimum 200%). Sekarang memakai `speed_percent` 10–200%, playhead dikembalikan
  setelah OBS me-restart decoder, dan kontrol modulasi disembunyikan karena OBS tidak
  bisa mengubah kecepatan tanpa restart.
- **Clock** — Timeline memakai Speed; **BPM** mengikuti tempo RONA: rate audio + video =
  `multiplier × BPM / 120` (multiplier 1 = kecepatan native di 120 BPM, clamp 0.01–2x),
  sehingga perubahan BPM langsung mengubah kecepatan playback audio (pitch-locked via
  stretcher) dan video (source OBS/native di-update otomatis dengan debounce + restore
  playhead). Node graph juga menerima `bpm` terbaru untuk sinkronisasi internal; beat loop
  memakai panjang `beats × divisi` terhadap BPM. Slider/Manual menahan frame dan mengikuti
  playhead trim bar. Trade-off manual/reverse/ping-pong: libobs hanya bisa seek ke keyframe,
  jadi gerak halus bergantung pada proxy rapat.
- **Beat loop** — di Timeline sekarang memotong panjang loop sesuai `beats` × divisi
  beat; nilai Cycle ditampilkan saat beat loop aktif.
- **Autopilot** — mengubah action tidak lagi menaikkan generation preview / merestart
  media. Once Hold yang berakhir juga menjalankan autopilot bila diaktifkan.
- **Resize / Flip / Channel** — Fill, Fit, Stretch, Original dipetakan ke bounds OBS;
  Flip H/V memakai tanda scale scene item; tombol R/G/B/A memakai `color_multiply` pada
  color-correction filter. Preview monitor memakai bounds/flip/opacity yang sama.
- **Durasi media** — durasi hasil probe disimpan ke `media_secs`, sehingga clip yang belum
  ditrigger tetap punya trim bar yang benar setelah pertama kali dipreview/diputar.
- **Seek / Cue** — membaca sumber output atau preview (fallback), tidak lagi selalu 0
  untuk clip yang hanya dipreview.
- **In snap** — hanya berjalan setelah In di-set, pause selama probe supaya nilai yang
  dibaca benar-benar hasil seek, lalu resume. Mengubah Out tidak lagi memicu snap/seek.
- **Proxy** — beberapa clip yang memakai file sama berbagi satu build dan semuanya diberi
  proxy; callback basi (file sudah di-patch / project berganti) ditolak lewat token dan
  pencocokan path; registri proxy tidak lagi dihapus oleh reset renderer setelah Open,
  dan In di-snap ulang saat proxy siap.
- **Source update** — output dan preview sekarang sama-sama mengonsumsi update setting
  (sebelumnya saling berebut); update tidak mengembalikan clip ke file asli saat proxy
  aktif, dan patch file membersihkan proxy lama lebih dulu.
- **Status bar** — pesan “Proxy ready”, “In snapped”, “Opened/Saved” tidak lagi langsung
  tertimpa status BPM tiap frame.
- **UI** — kontrol timeline (trim, clock, speed, direction, beat loop, play mode) hanya
  tampil untuk media; Blend hanya menawarkan mode yang didukung libobs; Width/Height
  clip dinamai Box W/H agar tidak tertukar dengan resolusi source browser/color.

Sisa keterbatasan: proxy video-only (alpha hilang), seek preview-only tidak selalu
dihormati libobs, dan kecepatan dibatasi 200% oleh media source OBS.

## Audio — playback dari video/audio file

- Sumber media tidak lagi di-mute. Audio video (dan file audio) diputar lewat **audio
  monitoring libobs** ke device default Windows (WASAPI).
- Monitoring diaktifkan dari **UI thread**, bukan render thread, karena WASAPI butuh COM
  apartment; render thread hanya membuat source.
- Fader **Master** sekarang memengaruhi gain audio semua source yang aktif.
- Picker media, drag & drop, dan dialog patch menerima file audio
  (`mp3/wav/ogg/aac/flac/m4a/opus`); sel menampilkan badge **AUD** dan tab Clip memakai
  seksi **Audio** (kontrol video/opacity disembunyikan).
- Proxy sekarang menyertakan audio (**AAC 192k stereo**) supaya video ber-proxy tetap
  bersuara. Versi cache dinaikkan sehingga proxy lama (video-only) dibangun ulang.
- File audio tidak dibuatkan proxy. Trim/loop/beat sync tetap berlaku; playback manual
  dan BPM menahan audio karena sumber di-pause.
- Diagnostik: set `RONA_OBS_LOG=<path>` untuk menulis warning/error libobs (mis. WASAPI
  atau codec) ke file.
- Belum ada mixer audio per clip/layer, mute/solo audio, atau routing output terpisah;
  source yang aktif diputar bersamaan pada volume master.

## Files tab — file browser & favorites

- Tab **Files** di panel bawah sekarang berisi file browser internal:
  - navigasi **Back / Up / Home**, kolom path yang bisa diketik, dan refresh otomatis
    lewat `QFileSystemModel`;
  - tampilan ikon folder + file media/gambar; urutan folder selalu di atas;
  - filter **Media only** (video/audio/gambar) dan kolom pencarian nama file;
  - drag file langsung ke cell clip (payload `text/uri-list` standar);
  - double-click file media/gambar menambahkannya ke cell kosong berikutnya;
  - double-click folder untuk masuk.
- **Favorites**: tombol bintang menambah/menghapus folder aktif; daftar di kiri bisa
  di-double-click untuk lompat, klik kanan untuk buka/remove. Default: Videos, Pictures,
  Music. Favorites dan folder terakhir disimpan di `QSettings` (`files/favorites`,
  `files/lastPath`), jadi tetap ada setelah restart.
- Folder yang sedang tidak tersedia (mis. drive eksternal) tetap disimpan di favorites.
- Hanya file yang didukung yang ditampilkan saat “Media only” aktif; file lain tetap bisa
  dilihat dengan mematikan filter, tetapi tidak bisa dijatuhkan ke cell.

## P0 transport parity (Resolume) — implemented

- **Transport buttons**: reverse, pause, forward, restart-from-In di Clip panel.
- **Position slider** terpisah dari handle trim; drag = seek (pause saat drag, lanjut setelah
  release), sinkron dengan TrimBar dan label waktu.
- **BPM Sync multiplier**: Freeze, 1/16, 1/8, 1/4, 1/2, 1, 2x; 4x/8x/16x ditampilkan
  disabled karena batas OBS (1–200%). Ada **Resync** dan **Nudge BPM -/+ 0.1**.
- **Play mode**: Loop, Ping-Pong, Random, Once & Hold, Once & Clear.
- **Play mode away**: Restart / Continue / Relative (Continue/Relative mempertahankan posisi
  saat clip ditrigger ulang).
- **Cue list**: combo cue + prev/next + remove, selain marker dan double-click di timeline.
- **Trigger section**: style Normal / Toggle / **Piano** (tekan main, lepas stop), beat snap
  (Composition, None, 1 Beat, 1/4–8 Bars), ignore column trigger. Target dan fader start
  masih memakai layer sendiri (belum ada routing antar-layer).
- **Autopilot**: action, duration On clip end / Beats / Seconds, length, random mode
  Any / Other / Bag, dan loop. Timer beats/detik berjalan dari saat clip start.
- **Context menu clip**: Eject layer, Clear clip, Copy/Paste/Duplicate, Rename, Color tag,
  Reset speed/position, Show in File Explorer; Play mode dan Trigger style diperluas.
- **Model**: field baru `play_mode_away`, `bpm_multiplier`, `autopilot_duration_type`,
  `autopilot_duration`, `autopilot_random`, `autopilot_loop`, `fader_start`, `color`,
  lengkap dengan serialisasi. Test model round-trip: **139 assertion / 15 test case**.

Sisa batas P0: multiplier >2x dan transport loops belum didukung engine OBS; target/fader
start antar-layer belum diimplementasikan.

## Spike audio-video: master playhead + time-stretch pitch lock - implemented

Arsitektur lengkap ada di `docs/audio-video-architecture.md`. Ringkasnya:

- `core::TransportClock` jadi satu-satunya playhead (posisi, rate, pitch, loop/bounce/once,
  trim in/out). Dipakai engine audio dan unit-tested.
- Audio clip di-decode sekali ke cache 48 kHz stereo float (`PCM` memory-mapped) lewat
  `ffmpeg.exe`; decode berjalan di worker thread saat clip pertama kali butuh stretch.
- `media::StretchVoice` membungkus **Bungee** (granular, MPL-2.0 + Eigen + PFFFT): rate dan
  pitch terpisah, pitch terkunci, mendukung rate 0 (freeze) dan negatif (reverse/scrub).
- `render::AudioEngine` mencampur semua voice yang sedang stretch ke satu **custom OBS
  audio source** (`rona_audio_bus`) lewat `obs_source_output_audio`, lalu OBS yang mengurus
  device dan monitoring. Voice dibuat lazy per clip dan dihancurkan di audio thread saat
  clip keluar dari scene (tidak ada state/buffer nyangkut).
- Source video OBS tetap memutar video, tetapi audionya di-mute selama engine memegang clip
  itu, sehingga tidak ada jalur audio ganda.
- Model: `pitch`, `stretch_mode` (auto/off/always), `av_offset_ms` (+/-200 ms), tersimpan di
  project. Auto = stretch hanya kalau rate atau pitch != 1.
- Verifikasi: **178 assertion / 23 test case** (Clock loop/bounce/once/reverse, pitch 440 Hz
  di rate 0.5/1/1.5/2, pitch shift terpisah, reverse, senyap di luar media) plus capture
  runtime nyata (`RONA_AUDIO_DUMP`) yang menunjukkan 440 Hz tetap 440 Hz di rate 0.5.

## Berikutnya

1. `tempo`: beat clock, BPM, tap tempo, konversi beat/detik (dengan test).
2. `playback`: state machine loop/bounce/random/once, beat sync, transisi.
3. `modulation`: evaluasi audio band, hits, tempo shape, phase, restart.
4. `project` v2: container zip (`composition.json`, `layout.json`, `media/`).
5. Port sisa unit test Rust sebagai spesifikasi paritas.

## Virtual mouse untuk source HTML - implemented

Source `browser_source` sekarang punya bagian **Virtual Input** di Clip Inspector:

| Slider | Key modulasi | Arti |
|---|---|---|
| Scroll | `input/scroll` | posisi halaman 0-100% |
| Mouse X / Y | `input/mouse_x`, `input/mouse_y` | posisi pointer 0-100% dari ukuran halaman |
| Scroll | `input/scroll` | posisi halaman 0-100%: 0 = paling atas, 100% = paling bawah (lihat catatan di bawah) |
| Click left / middle / right | `input/click_left`, `input/click_middle`, `input/click_right` | tombol sesaat: ditekan = 1, dilepas = 0 |

Semua slider memakai sistem modulasi yang sama seperti Opacity/Effects, jadi bisa
dianimasikan lewat Timeline, BPM Sync, Envelope, FFT, Dashboard, maupun MIDI/OSC.
Contoh: halaman paralax + Scroll mode **Timeline** = halaman disapu dari atas ke bawah.

Mode **Timeline** dan **BPM Sync** memetakan sinyal langsung ke rentang
`[modMin, modMax]` (dengan depth dan polaritas), bukan ditambahkan ke base lalu di-clamp,
jadi slider tetap bergerak penuh 0-100% meskipun base berada di ujung atas (misalnya
Opacity 100%). Mode **Clip Position** tetap memakai progress clip.

Semua slider mode Timeline memakai jam global komposisi (`time`) dan berulang tiap
`timelineSeconds`, termasuk untuk clip yang hanya dipilih/preview, clip tanpa durasi
(HTML, image, text, generator), serta slider efek di level layer/composition. Panjang
jendela diatur per slider di drawer Timeline: **Length** (default 4 detik, 0,1-120 s,
disimpan sebagai `timeline_seconds`). Slider di panel juga ikut menampilkan nilai efektif,
bukan hanya nilai dasar.

Config modulasi dari project lama yang tersimpan tanpa batas parameter (default 0..1)
dimigrasikan otomatis ke rentang parameter aslinya (misalnya Position X -200..200, Scale
0..400), baik di widget slider maupun evaluasi renderer/Node. Slider efek di section
Composition/Layer tetap di-update walau section/dock sedang terlipat, dan tombol trigger
Virtual Input menampilkan nilai efektif saat dimodulasi.

**Rekaman gerakan mouse.** Tombol *Rekam gerakan mouse* membuka interact window dalam
mode rekam. Setiap gerakan, klik, dan scroll dicatat dengan timestamp, lalu disimpan ke
clip sebagai `input_recording` dan diputar ulang sebagai animasi looping. Rekaman
mengalahkan slider selama aktif (checkbox *Putar rekaman* / *Loop rekaman*).

Catatan perilaku: selama pointer berada di dalam interact window, input mouse asli
mengambil alih sementara; slider dan rekaman kembali mengendalikan halaman begitu pointer
keluar. Slider tidak dinonaktifkan saat interact window terbuka.

Verifikasi: halaman uji `artifacts/test-media/html-input.html` (band berwarna + dot +
HUD). Dengan Scroll 0.95 halaman bergerak terus (BAND 9-14 lalu BAND 16-21 dalam 3 detik);
dengan rekaman contoh, dot berpindah mengikuti event dan halaman ter-scroll per loop.

## FFmpeg dev files untuk media source (P1) - siap

OBS 33 membawa FFmpeg **n8.1.2** di `stage/bin/64bit`
(`avcodec-62.28.102`, `avformat-62.12.102`, `avutil-60.26.102`,
`swresample-6.3.102`, `swscale-9.5.102`). Rona memakai DLL yang sama,
bukan salinan sendiri, supaya tidak ada dua runtime FFmpeg dalam satu proses.

Dev files (header + import lib MSVC) ada di `vendor/ffmpeg-dev/`, diambil dengan:

```powershell
.\scripts\bootstrap-ffmpeg-dev.ps1      # BtbN n8.1 win64 shared, ~87 MB
```

Verifikasi ABI (smoke test terpisah, link ke `vendor/ffmpeg-dev/lib`):

```
avcodec=62.28.102 avformat=62.12.102 avutil=60.26.102
streams=2 duration=10.00s
  #0 video h264 640x360
  #1 audio aac
```

Angka versi itu persis sama dengan DLL OBS, jadi import lib cocok dengan runtime
yang sudah dipakai aplikasi.

Catatan integrasi: header FFmpeg 8.x tidak lagi membungkus deklarasinya dengan
`extern "C"`, jadi dari C++ harus:

```cpp
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}
```

Langkah P1 berikutnya: source `rona_media` dengan decode thread, `FrameRing`
ber-timestamp, pemilihan frame dari `TransportClock`, dan audio dari `PcmRing`
yang sama (satu decoder untuk video + audio).

### P1 langkah 1: source `rona_media` (skeleton) - jalan

Source OBS baru `rona_media` men-decode video sendiri dengan FFmpeg:

- thread decoder sendiri (open, find stream, decode, konversi BGRA via sws),
- antrean frame ber-timestamp (maks 8) supaya render tidak pernah menunggu disk,
- `video_tick` mengambil frame terbaru yang <= clock, `video_render` upload tekstur BGRA
  dan menggambar lewat `obs_source_draw`,
- loop otomatis di EOF (sementara),
- terdaftar di Sources sebagai **Media (native)** dan dikenali sebagai clip video (`VID`).

Verifikasi: project `artifacts/test-media/native-media.syntetika` (test-440.mp4) tampil
di output dan thumbnail; nomor frame pada pola uji berubah antar screenshot, jadi frame
benar-benar maju.

Belum: clock belum `TransportClock` (masih dari tick OBS), belum ada seek/trim/loop point,
belum ada audio dari decoder yang sama, belum ada jalur YUV/hwaccel (sekarang konversi
BGRA di CPU).

### P1 langkah 2: `rona_media` mengikuti clock - jalan

- Engine mempublikasikan playhead per clip (`render::setExternalPlayhead`), source
  membacanya di `video_tick` dan hanya melakukan seek kalau lompatan > 400 ms
  (trigger, loop, scrub). Selain itu frame dipilih dari posisi media, bukan keyframe.
- Decoder mendapat permintaan seek lewat `av_seek_frame(..., AVSEEK_FLAG_BACKWARD)` +
  `avcodec_flush_buffers`, lalu membuang frame sampai target. Itu yang membuat playback
  normal tidak pernah menyentuh keyframe.
- Kalau belum ada playhead dari engine (clip tanpa audio), source memakai `TransportClock`
  sendiri dari `in_point`/`out_point`/`play_mode`/`speed_percent` di settings.

Verifikasi: `native-clock-full.syntetika` (speed 0.5, out 10 s). Penghitung pada pola uji
menunjukkan `3` lalu `5` setelah 4 detik dinding - tepat 2 detik media pada 0.5x, jadi
speed dan pemilihan frame mengikuti clock.

Belum: audio dari decoder yang sama, uji scrub/loop berat, dan jalur YUV/hwaccel.

### P1 langkah 3: audio dari decoder yang sama - jalan

- `media::AudioCache`: cache PCM 48 kHz stereo float berbasis chunk 0,5 detik (LRU 80 detik),
  aman dipakai lintas thread. Pembacaan rentang yang belum ter-decode menghasilkan senyap
  dan mencatat chunk yang ditunggu (`wantedFrame`) untuk pengisian berikutnya.
- `media::NativePcmReader` membungkus cache itu sebagai `PcmReader`, jadi stretcher Bungee
  memakai jalur yang sama tanpa perubahan.
- `rona_media` sekarang membuka stream audio dari demuxer yang sama, men-decode dengan
  decoder audio sendiri, dan mengisi cache lewat `swr` (48 kHz, stereo, float).
- `render::publishNativeAudio` menjembatani source ke engine per clip id. Engine memakai
  `NativePcmReader` dan **tidak** memanggil ffmpeg.exe untuk clip ini.
- Seek video juga mem-flush decoder audio, jadi keduanya tetap sejalur.

Verifikasi (`native-clock-full.syntetika`, speed 0.5, 12 detik):

```
ffmpeg processes: 0
out clip=1 speed=0.50 ... need=1 muted=1 pos=3.46 vel=0.50 out=10.00
rekaman output engine: 440 Hz -24.4 dB, 220/880 -46 dB
```

Jadi audio keluar dari decoder milik Rona, pitch tetap, tanpa subprocess dan tanpa cache
file. Unit test cache: **196 assertion / 26 test case**.

Belum: prioritas pengisian cache berdasarkan `wantedFrame` (sekarang mengandalkan decode
berurutan yang tetap di depan playhead), dan audio untuk clip yang di-scrub jauh.

### P1 langkah 4: satu playhead untuk video, audio dan semua monitor

Dua keluhan nyata setelah langkah 3, keduanya sudah diperbaiki:

**1. Bunyi "teeeet" saat pause.** Granular stretcher pada rate 0 membekukan satu grain dan
mengulangnya tanpa henti, jadi terdengar seperti nada panjang. Sekarang blok audio yang
clock-nya berhenti (`velocity() == 0`) dilewati, bukan dirender. Rekaman output saat pause:
`Peak level dB: -inf`.

**2. Video "patah-patah" dan monitor/preview tidak sync.** Tiga sebab, semuanya timing:

- Clip native hanya mendapat voice engine kalau perlu stretch, jadi pada 1x video berjalan
  dari clock-nya sendiri. Clock itu menjumlahkan delta tick OBS, bukan waktu dinding:
  terukur melaju ~2% lebih cepat, dan setiap instance monitor (komposisi utama + clip
  preview) punya galat sendiri, jadi keduanya berpisah.
- Playhead engine dikirim ke source lewat timer UI. Timer itu kadang tertinggal sampai
  tiga tick, sehingga satu tick melihat playhead melompat 53 ms. Lompatan 53 ms melewati
  dua frame 25 fps sekaligus, dan frame yang terlewati itu dibuang: **4 frame/detik hilang**
  walau aplikasi render 61 fps.
- Saat clip berhenti di-mix, playhead lamanya tetap tersimpan, jadi source berhenti di
  posisi beku alih-alih kembali ke clock-nya sendiri.

Perbaikan:

- Semua clip `rona_media` selalu mendapat voice engine, termasuk pada 1x dan termasuk clip
  yang sedang di-preview. Engine adalah satu-satunya pemilik playhead; video mengikuti
  persis. Efek samping: clip native kini **berbunyi pada 1x** (sebelumnya senyap), dan
  pause benar-benar menghentikan gambar.
- Playhead dipublikasikan dari **thread audio** setiap blok 10,7 ms, bukan dari timer UI.
  Seluruh peta diganti sekali jalan (`replaceExternalPlayheads`), jadi clip yang berhenti
  otomatis kembali ke clock sendiri.
- Voice native diikat ke cache audio miliknya; kalau source diganti, cache baru berarti
  voice dibangun ulang (tidak ada audio file lama yang tertinggal).

Verifikasi (`RONA_MEDIA_STATS=1`):

```
1x    ticks=61 decoded=25 presented=25 dropped=0 seeks=0 jumpmax=21.3ms err=0.000
0.5x  ticks=61 decoded=13 presented=13 dropped=0 seeks=0 jumpmax=10.7ms err=0.000
pause rekaman output: -inf dB
audio 1x: 440 Hz RMS -24.4 dB (sebelumnya senyap)
audio 0.5x: 440 Hz RMS -24.7 dB
Media File (ffmpeg_source) 0.5x: 440 Hz RMS -24.5 dB (tidak berubah)
```

`presented == decoded` dan `dropped=0` berarti setiap frame yang di-decode benar-benar
tampil; `jumpmax` 21 ms di bawah interval frame 40 ms, jadi tidak ada frame yang bisa
terlewati oleh tick.

### Scroll presisi: halaman dilayani Rona sendiri + skrip injeksi

`obs-browser` tidak punya API JavaScript, dan **setiap perubahan `url` atau `css`
menghancurkan browser lalu membuatnya ulang** (`BrowserSource::Update` memanggil
`DestroyBrowser()` + `CreateBrowser()`), jadi posisi scroll tidak bisa dikirim lewat
settings. Satu-satunya kanal yang tersisa adalah event mouse/wheel/keyboard, dan itu tidak
bisa menyatakan "scroll ke 37%".

Karena itu file HTML lokal sekarang **dilayani oleh server HTTP kecil milik Rona**
(`src/rona/engine/html_server.cpp`, `127.0.0.1` port acak) dan sebuah skrip disuntikkan sebelum
`</head>`:

- `GET /t/<token>/<file>` → file halaman + aset relatifnya, dari folder file itu sendiri.
- `GET /sse/<token>?id=<clip>` → EventSource; Rona mengirim `data: <0..1>` setiap nilai
  berubah, dan sekali lagi saat halaman (re)connect.

Halaman menerima:

| Kanal | Isi |
|---|---|
| `window.ronaScroll` | nilai terakhir 0..1 |
| `scrollTo(0, f * (scrollHeight - innerHeight))` | dilakukan otomatis oleh skrip |
| CSS variable `--rona-scroll` | untuk `calc()` di halaman |
| event `ronascroll` | `detail: { fraction, y }`, untuk halaman yang mengatur layout sendiri |

Proyek tetap menyimpan path file aslinya; hanya instance source yang memakai URL server.
Halaman dari `http://`/`https://` tidak disuntik dan tetap memakai jalur lama: slider
menggeser wheel sebanding jarak drag (ujung tidak bisa dijamin).

Slider Scroll sekarang **default 0 (kiri)** dan 0-100% berarti posisi halaman.

Verifikasi (`html-scroll.syntetika`, 8 section setinggi viewport, nilai diubah 0 -> 0.5 -> 1):

```
rona-html: clip 1 served as http://127.0.0.1:58870/t/a639497a2bd1026b/page-scroll.html
GET -> 200, 1829 bytes, berisi data-rona-scroll
0.0  -> HUD "scroll 0 / 4320",    section 1, TOP MARKER
0.5  -> HUD "scroll 2160 / 4320", batas section 4/5
1.0  -> HUD "scroll 4320 / 4320", BOTTOM MARKER
```

### Audit HTML: halaman + aset dipaketkan, thumbnail, path absolut

Tiga perbaikan dari audit jalur HTML.

**1. Aset halaman ikut tersimpan di project.** Sebelumnya hanya file `.html`-nya yang
disalin, jadi begitu project dipindah, `style.css`, `app.js`, dan gambar hilang. Sekarang
setiap halaman disimpan dalam foldernya sendiri di dalam paket dengan susunan relatif yang
sama, dan file yang dirujuk ikut disalin:

- `saveProject` memakai `htmlBundle()`: memindai `src=`, `href=`, `poster=`, `url(...)` dari
  halaman, lalu memindai file `.css` yang ditemukan (untuk `url(../img/...)`), maksimal 200
  file, hanya yang berada di dalam folder halaman.
- `loadProject` mengekstrak `visuals/media/<folder>/<path>` **tanpa meratakan** folder, jadi
  referensi relatif halaman tetap menemukan asetnya.
- Referensi remote (`http`, `//`, `data:`) dan path absolut tidak ikut disalin.

Dibuktikan unit test baru: halaman + `app.js` + `css/style.css` + `img/logo.png` +
`img/bg.png` (dirujuk dari CSS) semuanya ada setelah save/load. **205 assertion / 27 test.**

**2. Thumbnail HTML.** obs-browser hanya menggambar ke backbuffer; setiap percobaan
menangkapnya ke texrender hanya menghasilkan potongan sudut halaman. Clip HTML sekarang
mendapat poster yang digambar sendiri (tile gelap + ikon halaman) sekali per clip, sehingga
cell di grid tetap terbaca bersama badge `HTML` dan nama clip.

**3. Path absolut di halaman** (`src="/css/site.css"`) sekarang dilayani: request di luar
`/t/` dipetakan ke halaman pemiliknya lewat header `Referer`, dengan cadangan "halaman
terakhir yang dilayani" bila Referer tidak ada. Terverifikasi:

```
rona-html: GET /t/<token>/abs.html
rona-html: GET /css/site.css?v=2      -> 200 text/css; charset=utf-8, 230 byte
```

Halaman uji `artifacts/test-media/site/abs.html` kini tampil hijau dengan CSS-nya, dan
`RONA_HTML_TRACE=1` mencetak setiap request server untuk diagnosa.

Urutan Virtual Input: **Scroll, Mouse X, Mouse Y**, lalu tiga **Click left / middle / right**
dalam satu baris. Klik tampil sebagai tombol sesaat (ditekan = 1, dilepas = 0) dan tetap punya
drawer modulasi, jadi bisa dipindah ke Basic, BPM, Timeline, Envelope, atau FFT.

Sekalian dibereskan: kontrol Autopilot (Action/Duration/Length/Random/Loop) sebelumnya selalu
dibuat walau clip tidak punya media, sehingga combo "Any" dan checkbox "Loop" melayang di
pojok kiri atas panel dan menimpa judul section. Sekarang hanya dibuat untuk media clip.

## Transform untuk source di clip - implemented

Resize / Box W/H tetap menjadi **fit dasar**; transform bekerja di atasnya (posisi, skala,
rotasi, anchor). Semua nilai sudah ada di model dan tersimpan di project, jadi tidak ada
field baru → renderer-nya yang sekarang memakainya.

### Nilai

| Parameter | Satuan | Default |
|---|---|---|
| Position X / Y | % komposisi (0 = tengah) | 0 |
| Scale X / Y | % dari hasil fit, dengan tombol link | 100 |
| Rotation | derajat, diputar di sekitar anchor | 0 |
| Anchor | 3x3 (titik pivot OBS) | tengah |

Section **Transform** di Clip panel memakai `ModSlider`, jadi semuanya bisa dianimasikan
lewat Timeline/BPM/Envelope/FFT (kunci `transform/pos_x`, `transform/pos_y`,
`transform/scale_x`, `transform/scale_y`, `transform/rotation`) dan jarumnya ikut bergerak.

### Gizmo di monitor PREVIEW

- Kotak seleksi + 8 handle skala digambar oleh libobs **di atas frame yang sudah di-blit**
  (Qt tidak bisa menimpa window native itu). Monitor yang punya permukaan edit -- PREVIEW di
  Studio maupun Live, PREVIEW yang menggambar gizmo; PROGRAM selalu bersih.
- Yang diedit adalah clip yang sedang di-preview: klik cell (Live) atau Shift+klik untuk
  mencue-nya, lalu drag di monitor PREVIEW. Inspector otomatis pindah ke clip itu.
- Drag badan = geser; drag handle sudut/sisi = skala; Shift = jaga rasio; Alt = dari pusat;
  Ctrl = matikan snapping. Snapping menarik tepi/tengah ke tepi kanvas, tengah, dan sepertiga.
- Rotasi untuk sementara hanya lewat slider (handle rotasi menyusul).

Geometri ada di `src/core/transform.{h,cpp}` (murni, unit-tested): fit per resize mode,
rect item, posisi handle, hit-test dengan rotasi, snapping, `scaleRect` (tepi lawan tetap di
tempat), dan `fitRegion` untuk presentasi kanvas. **265 assertion / 32 test case.**

### Kanvas: komposisi dirender sekali, monitor hanya menampilkan

Ini pengganti klaim lama "komposisi tidak lagi diregangkan" -- letterbox saja ternyata belum
cukup, karena libobs menyetel ortho display ke ukuran widget di setiap draw callback
(`obs-display.c`: `gs_ortho(0, cx, 0, cy)`), sementara item diletakkan di pixel kotak
letterbox. Hasilnya distorsi sebesar **aspect kanvas / aspect monitor** (2.6% di monitor yang
hampir 16:9, 22% di monitor 2.3), plus gambar tidak center dan gizmo tidak menempel.

Sekarang:

- Komposisi dirender ke **satu texture kanvas** pada resolusi project (`Composition.width/
  height`), dengan ortho dan viewport kanvas. Item, solid, filter, dan rotasi semuanya di
  ruang kanvas -- tidak ada lagi `kx/ky` per monitor. Texture di-cache per
  `obs_get_video_frame_time()`, jadi preview dan program berbagi **satu** render scene per
  frame dan thumbnail cukup sekali.
- Monitor hanya mem-blit texture itu. `PreviewDisplay` menghitung `core::fitRegion()` lalu
  menggambar texture dengan scale/translate biasa. Resize monitor hanya mengubah kotak tujuan.
- Mode tampilan per monitor (klik kanan di monitor): **Fit** (default, letterbox), **Fill**
  (crop), **1:1**, **Stretch**. Hanya Stretch yang mengubah aspect, dan itu pilihan eksplisit.
- `core::fitRegion()` adalah satu-satunya matematika fit: dipakai renderer, `mapToComposition`
  (hit-test gizmo), dan nanti output. Unit test: 265 assertion / 32 test case.
- Gizmo digambar widget setelah blit, di ruang pixel monitor, memakai region yang sama --
  kotak seleksi selalu menempel pada gambar berapa pun aspect monitor.
- Solid clip (placeholder text/solid) sekarang ikut Resize/Box/transform/rotation di ruang
  kanvas; sebelumnya menutupi seluruh monitor.
- Thumbnail menyetel ortho 160x90 sendiri, jadi tidak lagi ikut ortho monitor.
- Project baru memakai kanvas **1920x1080**; project lama memakai ukuran yang tersimpan
  (mis. 1280x720, lihat label PROGRAM). Ganti ukuran kanvas di UI menyusul.
- Hook `RONA_FIT_DEBUG=1` mencetak `view=.. canvas=.. region=..` setiap ukuran monitor berubah.
- Probe manual: `artifacts/test-media/canvas-probe.syntetika` (kanvas 1000x1000, satu blok
  60% rotasi 25 derajat). Kotak ungu terukur 129x129 px di PREVIEW dan 136x136 di PROGRAM --
  rasio 1.000 di dua monitor berbeda ukuran, jadi transform tidak lagi ikut aspect monitor.

### Kanvas sebagai setting project

Tab **Composition** sekarang berisi kanvas (bukan placeholder):

- **Preset**: 16:9 1920x1080, 16:9 1280x720, 9:16 1080x1920, 4:3 1440x1080, 1:1 1080x1080,
  21:9 2560x1080, dan **Custom** saat ukurannya tidak cocok dengan preset mana pun.
- **Size**: Width / Height dalam pixel (16..7680 x 16..4320), commit saat Enter atau
  kehilangan fokus, jadi mengetik tidak me-render ulang setiap digit.
- Ukuran kanvas disimpan di project (`Composition.width/height`) dan dipakai sebagai resolusi
  render; `PROGRAM 1080x1920 · Fit` di header monitor selalu mengikuti.

Saat kanvas berubah:

- Texture kanvas otomatis dialokasikan ulang; tidak ada reset scene, jadi media yang sedang
  main tidak restart.
- `Resize` W/H clip (satu-satunya nilai geometri dalam pixel) diskalakan dengan rasio
  lebar/tinggi; `pos %`, `scale %`, `anchor`, dan `rotation` tidak berubah karena ternormalisasi.
- Thumbnail dan gizmo ikut karena semuanya membaca ukuran kanvas yang sama.

Guide di monitor edit:

- Frame kanvas (garis tipis) selalu tampil di monitor edit, jadi dengan **Fill** atau **1:1**
  terlihat area mana yang terpotong. PROGRAM tetap bersih.
- Klik kanan monitor edit: **Safe area (90%)** di samping pilihan Fit / Fill / 1:1 / Stretch.
- Tinggi monitor tidak lagi dipaku 210 px (140..400), sehingga dock bisa membesar; Fit yang
  menentukan bentuk gambar, bukan widget.

Detail UI lain: tab tidak lagi dipaksa pindah ke Clip setiap inspector di-rebuild; pindah hanya
saat clip yang dipilih berubah, jadi tab Composition tidak "kabur" saat kanvas diubah.

Hook verifikasi: `RONA_COMP_TAB=1` membuka tab Composition, `RONA_CANVAS=1080x1920` mengubah
kanvas saat start (tanpa klik).

### Output: layar penuh atau window

- Tombol **Output** membuka dialog Outputs: satu baris per layar (dengan resolusinya), pilihan
  mode **Fullscreen / Window**, pilihan **Fit / Fill / 1:1 / Stretch** per output, checkbox
  buka/tutup, plus **Close all**. Dialog non-modal; checkbox ikut berubah kalau output ditutup
  dengan Esc.
- **Fullscreen**: window frameless menutupi layar. **Window**: window berbingkai (title bar,
  resizable) pada aspect kanvas, ukuran awal maksimal 960 px.
- Di dalam output: **double-click** atau **F11** mengganti window/fullscreen, klik kanan memberi
  Fullscreen/Windowed, pilihan Fit, dan Close; **Esc** menutup. Kursor disembunyikan.
- Tombol **Fullscreen** di toolbar (atau View > Fullscreen Output) membuka/menutup output
  fullscreen di layar tempat window Rona berada.
- Output menggambar **texture kanvas yang sama** (cache per frame, jadi tidak ada render scene
  tambahan), tanpa gizmo/guide. Di mode Studio output menampilkan **program** (snapshot take);
  di mode Live output menampilkan canvas **live**, sama seperti monitor program.
- Resolusi output = resolusi layar/window, sedangkan kanvas tetap di resolusi project: 1080x1920
  di layar 1920x1080 tampil pillarbox, 1280x720 tampil penuh. Mengubah kanvas saat output
  terbuka langsung dikirim ke semua output.
- Menutup window utama menutup semua output lebih dulu, supaya aplikasi tidak tertinggal hanya
  dengan program di layar.
- **Mapping** (slice warp) belum diimplementasikan; tombolnya disabled dengan tooltip. Record
  dan stream menyusul di atas texture kanvas yang sama.

Hook verifikasi: `RONA_OUTPUT=1` (fullscreen) atau `RONA_OUTPUT=window` (framed) saat start,
`RONA_OUTPUTS_UI=1` membuka dialog Outputs.

### Clip panel: urutan, opacity, default tertutup

- Urutan section sekarang **Source/Video/Audio -> Transport -> Transform**.
- **Opacity** ada di dalam drawer **Transform**, di **paling atas** (sebelum Position X/Y), jadi ikut
  tertutup saat Transform ditutup.
- Section **Trigger** dan **Autopilot** dihapus dari panel. Nilainya tetap tersimpan di project
  dan tetap dipakai engine (trigger style, beat snap, ignore column, autopilot); hanya UI-nya
  yang belum ada di tempat lain.
- Semua section **tertutup secara default**; state buka/tutup diingat per judul selama sesi,
  jadi membuka Transform sekali membuatnya tetap terbuka saat pindah clip.
- Hook verifikasi: `RONA_SECTIONS_OPEN=1` membuka semua section (untuk screenshot panel penuh),
  atau daftar nama dipisah koma (mis. `RONA_SECTIONS_OPEN=Transform`).

### Perbaikan hasil review (audio, program, interaksi, look)

- **Audio mengikuti PROGRAM di Studio.** `syncAudioEngine` memakai snapshot program
  (`mix_.program.comp` + layers) saat `studioMode`; trigger yang belum di-take tidak lagi
  mengganti audio. Retrigger clip yang sama tetap mengikuti generation live supaya voice
  di-seat ulang bersama source yang restart. Voice "clip preview" yang lama dihapus.
- **Clip solid/text ikut di program.** `renderProgramCanvas` menggambar placeholder non-OBS di
  atas scene dengan rect/opacity yang sama seperti preview, jadi Take tidak lagi menghilangkan
  blok warna.
- **Input HTML di monitor preview dimatikan.** Forwarding mouse/keyboard dari monitor menyebabkan
  klik meleset (mapping "fitted" vs render ruang kanvas) dan memblokir drag gizmo. Sekarang
  interaksi HTML lewat jendela **Interact**; Shift+klik / `P` / menu **Preview** hanya
  **memilih** clip (tampil di preview Live) tanpa men-trigger.
- **Cache look dibersihkan saat project diganti** (`releaseVideoSources`), jadi source baru
  tidak mewarisi opacity/channel dari pointer lama.
- **FPS status bar** memakai `obs_get_active_fps()` (sebelumnya kapasitas render, bisa >1000).
- **Preview selection hanya untuk clip yang benar-benar live**; clip idle tidak dimasukkan ke
  scene selection supaya decoder/audio-nya tidak bangun hanya karena dipilih.
- Hook baru: `RONA_STUDIO_ON=1` (paksa Studio), `RONA_LATE_TRIGGER=<kolom>` (trigger kolom lain
  3 detik setelah start, untuk cek audio Studio).

Verifikasi audio Studio: project 2 kolom (`audio-split.syntetika`), take kolom 1 lalu trigger
kolom 2 di preview → `cache/logs/audio.log` tetap `out clip=1` (program), bukan clip 2.

### Finishing preview, monitor, output

- **Monitor mengikuti aspect kanvas.** Tinggi maksimum tiap display dihitung dari lebarnya
  (`width / canvasAspect`) setiap tick, jadi gambar menempel tanpa bar
  letterbox yang tidak perlu; kalau dock terlalu pendek, Fit yang mengambil alih. Frame dan
  display di-cap bersama supaya tidak mengambang.
- **Monitor tersembunyi berhenti merender.** `obs_display_set_enabled(false)` saat hide
  (dock tersembunyi, display yang ditutup), jadi tidak ada blit ke widget yang tidak
  terlihat.
- **Safe Area Guide** ada di View menu (sama dengan item di klik kanan monitor edit) dan hanya
  digambar di monitor edit.

Catatan: `previewSource2_` (konteks clip-preview lama) sudah tidak dipakai dan `drawPreview`
tidak pernah dirender; transport Play/Cue/scrub baru hidup lagi setelah dibersihkan di tahap
berikut.

### Monitor: mode Live dan Studio

Dock Monitors selalu menampilkan **PREVIEW** (permukaan edit: gizmo + guide) dan **PROGRAM**
(output). Dua tombol mode di kanan header PREVIEW menentukan hubungan keduanya:

- **Live** (default, seperti Resolume): PREVIEW hanya menampilkan **clip yang sedang dipilih**
  di ruang kanvas (lengkap dengan kotak transform), sementara PROGRAM menampilkan komposisi
  live. Trigger dan transform di preview langsung tampil di program dan output, realtime; tidak
  ada Take. `Live` ditandai menyala. Kalau belum ada clip terpilih (atau clip belum punya
  source hidup), preview menampilkan komposisi supaya tidak mati.
- **Studio** (gaya OBS): program menampilkan **snapshot** yang terakhir di-take -- pilihan clip
  dan transform di preview **tidak** bocor sampai **Take** ditekan (cut).
  Saat masuk studio, state yang sedang live otomatis di-take supaya program tidak kosong.

Detail:

- Tombol **Live** dan **Studio** sejajar di kanan header PREVIEW, exclusive (satu selalu aktif).
  Menu **View > Studio Mode** mengikuti mode Studio.
- Tombol **Take** hanya tampil di Studio, di baris header PROGRAM, rata kanan sejajar dengan
  `PROGRAM 1920x1080 · Fit`; **Ctrl+Enter** juga men-take.
- Monitor tidak punya garis tepi merah. Penanda edit adalah **kotak transform merah**
  (outline + handle) pada frame source yang sedang dipilih, seperti OBS.

Implementasi: `MixState::program` adalah salinan `Composition` + runtime layer. Renderer
membangun scene kedua (`Rona Program`) dari salinan itu, memakai sumber clip yang sama (tidak
ada decoder kedua, tidak ada audio ganda) -- hanya transform/pilihan clip yang berbeda.
Kontrol performa tetap live di Studio meski program berupa snapshot: composition master,
crossfader, dan Layer Control (V opacity, M master, A volume, B bypass, S solo, blend,
crossfade bus A/B, pan, routing bus, durasi/blend transisi) dibaca dari komposisi live,
baik di gambar program maupun `syncAudioEngine`; perubahan clip/pilihan clip tetap menunggu
Take. Di mode Live monitor program dan output memakai canvas live (tanpa scene kedua). Preview Live
punya scene ketiga (`Rona Selection`) berisi satu item: clip yang dipilih, dirender di ruang
kanvas yang sama supaya posisi/skala/rotasinya identik dengan komposisi.
Opacity filter tetap per-source seperti filter OBS. Karena satu clip source bisa dipakai beberapa
canvas, hanya canvas pemilik output (komposisi live di mode Live, atau program snapshot di
Studio) yang menulis look/opacity/efek source tersebut; Preview Selection tidak lagi menimpa
look/efek source yang sedang aktif di output. Sebelumnya kedua canvas bergantian menulis
filter opacity tiap frame (nilai layer vs nilai clip) sehingga gambar berkedip saat V < 100%.

Yang diedit tetap clip yang dipilih: klik clip di monitor edit memilih yang paling atas di
titik itu (layer atas -> bawah), lalu drag/scale seperti biasa. Di studio, perubahan itu hanya
tampil di PREVIEW sampai di-take; di Live langsung terlihat di PROGRAM.

Monitor clip (Play/Cue/scrub) dihapus dari dock; transport clip sudah ada di Clip Inspector
(baris tombol play/pause/restart + slider posisi + trim).

Hook verifikasi: `RONA_TAKE_OFF=1` (trigger tanpa take: program tetap kosong),
`RONA_XFORM=1` (ubah scale/rotasi clip setelah take: program tidak ikut berubah).

## Layer control, clip cell, preview & trigger - implemented

Rebuilt the performance UI against the measured Resolume Arena 7.28 screenshots in
`docs/ref/`. Geometry lives in `src/rona/ui/layout_metrics.h`; the reference measurements and
palette are in `docs/ref/ui-spec.md`. Final screenshot: `docs/ref/rona-grid.png`; states in
`docs/ref/states/`.

- Grid: strip 422 px, first cell x=432, cell 88x88 (thumbnail 88x68 + bottom title 88x20),
  gap 2 px horizontal / 3 px vertical, row pitch 91, header 41 px (21 trigger + 20 name).
  Nine columns fit at the reference window width.
- Layer strip: new `LayerStrip` (`src/rona/ui/layer_strip.*`) with `MiniFader`
  (`src/rona/ui/mini_fader.*`) and painted `IconButton` (`src/rona/ui/icon_button.*`). X/B/S,
  blend, M/A/V, layer monitor, crossfader bus A/B, transition T + blend, prev/play/next,
  bottom name bar with colour tag, inline rename and layer menu.
- Clip cell: `ClipCell` is now one custom-painted 88x88 widget with thumbnail/title hit
  regions. Thumbnail triggers; title previews; Shift+thumbnail previews. Bottom title bar,
  2 px playing border, green preview/selected title, queued/error badges, dim for
  bypass/solo while staying clickable. Empty cells stay blank like the reference.
- Selection: `selectedLayer_`, `selectedColumn_`, clip selection (`lastCell_`), plus
  preview selection (`previewCell_`). Header clicks select + trigger a column; layer name
  clicks select + preview the layer; Esc clears preview, Esc twice clears all layers.
- Trigger: thumbnail triggers **and** moves the preview to that clip (preview and program
  follow the trigger; Studio takes it immediately in the same handler). The small title bar
  stays a preview-only hit target and never changes the program. The old "Follow triggers"
  option is removed. Column triggers honour `layer.ignore_column` and `clip.ignore_column`
  and take the program in Studio. Retrigger restarts; empty slots eject through the
  transition.
- Preview panel: `Preview Monitor` dengan tombol **Apply Transform** di baris judul
  (menggantikan dropdown sumber), transport preview (Play/Cue/time/scrub; disable saat clip
  live agar output tidak tersentuh), footer Live/Studio/Fit, `Program Monitor`, master
  dan crossfader. Tidak ada dropdown sumber: preview selalu mengikuti seleksi (Studio hanya
  seleksi; Live seleksi atau komposisi bila tidak ada seleksi). Studio adalah mode edit:
  gizmo transform aktif otomatis di Studio dan mati di Live; tidak ada tombol Edit.
- Browser Sources/Effects/Files moved under the monitors in the right pane, matching the
  reference; the bottom dock is the inspector only.

Known deviations from the measured reference: the preview checkerboard is a flat
`#151514` background (OBS owns the display pixels); preview/plugin monitor bodies are
shorter because the panel also carries the preview transport and master/crossfader;
"Selected Layer/Group" preview is approximated with the layer's active clip because the
renderer has no layer-isolation canvas; gear/autopilot and the top S are UI placeholders;
transition time is edited from the T dialog, not a visible spin box.

Verified with `RONA_REF_LAYOUT=1` (1911x1002 reference layout) and
`RONA_UI_PROBE="layer,column,mode"` (mode: trigger, preview, layer, column, bypass, solo,
queued, follow). `scripts/build.ps1` clean; `rona-tests.exe` 320 assertions / 36 cases.

### Verifikasi metrik terhadap referensi

Diukur ulang dari `docs/ref/rona-grid.png` (1927x1041, UI 100%) dan dibandingkan dengan
`docs/ref/resolume-layout.png` setelah mengurangkan offset chrome RONA (x=14, y=150):

| Komponen | Referensi | RONA | Delta |
|---|---|---|---|
| Layer strip | 422 | 422 | 0 |
| B / S | 47 x 44 | 47 x 44 | 0 |
| Fader M / A / V | 20 / 19 / 19 x 67 | 20 / 19 / 19 x 67 | 0 |
| Layer monitor | 90 x 67 | 90 x 67 | 0 |
| Sel | 88 x 88 | 88 x 88 | 0 |
| Thumbnail | 88 x 68 | 88 x 68 | 0 |
| Title + gap | 20 + 3 | 20 + 3 | 0 |
| Cell gap x / pitch | 2 / 90 | 2 / 90 | 0 |
| Row pitch | 91 | 91 | 0 |
| Header | 21 + 20 | 21 + 20 | 0 |
| Radius sel | 0 | 0 | 0 |

Warna sampel identik: `#3A3A39`, `#191817`, `#292929`, `#80FFD2`, `#925372`, `#4D8C75`
(Delta-E 0). Tinggi glyph 9 px dan ukuran 12 px sama dengan referensi. Keluarga font
berbeda: Inter sekitar 8-10% lebih lebar daripada font UI Resolume (mis. "Column 2"
54 px vs 50 px, "Layer 3" 44 px vs 37 px); guardrail melarang memakai font Resolume,
jadi Inter dipertahankan. Selisih yang tersisa adalah chrome RONA (toolbar/deck/panel
dock), lebar glyph, dan deviasi yang sudah dicatat di atas; geometri komponen 0 px.

### Live / Studio / Take pada panel monitor

Kontrol mode dikembalikan ke panel (sebelumnya hanya di menu View):

- **Live** dan **Studio** ada di footer **Preview Monitor**, di kanan teks
  `PREVIEW - ...`, sebelum tombol Fit. Keduanya exclusive. **Studio = edit**: gizmo
  transform aktif otomatis di Studio, tidak ada di Live.
- **Apply Transform** ada di baris judul Preview Monitor (menggantikan dropdown sumber).
  Di Studio tombol ini mengambil transform/komposisi saat ini ke program; di Live tombol
  disable karena output sudah mengikuti transform secara live. Ctrl+Enter tetap bekerja di
  Studio.
- **Live**: preview menampilkan seleksi bila ada, atau komposisi bila tidak ada seleksi.
  Monitor Composition menampilkan komposisi live.
- **Studio**: preview **hanya** menampilkan seleksi (clip/layer). Tanpa seleksi panel
  menampilkan "No selection" (hitam). Trigger clip langsung di-take ke program; perubahan
  transform menunggu **Apply Transform**. Masuk Studio otomatis men-take komposisi live
  saat itu.
- Tidak ada lagi dropdown `Selected Clip` / `Selected Layer` / `Composition` di preview.
- `View > Studio mode` tetap ada dan tersinkron dengan tombol footer.

### Preview clip yang belum pernah di-trigger

`renderSelectionCanvas` sekarang membuat source clip terpilih **on demand** lewat
`sourceForClip` dan merendernya di scene selection privat. Sebelumnya clip yang tidak live
di layer mana pun jatuh kembali ke composition, sehingga PREVIEW tampak sama dengan
Composition/Program. Sekarang klik area kecil/title pada cell langsung menampilkan gambar
clip tersebut di PREVIEW tanpa memengaruhi output. Scene selection tetap dirender ke
texture privat dan tidak pernah masuk ke scene output.

### Load source tidak auto-trigger

Menaruh source baru ke cell (Add Media, drop file, File browser, atau source dari tab Sources)
sekarang hanya **memuat dan menyeleksi** cell. Tidak ada `trigger()` otomatis, jadi
Composition/Program dan Preview tidak berubah sampai cell diklik. `placeClipAt` default
`fire=false`.
Clip yang di-load tetap muncul di grid dan mengisi inspector.

### Drag & drop clip antar-cell

- Drag dimulai dari **area kecil/title (preview)**. Klik tetap = preview; geser melewati
  ambang drag = memindahkan clip. Area thumbnail tetap trigger.
- Drop ke cell **kosong** = pindah. Drop ke cell **berisi** = tukar isi (swap).
- Boleh antar-layer. Pada layer yang sama, kalau clip yang dipindah sedang playing, playback
  mengikuti clip ke kolom barunya; swap memindahkan status playing bersama masing-masing
  clip. Pada perpindahan antar-layer, **playback ikut pindah**: clip yang sedang playing
  tetap playing di layer tujuan (tanpa restart, posisi media berlanjut), dan clip yang
  tertukar tetap playing di layer asal. Hanya cell yang tidak sedang playing yang tetap
  diam. Satu layer tetap hanya memutar satu clip, jadi clip lain di layer tujuan yang
  sedang aktif akan ter-eject bila clip yang dipindah mengambil alih layer itu.
- ID clip, thumbnail, proxy, dan setelan tidak berubah. Queue quantise di layer lain tidak
  diganggu: pada perpindahan dalam satu layer, antrean cell ikut pindah/tertukar; pada
  perpindahan antar-layer hanya antrean dua layer yang terlibat yang dibatalkan. Queue
  cell yang dihapus/di-replace juga dibatalkan agar tidak memicu cell kosong.
- Target cell menampilkan border aksen (kosong) atau putih solid (swap); cell asal memakai
  ghost thumbnail selama drag. Drop di luar cell atau di cell yang sama dibatalkan.
- Tidak ada trigger saat move/swap. Hook uji: `RONA_MOVE_CLIP="fl,fc,tl,tc"`.

### Swap layer via drag

- Drag dari **name bar layer** ke name bar layer lain = tukar seluruh layer (nama, warna,
  blend, fader, efek, clips, dan runtime/playback). Bukan sekadar memindah satu clip.
- Playback mengikuti layer content: kalau layer yang dipindah sedang playing, clip tetap
  playing di posisi barunya. Seleksi dan preview ikut ke posisi layer baru.
- Queue quantise dibatalkan; tidak ada trigger saat swap. Target strip diberi border putih
  selama drag; drop ke strip yang sama dibatalkan.
- ID clip, proxy, dan setelan tidak berubah. UI di-rebuild setelah swap karena urutan layer
  berubah.
- Hook uji: `RONA_SWAP_LAYERS="a,b"`.

### Audio layer: M / A / gate / bus / pan

`core::layerGain()` sekarang menjadi satu-satunya sumber gain untuk video **dan** audio.
Engine stretcher memakai `gain.audio` (M, A, bypass, solo, bus A/B, crossfader, volume clip
dB) dan `gain.pan` (pan layer + pan clip). Composition master tetap dikalikan sekali oleh
engine (`setScene`), jadi helper dipanggil dengan `compMaster = 1` di jalur itu. Jalur source
native (media yang tidak di-stretch) memakai `obs_source_set_volume` dan
`obs_source_set_balance_value` dari hasil helper yang sama. Clip yang hanya ada di PREVIEW
di-mute dan volume-nya dinolkan supaya tidak ikut terdengar.

Master fader toolbar adalah nilai authoritative; saat project di-load, slider disinkronkan
ke `composition.master` agar tick berikutnya tidak menimpa nilai project dengan 100%.

Verifikasi: project uji dengan master 0.8, layer volume 0.5, clip -6 dB, pan layer -0.5 dan
clip +0.2 menghasilkan `vol=0.251 pan=-0.30` di `cache/logs/audio.log`, dan peak output
0.018 vs 0.089 pada unity (rasio 0.2 = 0.8 x 0.5 x 0.5012).

### Transition blend

`LayerView` membawa `transition_blend` (opsional). Selama fade in (`fadeStart` ..
`fadeStart + fadeDur`), item masuk dikomposit dengan blend transisi: clip override dulu,
lalu layer, lalu blend normal. Setelah fade selesai, blend layer/clip dipulihkan. Mode yang
didukung level 2: Alpha/Normal, Add, Screen, Multiply; Push/Wipe/Zoom/Cube tidak dipakai.
Verifikasi: project dengan `transition_secs 3` dan `transition_blend multiply` — pada 1.4 s
setelah trigger, Composition Monitor hitam (multiply di atas kanvas hitam), lalu setelah
fade selesai gambar kembali normal, sementara Preview Monitor tetap menampilkan source
(`docs/ref/states/transition-blend-mid.png` dan `transition-blend-after.png`).

### Layer panel: pan, blend, fader, column trigger

Tab **Layer** di panel bawah kini berisi kontrol layer terpilih: Opacity V, Volume A,
Master M, **Pan** (-100..100, label L/R/C), blend mode, mode column trigger
(Layer Determined / Ignore Column / Never Ignore), dan **Audio Out** (Master atau bus).
Pan menggeser audio layer di stereo field dan langsung dipakai engine. Panel ikut
ter-update saat fader di layer strip digeser.

`ignore_column` layer bernilai 2 (Never Ignore) sekarang benar-benar mengalahkan flag
`clip.ignore_column`: clip yang meminta di-skip tetap ikut trigger kolom. Logika dipusatkan
di `core::columnTriggerApplies()` dan diuji di `tests/core_model_test.cpp`. Hook uji tampilan:
`RONA_LAYER_TAB=<layer>` membuka tab Layer untuk layer tersebut
(`docs/ref/states/layer-panel.png`).

### Routing audio per layer: bus internal

Model sekarang punya `core::AudioBus { name, volume, pan, mute }` di
`Composition::audio_buses`. Master bersifat implisit (output 0); setiap layer punya
`audio_output` 0..N (0 = Master, 1..N = bus). Ini mengikuti pola DAW: track -> bus ->
master.

- Tab **Composition** punya bagian **AUDIO BUSES**: daftar bus, Add/Remove, nama, volume,
  pan, dan mute. Bus master tidak bisa dihapus.
- Tab **Layer** punya **Audio Out** untuk memilih tujuan output layer.
- `core::routeThroughAudioBus()` mengalikan volume bus dan menambahkan pan bus (di-clamp).
  Video tidak melewati bus audio. Composition master tetap dikalikan sekali oleh engine.
- Bus adalah kontrol performance: di Studio, setelan bus yang dipakai adalah komposisi live,
  sama seperti master dan crossfader, sehingga audio tidak membeku bersama snapshot.
- Menghapus bus mengembalikan layer yang memakainya ke Master dan menggeser indeks bus
  sesudahnya. Project lama tanpa `audio_buses`/`audio_output` tetap memuat audio ke Master.
- Verifikasi: project dengan bus "Drums" volume 0.5 pan -0.5 dan layer di bus itu
  menghasilkan `vol=0.500 pan=-0.50` dan peak 0.044 vs 0.089 unity (rasio 0.5).
  Screenshot mixer: `docs/ref/states/audio-buses.png`.
- Unit test: round-trip bus + layer route, perbaikan indeks di luar jangkauan, volume/pan/mute.

### Audio FX pada Composition (master chain)

- Tab **Composition** sekarang punya bagian **Audio FX** dengan kontrol yang sama seperti
  **Layer Audio FX**: Add effect (Freeverb Hall, Multitap Ping-Pong Delay, Sidechain Pumper,
  Beat Stutter, Live Granulator, Transient Shaper, Browse VST), daftar efek, VST…/GUI,
  Remove, Up/Down, dan Bypass.
- Efek disimpan di `Composition::audio_effects` (`visuals/composition.json` key
  `audio_effects`) dan diproses engine di `LayerSynthEngine::renderBlock()` setelah semua
  layer instrument, Layer Audio FX, dan voice media dijumlahkan ke master. Efek master
  memakai BPM/beat clock yang sama; VST slot-nya `comp_fx_<index>`.
- State VST ikut disimpan saat Save project; built-in FX punya dialog Mix (+ Stutter Wet/Chance).
- Project lama tanpa `audio_effects` tetap kompatibel (default chain kosong).
- Parameter VST Audio FX composition bisa di-bind ke Dashboard Rotary/Fader:
  katalog target `dashboardEditorState()` memuat semua parameter VST (`parameters()`,
  normalized 0..1) dengan target `comp.audiofx.<fxIndex>.param.<paramId>` dan label
  `Composition Audio FX <n> · <nama parameter>`. Binding di Dashboard Editor
  (Group Slider Bindings → Target Parameter) lalu diterapkan di
  `applyDashboardTargetLocked()` lewat `VstPluginInstance::setParameter()` pada instance
  slot `comp_fx_<fxIndex>` yang sama dengan engine (satu arah Dashboard → VST).
- Unit test: round-trip `Composition::audio_effects` untuk built-in + VST/bypass; format
  dan validasi target parameter VST Dashboard.

### MIDI Clip: Node Instrument, node MIDI Layer, dan External MIDI Out paralel

- Dropdown **Instrument** pada panel **MIDI Clip** dan panel **Layer** sekarang berisi
  built-in synth/drum, VST, **Node Instrument (MIDI Layer -> Node Graph)**, dan None.
  Pilihan **External MIDI Out** lama sudah dikeluarkan dari dropdown instrument.
- Memilih **Node Instrument**:
  - Clip MIDI murni otomatis dikonversi menjadi clip dengan source `rona_nodes` audio-only
    (visual tetap transparan, `midi_clip` tidak berubah) berisi graph minimal
    `MIDI Layer -> Poly Synth -> Audio Output`.
  - Jika clip sudah memiliki node graph, graph dipertahankan dan node **MIDI Layer**
    (`midi_layer`) ditambahkan/dihubungkan otomatis.
  - MIDI Clip editor tetap dipakai seperti biasa; datanya dikirim ke node graph clip yang
    sama (`setNodeGraphClipMidi`), dan node `midi_layer` di runtime membaca note clip
    tersebut (output `midi`, `env`, `pitch`; parameter Transpose, Velocity Scale).
  - Tombol **Node Editor** muncul di top bar MIDI Clip untuk clip node graph; clip MIDI
    baru juga langsung dibuat dengan graph Node Instrument saat layer memakai kind `node`.
- **MIDI Out** sekarang menjadi kontrol terpisah di panel MIDI Clip dan Layer:
  - Dropdown device: `MIDI Out: Off`, `Default`, atau device WinMM; dropdown channel
    `Auto` / `Ch 1..16` (`Auto` = Ch 1, atau Ch 10 saat Drum Grid).
  - Spinbox **Offset (ms)** (-200..200) untuk kompensasi timing: nilai positif menunda
    pengiriman MIDI Out relatif terhadap render audio (mengatasi MIDI eksternal yang
    terdengar lebih cepat karena buffer output ASIO/OBS), nilai negatif mengirim lebih
    awal dengan look-ahead note clip (window beat mencakup `-offset` detik ke depan,
    cursor per layer di-reset saat clip/loop/transport/offset berubah dan mengirim All
    Notes Off pada reset). Worker `MidiOutput` sekarang menunggu deadline penuh (tidak
    lagi berhenti di sleep 20 ms pertama) sehingga offset dan sample-offset dihormati.
    Data disimpan di `LayerInstrumentSpec::midi_out_offset_ms`.
  - Berjalan paralel dengan instrument suara apa pun (VST, built-in, Node Instrument):
    engine mengirim note yang sama ke synth/VST lokal (jika ada) dan ke external MIDI out
    (jika enabled).
  - Data tersimpan di `LayerInstrumentSpec` (`midi_out_enabled`, `midi_out_device`,
    `midi_out_channel`); project lama dengan `kind == "midi_out"` dimigrasikan otomatis ke
    instrument `none` + external MIDI out enabled.
- Unit test: round-trip field MIDI Out paralel, migrasi project lama `midi_out`, spec node
  `midi_layer`, graph Node Instrument, dan `ensureMidiLayerNode`.
- Performa integrasi MIDI Clip:
  - Drag note/velocity (`pushUndo=false`) memakai fast path: tidak memanggil
    `syncControlsFromData()`, `setClipState()` penuh, render poster/PNG thumbnail,
    `refreshGrid()`, atau `commitUndo` per mouse move; update node graph MIDI di-coalesce
    sekali per tick UI, lalu commit penuh + undo + thumbnail terjadi sekali saat release.
  - Perubahan properti (Grid, Key, Scale, Fold) sekarang langsung commit undo.
  - Playhead canvas hanya me-repaint strip vertikal di posisi lama/baru (dirty region),
    note/grid line di luar dirty rect dilewati; lookup baris pitch O(1), rebuild row fold
    O(n), dan ghost-mask preview O(n) (hash set) bukan O(n²).
  - `refreshMidiClipPanel()` tidak lagi membangun `DrumPlayerEngine` atau mem-parse
    `NodeGraph` penuh tiap refresh: nama pad di-cache per konfigurasi dan inspeksi node
    hanya membaca array `nodes`; `setContext()` melewati sync kontrol/canvas jika konteks
    tidak berubah.
  - Look-ahead MIDI Out negatif me-reset cursor saat revisi data MIDI clip aktif berubah
    agar note edit live tidak terlewat/terkirim ganda.

### Undo / redo

- Menu **Edit > Undo/Redo** dan Ctrl+Z / Ctrl+Shift+Z (Ctrl+Y di Windows). Label menu
  menunjukkan jenis langkah terakhir ("Undo Layout", "Undo Properties").
- Implementasi snapshot: `UndoState` menyimpan `Composition` (termasuk bus, clip, layer) plus
  mapping playback (`LayerRuntime`, sel terpilih, sel preview). Riwayat maksimal 40 langkah.
- Satu gestur = satu langkah: commit terjadi saat mouse dilepas dan lewat timer 500 ms untuk
  edit keyboard/menu. Selama tombol mouse masih ditekan, timer tidak commit sehingga drag
  fader/transform tidak menghasilkan puluhan langkah.
- Edit properti tidak memutar balik playback (layer runtime diambil dari state sekarang);
  edit struktural (move/swap/delete/paste/layer swap) mengembalikan mapping playback
  sebelum perubahan.
- Undo/redo me-rebuild grid, inspector, kanvas, preview, dan di Studio langsung men-take
  program. Membuka project baru atau **New** membersihkan riwayat.
- Hook uji: `RONA_UNDO=<ms>` dan `RONA_REDO=<ms>`. Diverifikasi dengan swap clip:
  move -> undo mengembalikan urutan awal -> redo mengembalikan urutan hasil swap.

Catatan keputusan: transisi program (fade di output Studio) dan pause layer **tidak**
dikerjakan sekarang; play/pause tetap hanya pada clip seperti sebelumnya.

### Performance & stability pass

Perbaikan internal tanpa mengubah fitur atau tampilan:

- **Tick 30 Hz tidak lagi menyalin Clip penuh.** `syncAudioEngine`,
  `enforceUiTransport`, `updateVirtualInput`, `updateClipModulation`,
  `updateClipTransport`, dan `audioStatusText` memakai pointer ke clip di `comp_`/program
  snapshot selama satu pass UI; salinan JSON (source, modulation, input recording) tidak
  dibuat puluhan kali per detik.
- **Scene audio di-hash.** `engine.setScene()` hanya dipanggil saat spec berubah (atau saat
  decode masih pending); playback stabil tidak lagi membuat scene/spec baru 30x/detik.
  Hash mencakup id, generation, path, gain, rate, pitch, trim, offset, clock mode, dan
  master; posisi playhead tidak di-hash karena engine mengekstrapolasinya sendiri.
- **Transform scene item di-cache** per slot/preview/selection (rect, anchor, flip, ukuran
  source). Clip statis tidak lagi memanggil `obs_sceneitem_set_pos/scale/rot/...` enam kali
  per frame.
- **`clipTransformRect` tidak menyalin `Clip`.** Geometri memakai `core::ClipGeometry`
  (subset transform) yang juga diuji setara dengan versi `Clip`.
- **Grid/strip hemat repaint.** `ClipCell::setClip/setState` dan `LayerStrip::setModel`
  membandingkan state dulu; `refreshGrid` tidak lagi memicu repaint seluruh grid untuk satu
  perubahan.
- **UI yang tidak terlihat tidak di-update tiap tick.** Slider modulasi dan trim hanya
  diperbarui saat tab Clip aktif; probe durasi media tetap berjalan.
- **Undo lebih murah.** Pemeriksaan idle dilakukan sebelum snapshot; undo tidak selalu
  membangun ulang grid (hanya jika jumlah layer/kolom berubah); durasi media yang diprobe
  diserap ke baseline agar tidak memenuhi riwayat undo.
- **State per-id dibersihkan saat ganti project**: thumbnail, `endedHandled_`,
  `videoSync_`, `nativePan_`, speed-history, virtual-input, event/thumb/update queue, dan
  hash scene. Clip id mulai dari 1 lagi, jadi state lama tidak boleh terbawa.
- **Bug yang ditemukan saat audit**: `New` tidak me-refresh grid; Open/New tidak mereset
  kolom aktif/antrean (launch lama bisa jalan di project baru); BPM/quantise tidak
  dipulihkan dan BPM tidak tersimpan; toolbar crossfader tidak mengikuti project; undo
  master langsung tertimpa tick; state per-clip tidak dibuang saat clip dihapus/diganti.
  Semua sudah diperbaiki.
- Verifikasi: build bersih, 345 assertion / 39 test case; soak 60 detik stabil (memori
  plateau), transform/undo/swap/audio/HTML tetap berfungsi.

## Rona Nodes (MVP)

Sumber native `rona_nodes` ("Nodes") menggabungkan graph visual dan audio dalam satu clip.

- **Model**: `src/core/node_graph.{h,cpp}` menyimpan graph sebagai JSON
  (`version`, `nodes`, `cables`) di `clip.source.settings.graph`. Metadata tipe node,
  default parameter, validasi port/tipe, deteksi cycle, dan urutan topologis ada di core;
  editor dan runtime memakai metadata yang sama.
- **Node visual**: Solid, Gradient, Noise, Shape, Image, Text, Hyper Cube, Particle Morph,
  Transform, Blend, Output. Renderer CPU memakai QPainter/QImage dan hasilnya di-upload ke
  tekstur OBS (`GS_BGRA`).
- **Node audio**: Oscillator, Noise, Filter, Envelope, LFO, Gain/Pan, Audio Output. Audio
  dirender per blok 1024 frame dan dikirim lewat `obs_source_output_audio`, sehingga ikut
  jalur monitoring/volume/pan OBS yang sama dengan sumber lain.
- **Editor**: klik dua kali clip di grid, atau tombol **Edit Nodes...** di inspector Clip, membuka jendela mengambang. Double-click pada judul clip tetap mengganti nama.
  Klik kanan untuk menambah node, drag node, tarik dari port output ke input, Delete untuk
  menghapus, dan panel kanan untuk parameter (float, pilihan, warna). Setiap perubahan
  langsung ditulis ke clip, dikirim sebagai `SourceUpdate`, dan me-refresh thumbnail.
- **Transport**: trigger/restart clip merestart graph; play/pause mengikuti transport clip.
  Waktu visual mengikuti jam audio saat audio aktif, jadi animasi dan suara tetap sinkron.
- **Undo/load**: graph ikut snapshot undo dan round-trip `.syntetika`. Undo/redo/Open/New
  menutup editor dan mengirim graph hasil restore ke sumber live.
- **Batasan MVP**: renderer visual masih CPU (graph berat bisa turun di bawah 60 fps),
  audio monofonik, belum ada MIDI/3D/VST/ISF/`.inf`, dan belum ada node mixer multi-output.
  Ini disengaja: fondasi graph, editor, persistensi, dan routing audio sudah jalan.
- **Verifikasi**: graph Solid dan graph campuran (Gradient + Noise + Blend + Shape +
  Transform) tampil di Preview/Composition; Oscillator 440 Hz melalui Filter/Audio Output
  terukur peak 0.400 dan ~445 Hz; edit warna lewat editor langsung mengubah preview;
  undo mengembalikan graph dan menutup editor. Build bersih, **370 assertion / 41 test case**.

## Parameter stream (pin node parameter ke Clip panel) - selesai

Parameter node bisa "di-pin" supaya muncul sebagai slider di panel Clip, sehingga bisa
diedit dan dimodulasi tanpa membuka Node Editor.

- **Pin**: setiap baris parameter di Node Editor punya titik kecil di kiri label. Klik
  untuk menampilkan/menyembunyikan parameter itu di Clip panel. Daftar pin disimpan di
  graph (`"exposed": [{"node": 1, "key": "size"}]`), ikut `.rona`, undo, dan round-trip.
  Referensi ke node/parameter yang sudah tidak ada dibuang saat load.
- **Clip panel**: section **Parameters** menampilkan setiap parameter yang di-pin dengan
  kontrol sesuai tipenya: Float -> `ModSlider` (dengan laci modulasi), Choice -> combo,
  Text -> field teks, Bool -> checkbox, Color -> tombol swatch yang membuka color picker.
  Hanya Float yang punya modulasi; tipe lain diedit langsung. Slider dikelompokkan per node dengan header kecil
  (nama node, mis. **Text**, **Particle Morph**) supaya asal parameter jelas tanpa
  mengulang nama node di setiap label; tooltip tiap slider menyebut node dan id-nya.
  Kalau ada dua node bertipe sama, header diberi id (mis. "Text 2"). Panel di-rebuild
  otomatis begitu daftar pin berubah dan sekali lagi saat jendela Node Editor ditutup,
  jadi slider langsung muncul tanpa perlu memilih ulang clip. Drag = ubah nilai dasar; nilai itu langsung ditulis
  ke node di graph. Laci modulasi tiap slider sama dengan slider lain: BPM sync, Timeline,
  Envelope, FFT, Dashboard, MIDI/OSC/DMX.
- **Modulasi**: config disimpan per parameter sebagai
  `Clip::modulation["param/<nodeId>:<key>"]`. Setiap tick, nilai efektif dihitung dengan
  `evaluateModulation` lalu dikirim ke source Nodes sebagai graph sementara (nilai dasar di
  project tidak ditimpa). Saat mode kembali ke Basic, slider menulis nilai dasar ke graph.
- **Batas**: hanya parameter Float yang bisa di-pin pada versi ini; input FFT masih
  di-stub 0 (mode FFT bisa dipilih tapi belum ada analyzer yang mengisi level), sedangkan
  BPM, Timeline, Envelope, Dashboard, dan kontrol eksternal sudah berfungsi.
- **Test**: exposed parameter round-trip, idempotensi, dan pemangkasan referensi stale.

## Hyper Cube (tesseract) - selesai

Node visual `hypercube` adalah port dari komponen TouchDesigner **hyperCube**
(`collection-master`): tesseract 16 titik dengan 24 quad, diputar di empat dimensi lalu
diproyeksikan ke layar.

- **Geometri**: 16 vertex `(?0.5, ?0.5, ?0.5, ?0.5)` dan 24 quad, sama dengan tabel
  `points`/`primitives` di file `.tox`. Edge diturunkan dari quad (32 rusuk unik).
- **Rotasi**: bidang 4D XW/YW/ZW (parameter Hyper X/Y/Z) plus rotasi 3D X/Y/Z, semuanya
  dianimasikan oleh `Speed` (BPM sync memakai beat project sebagai basis waktu).
- **Proyeksi**: perspektif 4D (`d / (d - w)`) lalu kamera 3D (`camZ / (camZ - z)`),
  dengan `Distance` dan `Scale` mengatur jarak kamera dan ukuran di frame.
- **Tampilan**: quad transparan (Face alpha) digambar belakang-depan, wireframe lebih
  terang dengan glow berlapis, opsi vertex dots, warna dan backdrop sendiri.
- **Parameter**: 3D X/Y/Z, Hyper X/Y/Z, Speed, Distance, Scale, Line width, Face alpha,
  Glow, Edges, Faces, Vertex dots, BPM sync, Color, Backdrop/alpha.
- **Contoh**: `library/projects/hypercube.rona` (Speed dan Glow sudah di-pin ke Clip panel).
- **Catatan**: jaringan TD aslinya berbasis SOP/CHOP (`points`/`primitives`, rotation
  chops, `chopto`, `datto`, wireframe/phong, render). Rona belum punya SOP/CHOP, jadi
  modul ini mereproduksi geometri dan matematikanya sebagai satu node native, bukan graph
  1:1 dari operator TD.

## Text (node teks) - fase 0-1 selesai

Node visual `text` menggambar teks beranimasi langsung di dalam graph, jadi bisa dirangkai
ke Blend, Transform, atau Particle Morph. Entri **Text** di panel Sources membuat clip
Nodes berisi node ini + Output, jadi teks bisa dipakai tanpa membuka Node Editor. Clip
lama dari sumber OBS Text tetap dimuat dan tetap berlabel "Text". Fase ini mencakup layout, isi, dan
gerakan; lapisan gaya (gradient, glow, extrude, tekstur) menyusul.

- **Parameter**: `Text`, `Font` (QFontComboBox), `Size` (px di 720p, ikut skala frame),
  `Weight`, `Tracking` (per mille em), `Leading`, `Align` (left/center/right), `Fill`,
  `Motion`, `Speed`, `Stagger`, `Amount`, `BPM sync`.
- **Motion**: `stagger` (huruf naik berurutan lalu bersih dan ulang), `typewriter`
  (per huruf + caret), `wave`, `jitter`, `marquee`, `flip`, `orbit`. `BPM sync` memakai
  beat project sebagai basis waktu, bukan detik.
- **Mesin**: `QTextLayout` untuk shaping/kerning, `QRawFont::pathForGlyph` untuk path tiap
  glyph, lalu path itu digambar ulang dengan transform per huruf. Layout di-cache per
  (teks, font, ukuran, tracking, leading, align), jadi biaya tiap frame hanya fill path.
- **Tipe parameter baru**: `NodeParamSpec::Type::Text` (string) dengan editor `QLineEdit`;
  klik kanan mengembalikan teks default. Font memakai combo font sistem.
- **Multi-baris**: layout mendukung `\n` (dari JSON/nanti editor multi-baris); field
  inspector saat ini satu baris.
- **Contoh**: `library/projects/text.rona` (teks RONA, motion stagger).
- **Performa**: 60 fps pada 960x540 dengan teks pendek (glyph cache aktif).

## Particle Morph (modul efek pasir) - selesai

Node visual `particle_morph` memecah satu gambar menjadi butiran pasir, menerbangkannya,
lalu menyusunnya kembali menjadi gambar kedua. Referensinya editor Particle Morph zlabz
("pictures that blow away"), termasuk parameter Gerakan/Perjalanan/Lapisan yang sama.

- **Sumber gambar**: node baru **Image** memuat file `.png/.jpg/.webp/.bmp/.gif` dari
  Inspector node ("Choose image..."). Mode `fit` = `cover`, `contain`, atau `stretch`.
  File di-cache dan otomatis dimuat ulang kalau ukuran/mtime-nya berubah. Kalau port `a`
  dan `b` tidak disambung, modul memakai target bawaan (donut -> bintang) supaya tetap
  bisa dipakai/dilihat tanpa gambar.
- **Cara kerja**: kedua gambar diambil sampelnya pada grid 2 px (hanya piksel yang cukup
  pekat), lalu setiap butiran dipasangkan ke titik terdekat di gambar tujuan memakai grid
  spasial 8 px (mode `nearest`) atau ke titik acak yang sudah diacak (mode `new_place`).
  Butiran bergerak dengan busur angin, parallax kedalaman, dan easing asimetris; siklus
  A -> B -> A berjalan terus (ping-pong) sehingga aman untuk loop VJ.
- **Gerakan**: `Blow strength` (kekuatan tiupan), `Kick speed` (kecepatan tendang/lepas),
  `Gather speed` (kecepatan kumpul), `Depth` (kedalaman z untuk ukuran/parallax),
  `Line angle` (arah tiupan + streak garis), plus `Particles`, `Grain size`, `Cycle speed`,
  `Glow`, `Seed`.
- **Perjalanan**: `nearest` = butiran pindah sependek mungkin (gambar tetap terbaca),
  `new_place` = butiran terbang ke posisi baru yang acak.
- **Lapisan**: `Trackers` (penanda bernomor + label `Z=`), `Hairline` (streak garis tipis),
  `Planes` (butiran digambar sebagai bidang kecil, bukan titik), `Lines` (garis penghubung
  antar penanda), `Ruler` (penggaris di tepi bawah), dan `Tracker density` (`sparse` /
  `dense`). Dua penanda dapat label `LAMP X=.. Y=.. Z=..` dengan glow, seperti referensi.
- **Warna**: `Tint` mengalikan warna butiran, `Backdrop` + `Backdrop alpha` mengisi latar.
- **Persistensi**: seluruh parameter ada di `graph.nodes[].params` dan path gambar di
  `graph.nodes[].data.path`; ikut `.rona`/`.syntetika`, undo, dan round-trip.
- **Performa**: renderer tetap CPU seperti node visual lain. Diukur di laptop uji
  (i5-10310U): 5000 butiran ~12-15 ms di 960x540 dan ~25-27 ms di 1280x720; 12000 butiran
  di 1280x720 ~30-36 ms. Tabel pasir di-cache selama gambarnya tidak berubah, jadi biaya
  tiap frame tinggal menggambar. Kalau butuh 60 fps di mesin kecil, turunkan resolusi
  source Nodes (mis. 960x540) atau `Particles`; set `RONA_NODES_DEBUG=1` untuk melihat
  waktu render per frame di stderr.
- **Contoh**: `library/projects/particle-morph.rona` (target bawaan, tanpa file eksternal).

## Layout panel dockable

Semua panel inspector dan browser sekarang berupa `QDockWidget` mandiri, bukan lagi tab di
dalam satu wadah:

- **Layer Control (deck bar, layer strips, cells, column headers), Monitors, Composition,
  Layer, Clip, Group, Sources, Effects, dan Files** semuanya `QDockWidget` mandiri dan bisa
  di-drag lewat title bar atau tab-nya, dipindah ke sisi mana pun, ditabung dengan panel
  lain, dijadikan jendela mengambang, atau ditutup.
- **View > Panels** berisi toggle untuk setiap panel; panel yang tertutup bisa dibuka lagi
  dari sana.
- **View > Reset layout** mengembalikan susunan pabrik: Layer Control di kiri, monitor dan
  browser di kanan, inspector di bawah Layer Control.
- Batas antar-area dock bisa di-drag untuk mengatur lebar/tinggi; kursor berubah saat
  berada di separator.
- Layout disimpan otomatis saat aplikasi ditutup ke
  `%APPDATA%/Rona/layout.ini` dan dipulihkan saat dibuka. Versi state dinaikkan ke 3, jadi
  file layout lama (sebelum semua panel dockable) diabaikan dan diganti susunan default.
- Tidak ada central widget tetap: area dock mengisi seluruh jendela, sehingga panel mana
  pun bisa mengambil posisi utama dan sisanya menyesuaikan.
- Di dalam **Layer Control**, bar deck (`Deck 1` dan tombol `+`) berada di bawah grid clip,
  mengikuti susunan deck di bagian bawah seperti Arena. Berpindah deck hanya mengganti grid
  yang tampil/diedit; clip yang sedang berjalan dari deck sebelumnya tetap diputar (video,
  audio, MIDI, node graph, dan mirror Resolume) sampai clip di deck terpilih di-trigger pada
  layer tersebut. Antrean quantise dari deck lama dibatalkan saat pindah deck; menghapus deck
  yang sedang memutar clip meng-eject layer tersebut, sedangkan clip dari deck lain tetap
  berjalan. Tinggi panel mengikuti jumlah layer
  (header + baris clip + deck); bila layer bertambah/berkurang panel ikut membesar/mengecil,
  jadi tidak ada ruang kosong antara baris layer dan deck.

## Preferences & audio device

Tahap pertama preference global sudah aktif.

- Tombol **Settings** di toolbar dan menu **Edit > Preferences...** (`Ctrl+,`) membuka
  dialog Preferences.
- **Audio**: pilih device output/monitoring OBS yang dipakai untuk mendengar Rona, tombol
  **Refresh**, dan **Test tone** (sine 440 Hz lewat bus AudioEngine). Perubahan device
  langsung berlaku; OBS me-reset monitor aktif sehingga bisa ada klik singkat.
- **Audio input**: pilih device input default yang dipakai source **Audio Input**. Ada opsi
  **System default** dan centang **Monitor audio inputs** yang default-nya mati untuk
  mencegah feedback mic ke speaker.
- Source **Audio Input** (`wasapi_input_capture`) ada di Sources browser dan membuat clip
  audio input memakai device dari preference. Monitoring-nya mengikuti centang di atas;
  audio tetap ditangkap walau monitoring dimatikan.
- Pilihan disimpan di `%APPDATA%/Rona/preferences.json` dan dipakai lagi saat aplikasi
  dibuka. Kalau device tersimpan tidak tersambung, dialog meminta memilih device lain dan
  startup kembali ke default.
- `RONA_MONITOR_DEVICE` masih menimpa preference untuk pengujian.
- Preference ini terpisah dari `layout.ini`: layout dock tetap diurus Qt, preference
  menyimpan hal machine-local.
- Tahap berikutnya di dialog yang sama: audio input device, MIDI device + mapping,
  content roots (media/HTML/Node patch/ISF), dan plugin paths.

## Node composition (MIDI Clip)

Tahap awal komposisi di dalam node editor:

- Node **Midi Clip** punya editor piano roll langsung di dalam kartu node. Node bisa
  diperbesar lewat grip kanan-bawah; grid menampilkan note, beat, dan velocity.
- Tombol **Import MIDI...** membaca file `.mid`/`.midi` format 0/1/2 (termasuk RIFF/RMID)
  dan menaruh note di grid project. Tempo map file diabaikan; note dipetakan ke beat dan
  dimainkan di BPM project. Panjang clip dibulatkan ke bar berikutnya.
- Klik grid kosong menambah note; klik note memilih/menggeser; klik kanan note menghapus;
  Delete menghapus note terpilih.
- Note disimpan di `node.data.notes` (`pitch`, `start`, `length`, `velocity`) dan ikut
  round-trip graph/project.
- Port output `midi` dan `audio` tersedia. Untuk sementara port `audio` memutar preview
  synth monofonik di dalam node, sehingga graph sudah bisa berbunyi tanpa node synth
  terpisah.
- Node **Synth**, **Audio Loop**, dan port MIDI siap di graph, tetapi renderer/warp dan
  MIDI Out belum diimplementasikan.
- Trigger clip mengaktifkan layer dan menyetel waktu Node source ke posisi project saat
  itu; komposisi tidak di-reset ke nol.
- Port MIDI Out dan MIDI Clock sudah tersedia sebagai node:
  - **MIDI Out** menerima note dari Midi Clip, device/channel per node, offset ms.
  - **MIDI Clock Out** mengirim 24 PPQN, Start/Stop/Continue, dan Song Position Pointer
    dari transport project. Hanya satu clock node yang aktif per device (runtime memilih
    yang pertama).
  - Device MIDI dipilih dari combo di panel node; daftarnya dari WinMM.
- Masih kurang: audio loop/warp, polyphony, dan sinkronisasi transport sample-accurate.

### Gaya slider Resolume

Semua slider RONA memakai bahasa visual Resolume (referensi: panel Clip Arena/Wire), bukan
OBS:

- **Slider bar** (QSlider dan ModSlider): track near-black `#141414` dengan sudut 4 px,
  segmen terisi abu gelap `#2C2C2C`, dan **marker mint 3 px** `#80FFD2` di posisi nilai.
  Tidak ada fill hijau penuh atau handle kotak abu-abu seperti OBS.
- **ModSlider** (parameter Clip: opacity, position, scale, rotation, speed, input virtual):
  bar 20 px dengan label di dalam bar, nilai abu-abu di kanan, tombol `-` / `+` untuk
  menaik-turunkan nilai (step 1 untuk rentang lebar, 0.01 untuk rentang 0..1), dan `R`
  untuk reset. Needle modulasi tetap tipis di atas marker base.
- **`ui::FlatSlider`** (subclass QSlider) membuat seluruh track bisa diklik dan langsung
  di-drag, seperti parameter bar Resolume; tidak perlu menangkap handle 3 px.
- **Palette**: panel bawah `#171717`, header section hijau gelap `#1E2B25` dengan teks
  terang dan tab terpilih hijau, teks utama `#D8D8D8`, nilai `#8E8E93`, tombol/field
  `#1E1E1E` dengan border `#2E2E2E`, dan aksen tunggal mint `#80FFD2` (marker slider,
  tab aktif, status).
- Berlaku ke seluruh slider: Master, Crossfader, scrub preview, transport clip,
  Opacity/V/A/M/Pan layer, volume/pan bus, serta semua parameter clip.
- **Semua header panel hijau bisa di-collapse**: Composition, Audio Buses, Layer, dan
  section-section di tab Clip (Source, Video, Audio, Transport, Transform, Virtual Input).
  Klik header untuk menutup/membuka isi; status section Clip diingat selama sesi. Header
  Layer tetap bisa diklik walau tidak ada layer terpilih (hanya kontrol di dalamnya yang
  disable).
- Screenshot: `docs/ref/states/clip-sliders.png`, `layer-panel.png`, `audio-buses.png`.

## Website code mode (CodePen-style) - selesai

Sumber **Website** bisa memuat halaman yang ditulis langsung di project: tiga editor
(HTML, CSS, JS) tanpa file sementara, ditambah tab **URL / File** yang lama. Dialog
dibuka dari Source > **Settings** pada clip Website.

- **Penyajian**: halaman dibangun `core::buildCodeDocument` lalu disajikan dari memori
  oleh server HTTP lokal Rona di `/code/<token>?v=<versi>`. JS-nya disajikan sebagai file
  sendiri di `/code/<token>/script.js?v=<versi>`, sehingga error di console melaporkan
  nomor baris yang sama dengan editor JS (bukan nomor baris dokumen penuh). Tidak ada file
  di disk (folder cache/sandbox tidak dipakai). `syncCodePages()` mendaftarkan semua
  halaman kode setelah project dimuat dan setelah clip dibuat, jadi clip langsung punya
  URL saat di-trigger.
- **Editor**: `ui::CodeEditor` (QPlainTextEdit) dengan gutter nomor baris, highlight
  HTML/CSS/JS sederhana, Tab = dua spasi, Shift+Tab mengurangi indentasi, Ctrl+Enter =
  Run, dan scroll selalu mulai di kiri-atas. Tiga editor berbagi splitter horizontal.
- **Live**: checkbox **Live** menerapkan perubahan 450 ms setelah mengetik berhenti.
  Setiap apply menaikkan `code_version`; URL memakai `?v=` baru sehingga obs-browser
  benar-benar memuat ulang halaman. **Run** memaksa reload, **Open in browser** membuka
  URL yang sama di browser sistem, **Reset template** mengembalikan contoh bawaan.
- **Console**: skrip kecil disuntikkan sebelum `</head>` (jadi sudah aktif sebelum skrip
  halaman berjalan) yang membungkus `console.log/warn/error` dan `window.onerror`, lalu
  POST ke `/log/<token>`. Dialog mem-poll daftar itu (400 ms), menampilkannya di panel
  Consol di bawah editor, dan tombol **Clear** mengosongkannya. Baris error menyertakan
  berkas dan nomor baris halaman.
- **Data project**: `settings.mode = "code"`, `settings.code = {html, css, js}`,
  `settings.code_token`, `settings.code_version`. `settings.url` selalu ditulis ulang ke
  URL server saat halaman didaftarkan. Kalau URL di tab URL/File diubah, `mode` kembali
  ke `"url"` supaya halaman eksternal tidak tertimpa kode tersimpan.
- **Builder**: fragmen HTML dibungkus dokumen minimal (body transparan, tanpa margin,
  `overflow:hidden`) agar clip bisa ditumpuk; dokumen penuh (`<!doctype`/`<html`)
  mempertahankan head/body-nya dan hanya menerima `<style>` di akhir head serta
  `<script>` sebelum `</body>`. String `</script>` di dalam JS di-escape agar tidak
  menutup blok skrip.
- **Batas**: ini editor kode, bukan CodePen penuh (tidak ada preprocessor SASS/Babel,
  panel tab terpisah, atau share online). CSS halaman di-inject apa adanya.
- **Test**: `tests/core_model_test.cpp` menguji pembungkusan fragmen, injeksi ke dokumen
  penuh, dan escape `</script>`.
- **Contoh**: `library/projects/website-code.rona` (jam besar + `console.log`).

## Source browser: family, preset, video sources - selesai

Tab Sources kini memakai model **family -> preset**, sama seperti browser source Resolume:
satu family adalah satu engine generator, preset hanya mengganti nilai parameternya.

- **Tree**: section VIDEO SOURCES / CAPTURE DEVICES / OTHER SOURCES / MY SOURCES, dengan
  panah buka-tutup per family. Dobel-klik baris family memakai preset default; baris anak
  memakai preset tersebut. Drag memakai format mime `kSourceMimeType` yang sudah ada
  (token `family:<id>/<preset>`), jadi ClipCell tidak berubah.
- **Search**: field di atas tree memfilter nama family dan preset, serta membuka family
  yang cocok.
- **Family native** (engine `nodes`): Solid Color, Gradient, Checker, Lines, Rings, Spiral,
  Test Card, Strobe, Static, Text. Masing-masing punya 3 preset (mis. Lines: 45 Degree Pan,
  Neon Up, Dense; Strobe: Quarter Note, Half Beat, Invert).
- **Preset user (MY SOURCES)**: tombol **Save as preset...** di panel Clip (Nodes), di
  section Website mode kode, atau menu klik kanan clip. Yang disimpan hanya isi source:
  graph node utuh, atau `code {html,css,js}` + setting halaman. Field runtime (token, URL
  server, `code_version`, `local_file`) dibuang sehingga preset portabel. Nama sama akan
  menawarkan overwrite. Klik kanan item: Add to selected layer, Rename, Delete.
  File: `%APPDATA%\Rona\presets\<slug>-<key>.json` (format `rona-source-preset`, versi 1);
  `RONA_PRESETS_DIR` bisa menimpa lokasi untuk tes. Preset disalin ke clip saat dipakai,
  jadi project tetap self-contained.
- **Node baru**:
  - `checker`: color A/B, cells, offset, scroll.
  - `testcard`: color bars, grid, lingkaran, label resolusi; hasil di-cache per ukuran +
    opsi, jadi tidak digambar ulang tiap frame.
  - `pattern`: mode lines/rings/spiral, color, count, thickness, angle, rotation, spacing,
    backdrop alpha.
  - `strobe`: warna, background, beats per flash, duty, softness, invert; fase dari beat
    project sehingga sync BPM.
- **Resolusi mengikuti canvas**: semua source yang merender gambarnya sendiri
  (`rona_nodes`, `rona_text`, `browser_source`, `color_source`) memakai resolusi
  composition, bukan 720p tetap. Ukuran disinkronkan saat project dimuat, saat clip dibuat,
  dan saat canvas diubah (`setCanvasSize`); render juga memaksa lewat
  `core::applyCanvasSize` di `takeView`/`takeProgramView`, jadi clip lama atau hasil paste
  tetap 1:1 tanpa upscale. Source file (video/gambar) tidak diubah: tetap mengandalkan fit
  transform. Contoh `video-sources.rona` menyimpan clip di 1280x720 dengan canvas
  1920x1080; saat dibuka Clip panel menunjukkan 1920x1080 dan tidak ada penskalaan.
  Konsekuensi: biaya node naik mengikuti piksel (1080p sekitar 2.25x 720p).
- **Contoh**: `library/projects/video-sources.rona` (satu layer, empat kolom: Lines, Checker,
  Test Card, Strobe; canvas 1920x1080).
- **Performa terukur** (1280x720, satu clip, i5-10310U): semua sumber node memakai
  ~100-115% satu core (Solid 103%, Lines 114%, Checker 114%, Test Card 101%; baseline UI
  kosong 12-21%), jadi biayanya berasal dari render frame penuh + upload QImage, bukan dari
  isi gambar. Waktu render per node setelah optimasi: pattern 1.5-3 ms, checker 1.6-1.9 ms,
  test card 1.9-3.1 ms. Sebelum optimasi, garis tebal ber-antialiasing memakan 22-43 ms
  (output turun ke ~11 fps); sekarang garis tebal digambar tanpa AA (AA hanya untuk
  hairline) sehingga kembali ke 60 fps. `RONA_NODES_DEBUG=1` mencetak node yang >1.5 ms.
  Jalur GPU untuk node tetap pekerjaan terpisah.
- **Belum**: bridge parameter/BPM/FFT untuk halaman HTML dan family WebGL (Abstract Field,
  Feedback, gLTF, Meteaballs, dll). Itu fase berikutnya; family native dipilih lebih dulu
  karena bisa dibuat tanpa CEF.

## Effects panel dan clip effects - selesai (fase 1)

Tab **Effects** kini berisi browser efek dan setiap clip punya rantai efek di panel Clip.

- **Engine**: filter OBS privat `rona_fx` (GPU shader) ditempel ke source clip. Satu shader
  dengan `fx_kind`, parameter `p0..p7`, `time`, `texel`, dan `mix`. Efek menerapkan input ->
  output dan mencampur dengan `Mix`, jadi bypass/mix konsisten di semua jenis. Efek berjalan
  **sebelum** filter opacity/channel ("Rona Look") supaya opacity tetap final.
- **Sinkronisasi**: `syncClipEffects(source, clip.effects)` dipanggil tiap frame pada jalur
  output dan preview. Rantai hanya dibuat/diubah saat struktur atau nilainya berubah;
  perubahan slider hanya meng-update filter yang sudah ada. `RONA_FX_DEBUG=1` mencetak
  status render tiap 120 frame.
- **Browser**: section VIDEO EFFECTS, family bisa dibuka untuk preset (Blur -> Tight/Soft/
  Wide, Bright.Contrast -> Punchy/Mono/Faded, dst), kotak **Search effects**, tombol **+**.
  Dobel-klik menambahkan ke clip yang sedang dipilih (Layer/Column di grid).
- **Rantai di Clip panel**: section **Effects** menampilkan jumlah efek dan kartu per efek:
  checkbox bypass, tombol naik/turun/remove, slider parameter, dan **Mix**.
  Tombol **Add effect...** membuka tab Effects. Semua edit lewat `updateClipProps`, jadi
  tidak me-restart media dan langsung terlihat di preview/output; undo mengikuti snapshot
  yang sudah ada.
- **Efek gelombang pertama**: Bright.Contrast (brightness/contrast/saturation/hue), Blur,
  Bloom, Delay RGB, Displace (ripple/waves/glitch), Colorize (warm/cold/duotone).
- **Data**: memakai `Clip::effects` yang sudah ada (`kind`, `enabled`, `params`, `mix`) dan
  tersimpan di `.rona` tanpa perubahan format. Registry ada di
  `core/effect_catalog.*`; renderer di `render/effect_filter.*`.
- **Batas fase ini**: baru scope **clip**. Efek layer/group/composition, preset efek user,
  drag efek ke clip/layer, dan modulasi parameter efek (BPM/FFT) belum; efek Depth*/
  Background Removal butuh model depth/segmentasi dan ditunda.
- **Contoh**: `library/projects/effects.rona` (satu layer, enam kolom: Color Punch, Blur Wide,
  Bloom Subtle, Displace, Delay RGB, Colorize).

## Efek layer dan composition - selesai (fase 2)

Selain clip, efek kini tersedia untuk **layer** dan **composition**, dengan UI di panel
masing-masing.

- **Composition effects**: pass GPU terakhir setelah canvas selesai dikomposisi.
  `applyEffectChain` memakai dua texrender ping-pong dan shader yang sama dengan filter clip;
  hasilnya disimpan sebagai `canvasOutput`/`programOutput` untuk cache satu frame. Snapshot
  Studio memakai `program.comp.effects`, Live memakai komposisi live.
- **Layer effects**: diterapkan setelah rantai clip pada source clip yang sedang aktif di
  layer itu (rantai gabungan clip + layer di `syncClipEffects`). Efek layer tetap ada saat
  clip diganti, dan ikut ke semua clip di layer tersebut. Batasan: selama crossfade, efek
  layer berjalan pada masing-masing clip sebelum di-blend, bukan pada hasil gabungan.
- **UI**: section **Effects** di panel Layer dan Composition memakai widget yang sama
  dengan clip (bypass, urutan, hapus, slider, Mix). Tombol **Add effect...** menetapkan
  target penambahan; label di tab Effects menunjukkan "Adds to: selected clip / selected
  layer / composition". Composition stack di-refresh setelah project dimuat.
- **Data**: memakai `Layer::effects` dan `Composition::effects` yang sudah ada; tidak ada
  perubahan format `.rona`.
- **Contoh**: `library/projects/effect-scopes.rona` (clip Blur + layer mono + composition Bloom/
  Colorize).
- **Belum**: efek pada layer group, drag efek ke header layer/clip, preset efek user, dan
  modulasi parameter efek.

## Resolume UI pass: panel, section, effect header - selesai

Referensi: Resolume Arena 7.28 (screenshot Composition/Layer/Clip). Metrik dan warna
dipusatkan di `src/rona/ui/resolume_theme.h` supaya semua panel memakai angka yang sama.

- **Panel header (tab)**: tinggi 26 px, background `#171717`, teks 11 px semibold
  `#C9C9C9`, border kanan `#262626`, tab aktif `#1D1D1D`. Tab didistribusikan selebar
  panel (`setExpanding(true)`, elide dimatikan), jadi judul panel membagi lebar seperti
  header Composition/Layer/Clip di Resolume.
- **Section header** (Composition, Source, Effects, Layer, Video, ...): tinggi 22 px,
  hijau gelap `#1E3A2E`, teks hijau terang `#A9D6BE`, border `#2C4C3C`, hover `#254838`.
- **Effect header**: hijau lebih terang `#3C7457` dengan teks hampir hitam `#07120C`,
  tinggi 22 px, dan tombol **B / P / X** 18x18 di kanan:
  - B = bypass (header meredup `#2A3A31` saat bypass),
  - P = menu preset efek (Tight/Soft/Wide, dst. dari registry),
  - X = hapus.
  Reorder pindah ke context menu header (Move up / Move down) agar header tetap ringkas
  seperti referensi.
- **Parameter row**: tinggi 20 px, urutan label (78 px) - nilai (42 px) - tombol `-` `+`
  (16x16) - slider, dengan teks 10 px `#8E8E93` / `#B8C0C4`. `-`/`+` melangkah 1/100
  rentang dan meng-update slider + nilai.
- **Empty effect stack**: teks tengah "Drop effect or mask. Double click to search."
  (`#5E5E5E`); dobel-klik membuka tab Effects, sama seperti placeholder Resolume.
- **Stack clip/layer/composition kini satu widget** (`buildEffectScopeStack`), jadi warna,
  ukuran, dan perilaku ketiganya identik.
- **Batas**: font tetap Segoe UI (Resolume memakai font sendiri), ikon search/gear di
  header panel belum ditambahkan, dan panel masih berupa dock tab (bukan tiga kolom tetap
  seperti layout Resolume).

## Monitor dipisah: Preview dan Composition - selesai

Dulu kedua monitor berada dalam satu dock "Monitors". Sekarang masing-masing punya panel
sendiri sehingga bisa dipindah, di-float, atau ditab secara independen.

- **Preview Monitor** (`previewDock`, objectName `previewDock`): header sendiri, image
  preview, dan footer berisi Apply Transform, Live/Studio, serta Fit. Strip timeline/scrub
  di bawah gambar dihapus; scrub tetap tersedia di transport Clip panel.
- **Composition Monitor** (`programDock`, objectName `programDock`): header sendiri, image
  composition/program, dan footer berisi label COMPOSITION + resolusi + fps.
- **Layout default**: kolom kanan dibagi vertikal Preview / Composition / Sources
  (Sources/Effects/Files tetap bertab di bawah). Ukuran awal 330/330/220 px.
- **Layout tersimpan**: versi state dinaikkan ke 5, jadi layout lama (yang hanya mengenal
  `monitorsDock`) otomatis diganti susunan baru sekali.
- **View ? Panels**: entri "Preview Monitor" dan "Composition Monitor" terpisah; float hook
  `RONA_DOCK_FLOAT` menerima `preview`, `program`, dan `monitors` (alias preview).
- **Header ganda dihapus**: baris judul di dalam panel (yang dulu "Preview Monitor" /
  "Composition Monitor") dihilangkan; judul dock adalah header panel, seperti Resolume.
  Apply Transform pindah ke footer preview, fps pindah ke footer composition.
- **Perbaikan deteksi tab**: `refreshDockHeaders` kini memakai `tabifiedDockWidgets()` bukan
  mencocokkan teks tab, sehingga tab "Composition" di kiri tidak lagi membuat panel
  Composition Monitor kehilangan title bar.

## Zoom monitor dengan scroll - selesai

- **Scroll di atas Preview atau Composition Monitor** memperbesar/memperkecil tampilan
  kanvas (0.1x - 10x). Titik di bawah kursor tetap di tempat (zoom ke arah kursor), di atas
  mode Fit/Fill/1:1/Stretch yang sedang aktif; komposisi tidak berubah, hanya cara monitor
  menampilkannya.
- **Middle-drag** menggeser (pan) tampilan monitor di atas zoom; kursor berubah menjadi
  tangan saat drag. Klik kanan tidak berubah.
- **Klik kanan tetap menu yang lama** (Fit, Fill, 1:1 pixels, Stretch) dan sekarang punya
  tambahan **Reset zoom/pan (100%) ? now N%**; item disabled saat zoom 100% dan pan 0.
- **Swap chain monitor** dibuat ulang setelah layout selesai (`restartDisplay` pada 0 ms dan
  400 ms) dan tidak lagi di-disable saat widget disembunyikan. Sebelumnya display lama bisa
  memakai ukuran window sebelumnya sehingga gambar meleset/blank setelah dock dipindah.
- Mengganti mode fit (tombol Fit di footer atau menu) mereset zoom ke 100%.
- Zoom ikut dipakai untuk hit-testing transform (`mapToComposition` memakai `canvasRegion`),
  jadi gizmo dan pointer tetap sinkron saat diperbesar.
- Jendela Interactive tetap meneruskan scroll ke halaman (PreviewDisplay hanya zoom bila
  tidak punya interaction source, dan InteractWindow-lah yang memasangnya).

## Live dan Studio bisa aktif bersamaan (live edit) - selesai

Dulu tombol Live dan Studio saling mengunci. Sekarang keduanya independen:

- **Live** = program mengikuti komposisi live (tanpa snapshot).
- **Studio** = preview menampilkan selection clip + gizmo transform untuk editing.
- **Live + Studio** = live edit: preview dipakai untuk mengedit clip terpilih, sedangkan
  program tetap menampilkan output live dan ikut berubah saat parameter diedit.
- **Studio saja** (Live off): program membeku pada snapshot terakhir (`takeProgram`) dan
  tombol **Take**/Ctrl+Enter serta **Apply Transform** aktif.
- **Live saja**: perilaku lama; preview menampilkan komposisi (atau selection bila ada clip
  yang di-preview).
- **Aturan**: mematikan Studio saat Live off otomatis menyalakan Live, dan mematikan Live
  saat Studio off otomatis menyalakan Studio, jadi program selalu punya sumber yang jelas.
- Label program memakai `liveMode_`: "COMPOSITION" saat live, "PROGRAM" saat snapshot.
  Audio mengikuti program snapshot hanya saat Live off (`mix_.studioMode = !liveMode_`).
- Test hook: `RONA_STUDIO_ON` memasang Studio + Live off (mode studio klasik),
  `RONA_STUDIO_OFF` kembali ke live.

## Fit/Fill/1:1/Stretch menjadi resize clip di Preview Monitor - selesai

- Menu klik kanan **Preview Monitor** dan tombol fit di footer kini mengubah **resize mode
  clip yang sedang di-preview**, bukan cara monitor menampilkan kanvas:
  - Fit -> `resize_mode = 1`
  - Fill -> `resize_mode = 0`
  - 1:1 -> `resize_mode = 3` (Original)
  - Stretch -> `resize_mode = 2`
- Tombol footer menampilkan mode clip saat ini dan berputar Fit -> Fill -> 1:1 -> Stretch ->
  Fit. Status bar menampilkan "Clip resize: ..." setiap perubahan.
- Item menu diberi tanda centang sesuai mode clip; perubahan langsung terlihat di preview
  dan (saat Live) di Composition Monitor.
- **Composition Monitor tidak menyentuh clip dan tidak punya menu Fit/Fill lagi**: klik
  kanan di sana hanya berisi Reset zoom/pan untuk view monitor; wheel dan middle-drag tetap
  zoom/pan tampilan. Item Fit/Fill/1:1/Stretch hanya muncul di Preview Monitor dan selalu
  berarti resize clip.
- Reset zoom/pan tetap ada di menu preview untuk view monitor, terpisah dari resize clip.
- Tombol fit footer hanya aktif bila ada clip yang bisa di-resize (preview clip atau sel
  yang dipilih).
- Memilih Fit/Fill/1:1/Stretch juga mengosongkan **Resize box** clip (`width/height = 0`),
  mereset **scale gizmo** ke 100%, dan **mengembalikan posisi/anchor ke tengah canvas**
  (`pos_x/pos_y = 0`, base modulasi transform ikut disetel). Tanpa itu, resize manual lewat
  gizmo (yang menulis scale dan posisi, bukan box) membuat clip tetap besar/bergeser
  setelah memilih Fit ? tidak mengikuti canvas.
- Mode fit dihitung dari ukuran canvas saat ini (`compW x compH`) setiap frame, jadi ketika
  resolusi komposisi berubah, clip Fit/Fill/Stretch/1:1 langsung menyesuaikan.
- Untuk source yang resolusinya sama dengan komposisi (mis. node source yang mengikuti
  canvas), Fit/Fill/Stretch/1:1 memang identik secara matematis; perbedaannya baru terlihat
  pada media/gambar dengan aspek atau resolusi berbeda.

### Koreksi: menu preview vs composition

Sebelumnya kedua monitor masih menampilkan menu Fit/Fill/1:1/Stretch. Di Preview menu itu
berarti resize clip, tetapi di Composition Monitor masih berarti mode tampilan, sehingga
terlihat seperti "fit/fill bekerja sebagai zoom di composition". Sekarang menu Composition
Monitor tidak lagi berisi mode tampilan sama sekali (hanya Reset zoom/pan), dan menu Preview
diberi section **Clip resize** dengan label eksplisit (Fit contain / Fill cover / 1:1
original / Stretch canvas). Perubahan resize clip memang mengubah isi composition (karena
clip itu bagian dari komposisi), tetapi tidak pernah mengubah mode/zoom view Composition
Monitor. Target clip juga dicari lewat id `mix_.preview.clip`, bukan hanya sel yang terakhir
diklik, dan Resize box dikosongkan agar mode benar-benar berlaku.

## Audio ikut berganti saat clip di layer diganti - selesai

Sebelumnya video clip di layer berganti, tetapi audio clip lama tetap terdengar. Penyebabnya:
source OBS clip lama tetap tersimpan di cache `videos` dan masih dimonitor; melepas scene
item hanya menghentikan visual, bukan monitoring audio source yang di-cache.

- **`gateNativeAudio()`** dipanggil setiap update setelah `syncAudioEngine()`. Ia menghitung
  id clip yang aktif di output (komposisi live, atau snapshot program saat Studio) dan
  membandingkannya dengan set sebelumnya.
- Clip yang **hilang dari output** dipanggil `render::silenceClip(id)`: mute source native
  dan set volume 0 tanpa menyentuh video/decoder. `audio.log` mencatat
  `native silenced clip=<id>`.
- Saat clip itu aktif lagi, tick audio yang sudah ada meng-unmute dan mengembalikan volume
  sesuai layer gain, jadi tidak ada keadaan mute permanen.
- Voice stretcher untuk clip lama sudah dibuang oleh `AudioEngine::setScene`; gate ini
  menutup jalur audio native (ffmpeg/media, kamera, browser) yang tidak lewat stretcher.
- Contoh uji: dua clip video di satu layer, trigger kolom 1 lalu kolom 2 ? log berubah dari
  `out clip=1` ke `native silenced clip=1` + `out clip=2`.

## Files tab gaya Resolume - selesai

Tab **Files** tidak lagi memakai sidebar Favorites + grid thumbnail. Tampilannya mengikuti
browser file Resolume:

- **Bar atas**: tombol panah atas (parent folder), field path, tombol dropdown (favourites +
  10 folder terakhir + Media folder), tombol hati (favourite folder aktif), dan tombol
  list/grid. Hati berwarna mint saat folder aktif ada di favourites.
- **Baris pencarian** penuh dengan ikon kaca pembesar di kiri; filter tetap "media only"
  (disembunyikan dari UI, bisa dikembalikan lewat kode bila perlu).
- **Daftar**: `QListView` mode list default (bukan ikon grid), baris 26 px, latar `#0B0B0B`,
  teks 11 px, hover `#1A1A1A`, seleksi hijau `#233B33`. Folder memakai glyph segitiga
  `?` + ikon folder monokrom; file memakai ikon dokumen monokrom (bukan ikon sistem
  berwarna).
- **Ikon**: folder/file digambar sendiri lewat `FileFilterProxy::data(DecorationRole)`
  supaya warnanya konsisten dengan tema.
- Favourites sidebar lama tetap hidup secara internal (untuk helper favourite/context
  menu), tetapi tidak ditampilkan; aksesnya lewat tombol hati dan dropdown path.
- Drag file ke cell dan dobel-klik untuk menambah tetap sama.

## Optimasi: cache frame statis source Node - selesai

- `graphIsStaticVisual()` mendeteksi graph yang tidak bergantung waktu: Solid, Gradient,
  Shape, Test Card, Image, Blend/Transform/Output, Checker/Pattern/Noise dengan speed 0,
  Text dengan motion "none", dan Hyper Cube dengan speed 0 tanpa BPM sync.
- Source menandai `frameDirty` saat graph/settings berubah. `nodeTick` melewati
  `renderVisual` bila frame statis sudah ada dan ukurannya sama; `nodeRender` melewati
  `gs_texture_set_image` bila tekstur belum berubah.
- Graph animasi (Particle Morph, Strobe, Lines dengan speed, Text motion, Noise speed)
  tidak terpengaruh dan tetap render tiap tick.
- Hasil: Test Card 101% ? 77% satu core; Test Card + 6 efek 184% ? 86%; Lines tetap
  ~119%. Test: 1082 assertions / 56 test cases lulus.

## P0: composition effects hitam + monitor/audio robustness - selesai

- **Composition effects hitam/terpotong**: pass efek manual mewarisi projection, matrix, dan
  blend state dari filter chain source (clip/layer effects). `applyEffectChain` sekarang
  mem-push ortho/matrix identity/blend-off sebelum menggambar dan mem-pop semuanya setelah
  pass, jadi hasil selalu full-frame. Kasus "clip+layer effects + composition effects"
  (sebelumnya hitam dengan strip di kanan) kini tampil penuh.
- **Monitor swap chain**: dibuat ulang saat `WinIdChange`, saat dock berpindah/float, saat
  dock tampil, setelah layout awal, dan sekali lagi 600 ms setelah startup. `showEvent`
  juga me-resize display ke ukuran view saat itu.
- **Audio**: `silenceClip` dipanggil saat `forgetClipState` (clear/remove), `ejectLayer`,
  dan event media error; gate per-tick tetap menutup clear/eject/ended lain.
- Verifikasi: `effect-scopes.rona` menampilkan composition penuh (biru) pada 56 fps;
  tes 1082 assertions / 56 test cases lulus.

## Thumbnail clip gaya Resolume + perbaikan beban UI - selesai

- Thumbnail clip sekarang **still**: capture sekali saat clip pertama tampil (setelah
  sumber punya frame, delay ~0.15 s agar tidak menyimpan frame hitam), tanpa refresh timer.
  Renderer tidak lagi melakukan readback 160x90 tiap 1-5 detik.
- Klik kanan clip -> **Thumbnail** -> **Update Thumbnail** (capture dari source berjalan,
  juga untuk clip yang tidak sedang live) atau **Custom Thumbnail...** (file gambar,
  dipotong 16:9 160x90).
- Thumbnail disimpan sebagai `thumbnails/<clip id>.png` di dalam package `.rona`
  (`saveProject`/`loadProject` menerima `ThumbnailMap` opsional) dan dipulihkan saat proyek
  dibuka; renderer diberi tahu lewat `knownThumbs` agar tidak capture ulang.
- Perbaikan performa UI: `refreshDockHeaders` hanya men-style judul dock sekali, memindai
  QTabBar sekali per pass, dan timer-nya di-debounce 250 ms; status bar dibatasi 10 Hz dan
  hanya di-set saat teks berubah. Penyebab beban 73% core pada komposisi kosong.
- Hasil ukur 720p satu core: kosong 75% -> 14%; Test Card statis 100% -> 14%; Lines
  152% -> 46%; effect-scopes 177% -> 49%. Test: 1102 assertions / 58 test cases lulus.

## Clip panel gaya Resolume - selesai

- Panel Clip untuk clip media sekarang mengikuti layout Resolume:
  - Strip atas: nama clip (bisa diedit), still clip, tombol cari sumber, dan menu gear
    (Expand all / Collapse all / Reset clip panel layout).
  - **Transport**: pilihan Timeline/BPM/Manual di header, timecode, trim bar (scrub, In/Out,
    cue), tombol reverse/pause/play/restart/eject, Speed (slider + -/+), Duration dengan
    tombol /2 dan x2.
  - **Cue Points**: enam slot tetap seperti Resolume. Tiap slot punya tombol cue pendek
    (berwarna saat berisi cue) dan tombol trigger cue yang lebih panjang di sebelahnya.
    Klik cue kosong = simpan cue di playhead; klik cue berwarna = lompat ke cue; klik
    trigger = trigger clip dari cue itu (seek + play, clip ikut di-trigger bila belum
    live); klik kanan cue = hapus.
  - **Transition**: Blend Mode dan Duration (0 s, -/+, /2, x2) dengan checkbox Layer
    Determined (transition_secs = -1).
  - **Audio card** (ungu): waveform, nama file, decoder 48 kHz stereo, durasi + BPM,
    tombol tutup = mute; baris Volume (dB) dan Pan. Volume/pan clip sudah dipakai oleh
    core::layerGain() untuk jalur native maupun stretcher.
  - **Video card** (hijau): still, metadata resolusi, tombol R/G/B (clip.channels), tombol
    **fit diagonal** (reset ke mode Fit: box 0, scale 100%, posisi/anchor tengah), tombol
    tutup = bypass video (opacity), Opacity (dengan modulasi), Width, Height, Blend Mode.
  - **Transform**: Position X/Y, Scale, Rotation (semuanya ModSlider dengan drawer
    modulasi) plus Anchor 3x3 dan tombol P untuk reset.
  - **Advanced** (terlipat default): play mode, beat loop, resize, stretch, beats, pitch,
    A/V offset, flip H/V. Ini mempertahankan kontrol panel lama tanpa mengganggu tampilan.
- Section dan card bisa dilipat; state disimpan di layout sesi. Saat semua dilipat, panel
  menampilkan header saja dan hint "Drop audio, video, mask, source or effect..."
- Clip efek tidak lagi ditampilkan inline di panel Clip (sesuai Resolume); efek clip tetap
  di panel Effects dengan scope Clip. Inspector generik untuk source non-media tidak
  berubah.
- Panel media di-refresh sekali saat durasi media terprobe dan saat thumbnail pertama
  datang, supaya baris Duration dan kartu tidak menampilkan placeholder 1 detik.
- Thumbnail video yang frame awalnya masih hitam dicoba ulang beberapa kali (maks 8) alih-
  alih disimpan sebagai still hitam.
- Verifikasi visual: video test-media 720p menampilkan Transport, Cue Points, Transition,
  Audio card, Video card, Transform; state terlipat menampilkan seluruh header + hint.
  Test: 1102 assertions / 58 test cases lulus.

## Dashboard Controller (in-app panel + browser editor) - selesai

Sistem Dashboard Controller terdiri dari core model, panel in-app, engine MIDI/trigger,
performance mode, dan Dashboard Editor berbasis browser lokal.

- **Core & persistensi** (`core/dashboard.{h,cpp}`, `core/model.{h,cpp}`): `DashboardConfig`
  berisi beberapa `DashboardLayout` bernama (default `Performance`), kontrol tipe
  `rotary`, `fader_x`, `fader_y`, `matrix_button`, `piano`, `DashboardMidiMapping`,
  `DashboardGroupBinding` (target + min/max + curve), `DashboardMatrixTarget`
  (`layer, column, clip_id`), dan `DashboardPianoSettings`. Semua kontrol (Rotary, Fader X,
  Fader Y, Matrix Button) punya grid `rows` × `cols` (1x1 default; mis. 2x3 rotary atau
  2x4 matrix) dengan `cells` row-major. Tiap cell punya label; Matrix cell punya daftar
  target clip; Rotary/Fader cell punya `value`, `bindings` group slider, dan mapping MIDI
  sendiri. Data legacy `actions`/field control-level otomatis dimigrasikan ke cell
  pertama. Setiap kontrol juga punya `hide_label` untuk kompatibilitas data lama.
  Kontrol kini dirender frameless tanpa label bawaan/frame kartu; label dibuat lewat
  modul **Text** terpisah (`type: "text"`, field `text`, `font_size`, `text_align`
  left/center/right, `bold`, warna) yang bisa diletakkan bebas untuk judul/label/catatan.
  Tersimpan di `visuals/composition.json` pada key `dashboard_panel`; project
  lama otomatis mendapat layout default. Normalisasi memperbaiki id duplikat/range,
  ukuran cell (`rows × cols`), dan active layout invalid.
- **Panel in-app** (`ui/dashboard_panel.{h,cpp}`, dock `Dashboard` di
  `ui/main_window.cpp`): toolbar layout selector + status MIDI + tombol Edit in Browser
  dan Performance Mode; canvas interaktif dengan Rotary, Fader X, Fader Y, Matrix Button,
  dan Piano Monitor. Kontrol bisa di-drag/double-click reset; MIDI Learn/Clear mapping
  lewat klik kanan.
- **Engine** (`ui/main_window.cpp`): `pollDashboardMidi()` membaca `MidiInput` dengan
  cursor sendiri untuk MIDI CC/Note (filter device/channel/nomor/invert) dan piano notes;
  `handleDashboardControlValue()` menerapkan Group Slider binding ke target
  Composition/Layer/Clip/effect/transform/macro; `triggerCells()` menjalankan beberapa
  target clip sekaligus dalam satu transaksi (satu refresh, satu update Program saat
  Studio, menghormati quantise/beat snap). Untuk Matrix Button, tombol cell punya target
  sendiri; nomor MIDI yang berurutan dipetakan ke cell row-major mulai dari nomor mapping
  (mis. Note 60..67 untuk grid 2x4). Rotary/Fader grid memakai nilai runtime per cell
  (`dashboardCellKey = control.id * 256 + cellIndex`), binding dan MIDI mapping per cell;
  nilai live dikirim dengan key per-cell ke editor. Klik kanan Matrix Button (cell mana
  pun) di panel RONA menampilkan menu konteks dengan aksi **Capture Active Clips** untuk
  mengganti target cell tersebut dengan semua layer di Layer Control (layer, column,
  clip id). Layer yang tidak memiliki clip aktif/clip kosong tetap tercapture sebagai
  target kosong (`clip_id = 0`); saat matrix button ditekan, target seperti itu
  mengeject/mengosongkan layer tersebut sehingga kombinasi scene tetap sama. MIDI
  Learn/Clear mapping pada menu konteks juga mengikuti cell yang diklik kanan.
- **Performance Mode**: View → Dashboard Performance Mode (`Ctrl+Shift+F`) atau tombol
  panel; menyembunyikan menu/toolbar/status/dock non-monitor dan menampilkan hanya
  Preview Monitor, Composition Monitor, serta Dashboard. Exit mengembalikan layout
  dock/toolbar sebelumnya.
- **Dashboard Editor** (`platform/dashboard_server.{h,cpp}`, `resources/dashboard/`):
  localhost HTTP server on-demand + halaman editor vanilla HTML/CSS/JS. Endpoint:
  `GET /` asset editor, `GET /api/state` (config + catalog layer/column/clip + target
  parameter + device MIDI + live values), `POST /api/dashboard` (validasi + apply live),
  `POST /api/learn` (mulai MIDI Learn, hasil diambil polling state). Editor mendukung
  redesign layout (drag/resize/snap grid), tambah/hapus/duplikat kontrol, layout
  baru/duplikat/rename/delete, properti warna/label/ukuran, pemilih target parameter
  Group Slider per binding, pengaturan grid Rotary/Fader (`Rows`/`Columns`, pemilih
  kontrol cell, binding/MIDI/nilai per cell), pengaturan grid Matrix Button
  (`Rows`/`Columns` + pemilih tombol cell + grid target clip per cell), palette **Text**
  dengan editor konten/ukuran font/align/bold/warna, tampilan kontrol frameless (tanpa
  kartu/label bawaan), MIDI learn + setting manual device/channel/CC/Note, setting
  Piano, Export/Import JSON, dan Apply to RONA. Editor memakai proporsi padding/title
  yang sama dengan panel in-app agar penataan layout WYSIWYG; status protocol (`protocol: 3`)
  memperingatkan bila backend RONA yang berjalan lebih lama dari editor. Tombol
  **Edit in Browser** di panel membuka URL editor di browser default.
- Hook uji: `RONA_DASHBOARD_EDITOR=1` menjalankan server editor dan mencetak
  `rona-dashboard-editor=http://127.0.0.1:<port>/` ke stderr tanpa membuka browser.
- Verifikasi: build Release sukses, server GET index/CSS/JS 200, `GET /api/state`
  mengembalikan 5 kontrol/42 target, `POST /api/dashboard` live apply mengganti nama layout,
  `POST /api/learn` merespons ok, editor ter-render di Chrome headless (termasuk grid
  Matrix 2x4 serta Rotary 2x3 + Fader 2x2 dengan nilai/label per cell), panel Dashboard
  tampil dengan semua modul di RONA; `rona-tests` 3015 assertions / 82 test cases lulus,
  smoke exit 0.

## Resolume Link (RONA master → Resolume) — selesai

- Panel **Composition → Resolume Link (Master)** dan `platform/resolume_link.{h,cpp}`:
  - RONA menjadi master satu arah ke Resolume via **OSC UDP** (`core/resolume_osc.{h,cpp}`):
    trigger clip per layer `/composition/layers/{layer}/clips/{clip}/connect` (1.0),
    clear/disconnect clip saat eject/clear/geser, dan BPM lewat
    `/composition/tempocontroller/tempo` sebagai float ternormalisasi 0..1 mengikuti
    rentang tempo Resolume (20..500 BPM dari REST, fallback 20..500). Alamat lama
    `/composition/tempo` dengan BPM mentah diabaikan oleh Resolume.
  - Mendukung Resolume di mesin yang sama (`127.0.0.1`) atau mesin berbeda (host/IP LAN),
    port OSC dan Web API dapat diatur; semua pengiriman non-blocking di UI thread.
    Listener OSC input RONA (OSC Learn) dipindah ke port default **7001** agar port **7000**
    bebas untuk OSC input Resolume di mesin yang sama (override `RONA_OSC_PORT`).
  - **Fixed-max grid**: RONA membaca jumlah layer/column Resolume via REST Web API
    (`/api/v1/composition`, fallback endpoint layers/columns) untuk kapasitas aktual; bila
    Web API tidak tersedia memakai `Fallback grid` L×C yang diatur user. Layer/column RONA
    dipetakan 1:1; `Clear Unused` membersihkan layer Resolume di luar jumlah layer RONA,
    dan peringatan muncul bila grid RONA melebihi kapasitas Resolume.
  - Snapshot diff mengirim hanya perubahan; `generation` per layer mendeteksi retrigger
    clip yang sama, dan event trigger/clear/launchColumn juga memicu sinkronisasi langsung.
  - Opsi: `Triggers`, `BPM`, `Clear Unused`, `Take Over` (clear semua layer Resolume saat
    connect lalu mirror clip aktif RONA). Setting disimpan machine-local di
    `preferences.json` bagian `resolume`; saat enabled link otomatis tersambung ulang.
  - Unit test: encoder OSC (padding 4-byte, big-endian, typetag/float/int/string).
  - Verifikasi runtime dengan mock UDP listener: RONA mengirim clear layer 1..16,
    `/composition/tempo` 120.0, dan trigger clip sesuai project; `rona-tests` lulus,
    smoke exit 0.

## Audio Editor — Tahap 1 (core, model frame/beat, peak cache & analisis)

- **Model** (`src/rona/domain/audio_edit.h`, `src/rona/domain/model.h/.cpp`): `Clip::audio_edit`
  (`ClipAudioEdit`) opsional dan backward-compatible berisi region sumber berbasis frame
  (`source_offset_frames`, `source_length_frames`, `source_frames`, `source_sample_rate`),
  panjang beat, state warp (`warp_enabled`, `warp_mode`, `warp_bpm`, `warp_beats`,
  `warp_play_start/end`, `warp_markers {source_frame, beat}`), `AudioAdsr` (attack/decay/
  release beat + sustain), serta envelope volume/pan clip-local (`{beat, value, curve}`).
  `normalizeClipAudioEdit` merapikan urutan marker/point, nilai non-finite, dan batas
  monotonik; helper `audioWarpSourceToBeat` / `audioWarpBeatToSource` /
  `audioWarpTempoBpm` memetakan source frame ↔ beat dan menghitung tempo dari marker.
  Field lama (`in_point`/`out_point` detik) tetap dipertahankan; project lama tanpa key
  `audio_edit` mendapat state default netral, dan clip default tidak menulis key tersebut.
- **Peak/RMS cache** (`src/media/audio_peaks.{h,cpp}`): `buildAudioPeaks` membangun tabel
  min/max/RMS linear per blok 512 frame dari PCM stereo mid di worker/non-RT; `audioPeakRange`
  dan `queryAudioPeaks` menjawab range/kolom zoom memakai tabel blok + scan edge eksak.
  Cache bersifat derived data dan tidak disimpan di project.
- **Analisis tempo/transien** (`src/media/audio_analysis.{h,cpp}`): `detectTempo` memakai
  onset-novelty log-energy (hop 10 ms) + autokorelasi dengan prior tempo 60–200 BPM
  (pusat 120 BPM); `detectTransients` memakai envelope yang sama dengan adaptive peak-pick
  dan gap minimum 50 ms, mengembalikan frame sumber absolut. Keduanya offline/non-RT.
- **Verifikasi**: unit test round-trip JSON + kompatibilitas project lama, normalisasi,
  mapping frame/beat, kurva ADSR, peak/RMS per blok/range/stereo-mid, deteksi tempo 120 BPM
  dari klik sintetis + posisi transien/cap/silence/DC; `rona-tests` lulus
  3181 assertions / 88 test cases.

## Audio Editor — Tahap 2 (panel dasar waveform)

- **Panel dock `Audio Clip`** (`src/rona/ui/audio_clip_panel.{h,cpp}`, objectName `audioClipDock`):
  didaftarkan di View → Panels, default layout (tab bersama Clip/MIDI Clip), dan dibuka
  otomatis lewat double-click clip media atau menu konteks **Edit Audio Clip**. Mengedit
  clip media yang sudah ada di cell terpilih (deck/layer/column); tidak ada perekaman.
- **Waveform canvas**: memakai peak/RMS cache dari `media/audio_peaks` — waveform
  min/max + RMS dari PCM 48 kHz stereo-mid, ruler beat mengikuti BPM proyek, area di luar
  trim diredupkan, bracket In/Out yang bisa di-drag langsung, playhead live (dari engine /
  posisi media saat clip aktif diputar), zoom `− / % / + / Fit` + scrollbar horizontal,
  zoom dengan wheel (Shift+wheel untuk scroll), dan cache kolom waveform per rentang
  tampilan.
- **Decoder async**: worker thread memakai `decodeAudioCache` + `PcmClip::open` +
  `buildAudioPeaks`; perpindahan clip membatalkan hasil lama lewat generation, sehingga
  decode/scan tidak berjalan di UI thread.
- **Kontrol playback**: trim In/Out numerik (detik, tersinkron dengan bracket dan legacy
  `in_point`/`out_point`), `Reset Trim`, Gain dB (-60..+12), Pitch semitone (-24..+24
  dipetakan ke `Clip::pitch` 0.25..4.0), Reverse (non-destruktif via `direction`), dan
  `Reset Playback`. Perubahan bracket menulis `Clip::audio_edit` dalam frame/beat
  (`source_offset_frames`, `source_length_frames`, `clip_length_beats`) sekaligus
  menyinkronkan field trim detik agar jalur playback yang ada tetap berjalan.
- **Undo/live**: drag bracket / slider meng-update model secara live; pelepasan gesture
  memicu satu `commitUndo`, lalu grid dan inspector di-refresh. Perubahan gain/pitch/reverse
  langsung dibaca tick engine/OBS berikutnya.
- **Verifikasi**: build Release + `rona.exe` ter-link, `rona-tests` 3181 assertions / 88
  test cases lulus, startup smoke (temp APPDATA + project test) berjalan tanpa crash.

## Audio Editor — Tahap 3 (ADSR, envelope volume/pan, routing AudioEngine & mute native)

- **Model/engine** (`src/render/audio_engine.{h,cpp}`): `AudioClipSpec` membawa `adsr`,
  `volumeEnvelope`, `panEnvelope`, dan `clipLengthBeats`. Saat clip memakai audio editor,
  audio thread menerapkan shaping per sampel dalam domain beat clip-local atas window trim
  `[in, out]` (wrap untuk Loop): `gain = baseGain × adsr.gainAt(beat, lenBeats) ×
  clamp(volumeEnvelope(beat), 0..2)` dan `pan = clamp(basePan + panEnvelope(beat), -1..1)`
  (pan envelope bersifat aditif ke pan clip/layer). `blockStart` disimpan per blok agar
  shaping sejajar dengan audio yang di-render stretcher (sebelum/sesudah wrap clock).
- **Routing & mute native** (`src/rona/ui/main_window.cpp`): clip dengan `clipUsesAudioEditor()`
  (frame region, warp, ADSR, atau envelope) selalu masuk `pending` AudioEngine walau speed 1x;
  clip legacy tanpa state editor tetap di jalur native OBS. Selama engine memegang clip
  (pending/decoded), audio native OBS di-mute (`native muted clip=... (stretcher owns)`;
  log `out clip=... edit=1 muted=1`). Scene hash engine memasukkan ADSR, `clipLengthBeats`,
  dan seluruh point volume/pan envelope sehingga edit live dikirim sebagai scene baru tanpa
  me-restart voice/clock (voice hanya dibangun ulang bila path/sumber media berubah).
- **Panel `Audio Clip`** (`src/rona/ui/audio_clip_panel.{h,cpp}`): tab mode `Sample | Envelope |
  ADSR` dengan sidebar `QStackedWidget` per mode.
  - **Envelope**: pilih target `Volume (0..1)` atau `Pan (-1..+1)`; klik waveform untuk
    menambah point, drag untuk menggeser beat/value (dibatasi point tetangga), klik kanan
    point untuk menghapus, tombol `Clear Envelope`. Kurva menggambar interpolasi point
    (`audioEnvelopeValue`, curve = exponent `exp2(curve)`); preview live saat drag, satu undo
    saat release.
  - **ADSR**: Attack/Decay/Release dalam beat clip-local (0..64), Sustain 0..1, `Reset ADSR`
    (semua nol + sustain 1.0 = identity); nilai di-`fitted(clipLengthBeats)`; kurva ADSR
    digambar overlay di waveform; live saat spinbox berubah, commit undo saat editing selesai.
  - Mode `Sample` mempertahankan trim bracket, Gain/Pitch/Reverse, dan semua kontrol Tahap 2.
- **Unit test**: `audioEnvelopeValue` (hold sebelum/sesudah point, interpolasi linear, curve,
  beat NaN, point beat sama), `clipUsesAudioEditor` (default false; tiap field mengaktifkan),
  dan kombinasi ADSR × volume envelope serta pan aditif.
- **Verifikasi**: `rona-tests` **3209 assertions / 88 test cases** lulus; build Release
  `rona.exe` ter-link. Runtime dengan fixture 4 s (440 Hz 2 s + 880 Hz 2 s, 48 kHz stereo),
  proyek trim 4 beat @120 BPM:
  - Clip ber-audio-editor: engine decode ok, `voices=1`, `muted=1`/`edit=1` di seluruh
    log; dump engine cocok dengan volume envelope linear (max rel error 4.7%, 123 window),
    pan envelope menyapu L→R sesuai `pan = beat/2 - 1`, trim loop tetap 440 Hz di loop ke-2
    (bukan 880 Hz), dan kombinasi ADSR + pan envelope mengikuti beat clip-local (mean rel
    error 2.6%; offset awal hanya karena voice seat di playhead media saat decode pertama
    masih pending — perilaku engine yang sama dengan clip stretch lain).
  - Clip legacy tanpa `audio_edit`: `edit=0 muted=0`, `voices=0`, dump engine senyap (native
    OBS tetap memegang audio).
  - Edit live saat clip diputar (UIA ke panel): Sustain 0.5→0.15 langsung mengubah amplitudo
    sustain 0.25→0.075 tanpa reset clock (loop 2 s tetap, playhead lanjut); Clear pan envelope
    membuat L/R kembali identik (mulai 1 window transisi, lalu |L−R| < 0.001) sementara ADSR
    tetap aktif; Out 2.0→1.0 s langsung memendekkan periode loop menjadi 1.0 s (peak/wrap
    berulang tiap 1 s) dan menghitung ulang `clip_length_beats`; `voices=1` kontinu tanpa
    restart di log audio. Catatan: voice yang di-seat saat decode pertama masih pending
    mengikuti playhead media saat itu (bisa melewati head clip); panel memakai cache decode
    yang sama (`decodeAudioCache`) sehingga membuka editor lebih dulu menghangatkan cache.


## Audio Editor ? Tahap 4 (warp markers, tempo/transient detection, warp cache & playback)

- **Helper warp di core** (`src/rona/domain/audio_edit.h`): `audioWarpValid` (warp aktif + >=2 marker
  dengan rentang source/beat valid), `audioWarpPlayEnd`/`audioWarpPlayLen`/
  `audioWarpPlayedSourceRange` (window beat yang diputar -> rentang frame sumber),
  `audioWarpTempoMarkers` + `audioWarpInitFromRange` (dua anchor dari region sumber pada
  BPM tertentu), `audioWarpSetBpm` (mengubah tempo clip dengan menskalakan beat marker +
  window sehingga anchor audio tetap), dan `audioWarpPinTransients` (memasang marker di
  setiap transien, beat di-snap ke grid 1/4 beat / 1/16 note, endpoint anchor dipertahankan,
  cap 64 marker).
- **Warp cache renderer** (`src/media/audio_warp.{h,cpp}`, target `rona-audio`):
  `WarpRenderParams` + `warpCacheKey` (FNV-1a atas path, mode, marker, window, BPM, pitch,
  sample rate) dan `renderWarpCache` -> `WarpedPcm` (PcmReader planar 48 kHz stereo).
  Panjang output = `windowBeats ? 60/BPM ? 48000`; tiap segmen antar-marker di-render
  konstan dengan `StretchVoice` (Bungee) paralel per segmen, `speed = sourceSeconds /
  outputSeconds`; mode `stretch` menjaga pitch (pitch clip di-bake), mode `re-pitch`
  memakai `pitch = clipPitch ? speed` (varispeed). Segmen bersebelahan di-crossfade
  192 frame (~4 ms) di sekitar batas marker; segmen tanpa rentang sumber ditulis senyap;
  window diputar `[warp_play_start, warp_play_end]`; batas aman 15 menit per clip. Cache
  adalah derived data di memori dan tidak pernah disimpan ke project.
- **Engine & routing** (`src/render/audio_engine.{h,cpp}`, `src/rona/ui/main_window.cpp`):
  `AudioClipSpec` membawa field warp (mode, marker, playStart/End, warpBeats, projectBpm,
  warpPitch). Decoder thread (setelah decode PCM sumber) membangun warp cache di background
  (`rona-audio warp ... -> ok` saat `RONA_AUDIO_LOG`), lookup berdasarkan cache key;
  `warpStatusLocked` menahan `pending` (audio native OBS tetap mute) selama sumber/cache
  belum siap, dan gagal 2x membersihkan pending agar fallback ke native. `setScene`
  memangkas cache/request lama yang tidak lagi diinginkan sehingga drag marker tidak
  menumpuk memori. Voice warp memutar cache lewat jalur voice biasa (loop/bounce/once,
  reverse, ADSR/envelope dengan `clipLengthBeats = playLen`); edit marker/window/mode/BPM
  live memicu render cache baru sementara cache lama tetap terdengar, lalu swap di tempat
  tanpa me-reset clock. Log `out clip=...` mendapat field `warp=`. Scene hash memuat seluruh
  field warp + `projectBpm` sehingga perubahan BPM/edit warp memicu scene baru.
- **Panel `Audio Clip` ? tab `Warp`** (`src/rona/ui/audio_clip_panel.{h,cpp}`):
  - Kontrol: `Enable Warp`, mode `Stretch (pitch lock)` / `Re-pitch (varispeed)`, `Tempo`
    BPM (20..400; mengubah tempo menskalakan marker/window, atau membangun marker dari
    region trim saat belum ada map), `Detect Tempo`, `To Transients`, `Start`/`End` (beat,
    trim window warp), `Reset Window`, dan label info/status marker.
  - **Deteksi background**: worker thread panel yang sama juga menjalankan
    `detectTempo`/`detectTransients` (`media/audio_analysis`) atas region trim aktif, dengan
    generation check agar hasil clip lama diabaikan. `Detect Tempo` mengisi `warp_bpm`,
    mengaktifkan warp, dan membuat dua anchor marker; `To Transients` memakai map yang ada
    (atau otomatis deteksi tempo dulu) lalu mem-pin transien ke marker grid-snapped.
  - **Canvas mode Warp**: waveform tetap dalam waktu sumber, ruler beat digambar melalui
    peta marker (grid mengikuti hasil warp), marker tampil sebagai flag amber dengan label
    beat, window putar `[start,end]` sebagai bracket cyan yang bisa di-drag; klik strip
    atas menambah marker pada beat terpetakan, drag marker menggeser `source_frame`
    (dibatasi tetangga), klik kanan marker interior menghapus; semua gestur live-update
    dan commit satu undo saat dilepas. Pan/zoom/scroll tetap sama; playhead engine (detik
    cache) dipetakan balik ke beat lalu frame sumber. Overlay envelope/ADSR pada mode
    terkait memakai rentang window warp dan domain beat `playLen`.
- **Unit test**: helper warp (init/valid/trim/scale tempo/pin transients+cap), renderer
  cache (speed 1 & 0.5, `stretch` vs `re-pitch` frekuensi, window trim, marker piecewise
  dengan burst pada beat yang benar, cache key sensitif, input invalid, pembacaan planar
  + out-of-range). Total **3293 assertions / 90 test cases** lulus.
- **Verifikasi runtime**:
  - Fixture 4 s (440 Hz 2 s + 880 Hz 2 s), marker `0 -> beat 0`, `192000 -> beat 4` @120 BPM
    (4 beat = 2 s): mode `stretch` memutar loop 2 s dengan 440 Hz lalu 880 Hz (pitch tetap);
    mode `re-pitch` memutar 880 Hz lalu 1760 Hz (pitch ikut speed 2x); window `[1,3]` beat
    memutar loop 1 s 440 Hz -> 880 Hz. Semua kasus: `rona-audio warp ... -> ok`, log
    `edit=1 warp=1 muted=1`, `voices=1` kontinu, peak ~0.5, loop berulang benar.
  - UIA ke panel pada fixture klik 120 BPM (4 s = 8 beat): tab Warp menampilkan seluruh
    kontrol; `Detect Tempo` menghasilkan `Tempo terdeteksi: 120.0 BPM`, Enable Warp on,
    Start/End 0..8 beat, cache dibangun dan log berubah ke `warp=1 muted=1`; `To Transients`
    memasang 7 transien sebagai marker dan cache di-render ulang; edit `End` live memicu
    render cache baru dengan `voices=1` tetap kontinu (tanpa restart).


## Audio Editor ? Tahap 5 (polish & verifikasi akhir)

- **Panel Warp**: label info kini menampilkan ringkasan live (jumlah marker, total beat,
  window loop, BPM clip) dan baris status deteksi di bawahnya, sehingga status
  `Tempo terdeteksi` / `N transien dipasang` tidak lagi menutupi ringkasan saat marker
  atau window diubah; seluruh kontrol Warp (Enable, mode, Tempo, tombol deteksi, Start/End,
  Reset Window) diberi tooltip.
- **Project archive round-trip**: unit test baru menyimpan/memuat `.rona` berisi clip dengan
  `audio_edit` lengkap (warp enabled/mode re-pitch/BPM/window 4 marker, ADSR, volume/pan
  envelope, legacy trim detik, pitch) plus media terpaket, lalu memverifikasi seluruh field,
  `audioWarpValid`/`audioWarpPlayLen`, ekstraksi media, dan rewrite `settings.local_file`.
  Total **3316 assertions / 91 test cases** lulus.
- **Verifikasi runtime**: screenshot dock `Audio Clip` tab Warp menampilkan seluruh kontrol
  dan legend tanpa terpotong, ruler beat terpetakan marker (0..4 beat), flag marker amber
  berlabel beat, bracket window cyan, dan playhead engine terpetakan ke frame sumber
  (berjalan 1.74/4.00 s). Mengubah Tempo 60?120 BPM lewat kontrol spin menskalakan marker
  dan window 4?8 beat secara live serta memicu render ulang warp cache dengan log engine
  tetap `voices=1 edit=1 warp=1 muted=1`. Undo/redo memakai jalur snapshot yang sama
  (`commitUndo` pada akhir gestur/edit + poll timer untuk edit keyboard).

- **Uji interaksi mouse/keyboard nyata** (window aktif, event lewat `user32` + UIA):
  klik strip atas menambah marker (3?4 marker, cache di-render ulang); klik kanan marker
  interior menghapus (4?3?2), klik kanan marker endpoint tidak menghapus; drag marker tengah
  dari sumber ~2 s ke ~1 s memindahkan anchor dan audio engine berubah sesuai peta baru
  (loop 2 s: 440 Hz ~1.33 s lalu 880 Hz ~0.67 s per loop, terverifikasi dari dump);
  drag bracket kanan 4?3 beat dan bracket kiri 0?1 beat mengubah Start/End/loop live;
  pilih `Re-pitch (varispeed)` lewat popup combo mengubah mode + rebuild cache; edit Tempo
  lewat keyboard (60?90) menskalakan marker/window 4?6 beat; tombol `Reset Window` kembali
  ke loop 0?4 beat; toggle `Enable Warp` off/on menampilkan `Warp off ? 3 marker tersimpan`
  dan log beralih `warp=0`?`warp=1`; Ctrl+Z/Ctrl+Y membatalkan/mengulang edit bracket,
  mode, drag marker, dan edit tempo (saat fokus di canvas/main window; QDoubleSpinBox
  memegang Ctrl+Z untuk undo teks selama fokus di field). Sepanjang sesi 267/267 baris
  `out clip` tetap `edit=1 muted=1`, `voices=1` kontinu (1 baris awal `voices=0` sebelum
  trigger), semua build warp `-> ok`. Canvas diberi objectName/accessibleName
  `audioClipCanvas` untuk aksesibilitas & pengujian.


## Audio Editor ? Warp Video (video mengikuti audio yang di-warp)

- **Playhead sumber** (`src/render/audio_engine.{h,cpp}`, `src/rona/domain/audio_edit.h`):
  `Playhead` mendapat `sourceSeconds`; untuk voice warp nilainya hasil
  `audioWarpSourceSecondsAt(markers, playStart, playEnd, projectBpm, cacheSeconds)` (cache detik
  -> beat -> frame sumber / 48 kHz), untuk non-warp sama dengan `seconds`. Saat cache warp
  masih dibangun, engine menerbitkan playhead placeholder valid dengan velocity 0 di frame awal
  agar video menunggu audio, bukan berjalan sendiri. `replaceExternalPlayheads()` menerima
  `sourceSeconds`, sehingga `rona_media` menarik frame sesuai peta warp.
- **Pemilihan source video** (`src/rona/domain/model.h` `clipVideoFollowsWarp`, `src/rona/engine/composition_source.cpp`):
  clip media/video yang memiliki warp valid dirender gambarnya melalui decoder native
  `rona_media` (walau model clip tetap `ffmpeg_source` agar inspector/media panel tetap normal).
  `sourceForClip` menyimpan `sourceKey` efektif dan membuat ulang source saat warp on/off
  (ffmpeg <-> rona_media), termasuk membersihkan filter/probe source lama; `acquireOutputSource`
  memeriksa key yang sama. `createClipSource` mengatur `clip_id/in_point/out_point/play_mode`
  native dengan rentang penuh untuk clip warp; update settings untuk implementasi source yang
  berbeda diabaikan agar setting decoder native tidak tertimpa.
- **Sinkronisasi UI** (`src/rona/ui/main_window.cpp`): `enforceUiTransport` melewati logika
  `obs_source_media_*` untuk video warp (ditangani `rona_media` lewat external playhead);
  sinkronisasi ffmpeg_source memakai `head.sourceSeconds`; `clipMediaPosition` membaca
  `sourceSeconds` engine untuk source `rona_media`. Clip model `rona_media` yang di-warp juga
  memakai cache audio file (bukan nativeClipId) sehingga peta warp terbentuk.
- **Fix renderer video native** (`src/rona/engine/media_source.cpp`): tekstur frame sebelumnya
  dibuat immutable dengan data awal sehingga `gs_texture_set_image()` tidak pernah memperbarui
  frame (video tampak beku di frame pertama). Sekarang tekstur dibuat `GS_DYNAMIC` lalu setiap
  frame di-upload via `gs_texture_set_image`.
- **Unit test**: mapping cache detik -> `sourceSeconds` (linear, window trim, BPM, marker
  piecewise, clamp) dan `clipVideoFollowsWarp` (ffmpeg/rona_media/video vs image, warp
  off/invalid); total **3339 assertions / 92 test cases** lulus.
- **Verifikasi runtime**: mp4 2 s (merah + 440 Hz detik pertama, hijau + 880 Hz detik kedua),
  marker `0->beat0`, `96000->beat2` @120 BPM (2x): audio loop 1 s 440/880 Hz; log
  `RONA_MEDIA_STATS` menunjukkan `engine=1`, `pos == published`, `err=0.000`, seek hanya saat
  loop wrap; probe piksel preview monitor menampilkan merah saat 440 Hz dan hijau saat 880 Hz
  dengan transisi warna bersamaan dengan transisi audio (~0.5 s per fase). Toggle Enable Warp
  off mengembalikan source ke `ffmpeg_source`: log `warp=0 edit=1 muted=1`, video kembali
  merah 1 s / hijau 1 s mengikuti audio 440/880 Hz tanpa crash. Batasan: reverse video belum
  didukung decoder native (maju/loop), dan preview-only clip yang tidak aktif di output tidak
  di-drive engine.

- **Polish warp video**:
  - Scrub/seek/trim UI (`seekClipMedia`) memakai `AudioEngine::requestSeekSource`; engine
    mengubah detik sumber ke timeline cache warp via `audioWarpCacheSecondsAtSource` (inverse
    `audioWarpSourceSecondsAt`) sehingga trim bar/cue/scrub clip warp video tepat posisi;
    `clipMediaPosition` dan `clipMediaPlaying` membaca playhead engine untuk source
    `rona_media`.
  - Clip media audio-only (`mp3/wav/ogg/aac/flac/m4a/opus/wma/aiff`) tidak diganti ke
    `rona_media` (`clipVideoFollowsWarp` memeriksa ekstensi path); audionya tetap memakai
    warp cache engine lewat jalur media biasa.
  - `sourceKey` clip warp video menyertakan path file/proxy (`effectiveSourceKey`), sehingga
    proxy yang siap atau `local_file` yang diganti membuat decoder native dibuat ulang dengan
    file baru.
  - Test tambahan untuk inverse mapping cache-seconds dan deteksi media audio-only:
    **3355 assertions / 92 test cases** lulus.

- **Penyelesaian warp video**:
  - **Reverse playback** (`src/rona/engine/media_source.cpp`): deteksi arah dari pergeseran target
    (discontinuity besar = seek/loop tidak mengubah arah); saat reverse decoder melakukan
    pre-roll seek 0.2 s sebelum target lalu antrean frame dimakan mundur (frame terbaru <=
    target), dengan seek ulang saat buffer habis; saat arah kembali maju dilakukan seek segar.
    Terverifikasi pada clip warp `direction=1`: preview hijau saat audio 880 Hz lalu merah
    saat 440 Hz mengikuti audio reverse (loop 1 s, `vel=-1`).
  - **Preview-only clip** (`src/rona/ui/main_window.cpp`): `syncAudioEngine` menambahkan voice
    monitor senyap (volume 0) untuk preview clip ber-warp video yang belum aktif di output,
    sehingga `sourceSeconds` terbit dan `rona_media` di Preview Monitor retime sesuai peta
    warp sebelum clip di-trigger. Terverifikasi Shift+klik clip (preview tanpa trigger):
    preview merah/hijau bergantian tiap 0,5 s, `RONA_MEDIA_STATS` `engine=1 err=0.000`,
    log `voices=1 peak=0`.
  - **Fix spawn ffmpeg** (`src/media/audio_pcm.cpp`, `src/media/proxy.cpp`): flag
    `BELOW_NORMAL_PRIORITY_CLASS` dihapus dari `CreateProcessW` (hanya `CREATE_NO_WINDOW`);
    pada Windows power throttling (EcoQoS) flag tersebut membuat proses ffmpeg decode/proxy
    macet total di 0 byte CPU rendah. Batas thread 2 tetap dipertahankan.
  - **Uji performa i5-10310U + UHD** (file uji 1080p60 `testsrc2` 2 s, warp 2x loop 1 s):
    CPU proses RONA ~278% dari satu core (termasuk render); dekoder ~117 fps, presentasi
    ~59 fps, drop ~55 fps, 1 seek per loop, `gapmax=16.7 ms`, `err=0.000`. Tidak ada tick
    video yang terlewat, tetapi decode software 1080p60 2x memang berat; clip 720p/proxy
    disarankan untuk live yang padat layer.

## Website (browser_source): Interactive window & scroll slider
- **Interactive window black**: `PreviewDisplay` only drew the composition canvas through `drawCompositionFrame`; `InteractWindow` has no composition size/source, so its view stayed black even though clicks were forwarded. Added `drawSourceFrame()` (`src/rona/engine/composition_source.cpp/.h`) which renders a single live OBS source into a fitted region, and `PreviewDisplay::setDrawSourceOnly(true)` so `InteractWindow` draws the website page itself.
  - Verified: clicking a page button in the interactive window changes it (`CLICKED`), and the page remains live.
- **Virtual Input sliders dead on preview-only clips**: `updateVirtualInput()` called `acquireSource(clipId, target.preview)` (preview context no longer exists); for preview-only clips `preview=true` returned null and never fell back. Now it queries the primary context first. Also verified dragging the `Scroll` slider in the inspector updates `input/scroll`, pushes 0..1 through SSE, and scrolls the page (`Scroll 94%` -> page `Y=2148 F=0.94`).
- **Inline code pages had no scroll channel**: `serveCode` now injects the scroll script inline, `serveEvents` accepts tokens from both `g_entries` (file pages) and `g_code` (code pages), and `serves()` includes code pages. `scrollScript` now handles document scrolling, `overflow:hidden` layers (root/body scrollTop), inner scroll containers, and waits for DOMContentLoaded for the initial value.
- **Wheel scrolling**: obs-browser's default CSS (`body { ... overflow: hidden; }`) blocked native document scrolling. Rona now supplies an equivalent transparent default CSS without `overflow: hidden` when the clip has no custom CSS (`buildSourceSettings`). For served pages (file + inline code), `InteractWindow` routes wheel input through the SSE channel (`html::scrollBy` -> `scrollByPixels`) so wheel works even with `overflow:hidden`; remote pages keep OBS's native wheel path.
  - Verified interactive wheel: local page `Y=0` -> `Y=120` and content moved; inline code page scrolled to its bottom marker; remote HTTP page scrolled natively.

## Konsistensi theme di semua panel (monochrome default) - selesai
- **Akar masalah**: selain stylesheet global, banyak panel (Layer Control, MIDI Clip, Audio Clip,
  Dashboard, Node Editor, Preferences, File Browser, dsb.) memakai `setStyleSheet` berisi warna
  hex hard-coded dan custom `QPainter` memakai `QColor("#...")` / `QColor(r,g,b)` sendiri, sehingga
  background tiap panel berbeda dan aksen hijau `#80FFD2` tetap muncul di theme monochrome.
- **Mapping warna legacy ke token theme** (`src/rona/ui/theme.cpp`): `themedColor()` memetakan warna
  hard-coded ke token semantik theme aktif (reverse palette + klasifikasi role neutral/accent/
  queue/preview/error); `themedCss()` memetakan literal `#hex`/`rgb()`/`rgba()` di stylesheet sesuai
  property (background/color/border) dan selector; `applyStoredStyle()` menyimpan CSS mentah di
  properti `ronaRawStyle`; `rethemeWidgets()` membangun ulang global QSS + semua widget tersimpan
  saat `setTheme()` dipanggil sehingga ganti theme live tetap konsisten.
- **Token background disatukan**: `bg.panel`, `bg.grid`, `bg.cell`, `bg.row`/`bg.rowAlt`,
  `bg.window`, `bg.panelHeader(Selected)`, `bg.section`, `control.*`, `border.*` diturunkan dari
  palette panel/header yang sama (`resPanel`, `resRowAlt`, `resWindow`, dst.). Global
  `QTabWidget::pane` memakai `windowBg`; semua `setStyleSheet` di `src/rona/ui/*.cpp` (kecuali swatch
  warna pilihan user: tombol kanal RGB, swatch node/clip, color picker Node Editor) memakai
  `applyStoredStyle`; semua `QColor` hard-coded di custom paint memakai `themedColor`.
- **Dashboard & editor**: default layout background `#101214` diikuti `bg.window` theme dan warna
  default control `#80FFD2` diikuti `accent`; syntax highlighter `CodeEditor` me-rebuild warna saat
  `StyleChange`/`PaletteChange`. Swatch tema di menu View > Theme tetap menampilkan warna asli
  masing-masing theme.
- **Verifikasi**: `rona-tests` 3343 assertions / 91 test cases lulus; hook `RONA_THEME=cycle`
  melaporkan `cycle ok themes=7 current=rona_monochrome accent=#e8e8ec`. Screenshot runtime
  (default monochrome, Resolume Arena, Cyberpunk Neon) dengan `library/projects/rona-complete-av-demo.rona`
  + MIDI Clip panel menunjukkan background panel/Layer Control/MIDI/Composition/Dashboard/Files
  seragam per theme (mono `#121213`, Arena `#141414`, Cyberpunk `#0D0B14`), header panel
  `#171719/#171717/#120F1C`, toolbar `#18181A/#1A1A1C/#14111F`; tidak ada blok hijau `#80FFD2`
  yang tersisa di panel UI monochrome, dan live switch mono -> Arena/Cyberpunk mengganti aksen
  (hijau/magenta) di panel custom paint.

## Fix video beku saat loop warp sebelum akhir file (`media_source.cpp`) - selesai
- **Gejala**: video dari file H.264/AAC standar (`kayyisa.mp4`, 1280x720 24 fps 10 s) beku di satu frame setelah loop warp (mis. 16 beat @ 114 BPM = 8,42 s, sebelum EOF 10 s), sementara audio warp tetap berjalan/looping.
- **Akar masalah**: saat playhead warp mundur ke awal loop, `mediaTick()` meminta seek tanpa mengosongkan antrean frame. Decoder thread sedang menunggu di `pushFrame()` karena antrean penuh (16 frame), sehingga tidak pernah bangun untuk memproses `seekRequestNs`; `decoded/presented` menjadi 0 selamanya. Loop di EOF tidak terkena karena antrean sudah kosong.
- **Fix**: `requestSeek` di `mediaTick()` mengosongkan antrean (recycle buffer ke pool), memasang `seekRequestNs` + `seekInFlight` di bawah `queueMutex`, lalu `notify_all()` agar decoder thread bangun dan memproses seek (dipakai jalur reverse dan forward).
- **Verifikasi**: proyek uji BPM 114, warp 16 beat + trim 2?8 s, decode kembali berjalan 24?25 frame/detik dengan `presented=24` setelah loop (`jumpmax?8400 ms`), tidak lagi `decoded=0 presented=0`; `rona-tests` 3343 assertions / 91 test cases lulus.
- **Catatan**: selama Warp aktif, panjang loop mengikuti Start/End di tab Warp; trim In/Out di tab Sample belum memotong warp cache/loop.

## Efek Remove Background (Key) - selesai
- **Katalog**: `remove_bg` / label **Remove Background** / kategori **Key** (`src/extensions/effect/effect_catalog.cpp`),
 6 parameter: `hue` (Key Hue 0-360?), `tolerance`, `softness`, `spill` (Spill Suppress),
 `auto` (Auto Backdrop: 0 = Hue manual, 1 = sampel warna border), `shadow` (Dark Cut / luma).
 Preset: **Auto Backdrop**, **Green Screen**, **Blue Screen**, **Dark Studio**, **White Backdrop**.
- **Shader** (`src/extensions/effect/effect_filter.cpp`, `fx_kind=9`): mode Hue memakai chroma key
 YCbCr (selisih sudut hue + kekurangan saturasi, sehingga bayangan/highlight green screen
 tetap ter-key); mode Auto mengambil rata-rata 8 titik border sebagai warna background lalu
 menghitung jarak RGB. Output alpha = matte lembut (`smoothstep`) sehingga layer di bawah
 terlihat; ada spill suppression (desaturasi ke luma di area dekat key) dan dark cut opsional.
- **Verifikasi**: proyek uji dua layer (video green-screen merah di atas test pattern) ? background
 hijau hilang dan test pattern bawah terlihat di Composition Monitor; preset Auto Backdrop juga
 menghapus green screen; preset Dark Studio menguji video `kayyisa.mp4` di atas test pattern
 (subjek terlihat, latar gelap sebagian transparan; akurasi bergantung kontras subjek/latar).
 `rona-tests`: 3500 assertions / 92 test cases lulus (termasuk spec/preset/round-trip JSON).
- **Pakai**: Effects browser ? **Remove Background** ? pilih preset atau drag ke clip/layer/
 composition. Atur Tolerance (atau Softness) jika tepi belum bersih; untuk green screen pilih
 preset **Green Screen** lalu sesuaikan Key Hue bila warna screen tidak standar.

## Bugfix lanjutan: waveform Audio Clip masih hijau di theme monochrome - selesai
- **Gejala**: di theme Rona Monochrome, waveform pada panel Audio Clip masih tampil hijau
  (dan envelope/playhead berwarna) meskipun panel lain sudah monokrom.
- **Penyebab**: dua warna custom-paint ditulis sebagai komponen hex numerik
  `QColor(0x80, 0xFF, 0xD2, 155)` dan `QColor(0x9B, 0xFF, 0xDF, 215)` di
  `AudioWaveformCanvas::paintEvent`, sehingga lolos dari konversi `themedColor()` sebelumnya.
- **Fix**: kedua warna dibungkus `ui::themedColor(QColor(...))`, mengikuti token accent theme
  aktif (monochrome menjadi abu-abu terang) dengan alpha tetap.
- **Verifikasi**: screenshot runtime monochrome panel Audio Clip: 0 piksel kehijauan pada area
  waveform; `rona-tests` 3500 assertions / 92 test cases lulus.

## Urutan clip effects setelah transform (image -> transform -> effect -> output) - selesai
- **Masalah**: clip/layer effects dipasang sebagai OBS source filter pada source gambar,
  sehingga diproses sebelum scene-item transform (efek "di dalam image"): clip yang di-scale/
  rotate/geser memproses efek pada ruang sumber lalu hasilnya ditransform, bukan
  `image -> transform -> effect -> output` seperti node graph.
- **Fix** (`src/rona/engine/composition_source.cpp`):
  - Saat ada clip/layer effect aktif, layer dirender lewat pipeline baru: item yang sudah
    ditransform (posisi/scale/rotate/anchor/opacity) dirender terisolasi ke target transparan
    seukuran canvas, lalu `evaluateEffectChain(clip.effects + layer.effects)` dijalankan
    sebagai pass GPU penuh (`applyEffectChain`), baru dikomposit ke accumulator dengan blend
    mode layer/clip. Tanpa efek, jalur scene OBS langsung tetap dipakai (fast path).
  - Berfungsi di Composition canvas, Program snapshot, Selection/Preview Monitor, dan thumbnail.
  - Custom layer blend diperluas ke semua mode (Normal/Add/Screen/Multiply/Overlay/Difference/
    Lighten/Darken/Subtract) + memperbaiki `ViewProj` shader blend yang sebelumnya tidak di-set;
    konversi alpha premultiplied (scene) vs straight (hasil effect chain) ditangani di shader.
  - Remove Background mode Auto kini hanya merata-rata sampel opaque border (fallback grid 3x3
    bila clip yang ditransform tidak menyentuh border canvas).
- **Verifikasi**: proyek uji Mirror pada clip green-screen yang di-scale 40%, digeser ke kiri-atas,
  dan dirotasi 15 derajat menghasilkan 4 salinan cermin dari clip yang sudah ditransform (bukan
  1 clip bercermin internal); Remove Background (Green Screen & Auto) + transform 40%/rotasi
  menampilkan hanya kotak merah kecil di atas test pattern; Composition, Selection preview, dan
  thumbnail tetap benar; `rona-tests` 3500 assertions / 92 test cases lulus.

## Effect Mask untuk clip video (bentuk prosedural + file SVG/gambar) - selesai
- **Masalah**: clip video belum punya masking bentuk (Circle/Rectangle/Linear) maupun mask dari
  file SVG/PNG; Remove Background hanya keying warna.
- **Model** (`src/rona/domain/model.h/.cpp`): `Effect::mask_path` (string). Diserialisasi sebagai
  `"mask_path"` hanya bila tidak kosong, sehingga file proyek lama tetap sama.
- **Katalog** (`src/extensions/effect/effect_catalog.cpp`): `kind="mask"`, label `Mask`, kategori `Mask`,
  8 parameter: `shape` (0 None, 1 Circle, 2 Rectangle, 3 Linear), `x`/`y` (-100..100 =
  -50%..+50% lebar/tinggi dari tengah; 100 = tepi canvas), `size` (0..200%), `ratio`
  (0.1..4, melebarkan X dan menyempitkan Y), `feather` (0..100%), `angle` (0..360, arah
  linear wipe), `invert` (0/1). Preset: Circle, Rectangle, Linear Wipe, SVG / Image Shape,
  Invert.
- **Shader** (`src/extensions/effect/effect_filter.cpp`, `fx_kind == 10`): menghitung mask prosedural
  lingkaran/elips, persegi, atau linear wipe (soft edge smoothstep), mengalikannya dengan
  mask file bila ada, lalu invert; piksel di luar mask menjadi transparan sehingga layer
  bawah terlihat. File mask di-rasterisasi dengan Qt (`QSvgRenderer` untuk `.svg`, `QImage`
  untuk PNG/JPG/BMP/WebP) lalu diunggah ke tekstur GPU; cache per path+size+mtime (LRU 8)
  sehingga mengganti/mengedit file langsung terlihat tanpa restart. File mask di-contain
  di tengah canvas dengan aspek aslinya; mode otomatis memakai alpha jika gambar punya
  transparansi (SVG shape/PNG alpha) dan luminansi jika opaque (mis. bentuk hitam di atas
  putih: hitam = tersembunyi, putih = terlihat). File hilang ? mask file diabaikan.
  Shader dipecah menjadi beberapa string literal karena batas 16 KB MSVC.
- **Urutan**: sebagai clip/layer effect, Mask berjalan setelah transform clip
  (image -> transform -> effect -> output); koordinat bentuk mengacu pada canvas penuh.
  Berlaku di Composition, Program snapshot, Selection/Preview Monitor, dan thumbnail.
- **UI** (`src/rona/ui/main_window.cpp`, `buildEffectScopeStack`): kartu Mask memakai combo
  `Shape` (None (mask file only) / Circle / Rectangle / Linear Wipe), slider parameter,
  baris `Mask file: <nama>` (menandai `(missing)` bila hilang), tombol `Browse SVG / Image...`
  (saat memilih file, Shape None/Circle otomatis diubah ke None agar file menentukan bentuk;
  Rectangle/Linear dikombinasikan dengan file) dan `Clear` (mengembalikan Shape ke Circle
  bila tadi None).
- **Verifikasi**: proyek uji berisi clip green-screen di atas test pattern: Circle + feather,
  Rectangle (X/Y/ratio/feather), Linear wipe (angle 0 / angle 90 + invert), Invert;
  SVG bintang transparan (alpha, orientasi benar), SVG putih+hitam opaque (luma + contain),
  SVG 4:1 (contain di tengah), PNG ring; clip di-transform 40% + rotasi 15? + Circle
  menghasilkan irisan clip dengan lingkaran di canvas (mask setelah transform); kombinasi
  Rectangle ? SVG luma; kartu Mask tampil benar di Clip inspector; `rona-tests`
  3621 assertions / 93 test cases lulus.

## SVG Editor untuk effect Mask (membuat shape custom di browser SVG-Edit) - selesai
- **Fitur**: kartu effect Mask sekarang punya tombol **Edit SVG...** yang membuka editor SVG
  yang sama dengan node `svg` di Node Editor (SVG-Edit MIT di browser lewat jembatan live
  `scripts/launch-svg-live.ps1` + `tools/svg_live_server.py`). Pengguna bisa menggambar
  shape mask custom langsung di browser; setiap perubahan disimpan live ke file mask dan
  clip langsung ter-mask tanpa restart.
- **Perilaku tombol** (`src/rona/ui/main_window.cpp`, `buildEffectScopeStack`):
  - Jika `mask_path` sudah menunjuk file `.svg` yang ada (termasuk live file sebelumnya),
    file itu dibuka dan diedit di tempat (path tidak berubah).
  - Jika belum ada mask SVG (kosong atau mask raster PNG/JPG), dibuat live file baru
    `mask-<uuid>.svg` di `%APPDATA%\Rona\Rona\svg-live` berisi starter shape: bintang
    putih di latar transparan (`viewBox 0 0 1000 1000`). Shape otomatis menjadi `None (mask
    file only)` (bila tadinya None/Circle) sehingga gambar SVG yang menentukan mask; klik
    berikutnya memakai ulang live file yang sama.
  - Jendela editor dibuka dengan latar papan catur (`bkgd=chessboard`, hanya tampilan
    editor, tidak ikut tersimpan di SVG) supaya shape putih di dokumen transparan terlihat
    saat digambar. Transparan = tersembunyi, area tergambar = terlihat (mode alpha).
- **Helper bersama** (`src/rona/ui/svg_live_editor.h/.cpp`): `svgLiveEditorDir()`,
  `newLiveSvgFilePath()`, `writeLiveSvgFile()`, `launchSvgLiveEditor(liveFile, parent,
  background)`. Menulis live file secara atomik (QSaveFile) hanya bila isinya berbeda,
  mencari `scripts/launch-svg-live.ps1` dengan menelusuri folder induk dari folder exe,
  lalu menjalankan PowerShell detached. `NodeEditorWindow::editSvg` di-refactor memakai
  helper yang sama (perilaku node tidak berubah).
- **Bridge/browser**: `scripts/launch-svg-live.ps1` menerima parameter `-Background` dan
  menambahkan `&bkgd=...` ke URL; `tools/svg_live_host.html` membaca `bkgd` lalu memanggil
  `editor.setBackground(...)` setelah editor siap. Renderer membaca ulang file mask saat
  ukuran/mtime berubah (cache tekstur GPU yang sudah ada), jadi POST live dari editor
  langsung tampil.
- **Verifikasi**:
  - UI otomatis (klik tombol Edit SVG... pada clip dengan Mask Circle tanpa file): live file
    `mask-*.svg` dibuat berisi bintang putih; Composition Monitor berubah dari lingkaran ke
    mask bintang; kartu menampilkan `Mask file: mask-<uuid>.svg`; script launcher dipanggil
    dengan `-File <live> -Port 18400 -Background chessboard` dan cwd root repo.
  - Klik Edit SVG... kedua kali memakai path live yang sama (tidak membuat file baru).
  - Jembatan live asli (`tools/svg_live_server.py`) diuji di port terpisah: `GET
    /rona-live.html?...&bkgd=chessboard` 200, `GET /api/svg` mengembalikan dokumen, `POST
    /api/svg` menulis SVG bingkai persegi; Composition Monitor langsung menampilkan mask
    bingkai.
  - Halaman editor di-render dengan Edge headless (`rona-live.html?...&bkgd=chessboard`):
    latar papan catur tampil dan bintang putih terlihat di SVG-Edit.
  - `rona-tests`: 3621 assertions / 93 test cases lulus.

## Effect Drop Shadow (clip/layer/komposisi + node editor) - selesai
- **Effect clip** (`src/extensions/effect/effect_catalog.cpp`, `src/extensions/effect/effect_filter.cpp`): kind
  `drop_shadow`, label `Drop Shadow`, kategori `Stylize`, 7 parameter: `offset_x`/`offset_y`
  (-50..50% lebar/tinggi canvas; positif = kanan/bawah), `blur` (0..30% sisi terpendek canvas,
  radius bayangan), `opacity` (0..1), `red`/`green`/`blue` (0..1 warna bayangan). Preset:
  Soft Black, Hard Offset, Deep Shadow, Long Shadow, White Glow, Neon Cyan, Neon Pink.
- **Renderer GPU**: `applyEffectChain` menjalankan drop shadow sebagai 3 pass pada shader
  khusus `kDropShadowSource` (di-compile di `registerEffectFilter`): (1) shift offset +
  Gaussian blur horizontal 13 tap, (2) Gaussian blur vertikal 13 tap, (3) composite bayangan
  berwarna di belakang source. Nilai blur scalar disimpan di channel alpha texture antara
  supaya pass vertikal benar; piksel di luar canvas tidak menghasilkan bayangan. Alpha output
  `outA = srcA + shadowA*(1-srcA)`; `Mix` mem-blend source vs hasil. Dua scratch texrender
  (`g_shadowBlurA/B`) dipakai untuk pass blur. Karena clip effect berjalan setelah transform
  clip, bayangan mengikuti silhouette clip yang sudah ditransform/di-mask (Mask/Remove
  Background) dan area transparan menampilkan layer di bawahnya. Clip opaque penuh canvas
  tidak menampilkan bayangan (tertutup clip).
- **Node Editor** (`src/nodes/core/node_graph.cpp`, `src/nodes/runtime/node_graph_source.cpp`,
  `src/nodes/editor/node_editor_window.cpp`): node visual `drop_shadow` ("Drop Shadow") dengan input
  Texture `in` (ditambah input Float otomatis untuk tiap parameter: offset_x, offset_y, blur,
  opacity, dst.) dan output Texture. Renderer CPU `renderDropShadowNode`: alpha source
  di-shift, didownsample (factor 1/2/4/6 sesuai blur), di-blur Gaussian separable, lalu
  dicomposite sebagai premultiplied ARGB32 di belakang source; scratch memakai
  `VisualRenderPool::shadowScratchA/B`. `nodeGraphIsStatic` mengenali `drop_shadow` sebagai
  node statis (ikut input). Kartu node di editor menampilkan thumbnail silhouette + bayangan.
- **Verifikasi**: `rona-tests` 3879 assertions / 94 test cases lulus (test baru: spec effect +
  preset + node spec + compile graph Shape -> Drop Shadow -> Output + static check).
  Runtime screenshot: clip effect Soft Black (bayangan lembut kanan-bawah), Hard Offset
  (bayangan keras), Neon Cyan (glow), dan clip full-frame opaque (tidak berubah); node graph
  Shape -> Drop Shadow -> Output untuk Soft Black, Pink Glow, dan Hard Offset; Node Editor
  menampilkan kartu `Drop Shadow` dengan 7 parameter (Offset X/Y %, Blur %, Opacity, Shadow
  R/G/B) dan thumbnail bayangan.

## Pipeline clip effect + Transform yang bisa di-drag-reorder - selesai
- **Model** (`src/rona/domain/model.h/.cpp`): `Clip::pre_transform_count` = jumlah entri awal
  `clip.effects` yang berjalan SEBELUM transform. `0` = urutan lama (image -> transform ->
  effects); `N` = semua effect sebelum transform; nilai di-clamp ke `effects.size()` lewat
  `clipPreTransformCount()`. Disimpan sebagai `"pre_transform_count"` hanya jika > 0 sehingga
  proyek lama tetap sama. Urutan pipeline: `image -> effects[0..pre) -> transform ->
  effects[pre..] -> layer effects -> output`.
- **Renderer** (`src/rona/engine/composition_source.cpp`, `src/extensions/effect/effect_filter.cpp`):
  - Effect di depan Transform dipasang sebagai OBS source filter `rona_fx` pada source clip
    (`syncClipEffects(source, clip.effects.data(), pre)`), sehingga OBS menerapkannya
    sebelum scene-item transform: gambar sudah ter-mask/ter-effect lalu di-scale/rotate/geser.
    Effect setelah Transform tetap lewat pipeline isolasi `applyEffectChain` seperti
    sebelumnya. Sinkronisasi pre-filter dilakukan di renderCanvas, renderProgramCanvas,
    renderPostFxLayers, renderSelectionCanvas, drawPreview, dan captureThumb.
  - `fxRender` (filter) kini mem-pre-multiply output (`premultiply_output`), mendukung Mask
    (uniform mask) dan Drop Shadow single-pass (`fx_kind == 11`, 25-tap disc Gaussian), serta
    cache signature menyertakan `mask_path`; `forgetClipEffects()` dipanggil sebelum source
    di-release agar pointer source yang dipakai ulang selalu disinkron ulang.
  - Clip node graph (`rona_nodes`) dengan pre-effect merender graph tanpa transform internal
    lalu memakai scene-item transform biasa (karena source filter OBS berjalan sebelum
    transform item); tanpa pre-effect tetap memakai transform internal seperti sebelumnya.
  - Urutan effect dievaluasi per segmen; `hasRenderableEffects`/`layerHasPostTransformEffects`
    hanya menghitung effect setelah Transform + layer effects untuk memilih pipeline isolasi.
- **UI** (`src/rona/ui/main_window.cpp`): panel Clip (media maupun sumber generik) kini memakai
  satu stack **Effects** berisi kartu Transform (judul `Transform`, tombol `P` reset, grip
  `≡`) di antara kartu-kartu effect sesuai urutan eksekusi. Header stack menampilkan
  `N effect + Transform - drag to reorder` dan tombol `Add effect...`.
  - **Drag & drop**: `EffectStackReorder` memulai `QDrag` dari header kartu (judul/grip),
    container stack menampilkan garis indikator posisi sisip dan menghitung indeks sisip dari
    posisi kursor; drop memanggil callback reorder yang menulis ulang `clip.effects` +
    `pre_transform_count` lewat `updateClipProps` lalu refresh. Contoh: Mask yang awalnya di
    bawah Transform di-drag ke atas Transform -> pipeline menjadi image -> mask -> transform
    -> output. Berlaku juga untuk stack effect layer & komposisi (tanpa kartu Transform).
  - Context menu header tetap menyediakan Move up / Move down dalam urutan visual yang sama
    (termasuk melewati Transform), dan tombol X menghapus effect sambil menyesuaikan
    `pre_transform_count`. Hook uji `RONA_FX_TEST_REORDER=1` memindahkan effect pertama di
    bawah Transform ke atasnya lewat jalur commit yang sama dengan drop.
- **Verifikasi**: `rona-tests` 3893 assertions / 95 test cases lulus (test round-trip
  `pre_transform_count`, clamp, dan default lama). Runtime screenshot: proyek dengan Mask
  sebelum Transform (pre_transform_count=1) menampilkan lingkaran kecil yang ikut
  di-scale/dirotasi (mask di source space lalu ditransform), sedangkan Mask setelah Transform
  menampilkan potongan lingkaran besar di canvas; Drop Shadow sebelum vs sesudah Transform;
  kombinasi Mask + Drop Shadow sebelum Transform; Selection/Preview Monitor ikut menampilkan
  hasil pre-mask; hook `RONA_FX_TEST_REORDER` pada proyek Mask-pos-transform mengubah output
  Composition Monitor menjadi hasil pre-mask dan kartu Mask berpindah di atas kartu Transform
  pada Clip inspector. Kartu Transform + stack tampil di Clip inspector klip media dan klip
  node graph.

## Collapse kartu effect / Transform untuk mempermudah reorder - selesai
- **UI** (`src/rona/ui/main_window.cpp`): setiap kartu effect (clip/layer/komposisi) dan kartu
  Transform kini punya tombol panah collapse/expand di kiri header (sebelum grip `≡`).
  Klik header kartu tanpa drag (di area judul/grip) juga men-toggle collapse; drag tetap
  memulai reorder. Saat collapsed hanya header yang tampil (body widget disembunyikan),
  sehingga stack menjadi ringkas dan kartu mudah di-drag melewati kartu lain, termasuk
  melewati Transform.
- **In-place**: collapse/expand hanya mengganti visibilitas body dan arah panah (tanpa
  rebuild inspector), sehingga posisi scroll tidak melompat dan state kartu lain tidak
  terganggu. Status collapse effect disimpan di `Effect::collapsed` (UI-only: tidak
  diserialisasi dan diabaikan oleh `operator==`, jadi tidak mengotori undo/proyek);
  status collapse Transform disimpan di `MainWindow::transformStackCollapsed_` (reset saat
  memilih clip lain). Status collapse tetap bertahan saat inspector di-rebuild (mis. setelah
  reorder/preset) karena tersimpan di data effect / member MainWindow.
- **Stabilitas drag controller**: `EffectStackReorder` sekarang di-parent ke host yang
  berumur panjang (bukan ke container stack) dan punya `detach()`/`isAlive()`; controller
  milik container lama di-detach dan dihapus saat rebuild berikutnya. Ini memperbaiki crash
  use-after-free saat container stack dihapus oleh rebuild dan lambda collapse yang menangkap
  pointer `EffectStackTransform` lokal pemanggil (kini nilai callback/state disalin ke nilai).
- **Verifikasi**: `rona-tests` 3899 assertions / 96 test cases lulus (test baru: `collapsed`
  tidak mempengaruhi equality/serialisasi). Runtime UI otomatis (klik pada band header
  terdeteksi): klik header Transform dan panah collapse sama-sama menyembunyikan body
  Transform (header Bright.Contrast naik ke bawah header Transform) lalu expand kembali;
  scroll tetap di tempat; collapse kartu Drop Shadow menyembunyikan semua slider-nya dan
  menampilkan panah collapsed; proses tetap hidup tanpa crash. Hook `RONA_FX_TEST_REORDER`
  tetap bekerja.

## Splash screen 20% layar + View -> About RONA (tampil saat aplikasi berjalan) - selesai

- **Ukuran splash 20% layar**: `SplashScreen` (`src/rona/ui/splash_screen.{h,cpp}`) mengambil
  `availableGeometry()` layar target (argumen `QScreen*` atau primary screen) dan
  menghitung `scale = min(availW * 0.20 / 1376, availH * 0.20 / 768)` lalu
  `setFixedSize(w, h)` dan center di available geometry. Tidak ada clamp minimum 640 lagi;
  di workarea 1920x1048 hasilnya 376x210 (19.6% x 20.0%), rasio artwork tetap.
  Digunakan untuk splash startup maupun About.
- **About mode**: `SplashScreen::setAboutMode(true)` menghentikan auto-fade di `tick()`,
  mengganti spinner footer dengan marker statis, dan menampilkan hint
  "Klik atau Esc untuk menutup" di kanan atas. Klik di mana saja (selain tombol
  "Buka Repo") atau Esc/Enter/Space langsung `dismiss()`; `beginFade()` menyalakan lagi
  `animTimer_` bila sudah dihentikan oleh selesainya update check, sehingga window
  benar-benar tertutup. `setUpdateInfo()` menghentikan `animTimer_` setelah state update
  selesai (Idle/Checking -> stop), jadi kartu About tidak beranimasi setelah settle.
- **Menu View**: `MainWindow::showAboutSplash()` + action `About RONA...`
  (objectName `aboutRonaAction`) setelah `Reset layout` + separator. Action membuat
  `SplashScreen(nullptr, targetScreen)` dengan `WA_DeleteOnClose`, mode About, status
  "Tentang RONA AV Sequencer", dan `UpdateChecker` anak splash yang memanggil `check()`
  lalu meneruskan `infoChanged` ke `setUpdateInfo`. Bila About sudah terbuka, action hanya
  me-raise/mengaktifkan window yang ada (single instance lewat `QPointer<SplashScreen>
  aboutSplash_`).
- **Verifikasi**: build sukses; `rona-tests` 3899 assertions / 96 test cases lulus.
  Runtime UI (hook `RONA_TEST_ABOUT=1` memicu action View -> About via QTimer):
  window `RONA AV Sequencer` muncul 376x210 di tengah workarea (posisi 771,418; 19.6% x
  20.0%), tetap terbuka >7 dtk (tidak auto-fade), kartu update selesai ke state
  "Info update tidak tersedia" dan frame statis (diff kosong 1 dtk kemudian), Esc dan klik
  menutup window About (fade selesai) sementara main window tetap hidup. `RONA_SPLASH_CAPTURE`
  startup tetap 376x210. Duplikat untracked `Splash Screen Background.jpg` di root
  teridentifikasi identik (SHA-256 sama) dengan `resources/branding/splash.jpg` dan dibiarkan.

## Tombol Play / Pause / Stop sebagai Global Transport - selesai

- **Play / Pause / Stop global**: tombol di Layer Control (`src/rona/ui/main_window.cpp`) tidak
  lagi hanya menyentuh layer/clip terpilih. `MainWindow::globalTransportStop()` menghentikan
  semua layer aktif (termasuk clip dari deck lain), membatalkan queue/antrean, me-silence
  clip aktif, mereset runtime semua layer, dan membekukan preview monitor. Tombol Play
  setelah stop meluncurkan column terpilih lagi; saat sedang pause Play hanya melanjutkan
  (playhead tidak di-restart). `globalTransportPause()` menjeda seluruh playback tanpa
  mengubah properti `direction` clip di model/proyek.
- **Flag runtime `MixState::transportPaused`**: diteruskan ke `MixView`, `ProgramView`, dan
  `PreviewView` (`src/rona/engine/mix_state.h`). Saat pause: jam BPM (`clock_.advance`) berhenti,
  antrean/autopilot ditunda, `enforceUiTransport()` mem-pause semua source (native media,
  node graph, preview, plus clip program Studio), `AudioClipSpec.rate = 0` membekukan voice
  AudioEngine (termasuk warp), dan track Layer Synth `playing = false` (menahan beat dan
  melepas note). Resume mengembalikan semuanya dari posisi beku.
- **Studio mode**: `enforceUiTransport()` sekarang juga memeriksa clip di snapshot program
  yang tidak ada di runtime live, sehingga pause/stop ikut berlaku untuk output program.
- **Indikator tombol**: `updateTransportButtons()` menjaga status checked tombol Play/Pause
  sesuai kondisi layer aktif dan `transportPaused_`.
- **Verifikasi**: `rona-tests` 3907 assertions / 97 test cases lulus (test baru: flag pause
  diteruskan ke view mix/program/preview). Runtime UI (project 2 layer aktif, hook sementara
  dihapus setelah uji): sebelum pause kedua layer aktif; setelah pause posisi media dan beat
  beku (0.250/0.208, beat 0.923 tetap sama setelah 1.4 dtk); Play melanjutkan kedua layer
  (beat maju, posisi maju); Stop membuat `activeLayers=0` untuk kedua layer dan preview
  `direction=2`; Play lagi memulai column terpilih dan kedua layer kembali aktif/berjalan.

## Perbaikan teks terpotong pada BPM dan parameter lain (audit clipping) - selesai

- **BPM terpotong**: `QDoubleSpinBox` BPM di toolbar (`bpmBox_`) dan Layer Control (`transportBpm`)
  sebelumnya `setFixedWidth(72/74)`; dengan QSS global `padding: 2px 6px` + tombol spin
  up/down, area `QLineEdit` internal hanya ~37px sehingga "120,0" terpotong. Keduanya
  dilebarkan ke 92px; sekarang "120,0" / "300,0" tampil penuh di kedua lokasi.
- **Audit widget runtime** (hook sementara, sudah dihapus): membandingkan lebar teks
  (`fontMetrics`) dengan area `QLineEdit` internal spinbox / area combo / label / tombol
  pada semua dock + Clip inspector dengan 5 effect (`bright_contrast`, `cloner`, `remove_bg`,
  `mask`, `drop_shadow`). Hasil awal menemukan: 2 BPM spinbox, tombol `RESYNC` terpotong
  jadi "...", label metadata file di Audio Clip Panel (elide manual belum ada), serta 13
  label parameter ModSlider terpotong (mis. "Clones / Columns", "Spill Suppress",
  "Auto Backdrop (0 Hue / 1 Border)", "Aspect Ratio", "Offset X (%)").
- **Perbaikan**:
  - Tombol `RESYNC` di Layer Control dilebarkan 30 -> 64px (tidak lagi "..."),
  - `ModSlider::setLabel()` menghitung lebar judul dari font: kolom standar 88px agar
    sejajar, label panjang boleh sampai 170px, elide + tooltip sebagai fallback;
    `valueEdit_` 48 -> 54px,
  - field parameter numerik yang sempit dilebarkan: Resolume OSC/Web port 68 -> 84px,
    fallback layers 58 -> 76px, columns 64 -> 84px; MIDI Out channel combo 58 -> 72px,
    MIDI Out offset spin 68 -> 92px (main window + MIDI Clip panel); Clip In/Out spin
    84 -> 104px; label nilai CompactRow 44 -> 52px dan label durasi/transisi 48 -> 56px,
  - label metadata Audio Clip Panel (`infoLabel_`) memakai `ElidedLabel` baru
    (`src/rona/ui/elided_label.h`): teks di-elide sesuai lebar dengan tooltip teks penuh.
- **Verifikasi**: build sukses; `rona-tests` 3907 assertions / 97 test cases lulus. Audit
  ulang (semua dock + FX) melaporkan 0 widget terpotong. Screenshot memastikan BPM toolbar
  & Layer Control menampilkan "120,0" penuh, tombol RESYNC utuh; smoke test aplikasi
  berjalan tanpa crash.

## Splash screen diperbesar ke 30% layar - selesai

- Mengikuti feedback splash terlalu kecil, fraksi ukuran dinaikkan dari 20% menjadi 30%
  (`kSplashScreenFraction = 0.30` di `src/rona/ui/splash_screen.cpp`) dengan rumus yang sama
  (`scale = min(availW*0.30/1376, availH*0.30/768)`, rasio artwork 1376x768, center di
  available geometry). Di workarea 1920x1048 hasilnya 563x314 (29.3% x 30.0%).
  Splash startup dan About (View -> About RONA) memakai ukuran yang sama.

## Pindah transport strip ke header + hapus duplikat menu - selesai

- Seluruh strip transport yang sebelumnya berada di bawah Layer Control (`layerTransport`
  di dalam dock Layer Control: Play/Pause/Stop global, BPM, nudge -, +, /2, x2, TAP,
  RESYNC, metronome, beat dots, undo/redo, FFT GAIN) dipindahkan ke toolbar header utama
  (`QToolBar "Main"`) di `src/rona/ui/main_window.cpp`.
- Duplikat dihapus: kontrol BPM lama di header (tombol -/+ BPM, spinbox BPM kedua, nudge
  -, +, dan TAP kedua) dihapus; sekarang hanya ada satu `bpmBox_` (dipakai semua handler
  project/BPM) plus satu set tombol transport. Baris transport di dalam dock Layer Control
  dihapus beserta `centralLayout->addLayout(layerTransport)`.
- Urutan header sekarang: Rona/alpha/nama komposisi | Play Pause Stop | BPM | - + | /2 x2
  TAP RESYNC | metronome | beat dots | Quantise + Layer + Add Media | spacer | Undo Redo
  FFT GAIN | Output Fullscreen Settings.
- Verifikasi: kompilasi sukses, runtime UI (binary verifikasi) header menampilkan strip
  lengkap sekali saja tanpa duplikat, dock Layer Control langsung berisi grid + Deck bar
  tanpa baris transport; aplikasi berjalan tanpa crash.

## Audio Clip Sample Gain terpisah dari volume layer / instrumen MIDI - selesai

- Di panel Audio Clip mode Sample, label "Gain" diganti menjadi "Sample Gain".
- Ditambahkan field `Clip::sample_gain_db` (default 0 dB, diserialisasi sebagai
  `sample_gain_db` di `src/rona/domain/model.cpp`) dan helper `core::sampleGainLinear()` di
  `src/rona/domain/gain.h`. `core::layerGain()` tetap memakai `clip.volume_db` saja, sehingga
  Sample Gain tidak mengubah volume layer maupun output instrumen MIDI di layer yang sama.
- Penerapan Sample Gain hanya pada audio sample clip itu sendiri:
  - jalur AudioEngine: volume `AudioClipSpec` untuk clip dikalikan
    `sampleGainLinear(slot->sample_gain_db)` (`MainWindow::syncAudioEngine`),
  - jalur playback native OBS (ffmpeg_source non-stretch): `obs_source_set_volume(source)`
    memakai `gain.audio * sampleGainLinear(clip->sample_gain_db)` (`enforceUiTransport`).
  - Track Layer Synth/MIDI tetap memakai `routedGain.audio` tanpa Sample Gain.
- Panel Audio Clip (`src/rona/ui/audio_clip_panel.{h,cpp}`): slider, label nilai, Reset Playback,
  dan `Edit::sampleGainDb/updateSampleGain` sekarang mengatur `clip.sample_gain_db`; tidak
  lagi menulis `clip.volume_db`; tooltip menjelaskan Sample Gain hanya untuk audio sample.
- Verifikasi: build sukses, `rona-tests` 3912 assertions / 97 test cases lulus (test baru:
  round-trip JSON `sample_gain_db` dan `layerGain`/`sampleGainLinear` memastikan Sample Gain
  tidak mempengaruhi gain layer/instrumen).

## Indikator hover / pressed / aktif untuk semua tombol header - selesai

- Toolbar header diberi `objectName` `ronaHeaderToolBar`; aturan QSS bertema di
  `src/rona/ui/theme.cpp` (`buildStyleSheet`) sekarang menata semua `QToolButton` dan
  `QPushButton` di header: keadaan normal (background/border control), `:hover`
  (background hover + border accent), `:pressed` (accentAlpha + border accent),
  `:checked` (isi accent + teks textOnAccent + bold), `:checked:hover`, `:focus`, dan
  `:disabled`.
- Style inline hardcoded untuk tombol Play/Pause dihapus; tombol transport memakai aturan
  bertema yang sama sehingga ikut berubah saat ganti tema. Tombol Play/Pause tetap
  checkable dan sinkron dengan status global transport; metronome checkable memakai
  indikator `:checked`; tombol Stop mendapat hover/pressed.
- Tombol Fullscreen dibuat checkable; status checked mengikuti output yang aktif di layar
  saat ini dan disinkronkan lewat sinyal `outputsChanged` (termasuk saat output ditutup
  dengan Esc/F11).
- Tombol undo/redo di header sekarang mengikuti enabled state `undoAction_`/`redoAction_`
  dan tooltip-nya menampilkan label aksi (mis. "Undo ..."), termasuk gaya disabled.
- Input header (QComboBox/QDoubleSpinBox/QSpinBox/QLineEdit) mendapat `:focus` border
  accent dan `QComboBox:on`; item QMenuBar mendapat `:hover` dan `:pressed`. Tooltip
  ditambahkan untuk Quantise dan Add Media yang sebelumnya belum punya.
- Verifikasi: build final sukses, `rona-tests` 3912 assertions / 97 test cases lulus;
  runtime capture header menunjukkan semua tombol berbingkai konsisten dan tombol Play
  aktif tersorot accent; aplikasi berjalan tanpa crash.

## Analisa bug & optimasi performa UI tick / hot path - selesai

- **Bug/hotspot: JSON node graph diparse sambil memegang `mix_.mutex`** di
  `updateNodeParamStream()`; render thread 60 fps bisa ikut tertahan. Sekarang kandidat clip
  dikumpulkan singkat di bawah lock, parsing graph + evaluasi modulasi dilakukan di luar
  lock, dan hanya FFT band untuk target yang benar-benar dimodulasi yang disalin (bukan
  seluruh map `mix_.clipFft`).
- **Hotspot: `updateClipModulation()` mengambil `mix_.mutex` lagi tiap tick** dan
  mengevaluasi semua `ModSlider` walau panel/section tersembunyi. Konteks modulasi kecil
  (`ModTickState`) sekarang di-snapshot dalam lock FFT yang sudah ada; fungsi berjalan
  tanpa lock tambahan, melewati panel/slider yang tidak visible, dan `clipProgressFor()`
  (query OBS media duration/position) hanya dipanggil untuk mode `ClipPosition` ? bukan
  untuk setiap slider Basic/FFT/BPM.
- **Hotspot: `updateVirtualInput()` menyalin seluruh `mix_.clipFft` dan mengambil lock
  tambahan per target tiap tick** walau tidak ada clip interaktif. Sekarang early-out
  sebelum menyalin konteks/FFT (sekaligus membersihkan state virtual input usang), lalu
  hanya menyalin band FFT untuk target yang butuh input dan memakai `activeSince` yang
  diambil sekali di lock awal.
- **Hotspot: `updateTransportButtons()` mengambil `mix_.mutex` tiap tick hanya untuk
  menghitung layer aktif**; tick sekarang meneruskan jumlah aktif yang sudah dihitung ke
  overload `updateTransportButtons(bool)`, sehingga tidak ada lock tambahan.
- **Hotspot: `gateNativeAudio()` mengalokasikan `unordered_set` tiap tick**; diganti
  `std::vector` kecil + early return bila daftar clip output aktif tidak berubah. FFT
  aggregation juga memakai vector kecil alih-alih `unordered_set` per tick.
- **Hotspot: `updateClipTransport()` memanggil query durasi/posisi OBS tiap tick walau
  Clip panel tersembunyi**; sekarang berhenti setelah durasi diketahui saat panel tidak
  tampil, membaca data clip UI-owned tanpa lock render tambahan, dan hanya lock saat
  benar-benar memperbarui metadata durasi.
- **Verifikasi**: build sukses; `rona-tests` 3912 assertions / 97 test cases lulus; smoke
  test aplikasi final berjalan tanpa crash.

## Node Editor: label port selalu tampil + UI datar ringan + perbaikan bug - selesai

- **Bug label port hilang**: di `NodeCanvas::paintOn()` (`src/nodes/editor/node_editor_window.cpp`)
  label port hanya digambar jika node sedang di-hover atau kabel sedang di-hover; saat drag
  kabel `hoverNode_` tidak ter-update sehingga label node tujuan tidak pernah tampil. Label
  semua port input/output sekarang selalu digambar (saat node tidak collapsed), dengan
  elide otomatis bila nama panjang; input dan output di baris yang sama berbagi lebar
  sehingga tidak saling menimpa.
- **Bug port parameter tersembunyi**: `visibleInputs()` menyembunyikan port Float untuk
  node Visual/MIDI kecuali sedang drag Float/cable terhubung/flag khusus; ini membuat
  banyak socket & label parameter hilang. Sekarang semua input port yang dideklarasikan
  node selalu ditampilkan (dan opsi context-menu "Show parameter ports" yang sudah tidak
  relevan dihapus).
- **Bug tinggi node**: `nodeRect()` sekarang mengambil `max(computedHeight, custom/default
  height)` agar resize manual tidak memotong baris port/label.
- **Bug hit-testing**: `hitPort()` memakai toleransi yang mengikuti zoom (10px layar),
  memeriksa node dari urutan teratas (reverse) dan quick-reject bounding box; `cableAt()`
  quick-reject bounding box sebelum membuat `QPainterPath`/stroker. `mouseMoveEvent` saat
  drag kabel memperbarui node target agar highlight tujuan terlihat.
- **Bug performa**: `rebuildStatuses()` membangun cache koneksi input/output dan index node,
  sehingga `portConnected()`/`nodeIndexFor()` tidak lagi memindai seluruh cable/node
  berulang kali saat paint/mouse move.
- **UI sangat ringan / tanpa banyak efek visual**:
  - `NodeCanvas` sekarang flat: antialiasing/smooth-pixmap dimatikan, tidak ada glow
    seleksi, drop-shadow/glow multi-pass pada kabel, rounded-rect berulang, atau hatch
    dekoratif; grid hanya satu; socket/flag/badge/frame berupa persegi datar.
  - Timer preview otomatis 10 fps dihapus; preview node hanya opt-in lewat flag `V` per
    node dan refresh manual (`refreshPreviewsNow`) tetap berfungsi untuk test hook.
  - Thumbnail kecil default di setiap node Visual dihapus; stylesheet Node Editor
    dijadikan datar tanpa border-radius.
  - Drag kabel tetap menyorot port input yang kompatibel (socket/label terang) dan
    meredupkan yang tidak kompatibel.
- **Verifikasi**: build final sukses; `rona-tests` 3912 assertions / 97 test cases lulus.
  Runtime capture Node Editor (`library/projects/effect-scopes.rona`, hook `RONA_NODES_OPEN`):
  seluruh label port Pattern (6 input + `out`) dan Output (`in`, `out`) tampil; UI flat
  ringan; hook `RONA_NODES_STATUS=1` lulus (`empty_badge=1 missing_badge=1 cleared=1
  previews=3`).

## Warna kategori berbeda di Node Editor - selesai

- `categoryColor()` di `src/nodes/editor/node_editor_window.cpp` sekarang memakai warna tetap yang
  berbeda dan tidak lagi dipetakan `ui::themedColor` (yang pada theme monochrome membuat
  semua kategori tampak abu-abu serupa):
  - **Visual**: oranye `#FF8A3D`
  - **Audio**: biru `#3DA5FF`
  - **MIDI**: ungu `#C77DFF`
- Warna kategori dipakai pada header tint node (alpha 58), stripe kiri 4px, border
  selected/hover, badge kategori di footer, ikon dot pada combo Add Node, dan header
  kategori di dropdown.
- `portColor()` juga memakai warna tetap agar tipe port/kabel tetap terbedakan di semua
  theme: Texture hijau `#2EE59D`, Audio kuning `#FFB020`, MIDI ungu muda `#D07CFF`,
  Float abu-abu `#AEB8C4`.
- Verifikasi: build sukses, `rona-tests` 3912 assertions / 97 test cases lulus.

## Flag B / V / L Node Editor benar-benar aktif - selesai

- **B = Bypass**: `core::CompiledGraph` mendapat penanda `bypassed`; `compileNodeGraph()`
  me-rewire kabel melewati node bypass (input pass-through: `in`, lalu `a`, lalu input
  pertama dengan tipe sama) ke node downstream, dan membuang output generator yang
  di-bypass (tidak ada input passthrough). Renderer visual (`renderVisual`), audio plan
  (`prepareAudioPlan`) dan preview melewati node bypass; Output node yang di-bypass
  menghasilkan frame kosong. Node bypass tetap redup di kartu + flag B aktif.
- **V = View**: timer preview otomatis (150 ms) hanya berjalan jika ada node yang
  mengaktifkan flag V (default tetap ringan/statis). V memperbesar area preview pada kartu
  node (semua tipe node); node Visual menampilkan thumbnail hasil render, node non-visual
  atau preview kosong menampilkan placeholder datar, dan node bypass menampilkan
  `BYPASSED`. V bisa di-toggle lewat flag kartu atau context menu "View preview".
- **L = Lock**: flag L / context menu "Lock node" mencegah drag, nudge, align, resize,
  delete, dan cut untuk node terkunci; flag tetap bisa diklik untuk unlock. Flag view
  memakai warna kategori; flag B/V/L memiliki tooltip saat hover dan cursor pointer.
- **Tooltip & context menu**: B/V/L menampilkan penjelasan saat hover; context menu node
  mendapat aksi "View preview" dan "Lock node".
- **Verifikasi**: build sukses; `rona-tests` 3924 assertions / 98 test cases lulus
  (test baru: bypass pass-through transform ke Output, mute generator bypass, flag bypass
  pada Output). Runtime screenshot dengan project uji (V aktif pada Pattern & Output)
  menampilkan preview besar dan flag V tersorot.

## Multi-selection flag B / V / L & collapse di Node Editor - selesai

- Menambahkan `NodeCanvas::applyDataFlagToSelection(clickedId, key, enabled, includeFrames)`:
  bila node yang diklik termasuk dalam multi-selection, flag diterapkan ke semua node
  terpilih sekaligus (state baru dihitung dari node yang diklik, jadi B/V/L/collapse
  menyalakan atau mematikan seluruh selection secara serempak). Bila node yang diklik
  tidak termasuk selection, hanya node itu yang berubah.
- Flag kartu B/V/L dan chevron collapse sekarang memakai helper tersebut; frame dilewati
  untuk bypass/view/collapse, sedangkan lock berlaku juga untuk frame.
- Context menu node: **Bypass**, **View preview**, **Lock node**, dan **Collapse body**
  menerapkan ke semua node terpilih dan menampilkan jumlah node terpilih, mis.
  "Bypass (3 selected)". Aksi multi lain yang sudah ada (delete, cut, copy, duplicate,
  disconnect, group frame, align/distribute, nudge) tetap berjalan.
- Verifikasi: build sukses, `rona-tests` 3924 assertions / 98 test cases lulus.

## Node Editor: pengaturan resolusi & format output visual - selesai

- Menambahkan baris **Visual Output** di bawah toolbar Node Editor
  (`src/rona/ui/node_editor_window.{h,cpp}`):
  - combo resolusi preset: HD 1280?720, Full HD 1920?1080, QHD 2560?1440,
    4K UHD 3840?2160, Vertical FHD 1080?1920, Square 1080?1080, Composition (sesuai
    ukuran komposisi), dan Custom;
  - spinbox Width/Height 16..4096 px (step 2) untuk ukuran tetap;
  - combo format/aspek: 16:9 Landscape, 9:16 Portrait, 1:1 Square, 4:3 Classic,
    21:9 Ultrawide, Custom. Mengganti format menyesuaikan/menukar lebar-tinggi agar
    rasio tepat; mengedit width/height otomatis memilih preset/format yang cocok.
- Nilai disimpan ke settings sumber `rona_nodes` clip sebagai `width`, `height`, dan
  `output_format`; MainWindow mengirim `SourceUpdate` sehingga `NodeGraphSource`
  merender output visual pada resolusi tetap tersebut (tidak lagi terpaksa 1280?720
  low-res). User preset (`captureUserPreset`) ikut menyalin `output_format`.
- Verifikasi: build sukses; `rona-tests` 3925 assertions / 98 test cases lulus (test
  round-trip user preset dengan `output_format`). Runtime screenshot Node Editor
  menampilkan baris Visual Output lengkap (HD 1280?720, 16:9 Landscape, 1280 ? 720 px).

## Node partikel 3D / point-cloud (Sparks / SwarmMotion) - selesai

- **4 node visual baru** di `src/nodes/core/node_graph.cpp` dan renderer
  `src/nodes/runtime/node_graph_source.cpp` (total node visual menjadi 38):
  - `points_generator` ? **Points Generator**: distribusi `sphere`,
    `sphere_volume`, `box`, `disk`, `ring`, `spiral`, `helix`, `grid`, dan `texture`
    (sampling PointCloudFromTexture lewat input `texture`); parameter Count (16..6000),
    Radius, Spread, Point Size, Thickness, Seed, Color A/B.
  - `particle_simulate` ? **Particle Simulate**: simulasi analitik/deterministik
    berbasis waktu dengan Lifetime, Emit Speed, Velocity Spread, Gravity, Turbulence,
    Turbulence Scale, Air Resistance, Swirl, Time Scale, Seed, Size Scale. Mendukung
    loop umur partikel, swirl, redaman udara, dan turbulensi noise sehingga cocok untuk
    efek sparks; deterministik untuk scrub/pause/preview.
  - `orbit_camera` ? **Orbit Camera**: Yaw, Pitch, Roll, Distance, FOV, Zoom, Auto Orbit
    (deg/s), Target X/Y/Z. Bisa dipasang inline di rantai partikel
    (`... -> orbit_camera -> particle_render`) atau sebagai input `camera` terpisah.
  - `particle_render` ? **Particle Render**: proyeksi 3D perspektif, ukuran & opasitas
    titik, glow, depth fade, size/fade over lifetime, additive blend atau alpha blend,
    depth sorting, background/backdrop opacity, Color A/B/C over lifetime; input opsional
    `sprite` (Particle Textures, dengan Atlas Frames 1..16 per umur) dan `gradient`
    (GradientTexture sebagai color ramp over lifetime).
  - Port partikel memakai tipe `Texture` agar compiler tetap strict dan bypass pass-through
    bekerja; payload `ParticleState` dibawa internal di `VisualRenderPool`.
- **2 node utilitas kontrol baru** (domain Audio, output Float):
  - `timer` ? **Timer**: mode `seconds`, `beats`, `pingpong`; Speed, Offset, Loop Length.
    Dievaluasi di visual evaluator sebelum fast-path live-audio sehingga tetap jalan di
    patch visual-only maupun audio.
  - `math_op` ? **Math / Vector**: operasi `add`, `subtract`, `multiply`, `divide`, `pow`,
    `min`, `max`, `sin`, `cos`, `abs`, `fract`, `floor`, `sqrt`, `negate`; input A/B
    (bisa dikabeli dari output Float), Scale, Bias.
- `nodeGraphIsStatic()` menandai seluruh node partikel/timer/math sebagai dinamis.
- Optimasi render: lookup table falloff radial 256 entri (tanpa sqrt/exp per piksel),
  fast-path additive opaque background, dan `glowExtent` lebih ringan. Pada contoh
  1500 partikel 1920?1080 terukur rata-rata ~21.6 ms/frame di mesin uji (sebelumnya
  ~93.7 ms/frame); preview 1080p berjalan ~58 fps.
- **Contoh proyek**: `library/projects/sparks-particles.rona` ? rantai
  `Points Generator -> Particle Simulate -> Orbit Camera -> Particle Render -> Output`
  pada 1920?1080 (16:9), siap dibuka dan dijalankan.
- Verifikasi: build sukses; `rona-tests` 3955 assertions / 99 test cases lulus (test
  compile chain partikel inline, kamera samping, Timer -> Math/Vector -> parameter
  partikel, penolakan tipe port salah, dan deteksi graph dinamis). Runtime screenshot
  contoh Sparks menampilkan partikel emas/oranye 3D; Node Editor menampilkan kartu
  node baru beserta panel parameter dan Visual Output 1920?1080.

## Template Node Editor untuk modul partikel 3D - selesai

- Menambahkan source family `particle_sparks` ("Particle 3D") di
  `src/extensions/source/source_catalog.cpp` dengan 5 preset template yang membangun graph lengkap
  siap pakai:
  - `sparks-gold` - **Sparks Gold 3D**: `Points Generator (sphere) -> Particle Simulate
    -> Orbit Camera -> Particle Render -> Output`, partikel emas/oranye.
  - `galaxy-swarm` - **Neon Galaxy Swarm**: sphere volume 1800 partikel, orbit lebih
    lambat, ditambah node `Gradient` sebagai color ramp over lifetime ke input
    `particle_render.gradient`.
  - `ember-vortex` - **Ember Vortex Funnel**: distribusi `helix`, swirl dan turbulensi
    tinggi, warna bara merah/oranye.
  - `pulsing-sparks` - **Pulsing Sparks - Timer + Math**: `Timer` (seconds, speed 3)
    -> `Math / Vector` (`sin`, bias 1) -> `particle_render.opacity`, contoh modul
    kontrol baru memodulasi partikel.
  - `texture-pointcloud` - **Texture Point Cloud**: `Pattern` (rings) -> input
    `texture` pada `Points Generator` dengan distribusi `texture`, contoh
    PointCloudFromTexture.
- Semua template muncul di menu **Templates** pada toolbar Node Editor
  (`src/nodes/editor/node_editor_window.cpp`) di grup terpisah setelah template Visual.
- Verifikasi: build sukses; `rona-tests` 4058 assertions / 100 test cases lulus
  (test baru membangun dan meng-compile kelima template, memeriksa rantai node,
  kabel Gradient/Timer-Math/Pattern-Texture, serta family name dan clip name).

## Bassline Generator: 8 gaya kick-bass dari tutorial - selesai

- Mempelajari tutorial "Every Genre's Kick Drum Explained In Detail"
  (`youtube.com/watch?v=rswG_lIggmY`): prinsip utama yang diterapkan adalah
  kick dan bass tidak boleh memperebutkan sub yang sama. Kick dalam (40 Hz) membuat bass
  duduk di atasnya (tech house); kick 50-60 Hz + rumble membuat bass tipis di mid dengan
  duck kuat (techno); bass rolling tersebar beberapa oktaf saat kick menguasai sub
  (melodic techno); kick lebih pelan dan bass sub/growl besar (dubstep); dua frekuensi
  bass terpisah satu oktaf mengapit kick (drum & bass); kick setengah beat pendek
  menyisakan offbeat bass (trance/psytrance); kick pendek dipadukan bass sustained
  sinkopasi (afro house); serta distorsi mid/high saat kick menguasai low end (hard
  dance/hardcore).
- **Node baru `bassline_generator` ("Bassline Generator")** di Node Editor
  (`src/nodes/core/node_graph.cpp`, `src/core/bassline_generator.{h,cpp}`,
  `src/nodes/runtime/node_graph_source.cpp`):
  - 8 profil genre: `tech_house`, `techno`, `melodic_techno`, `dubstep`,
    `drum_and_bass`, `trance`, `afro_house`, `hard_dance`.
  - `Kick Fundamental Hz (0=Auto)`; engine memilih register bass dari profil
    (`kickHz * bassRatio`) sehingga bass duduk di atas kick atau mengisi sub sesuai gaya.
  - Pattern deterministik 16-step x 1..4 bar, dengan Density, Variation/Fills,
    Octave/Fifth Jumps, Swing, Gate, Root, Scale (termasuk Pelog/Slendro), Seed.
  - Built-in voice memakai mesin Model D ladder synth: Tone/Brightness, Drive,
    Resonance, Sub Osc Level, Mid Osc Level, Decay, Release, Gain; ditambah duck
    sidechain yang mengikuti grid kick tiap genre, wobble LFO untuk dubstep, dan
    post-drive untuk hard dance/distorsi.
  - Output `audio` (built-in bass voice), `midi` (untuk synth eksternal seperti Wavetable
    atau Model D), dan `mod` (envelope untuk visual/telemetry). Input modulasi Float:
    `tone_mod`, `reso_mod`, `drive_mod`.
  - Terintegrasi di audio plan (MIDI stage + audio op), telemetry `nodeMod`, bypass,
    dan `nodeGraphIsStatic()` (dinamis).
- **Templates Node Editor**: 8 template baru di grup **Bassline Generator** pada menu
  Templates (Tech House, Techno, Melodic Techno, Dubstep, Drum & Bass, Trance,
  Afro House, Hard Dance). Tiap template berisi `Bassline Generator -> Audio Output`
  plus `Audio Ribbon / Lissajous -> Output` agar langsung terlihat dan terdengar.
- **Source family** `bassline_generator` ("Bassline Generator") juga ditambahkan ke
  katalog Sources pada section `av_bassline` dengan 8 preset yang sama.
- Verifikasi: build `rona-tests` sukses; **4897 assertions / 102 test cases lulus**
  (test baru: spec node, compile graph audio langsung dan via MIDI ke synth, seluruh 8
  genre menghasilkan pattern non-overlap + event MIDI + audio non-silent, sidechain
  mengikuti kick grid dan bisa dimatikan, serta semua template keluarga
  meng-compile). Runtime `rona_verify.exe` pada proyek uji Tech House: log audio
  menghasilkan peak/rms nonzero (contoh peak 0.194 / rms 0.144), visual Audio Ribbon
  tampil di preview 1280x720 pada 60 fps, dan Node Editor menampilkan kartu Bassline
  Generator beserta seluruh parameter.

## MIDI Clip Editor: library Bass Style untuk generator bassline - selesai

- Menerapkan prinsip tutorial kick/bass ke generator MIDI Clip (`Random Part` di panel
  **Tools > Generate**) melalui library **Bass Style** baru:
  - `Tech House - Above Kick`, `Techno - Mid Drive`, `Melodic - Rolling 16th`,
    `Dubstep - Half-Time Growl`, `Drum & Bass - Octave Sub`, `Trance - Offbeat`,
    `Afro House - Syncopated`, `Hard Dance - Distorted` (8 style, ID sama dengan profil
    `bassline_generator`).
  - Combo **Bass Style** muncul di rail Tools saat Part = Bassline. Pilihan
    `Auto (Genre A/B)` mempertahankan generator lama; memilih style khusus menonaktifkan
    Genre A/Mix With dan memakai pattern, register, sub/mid balance, serta groove dari
    style tersebut.
  - `Surprise` sekarang juga merandom Bass Style (85% memilih salah satu dari 8 style,
    15% Auto), Density, Variation, Seed, dan Genre A/B; `Reroll` tetap mengacak seed
    sehingga variasi frasa tiap style terus baru.
  - Core `generateMidiPart()` mendapat field `MidiPartGenOptions::bass_style` dan
    `midiBassStyles()`; style khusus membangun `BasslineConfig` + engine pattern lalu
    mengonversi `BasslineNote` menjadi `MidiClipNote` (monophonic, non-overlap, mengisi
    seluruh panjang clip, repeat 4-bar untuk clip panjang, transpose Octave -1/0/+1).
    Semua 10 scale MIDI Clip dipetakan tepat, termasuk Lydian, Mixolydian, dan Harmonic
    Minor lewat custom mask; Pelog/Slendro memakai mode aslinya.
  - Quick action **Random Bassline Clip** di menu Add Media sekarang memutar 8 style tutorial
    dan membuat clip 8 beat, bukan selalu techno generik.
- Verifikasi: build `rona-tests` sukses; **5991 assertions / 103 test cases lulus**
  (test baru: 8 style unik, pattern non-overlap dalam skala, seed Reroll berbeda,
  transpose oktaf, seluruh 10 scale tetap in-key, clip 20 beat repeat pola, fallback
  legacy tetap jalan). Runtime screenshot MIDI Clip editor menampilkan rail Generate
  dengan Part Bassline, combo **Bass Style** aktif memilih "Tech House - Above Kick",
  dan Genre A/Mix With dinonaktifkan.

## Node Editor: kategori Visual Source, Visual FX, Audio Instrument, Audio FX, Utility, MIDI - selesai

- Kategori node diperhalus dari 3 grup (`Visual`, `Audio`, `MIDI`) menjadi 6 grup di
  `NodeCategory` (`src/nodes/core/node_graph.h`):
  - **Visual Source** (`VIS`, oranye `#FF8A3D`): 23 generator/source visual (Solid,
    Gradient, Noise, Shape, Image, SVG, Text, Pattern, Particle Morph, Parametric 3D,
    Points Generator, Particle Render, dll.).
  - **Visual FX** (`VFX`, emas `#FFD23D`): 13 effect visual (Transform, Animation
    Transform, Blend, Bright.Contrast, Colorize, Visual FX, Trails, Kaleidoscope, Cloner,
    Audio Displace, Color Map, Drop Shadow, Switcher).
  - **Audio Instrument** (`INST`, biru `#3DA5FF`): 10 sumber/synth audio (Oscillator,
    Noise Audio, Drum Player, Poly/Acid Synth, Drum Machine, Bassline Generator,
    Karplus-Strong, Model D, Metallic Resonator, Wavetable).
  - **Audio FX** (`AFX`, mint `#2EE59D`): 8 pemroses audio (Filter, Gain/Pan, Live
    Granulator, Beat Stutter, Freeverb, Multitap Delay, Sidechain Pumper, Transient
    Shaper).
  - **Utility** (`UTIL`, silver `#AEB8C4`): 8 kontrol/I-O (Timer, Math/Vector, Envelope,
    LFO, Audio Analyze, Audio Output, Output, Group Frame).
  - **MIDI** (`MIDI`, ungu `#C77DFF`): 13 node MIDI (sequencer, arpeggiator, MIDI In/Out,
    dll.).
- Pengelompokan ini otomatis dipakai di search palette (Tab/double-click), submenu
  "Add node" klik kanan, combo tipe node di toolbar, header/warna kartu node, dan badge
  footer kartu (`VIS`, `VFX`, `INST`, `AFX`, `UTIL`, `MIDI`). Warna kategori tetap fixed
  dan kontras di semua tema, termasuk Rona Monochrome.
- Verifikasi: build `rona-tests` dan `rona.exe` sukses; **6030 assertions / 103 test
  cases lulus** (test kategori memeriksa 6 grup, jumlah 23/13/10/8/8/13, label badge, dan
  pemetaan node kunci). Runtime screenshot search palette Node Editor menampilkan header
  **Visual Source** dengan dot oranye serta node Audio Output/Audio FX/MIDI memakai dot
  kategori masing-masing.

## Restrukturisasi folder project - selesai

- `src/core`, `src/render`, `src/rona/ui`, `src/rona/platform` dipecah menjadi:
  - **Core Rona** (`src/rona/{domain,project,engine,platform,ui}`)
  - **Core Node** (`src/nodes/{core,runtime,editor}`)
  - **Modul Node** (`src/nodes/modules/{visual/source,audio/instrument,audio/sequencer,audio/shared,midi}`)
  - **Source, Effect & Plugin** (`src/extensions/{source,effect,plugin,templates}`)
- **Aset** dipisah menjadi `resources/` (runtime wajib: branding, dashboard, fonts, drums,
  shaders/isf) dan `media/` (slot aset demo/tutorial: audio, images, fonts, midi, svg,
  video, documents). `RONA_RESOURCES_DIR` ditambahkan dan `Paths::resourceDir()` dipakai
  untuk icon, splash, font, dashboard, drum kit, dan shader ISF.
- **Library**: `library/projects/` dipindah ke `library/projects/`; scaffold `library/nodes/`
  (kategori mengikuti palette), `library/templates/`, dan `library/plugins/` ditambahkan
  beserta README konvensi demo per node.
- Root dibersihkan dari file scratch (`probe*.obj`, `sender_probe.obj`, `build-activity.log`,
  duplikat splash, `pinned/`, `reference/`, `installer/`). `Rona logo.jpg` dipindah ke
  `resources/branding/rona-logo.jpg`.
- Include path (317 include) dan CMake source list diperbarui. Build `rona-tests` dan
  `rona.exe` sukses; `rona-tests` 6030 assertions / 103 test cases tetap lulus. Staging build
  sekarang menyalin `resources/` ke `bin/64bit/resources/`.

## Phase 4: ekstraksi modul node - tahap 1 - selesai

- **Node catalog registry**: `src/nodes/core/node_registry.{h,cpp}` (`NodeRegistry`) menggantikan
  `buildNodeTypes()` monolit di `node_graph.cpp`. Modul mendaftarkan `NodeTypeSpec` lewat
  `NodeSpecRegistrar`; registry membangun katalog sekali, menerapkan kategori akhir, dan
  dipakai oleh `nodeTypeSpecs()` / `findNodeType()`.
- **Spec builder bersama**: helper `floatParam`, `colorParam`, `choiceParam`, `visualNode`,
  `audioNode`, dll dipindah dari `node_graph.cpp` ke
  `src/nodes/core/node_spec_builder.{h,cpp}`.
- **75 spesifikasi node dipecah ke 7 file modul** sesuai kategori/folder:
  - `nodes/modules/visual/source/visual_source_nodes.cpp` (19 node)
  - `nodes/modules/visual/fx/visual_fx_nodes.cpp` (13 node)
  - `nodes/modules/visual/particles/particle_nodes.cpp` (4 node)
  - `nodes/modules/audio/instrument/audio_instrument_nodes.cpp` (10 node)
  - `nodes/modules/audio/fx/audio_fx_nodes.cpp` (8 node)
  - `nodes/modules/utility/utility_nodes.cpp` (8 node)
  - `nodes/modules/midi/midi_nodes.cpp` (13 node)
  - `node_graph.cpp` menyusut dari ~1900 menjadi ~778 baris dan kini fokus pada graph model,
    serialisasi, validasi, bypass, dan compiler.
- **Particle pipeline** dipindah dari `node_graph_source.cpp` ke
  `src/nodes/modules/visual/particles/particle_pipeline.{h,cpp}` (state, generator, simulasi,
  orbit camera, renderer partikel). Runtime tetap memanggil fungsi modul yang sama.
- **Utility control runtime**: evaluasi `timer` dan `math_op` dipindah ke
  `src/nodes/modules/utility/utility_control.{h,cpp}` dan diuji langsung di
  `core_model_test`.
- Verifikasi: build `rona-tests` dan `rona.exe` sukses; **6040 assertions / 104 test cases
  lulus**; runtime `library/projects/sparks-particles.rona` tetap merender partikel 60 fps.
- Sisa untuk tahap berikutnya: memecah branch evaluator visual/audio dan audio plan di
  `nodes/runtime/node_graph_source.cpp` per modul (mulai dari audio instrument/FX,
  sequencer/MIDI, lalu visual source/FX), serta memecah `node_editor_window.cpp`.

## Phase 4: ekstraksi modul node - tahap 2 (audio runtime & bassline module) - selesai

- **Audio runtime dipisah dari `node_graph_source.cpp`** ke
  `src/nodes/runtime/audio_runtime.{h,cpp}`: tipe `AudioNodeState`, `PreparedAudioPlan`,
  `AudioOpKind`, `MidiStageKind`, `PreparedAudioOp`, `PreparedMidiStage`, serta
  `prepareAudioPlan()` dan `renderAudioBlock()`.
- `LiveAudioTelemetry` dipindah ke `src/nodes/runtime/live_audio_telemetry.h` agar dipakai
  bersama runtime visual dan audio.
- `node_graph_source.cpp` menyusut dari ~5270 menjadi ~3670 baris dan kini fokus pada
  visual runtime + OBS source wrapper.
- **Bassline Generator runtime module**: logika configure MIDI stage, op preparation,
  evaluasi pattern, trigger/render sample, dan telemetry dipindah ke
  `src/nodes/modules/audio/instrument/bassline_generator/bassline_runtime.{h,cpp}`.
  Audio runtime hanya memanggil fungsi modul.
- Verifikasi: build `rona-tests` dan `rona.exe` sukses; **6040 assertions / 104 test cases
  lulus**; runtime demo bassline (`library/nodes/audio/instrument/bassline_generator/demo.rona`)
  menghasilkan audio nonzero setelah trigger (peak 0.067 / rms 0.024 pada log uji).
- Tahap berikutnya: ekstrak kelompok audio instrument/FX/utility lain dari `audio_runtime.cpp`
  ke modul masing-masing, lalu sequencer/MIDI dan visual source/FX.

## Phase 4: ekstraksi modul node - tahap 3 (audio utility runtime) - selesai

- Runtime untuk node utility audio diekstrak dari `nodes/runtime/audio_runtime.cpp` ke
  `src/nodes/modules/utility/audio_utility_runtime.{h,cpp}`:
  - `prepareAudioUtilityOp()` untuk `lfo`, `envelope`, `audio_analyze`, `audio_output`
  - `renderLfoSample()`, `renderEnvelopeSample()`, `renderAudioAnalyzeSample()`,
    `renderAudioOutputSample()`
- `audio_runtime.cpp` memanggil helper modul; perilaku audio (LFO wave, envelope ADSR,
  audio analyze, gain/pan output) dipertahankan.
- Verifikasi: build `rona-tests` dan `rona.exe` sukses; **6040 assertions / 104 test cases
  lulus**.

## Phase 0: perf metrics & baseline - selesai

- Modul baru `src/rona/platform/perf_metrics.{h,cpp}` (opt-in lewat `RONA_PERF=1` /
  `RONA_PERF_LOG=1` / `RONA_PERF_HUD=1`): ring buffer lock-free untuk waktu frame, render
  composition/preview, node render, upload tekstur, blok audio engine/node, UI tick, xrun,
  peak/RMS, plus statistik p50/p95/max per tipe node visual.
- Hook di `node_graph_source.cpp` (renderVisual, upload, audio node thread), `audio_engine.cpp`
  (blok mixer), `composition_source.cpp` (frame interval, frame drop, composition/preview),
  dan `main_window.cpp` (UI tick + HUD status bar opsional).
- Baseline awal dicatat di `docs/performance-baseline.md` (sparks-particles & demo AV 4 layer).

## Phase 1: render-once + per-node static cache + precompiled visual plan - selesai

- `nodeIsDirectlyTimeDependent()` di `nodes/core/node_graph.{h,cpp}` memecah klasifikasi
  node statis/dinamis per node; `nodeGraphIsStatic()` memakai helper yang sama.
- `VisualRenderPool` menyimpan `VisualPlanStep` yang dibangun sekali per `graphVersion`,
  ukuran, dan mode preview: spec node, bypass, skip, pointer input map, serta flag
  `cacheable` hasil propagasi dependency temporal lewat semua kabel (termasuk modulasi
  float dari node audio).
- Node visual statis yang seluruh inputnya statis dirender sekali lalu dipakai ulang dari
  slot image miliknya; cache diinvalidasi saat graph/ukuran/preview berubah dan dimatikan
  saat clip transform vector-final non-identity.
- Lambda `inputImagePtr`/`inputWiredImagePtr`/`inputParticlePtr`/`evalParam` memakai pointer
  input hasil precompile (tanpa lookup map per panggilan).
- Verifikasi: `rona-tests` **6060 assertions / 105 test cases lulus**; smoke rc 0;
  demo AV: composition p50 40 -> 22-24 ms, node render p50 5,6 -> 3,3 ms, p95 22 -> 14-16 ms;
  uji cache graph dinamis: renderVisual p50 0,01 ms setelah frame pertama.

## Phase 3: unified audio callback (bagian 1) - node graph audio on mixer thread - selesai

- `AudioEngine` kini memiliki registry lock-free (`NodeGraphAudioProducer`, maks. 64)
  yang dirender langsung di thread mixer 48 kHz setelah scene/mixer block dan sebelum
  push ke OBS/ASIO. Tidak ada lagi audio thread per `rona_nodes` saat engine berjalan;
  thread fallback hanya dibuat bila AudioEngine belum/tidak tersedia.
- `unregisterNodeGraphAudio()` menunggu dua batas blok audio (grace period) sebelum
  source dihancurkan, sehingga pointer producer aman dilepas tanpa lock di audio thread.
- `NodeGraphSource` mempublikasikan snapshot graph (`NodeAudioGraphSnapshot` berisi
  compiled graph + versi) dan `MidiClipData` lewat atomic raw pointer; snapshot lama
  disimpan di daftar retired dan dibebaskan setelah dua blok audio. Audio callback tidak
  lagi mengambil `graphMutex`/`clipMidiMutex` dan tidak menyalin `shared_ptr`.
- Scratch buffer audio per source dialokasikan sekali (512 frame) dan dipakai ulang.
- Gain/pan/mute node graph kini diterapkan di mixer (`setNodeGraphAudioLevels` dari
  `enforceUiTransport`), sehingga audio node mengikuti layer/clip gain, pan, bus,
  crossfader, dan master sama seperti sumber lain. Preview clip tetap senyap.
- Verifikasi: `rona-tests` **6060 assertions / 105 test cases lulus**; smoke rc 0;
  demo bassline: audio node nonzero (peak blok ~0,17, `rona-perf` peak mixer 0,008 / rms
  0,005), `xrun=0`, `nodeaudio` p50 0,17 ms; log `RONA_NODES_AUDIO_LOG` tetap berjalan.
- Sisa Phase 3: voice pooling/zero-allocation penuh (preprepare `AudioNodeState` dan
  `PreparedAudioPlan` di luar audio thread, hilangkan lock `publishMutex` di
  `LayerSynthEngine`), dukungan block 64/128/256 untuk ASIO/WASAPI, dan meter latensi.

## Phase 3: unified audio callback, voice pool, low-latency block size - selesai

- **Graph audio siap di luar audio thread**: `NodeAudioGraphSnapshot` membawa `compiled`,
  `states` (`AudioNodeState`) dan `PreparedAudioPlan` yang sudah dibangun lewat
  `prepareAudioPlan()` di thread publisher/UI. Restart/stop/seek membangun snapshot baru di
  luar audio thread; audio callback hanya swap pointer lewat atomic, tanpa resize/alloc/
  prepare plan di hot path. `renderAudioBlock()` kini menerima jumlah frame eksplisit
  sehingga mendukung blok 64/128/256/512.
- **Lock-free publish**:
  - `LayerSynthEngine` tidak lagi memakai `publishMutex` di `renderBlock()`; snapshot
    `PublishedTracks` dipublikasikan lewat atomic raw pointer + retired list 2 blok.
  - `AudioEngine` scene snapshot juga lock-free (atomic raw pointer + grace 2 blok), jadi
    mixer tidak lagi mengunci `sceneMutex_` tiap blok.
  - Playhead/status/FFT/seek scratch map di mixer memakai ulang kapasitas (tanpa alokasi
    map baru tiap blok); `seen` clip memakai array tetap.
- **Voice pool & prewarm**:
  - `LayerSynthEngine` memesan 64 `LayerVoiceRuntime` + `FftAnalyzer` sejak konstruksi,
    reserve FX chain; tidak ada resize vector voice di audio thread.
  - Engine instrumen built-in (`drum_player`, `drum_synth`, `model_d`, `wavetable`,
    `poly_synth`, `karplus_strong`, `metallic`) di-prewarm di UI thread pada `setTracks()`
    dan diserahkan lewat atomic per-voice; pindah jenis instrumen memanggil `allNotesOff()`
    tanpa reset/dealloc di audio thread.
  - Node graph audio scratch per source tetap dialokasikan sekali (512 frame) dan dipakai
    ulang untuk blok lebih kecil; MIDI event dalam blok sudah sample-offset.
- **Block size & latency**:
  - Mixer mengikuti buffer ASIO aktif (64/128/256/512 frame, clamp 512 untuk driver lebih
    besar); fallback OBS/WASAPI tetap 512 frame.
  - Target antrean ASIO menyesuaikan buffer perangkat (bukan tetap 4096 frame), sehingga
    latensi ASIO 128 frame ~6 ms estimasi (device + queue + mixer block) dan 64 frame ~4 ms.
  - API baru `AudioEngine::mixBlockFrames()`, `AudioEngine::estimatedOutputLatencyMs()`;
    label "Estimated latency" di Preferences > Audio; field `lat=` di log `RONA_PERF`;
    `mixBlockFrames` / `estimatedLatencyMs` di MCP `audio.status`.
  - Test hook: `RONA_AUDIO_BLOCK=64|128|256|512` memaksa ukuran blok mixer tanpa hardware
    ASIO.
- Verifikasi: `rona-tests` **6060 assertions / 105 test cases lulus**; `RONA_SMOKE=1` rc 0;
  demo AV 4 layer peak audio 0,24 / rms 0,14, xrun 0; bassline demo pada blok 128/256:
  audio nonzero, xrun 0, `lat=` terbaca (2,7 ms untuk 128 blok di jalur OBS).

## Optimasi editing slider (audio glitch saat edit) - selesai

- **UI coalescing**:
  - Slider macro instrumen di MIDI Clip panel kini hanya memperbarui model + label secara
    langsung; `commitUndo`, `refreshLayerPanel`, `refreshMidiClipPanel`, `refreshGrid`, dan
    `applyPreviewSource` dijalankan sekali setelah drag berhenti (timer 80 ms, token).
  - Slider opacity/volume/master layer tidak lagi memanggil `refreshGrid()` tiap
    `valueChanged`; cukup update model.
- **Audio thread diamankan dari lock UI**:
  - `publishIntents()` tidak lagi membangun/mengalokasikan merged status map di dalam
    `statusMutex_`.
  - `publishPlayheads()`, `clipFft`, dan `publishStatus()` memakai `try_to_lock` di audio
    thread (skip satu blok bila UI sedang membaca), bukan menunggu UI.
  - `consumeNodeGraphAudio()` melewati mutex saat antrean fallback kosong; `takeSeek()`
    memakai atomic `pendingSeeks_` agar blok tanpa seek tidak mengambil `seekMutex_`.
  - Lookup warp cache pada `ensureVoice()` memakai voice yang sudah ada sebelum menyentuh
    `decodeMutex_`.
- **Konfigurasi instrumen/FX dipindah ke UI thread**:
  - `LayerSynthEngine::setTracks()` mem-parse semua config synth/FX menjadi struct POD
    (`PreparedInstrumentConfigs`/`PreparedFxConfigs`) di published snapshot; audio thread
    hanya memanggil `configure(struct)` saat parameter berubah.
  - `DrumPlayerEngine::configure()` hanya memanggil `syncPadSamples()` jika routing pad
    (category/sample_index/custom_path) berubah, bukan setiap slider parameter.
- **Smoothing gain/pan**:
  - Ramp linear per blok untuk master/layer/pan di `LayerSynthEngine`, volume/pan/master
    media voice di `AudioEngine`, dan gain/pan node graph audio, menghilangkan zipper noise
    saat slider digerakkan.
- **Instrumentasi**:
  - `RONA_PERF=1` menambah metrik `wake=p50/p95/max` untuk keterlambatan bangun thread
    audio (mendeteksi starvasi CPU/UI meski durasi render blok `audio` terlihat kecil).
- Verifikasi: `rona-tests` **6060 assertions / 105 test cases lulus**; `RONA_SMOKE=1` rc 0;
  demo AV tetap berjalan dengan `xrun=0`, `wake p95 ~1.9 ms`.


## Video trim BPM snap & tight loop repeats

- Clip → Transport now has a **BPM Snap** toggle + grid selector (`1/32`, `1/16`, `1/8`, `1/4`, `1/2`, `1 beat`,
  `2 beats`, `1 bar`). With snap on (default), dragging **In** snaps to the beat grid and
  dragging **Out** snaps to a whole number of beats measured from In, so the loop duration
  is always an exact number of beats at the current project BPM (hold Alt to bypass).
  Duration +/- buttons step by one grid step, and the Duration readout shows both seconds
  and beats.
- Forward Loop media clips with an In/Out trim now run on the engine clock + native
  `rona_media` decoder (`core::clipNeedsPreciseTrimLoop` / `clipUsesEngineLoopVideo`)
  instead of OBS `ffmpeg_source` whose loop boundary was chased by UI-thread seeks. The
  engine loops sample-accurately (`TransportClock` folds the overshoot) and the picture
  follows the same source-time playhead, so repeated loops no longer drift off-beat.
  Untrimmed native loops keep the OBS looping fast path. Warped clips keep the warp path.

- The **Audio Clip Editor** tab shares the same **BPM Snap** toggle + grid selector in its
  header (state is synced with the Clip Transport controls). With snap on, dragging the
  waveform trim brackets (Sample mode) snaps In to the beat grid and Out to whole beats
  from In; the Warp page's play-start/play-end brackets snap to the beat grid and whole
  beat spans; typed In/Out values snap the same way. Hold Alt while dragging to bypass.
