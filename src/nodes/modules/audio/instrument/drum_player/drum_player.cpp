#include "nodes/modules/audio/instrument/drum_player/drum_player.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

#include "rona/domain/exe_path.h"

namespace rona::core {
namespace {

namespace fs = std::filesystem;

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

uint16_t readU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

float readF32LE(const uint8_t* p) {
    float v = 0.0f;
    std::memcpy(&v, p, sizeof(float));
    return v;
}

double readF64LE(const uint8_t* p) {
    double v = 0.0;
    std::memcpy(&v, p, sizeof(double));
    return v;
}

std::string locateDrumsDirectory() {
    std::vector<fs::path> candidates;
    if (const char* resourceRoot = std::getenv("RONA_RESOURCES_DIR")) {
        if (*resourceRoot) candidates.push_back(fs::path(resourceRoot) / "drums");
    }
    {
        const fs::path exeDir = executableDir();
        candidates.push_back(exeDir / "resources" / "drums");
        candidates.push_back(exeDir.parent_path() / "Resources" / "resources" / "drums");
        candidates.push_back(exeDir.parent_path() / "resources" / "drums");
        candidates.push_back(exeDir.parent_path().parent_path() / "resources" / "drums");
        candidates.push_back(exeDir.parent_path().parent_path().parent_path() / "resources" / "drums");
    }
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (!ec) {
        candidates.push_back(cwd / "resources" / "drums");
        candidates.push_back(cwd.parent_path() / "resources" / "drums");
        candidates.push_back(cwd.parent_path().parent_path() / "resources" / "drums");
    }

    for (const fs::path& dir : candidates) {
        if (fs::exists(dir / "drums.json", ec) || fs::is_directory(dir, ec)) {
            return dir.generic_string();
        }
    }
    return {};
}

std::shared_ptr<const DrumSampleData> buildFallbackSample(size_t padIdx,
                                                          const std::string& category) {
    auto s = std::make_shared<DrumSampleData>();
    s->category = category;
    s->sample_rate = 44100;
    s->num_channels = 2;

    const int type = static_cast<int>(padIdx % 8);
    const int numFrames = (type == 3 || type == 7) ? 14000 : 8820; // ~200-320 ms
    s->left.resize(static_cast<size_t>(numFrames), 0.0f);
    s->right.resize(static_cast<size_t>(numFrames), 0.0f);

    double phaseA = 0.0;
    double phaseB = 0.0;
    uint32_t rng = 0x12345678u + static_cast<uint32_t>(padIdx * 977u);
    float lp = 0.0f;

    for (int i = 0; i < numFrames; ++i) {
        const float t = static_cast<float>(i) / 44100.0f;
        const float attack = std::min(1.0f, t * 900.0f);
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        const float noise = static_cast<float>(static_cast<int32_t>(rng)) / 2147483648.0f;

        float val = 0.0f;
        if (category.find("Kick") != std::string::npos || type == 0 || type == 4) {
            s->name = "Kick [808]";
            const float freq = 48.0f + 130.0f * std::exp(-t * 42.0f);
            phaseA += freq / 44100.0;
            val = std::sin(static_cast<float>(phaseA) * kTwoPi) * std::exp(-t * 7.5f);
        } else if (category.find("Clap") != std::string::npos || type == 1) {
            s->name = "Clap [808]";
            lp += (noise - lp) * 0.25f;
            const float burst = (t < 0.010f || (t > 0.012f && t < 0.022f)) ? 0.9f : std::exp(-t * 14.0f);
            val = (noise - lp) * burst * 0.7f;
        } else if (category.find("HatClosed") != std::string::npos || type == 2 || type == 6) {
            s->name = "HH [808]";
            lp += (noise - lp) * 0.65f;
            val = (noise - lp) * std::exp(-t * 36.0f) * 0.65f;
        } else if (category.find("HatOpen") != std::string::npos || type == 3) {
            s->name = "OH [808]";
            lp += (noise - lp) * 0.65f;
            val = (noise - lp) * std::exp(-t * 8.5f) * 0.60f;
        } else if (category.find("Snare") != std::string::npos || type == 5) {
            s->name = "Snare [808]";
            const float freq = 175.0f + 80.0f * std::exp(-t * 50.0f);
            phaseA += freq / 44100.0;
            lp += (noise - lp) * 0.35f;
            val = (std::sin(static_cast<float>(phaseA) * kTwoPi) * std::exp(-t * 16.0f) * 0.65f +
                   (noise - lp) * std::exp(-t * 11.0f) * 0.45f);
        } else {
            s->name = "Perc [808]";
            const float f1 = 290.0f + 45.0f * std::exp(-t * 35.0f);
            phaseA += f1 / 44100.0;
            phaseB += (f1 * 1.48f) / 44100.0;
            val = (std::sin(static_cast<float>(phaseA) * kTwoPi) * 0.7f +
                   std::sin(static_cast<float>(phaseB) * kTwoPi) * 0.3f) *
                  std::exp(-t * 14.0f);
        }
        val *= attack;
        s->left[static_cast<size_t>(i)] = val;
        s->right[static_cast<size_t>(i)] = val;
    }
    return s;
}

float paramNum(const json& params, const char* key, float fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    if (it == params.end() || !it->is_number()) return fallback;
    return it->get<float>();
}

bool paramBool(const json& params, const char* key, bool fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    if (it == params.end()) return fallback;
    if (it->is_boolean()) return it->get<bool>();
    if (it->is_number()) return it->get<float>() > 0.5f;
    return fallback;
}

std::string paramStr(const json& params, const char* key, const char* fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    if (it == params.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}

} // namespace

// ============================================================================
// DrumSampleBank
// ============================================================================

DrumSampleBank& DrumSampleBank::instance() {
    static DrumSampleBank bank;
    return bank;
}

DrumSampleBank::DrumSampleBank() { initialize(); }

bool DrumSampleBank::decodeWavBytes(const uint8_t* data, size_t size, DrumSampleData& outSample) {
    if (!data || size < 44) return false;
    if (std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0) {
        return false;
    }

    uint16_t audioFormat = 0;
    uint16_t numChannels = 0;
    uint32_t sampleRate = 44100;
    uint16_t bitsPerSample = 0;
    const uint8_t* pcmData = nullptr;
    uint32_t pcmBytes = 0;

    size_t offset = 12;
    while (offset + 8 <= size) {
        const char* chunkId = reinterpret_cast<const char*>(data + offset);
        const uint32_t chunkSize = readU32LE(data + offset + 4);
        const size_t payloadOffset = offset + 8;
        if (payloadOffset > size) break;
        const size_t safeChunkSize = std::min<size_t>(chunkSize, size - payloadOffset);

        if (std::memcmp(chunkId, "fmt ", 4) == 0 && safeChunkSize >= 16) {
            audioFormat = readU16LE(data + payloadOffset + 0);
            numChannels = readU16LE(data + payloadOffset + 2);
            sampleRate = readU32LE(data + payloadOffset + 4);
            bitsPerSample = readU16LE(data + payloadOffset + 14);
            if (audioFormat == 0xFFFEu && safeChunkSize >= 40) {
                audioFormat = readU16LE(data + payloadOffset + 24);
            }
        } else if (std::memcmp(chunkId, "data", 4) == 0) {
            pcmData = data + payloadOffset;
            pcmBytes = static_cast<uint32_t>(safeChunkSize);
            break;
        }

        const size_t padded = static_cast<size_t>(chunkSize) + (chunkSize & 1u);
        if (payloadOffset + padded < offset) break;
        offset = payloadOffset + padded;
    }

    if (!pcmData || pcmBytes == 0 || numChannels == 0 || bitsPerSample == 0) return false;
    if (audioFormat != 1 && audioFormat != 3) return false;

    const size_t bytesPerSample = bitsPerSample / 8;
    const size_t frameStride = bytesPerSample * numChannels;
    if (frameStride == 0) return false;

    const size_t numFrames = pcmBytes / frameStride;
    if (numFrames == 0) return false;

    outSample.sample_rate = static_cast<int>(std::clamp<uint32_t>(sampleRate, 8000u, 192000u));
    outSample.num_channels = std::min<int>(2, numChannels);
    outSample.left.resize(numFrames);
    outSample.right.resize(numFrames);

    auto readSampleAt = [&](const uint8_t* ptr) -> float {
        if (audioFormat == 3) {
            if (bitsPerSample == 32) {
                const float v = readF32LE(ptr);
                return std::isfinite(v) ? std::clamp(v, -2.0f, 2.0f) : 0.0f;
            }
            if (bitsPerSample == 64) {
                const double v = readF64LE(ptr);
                return std::isfinite(v) ? static_cast<float>(std::clamp(v, -2.0, 2.0)) : 0.0f;
            }
        } else if (audioFormat == 1) {
            if (bitsPerSample == 16) {
                const int16_t s = static_cast<int16_t>(readU16LE(ptr));
                return static_cast<float>(s) / 32768.0f;
            }
            if (bitsPerSample == 24) {
                int32_t s = static_cast<int32_t>(ptr[0]) |
                            (static_cast<int32_t>(ptr[1]) << 8) |
                            (static_cast<int32_t>(ptr[2]) << 16);
                if (s & 0x800000) s |= ~0xFFFFFF;
                return static_cast<float>(s) / 8388608.0f;
            }
            if (bitsPerSample == 32) {
                const int32_t s = static_cast<int32_t>(readU32LE(ptr));
                return static_cast<float>(static_cast<double>(s) / 2147483648.0);
            }
            if (bitsPerSample == 8) {
                return (static_cast<float>(ptr[0]) - 128.0f) / 128.0f;
            }
        }
        return 0.0f;
    };

    for (size_t i = 0; i < numFrames; ++i) {
        const uint8_t* framePtr = pcmData + i * frameStride;
        const float l = readSampleAt(framePtr);
        const float r = (numChannels >= 2) ? readSampleAt(framePtr + bytesPerSample) : l;
        outSample.left[i] = l;
        outSample.right[i] = r;
    }

    // Apply a tiny 64-sample cosine de-click tail fade so truncated one-shots never pop at the end.
    const size_t fadeLen = std::min<size_t>(64u, numFrames / 4u);
    for (size_t i = 0; i < fadeLen; ++i) {
        const float gain = static_cast<float>(i) / static_cast<float>(fadeLen);
        const size_t idx = numFrames - 1 - i;
        outSample.left[idx] *= gain;
        outSample.right[idx] *= gain;
    }

    return true;
}

void DrumSampleBank::initialize() {
    // Default 16 pad categories from Syntetika-Studio's `drums/drums.json` & `DrumPlayer::SetUpNewDrumPlayer()`
    defaultPadCategories_ = {
        "808kit/Kick",      "808kit/Clap",      "808kit/HatClosed", "808kit/HatOpen",
        "808kit/Kick",      "808kit/Snare",     "808kit/HatClosed", "808kit/Perc",
        "808kit/Kick",      "808kit/Clap",      "808kit/HatClosed", "808kit/HatOpen",
        "808kit/Kick",      "808kit/Snare",     "808kit/HatClosed", "808kit/Perc",
    };

    drumsRootDir_ = locateDrumsDirectory();
    std::error_code ec;

    if (!drumsRootDir_.empty()) {
        // 1. Parse drums/drums.json if present (matches DrumPlayer::SetUpNewDrumPlayer)
        const fs::path jsonPath = fs::path(drumsRootDir_) / "drums.json";
        if (fs::exists(jsonPath, ec)) {
            std::ifstream in(jsonPath, std::ios::binary);
            if (in) {
                const json root = json::parse(in, nullptr, false);
                if (root.is_object() && root.contains("directories") &&
                    root["directories"].is_array()) {
                    const auto& dirs = root["directories"];
                    for (size_t i = 0; i < dirs.size() && i < kNumDrumPlayerHits; ++i) {
                        if (dirs[i].is_string()) {
                            defaultPadCategories_[i] = dirs[i].get<std::string>();
                        }
                    }
                }
            }
        }

        // 2. Discover all subdirectories containing WAV files (matches DrumPlayer::SetUpHitDirectories)
        const fs::path rootPath(drumsRootDir_);
        std::vector<fs::path> subDirs;
        for (const auto& entry : fs::recursive_directory_iterator(rootPath, ec)) {
            if (entry.is_directory(ec)) {
                subDirs.push_back(entry.path());
            }
        }
        std::sort(subDirs.begin(), subDirs.end());

        for (const fs::path& dir : subDirs) {
            std::vector<fs::path> wavFiles;
            for (const auto& fileEntry : fs::directory_iterator(dir, ec)) {
                if (!fileEntry.is_regular_file(ec)) continue;
                const std::string ext = fileEntry.path().extension().string();
                if (ext == ".wav" || ext == ".WAV") {
                    wavFiles.push_back(fileEntry.path());
                }
            }
            if (wavFiles.empty()) continue;
            std::sort(wavFiles.begin(), wavFiles.end());

            const std::string relCategory = fs::relative(dir, rootPath, ec).generic_string();
            CategoryBank catBank;
            catBank.name = relCategory;

            for (const fs::path& wavPath : wavFiles) {
                std::ifstream file(wavPath, std::ios::binary | std::ios::ate);
                if (!file) continue;
                const std::streamsize fileSize = file.tellg();
                if (fileSize <= 44) continue;
                file.seekg(0, std::ios::beg);
                std::vector<uint8_t> buffer(static_cast<size_t>(fileSize));
                if (!file.read(reinterpret_cast<char*>(buffer.data()), fileSize)) continue;

                auto decoded = std::make_shared<DrumSampleData>();
                if (decodeWavBytes(buffer.data(), buffer.size(), *decoded)) {
                    decoded->name = wavPath.stem().string();
                    decoded->path = wavPath.generic_string();
                    decoded->category = relCategory;
                    catBank.samples.push_back(std::move(decoded));
                }
            }

            if (!catBank.samples.empty()) {
                categories_.push_back(relCategory);
                banks_.push_back(std::move(catBank));
            }
        }
    }

    if (categories_.empty()) {
        categories_ = {"808kit/Kick",     "808kit/Clap",  "808kit/HatClosed", "808kit/HatOpen",
                       "808kit/Snare",    "808kit/Perc",  "808kit/FX"};
    }

    for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
        fallbackSamples_[i] = buildFallbackSample(i, defaultPadCategories_[i]);
    }
}

std::vector<std::string> DrumSampleBank::categories() const { return categories_; }

std::array<std::string, kNumDrumPlayerHits> DrumSampleBank::defaultPadCategories() const {
    return defaultPadCategories_;
}

int DrumSampleBank::sampleCountInCategory(const std::string& category) const {
    for (const CategoryBank& b : banks_) {
        if (b.name == category) return static_cast<int>(b.samples.size());
    }
    return 1;
}

std::shared_ptr<const DrumSampleData> DrumSampleBank::sampleInCategory(
    const std::string& category, int index) const {
    for (const CategoryBank& b : banks_) {
        if (b.name == category && !b.samples.empty()) {
            const int count = static_cast<int>(b.samples.size());
            const int wrapped = ((index % count) + count) % count;
            return b.samples[static_cast<size_t>(wrapped)];
        }
    }
    for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
        if (defaultPadCategories_[i] == category) return fallbackSamples_[i];
    }
    return fallbackSamples_[0];
}

