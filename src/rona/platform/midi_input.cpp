#include "rona/platform/midi_input.h"
#include "rona/platform/external_control.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

namespace rona {
namespace {

constexpr size_t kRingSize = 1024; // power of 2
constexpr size_t kRingMask = kRingSize - 1;

struct RingSlot {
    std::atomic<uint64_t> seq{0};
    std::atomic<uint32_t> packed{0};
};

uint32_t packMsg(const HardwareMidiMessage& m) {
    return static_cast<uint32_t>(m.status) |
           (static_cast<uint32_t>(m.data1) << 8) |
           (static_cast<uint32_t>(m.data2) << 16) |
           (static_cast<uint32_t>(m.deviceIndex) << 24);
}

HardwareMidiMessage unpackMsg(uint32_t p) {
    HardwareMidiMessage m;
    m.status = static_cast<uint8_t>(p & 0xFFu);
    m.data1 = static_cast<uint8_t>((p >> 8) & 0x7Fu);
    m.data2 = static_cast<uint8_t>((p >> 16) & 0x7Fu);
    m.deviceIndex = static_cast<uint8_t>((p >> 24) & 0xFFu);
    return m;
}

#ifdef _WIN32
std::string wideToUtf8(const wchar_t* text) {
    if (!text || !*text) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr, nullptr);
    return out;
}
#endif

class MidiInputService {
public:
    void pushFromCallback(uint8_t status, uint8_t data1, uint8_t data2, uint8_t devIdx) {
        const uint8_t high = status & 0xF0u;
        // Filter out active sensing / system real-time clock spam unless Note/CC/PitchBend
        if (high != 0x80u && high != 0x90u && high != 0xA0u &&
            high != 0xB0u && high != 0xC0u && high != 0xD0u && high != 0xE0u) {
            return;
        }
        HardwareMidiMessage m{status, static_cast<uint8_t>(data1 & 0x7Fu),
                              static_cast<uint8_t>(data2 & 0x7Fu), devIdx};
        if (high == 0xB0u) {
            ExternalControlHub::instance().pushMidiCc(m.status & 0x0Fu, m.data1, m.data2);
        }
        // Normalize NoteOn with velocity 0 -> NoteOff
        if ((m.status & 0xF0u) == 0x90u && m.data2 == 0) {
            m.status = static_cast<uint8_t>(0x80u | (m.status & 0x0Fu));
        }
        const uint64_t pos = writeSeq_.fetch_add(1, std::memory_order_relaxed) + 1;
        RingSlot& slot = ring_[static_cast<size_t>(pos) & kRingMask];
        slot.packed.store(packMsg(m), std::memory_order_relaxed);
        slot.seq.store(pos, std::memory_order_release);
    }

    uint64_t currentCursor() const {
        return writeSeq_.load(std::memory_order_acquire);
    }

    size_t readMessages(uint64_t& ioCursor, HardwareMidiMessage* outBuf, size_t maxOut) const {
        if (!outBuf || maxOut == 0) return 0;
        const uint64_t head = writeSeq_.load(std::memory_order_acquire);
        if (ioCursor >= head) {
            ioCursor = head;
            return 0;
        }
        // If reader fell behind by more than kRingSize, skip forward cleanly
        if (head - ioCursor > kRingSize - 8) {
            ioCursor = head - (kRingSize - 8);
        }
        size_t count = 0;
        while (ioCursor < head && count < maxOut) {
            const uint64_t target = ioCursor + 1;
            const RingSlot& slot = ring_[static_cast<size_t>(target) & kRingMask];
            if (slot.seq.load(std::memory_order_acquire) != target) break;
            outBuf[count++] = unpackMsg(slot.packed.load(std::memory_order_relaxed));
            ioCursor = target;
        }
        return count;
    }

    std::vector<std::string> devices() const {
        std::vector<std::string> names;
#ifdef _WIN32
        const UINT count = midiInGetNumDevs();
        names.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            MIDIINCAPSW caps{};
            if (midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR)
                names.push_back(wideToUtf8(caps.szPname));
        }
#endif
        return names;
    }

    void pollDevices() {
#ifdef _WIN32
        std::lock_guard<std::mutex> lock(mutex_);
        if (shuttingDown_) return;
        const UINT count = midiInGetNumDevs();
        if (count == handles_.size()) return;
        closeAllLocked();
        handles_.resize(count, nullptr);
        for (UINT i = 0; i < count; ++i) {
            HMIDIIN h = nullptr;
            const DWORD_PTR user = static_cast<DWORD_PTR>(i & 0xFFu);
            if (midiInOpen(&h, i, reinterpret_cast<DWORD_PTR>(&winMmCallback), user,
                           CALLBACK_FUNCTION) == MMSYSERR_NOERROR &&
                h != nullptr) {
                midiInStart(h);
                handles_[i] = h;
            }
        }
#endif
    }

    void shutdown() {
#ifdef _WIN32
        std::lock_guard<std::mutex> lock(mutex_);
        shuttingDown_ = true;
        closeAllLocked();
#endif
    }

private:
#ifdef _WIN32
    static void CALLBACK winMmCallback(HMIDIIN, UINT wMsg, DWORD_PTR dwInstance,
                                       DWORD_PTR dwParam1, DWORD_PTR) {
        if (wMsg != MIM_DATA) return;
        const uint8_t status = static_cast<uint8_t>(dwParam1 & 0xFFu);
        const uint8_t data1 = static_cast<uint8_t>((dwParam1 >> 8) & 0xFFu);
        const uint8_t data2 = static_cast<uint8_t>((dwParam1 >> 16) & 0xFFu);
        const uint8_t devIdx = static_cast<uint8_t>(dwInstance & 0xFFu);
        service().pushFromCallback(status, data1, data2, devIdx);
    }

    void closeAllLocked() {
        for (HMIDIIN h : handles_) {
            if (!h) continue;
            midiInStop(h);
            midiInReset(h);
            midiInClose(h);
        }
        handles_.clear();
    }

    std::mutex mutex_;
    bool shuttingDown_ = false;
    std::vector<HMIDIIN> handles_;
#endif

    std::atomic<uint64_t> writeSeq_{0};
    std::array<RingSlot, kRingSize> ring_{};

public:
    static MidiInputService& service() {
        static MidiInputService s;
        return s;
    }
};

} // namespace

MidiInput& MidiInput::instance() {
    static MidiInput inst;
    return inst;
}

std::vector<std::string> MidiInput::devices() const {
    return MidiInputService::service().devices();
}

void MidiInput::pollDevices() {
    MidiInputService::service().pollDevices();
}

uint64_t MidiInput::currentCursor() const {
    return MidiInputService::service().currentCursor();
}

size_t MidiInput::readMessages(uint64_t& ioCursor, HardwareMidiMessage* outBuf, size_t maxOut) const {
    return MidiInputService::service().readMessages(ioCursor, outBuf, maxOut);
}

void MidiInput::injectMessage(uint8_t status, uint8_t data1, uint8_t data2) {
    MidiInputService::service().pushFromCallback(status, data1, data2, 0xFFu);
}

void MidiInput::shutdown() {
    MidiInputService::service().shutdown();
}

} // namespace rona
