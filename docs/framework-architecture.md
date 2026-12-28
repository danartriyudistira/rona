# Syntetika framework architecture (working notes)

RONA is the first host application of the Syntetika framework. The long-term split is:

```text
syntetika-core          headless contracts: transport clock, buffers, module services
syntetika-media-core    headless media deck/asset/trim/warp/tempo runtime
syntetika-nodes         node registry/compiler/runtime (shared node model)
adapters                OBS, FFmpeg, WASAPI/ASIO, GPU, Spout/Syphon, VST, MIDI
RONA                    VJ host: composition/layers/clips/columns, node editor,
                        UI, project format, MCP
```

## Dependency rules

- `syntetika-core` and `syntetika-media-core` have no Qt, OBS, FFmpeg or RONA includes.
- RONA includes framework headers; framework never includes `rona/*`.
- OBS stays an adapter in the RONA host (`src/rona/engine`, `composition_source.cpp`).
- `cmake/check_framework_boundaries.cmake` (CTest `framework-boundaries`) fails the build
  test run if a framework file starts depending on RONA/Qt/OBS.

## Ownership split

- **MediaAsset**: data belonging to a media file (duration, beat grid, warp markers, cues,
  hot cues, trim defaults, waveform cache key).
- **Deck / MediaDeck**: playback instance runtime (position, trim/cue overrides, play mode,
  direction, tempo/rate, active loop/warp flags). It owns the authoritative transport clock.
- **RONA Clip**: presentation binding (layer/layout, transform, blend, effects/modulation,
  source descriptor) plus a conversion into the framework playback policy.

## Current milestone (first vertical slice)

1. `syntetika-core` extracted `TransportClock`; RONA's `rona/domain/transport_clock.h`
   is now a compatibility alias used by `AudioEngine` and `media_source`.
2. `syntetika-media-core` holds playback policy (`playbackRate`, trim/cue/play-start,
   `beatSeconds`, `needsPreciseTrimLoop`, `usesEngineLoopVideo`, `needsStretch`) and the
   headless `MediaDeck` state machine with `MediaAsset`/`AssetMetadata`/`BeatGrid`.
3. RONA's `core::Clip` media helpers delegate to `syntetika-media-core`; RONA keeps its
   source JSON and VJ presentation fields.
4. Unit tests: `tests/syntetika_media_test.cpp` runs headless and covers clock loop/bounce/
   once modes, beat grid mapping/snap, deck trim/cue/loop/tempo/BPM behavior and policy.

## Next steps

1. Move media command dispatch for the trimmed-loop clip path from `main_window.cpp` /
   `AudioEngine` to `MediaDeck` + explicit host ports (`AudioOutputPort`, `VideoFramePort`).
2. Extract remaining media state from `Clip` into `AssetMetadata`/`DeckState` with project
   migration, keeping `.rona` compatibility.
3. Split OBS adapter outputs from media DSP: OBS bus/DC renderer as adapter, media core
   clock/policy as source of truth.
4. Unify legacy effect chain and node FX through node adapters and compiled plans.
5. Only after these boundaries are stable: public add-on SDK/C ABI and standalone player.

## Auto ClipGraph v3 (media + MIDI canonical clip nodes)

RONA now treats media video/audio clips and MIDI clips as node-backed by default:

- `ensureClipGraph(Clip&)` synthesizes `kind = "clip_graph"`, version 3 from legacy `Clip`
  fields on creation, project open and first edit. Non-media/non-MIDI clip kinds keep the
  legacy pipeline as a fallback for now.
- Graph layout: `media.video` and/or `media.audio` (trim/loop/speed/pitch/audio edit),
  optional `midi_clip` (`data["midi_clip"]` canonical, `data["notes"]` preview mirror), and
  optional clip instrument nodes, all wired into `clip_output` (`video` / `audio` / `midi`).