std::shared_ptr<const DrumSampleData> DrumSampleBank::loadCustomSample(
    const std::string& filePath) {
    if (filePath.empty()) return nullptr;
    static std::mutex sCustomMutex;
    static std::vector<std::pair<std::string, std::shared_ptr<const DrumSampleData>>> sCache;

    std::lock_guard<std::mutex> lock(sCustomMutex);
    for (const auto& entry : sCache) {
        if (entry.first == filePath) return entry.second;
    }

    std::error_code ec;
    const fs::path p(filePath);
    if (!fs::exists(p, ec)) return nullptr;
    std::ifstream file(p, std::ios::binary | std::ios::ate);
    if (!file) return nullptr;
    const std::streamsize sz = file.tellg();
    if (sz <= 44) return nullptr;
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), sz)) return nullptr;

    auto decoded = std::make_shared<DrumSampleData>();
    if (!decodeWavBytes(bytes.data(), bytes.size(), *decoded)) return nullptr;
    decoded->name = p.stem().string();
    decoded->path = p.generic_string();
    decoded->category = "custom";
    sCache.emplace_back(filePath, decoded);
    return decoded;
}

// ============================================================================
// DrumPlayerEngine (Ported from Syntetika-Studio Source/DrumPlayer.cpp)
// ============================================================================

