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
