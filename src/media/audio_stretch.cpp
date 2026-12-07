#include "media/audio_stretch.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <bungee/Bungee.h>

namespace rona::media {
namespace {

constexpr int kChannels = 2;
constexpr int kMaxChunkFrames = 16384;

} // namespace

struct StretchVoice::Impl {
    std::shared_ptr<const PcmReader> pcm;
    std::unique_ptr<Bungee::Stretcher<Bungee::Basic>> stretcher;
    Bungee::Request request{};

    std::vector<float> grain;   ///< channel-major input window
    std::vector<float> pending; ///< channel-major output not yet consumed
    int pendingRead = 0;
    int pendingFrames = 0;

    double rate = 1.0;
    double pitch = 1.0;
    bool primed = false;
};

StretchVoice::StretchVoice(std::shared_ptr<const PcmReader> pcm) : impl_(new Impl()) {
    impl_->pcm = std::move(pcm);
    if (impl_->pcm && impl_->pcm->sampleRate() > 0) {
        impl_->stretcher = std::make_unique<Bungee::Stretcher<Bungee::Basic>>(
            Bungee::SampleRates{impl_->pcm->sampleRate(), impl_->pcm->sampleRate()},
            kChannels);
    }
    impl_->pending.assign(static_cast<size_t>(kMaxChunkFrames) * kChannels, 0.0f);
}

StretchVoice::~StretchVoice() = default;

int StretchVoice::sampleRate() const {
    return impl_->pcm ? impl_->pcm->sampleRate() : 0;
}

void StretchVoice::setRate(double rate) {
    impl_->rate = rate;
    if (impl_->stretcher) impl_->request.speed = rate;
}

void StretchVoice::setPitch(double pitch) {
    impl_->pitch = std::clamp(pitch, 0.125, 8.0);
    if (impl_->stretcher) impl_->request.pitch = impl_->pitch;
}

void StretchVoice::seek(double seconds) {
    outputPos_ = seconds;
    if (!impl_->stretcher) return;

    impl_->request = Bungee::Request{};
    impl_->request.position = seconds * impl_->pcm->sampleRate();
    impl_->request.speed = impl_->rate;
    impl_->request.pitch = impl_->pitch;
    impl_->request.reset = true;
    impl_->request.resampleMode = resampleMode_autoOut;
    impl_->stretcher->preroll(impl_->request);
    impl_->pendingRead = 0;
    impl_->pendingFrames = 0;
    impl_->primed = true;
}

void StretchVoice::alignTo(double seconds) {
    if (!impl_->stretcher || !impl_->primed) {
        seek(seconds);
        return;
    }
    const double delta = seconds - outputPos_;
    impl_->request.position += delta * impl_->pcm->sampleRate();
    outputPos_ = seconds;
}

int StretchVoice::render(float* left, float* right, int frames) {
    if (frames <= 0) return 0;
    if (!impl_->stretcher || !impl_->pcm || impl_->pcm->frames() <= 0) {
        std::fill(left, left + frames, 0.0f);
        std::fill(right, right + frames, 0.0f);
        return 0;
    }
    if (!impl_->primed) seek(0.0);

    const int rate = impl_->pcm->sampleRate();
    int produced = 0;
    int guard = 0;
    while (produced < frames && guard++ < 64) {
        if (impl_->pendingFrames == 0) {
            if (!produceGrain(*this, *impl_, rate)) break;
        }
        const int take = std::min(impl_->pendingFrames, frames - produced);
        if (take <= 0) break;
        std::memcpy(left + produced,
                    impl_->pending.data() + static_cast<size_t>(impl_->pendingRead),
                    static_cast<size_t>(take) * sizeof(float));
        std::memcpy(right + produced,
                    impl_->pending.data() + kMaxChunkFrames + impl_->pendingRead,
                    static_cast<size_t>(take) * sizeof(float));
        impl_->pendingRead += take;
        impl_->pendingFrames -= take;
        produced += take;
    }

    if (produced < frames) {
        std::fill(left + produced, left + frames, 0.0f);
        std::fill(right + produced, right + frames, 0.0f);
    }
    return produced;
}

// --- internals ------------------------------------------------------------

bool StretchVoice::produceGrain(StretchVoice& self, Impl& impl, int sampleRate) {
    const Bungee::InputChunk chunk = impl.stretcher->specifyGrain(impl.request);
    const int64_t span = static_cast<int64_t>(chunk.end) - chunk.begin;
    if (span <= 0 || span > (1 << 20)) return false;

    impl.grain.resize(static_cast<size_t>(span) * kChannels);
    for (int channel = 0; channel < kChannels; ++channel) {
        impl.pcm->read(channel, chunk.begin, static_cast<int>(span),
                       impl.grain.data() + static_cast<size_t>(channel) * span);
    }

    const int muteHead = std::clamp(-static_cast<int>(chunk.begin), 0, static_cast<int>(span));
    const int muteTail =
        std::clamp(static_cast<int>(chunk.end - impl.pcm->frames()), 0, static_cast<int>(span));
    impl.stretcher->analyseGrain(impl.grain.data(), static_cast<intptr_t>(span), muteHead,
                                 muteTail);

    Bungee::OutputChunk output{};
    impl.stretcher->synthesiseGrain(output);
    const int count = std::clamp(output.frameCount, 0, kMaxChunkFrames);
    for (int i = 0; i < count; ++i) {
        impl.pending[static_cast<size_t>(i)] = output.data[i];
        impl.pending[static_cast<size_t>(kMaxChunkFrames) + i] =
            output.data[output.channelStride + i];
    }
    impl.pendingRead = 0;
    impl.pendingFrames = count;

    impl.stretcher->next(impl.request);
    self.outputPos_ += static_cast<double>(count) / static_cast<double>(sampleRate) *
                       impl.rate;
    return count > 0;
}

} // namespace rona::media