DrumPlayerConfig::DrumPlayerConfig() {
    static constexpr const char* kDefaultCats[kNumDrumPlayerHits] = {
        "808kit/Kick",      "808kit/Clap",      "808kit/HatClosed", "808kit/HatOpen",
        "808kit/Kick",      "808kit/Snare",     "808kit/HatClosed", "808kit/Perc",
        "808kit/Kick",      "808kit/Clap",      "808kit/HatClosed", "808kit/HatOpen",
        "808kit/Kick",      "808kit/Snare",     "808kit/HatClosed", "808kit/Perc",
    };
    for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
        pads[i].category = kDefaultCats[i];
        pads[i].sample_index = static_cast<int>((i / 4) + (i % 3));
        pads[i].link_id = (i == 2 || i == 3) ? 0 : ((i == 10 || i == 11) ? 1 : -1);
    }
}

DrumPlayerEngine::DrumPlayerEngine() {
    const auto defCats = DrumSampleBank::instance().defaultPadCategories();
    for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
        config_.pads[i].category = defCats[i];
        config_.pads[i].sample_index = static_cast<int>((i / 4) + (i % 3));
        config_.pads[i].link_id = (i == 2 || i == 3) ? 0 : ((i == 10 || i == 11) ? 1 : -1);
        hits_[i].cfg = config_.pads[i];
    }
    syncPadSamples();
}

