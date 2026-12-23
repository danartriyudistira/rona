#include "rona/platform/midi_output.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
#endif

namespace rona {
namespace {

#if defined(__APPLE__)
std::string midiEndpointName(MIDIEndpointRef endpoint) {
    CFStringRef name = nullptr;
    if (MIDIObjectGetStringProperty(endpoint, kMIDIPropertyDisplayName, &name) != noErr || !name)
        MIDIObjectGetStringProperty(endpoint, kMIDIPropertyName, &name);
    if (!name) return {};
    char buffer[512]{};
    std::string out;
    if (CFStringGetCString(name, buffer, sizeof(buffer), kCFStringEncodingUTF8)) out = buffer;
    CFRelease(name);
    return out;
}
#endif

#if defined(_WIN32)
std::string wideToUtf8(const wchar_t* text) {
    if (!text) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) return {};
    std::string out(static_cast<size_t>(length - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), length, nullptr, nullptr);
    return out;
}
#endif

struct Message {
    double deliverAt = 0.0; ///< steady-clock seconds
    uint8_t bytes[3] = {0, 0, 0};
    uint8_t length = 0;
};

double nowSeconds() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

struct Sink {
    explicit Sink(std::string deviceName) : name(std::move(deviceName)) {
        worker = std::thread([this] { run(); });
    }
    ~Sink() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        cv.notify_all();
        if (worker.joinable()) worker.join();
#if defined(_WIN32)
        if (handle) {
            midiOutReset(handle);
            midiOutClose(handle);
        }
#elif defined(__APPLE__)
        if (dest) {
            // Best-effort All Notes Off on every channel so held notes do not stick.
            for (uint8_t ch = 0; ch < 16; ++ch) {
                const uint8_t bytes[3] = {static_cast<uint8_t>(0xB0 | ch), 123, 0};
                sendNow(bytes, 3);
            }
        }
        if (outPort) MIDIPortDispose(outPort);
        if (client) MIDIClientDispose(client);
#endif
    }

#if defined(__APPLE__)
    void sendNow(const uint8_t* bytes, size_t length) {
        if (!outPort || !dest || !bytes || length == 0 || length > 3) return;
        uint8_t storage[64]{};
        MIDIPacketList* list = reinterpret_cast<MIDIPacketList*>(storage);
        MIDIPacket* packet = MIDIPacketListInit(list);
        packet = MIDIPacketListAdd(list, sizeof(storage), packet, 0, length, bytes);
        if (packet) MIDISend(outPort, dest, list);
    }
#endif


    void push(const Message& message) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (queue.size() >= 4096) return;
            // Keep pending messages ordered by delivery time: layers with different
            // offsets (and look-ahead events) share one sink, so FIFO order is not enough.
            if (queue.empty() || queue.back().deliverAt <= message.deliverAt) {
                queue.push_back(message);
            } else {
                auto it = queue.begin();
                while (it != queue.end() && it->deliverAt <= message.deliverAt) ++it;
                queue.insert(it, message);
            }
        }
        cv.notify_one();
    }

#if defined(_WIN32)
    bool openIfNeeded() {
        if (handle) return true;
        if (nowSeconds() - lastOpenAttempt < 2.0) return false;
        lastOpenAttempt = nowSeconds();
        const UINT count = midiOutGetNumDevs();
        for (UINT i = 0; i < count; ++i) {
            MIDIOUTCAPSW caps{};
            if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR) continue;
            if (wideToUtf8(caps.szPname) != name) continue;
            if (midiOutOpen(&handle, i, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR) {
                if (std::getenv("RONA_MIDI_DEBUG"))
                    std::fprintf(stderr, "rona-midi: opened %s\n", name.c_str());
                return true;
            }
            if (std::getenv("RONA_MIDI_DEBUG"))
                std::fprintf(stderr, "rona-midi: could not open %s\n", name.c_str());
            handle = nullptr;
            break;
        }
        return false;
    }
#elif defined(__APPLE__)
    bool openIfNeeded() {
        if (dest) return true;
        if (nowSeconds() - lastOpenAttempt < 2.0) return false;
        lastOpenAttempt = nowSeconds();
        if (!client && MIDIClientCreate(CFSTR("Rona MIDI Output"), nullptr, nullptr, &client) != noErr) {
            client = 0;
            return false;
        }
        if (!outPort && MIDIOutputPortCreate(client, CFSTR("Rona Output"), &outPort) != noErr) {
            outPort = 0;
            return false;
        }
        const ItemCount count = MIDIGetNumberOfDestinations();
        for (ItemCount i = 0; i < count; ++i) {
            const MIDIEndpointRef endpoint = MIDIGetDestination(i);
            if (midiEndpointName(endpoint) != name) continue;
            dest = endpoint;
            if (std::getenv("RONA_MIDI_DEBUG"))
                std::fprintf(stderr, "rona-midi: opened output %s\n", name.c_str());
            return true;
        }
        return false;
    }
