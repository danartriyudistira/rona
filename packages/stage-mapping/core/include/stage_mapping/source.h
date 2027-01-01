#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "stage_mapping/types.h"

namespace rona::stage {

/// Default shared-memory channel used by RONA's live composition output.
const char* defaultRonaOutputChannel();

/// Deterministic IPC channel for a source. `shm:<name>` in SourceDef::locator selects an
/// explicit channel; RonaOutput uses the default RONA channel; external adapters use
/// Local\RonaStageMapping_Bridge_<kind>_<id>.
std::string channelNameForSource(const SourceDef& source);

/// Cross-process frame transport over a named shared-memory region with a seqlock header.
/// Used both for RONA -> Stage Mapping (same machine) and as the uniform bridge contract
/// for optional Spout/NDI/Capture/Web-RTMP adapters.
class SharedFrameWriter {
public:
    SharedFrameWriter();
    ~SharedFrameWriter();
    SharedFrameWriter(const SharedFrameWriter&) = delete;
    SharedFrameWriter& operator=(const SharedFrameWriter&) = delete;

    bool open(const std::string& channel, int width, int height);
    bool publish(const Image& frame, uint64_t timestampMs = 0);
    void close();
    bool isOpen() const { return impl_ != nullptr; }
    const std::string& channel() const { return channel_; }
    uint64_t publishedFrames() const { return frames_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string channel_;
    uint64_t frames_ = 0;
    std::string lastError_;
};

class SharedFrameReader {
public:
    SharedFrameReader();
    ~SharedFrameReader();
    SharedFrameReader(const SharedFrameReader&) = delete;
    SharedFrameReader& operator=(const SharedFrameReader&) = delete;

    bool open(const std::string& channel);
    /// Reads a newer frame into `out`. Returns true only when a new sequence was published.
    bool poll(Image& out, uint64_t& sequence, uint64_t& timestampMs);
    void close();
    bool isOpen() const { return impl_ != nullptr; }
    const std::string& lastError() const { return lastError_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    uint64_t lastSequence_ = 0;
    std::string lastError_;
};

/// Process-wide publisher embedded in RONA's render path. Disabled by default: RONA only
/// pays the GPU readback when Advanced Display / Stage Mapping asks for it.
class RonaOutputPublisher {
public:
    static RonaOutputPublisher& instance();

    void configure(bool enabled, const std::string& channel = {}, int width = 0, int height = 0);
    bool enabled() const;
    bool publish(const Image& frame);
    void close();
    std::string channel() const;

private:
    RonaOutputPublisher() = default;
    mutable std::mutex mutex_;
    bool enabled_ = false;
    int width_ = 1920;
    int height_ = 1080;
    SharedFrameWriter writer_;
};

struct SourceAdapterInfo {
    SourceKind kind = SourceKind::RonaOutput;
    const char* label = "";
    bool builtIn = false;
    bool requiresExternalBridge = false;
    std::string detail;
};

/// Capability table shown in the UI. Rona Output is built in; Spout/NDI/Capture/Web-RTMP
/// attach through the shared-memory adapter bridge contract (optional native helpers).
std::vector<SourceAdapterInfo> sourceAdapterInfos();

struct SourceState {
    SourceDef def;
    SourceStatus status = SourceStatus::Disconnected;
    bool hasFrame = false;
    uint64_t sequence = 0;
    /// Monotonic frame-content counter owned by SourceRuntime. Unlike publisher sequence
    /// numbers (which can restart when a sender reconnects), this never repeats, so
    /// consumers can reliably refresh cached copies when a new frame arrives.
    uint64_t frameRevision = 0;
    uint64_t timestampMs = 0;
    std::string detail;
};

/// Keeps one cached frame per SourceDef and enforces live/stale/disconnected + fallback
/// policy. Multiple layers reference the same sourceId and therefore share this frame.
class SourceRuntime {
public:
    void configure(const StageProject& project);
    void poll(uint64_t nowMs = 0);
    /// Inject a frame from an in-process adapter (tests, embedded capture, local decoder).
    void ingestFrame(uint64_t sourceId, Image frame, uint64_t nowMs = 0);
    /// Drop a cached frame, e.g. when a source is cleared/reconnected.
    void clearFrame(uint64_t sourceId);
    /// Keep an already-ingested frame marked Live without copying it (still images,
    /// between video frames, or connected network streams).
    void touchSource(uint64_t sourceId, uint64_t nowMs = 0);

    const SourceState* state(uint64_t sourceId) const;
    std::vector<SourceState> states() const;
    /// Frame selected by the fallback policy; nullptr means "render black/no content".
    const Image* effectiveFrame(uint64_t sourceId) const;

    static uint64_t epochNowMs();

private:
    struct Entry {
        SourceDef def;
        SourceState state;
        Image lastFrame;
        std::unique_ptr<SharedFrameReader> reader;
    };
    std::map<uint64_t, Entry> entries_;
    std::map<uint64_t, uint64_t> patternFrame_;
};

} // namespace rona::stage