float DrumPlayerEngine::nextRandom01() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return static_cast<float>(rng_ & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

int DrumPlayerEngine::padForMidiNote(uint8_t note) {
    // Supports both Syntetika-Studio StepSequencer row pitches (0..15, pitch % 24)
    // and standard GM Drum notes (36..51)
    if (note < 16) return static_cast<int>(note);
    if (note >= 36 && note < 36 + static_cast<int>(kNumDrumPlayerHits)) {
        return static_cast<int>(note - 36);
    }
    const int mod24 = static_cast<int>(note) % 24;
    if (mod24 >= 0 && mod24 < static_cast<int>(kNumDrumPlayerHits)) {
        return mod24;
    }
    return static_cast<int>(note % kNumDrumPlayerHits);
}

float DrumPlayerEngine::getInterpolatedSample(double offset, const std::vector<float>& buffer) {
    const int bufferSize = static_cast<int>(buffer.size());
    if (bufferSize <= 0) return 0.0f;
    const int pos = static_cast<int>(offset);
    if (pos < 0 || pos >= bufferSize) return 0.0f;
    const int posNext = (pos + 1 < bufferSize) ? (pos + 1) : pos;
    const float a = static_cast<float>(offset - static_cast<double>(pos));
    return (1.0f - a) * buffer[static_cast<size_t>(pos)] +
           a * buffer[static_cast<size_t>(posNext)];
}

void DrumPlayerEngine::DrumHitRuntime::startPlayhead(double timeMs, float startOffsetPercent,
                                                     float vel, float speedRandomization,
                                                     uint32_t& rng) {
    if (!sample || sample->empty()) return;
    current_playhead_index = (current_playhead_index + 1) % static_cast<int>(playheads.size());
    for (size_t i = 0; i < playheads.size(); ++i) {
        if (static_cast<int>(i) == current_playhead_index) {
            playheads[i].start_time_ms = timeMs;
            playheads[i].cutoff_time_ms = -1.0;
            playheads[i].offset =
                std::clamp(static_cast<double>(startOffsetPercent), 0.0, 0.98) *
                static_cast<double>(sample->lengthInSamples());
            playheads[i].envelope_time_ms = 0.0;
            // Matches Syntetika-Studio DrumPlayer.cpp line 351: ofLerp(.2f, 1, velocity)
            playheads[i].envelope_scale = 0.2 + 0.8 * std::clamp(static_cast<double>(vel), 0.0, 1.0);
            if (speedRandomization > 1e-4f) {
                rng ^= rng << 13;
                rng ^= rng >> 17;
                rng ^= rng << 5;
                const float r01 =
                    static_cast<float>(rng & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
                playheads[i].speed_tweak =
                    1.0f + (r01 * 2.0f - 1.0f) * std::clamp(speedRandomization, 0.0f, 0.5f);
            } else {
                playheads[i].speed_tweak = 1.0f;
            }
        } else if (playheads[i].start_time_ms >= 0.0 && playheads[i].cutoff_time_ms < 0.0) {
            // Smoothly fade out the previous playhead on retrigger (zero click!)
            playheads[i].cutoff_time_ms = timeMs;
        }
    }
}

void DrumPlayerEngine::DrumHitRuntime::stopLinked(double timeMs) {
    for (Playhead& ph : playheads) {
        if (ph.start_time_ms >= 0.0 && ph.cutoff_time_ms < 0.0) {
            ph.cutoff_time_ms = timeMs;
        }
    }
}

float DrumPlayerEngine::DrumHitRuntime::playProgress(double timeMs) const {
    if (!sample || sample->empty()) return 1.0f;
    int playheadIdx = -1;
    double latestStart = -1.0;
    for (int i = 0; i < static_cast<int>(playheads.size()); ++i) {
        if (playheads[static_cast<size_t>(i)].start_time_ms >= 0.0 &&
            playheads[static_cast<size_t>(i)].start_time_ms <= timeMs &&
            playheads[static_cast<size_t>(i)].start_time_ms > latestStart) {
            latestStart = playheads[static_cast<size_t>(i)].start_time_ms;
            playheadIdx = i;
        }
    }
    if (playheadIdx >= 0) {
        const double prog = playheads[static_cast<size_t>(playheadIdx)].offset /
                            static_cast<double>(sample->lengthInSamples());
        return static_cast<float>(std::clamp(prog, 0.0, 1.0));
    }
    return 1.0f;
}

float DrumPlayerEngine::DrumHitRuntime::evaluateEnvelope(double envTimeMs,
                                                         float envLengthMs) const {
    const double totalMs = std::max(10.0, static_cast<double>(envLengthMs));
    const double attackMs = std::max(0.5, static_cast<double>(cfg.attack_ms));
    if (envTimeMs < 0.0) return 0.0f;
    if (envTimeMs < attackMs) {
        return static_cast<float>(envTimeMs / attackMs);
    }
    const double decaySpan = std::max(5.0, totalMs - attackMs);
    const double remain = 1.0 - (envTimeMs - attackMs) / decaySpan;
    return static_cast<float>(std::clamp(remain, 0.0, 1.0));
}

void DrumPlayerEngine::syncPadSamples() {
    auto& bank = DrumSampleBank::instance();
    const auto defCats = bank.defaultPadCategories();
    for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
        DrumHitRuntime& h = hits_[i];
        if (h.cfg.category.empty()) {
            h.cfg.category = defCats[i];
        }
        if (!h.cfg.custom_path.empty()) {
            auto custom = bank.loadCustomSample(h.cfg.custom_path);
            if (custom) {
                h.sample = std::move(custom);
                continue;
            }
        }
        h.sample = bank.sampleInCategory(h.cfg.category, h.cfg.sample_index);
    }
}

void DrumPlayerEngine::shuffleKit(uint32_t seed) {
    auto& bank = DrumSampleBank::instance();
    const auto defCats = bank.defaultPadCategories();
    uint32_t s = (seed == 0u) ? 0x6D2B79F5u : (seed * 0x9E3779B9u);
    auto nextR = [&]() -> float {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return static_cast<float>(s & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    };

    for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
        DrumHitRuntime& h = hits_[i];
        if (h.cfg.category.empty()) h.cfg.category = defCats[i];
        const int count = std::max(1, bank.sampleCountInCategory(h.cfg.category));
        if (seed == 0u) {
            h.cfg.sample_index = static_cast<int>((i / 4) + (i % 3)) % count;
            h.cfg.vol = 1.0f;
            h.cfg.speed = 1.0f;
            h.cfg.pan = 0.0f;
        } else {
            // Matches Syntetika-Studio DrumPlayer::ShuffleKit() (lines 1049-1058)
            h.cfg.sample_index = static_cast<int>(s % static_cast<uint32_t>(count));
            h.cfg.vol = 0.92f + nextR() * 0.16f;
            h.cfg.speed = 0.94f + nextR() * 0.12f;
            // Keep Kick (0, 4, 8, 12) centered for solid low-end; pan hats/perc across stereo field
            h.cfg.pan = (i % 4 == 0) ? 0.0f : ((nextR() * 2.0f - 1.0f) * 0.35f);
        }
        config_.pads[i] = h.cfg;
    }
    syncPadSamples();
}

void DrumPlayerEngine::configure(const DrumPlayerConfig& cfg) {
    const bool seedChanged = (cfg.kit_seed != applied_kit_seed_);
    config_ = cfg;
    // Only rescan the sample bank when pad sample routing actually changed. Parameter
    // sliders (volume/pitch/pan/decay/...) call configure() every UI tick; doing 16 pad
    // lookups (+ custom WAV file I/O) on the audio thread each time caused audible spikes.
    bool padsChanged = false;
    if (config_.has_custom_pads) {
        for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
            DrumHitRuntime& hit = hits_[i];
            const DrumHitConfig& next = config_.pads[i];
            if (hit.cfg.category != next.category ||
                hit.cfg.sample_index != next.sample_index ||
                hit.cfg.custom_path != next.custom_path) {
                padsChanged = true;
            }
            hit.cfg = next;
        }
    } else {
        bool needDefaults = false;
        for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
            if (hits_[i].cfg.category.empty()) {
                needDefaults = true;
                break;
            }
        }
        if (needDefaults) {
            const auto defCats = DrumSampleBank::instance().defaultPadCategories();
            for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
                if (hits_[i].cfg.category.empty()) {
                    hits_[i].cfg.category = defCats[i];
                    hits_[i].cfg.link_id =
                        (i == 2 || i == 3) ? 0 : ((i == 10 || i == 11) ? 1 : -1);
                    padsChanged = true;
                }
            }
        }
    }

    if (seedChanged && !config_.has_custom_pads) {
        applied_kit_seed_ = config_.kit_seed;
        shuffleKit(static_cast<uint32_t>(std::max(0, config_.kit_seed)));
    } else {
        applied_kit_seed_ = config_.kit_seed;
        if (padsChanged) syncPadSamples();
    }
}

