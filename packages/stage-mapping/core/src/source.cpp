#include "stage_mapping/source.h"
#include "stage_mapping/defaults.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <map>
#include <shared_mutex>
#endif

namespace rona::stage {
namespace {

namespace d = rona::stage::defaults;

constexpr uint32_t kMagic = d::kSharedFrameMagic;
constexpr uint32_t kFormatRgba8 = 1;
constexpr size_t kMaxFrameBytes = static_cast<size_t>(d::kMaxFrameWidth) *
                                  static_cast<size_t>(d::kMaxFrameHeight) * 4ull;
constexpr int kMaxWidth = d::kMaxFrameWidth;
constexpr int kMaxHeight = d::kMaxFrameHeight;

struct SharedFrameHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t active;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint64_t sequence;
    uint64_t timestampMs;
    uint64_t reserved[6];
};

static_assert(sizeof(SharedFrameHeader) <= 128, "shared header should stay cache-line sized");

size_t mappingSize() { return sizeof(SharedFrameHeader) + kMaxFrameBytes; }

std::string sanitizeChannelPart(const std::string& text) {
    std::string out;
    for (char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-')
            out.push_back(c);
        else
            out.push_back('_');
    }
    if (out.empty()) out = "source";
    if (out.size() > 48) out.resize(48);
    return out;
}

uint64_t nowEpochMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

#ifdef _WIN32

std::wstring widenUtf8(const std::string& value) {
    if (value.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
    if (needed <= 0) return {};
    std::wstring wide(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, wide.data(), needed);
    if (!wide.empty() && wide.back() == L'\0') wide.pop_back();
    return wide;
}

struct ShmHandle {
    HANDLE mapping = nullptr;
    void* view = nullptr;
    bool create = false;

    bool open(const std::string& channel, bool createNew, std::string& error) {
        const std::wstring wide = widenUtf8(channel);
        if (wide.empty()) {
            error = "empty shared-memory channel";
            return false;
        }
        if (createNew) {
            mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                         static_cast<DWORD>(mappingSize()), wide.c_str());
        } else {
            mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, wide.c_str());
        }
        if (!mapping) {
            error = "shared-memory channel not found: " + channel;
            return false;
        }
        view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, mappingSize());
        if (!view) {
            error = "MapViewOfFile failed for " + channel;
            CloseHandle(mapping);
            mapping = nullptr;
            return false;
        }
        create = createNew;
        return true;
    }

    void close() {
        if (view) UnmapViewOfFile(view);
        if (mapping) CloseHandle(mapping);
        view = nullptr;
        mapping = nullptr;
    }
};

#else

std::map<std::string, std::vector<uint8_t>>& inProcessBuffers() {
    static std::map<std::string, std::vector<uint8_t>> buffers;
    return buffers;
}

struct ShmHandle {
    std::string channel;
    void* view = nullptr;
    bool create = false;

    bool open(const std::string& name, bool createNew, std::string& error) {
        if (name.empty()) {
            error = "empty shared-memory channel";
            return false;
        }
        // Portable fallback for non-Windows builds: process-local shared buffers. Real
        // cross-process transport on Windows uses named file mappings above.
        auto& buffers = inProcessBuffers();
        if (createNew) {
            buffers[name].assign(mappingSize(), 0);
        } else if (buffers.find(name) == buffers.end()) {
            error = "shared-memory channel not found: " + name;
            return false;
        }
        view = buffers[name].data();
        channel = name;
        create = createNew;
        return true;
    }
    void close() {
        view = nullptr;
        if (create) onClosed(channel);
    }
    static void onClosed(const std::string& name) {
        auto& buffers = inProcessBuffers();
        auto it = buffers.find(name);
        if (it != buffers.end()) {
            if (it->second.size() >= sizeof(SharedFrameHeader)) {
                auto* header = reinterpret_cast<SharedFrameHeader*>(it->second.data());
                header->active = 0;
            }
        }
    }
};

#endif

} // namespace

const char* defaultRonaOutputChannel() { return d::kRonaOutputChannel; }

std::string channelNameForSource(const SourceDef& source) {
    static const std::string prefix = d::kSharedMemoryPrefix;
    if (source.locator.rfind(prefix, 0) == 0 && source.locator.size() > prefix.size())
        return source.locator.substr(prefix.size());
    if (source.kind == SourceKind::RonaOutput) return defaultRonaOutputChannel();
    return std::string(d::kBridgeChannelPrefix) + sourceKindToString(source.kind) + "_" +
           std::to_string(source.id) + "_" + sanitizeChannelPart(source.locator);
}

struct SharedFrameWriter::Impl {
#ifdef _WIN32
    ShmHandle handle;
#else
    ShmHandle handle;
#endif
    int width = 0;
    int height = 0;
};

