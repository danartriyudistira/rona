# Rona on macOS — port notes

Branch: `macos`. Target: Apple Silicon (arm64), macOS 13+, Apple Clang 14 (Command Line
Tools), Qt 6.11.1, libobs 33.0.3 (`libobs-metal`). Intel builds should work with the same
scripts after pointing `OBS_ARCH=Intel` when bootstrapping OBS, but are untested.

## Setup

```bash
./scripts/bootstrap-macos.sh     # once: Qt 6 via aqt, OBS dmg + headers, DSP deps, ffmpeg
./scripts/build-macos.sh Debug   # build/bin/rona + build/bin/rona-tests
./scripts/test-macos.sh          # Catch2 unit tests
./run-rona.command [project.rona]  # dev run (build/bin/rona + cache/ inside the repo; bukan dist/Rona.app)
./scripts/package-macos.sh       # dist/Rona.app (universal self-contained bundle)
```

Dependencies are staged under `vendor/` (git-ignored):

| Path | What |
|---|---|
| `vendor/qt/6.11.1/macos` | Qt 6.11.1 (Widgets, Network, Svg, tls) from aqtinstall |
| `vendor/obs/Frameworks` | `libobs.framework`, `libobs-metal.dylib`, `libobs-opengl.dylib`, FFmpeg/x264 dylibs, Syphon |
| `vendor/obs/PlugIns` | OBS core plugin bundles (obs-ffmpeg, obs-filters, obs-transitions, obs-x264, image-source, text-freetype2, mac-capture, mac-avcapture, mac-syphon, rtmp-services, …) |
| `vendor/obs/include` | libobs headers from the pinned source tag + generated `obsconfig.h` + simde (needed by `util/sse-intrin.h` on arm64) |
| `vendor/bungee`, `eigen`, `pffft` | pitch-preserving time-stretch DSP |
| `vendor/miniz`, `catch2`, `nlohmann` | zip, tests, JSON |
| `vendor/ffmpeg-macos/ffmpeg` | static CLI for proxy builder + PCM decode cache (optional; `RONA_FFMPEG` overrides); copied beside the binary by build/package scripts |
| `vendor/ffmpeg-dev/include` | FFmpeg 8.1 headers for the native `rona_media` source (linked to OBS's `libav*.dylib`s) |

## What the port changed

- `CMakeLists.txt`: macOS output at `build/bin/rona`, OBS frameworks linked from
  `vendor/obs/Frameworks/libobs.framework`, rpath `@executable_path/../Frameworks`, OBS
  `Frameworks/` + `PlugIns/` staged into `build/` (same layout as `Rona.app/Contents`),
  assets/shaders copied next to the binary, CoreMIDI/CoreFoundation/CoreAudio frameworks
  linked. `src/rona.rc` is Windows-only now.
- `src/core/exe_path.h`: portable executable/resource directory lookup
  (`_NSGetExecutablePath` on macOS; checks the bundle `Resources` folder too). Used by
  `obs_host`, `composition_source`, `theme`, `drum_player`.
- `src/platform/obs_host.cpp`: macOS backend — `libobs-metal` resolved from
  `../Frameworks`, plugin bundles opened with `obs_open_module()` from `../PlugIns`.
- `src/platform/midi_input.cpp` / `midi_output.cpp`: CoreMIDI backends (device
  enumeration, input callback with running-status parsing, output worker with All Notes
  Off on shutdown). Same public API as the WinMM path.
- `src/media/audio_pcm.cpp`, `src/media/proxy.cpp`, `src/media/ffmpeg_process.h`: POSIX
  `fork/exec` ffmpeg runner at low priority (replaces `CreateProcessW`); ffmpeg lookup via
  `RONA_FFMPEG`, next to the executable, bundle `Resources`, then `PATH`.
- `src/core/platform_sources.h`: platform-specific OBS source ids (camera =
  `macos-avcapture`, audio input = `coreaudio_input_capture`, screen capture =
  `screen_capture`). Website/browser source is now available on macOS too (see "Browser
  source + VST3 host parity"); only Window/Game capture stay Windows-only. Project loaders
  accept both id spellings.
- `src/ui/preview_display.cpp`: passes the widget's `NSView*` (`winId()`) in
  `gs_window.view` instead of `hwnd`.
- `src/render/effect_filter.cpp`: OBS's Metal shader transpiler does not map HLSL
  `radians()`; the FX shader multiplies by `pi/180` instead. Without this the shared
  `rona_fx.effect` failed to compile and all clip/layer/composition GPU effects were dead.
- `tests/core_model_test.cpp`: the packaged-HTML test builds the `file:///` URL without
  the Windows-only drive-letter `erase(7,1)` on POSIX.
- Lambdas that captured structured bindings were rewritten (Apple Clang 14 rejects them
  in `main_window.cpp` / `mod_slider.cpp`).
- **Syphon output** (2026-12-19): `CMakeLists.txt` compiles `spout_sender.mm` (ARC) on Apple
  when `${RONA_OBS_ROOT}/Frameworks/Syphon.framework` + headers exist, links
  `-framework Syphon -framework Metal -framework Foundation`, defines `RONA_HAVE_SYPHON`.
  Preferences → Video labels the feature "Syphon" on macOS, and `spout_sender.mm` honours
  `RONA_SYPHON_DEBUG=1` for stderr diagnostics.
- **Live SVG-Edit bridge (merged from `origin/main` 2026-12-19)**: `editSvg()` now searches
  for the launcher across the dev tree and the `.app` bundle; on macOS it runs
  `scripts/launch-svg-live.sh` (bash) instead of `powershell.exe` + `.ps1`.
  `launch-svg-live.sh` / `launch-svg-edit.sh` use `/usr/bin/python3` (stdlib only), keep the
  external SVG-Edit build at `~/Library/Application Support/Rona/svg-editor/svgedit/dist/editor`
  (`RONA_SVG_EDITOR_DIR` overrides), reuse a running bridge on port 18400, and log to
  `~/Library/Application Support/Rona/svg-live-launch.log`. `package-macos.sh` stages the
  scripts and `tools/svg_live_*.{py,html}` under `Contents/Resources/`.

## Verified on this machine (Apple M1, 8 GB)

- `rona-tests`: **2857 assertions / 75 test cases pass**.
- `RONA_SMOKE=1`: `obs=1 image=1 media=1 composition=1` (libobs-metal initialises).
- GUI: main window opens, MCP endpoint on `127.0.0.1:17890` answers, audio engine starts,
  examples (`effects`, `video-sources`, `hypercube`, `particle-morph`, `text`) open and
  launch columns without shader errors.
- `ffmpeg` decode cache and proxy builder produce valid `.f32` PCM (48 000 frames for a
  1 s tone) and `.mp4` proxies.
- `dist/Rona.app` launches through LaunchServices and answers MCP.
- Live SVG bridge: SVG-Edit `master` (v7, npm build) installed under
  `~/Library/Application Support/Rona/svg-editor/svgedit` (reproducible via
  `scripts/setup-svg-editor-macos.sh`), `launch-svg-live.sh` serves `rona-live.html` on
  `127.0.0.1:18400`, `/api/svg` GET/POST round-trips the live node file. Rona's Qt
  `AppDataLocation` live files land in `~/Library/Application Support/Rona/Rona/svg-live/`.
  The script/tools copies inside `Rona.app/Contents/Resources` were also run directly
  (`--no-browser`) and answered 200 on `/rona-live.html`.

## MCP video control and SVG example

- `mcp_server.cpp` exposes `video.status` and `video.set_output` (`enabled`, `name`,
  persisted to preferences) across platforms; on macOS `backend` is `"syphon"`. Verified:
  enabling/renaming opens a new Syphon server on the next composition frame, disabling lets
  it retire from the Syphon directory.
- `library/projects/svg-live.rona` — two Nodes clips with SVG nodes (Circle, Bars) to exercise
  `QSvgRenderer`, `fit: contain`, and the live SVG-Edit bridge on both platforms.

## Known gaps / next work on macOS

0. **Color pipeline observation**: a pixel probe of Syphon frames for `#101314` / `#80FFD2`
   returned encoded values `(71,77,79)` / `(188,255,234)` — one extra sRGB encode compared
   with the authored colours. The same values are already present in the OBS Metal canvas
   texture before Syphon touches them (Spout's BGRA blit on Windows copies raw canvas
   values), so this is a Metal-pipeline gamma question for the composition renderer, not a
   Syphon bug; worth aligning with Windows colours next.


1. **Visual QA**: the window has not been eyeballed yet (no screen-recording permission
   in the build shell). `QWidget::paintEngine: Should no longer be called` is printed
   ~7×/s to stderr — harmless-looking but should be traced (likely a Qt widget painted
   outside `paintEvent` on a native-view parent).
2. **obs-browser / Website source**: resolved — see "Browser source + VST3 host parity".
3. **VST3 / Audio FX**: resolved — see "Browser source + VST3 host parity".
4. **Video output sharing**: Spout2 (Windows) has a macOS counterpart now — **Syphon**.
   `src/platform/spout_sender.mm` implements the same `SpoutSender` facade on top of
   `SyphonMetalServer` from the `Syphon.framework` already staged with OBS, so the
   composition texture (`gs_texture_get_obj` → `MTLTexture`) is published every rendered
   frame as a Syphon server under the name from Preferences → Video. The preference keys
   stay `video.spoutEnabled` / `video.spoutSenderName` for cross-platform project/preference
   parity. Headers live in `vendor/syphon/include/Syphon` (Syphon-Framework `main`).
   Verified with a `SyphonMetalClient` receiver: server visible in SyphonServerDirectory,
   BGRA8 frames at composition size, upright orientation, non-black pixels.
5. **ASIO**: Windows-only; macOS uses OBS/CoreAudio monitoring. Preferences dialog still
   uses WASAPI wording; input device probe uses `coreaudio_input_capture` now.
5. **FFmpeg / warped video** (`RONA_HAVE_FFMPEG`): enabled on macOS. FFmpeg 8.1 headers are
   staged in `vendor/ffmpeg-dev/include` (bootstrap-macos.sh) and Rona links the
   `libav*.dylib` OBS already ships in `vendor/obs/Frameworks`. That registers the native
   `rona_media` source, which warped media clips require to retime the picture to the
   warped audio playhead (without it, enabling Warp showed no video on macOS). Verified
   with `Project/Rona Demo.rona`: warped clips play (`warp=1`, `video drift max=0ms` in
   `audio.log`) and Syphon captures a full non-black 1920x1080 frame.
6. **Menu/dock polish**: bundle Info.plist and icon are minimal; no `.dmg`/notarisation.
   Default audio devices/camera permissions need a real hardware check.
7. **Screen capture / camera / mic**: source ids are wired in the picker and host, but
   macOS TCC prompts and OBS property lists (`screen_capture` display uuid, camera list)
   still need UI work similar to the Windows device pickers.

## macOS bugfix & performance pass (23 Dec 2026)

- `theme.cpp`: QTabWidget pane referenced the unused `%9` placeholder; multi-arg
  `QString::arg` warned ("Argument missing") on every theme apply and dumped the stylesheet.
- `preview_display.h`: `PreviewDisplay` overrides `paintEngine()` to return null (the widget
  is painted by libobs with `WA_PaintOnScreen`), silencing the per-expose
  `QWidget::paintEngine: Should no longer be called` warning.
- `update_checker.cpp`: only reads an open `QNetworkReply` (no more
  `QIODevice::read: device not open` on timeout), and tracks the `macos` branch (compile
  definition `RONA_UPDATE_BRANCH`) so "up to date" compares against `origin/macos`.
- `composition_source.cpp`: idle canvas fast path reuses the cached empty black canvas when
  no layer clip, transition slot, composition effect or size change needs rendering; no GPU
  passes and no Syphon republish while idle (Syphon frame counter stays at 1).
- Fonts: `platform_sources.h` defines `kDefaultUiFont` ("Helvetica Neue" on macOS),
  `kDefaultMonoFont` ("Menlo") and `platformFontFamily()` mapping Windows-only families
  (Segoe UI, Consolas, Cascadia, Arial/Helvetica/sans-serif) from imported projects; code
  editor uses the system fixed font. Removes `qt.qpa.fonts` warnings and 50-60 ms alias setup.
- `main_window.cpp`: status bar refreshes at 2 Hz instead of 10 Hz while no clip is playing,
  avoiding repeated QMainWindow/QDockArea layout passes on macOS. Measured Release idle CPU
  dropped from ~30% to ~11% of one core (CLI measurement), packaged app idle from ~30% to
  ~19-24% depending on window focus.

### Idle monitor pause (second perf pass)

- `compositionCanvasIdle()` in `composition_source.{h,cpp}` reports when the composition
  canvas is the cached empty black frame.
- `MainWindow::tick()` keeps every monitor `PreviewDisplay` (preview, composition and
  output windows) awake while a clip is active/queued, a preview clip is selected, Studio
  program is valid, or the canvas is not idle; otherwise it calls
  `PreviewDisplay::setDisplayPaused(true)` which disables the libobs display swap chain.
  Re-syncing every tick prevents the dock-move race that previously left a monitor black.
- Result on Apple M1: packaged `Rona.app` idle CPU dropped from ~30% (pre-fix baseline) to
  **~9% of one core**; Syphon stops republishing idle frames (frame counter stays at 1).

### Startup wake + idle audio skip (third perf pass)

- `obs_host.cpp`: before `obs_reset_video` on macOS, `IOPMAssertionDeclareUserActivity`
  wakes a sleeping display (libobs-metal's `CVDisplayLink` creation fails with -6661 while
  the display sleeps, which previously made Rona refuse to start) and the video reset is
  retried up to 8x120 ms. `IOKit` is linked in CMake. Verified with `pmset displaysleepnow`
  followed by `RONA_SMOKE=1` (obs=1).
- `audio_engine.cpp`: when the engine scene has no clips, no node-graph producers, no
  metronome/test tone and ASIO is inactive, the mixer thread skips renderScene, FFT and
  `obs_source_output_audio` for that block (libobs outputs silence on the bus) while still
  advancing timestamps and keeping the bus-health timestamp fresh. Warped/stretched clips
  and native OBS audio are unaffected (verified with `Project/Rona Demo.rona`: voices=3,
  peak=0.21, bus pending=0, lag=8 ms).
- Result: packaged `Rona.app` idle CPU on Apple M1 is now **~8% of one core** (baseline
  before the passes was ~30%); Release CLI idle ~4%.

### Syphon publish ordering and idle rename (fourth pass)

- `SpoutSender::send` on macOS now calls `gs_flush()` before encoding Syphon's copy command
  buffer: OBS encodes the canvas render into a deferred Metal command buffer and only
  commits it at frame end, so the very first publish sampled uninitialised GPU memory
  (idle Syphon frame was solid magenta instead of black). With the flush the idle frame is
  pure black and active frames are published in order.
- `SpoutSender::configure` applies enable/rename immediately on macOS: disabling while the
  composition is idle retires the Syphon server right away, and renaming recreates the
  server on the stored Metal device so clients discover the new name without waiting for
  playback (the new server publishes its first frame on the next render).

### Upstream frame pacing + macOS release packaging

- Merged upstream `e65aef7` (raw non-blocking D3D11 presenters and hide-heavy-visual-nodes
  work). `RawWindowPresenter` is Win32/DXGI-only, so macOS keeps the `obs_display` /
  libobs-metal `PreviewDisplay` path (including `setDisplayPaused` idle pause and
  `paintEngine()` override); `renderCanvasTexture()` from upstream is adopted by
  `drawCompositionFrame()` so selection previews render at monitor width on Mac too.
- `scripts/package-macos.sh`: bundle `resources/` under `Contents/Resources/resources`
  (picked up by `Paths::resourceDir()`), copy OBS frameworks with `ditto` so
  `Versions/Current` symlinks survive, strip `.DS_Store`/xattrs, and ad-hoc sign nested
  frameworks, dylibs and plugins before the app bundle. `codesign --verify --deep --strict`
  now passes and the extracted ZIP validates cleanly.
- `scripts/package-release-macos.sh`: builds `dist/Rona-v<ver>-macos-arm64.zip` +
  `.sha256` with app, docs, licenses, tracked demo project and library examples.

### Effect chain colour fix (white/washed-out video)

- Symptom: applying any visual effect to a video clip made the output look almost white
  (mean pixel ~208 instead of ~110). On macOS/Metal the composition canvas is drawn from the
  display render pass, where OBS enables the hardware framebuffer sRGB encode for the swap
  chain. The custom effect-chain and blend shaders sample/write plain RGBA8 textures without
  sRGB views, so each pass applied an extra gamma encode; the cloner/blend pipeline encoded
  twice.
- Fix: RAII `RawColorPass` guards disable `gs_enable_framebuffer_srgb` around
  `applyEffectChain`/drop-shadow passes in `effect_filter.cpp` and around the custom blend,
  preview backdrop and solid clip passes in `composition_source.cpp`, restoring the previous
  state afterwards. Verified with the autosaved `cloner` clip: output mean returned to the
  unfiltered baseline (~107-113) with the effect correctly applied.

### 3D engine Metal backend (Windows feature parity)

- `src/engine3d/engine3d_metal.ipp` implements the Metal backend for `rona-engine3d`:
  same PBR-lite shader as the D3D11 HLSL (metallic-roughness, normal map, occlusion,
  emissive, alpha mask, up to 8 directional/point/spot lights, ambient, exposure, ACES /
  Reinhard / linear tone mapping, 1024x1024 PCF shadow map, equirectangular environment/IBL
  and skybox, 4x MSAA with 1x fallback), geometry primitives (including cone/capsule/disc/
  grid and non-uniform scale), `gltf_mesh` PBR materials/textures, node hierarchy
  animation, skinning and morph targets. `engine3d.cpp` now compiles its shared glTF/GLB loader on macOS too, so
  `queryGltfMaterial`/`queryGltfMaterialInfo`/`queryGltfAnimations` and the Node Editor clip
  picker work. CMake enables `RONA_WITH_3D` and `RONA_HAVE_3D=1` on Apple.
- Added `tests/engine3d_test.cpp` (lit primitive render, glTF material/animation queries,
  animated mesh centroid movement) so `rona-tests` covers the renderer on Windows and macOS.

### Browser source + VST3 host parity

- **Website/Browser source (`browser_source`)**: `scripts/bootstrap-macos.sh` now stages
  the official OBS `obs-browser.plugin`, `Chromium Embedded Framework.framework`, the four
  Chromium helper apps into `vendor/obs-browser-macos` (Qt 6.11.1 itself is installed by
  bootstrap as the build/runtime Qt). `scripts/package-macos.sh` installs the CEF
  framework/helpers renamed to
  `rona Helper*.app` with `com.rona.vj.helper*` bundle IDs, and signs helpers with JIT
  entitlements (`installer/macos/browser-helper.entitlements`) plus the main app with
  `installer/macos/rona.entitlements` (JIT, unsigned executable memory, library validation
  disabled, audio/camera). OBS's `BrowserHWAccel` private flag is enabled so CEF uses
  shared IOSurface textures on Metal.
- **CEF threading**: obs-browser drives CEF's message loop through Qt's main-thread event
  dispatcher (`ENABLE_BROWSER_QT_LOOP`). Rona creates clip sources lazily on the OBS video
  thread, so `ObsHost::ensureBrowserReady()` initializes CEF on the Qt main thread from
  `MainWindow` when a project/source with `browser_source` is opened, added or pasted
  (before any browser source exists); otherwise no renderer process is spawned.
  `obs_startup` receives `Paths::cacheDir()/obs-modules` (or `obs-modules-<pid>` for a second
  concurrent instance selected by a non-blocking `flock` on `.obs-modules.lock`) so the CEF
  profile/cache lives inside Rona's cache instead of the working directory (which is `/`
  when launched from Finder).
- **Identity "Rona Look" filter**: the colour-correction filter is no longer created for
  fully opaque sources with all channels enabled. Apart from saving a render pass per clip
  this fixed browser sources rendering black after they were wrapped in that filter chain.
- **VST3 / VST2 host**: `vst_host.cpp` now compiles on macOS too: `dlopen`/`dlsym`,
  `CFBundleCreate` + `bundleEntry`/`bundleExit`/`GetPluginFactory` for VST3 bundles,
  big-endian TUID layout (Windows keeps COM GUID layout), macOS standard plugin folders
  (`~/Library/Audio/Plug-Ins/VST3|VST`, `/Library/Audio/Plug-Ins/VST3|VST`,
  `/usr/local/lib/vst3`, `/opt/homebrew/lib/vst3`), `.vst3`/`.vst` bundle executable
  resolution via `Info.plist`, and VST3 editor embedding through the `NSView` platform type
  (Qt `winId()` is the NSView). Verified with Dexed 1.1.1 universal VST3: load, 64
  parameters, MIDI note audio (rms 0.057), state save/restore, folder scan and native editor
  attach (866×674) all succeed.

### Follow-up fixes from the 25 Dec 2026 bug report

- **Bungee warp-cache UB (BUG-01)**: `patches/bungee-stretch-overflow.patch` rewrites the
  fixed-point phase wrap in `vendor/bungee/src/Stretch.h` using unsigned arithmetic;
  `scripts/bootstrap-macos.sh` applies it idempotently. Full `rona-tests` now passes under
  `-fsanitize=undefined` with no runtime errors.
- **CEF lazy initialization (BUG-02)**: `ObsHost::start` no longer initializes CEF eagerly.
  `MainWindow` calls `ObsHost::ensureBrowserReady()` on the Qt main thread when opening a
  project that contains a `browser_source`, adding a Website source, pasting one, or adding
  a preset. Idle startup launches **0 CEF helper processes** (main RSS ~222 MB, CPU ~3.2% in
  the packaged app); helpers only appear after a Website project is opened.
- **Per-instance CEF profile (BUG-03)**: `ObsHost` takes a non-blocking `flock` on
  `<cache>/.obs-modules.lock`. The first instance owns `obs-modules` (persistent CEF cache);
  a second concurrent instance uses `obs-modules-<pid>`. `RONA_SMOKE`/`RONA_SMOKE_CYCLES`
  stay CEF-free (verified `RONA_SMOKE=1` exits 0 with no CEF init).
- **Qt build/runtime alignment (BUG-04)**: `bootstrap-macos.sh`, `build-macos.sh` and
  `package-macos.sh` now use Qt **6.11.1** (highest version in `vendor/qt`), matching the Qt
  ABI of the official `obs-browser` binary. `package-macos.sh` no longer swaps Qt frameworks
  from the OBS dmg; macdeployqt deploys Qt 6.11.1 and its own TLS backend. Debug build,
  packaged Release, Website/Https, update checker, VST3 harness (load/audio/state/editor)
  were re-verified on Qt 6.11.1.
- **Docs/script cleanup (BUG-05/06)**: minimum OS in `docs/macos-port.md` now macOS 13+;
  removed the unused capitalised helper glob in the signing loop.
- **Residual (BUG-07)**: Website pages can still be black for a short moment until CEF
  produces its first paint after a trigger. Lazy init at project open already moves CEF
  startup ahead of the first trigger; a visible loading placeholder remains future UX work.

### DAW MIDI clip silent fix (BUG-08)

- Symptom: creating a new MIDI Clip in a grid cell and triggering it produced no sound (and the
  transport/layer playhead did not advance) while videos/effects worked.
- Cause: the macOS audio idle fast path in `AudioEngine::threadMain` only checked scene media
  clips, node-graph producers, ASIO, metronome and test tone. Pure DAW MIDI clips are rendered
  by `LayerSynthEngine` (layer instruments/VSTs), so `layerSynth_.renderBlock()` was skipped as
  "idle" whenever no media clip was active.
- Fix: `LayerSynthEngine::needsRender()` (atomic flag updated by `setTracks()` when any layer
  track or active master Audio FX exists) is now part of the `engineIdle` condition. Default
  projects with no instruments/effects remain idle-skipped; projects with instrument layers
  render normally, so MIDI clips, VST instruments, live MIDI input and playheads work.
- Verified with the autosave project (Bassline + Drum Groove MIDI clips): after triggering
  layer 0 column 0, `audio.log` reports `voices=1 peak=0.179` (previously `voices=0 peak=0.000`).

### Follow-up pass 2 (bug hunt + priority items)

- VST browse dialogs use a platform picker on macOS (`pickVstPluginPath`, default
  `~/Library/Audio/Plug-Ins/VST3` directory selection for `.vst3`/`.vst` bundles).
- Preferences audio page shows `OBS / CoreAudio (native)` on macOS and hides Windows ASIO
  rows; status/latency strings use `CoreAudio/OBS`.
- `RONA_SMOKE=1` now reports `camera=1 audio_in=1` on macOS via platform source ids;
  curated picker includes `Media (native)` (`rona_media`).
- Metal 3D tests cover glTF morph-target weights, skinning joint animation, and
  metallic-roughness/normal/occlusion/emissive map slots in addition to the primitive and
  translation animation tests (6935 assertions / 141 test cases).
- `package-macos.sh` supports optional `RONA_CODESIGN_IDENTITY` (hardened runtime signing);
  `package-release-macos.sh` supports optional `RONA_NOTARY_PROFILE` (notarytool + stapler)
  and produces both ZIP and drag-install `.dmg` (with Applications symlink + docs).
- `scripts/ci-macos-workflow.yml` menyiapkan workflow GitHub Actions macOS (bootstrap +
  Debug build `--no-obs` + unit tests + CTest); salin ke `.github/workflows/ci-macos.yml`
  saat token GitHub memiliki scope `workflow`.
- Manual hardware/TCC/MIDI/website/multi-monitor QA checklist: `docs/macos-qa-checklist.md`.

### Sinkronisasi perubahan Windows (25–26 Des 2026, `9718970`)

Rentang commit tim Windows yang masuk setelah `fbc85a1` (`e358a82`..`9718970`):
rencana sprint v0.2 (`docs/rencana-jangka-pendek.md`), video looping memakai decoder native
yang digerakkan engine (`usesEngineLoopVideo` — mencegah drift loop audio/video), satu
launcher `run-rona.cmd` di root (menghapus `run-rona.sh`), node native **Audio Spectrum
Analyzer** + FM (`src/media/audio_spectrum.*`), clip media/MIDI menjadi canonical node
graph dengan instrumen clip, hardening routing ClipGraph, fix race cleanup `AudioEngine`,
benchmark proyek ClipGraph v3 + pengurangan salinan snapshot undo (`7139540`), menu sel
**Video Source** diprioritaskan + semua parameter video source diekspos (`7514efa`), 3D
**Track A/B** — primitif cone/capsule/disc/grid + non-uniform scale, instancing, shadow
map PCF 1024², environment/IBL + skybox, ACES/Reinhard/linear tone mapping, MSAA 4x
(`1bc18cc`, Metal backend ikut diperbarui), undo snapshot **structural sharing** +
anggaran RAM adaptif 64 MB / 40 langkah (`816f27b`), sinkronisasi Preview & Clip Panel
dengan sel terpilih (`e7064ee`), penyatuan Solid/Gradient/Checker menjadi **color_field**
(`996050b`), penghapusan entri sumber duplikat Color/Text + default node graph ke
`color_field` (`b156123`), dan penyederhanaan menu sumber: AUDIO VISUAL disembunyikan
sementara, **New Node** di Video Source, "New MIDI Clip (DAW)" → **MIDI Source**,
"Add source" → **Add device** (`4a222ab`), editor 3D Node Editor: Scene Viewport
interaktif + editor kamera/light (`07fbaf1`) lalu panel Scene Viewport kanan dihapus dan
editor kamera/light lewat klik-kanan dipertahankan (`604a50e`), serta pemilih klip
animasi **glTF** di Clip panel lewat pin toggle (`3361efc`), serta sumber visual
**Particle Life** mandiri dengan preset dan simulasi referensi CPU (`9718970`).

Verifikasi di macOS:

- Tidak ada `#ifdef`/API Windows-only baru di diff; seluruh perubahan kompilasi dengan
  Clang/Qt 6.11.1 macOS.
- `./scripts/build-macos.sh Debug` sukses; `./scripts/test-macos.sh` lulus **7548 assertions
  / 153 test cases** (termasuk test baru ClipGraph canonical, spectrum tap, playback loop,
  3D primitif/shadow/IBL/MSAA, kombinasi MSAA+shadow+environment+tone-map+target-churn,
  dan Particle Life); `ctest` 2/2; `RONA_SMOKE=1` → `obs=1 camera=1 audio_in=1 image=1
  media=1 composition=1`; build `Debug --no-obs` juga sukses.
- **UBSan:** build `--no-obs` dengan `-fsanitize=undefined -fno-sanitize-recover=undefined`
  menjalankan seluruh suite tanpa runtime error.
- **Performa (Mac mini M1 8 GB):** 3D Metal 640×360, 9 geometri, shadow+MSAA+IBL ~1.68
  ms/frame; idle app terpaket ~3.7–4.4% CPU (RSS ~238 MB, 0 helper CEF); playback
  `Rona Demo.rona` ~51–60% CPU / ~550 MB RSS (dekode FFmpeg-heavy); semua project
  `library/projects` + demo terbuka, trigger kolom, tanpa error/crash.
- **Perbaikan skrip macOS:** `scripts/test-macos.sh` kini memilih Qt tertinggi
  (`sort -V | tail -1`) sama seperti `build-macos.sh`/`package-macos.sh`; sebelumnya
  `head -1` bisa memakai tree Qt lama (6.8.3) saat masih ada di `vendor/qt`.
- **CI macOS:** `scripts/ci-macos-workflow.yml` kini dua job: `macos-core` (build
  `--no-obs` + unit test + CTest) dan `macos-app` (build OBS ON, `RONA_SMOKE=1`, unggah
  log smoke sebagai artifact). Salin ke `.github/workflows/ci-macos.yml` saat token GitHub
  memiliki scope `workflow`.
- Catatan: aset rilis `v0.1.0` di GitHub (ZIP/DMG) di-build ulang dari commit ini agar
  pengguna Mac mendapat fitur/fix terbaru; packaging tetap ad-hoc sign (opsional Developer
  ID/notarization via env).

### Kebocoran GPU texture saat ganti project (26 Des 2026)

- Ditemukan lewat stress test open→trigger→open berulang: RSS naik linier ~3,7 MB per
  siklus dan `vmmap` menunjukkan 2 region `IOAccelerator (graphics)` 1280×720 baru tiap
  siklus, disertai log `gs_texture_destroy: called while not in a graphics context`.
- Penyebab: `nodeDestroy()` (`src/nodes/runtime/node_graph_source.cpp`) menghancurkan
  `data->texture` tanpa graphics context libobs saat source `rona_nodes` di-release pada
  pergantian project. Diperbaiki dengan `obs_enter_graphics()` / `obs_leave_graphics()`
  di sekitar `gs_texture_destroy`. RSS stabil ~252 MB di 8 siklus (sebelumnya 241→298 MB
  di 12 siklus); warning hilang. Perbaikan ini juga berlaku untuk build Windows.

### Verifikasi VST2 macOS (26 Des 2026)

- Jalur VST2 2.4 macOS tetap didukung (`.vst` bundle: `VSTPluginMain`/`main_macho`,
  `processReplacing`, `effProcessEvents`, parameter, chunk state, editor NSView).
  Diverifikasi dengan test synth VST2 2.4 mandiri (bundle arm64) lewat
  `VstPluginInstance`: load, 2 parameter, NoteOn rms 0.356 / NoteOff hening, state
  chunk restore `load=1`.
- `loadStateBase64()` VST2 diperbaiki: tidak lagi menganggap `effSetChunk` yang
  mengembalikan 0 sebagai kegagalan (konvensi VST2 SDK). Berlaku juga untuk Windows.
- Belum teruji: plugin VST2 pihak ketiga nyata, plugin x86_64 via Rosetta, editor VST2
  NSView nyata, dan crash isolation plugin (tetap residual).

### Verifikasi menyeluruh fitur (26 Des 2026)

- **BUG-17 diperbaiki:** `NodeEditorWindow::refreshNodePanel()` tidak lagi memanggil
  `QFormLayout::takeAt(0)` pada form kosong (warning `Invalid index 0` hilang; diuji dengan
  `RONA_NODES_OPEN=1` pada `hypercube.rona`).
- **Matriks verifikasi:** `rona-tests` 7401 assertions / 152 test cases lulus, `ctest` 2/2,
  smoke native lulus; 10 project `library/projects` + `Rona Demo.rona` terbuka dan semua
  kolom ter-trigger dengan frame Syphon maju + audio jalan (`ALL_PROJECTS_OK`); Website
  inline + CEF lazy init OK; Node Editor/3D Metal OK; VST3 Dexed state+64 param OK; VST2
  test synth PASS; encoder HAP bundel OK (hap_q/hap); update checker `state=2` sinkron
  dengan `224c837`; soak test 12 siklus ganti project RSS plateau ~281–287 MB.
- **Catatan performa:** 3D node graph `hypercube.rona` memakai ~105–117% CPU satu core
  (render 3D 1280×720 + readback + upload + Syphon) baik dengan maupun tanpa Node Editor
  terbuka. Residual manual: TCC camera/mic/screen, MIDI hardware, multi-monitor, VST2
  pihak ketiga, crash isolation, notarization, BUG-07.

### Timeline cable Node Editor `media.audio → media.video` (26 Des 2026)

- Port baru `NodePortType::Timeline`: `media.audio.timeline → media.video.timeline`
  (kabel kontrol; cyan putus-putus). Default ClipGraph v4 menyertakan kabel; migrasi
  v3→v4 otomatis; kabel yang dilepas di v4 tetap lepas (video free-running). Footer kartu
  menampilkan `TL linked`/`free-running`/`TL out`; panel Properties video punya aksi
  Select/Connect/Disconnect dan men-dim field transport saat linked.
- `AudioEngine` mempublikasikan `MediaTransport` per voice (`timelineSeconds`,
  `sourceSeconds` termasuk invers marker warp, `beat`, `velocity`, `playing`, `generation`).
  `rona_media` mengikuti `transport_key`; jalur node graph memakai `NodeVideoFeed`
  target-time (`frameAt`) sehingga warp/loop/pause/reverse juga berlaku di balik node efek
  visual. Drop file AV di Node Editor otomatis membuat pasangan `media.video` +
  `media.audio` + kabel timeline (probe FFmpeg).
- Terverifikasi di macOS: unit test baru (7571 assertions / 154 test cases), ctest 2/2,
  smoke native, build Debug/Release/`--no-obs`; project uji AV warp (direct `rona_media`
  dan visual chain `rona_nodes`) menunjukkan `sourceSeconds`/`beat` mengikuti peta warp;
  disconnect kabel membuat video free-running; project v3 termigrasi otomatis.
- Residual: QA visual manual drag/drop di UI Node Editor dan benchmark fps visual chain
  belum diukur formal.

### Audit `media.audio` / `media.video` (26 Des 2026)

- Audit semua fitur node media di ClipGraph v4: timeline cable linked (direct & visual
  chain), free-running, migrasi v3, warp stretch/loop, trim+loop, beat loop, pause,
  reverse, mute, gain/pan/pitch/stretch, drop AV. Ditemukan & diperbaiki:
  - **BUG-18** — lane `media.audio` muted tidak menggerakkan timeline (sekarang
    dikompilasi sebagai silent voice dengan `includeMuted=true`, `volume=0`; video tetap
    mengikuti transport, peak 0).
  - **BUG-19** — `beat_loop`/`beats` node diabaikan lane ClipGraph; kini dikompilasi ke
    `PlaybackPolicy::beat_loop_beats` dan loop window engine (terverifikasi 2 beat = 1 dtk).
- Test kini **7581 assertions / 155 test cases**; `ctest` 2/2; smoke native lulus.
- Residual: `NodeVideoFeed` free-running belum menerapkan trim/speed/direction/play_mode
  node; `direction=random_direction` lane engine diperlakukan forward; QA visual manual
  drag/drop Node Editor belum disimulasikan.


### Launcher pengembangan macOS (`run-rona.command`)

- File `run-rona.command` di root project adalah padanan `run-rona.cmd` di Windows:
  double-click di Finder (atau `./run-rona.command [project.rona]` dari Terminal).
- Selalu menjalankan **build pengembangan** `build/bin/rona` (atau `$RONA_BUILD_DIR/bin/rona`)
  dengan `RONA_CACHE_DIR=<root>/cache`, bukan `dist/Rona.app` hasil packaging, sehingga
  tidak salah menjalankan build.
- Jika `build/bin/rona` belum ada, launcher menampilkan instruksi
  `./scripts/build-macos.sh Debug` dan menunggu sebelum menutup Terminal. Jika app berhenti
  saat startup, 20 baris terakhir `cache/launch.log` ditampilkan.
- App dijalankan detached (`nohup ... &`) seperti `start ""` di Windows, dengan
  stdout/stderr ke `cache/launch.log`; jendela Terminal boleh ditutup tanpa mematikan app.

### Sinkronisasi Panel Audio Clip ↔ node `media.audio` (26 Des 2026)

- **BUG-20:** `NodeEditorWindow::setGraph()` memakai `applyGraphContent()` sehingga seleksi
  node, pan/zoom, dan panel Properties dipertahankan saat Panel Audio Clip mengirim graph
  hasil edit trim/warp — slider `in_point`/`out_point` node `media.audio` langsung
  memperbarui nilai, tidak kembali ke "Select a node".
- **BUG-21:** `syncClipFromClipGraph()` untuk ClipGraph AV memisahkan field visual
  (`media.video`: asset/source, opacity, cue_points, media_secs) dari field audio/transport
  (`media.audio`: trim/cue/play_mode/direction/transport/speed/BPM/beat_loop/beats/
  volume/sample gain/pan/pitch/stretch/av_offset/audio_edit`), sehingga edit node
  `media.audio` tercermin di panel Audio Clip. Dukungan multi-`media.audio`: tombol
  `Edit Warp / Audio…` mengirim `nodeId`, panel memilih target node tersebut, dan
  `clipGraphSetAudioLaneState(..., audioNodeId)` hanya menulis lane target.
- Test: **7605 assertions / 156 test cases**; `ctest` 2/2; smoke native lulus.

### Fix video freeze setelah trim & lepas timeline cable (26 Des 2026)

- **BUG-22:** origin PTS `NodeVideoFeed` memakai `stream->start_time` (bukan frame pertama
  setelah seek) sehingga trim yang mulai di tengah file tidak mengalami double-offset/EOF;
  video di balik node visual ikut berubah dan loop sesuai audio.
- **BUG-23:** `NodeVideoFeed::setFreeRunning()` mengembalikan feed ke loop lokal saat kabel
  timeline dilepas; `clipUsesNativeMediaVideo()`/`effectiveSourceKey()` mengikuti status
  kabel sehingga direct lane tanpa kabel berganti ke `ffmpeg_source` free-running dan
  visual chain memakai feed free-running.
- Test: 7605 assertions / 156 test cases; `ctest` 2/2; smoke native lulus.

### Pilih asset langsung dari node Media Video / Media Audio (26 Des 2026)

- Baris **Asset** pada panel Properties node `media.video`, `media.audio`, dan `media_clip`
  kini berupa tombol klik: klik untuk membuka file picker (filter video / audio / media),
  tanpa perlu mengetik path manual. Drag-and-drop ke canvas tetap berfungsi.
- Setelah file dipilih, editor memperbarui `params.asset`, `data.source.settings`
  (`is_local_file`, `local_file`, `looping`, `clear_on_media_end`), mereset `audio_edit` /
  `cue_points` milik file lama, dan mem-probe durasi baru ke `data.media_secs`.
- `media.audio` yang dipilih ulang di-unmute; lane audio memakai `data.media_secs` sendiri
  bila ada (fallback ke `clip.media_secs`), sehingga durasi lane berbeda dari video tetap
  akurat.
- Verifikasi runtime: ganti asset `media.video` + `media.audio` pada ClipGraph AV →
  decoder `rona_media` dibuat ulang dengan file baru, video tetap berjalan, lane audio
  memutar file baru; test **7607 assertions / 156 test cases**; `ctest` 2/2; smoke native.

### Layout monitor & glitch/kedip (26 Des 2026)

- **BUG-24:** `previewInfo_` di footer Preview Monitor kini `ElidedLabel` — nama file/clip
  panjang di-elide dan tidak lagi melebarkan dock kanan (Preview + Composition Monitor).
- **BUG-25:** `PreviewDisplay::drawCallback` memakai `cx`/`cy` dari libobs (ukuran swap
  chain frame itu) untuk fit/region/overlay, bukan ukuran widget Qt yang bisa sudah berubah;
  `restartDisplay()` memakai ulang swap chain bila `WId` sama (tanpa destroy/create flash)
  dan recreate hanya saat native window benar-benar berubah.
- Verifikasi: `RONA_DOCK_FLOAT=program` runtime fit log sinkron dengan ukuran swap chain;
  7607 assertions / 156 test cases; `ctest` 2/2; build Debug/Release/`Debug --no-obs`;
  smoke native lulus.

### Composition Monitor berkedip & Syphon frame hitam (26 Des 2026)

- **BUG-26:** `renderCanvas()` tidak lagi memanggil `SpoutSender::send()` (yang melakukan
  `gs_flush()`) di tengah draw callback monitor; publikasi Syphon dilakukan setelah sprite
  monitor di-encode (`drawCompositionFrame` / `compositionRender`) dan dideduplikasi per
  frame. `SpoutSender::send` macOS menambahkan sinkronisasi 2×2 region copy + stage readback
  sebelum copy lintas-queue ke Syphon. Sebelumnya: 19/61 frame Syphon hitam dan Composition
  Monitor berkedip gelap; sesudahnya: 241 frame / 0 hitam (60 fps) dan 181 frame / 0 hitam
  pada project AV pengguna.

### Drag video ke cell berisi video (replace audio+video, effect tetap) (26 Des 2026)

- **BUG-27:** `clipGraphReplaceMediaAsset()` mengganti asset, source, durasi,
  `audio_edit`/`cue_points` pada lane `media.video` + `media.audio` sekaligus, tanpa
  menyentuh node effect ClipGraph, cable, `clip.effects`, transform, opacity, blend maupun
  modulasi. File tanpa audio menghapus lane audio pasangan (video free-running); file AV
  membuat ulang lane audio + timeline cable bila clip sebelumnya video-only.
- `MainWindow::replaceClipMediaPreservingEffects()` dipakai saat drop video ke cell media
  terisi: clip id baru (thumbnail/decoder baru), nama otomatis ikut file baru (nama custom
  dipertahankan), cell aktif langsung diputar dengan media baru. Drop audio-only tetap
  mengganti lane audio saja.
- Verifikasi runtime: effect `bloom` + transform + node `colorize` utuh setelah replace;
  kedua lane menunjuk file baru; audio/Syphon berjalan tanpa frame hitam. Test: 7659
  assertions / 157 test cases; `ctest` 2/2; `Debug --no-obs`; smoke native lulus.

### Audit layout: semua panel bebas di-resize (26 Des 2026)

- Monitor tidak lagi dikunci rasio tinggi; Preview/Composition Monitor fill dock dan kanvas di-fit libobs. Footer memakai `ElidedLabel`; Preview Monitor minimum turun 276×169 → 189×94, Composition Monitor 244×169 → 80×94.
- Layer Control: auto-snap tinggi dihapus dan grid body kini Expanding (bukan max-height); dock bisa ditarik tinggi dan viewport grid ikut membesar.
- MIDI Clip & Audio Clip: toolbar ber-scroll horizontal saat sempit, rail/tools memakai QScrollArea + QSplitter, canvas min 80; min-width turun dari ~638 px menjadi <130 px (Audio) / <100 px (MIDI).
- Dashboard: toolbar scroll horizontal, canvas min 120×68; minimum 475×235 → 120×141. Composition/Layer dibungkus QScrollArea. Tab dock tidak lagi dipaksa min-width 96 px (elide); status hint ElidedLabel → minimum window fresh 550×587.
- Semua panel tetap dock movable/floatable/closable di semua area; Dashboard masuk daftar header/tema/hook float.

### Dock drag preview & guide (26 Des 2026)

- Panel dock (lewat tab atau title bar dock tunggal) kini menampilkan **ghost pill** yang
  mengikuti kursor (`<Panel> → <aksi>`) dan **preview drop-zone** top-level transparan di atas
  monitor Metal: Tab with target, Split left/right/above/below target (setengah rect target),
  Dock left/right/top/bottom (setengah area dock), Float panel di luar window, atau release
  to keep in place di panel sendiri. Drop memakai `tabifyDockWidget` / `splitDockWidget` /
  `addDockWidget` sesuai preview; status notice mengonfirmasi hasil; Escape membatalkan.

### Highlight drag lebih gelap (26 Des 2026)

- Warna highlight drop-zone dan ghost pill diturunkan kecerahannya (accent di-`darker(175–185)`,
  alpha fill/glow/border dikurangi) supaya menjadi panduan yang tenang dan tidak lebih terang
  dari konten panel.