void DrumPlayerEngine::setMacroValues(float speed, int widen, float startOffset, int kitSeed,
                                      float volume) {
    config_.speed = std::clamp(speed, 0.2f, 3.0f);
    config_.widen = std::clamp(widen, -150, 150);
    config_.start_offset = std::clamp(startOffset, 0.0f, 0.9f);
    config_.volume = std::clamp(volume, 0.0f, 2.0f);
    const int nextSeed = std::clamp(kitSeed, 0, 64);
    if (nextSeed != config_.kit_seed) {
        config_.kit_seed = nextSeed;
        if (!config_.has_custom_pads) {
            applied_kit_seed_ = nextSeed;
            shuffleKit(static_cast<uint32_t>(std::max(0, nextSeed)));
        }
    }
}

void DrumPlayerEngine::triggerEvent(const ScheduledMidiEvent& ev) {
    if (ev.type != ScheduledMidiEvent::Type::NoteOn || ev.data2 == 0) return;
    const int padIdx = padForMidiNote(ev.data1);
    playPad(padIdx, static_cast<int>(ev.data2));
}

void DrumPlayerEngine::playPad(int padIdx, int velocity, float panMod) {
    if (padIdx < 0 || padIdx >= static_cast<int>(kNumDrumPlayerHits) || velocity <= 0) return;

    if (config_.full_velocity) {
        velocity = 127;
    }

    DrumHitRuntime& targetHit = hits_[static_cast<size_t>(padIdx)];
    if (!targetHit.sample) {
        syncPadSamples();
    }

    // Choke linked drum hits or all other hits if single_voice is enabled
    // (Matches Syntetika-Studio DrumPlayer::PlayNote lines 500-509)
    const int playingLinkId = targetHit.cfg.link_id;
    if (playingLinkId != -1 || config_.single_voice) {
        for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
            if (static_cast<int>(i) == padIdx) continue;
            if (config_.single_voice || hits_[i].cfg.link_id == playingLinkId) {
                hits_[i].stopLinked(elapsed_time_ms_);
            }
        }
    }

    const float normVel = std::clamp(static_cast<float>(velocity) / 127.0f, 0.02f, 1.0f);
    targetHit.velocity = normVel;
    targetHit.pan_input = panMod;
    const float startOffsetPercent =
        std::clamp(config_.start_offset + targetHit.cfg.start_offset, 0.0f, 0.95f);
    targetHit.startPlayhead(elapsed_time_ms_, startOffsetPercent, normVel,
                            config_.speed_randomization, rng_);
}

