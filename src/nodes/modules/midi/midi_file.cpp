#include "nodes/modules/midi/midi_file.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <utility>

namespace rona::core {
namespace {

constexpr size_t kMaxNotes = 16384;

struct Reader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;

    bool has(size_t count) const { return pos + count <= size; }
    bool u8(uint8_t& value) {
        if (!has(1)) return false;
        value = data[pos++];
        return true;
    }
    bool u16(uint16_t& value) {
        if (!has(2)) return false;
        value = static_cast<uint16_t>((data[pos] << 8) | data[pos + 1]);
        pos += 2;
        return true;
    }
    bool u32(uint32_t& value) {
        if (!has(4)) return false;
        value = (static_cast<uint32_t>(data[pos]) << 24) |
                (static_cast<uint32_t>(data[pos + 1]) << 16) |
                (static_cast<uint32_t>(data[pos + 2]) << 8) |
                static_cast<uint32_t>(data[pos + 3]);
        pos += 4;
        return true;
    }
    bool vlq(uint32_t& value) {
        value = 0;
        for (int i = 0; i < 4; ++i) {
            uint8_t byte = 0;
            if (!u8(byte)) return false;
            value = (value << 7) | (byte & 0x7F);
            if (!(byte & 0x80)) return true;
        }
        return false;
    }
    bool skip(size_t count) {
        if (!has(count)) return false;
        pos += count;
        return true;
    }
};

struct ActiveNote {
    double start = 0.0;
    int velocity = 100;
};

using ActiveMap = std::map<std::pair<int, int>, std::vector<ActiveNote>>;

void closeNote(MidiSong& out, ActiveMap& active, int channel, int pitch, double beat,
               int velocity, int closingVelocity) {
    const auto key = std::make_pair(channel, pitch);
    const auto it = active.find(key);
    if (it != active.end() && !it->second.empty()) {
        ActiveNote note = it->second.front();
        it->second.erase(it->second.begin());
        if (it->second.empty()) active.erase(it);
        if (out.notes.size() >= kMaxNotes) return;
        MidiNote result;
        result.pitch = pitch;
        result.start = note.start;
        result.length = std::max(0.01, beat - note.start);
        result.velocity = std::clamp(note.velocity, 1, 127);
        result.channel = channel;
        out.notes.push_back(result);
        return;
    }
    // An orphan note-off: nothing to close.
    (void)velocity;
    (void)closingVelocity;
}

bool parseTrack(Reader& reader, double beatsPerTick, MidiSong& out, std::string* error) {
    uint32_t trackLength = 0;
    if (!reader.u32(trackLength)) {
        if (error) *error = "truncated MIDI track length";
        return false;
    }
    if (!reader.has(trackLength)) {
        if (error) *error = "truncated MIDI track data";
        return false;
    }
    const size_t end = reader.pos + trackLength;
    uint32_t ticks = 0;
    uint8_t runningStatus = 0;
    ActiveMap active;

    while (reader.pos < end) {
        uint32_t delta = 0;
        if (!reader.vlq(delta)) {
            if (error) *error = "invalid MIDI delta time";
            return false;
        }
        ticks += delta;
        const double beat = static_cast<double>(ticks) * beatsPerTick;

        uint8_t status = 0;
        if (!reader.u8(status)) {
            if (error) *error = "truncated MIDI event";
            return false;
        }
        if (status < 0x80) {
            if (runningStatus == 0) {
                if (error) *error = "MIDI running status without a status byte";
                return false;
            }
            --reader.pos; // data byte belongs to the running-status message
            status = runningStatus;
        }

        if (status == 0xFF) {
            uint8_t type = 0;
            uint32_t length = 0;
            if (!reader.u8(type) || !reader.vlq(length) || !reader.skip(length)) {
                if (error) *error = "truncated MIDI meta event";
                return false;
            }
            runningStatus = 0; // meta events clear running status
            continue;
        }
        if (status == 0xF0 || status == 0xF7) {
            uint32_t length = 0;
            if (!reader.vlq(length) || !reader.skip(length)) {
                if (error) *error = "truncated MIDI sysex event";
                return false;
            }
            runningStatus = 0;
            continue;
        }

        if (status < 0xF0) {
            runningStatus = status;
            const int command = (status >> 4) & 0x0F;
            const int channel = status & 0x0F;
            if (command == 0x8 || command == 0x9) {
                uint8_t pitch = 0;
                uint8_t velocity = 0;
                if (!reader.u8(pitch) || !reader.u8(velocity)) {
                    if (error) *error = "truncated MIDI note event";
                    return false;
                }
                if (command == 0x9 && velocity > 0) {
                    if (active[std::make_pair(channel, pitch)].size() < 64)
                        active[std::make_pair(channel, pitch)].push_back(
                            ActiveNote{beat, velocity});
                } else {
                    closeNote(out, active, channel, pitch, beat, velocity, velocity);
                }
            } else if (command == 0xC || command == 0xD) {
                if (!reader.skip(1)) {
                    if (error) *error = "truncated MIDI program event";
                    return false;
                }
            } else {
                if (!reader.skip(2)) {
                    if (error) *error = "truncated MIDI channel event";
                    return false;
                }
            }
            continue;
        }

        // System common messages. They are rare in SMF, but skipping their data keeps the
        // stream aligned instead of treating the next byte as a fresh event.
        runningStatus = 0;
        if (status == 0xF1 || status == 0xF3) {
            if (!reader.skip(1)) return false;
        } else if (status == 0xF2) {
            if (!reader.skip(2)) return false;
        }
    }

    const double endBeat = static_cast<double>(ticks) * beatsPerTick;
    for (auto& [key, notes] : active) {
        for (const ActiveNote& note : notes) {
            if (out.notes.size() >= kMaxNotes) break;
            MidiNote result;
            result.pitch = key.second;
            result.start = note.start;
            result.length = std::max(0.01, endBeat - note.start);
            result.velocity = std::clamp(note.velocity, 1, 127);
            result.channel = key.first;
            out.notes.push_back(result);
        }
    }
    return true;
}

size_t findChunk(const uint8_t* data, size_t size, const char* id, size_t start = 0) {
    if (size < 4) return std::string::npos;
    for (size_t i = start; i + 4 <= size; ++i) {
        if (std::memcmp(data + i, id, 4) == 0) return i;
    }
    return std::string::npos;
}

} // namespace

