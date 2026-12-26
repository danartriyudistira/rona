#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "rona/domain/transport_clock.h"
#include "media/audio_fft.h"
#include "media/audio_stretch.h"

using namespace rona::core;
using namespace rona::media;

namespace {

constexpr int kRate = 48000;
constexpr int kChannels = 2;

/// In-memory stand-in for the decoded clip cache.
class MemoryPcm : public PcmReader {
public:
    MemoryPcm(int frames, double hz, double amplitude = 0.5)
        : frames_(frames), data_(static_cast<size_t>(frames) * kChannels, 0.0f) {
        for (int i = 0; i < frames; ++i) {
            const auto v = static_cast<float>(
                amplitude * std::sin(2.0 * 3.14159265358979323846 * hz * i / kRate));
            data_[static_cast<size_t>(i) * kChannels + 0] = v;
            data_[static_cast<size_t>(i) * kChannels + 1] = v;
        }
    }

    int sampleRate() const override { return kRate; }
    int channels() const override { return kChannels; }
    int64_t frames() const override { return frames_; }

    void read(int channel, int64_t startFrame, int count, float* out) const override {
        std::fill(out, out + count, 0.0f);
        const int ch = std::clamp(channel, 0, kChannels - 1);
        for (int64_t i = 0; i < count; ++i) {
            const int64_t frame = startFrame + i;
            if (frame < 0 || frame >= frames_) continue;
            out[i] = data_[static_cast<size_t>(frame) * kChannels + ch];
        }
    }

private:
    int64_t frames_ = 0;
    std::vector<float> data_;
};

struct Rendered {
    std::vector<float> left;
    std::vector<float> right;
};

/// Pulls `seconds` of audio from the voice at a fixed rate, like the mixer does.
Rendered render(StretchVoice& voice, double rate, double seconds, double pitch = 1.0) {
    voice.setRate(rate);
    voice.setPitch(pitch);
    voice.seek(0.0);
    const int total = static_cast<int>(seconds * kRate);
    Rendered out;
    out.left.resize(static_cast<size_t>(total));
    out.right.resize(static_cast<size_t>(total));
    int written = 0;
    while (written < total) {
        const int block = std::min(512, total - written);
        const int got = voice.render(out.left.data() + written, out.right.data() + written,
                                     block);
        written += block;
        if (got <= 0 && voice.outputPosition() <= 0.0) break;
    }
    return out;
}

double rms(const std::vector<float>& samples) {
    if (samples.empty()) return 0.0;
    double sum = 0.0;
    for (float v : samples) sum += static_cast<double>(v) * v;
    return std::sqrt(sum / static_cast<double>(samples.size()));
}

/// Dominant frequency from a Goertzel sweep over a window in the middle of the signal.
/// A pure test tone makes this unambiguous, unlike autocorrelation, which can lock onto
/// grain-rate subharmonics.
double pitchOf(const std::vector<float>& samples) {
    const size_t window = 8192;
    if (samples.size() < window * 2) return 0.0;
    const size_t start = samples.size() / 2;

    double bestPower = 0.0;
    double bestFrequency = 0.0;
    for (double frequency = 60.0; frequency <= 1400.0; frequency += 1.0) {
        const double w = 2.0 * 3.14159265358979323846 * frequency / kRate;
        const double coeff = 2.0 * std::cos(w);
        double s1 = 0.0, s2 = 0.0;
        for (size_t i = 0; i < window; ++i) {
            const double s0 = samples[start + i] + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        const double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
        if (power > bestPower) {
            bestPower = power;
            bestFrequency = frequency;
        }
    }
    return bestFrequency;
}

} // namespace

// --- shared playhead ------------------------------------------------------

TEST_CASE("transport clock loops inside the trim range") {
    TransportClock clock;
    clock.setRange(1.0, 3.0);
    clock.seek(2.5);
    clock.rate = 1.0;

    REQUIRE_FALSE(clock.advance(0.25));
    REQUIRE(clock.position == Catch::Approx(2.75));

    // Crossing the out point folds back by exactly the overshoot.
    REQUIRE(clock.advance(0.5));
    REQUIRE(clock.position == Catch::Approx(1.25).margin(1e-9));
    REQUIRE_FALSE(clock.ended);
}

TEST_CASE("transport clock bounces at both ends") {
    TransportClock clock;
    clock.setRange(0.0, 1.0);
    clock.mode = ClockMode::Bounce;
    clock.seek(0.9);

    REQUIRE(clock.advance(0.2));
    REQUIRE(clock.position == Catch::Approx(0.9).margin(1e-9));
    REQUIRE(clock.direction == -1);
    REQUIRE(clock.velocity() == Catch::Approx(-1.0));

    REQUIRE(clock.advance(1.0));
    REQUIRE(clock.position == Catch::Approx(0.1).margin(1e-9));
    REQUIRE(clock.direction == 1);
}

TEST_CASE("transport clock stops once at the end") {
    TransportClock clock;
    clock.setRange(0.0, 1.0);
    clock.mode = ClockMode::OnceHold;
    clock.seek(0.5);

    REQUIRE(clock.advance(2.0));
    REQUIRE(clock.position == Catch::Approx(1.0));
    REQUIRE(clock.ended);
    REQUIRE_FALSE(clock.advance(1.0));
    REQUIRE(clock.velocity() == Catch::Approx(0.0));
}

TEST_CASE("transport clock runs backwards through the range") {
    TransportClock clock;
    clock.setRange(0.0, 2.0);
    clock.seek(1.0);
    clock.rate = 1.0;
    clock.direction = -1;

    REQUIRE_FALSE(clock.advance(0.25));
    REQUIRE(clock.position == Catch::Approx(0.75));
}

// --- pitch-preserving time stretch ---------------------------------------

TEST_CASE("stretcher keeps pitch while changing rate") {
    auto pcm = std::make_shared<MemoryPcm>(kRate * 2, 440.0);
    StretchVoice voice(pcm);

    const struct {
        double rate;
        double seconds;
    } cases[] = {{1.0, 2.0}, {0.5, 4.0}, {1.5, 4.0 / 3.0}, {2.0, 1.0}};

    for (const auto& item : cases) {
        const Rendered out = render(voice, item.rate, item.seconds);
        INFO("rate " << item.rate);
        REQUIRE(rms(out.left) > 0.10);
        REQUIRE(pitchOf(out.left) == Catch::Approx(440.0).margin(6.0));
        REQUIRE(static_cast<double>(out.left.size()) / kRate ==
                Catch::Approx(item.seconds).margin(0.15));
    }
}

TEST_CASE("stretcher shifts pitch independently of rate") {
    auto pcm = std::make_shared<MemoryPcm>(kRate * 2, 440.0);
    StretchVoice voice(pcm);

    const Rendered up = render(voice, 1.0, 2.0, 2.0);
    REQUIRE(pitchOf(up.left) == Catch::Approx(880.0).margin(12.0));
}

TEST_CASE("stretcher plays backwards") {
    auto pcm = std::make_shared<MemoryPcm>(kRate * 2, 440.0);
    StretchVoice voice(pcm);

    voice.setRate(-1.0);
    voice.setPitch(1.0);
    voice.seek(1.9);

    const int total = kRate; // one second of audio
    std::vector<float> left(total), right(total);
    voice.render(left.data(), right.data(), total);

    REQUIRE(rms(left) > 0.05);
    REQUIRE(pitchOf(left) == Catch::Approx(440.0).margin(20.0));
    REQUIRE(voice.outputPosition() < 1.9);
}

TEST_CASE("stretcher goes silent outside the media") {
    auto pcm = std::make_shared<MemoryPcm>(kRate, 440.0);
    StretchVoice voice(pcm);

    voice.setRate(1.0);
    voice.seek(2.0); // past the end of a one second clip

    std::vector<float> left(1024), right(1024);
    voice.render(left.data(), right.data(), 1024);
    REQUIRE(rms(left) < 0.02);
}

// --- 3-band PFFFT analyzer ------------------------------------------------

TEST_CASE("3-band FFT analyzer separates Low, Mid, and High tones") {
    auto makeTone = [](double hz, float amp = 0.7f) {
        std::vector<float> buf(4096, 0.0f);
        for (size_t i = 0; i < buf.size(); ++i) {
            buf[i] = amp * static_cast<float>(
                               std::sin(2.0 * 3.14159265358979323846 * hz * i / kRate));
        }
        return buf;
    };

    // Silence -> all 3 bands zero.
    {
        FftAnalyzer fft(kRate);
        std::vector<float> silence(2048, 0.0f);
        fft.pushMono(silence.data(), static_cast<int>(silence.size()));
        const auto b = fft.bands();
        REQUIRE(b[0] == 0.0f);
        REQUIRE(b[1] == 0.0f);
        REQUIRE(b[2] == 0.0f);
    }

    // 100 Hz bass tone -> Low band [0] dominates over Mid [1] and High [2].
    {
        FftAnalyzer fft(kRate);
        const auto bass = makeTone(100.0);
        fft.pushMono(bass.data(), static_cast<int>(bass.size()));
        const auto b = fft.bands();
        REQUIRE(b[0] > 0.35f);
        REQUIRE(b[0] > b[1] * 4.0f);
        REQUIRE(b[0] > b[2] * 4.0f);
    }

    // 1000 Hz mid tone -> Mid band [1] dominates over Low [0] and High [2].
    {
        FftAnalyzer fft(kRate);
        const auto mid = makeTone(1000.0);
        fft.pushMono(mid.data(), static_cast<int>(mid.size()));
        const auto b = fft.bands();
        REQUIRE(b[1] > 0.35f);
        REQUIRE(b[1] > b[0] * 4.0f);
        REQUIRE(b[1] > b[2] * 4.0f);
    }

    // 6000 Hz treble tone -> High band [2] dominates over Low [0] and Mid [1].
    {
        FftAnalyzer fft(kRate);
        const auto high = makeTone(6000.0);
        fft.pushMono(high.data(), static_cast<int>(high.size()));
        const auto b = fft.bands();
        REQUIRE(b[2] > 0.35f);
        REQUIRE(b[2] > b[0] * 4.0f);
        REQUIRE(b[2] > b[1] * 4.0f);
        fft.decay(0.5f);
        REQUIRE(fft.bands()[2] < b[2]);
    }

    // analyzeWindow() returns the unsmoothed single-window response (not the attack-smoothed
    // first frame of the streaming analyzer).
    {
        std::vector<float> window(1024, 0.0f);
        for (size_t i = 0; i < window.size(); ++i) {
            window[i] = 0.7f * static_cast<float>(
                                   std::sin(2.0 * 3.14159265358979323846 * 1000.0 * i / kRate));
        }
        const auto instant = FftAnalyzer::analyzeWindow(window.data(), kRate);
        REQUIRE(instant[1] > 0.35f);
        REQUIRE(instant[0] < instant[1] * 0.5f);
        REQUIRE(instant[2] < instant[1] * 0.5f);
        REQUIRE(FftAnalyzer::analyzeWindow(nullptr, kRate) ==
                std::array<float, 3>{0.0f, 0.0f, 0.0f});
    }
}