void DrumPlayerEngine::allNotesOff() {
    for (DrumHitRuntime& h : hits_) {
        for (Playhead& ph : h.playheads) {
            ph.start_time_ms = -1.0;
            ph.cutoff_time_ms = -1.0;
        }
    }
    last_env_ = 0.0f;
}

float DrumPlayerEngine::renderStereoSample(float sampleRate, float& outLeft, float& outRight,
                                           float speedMod, float panMod, float startMod) {
    const float sr = std::max(8000.0f, sampleRate);
    const double invSampleRateMs = 1000.0 / static_cast<double>(sr);
    const float globalSpeed =
        std::clamp(config_.speed * (1.0f + speedMod * 0.5f), 0.15f, 4.0f);
    // Matches Syntetika-Studio DrumPlayer.cpp line 287: float volSq = mVolume * mVolume * .5f;
    const float volSq = config_.volume * config_.volume * 0.5f;

    float mixL = 0.0f;
    float mixR = 0.0f;
    float peakAbs = 0.0f;

    for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
        DrumHitRuntime& h = hits_[i];
        if (!h.sample || h.sample->empty()) continue;

        const DrumSampleData& sampleData = *h.sample;
        const int sampleLen = sampleData.lengthInSamples();
        const double sampleRateRatio =
            static_cast<double>(sampleData.sample_rate) / static_cast<double>(sr);
        const float hitSpeed = globalSpeed * h.cfg.speed;
        const float hitVolGain = h.velocity * volSq * h.cfg.vol * h.cfg.vol;
        const bool useEnv = config_.use_envelope || h.cfg.use_envelope;
        const float envLenMs =
            h.cfg.use_envelope ? h.cfg.envelope_length_ms : config_.envelope_length_ms;

        float hitL = 0.0f;
        float hitR = 0.0f;
        bool hitActive = false;

        for (Playhead& ph : h.playheads) {
            if (ph.start_time_ms < 0.0 || elapsed_time_ms_ < ph.start_time_ms ||
                ph.offset >= static_cast<double>(sampleLen)) {
                continue;
            }
            hitActive = true;

            float sL = getInterpolatedSample(ph.offset, sampleData.left) * hitVolGain;
            float sR = getInterpolatedSample(ph.offset, sampleData.right) * hitVolGain;

            if (useEnv) {
                const float envVal = h.evaluateEnvelope(ph.envelope_time_ms, envLenMs);
                sL *= envVal;
                sR *= envVal;
            }

            // Smooth cutoff fade-out on choked or retriggered playhead (12 ms linear fade)
            if (ph.cutoff_time_ms >= 0.0 && elapsed_time_ms_ > ph.cutoff_time_ms) {
                const double fadeElapsed = elapsed_time_ms_ - ph.cutoff_time_ms;
                const float fade =
                    static_cast<float>(std::clamp(1.0 - fadeElapsed / 12.0, 0.0, 1.0));
                sL *= fade;
                sR *= fade;
                if (fade <= 0.0f) {
                    ph.start_time_ms = -1.0;
                }
            }

            hitL += sL;
            hitR += sR;

            ph.offset +=
                static_cast<double>(hitSpeed * ph.speed_tweak) * sampleRateRatio;
            ph.envelope_time_ms += invSampleRateMs / std::max(0.1, ph.envelope_scale);
            if (ph.offset >= static_cast<double>(sampleLen)) {
                ph.start_time_ms = -1.0;
            }
        }

        const int totalWiden = std::clamp(config_.widen + h.cfg.widen, -150, 150);
        if (!hitActive && totalWiden == 0) continue;

        // Stereo panning (matches Syntetika-Studio DrumPlayer.cpp lines 435-445)
        const float effPan =
            std::clamp(config_.pan + h.cfg.pan + h.pan_input + panMod, -1.0f, 1.0f);
        float pannedL = hitL;
        float pannedR = hitR;
        if (!config_.mono_output && std::fabs(effPan) > 1e-4f) {
            const float lFromL = std::clamp(1.0f - std::max(0.0f, effPan), 0.0f, 1.0f);
            const float lFromR = std::clamp(-std::min(0.0f, effPan), 0.0f, 1.0f);
            const float rFromR = std::clamp(1.0f + std::min(0.0f, effPan), 0.0f, 1.0f);
            const float rFromL = std::clamp(std::max(0.0f, effPan), 0.0f, 1.0f);
            pannedL = hitL * lFromL + hitR * lFromR;
            pannedR = hitR * rFromR + hitL * rFromL;
        }

        // Haas Stereo Widener (matches Syntetika-Studio DrumPlayer.cpp lines 452-461)
        if (!config_.mono_output && totalWiden != 0) {
            constexpr int kBufMask = 511;
            h.widener_left[static_cast<size_t>(h.widener_write_pos)] = pannedL;
            h.widener_right[static_cast<size_t>(h.widener_write_pos)] = pannedR;
            const int delaySamples = std::abs(totalWiden);
            const int readPos = (h.widener_write_pos - delaySamples + 512) & kBufMask;
            if (totalWiden < 0) {
                pannedR = h.widener_right[static_cast<size_t>(readPos)];
            } else {
                pannedL = h.widener_left[static_cast<size_t>(readPos)];
            }
            h.widener_write_pos = (h.widener_write_pos + 1) & kBufMask;
        }

        mixL += pannedL;
        mixR += pannedR;
        peakAbs = std::max(peakAbs, std::max(std::fabs(pannedL), std::fabs(pannedR)));
    }

    elapsed_time_ms_ += invSampleRateMs;
    // Smooth envelope follower for beat-reactive visual modulation
    if (peakAbs > last_env_) {
        last_env_ = std::min(1.0f, peakAbs * 1.35f);
    } else {
        last_env_ *= std::exp(-static_cast<float>(invSampleRateMs) * 0.018f);
    }

    if (config_.mono_output) {
        const float mono = (mixL + mixR) * 0.5f;
        outLeft = std::clamp(mono, -1.5f, 1.5f);
        outRight = outLeft;
        return outLeft;
    }

    outLeft = std::clamp(mixL, -1.5f, 1.5f);
    outRight = std::clamp(mixR, -1.5f, 1.5f);
    return (outLeft + outRight) * 0.5f;
}