SharedFrameWriter::SharedFrameWriter() = default;
SharedFrameWriter::~SharedFrameWriter() { close(); }

bool SharedFrameWriter::open(const std::string& channel, int width, int height) {
    close();
    if (width <= 0 || height <= 0 || width > kMaxWidth || height > kMaxHeight ||
        static_cast<size_t>(width) * static_cast<size_t>(height) * 4ull > kMaxFrameBytes) {
        lastError_ = "frame dimensions exceed shared-memory capacity";
        return false;
    }
    auto impl = std::make_unique<Impl>();
    std::string error;
    if (!impl->handle.open(channel, true, error)) {
        lastError_ = error;
        return false;
    }
    impl->width = width;
    impl->height = height;
    auto* header = static_cast<SharedFrameHeader*>(impl->handle.view);
    std::memset(header, 0, sizeof(SharedFrameHeader));
    header->magic = kMagic;
    header->version = 1;
    header->format = kFormatRgba8;
    header->width = static_cast<uint32_t>(width);
    header->height = static_cast<uint32_t>(height);
    header->active = 1;
    impl_ = std::move(impl);
    channel_ = channel;
    frames_ = 0;
    lastError_.clear();
    return true;
}

bool SharedFrameWriter::publish(const Image& frame, uint64_t timestampMs) {
    if (!impl_ || !frame.valid()) return false;
    if (frame.width > impl_->width || frame.height > impl_->height) {
        lastError_ = "frame is larger than the negotiated shared-memory surface";
        return false;
    }
    const size_t bytes = static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height) * 4;
    if (bytes > kMaxFrameBytes) {
        lastError_ = "frame exceeds shared-memory capacity";
        return false;
    }
    auto* header = static_cast<SharedFrameHeader*>(impl_->handle.view);
    auto* pixels = reinterpret_cast<uint8_t*>(header + 1);
    const uint64_t stamp = timestampMs ? timestampMs : nowEpochMs();
    // Seqlock-style publish: odd sequence while writing, even after the pixels are stable.
    const uint64_t seq = header->sequence + 1;
    header->sequence = seq | 1ull;
    std::atomic_thread_fence(std::memory_order_release);
    header->width = static_cast<uint32_t>(frame.width);
    header->height = static_cast<uint32_t>(frame.height);
    header->format = kFormatRgba8;
    header->timestampMs = stamp;
    header->active = 1;
    std::memcpy(pixels, frame.rgba.data(), bytes);
    std::atomic_thread_fence(std::memory_order_release);
    header->sequence = seq + 1;
    ++frames_;
    lastError_.clear();
    return true;
}

void SharedFrameWriter::close() {
    if (impl_) {
        if (impl_->handle.view) {
            auto* header = static_cast<SharedFrameHeader*>(impl_->handle.view);
            header->active = 0;
        }
        impl_->handle.close();
        impl_.reset();
    }
    channel_.clear();
}

struct SharedFrameReader::Impl {
    ShmHandle handle;
};

SharedFrameReader::SharedFrameReader() = default;
SharedFrameReader::~SharedFrameReader() { close(); }

bool SharedFrameReader::open(const std::string& channel) {
    close();
    auto impl = std::make_unique<Impl>();
    std::string error;
    if (!impl->handle.open(channel, false, error)) {
        lastError_ = error;
        return false;
    }
    impl_ = std::move(impl);
    lastSequence_ = 0;
    lastError_.clear();
    return true;
}

bool SharedFrameReader::poll(Image& out, uint64_t& sequence, uint64_t& timestampMs) {
    if (!impl_) return false;
    auto* header = static_cast<SharedFrameHeader*>(impl_->handle.view);
    if (!header || header->magic != kMagic || header->format != kFormatRgba8 ||
        header->active == 0)
        return false;
    const uint64_t seq1 = header->sequence;
    if ((seq1 & 1ull) != 0 || seq1 == 0 || seq1 <= lastSequence_) return false;
    const uint32_t width = header->width;
    const uint32_t height = header->height;
    if (width == 0 || height == 0 || width > static_cast<uint32_t>(kMaxWidth) ||
        height > static_cast<uint32_t>(kMaxHeight))
        return false;
    const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4ull;
    if (bytes > kMaxFrameBytes) return false;
    Image frame;
    frame.allocate(static_cast<int>(width), static_cast<int>(height));
    std::atomic_thread_fence(std::memory_order_acquire);
    std::memcpy(frame.rgba.data(), reinterpret_cast<const uint8_t*>(header + 1), bytes);
    const uint64_t timestamp = header->timestampMs;
    std::atomic_thread_fence(std::memory_order_acquire);
    const uint64_t seq2 = header->sequence;
    if (seq1 != seq2) return false;
    out = std::move(frame);
    sequence = seq2;
    timestampMs = timestamp;
    lastSequence_ = seq2;
    lastError_.clear();
    return true;
}

