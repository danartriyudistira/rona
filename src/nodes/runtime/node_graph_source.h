#pragma once

#include "nodes/modules/midi/midi_clip_data.h"

namespace rona::render {

/// Registers the `rona_nodes` OBS source (Rona Nodes graph runtime).
void registerNodeGraphSource();

/// Forwards the clip-level Transform (including FFT / BPM / Timeline modulation) into a
/// `rona_nodes` source so the whole rendered graph is positioned, scaled, rotated and
/// anchor-pivoted like any other clip. Vector-only shape/pattern graphs still bake the
/// transform in vector space; all other graphs apply it once to the final frame.
void setNodeGraphClipTransform(void* source, float posXNorm, float posYNorm, float scaleX,
                               float scaleY, float rotationDeg, float anchorX, float anchorY);

/// Forwards the clip-level `MidiClipData` (edited in the DAW `MIDI Clip` panel) into a
/// `rona_nodes` source so `MIDI In` ("midi_in") nodes stream notes without graph recompilation.
void setNodeGraphClipMidi(void* source, const core::MidiClipData& midiClip);

/// Applies the live layer/clip audio gain, pan and mute to a `rona_nodes` source. When the
/// AudioEngine mixer owns node graph rendering this replaces the OBS source fader/balance.
void setNodeGraphAudioLevels(void* source, float gain, float pan, bool active);

/// Drops decoded video frame feeds held by the Node Editor preview pool. Called when the
/// editor closes so preview-only decoders stop immediately; live output sources keep their
/// own reference through the shared feed registry.
void releaseNodeGraphPreviewFeeds();

} // namespace rona::render
