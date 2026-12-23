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