void SharedFrameReader::close() {
    if (impl_) {
        impl_->handle.close();
        impl_.reset();
    }
    lastSequence_ = 0;
}

RonaOutputPublisher& RonaOutputPublisher::instance() {
    static RonaOutputPublisher publisher;
    return publisher;
}

void RonaOutputPublisher::configure(bool enabled, const std::string& channel, int width,
                                    int height) {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = enabled;
    if (width > 0) width_ = std::min(width, d::kMaxFrameWidth);
    if (height > 0) height_ = std::min(height, d::kMaxFrameHeight);
    if (!enabled_) {
        writer_.close();
        return;
    }
    const std::string target =
        channel.empty() ? std::string(defaultRonaOutputChannel()) : channel;
    if (!writer_.isOpen() || writer_.channel() != target) {
        writer_.open(target, width_, height_);
    }
}

bool RonaOutputPublisher::enabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return enabled_;
}

bool RonaOutputPublisher::publish(const Image& frame) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!enabled_ || !frame.valid()) return false;
    if (!writer_.isOpen()) {
        if (!writer_.open(defaultRonaOutputChannel(), std::max(frame.width, width_),
                          std::max(frame.height, height_)))
            return false;
    }
    if (frame.width > width_ || frame.height > height_) {
        // Grow the shared surface when RONA's canvas changes resolution.
        width_ = frame.width;
        height_ = frame.height;
        writer_.open(writer_.channel(), width_, height_);
    }
    return writer_.publish(frame);
}

void RonaOutputPublisher::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = false;
    writer_.close();
}

std::string RonaOutputPublisher::channel() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return writer_.isOpen() ? writer_.channel() : std::string(defaultRonaOutputChannel());
}

std::vector<SourceAdapterInfo> sourceAdapterInfos() {
    return {
        {SourceKind::RonaOutput, "Rona Output", true, false,
         "Built-in shared-memory IPC from the RONA renderer (same machine)"},
        {SourceKind::Spout, "Spout", true, false,
         "Built-in SpoutDX receiver (same machine); shared-memory bridge fallback"},
        {SourceKind::Ndi, "NDI", true, false,
         "NDI receiver via installed Processing.NDI runtime (dynamic load); bridge fallback"},
        {SourceKind::Capture, "Capture Card", false, true,
         "Capture device (DeckLink/HDMI/Webcam); attach via optional capture bridge adapter"},
        {SourceKind::WebRtmp, "Web", true, false,
         "HTTP(S) image snapshot or MJPEG stream receiver"},
        {SourceKind::Media, "Media (Video/Image)", true, false,
         "Local image (Qt image loader) and video (FFmpeg decode) file receiver"},
        {SourceKind::TestPattern, "Dummy Pattern", true, false,
         "Internal animated dummy pattern for standalone mode (no RONA required)"},
    };
}

void SourceRuntime::configure(const StageProject& project) {
    entries_.clear();
    patternFrame_.clear();
    for (const SourceDef& def : project.sources) {
        if (!def.enabled) continue;
        Entry entry;
        entry.def = def;
        entry.state.def = def;
        entry.state.status = SourceStatus::Disconnected;
        entry.reader = std::make_unique<SharedFrameReader>();
        const std::string channel = channelNameForSource(def);
        const bool opened = entry.reader->open(channel);
        entry.state.detail = opened ? (def.kind == SourceKind::RonaOutput
                                           ? "Waiting for RONA Output"
                                           : "Waiting for adapter bridge")
                                    : "Channel not published yet";
        if (def.kind == SourceKind::TestPattern) {
            entry.state.detail = "Internal test pattern";
        }
        entries_[def.id] = std::move(entry);
    }
}