bool parseMidiBytes(const uint8_t* data, size_t size, MidiSong& out, std::string* error) {
    out = {};
    if (error) error->clear();
    if (!data || size < 14) {
        if (error) *error = "file is too small for a MIDI header";
        return false;
    }

    // RIFF/RMID wrappers put the ordinary SMF after a RIFF header. Searching for MThd is
    // simpler and more robust than walking every chunk type.
    const size_t header = findChunk(data, size, "MThd");
    if (header == std::string::npos) {
        if (error) *error = "MIDI header not found";
        return false;
    }
    Reader reader{data, size, header};
    char id[4]{};
    if (!reader.skip(4)) return false;
    uint32_t headerLength = 0;
    if (!reader.u32(headerLength) || headerLength < 6 || !reader.has(headerLength)) {
        if (error) *error = "invalid MIDI header length";
        return false;
    }
    const size_t headerEnd = reader.pos + headerLength;
    uint16_t format = 0;
    uint16_t tracks = 0;
    uint16_t division = 0;
    if (!reader.u16(format) || !reader.u16(tracks) || !reader.u16(division)) {
        if (error) *error = "truncated MIDI header";
        return false;
    }
    reader.pos = headerEnd;

    double beatsPerTick = 0.0;
    if (division & 0x8000) {
        // SMPTE: high byte is negative frames/second, low byte is ticks/frame. The file is
        // absolute time, so map it to beats at a 120 BPM reference like Infinite does.
        const int framesPerSecond = 256 - ((division >> 8) & 0xFF);
        const int ticksPerFrame = division & 0xFF;
        if (framesPerSecond <= 0 || ticksPerFrame <= 0) {
            if (error) *error = "invalid SMPTE MIDI division";
            return false;
        }
        beatsPerTick = (1.0 / (framesPerSecond * ticksPerFrame)) * 2.0;
    } else {
        if (division == 0) {
            if (error) *error = "invalid MIDI ticks-per-beat";
            return false;
        }
        beatsPerTick = 1.0 / static_cast<double>(division);
    }

    for (uint16_t track = 0; track < tracks; ++track) {
        const size_t chunk = findChunk(data, size, "MTrk", reader.pos);
        if (chunk == std::string::npos) break;
        reader.pos = chunk + 4;
        if (!parseTrack(reader, beatsPerTick, out, error)) return false;
    }

    std::sort(out.notes.begin(), out.notes.end(), [](const MidiNote& a, const MidiNote& b) {
        if (a.start != b.start) return a.start < b.start;
        if (a.pitch != b.pitch) return a.pitch < b.pitch;
        return a.channel < b.channel;
    });
    for (const MidiNote& note : out.notes)
        out.lengthBeats = std::max(out.lengthBeats, note.start + note.length);
    return true;
}

bool loadMidiFile(const std::string& path, MidiSong& out, std::string* error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (error) *error = "could not open MIDI file";
        return false;
    }
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0 || length > 64 * 1024 * 1024) {
        if (error) *error = "MIDI file is empty or too large";
        return false;
    }
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    file.read(reinterpret_cast<char*>(bytes.data()), length);
    if (!file) {
        if (error) *error = "could not read MIDI file";
        return false;
    }
    return parseMidiBytes(bytes.data(), bytes.size(), out, error);
}

} // namespace rona::core