#endif

    void run() {
#if defined(_WIN32)
        openIfNeeded();
#endif
        for (;;) {
            Message message;
            {
                std::unique_lock<std::mutex> lock(mutex);
                for (;;) {
                    if (stopping && queue.empty()) return;
                    if (queue.empty()) {
                        cv.wait(lock, [this] { return stopping || !queue.empty(); });
                        continue;
                    }
                    const double wait = queue.front().deliverAt - nowSeconds();
                    if (wait <= 0.0) break;
                    const auto deadline =
                        std::chrono::steady_clock::now() +
                        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                            std::chrono::duration<double>(wait));
                    cv.wait_until(lock, deadline);
                }
                message = queue.front();
                queue.pop_front();
            }
#if defined(_WIN32)
            if (!openIfNeeded()) continue;
            for (;;) {
                const double remaining = message.deliverAt - nowSeconds();
                if (remaining <= 0.0) break;
                if (remaining > 0.0015) {
                    std::this_thread::sleep_for(std::chrono::microseconds(
                        std::min<long long>(static_cast<long long>((remaining - 0.001) * 1e6),
                                            4000)));
                } else if (remaining > 0.00015) {
                    std::this_thread::sleep_for(std::chrono::microseconds(100));
                } else {
                    std::this_thread::yield();
                }
            }
            if (message.length > 0) {
                DWORD packed = message.bytes[0];
                if (message.length > 1) packed |= static_cast<DWORD>(message.bytes[1]) << 8;
                if (message.length > 2) packed |= static_cast<DWORD>(message.bytes[2]) << 16;
                if (midiOutShortMsg(handle, packed) != MMSYSERR_NOERROR) {
                    midiOutReset(handle);
                    midiOutClose(handle);
                    handle = nullptr;
                }
            }
#elif defined(__APPLE__)
            if (!openIfNeeded()) continue;
            const double wait = message.deliverAt - nowSeconds();
            if (wait > 0.0005)
                std::this_thread::sleep_for(std::chrono::microseconds(
                    static_cast<long long>(std::min(wait, 0.020) * 1000000.0)));
            if (message.length > 0) sendNow(message.bytes, message.length);
#else
            (void)message;
#endif
        }
    }

    std::string name;
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Message> queue;
    std::thread worker;
    bool stopping = false;
    double lastOpenAttempt = -10.0;
#if defined(_WIN32)
    HMIDIOUT handle = nullptr;
#elif defined(__APPLE__)
    MIDIClientRef client = 0;
    MIDIPortRef outPort = 0;
    MIDIEndpointRef dest = 0;
#endif
};

std::mutex gMutex;
std::unordered_map<std::string, std::unique_ptr<Sink>> gSinks;

} // namespace

MidiOutput& MidiOutput::instance() {
    static MidiOutput output;
    return output;
}

std::vector<std::string> MidiOutput::devices() const {
    std::vector<std::string> names;
#if defined(_WIN32)
    const UINT count = midiOutGetNumDevs();
    for (UINT i = 0; i < count; ++i) {
        MIDIOUTCAPSW caps{};
        if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR) continue;
        names.push_back(wideToUtf8(caps.szPname));
    }
#elif defined(__APPLE__)
    const ItemCount count = MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < count; ++i) {
        names.push_back(midiEndpointName(MIDIGetDestination(i)));
    }
#endif
    return names;
}

bool MidiOutput::send(const std::string& deviceName, const uint8_t* bytes, size_t length,
                      double delaySeconds) {
    if (deviceName.empty() || !bytes || length == 0 || length > 3) return false;
    Message message;
    message.deliverAt = nowSeconds() + std::max(0.0, delaySeconds);
    message.length = static_cast<uint8_t>(length);
    for (size_t i = 0; i < length; ++i) message.bytes[i] = bytes[i];

    std::lock_guard<std::mutex> lock(gMutex);
    auto& sink = gSinks[deviceName];
    if (!sink) sink = std::make_unique<Sink>(deviceName);
    sink->push(message);
    return true;
}

void MidiOutput::shutdown() {
    std::lock_guard<std::mutex> lock(gMutex);
    gSinks.clear();
}

} // namespace rona
