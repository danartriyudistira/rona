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
- **Cables**: dihapus dari daftar source baru (Sources dan menu sel); project lama yang
  berisi clip Cables tetap dibuka dan editornya tetap jalan.

## Plugin Cables Standalone - selesai

Cables diperlakukan sebagai plugin, bukan source bawaan:

- Katalog bawaan menunjuk rilis resmi GitHub `cables-gl/cables_electron` 0.12.1
  (MIT), asset Windows `cables-0.12.1-win-x64.zip` (~315 MB) dengan SHA-256 yang
  dipatok. Isi ZIP portable dan menaruh `cables.exe` di root.
- Preferences > **Plugins**: status, versi, publisher, lisensi, ukuran, progress
  download, cancel, Disable, Remove, dan Reveal folder.
- Enable pertama kali mengunduh ZIP lewat Qt Network, memverifikasi SHA-256,
  mengekstrak otomatis ke `<Rona>/plugins/cables/`, menulis `plugin.json`, lalu
  mengaktifkan plugin. Tidak ada extract/install manual.
- Plugin nonaktif secara default. Reminder sekali per versi; project lama dengan
  clip Cables tetap dibuka dan menawarkan Enable.
- Cables baru muncul di **Sources** setelah plugin terinstal dan aktif. Project
  lama yang sudah berisi clip Cables tetap dirender.
- `installer/plugins/cables/` bisa diisi ZIP hasil ekstrak untuk instalasi offline;
  build menyalinnya ke samping `rona.exe`. Jika kosong, RONA mengunduh.
- Fallback lama tetap dibaca: `cables.ini` dan `C:\Program Files\cables\cables.exe`.
- `.syntetika` tetap membawa `cables_patch` dan export HTML beserta asetnya.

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
  `src/render/node_graph_source.cpp` serta `tickPreviews()` di `src/ui/node_editor_window.cpp`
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
`src/core/midi_sequencer.h` & `src/core/midi_sequencer.cpp`):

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
- **Instrumen Pendamping (`Poly / Acid Synth` & `Drum Machine`)** (`src/core/instrument_dsp.h`
  & `src/core/instrument_dsp.cpp`):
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

## Contoh Cables: GltfLoader - selesai

**Status: diparkir.** Flag `kCablesEnabled` di `src/ui/feature_flags.h` dimatikan. Source
Cables, tab Plugins, Editor, workspace, dan reminder disembunyikan. Kode, plugin manager,
dan dukungan project lama tetap ada untuk pengembangan berikutnya.