float DrumPlayerEngine::renderSample(float sampleRate, float speedMod, float panMod,
                                     float startMod) {
    float l = 0.0f;
    float r = 0.0f;
    return renderStereoSample(sampleRate, l, r, speedMod, panMod, startMod);
}

float DrumPlayerEngine::padPlayProgress(size_t padIdx) const {
    if (padIdx >= kNumDrumPlayerHits) return 1.0f;
    return hits_[padIdx].playProgress(elapsed_time_ms_);
}

std::string DrumPlayerEngine::padSampleName(size_t padIdx) const {
    if (padIdx >= kNumDrumPlayerHits || !hits_[padIdx].sample) return {};
    return hits_[padIdx].sample->name;
}

std::string DrumPlayerEngine::padCategory(size_t padIdx) const {
    if (padIdx >= kNumDrumPlayerHits) return {};
    return hits_[padIdx].cfg.category;
}

DrumPlayerConfig drumPlayerConfigFromJson(const json& params, const json& nodeData) {
    DrumPlayerConfig cfg;
    cfg.volume = std::clamp(paramNum(params, "vol", 1.0f), 0.0f, 2.0f);
    cfg.speed = std::clamp(paramNum(params, "speed", 1.0f), 0.2f, 3.0f);
    cfg.speed_randomization = std::clamp(paramNum(params, "speed_rnd", 0.0f), 0.0f, 0.2f);
    cfg.pan = std::clamp(paramNum(params, "pan", 0.0f), -1.0f, 1.0f);
    cfg.widen = std::clamp(static_cast<int>(std::lround(paramNum(params, "widen", 0.0f))),
                           -150, 150);
    cfg.start_offset = std::clamp(paramNum(params, "start", 0.0f), 0.0f, 0.9f);
    cfg.use_envelope = paramBool(params, "use_envelope", false);
    cfg.envelope_length_ms = std::clamp(paramNum(params, "env_ms", 200.0f), 10.0f, 2000.0f);
    cfg.mono_output = paramBool(params, "mono", false);
    cfg.single_voice = paramBool(params, "single_voice", false);
    cfg.full_velocity = paramBool(params, "full_vel", false);
    cfg.kit_seed = std::clamp(static_cast<int>(std::lround(paramNum(params, "kit_seed", 0.0f))),
                              0, 64);

    const auto defCats = DrumSampleBank::instance().defaultPadCategories();
    for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
        cfg.pads[i].category = defCats[i];
        cfg.pads[i].sample_index = static_cast<int>((i / 4) + (i % 3));
        cfg.pads[i].link_id = (i == 2 || i == 3) ? 0 : ((i == 10 || i == 11) ? 1 : -1);
    }

    if (nodeData.is_object() && nodeData.contains("pads") && nodeData["pads"].is_array()) {
        const auto& padsArr = nodeData["pads"];
        cfg.has_custom_pads = true;
        for (size_t i = 0; i < padsArr.size() && i < kNumDrumPlayerHits; ++i) {
            const json& p = padsArr[i];
            if (!p.is_object()) continue;
            DrumHitConfig& hc = cfg.pads[i];
            hc.category = paramStr(p, "category", defCats[i].c_str());
            hc.sample_index = static_cast<int>(std::lround(paramNum(p, "sample_index",
                                                                    static_cast<float>(hc.sample_index))));
            hc.custom_path = paramStr(p, "custom_path", "");
            hc.link_id = static_cast<int>(std::lround(
                paramNum(p, "link_id", static_cast<float>(hc.link_id))));
            hc.vol = std::clamp(paramNum(p, "vol", 1.0f), 0.0f, 2.0f);
            hc.speed = std::clamp(paramNum(p, "speed", 1.0f), 0.2f, 3.0f);
            hc.pan = std::clamp(paramNum(p, "pan", 0.0f), -1.0f, 1.0f);
            hc.widen = std::clamp(static_cast<int>(std::lround(paramNum(p, "widen", 0.0f))),
                                  -150, 150);
            hc.start_offset = std::clamp(paramNum(p, "start", 0.0f), 0.0f, 0.95f);
            hc.use_envelope = paramBool(p, "use_envelope", false);
            hc.envelope_length_ms =
                std::clamp(paramNum(p, "env_ms", 200.0f), 10.0f, 2000.0f);
        }
    }

    return cfg;
}

json drumPlayerPadsToJson(const std::array<DrumHitConfig, kNumDrumPlayerHits>& pads) {
    json arr = json::array();
    for (size_t i = 0; i < kNumDrumPlayerHits; ++i) {
        const DrumHitConfig& hc = pads[i];
        arr.push_back(json{
            {"category", hc.category},
            {"sample_index", hc.sample_index},
            {"custom_path", hc.custom_path},
            {"link_id", hc.link_id},
            {"vol", hc.vol},
            {"speed", hc.speed},
            {"pan", hc.pan},
            {"widen", hc.widen},
            {"start", hc.start_offset},
            {"use_envelope", hc.use_envelope},
            {"env_ms", hc.envelope_length_ms},
        });
    }
    return arr;
}

} // namespace rona::core