- Legacy `media_graph` v2 graphs and `media_clip -> output` wrappers stay loadable; v2 is
  upgraded to v3 on open/edit. Older RONA builds still read the legacy `Clip` mirror.
- `Clip::in_point`/speed/loop/audio_edit/midi_clip etc. remain mirrors for the existing
  engine runtime, but the Node Editor, Warp/Audio panel and MIDI Clip panel edit through
  the node adapters (`clipGraphSetAudioEdit`, `clipGraphSetMidiData`,
  `syncClipGraphFromClip`/`syncClipFromClipGraph`) so there is one canonical model.
- **Ownership:** clip media, warp markers, MIDI notes and clip effects/transform belong to
  the clip graph; the default instrument belongs to the layer (`Layer::instrument`). A clip
  can own a `clip_instrument`/synth node wired `midi_clip -> instrument -> clip_output.audio`:
  adding it automatically detaches the `midi_clip -> clip_output.midi` cable, so the layer
  instrument does not double-trigger that MIDI clip. Re-adding the cable manually gives
  split routing to both. Both instruments run as separate voice slots in `LayerSynthEngine`
  (`LayerTrackSpec::voiceIndex` / `clipInstrument`), compiled on the UI thread into a
  `LayerInstrumentSpec`; no graph JSON is parsed on the audio thread.
- `clip_output` now has three inputs: `video`, `audio`, `midi`. `audio_mix` sums media audio
  with a clip instrument when both exist in one clip.
- `.rona` packaging still rewrites media asset paths inside the graph; old projects gain
  `clip_graph` only after being opened and saved by this build. Undo/save cost grows with
  graph size per clip (small JSON; no media duplicated).
- Performance: clip-instrument routing/spec compilation is cached per clip by an
  allocation-free graph fingerprint (`clipGraphClipInstrumentFingerprint`), and steady
  `syncAudioEngine` ticks hash layer/effect params with an allocation-free JSON walk instead
  of `params.dump()`. ClipGraph audio plans keep using the per-clip fingerprint cache.

## ClipGraph / "Convert to Node" opt-in bridge

To keep old projects fully compatible, the legacy clip pipeline stays the default. A media
clip can be converted explicitly from the cell context menu (`Convert to Node`):

- `Clip` gains an optional additive `clip_graph` field (`version`, `kind`, `graph`).
- Legacy clips never write `clip_graph`, so opened/saved old projects keep the old schema.
- Conversion creates `media_clip` -> `output`; the node parameters mirror trim, cue, loop,
  tempo, speed, pitch, gain and play mode, while `node.data` carries the source JSON,
  cue points, audio edit and probed duration.
- The first bridge node (`media_clip`) is registered in the node registry so the existing
  Node Editor can open the ClipGraph (`Edit Nodes...`) and edit parameters.
- `syncClipFromClipGraph` pushes node edits back into the legacy `Clip` mirror so the
  existing engine/playback path stays identical; `syncClipGraphFromClip` refreshes node
  parameters from the Clip Panel before opening the editor and before saving.
- Converted clips can still be rendered by the legacy engine; the full compiled ClipGraph
  execution (independent video/audio source nodes, ClippingGraph video/audio plan) is the
  next milestone.

## Split AV ClipGraph v2 + ClipRuntime

Conversion now produces a split AV graph (`kind = "media_graph"`, version 2):

```text
media.video (asset, trim, tempo, ...) ??? clip_output.video
media.audio (asset, trim, gain, mute, ...) ??? clip_output.audio
```

- Old `media_clip -> output` wrapper graphs remain loadable and keep working.
- `syntetika-media-core` adds `ClipRuntime`: one TransportClock over the clip timeline
  `[0, length]` with any number of `MediaLaneConfig` lanes (`Video`/`Audio`) mapping their
  own trim/offset source windows to it. Video-only, audio-only and muted-audio lanes are
  first-class.
- `clipGraphToLanes()` compiles a RONA split ClipGraph into Media Core lanes (headless
  test covers video + separate audio, lane offset, loop, BPM tempo).