void SourceRuntime::poll(uint64_t nowMs) {
    const uint64_t now = nowMs ? nowMs : epochNowMs();
    for (auto& [id, entry] : entries_) {
        SourceDef& def = entry.def;
        if (def.kind == SourceKind::TestPattern) {
            const int w = 160;
            const int h = 90;
            Image pattern;
            pattern.allocate(w, h);
            const uint64_t tick = patternFrame_[id] + 1;
            patternFrame_[id] = tick;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    uint8_t* px = &pattern.rgba[(static_cast<size_t>(y) * w + x) * 4];
                    const bool bar = ((x + static_cast<int>(tick * 3)) / 12) % 2 == 0;
                    const bool grid = (x % 16 == 0) || (y % 16 == 0);
                    px[0] = bar ? 230 : 30;
                    px[1] = static_cast<uint8_t>((x * 255) / std::max(1, w - 1));
                    px[2] = static_cast<uint8_t>((y * 255) / std::max(1, h - 1));
                    px[3] = 255;
                    if (grid) {
                        px[0] = 255;
                        px[1] = 255;
                        px[2] = 255;
                    }
                }
            }
            entry.lastFrame = std::move(pattern);
            entry.state.hasFrame = true;
            entry.state.sequence = tick;
            entry.state.frameRevision += 1;
            entry.state.timestampMs = now;
            entry.state.status = SourceStatus::Live;
            entry.state.detail = "Internal test pattern";
            continue;
        }
        // Senders/bridges may start after Rona Display configured the source; retry the
        // shared-memory channel until it exists so late-started Rona Output/adapters work.
        if (entry.reader && !entry.reader->isOpen()) {
            entry.reader->open(channelNameForSource(def));
        }
        Image fresh;
        uint64_t seq = 0;
        uint64_t stamp = 0;
        if (entry.reader && entry.reader->poll(fresh, seq, stamp)) {
            entry.lastFrame = std::move(fresh);
            entry.state.hasFrame = true;
            entry.state.sequence = seq;
            entry.state.frameRevision += 1;
            entry.state.timestampMs = stamp ? stamp : now;
        }
        if (!entry.state.hasFrame || entry.state.timestampMs == 0) {
            entry.state.status = SourceStatus::Disconnected;
            entry.state.detail = def.kind == SourceKind::RonaOutput
                                     ? "Waiting for RONA Output"
                                     : "Waiting for adapter bridge";
            continue;
        }
        const uint64_t age =
            now >= entry.state.timestampMs ? now - entry.state.timestampMs : 0;
        const uint64_t stale =
            static_cast<uint64_t>(std::max(d::kMinStaleTimeoutMs, def.staleTimeoutMs));
        if (age <= stale) {
            entry.state.status = SourceStatus::Live;
            entry.state.detail = "Live";
        } else if (age <= stale * 4) {
            entry.state.status = SourceStatus::Stale;
            entry.state.detail = "Stale (last frame held by policy)";
        } else {
            entry.state.status = SourceStatus::Disconnected;
            entry.state.detail = "Disconnected";
        }
    }
}

void SourceRuntime::ingestFrame(uint64_t sourceId, Image frame, uint64_t nowMs) {
    auto it = entries_.find(sourceId);
    if (it == entries_.end() || !frame.valid()) return;
    Entry& entry = it->second;
    entry.lastFrame = std::move(frame);
    entry.state.hasFrame = true;
    entry.state.sequence += 1;
    entry.state.frameRevision += 1;
    entry.state.timestampMs = nowMs ? nowMs : epochNowMs();
    entry.state.status = SourceStatus::Live;
    entry.state.detail = "Live";
}

void SourceRuntime::touchSource(uint64_t sourceId, uint64_t nowMs) {
    auto it = entries_.find(sourceId);
    if (it == entries_.end()) return;
    Entry& entry = it->second;
    if (!entry.state.hasFrame) return;
    entry.state.timestampMs = nowMs ? nowMs : epochNowMs();
    entry.state.status = SourceStatus::Live;
    entry.state.detail = "Live";
}

void SourceRuntime::clearFrame(uint64_t sourceId) {
    auto it = entries_.find(sourceId);
    if (it == entries_.end()) return;
    it->second.lastFrame.clear();
    it->second.state.hasFrame = false;
    it->second.state.sequence = 0;
    it->second.state.timestampMs = 0;
    it->second.state.status = SourceStatus::Disconnected;
    it->second.state.detail = "Cleared";
}

const SourceState* SourceRuntime::state(uint64_t sourceId) const {
    auto it = entries_.find(sourceId);
    return it == entries_.end() ? nullptr : &it->second.state;
}

std::vector<SourceState> SourceRuntime::states() const {
    std::vector<SourceState> out;
    out.reserve(entries_.size());
    for (const auto& [id, entry] : entries_) out.push_back(entry.state);
    return out;
}

const Image* SourceRuntime::effectiveFrame(uint64_t sourceId) const {
    auto it = entries_.find(sourceId);
    if (it == entries_.end()) return nullptr;
    const Entry& entry = it->second;
    if (!entry.state.hasFrame || !entry.lastFrame.valid()) return nullptr;
    if (entry.state.status == SourceStatus::Live) return &entry.lastFrame;
    return entry.def.fallback == FallbackPolicy::HoldLastFrame ? &entry.lastFrame : nullptr;
}

uint64_t SourceRuntime::epochNowMs() { return nowEpochMs(); }

} // namespace rona::stage