`examples/cables-gltf-loader.syntetika` memakai patch publik
[GltfLoader Example](https://cables.gl/edit/Wy3aN4):

- Export HTML Cables beserta `DamagedHelmet.glb`, `js/patch.js`, dan aset lain ikut
  dipaketkan ke `.syntetika`; clip tampil offline tanpa plugin.
- Panel Clip menambah baris **URL** untuk memutar patch publik lewat
  `https://cables.gl/view/<id>`; mengisi URL akan melepas export lokal.
- Project yang menyimpan halaman HTML sebagai path relatif sekarang di-resolve kembali
  ke file hasil ekstraksi saat dibuka (sebelumnya hanya URL `file://` yang ditulis ulang).
- Plugin Cables hanya perlu untuk mengedit patch lewat tombol **Editor**. Editor memakai
  argumen `--patch=<file>`; contoh GltfLoader ikut membawa `.cables` sehingga node langsung
  terbuka.
- Clip Cables sekarang memakai **Virtual Input** yang sama dengan HTML: Scroll, Mouse X/Y,
- Clip Cables baru mendapat **workspace** di `Documents/Rona/Cables/<uuid>/`. Panel
  menampilkan Folder (Reveal/Scan). Saat user menyimpan `.cables` dan export
  `index.html` ke folder itu, RONA meng-attach patch dan output secara otomatis
  (folder watcher), lalu ikut memaketkan keduanya saat project disimpan.
- Editor membuka patch yang sudah ter-attach dengan `--patch=`. Untuk clip baru yang
  belum punya patch, Cables terbuka kosong; user membuat node lalu menyimpan/export
  ke workspace. Cables Standalone tidak menyediakan output video eksternal, jadi
  RONA menampilkan HTML hasil export, bukan frame live dari editor.
  dan Click left/middle/right, termasuk rekaman gerakan mouse.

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
- Font: Inter (tabular `tnum`) + Zen Dots, dimuat dari `assets/fonts`; fallback Segoe UI.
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
(`src/render/html_server.cpp`, `127.0.0.1` port acak) dan sebuah skrip disuntikkan sebelum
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

### Source Cables (offline, export standalone)

Sumber baru **Cables** untuk patch dari [cables.gl](https://github.com/cables-gl/cables) yang
dijalankan **offline**: desain di aplikasi **Cables Standalone** (Electron), export sebagai
standalone HTML, lalu Rona merendernya lewat pipeline browser source yang sudah ada.

- **Sources → Cables** (atau drop) membuat clip `type: "cables"`, `id: "browser_source"`.
  Tanpa export, clip menampilkan halaman placeholder "Attach a standalone export".
- Section **Source** untuk clip Cables: **Export** (path), **Patch** (path .json opsional),
  **Cables app** (path aplikasi, disimpan di `settings/cables.ini` per mesin), tombol
  **Editor**, **Attach export…**, **Reload export**.
- **Editor** menjalankan Cables Standalone; kalau path patch diisi, file itu ikut dikirim
  sebagai argumen (kalau aplikasinya tidak menerima argumen, patch dibuka dari UI Cables).
- **Attach export** menyimpan `url` file lokal + `cables_export`; renderer memakai
  `html_server` (serve file lokal) seperti HTML clip.
- **Auto-reload**: `QFileSystemWatcher` memantau file export. Saat Cables menulis export baru,
  Rona mengirim ulang settings; URL yang diserve memakai cache-buster `?v=<mtime>` sehingga
  `browser_source` benar-benar memuat ulang. **Reload export** melakukan hal yang sama manual.
- **Packaging**: halaman export + asetnya ikut lewat `htmlBundle`; file patch (.json, kalau
  diisi) dikemas sebagai media dan path-nya ditulis ulang saat save/load.
- Transform, opacity, blend, dan layer berlaku normal karena clip ini tetap source video
  (browser) di komposisi.

Hook verifikasi: `RONA_CABLES=<path export html>` membuat clip Cables siap-render saat start.

Catatan: node editor adalah **aplikasi eksternal** (konsekuensi workflow offline); jendela
editor tidak ditanam di dalam Rona.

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
`docs/ref/`. Geometry lives in `src/ui/layout_metrics.h`; the reference measurements and
palette are in `docs/ref/ui-spec.md`. Final screenshot: `docs/ref/rona-grid.png`; states in
`docs/ref/states/`.

- Grid: strip 422 px, first cell x=432, cell 88x88 (thumbnail 88x68 + bottom title 88x20),
  gap 2 px horizontal / 3 px vertical, row pitch 91, header 41 px (21 trigger + 20 name).
  Nine columns fit at the reference window width.
- Layer strip: new `LayerStrip` (`src/ui/layer_strip.*`) with `MiniFader`
  (`src/ui/mini_fader.*`) and painted `IconButton` (`src/ui/icon_button.*`). X/B/S,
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
`fire=false`; satu-satunya pemanggil yang meminta trigger eksplisit adalah hook uji Cables.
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
- **Contoh**: `examples/hypercube.rona` (Speed dan Glow sudah di-pin ke Clip panel).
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
- **Contoh**: `examples/text.rona` (teks RONA, motion stagger).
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
- **Contoh**: `examples/particle-morph.rona` (target bawaan, tanpa file eksternal).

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
- **Contoh**: `examples/website-code.rona` (jam besar + `console.log`).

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
- **Contoh**: `examples/video-sources.rona` (satu layer, empat kolom: Lines, Checker,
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
- **Contoh**: `examples/effects.rona` (satu layer, enam kolom: Color Punch, Blur Wide,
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
- **Contoh**: `examples/effect-scopes.rona` (clip Blur + layer mono + composition Bloom/
  Colorize).
- **Belum**: efek pada layer group, drag efek ke header layer/clip, preset efek user, dan
  modulasi parameter efek.

## Resolume UI pass: panel, section, effect header - selesai

Referensi: Resolume Arena 7.28 (screenshot Composition/Layer/Clip). Metrik dan warna
dipusatkan di `src/ui/resolume_theme.h` supaya semua panel memakai angka yang sama.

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
- **Dashboard Editor** (`platform/dashboard_server.{h,cpp}`, `assets/dashboard/`):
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

- **Model** (`src/core/audio_edit.h`, `src/core/model.h/.cpp`): `Clip::audio_edit`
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

- **Panel dock `Audio Clip`** (`src/ui/audio_clip_panel.{h,cpp}`, objectName `audioClipDock`):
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
- **Routing & mute native** (`src/ui/main_window.cpp`): clip dengan `clipUsesAudioEditor()`
  (frame region, warp, ADSR, atau envelope) selalu masuk `pending` AudioEngine walau speed 1x;
  clip legacy tanpa state editor tetap di jalur native OBS. Selama engine memegang clip
  (pending/decoded), audio native OBS di-mute (`native muted clip=... (stretcher owns)`;
  log `out clip=... edit=1 muted=1`). Scene hash engine memasukkan ADSR, `clipLengthBeats`,
  dan seluruh point volume/pan envelope sehingga edit live dikirim sebagai scene baru tanpa
  me-restart voice/clock (voice hanya dibangun ulang bila path/sumber media berubah).
- **Panel `Audio Clip`** (`src/ui/audio_clip_panel.{h,cpp}`): tab mode `Sample | Envelope |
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

- **Helper warp di core** (`src/core/audio_edit.h`): `audioWarpValid` (warp aktif + >=2 marker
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
- **Engine & routing** (`src/render/audio_engine.{h,cpp}`, `src/ui/main_window.cpp`):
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
- **Panel `Audio Clip` ? tab `Warp`** (`src/ui/audio_clip_panel.{h,cpp}`):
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

- **Playhead sumber** (`src/render/audio_engine.{h,cpp}`, `src/core/audio_edit.h`):
  `Playhead` mendapat `sourceSeconds`; untuk voice warp nilainya hasil
  `audioWarpSourceSecondsAt(markers, playStart, playEnd, projectBpm, cacheSeconds)` (cache detik
  -> beat -> frame sumber / 48 kHz), untuk non-warp sama dengan `seconds`. Saat cache warp
  masih dibangun, engine menerbitkan playhead placeholder valid dengan velocity 0 di frame awal
  agar video menunggu audio, bukan berjalan sendiri. `replaceExternalPlayheads()` menerima
  `sourceSeconds`, sehingga `rona_media` menarik frame sesuai peta warp.
- **Pemilihan source video** (`src/core/model.h` `clipVideoFollowsWarp`, `src/render/composition_source.cpp`):
  clip media/video yang memiliki warp valid dirender gambarnya melalui decoder native
  `rona_media` (walau model clip tetap `ffmpeg_source` agar inspector/media panel tetap normal).
  `sourceForClip` menyimpan `sourceKey` efektif dan membuat ulang source saat warp on/off
  (ffmpeg <-> rona_media), termasuk membersihkan filter/probe source lama; `acquireOutputSource`
  memeriksa key yang sama. `createClipSource` mengatur `clip_id/in_point/out_point/play_mode`
  native dengan rentang penuh untuk clip warp; update settings untuk implementasi source yang
  berbeda diabaikan agar setting decoder native tidak tertimpa.
- **Sinkronisasi UI** (`src/ui/main_window.cpp`): `enforceUiTransport` melewati logika
  `obs_source_media_*` untuk video warp (ditangani `rona_media` lewat external playhead);
  sinkronisasi ffmpeg_source memakai `head.sourceSeconds`; `clipMediaPosition` membaca
  `sourceSeconds` engine untuk source `rona_media`. Clip model `rona_media` yang di-warp juga
  memakai cache audio file (bukan nativeClipId) sehingga peta warp terbentuk.
- **Fix renderer video native** (`src/render/media_source.cpp`): tekstur frame sebelumnya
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
  - **Reverse playback** (`src/render/media_source.cpp`): deteksi arah dari pergeseran target
    (discontinuity besar = seek/loop tidak mengubah arah); saat reverse decoder melakukan
    pre-roll seek 0.2 s sebelum target lalu antrean frame dimakan mundur (frame terbaru <=
    target), dengan seek ulang saat buffer habis; saat arah kembali maju dilakukan seek segar.
    Terverifikasi pada clip warp `direction=1`: preview hijau saat audio 880 Hz lalu merah
    saat 440 Hz mengikuti audio reverse (loop 1 s, `vel=-1`).
  - **Preview-only clip** (`src/ui/main_window.cpp`): `syncAudioEngine` menambahkan voice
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