- RONA engine bridge: split graphs silence the video source's embedded audio
  (`clipMuteNativeMediaAudio`) and `AudioEngine` decodes the audio lane asset
  (`clipPlaybackAudioFile`) as an engine voice; the video lane still renders through the
  existing source adapter via the legacy mirror. Legacy clips keep the old path.
- `.rona` packaging rewrites ClipGraph node `params.asset` and `data.source` paths just
  like legacy source settings, so converted clips stay portable in project archives.

## Multi-lane audio, ClipPlan cache, node visuals and shared preview feeds

- `clipGraphAudioLanes()` compiles every active (unmuted) `media.audio` node into its own
  lane, carrying node-owned ADSR/envelope/warp edits. `AudioEngine::AudioClipSpec` gained
  `voiceId`, so multiple voices can share one clip id (status/playhead/FFT aggregate per
  clip, seeks apply to all lanes of the clip, offsets/delays stay per lane).
- The audio lane plan is cached per clip in `MainWindow` keyed by
  `clipGraphAudioPlanFingerprint()`; steady ticks reuse the cached lane vector until an
  audio node param/asset/audio edit or a clip fallback value changes.
- Split ClipGraphs with visual effect/source nodes between `media.video` and `clip_output`
  are rendered through the node graph renderer (`clipGraphNodeVisualJson()` derives an
  `output` sink and drops the audio cable); plain media graphs keep the direct native
  media path.
- `NodeVideoFeed` decoders are shared through a weak-reference registry between the live
  `NodeGraphSource` and the Node Editor preview pool; closing the editor releases preview
  feed references so preview-only decoders stop immediately.
- **Two media playback paths (Batch Optimize Media):** plain media/HAP/HAP Alpha clips
  keep the native `rona_media` decoder. Video nodes marked `data["rona_hw_decode"]=true`
  (H.264 short-GOP preset) take the hardware video path instead: `clipUsesNativeMediaVideo`
  returns false, `createClipSource` creates `ffmpeg_source` with `hw_decode=true`, the
  source cache key includes the optimized file (`ffmpeg_source|hw|<file>`), and the UI
  `VideoSync` seeks the OBS source to the `AudioEngine` head while the WAV audio lane stays
  on the engine.
- **Routing is graph-authoritative:** `clipGraphVideoRouteActive()` /
  `clipGraphNodeRoutesToOutput()` walk cables backwards from `clip_output`'s
  `video`/`audio`/`midi` ports. Video presence (`clipGraphHasVideoLane`), audio lanes
  (`clipGraphToLanes`/`clipGraphAudioLanes`), engine audio (`clipNeedsEngineAudio`),
  legacy audio file (`clipPlaybackAudioFile`), and timeline links only include nodes that
  actually reach their output port. Disconnecting a video/audio cable therefore removes
  the lane from rendering/playback immediately, releases any cached OBS video source, and
  invalidates the audio plan fingerprint. ClipGraph topology edits in the Node Editor
  also push a full derived visual graph update to `rona_nodes`.



## Timeline cable (ClipGraph v4, 26 Des 2026)

- `media.audio` now exposes a second output `timeline` (`NodePortType::Timeline`) beside its
  `out` (Audio) signal; `media.video` accepts an optional `timeline` input. The control
  cable `media.audio.timeline -> media.video.timeline` is the single source of truth for
  A/V timeline coupling: while connected the video follows the audio lane's transport
  (play/pause, loop/ping-pong/reverse, seek/scrub, trim, speed/BPM, warp); without the
  cable the video is free-running. Default ClipGraph v4 graphs include the cable; v3
  graphs are migrated by `ensureClipGraph()` (adding the default cable once).
