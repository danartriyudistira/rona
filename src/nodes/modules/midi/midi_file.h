#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rona::core {

/// A Standard MIDI File note reduced to the project beat grid. Tempo events are ignored:
/// the file is imported at the project BPM, which is what the node editor expects.
struct MidiNote {
    int pitch = 60;
    double start = 0.0;  ///< beats
    double length = 0.25; ///< beats
    int velocity = 100;  ///< 1..127
    int channel = 0;     ///< 0-based
};

struct MidiSong {
    std::vector<MidiNote> notes;
    double lengthBeats = 0.0;
};

/// Parses format 0/1/2 SMF, including a RIFF/RMID wrapper. Running status is supported.
bool parseMidiBytes(const uint8_t* data, size_t size, MidiSong& out,
                    std::string* error = nullptr);
bool loadMidiFile(const std::string& path, MidiSong& out, std::string* error = nullptr);

} // namespace rona::core
