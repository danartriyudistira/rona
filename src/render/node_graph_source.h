#pragma once

#include "core/midi_clip_data.h"

namespace rona::render {

/// Registers the `rona_nodes` OBS source (Rona Nodes graph runtime).
void registerNodeGraphSource();

/// Forwards the clip-level Transform (including FFT / BPM / Timeline modulation) into a
/// `rona_nodes` source so vector shapes and patterns scale/rotate/translate inside the full
/// composition canvas without cropping or shrinking the canvas frame.
void setNodeGraphClipTransform(void* source, float posXNorm, float posYNorm, float scaleX,
                               float scaleY, float rotationDeg);

/// Forwards the clip-level `MidiClipData` (edited in the DAW `MIDI Clip` panel) into a
/// `rona_nodes` source so `MIDI In` ("midi_in") nodes stream notes without graph recompilation.
void setNodeGraphClipMidi(void* source, const core::MidiClipData& midiClip);

} // namespace rona::render