- `AudioEngine` publishes `render::MediaTransport` per voice (`voiceId = clipId << 32 |
  audioNodeId`) with `timelineSeconds`, `sourceSeconds` (warp: inverse marker map),
  `beat`, `velocity`, `playing`, `generation`. `rona_media` reads it by `transport_key`
  setting; the node-graph renderer reads it by `(pool.clipId << 32 | driverNodeId)` and
  drives a seekable `NodeVideoFeed::frameAt(sourceSeconds, playing, generation)`, so the
  visual chain (`media.video -> visual FX -> clip_output.video`) also follows warp/loop.
- Drop AV files onto the Node Editor canvas: FFmpeg probe detects an audio stream and
  auto-creates/updates the paired `media.video` + `media.audio` nodes with the timeline
  cable. Node Editor footer shows `TL linked`/`free-running`, and the properties panel
  adds Timeline controls and dims transport fields while linked.


## MIDI DAW foundation toggle (28 Des 2026)

- `Preferences::daw.enabled` (`preferences.json` -> `daw.enabled`) and the global runtime
  flag `core::midiDawEnabled()` / `setMidiDawEnabled()` control the third RONA foundation
  (MIDI beat/looping + internal synth/VST instruments) without touching project data.
- Toggle UI: **Preferences > Features > Enable MIDI DAW** (View menu no longer hosts MIDI DAW / Studio mode).
- The Preferences **Features** tab groups Appearance (theme), core foundation (always-on
  Audio & Video Mixer + Visual Effects), additional feature toggles (3D Engine, MIDI DAW),
  and the future Performance & Add-ons area (system analyzer + add-on/plugin manager).
- Custom themes (`src/rona/ui/theme_editor_dialog.*`, `ui::saveCustomTheme` /
  `deleteCustomTheme`) edit semantic colour roles on top of a built-in base and persist to
  `<settingsDir>/themes.json`; built-in `kThemes` stay immutable, custom palettes are
  rebuilt dynamically and exposed through `availableThemes()` / View > Theme.
- **View > Save Layout** calls `MainWindow::saveLayout()` explicitly (same `layout.ini`
  written on close); **Reset Layout** clears it and restores the factory dock layout.
- Disabled behavior: `core::isMidiDawNodeType()` classifies DAW-only modules; the palette
  hides them (legacy `findNodeType()` still resolves them so old graphs compile) while basic
  audio generators (`oscillator`, `audio_noise`) and `media.audio` stay available;
  `prepareAudioPlan()` skips DAW modules and rebuilds plans when the flag changes;
  `MainWindow` hides/disables MIDI Clip dock, MIDI source menus/items, layer
  Instrument/MIDI Out/VST controls, and suppresses DAW layer/clip instrument tracks.
  Video, media audio, audio FX, utility nodes, 3D and Dashboard/VJ MIDI control stay live.

## Cooked audio sidecar (28 Des 2026)

- `CookJob` now bakes audio alongside visual HAP output, or audio-only when the clip has no
  visual output: node-graph `audio_output` via `renderAudioBlock()`, and MIDI -> layer or
  clip instrument (built-in synth/drum or VST via a private `LayerSynthEngine`).
- Audio sidecar is raw interleaved stereo f32 @ 48 kHz (`<clipId>-<key>.f32`) described by
  additive `CookMeta` fields `has_audio`, `audio_file`, `audio_frames`,
  `audio_sample_rate`, `audio_context_hash`; `CookRecipe.audio_context_hash` includes the
  layer instrument in the cook key (empty for visual-only keys for backward compatibility).
- Runtime plays the sidecar through `AudioEngine` using `AudioClipSpec::directPcm` (maps
  the .f32 directly as `PcmClip`, no FFmpeg decode), suppresses the live MIDI/instrument
  track for that clip, and keeps Layer Audio FX live. Audio-only cooked clips suppress the
  live node-graph source. Layer instrument changes invalidate the audio cook and fall back
  live until Recook. `cleanupCookCache`, Save As migration, status and `evaluateCookStatus`
  handle visual + audio files.
