#include <catch_amalgamated.hpp>
#include "media/audio_spectrum.h"

#include "syntetika/core/transport_clock.h"
#include "syntetika/media/media_asset.h"
#include "syntetika/media/clip_runtime.h"
#include "syntetika/media/media_deck.h"
#include "syntetika/media/playback_policy.h"
#include "syntetika/media/hap_transcode.h"
#include "syntetika/media/media_optimize.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

using namespace syntetika::media;

namespace {

std::string be32(uint32_t value) {
    std::string out(4, '\0');
    out[0] = static_cast<char>((value >> 24) & 0xFF);
    out[1] = static_cast<char>((value >> 16) & 0xFF);
    out[2] = static_cast<char>((value >> 8) & 0xFF);
    out[3] = static_cast<char>(value & 0xFF);
    return out;
}

std::string box(const std::string& type, const std::string& payload) {
    return be32(static_cast<uint32_t>(8 + payload.size())) + type + payload;
}

std::string makeMovie(const std::string& sampleFourcc, size_t leadingMdatBytes) {
    std::string entry = be32(16) + sampleFourcc + std::string(8, '\0');
    std::string stsd = box("stsd", std::string(4, '\0') + be32(1) + entry);
    std::string moov = box("moov", box("trak", box("mdia", box("minf", box("stbl", stsd)))));
    std::string out = box("ftyp", std::string("qt  ", 4) + be32(0));
    if (leadingMdatBytes > 0)
        out += box("mdat", std::string(leadingMdatBytes, '\0'));
    return out + moov;
}

bool movieIsHap(const std::string& bytes) {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "rona_hap_atom_test.mov";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    const bool result = isHapMovieFile(path.string());
    std::error_code ec;
    std::filesystem::remove(path, ec);
    return result;
}

} // namespace

TEST_CASE("Syntetika transport clock wraps, bounces and ends inside a trim range") {
    syntetika::core::TransportClock clock;
    clock.setRange(0.5, 1.5);
    clock.rate = 1.0;
    clock.mode = syntetika::core::ClockMode::Loop;
    clock.seek(0.5);

    REQUIRE_FALSE(clock.advance(0.25));
    REQUIRE(clock.position == Catch::Approx(0.75));
    REQUIRE(clock.advance(1.0));
    REQUIRE(clock.position == Catch::Approx(0.75));
    REQUIRE(clock.velocity() == Catch::Approx(1.0));

    clock.mode = syntetika::core::ClockMode::Bounce;
    clock.seek(1.4);
    REQUIRE(clock.advance(0.3));
    REQUIRE(clock.direction == -1);
    REQUIRE(clock.position == Catch::Approx(1.3));

    clock.mode = syntetika::core::ClockMode::OnceHold;
    clock.direction = 1;
    clock.seek(1.4);
    REQUIRE(clock.advance(0.3));
    REQUIRE(clock.ended);
    REQUIRE(clock.position == Catch::Approx(1.5));
    REQUIRE(clock.velocity() == Catch::Approx(0.0));
}

TEST_CASE("Syntetika beat grid maps source time, beats and snap steps") {
    BeatGrid grid;
    grid.bpm = 120.0;
    grid.firstBeatSeconds = 0.1;
    grid.beatsPerBar = 4.0;

    REQUIRE(grid.valid());
    REQUIRE(grid.secondsPerBeat() == Catch::Approx(0.5));
    REQUIRE(grid.beatAt(0.6) == Catch::Approx(1.0));
    REQUIRE(grid.secondsAt(4.0) == Catch::Approx(2.1));
    REQUIRE(grid.gridStepSeconds(0.25) == Catch::Approx(0.125));
    REQUIRE(grid.snapSeconds(0.66, 1.0, 0.1) == Catch::Approx(0.6));
    REQUIRE(grid.snapSeconds(0.64, 1.0, 0.1) == Catch::Approx(0.6));

    BeatGrid invalid;
    invalid.bpm = 0.0;
    REQUIRE_FALSE(invalid.valid());
    REQUIRE(invalid.gridStepSeconds(1.0) == Catch::Approx(0.0));
    REQUIRE(invalid.snapSeconds(1.23, 1.0, 0.0) == Catch::Approx(1.23));
}

TEST_CASE("Syntetika media deck owns trim, cue, loop and asset metadata") {
    MediaAsset asset;
    asset.id = 42;
    asset.path = "C:/media/loop.mp4";
    asset.durationSeconds = 10.0;
    asset.fps = 30.0;
    asset.hasVideo = true;
    asset.hasAudio = true;

    AssetMetadata metadata;
    metadata.beatGrid = BeatGrid{128.0, 0.05, 4.0};
    metadata.warpMarkers.push_back(WarpMarker{0.0, 0.0});
    metadata.warpMarkers.push_back(WarpMarker{2.0, 4.0});
    metadata.trimInSeconds = 0.5;
    metadata.trimOutSeconds = 2.5;
    metadata.cueSeconds = 1.0;
    metadata.hotCues = {1.0, 2.0, 3.0};

    MediaDeck deck;
    REQUIRE_FALSE(deck.hasAsset());
    deck.loadAsset(asset, metadata);
    REQUIRE(deck.hasAsset());
    REQUIRE(deck.trimInSeconds() == Catch::Approx(0.5));
    REQUIRE(deck.trimOutSeconds() == Catch::Approx(2.5));
    REQUIRE(deck.playStartSeconds() == Catch::Approx(1.0));
    REQUIRE(deck.positionSeconds() == Catch::Approx(1.0));
    REQUIRE(deck.beatSeconds() == Catch::Approx(0.5));
    REQUIRE(deck.assetGridStepSeconds(0.25) == Catch::Approx(0.25 * 60.0 / 128.0));
    REQUIRE(deck.beatPosition() == Catch::Approx((1.0 - 0.05) * 128.0 / 60.0));
    REQUIRE(deck.metadata().hasWarpMap());
    REQUIRE(deck.policy().warp_valid);
    REQUIRE_FALSE(deck.needsPreciseTrimLoop());

    // Without a warp map the trimmed forward loop is an engine-driven tight loop.
    AssetMetadata plain = metadata;
    plain.warpMarkers.clear();
    deck.setMetadata(plain);
    REQUIRE_FALSE(deck.policy().warp_valid);
    REQUIRE(deck.needsPreciseTrimLoop());
    REQUIRE(deck.usesEngineLoopVideo());

    // An untrimmed loop still renders its picture through the engine-driven decoder.
    MediaDeck untrimmedDeck;
    untrimmedDeck.loadAsset(asset);
    REQUIRE_FALSE(untrimmedDeck.needsPreciseTrimLoop());
    REQUIRE(untrimmedDeck.usesEngineLoopVideo());

    // Audio-only files still use the engine clock but need no video decoder swap.
    MediaAsset audio;
    audio.id = 43;
    audio.path = "C:/media/loop.mp3";
    audio.durationSeconds = 10.0;
    audio.hasVideo = false;
    deck.loadAsset(audio, plain);
    REQUIRE(deck.needsPreciseTrimLoop());
    REQUIRE_FALSE(deck.usesEngineLoopVideo());
}

TEST_CASE("Syntetika media deck advances, loops, pauses and seeks on the transport clock") {
    MediaAsset asset;
    asset.id = 7;
    asset.path = "clip.mp4";
    asset.durationSeconds = 10.0;
    asset.hasVideo = true;

    MediaDeck deck;
    deck.loadAsset(asset);
    deck.setTrim(0.5, 2.5);
    deck.setCueSeconds(1.0);
    deck.setPlayMode(PlayMode::Loop);

    REQUIRE(deck.positionSeconds() == Catch::Approx(1.0));
    REQUIRE(deck.playbackRate() == Catch::Approx(1.0));
    REQUIRE(deck.clock().velocity() == Catch::Approx(0.0));

    deck.play();
    REQUIRE(deck.playing());
    REQUIRE(deck.clock().velocity() == Catch::Approx(1.0));
    REQUIRE_FALSE(deck.advance(0.25));
    REQUIRE(deck.positionSeconds() == Catch::Approx(1.25));

    // 2.0 seconds in the trim window: advance beyond Out wraps back to In.
    REQUIRE(deck.advance(1.5));
    REQUIRE(deck.positionSeconds() == Catch::Approx(0.75));

    deck.pause();
    REQUIRE(deck.clock().velocity() == Catch::Approx(0.0));
    REQUIRE_FALSE(deck.advance(0.5));
    REQUIRE(deck.positionSeconds() == Catch::Approx(0.75));

    deck.seek(2.4);
    REQUIRE(deck.positionSeconds() == Catch::Approx(2.4));
    deck.restart();
    REQUIRE(deck.positionSeconds() == Catch::Approx(1.0));

    // Manual transport freezes the playhead even while playing flag is set.
    deck.setTransportMode(kTransportManual);
    deck.play();
    REQUIRE_FALSE(deck.advance(0.5));
    REQUIRE(deck.positionSeconds() == Catch::Approx(1.0));
    deck.setTransportMode(kTransportTimeline);

    // Reverse playback moves backwards.
    deck.setDirection(1);
    deck.seek(2.0);
    deck.play();
    REQUIRE_FALSE(deck.advance(0.25));
    REQUIRE(deck.positionSeconds() == Catch::Approx(1.75));

    // Bounce flips direction at the boundary instead of wrapping to In.
    deck.setDirection(0);
    deck.setPlayMode(PlayMode::Bounce);
    deck.seek(2.4);
    deck.play();
    REQUIRE(deck.advance(0.3));
    REQUIRE(deck.clock().direction == -1);
    REQUIRE(deck.positionSeconds() == Catch::Approx(2.3));

    // Once modes stop at Out and mark ended.
    deck.setPlayMode(PlayMode::OnceHold);
    deck.setDirection(0);
    deck.seek(2.4);
    deck.play();
    REQUIRE(deck.advance(0.3));
    REQUIRE(deck.ended());
    REQUIRE(deck.positionSeconds() == Catch::Approx(2.5));
    REQUIRE_FALSE(deck.advance(0.3));
}

TEST_CASE("Syntetika media deck follows project tempo in BPM transport mode") {
    MediaAsset asset;
    asset.id = 9;
    asset.path = "clip.mp4";
    asset.durationSeconds = 8.0;

    MediaDeck deck;
    deck.loadAsset(asset);
    deck.setTrim(0.0, 4.0);
    deck.setTransportMode(kTransportBpm);
    deck.setBpmMultiplier(1.0f);

    deck.setProjectBpm(120.0f);
    REQUIRE(deck.playbackRate() == Catch::Approx(1.0f));
    REQUIRE(deck.beatSeconds() == Catch::Approx(0.5));
    deck.setProjectBpm(150.0f);
    REQUIRE(deck.playbackRate() == Catch::Approx(1.25f));
    REQUIRE(deck.beatSeconds() == Catch::Approx(0.5));

    deck.play();
    REQUIRE_FALSE(deck.advance(0.8));
    REQUIRE(deck.positionSeconds() == Catch::Approx(1.0));

    // Zero multiplier freezes playback and speedPercent reports a neutral 100%.
    deck.setBpmMultiplier(0.0f);
    REQUIRE(deck.playbackRate() == Catch::Approx(0.0f));
    REQUIRE(speedPercent(deck.policy(), 120.0f) == 100);
    REQUIRE_FALSE(deck.advance(0.5));

    deck.setBpmMultiplier(1.5f);
    deck.setProjectBpm(120.0f);
    REQUIRE(deck.playbackRate() == Catch::Approx(1.5f));
    deck.setSpeed(1.2f);
    deck.setTransportMode(kTransportTimeline);
    REQUIRE(deck.playbackRate() == Catch::Approx(1.2f));
}

TEST_CASE("Syntetika playback policy classifies trim loops and stretch") {
    PlaybackPolicy policy;
    policy.media_source = true;
    policy.transport_mode = kTransportTimeline;
    policy.play_mode = PlayMode::Loop;
    policy.in_point = 0.5f;
    policy.out_point = 2.5f;

    REQUIRE(needsPreciseTrimLoop(policy));
    REQUIRE(usesEngineLoopVideo(policy));
    REQUIRE(trimInSeconds(policy, 10.0) == Catch::Approx(0.5));
    REQUIRE(trimOutSeconds(policy, 10.0) == Catch::Approx(2.5));
    REQUIRE(trimLengthSeconds(policy, 10.0) == Catch::Approx(2.0));
    REQUIRE(playStartSeconds(policy, 10.0) == Catch::Approx(0.5));

    policy.audio_only = true;
    REQUIRE(needsPreciseTrimLoop(policy));
    REQUIRE_FALSE(usesEngineLoopVideo(policy));
    policy.audio_only = false;

    policy.warp_valid = true;
    REQUIRE_FALSE(needsPreciseTrimLoop(policy));
    policy.warp_valid = false;

    policy.in_point = -1.0f;
    policy.out_point = -1.0f;
    REQUIRE_FALSE(needsPreciseTrimLoop(policy));
    // Untrimmed forward loops still use the native video decoder so picture and audio
    // share the engine loop boundary (no OBS loop-clock drift).
    REQUIRE(usesEngineLoopVideo(policy));

    policy.in_point = 0.5f;
    policy.out_point = 2.5f;
    policy.transport_mode = kTransportBpm;
    policy.bpm_multiplier = 0.0f;
    REQUIRE_FALSE(needsPreciseTrimLoop(policy));
    policy.bpm_multiplier = 1.0f;
    REQUIRE(needsPreciseTrimLoop(policy));

    policy.transport_mode = kTransportTimeline;
    policy.stretch_mode = 0;
    policy.speed = 1.0f;
    policy.pitch = 1.0f;
    REQUIRE_FALSE(needsStretch(policy));
    policy.speed = 1.5f;
    REQUIRE(needsStretch(policy));
    policy.stretch_mode = 1;
    REQUIRE_FALSE(needsStretch(policy));
    policy.stretch_mode = 2;
    REQUIRE(needsStretch(policy));

    // Looping clock mode mapping must be explicit (RONA OnceClear/OnceHold order differs).
    REQUIRE(clockModeFor(PlayMode::OnceClear) == syntetika::core::ClockMode::OnceClear);
    REQUIRE(clockModeFor(PlayMode::OnceHold) == syntetika::core::ClockMode::OnceHold);
}

TEST_CASE("Syntetika ClipRuntime plays video and audio lanes on one transport") {
    MediaLaneConfig videoLane;
    videoLane.nodeId = 11;
    videoLane.kind = MediaLaneKind::Video;
    videoLane.asset.id = 101;
    videoLane.asset.path = "C:/media/Beat 001.mov";
    videoLane.asset.durationSeconds = 10.0;
    videoLane.asset.hasVideo = true;
    videoLane.asset.hasAudio = false;
    videoLane.policy.play_mode = PlayMode::Loop;
    videoLane.policy.in_point = 0.5f;
    videoLane.policy.out_point = 4.5f;

    MediaLaneConfig audioLane;
    audioLane.nodeId = 12;
    audioLane.kind = MediaLaneKind::Audio;
    audioLane.asset.id = 102;
    audioLane.asset.path = "C:/media/Beat 001.wav";
    audioLane.asset.durationSeconds = 8.0;
    audioLane.asset.hasAudio = true;
    audioLane.asset.hasVideo = false;
    audioLane.policy.play_mode = PlayMode::Loop;
    audioLane.policy.in_point = 0.25f;
    audioLane.policy.out_point = 4.25f;

    ClipRuntime runtime;
    runtime.load({videoLane, audioLane}, 120.0f);
    REQUIRE(runtime.loaded());
    REQUIRE(runtime.laneCount() == 2);
    REQUIRE(runtime.hasVideo());
    REQUIRE(runtime.hasAudio());
    REQUIRE(runtime.lengthSeconds() == Catch::Approx(4.0));
    REQUIRE(runtime.playbackRate() == Catch::Approx(1.0));

    runtime.play();
    REQUIRE_FALSE(runtime.advance(1.0));
    REQUIRE(runtime.positionSeconds() == Catch::Approx(1.0));
    REQUIRE(runtime.sourceSecondsFor(11) == Catch::Approx(1.5));
    REQUIRE(runtime.sourceSecondsFor(12) == Catch::Approx(1.25));

    // Loop wraps the clip transport; both lanes read the same wrapped clip timeline.
    REQUIRE(runtime.advance(3.5));
    REQUIRE(runtime.positionSeconds() == Catch::Approx(0.5));
    REQUIRE(runtime.sourceSecondsFor(11) == Catch::Approx(1.0));
    REQUIRE(runtime.sourceSecondsFor(12) == Catch::Approx(0.75));

    runtime.pause();
    REQUIRE_FALSE(runtime.advance(0.5));
    REQUIRE(runtime.positionSeconds() == Catch::Approx(0.5));

    // Muted audio lane stays in the plan but is reported as silent.
    audioLane.muted = true;
    runtime.load({videoLane, audioLane}, 120.0f);
    REQUIRE(runtime.hasVideo());
    REQUIRE_FALSE(runtime.hasAudio());

    // Video-only and audio-only cells are both valid.
    ClipRuntime videoOnly;
    videoOnly.load({videoLane}, 120.0f);
    REQUIRE(videoOnly.hasVideo());
    REQUIRE_FALSE(videoOnly.hasAudio());
    REQUIRE(videoOnly.lengthSeconds() == Catch::Approx(4.0));

    audioLane.muted = false;
    ClipRuntime audioOnly;
    audioOnly.load({audioLane}, 120.0f);
    REQUIRE_FALSE(audioOnly.hasVideo());
    REQUIRE(audioOnly.hasAudio());
    REQUIRE(audioOnly.lengthSeconds() == Catch::Approx(4.0));
}

TEST_CASE("Syntetika ClipRuntime honours lane offset, tempo and BPM sync") {
    MediaLaneConfig videoLane;
    videoLane.nodeId = 21;
    videoLane.kind = MediaLaneKind::Video;
    videoLane.asset.path = "video.mp4";
    videoLane.asset.durationSeconds = 10.0;
    videoLane.asset.hasVideo = true;
    videoLane.policy.play_mode = PlayMode::Loop;
    videoLane.policy.in_point = 1.0f;
    videoLane.policy.out_point = 5.0f;

    MediaLaneConfig audioLane;
    audioLane.nodeId = 22;
    audioLane.kind = MediaLaneKind::Audio;
    audioLane.asset.path = "audio.wav";
    audioLane.asset.durationSeconds = 10.0;
    audioLane.asset.hasAudio = true;
    audioLane.policy.play_mode = PlayMode::Loop;
    audioLane.policy.in_point = 0.0f;
    audioLane.policy.out_point = 8.0f;
    audioLane.offsetSeconds = 0.5;

    ClipRuntime runtime;
    runtime.load({videoLane, audioLane}, 120.0f);
    runtime.play();
    runtime.advance(0.25);
    REQUIRE(runtime.sourceSecondsFor(21) == Catch::Approx(1.25));
    // Audio lane starts 0.5s into the clip timeline: before that it stays at its trim In.
    REQUIRE(runtime.sourceSecondsFor(22) == Catch::Approx(0.0));
    const LaneSnapshot beforeOffset = runtime.laneSnapshot(22);
    REQUIRE_FALSE(beforeOffset.active);

    runtime.advance(0.75); // clip position 1.0
    REQUIRE(runtime.sourceSecondsFor(21) == Catch::Approx(2.0));
    REQUIRE(runtime.sourceSecondsFor(22) == Catch::Approx(0.5));
    REQUIRE(runtime.laneSnapshot(22).active);

    runtime.seek(3.0);
    REQUIRE(runtime.sourceSecondsFor(21) == Catch::Approx(4.0));
    REQUIRE(runtime.sourceSecondsFor(22) == Catch::Approx(2.5));

    // BPM transport rate follows project tempo and loops the clip timeline.
    videoLane.policy.transport_mode = kTransportBpm;
    videoLane.policy.bpm_multiplier = 1.0f;
    runtime.load({videoLane, audioLane}, 150.0f);
    REQUIRE(runtime.playbackRate() == Catch::Approx(1.25));
    runtime.play();
    REQUIRE_FALSE(runtime.advance(0.8));
    REQUIRE(runtime.positionSeconds() == Catch::Approx(1.0));
    REQUIRE(runtime.sourceSecondsFor(21) == Catch::Approx(2.0));
    runtime.setProjectBpm(120.0f);
    REQUIRE(runtime.playbackRate() == Catch::Approx(1.0));
}

TEST_CASE("Syntetika ClipRuntime mixes multiple audio lanes with independent offsets") {
    MediaLaneConfig videoLane;
    videoLane.nodeId = 31;
    videoLane.kind = MediaLaneKind::Video;
    videoLane.asset.path = "video.mp4";
    videoLane.asset.durationSeconds = 8.0;
    videoLane.asset.hasVideo = true;
    videoLane.policy.play_mode = PlayMode::Loop;

    MediaLaneConfig a1;
    a1.nodeId = 32;
    a1.kind = MediaLaneKind::Audio;
    a1.asset.path = "a1.wav";
    a1.asset.durationSeconds = 8.0;
    a1.asset.hasAudio = true;
    a1.policy.in_point = 2.0f;
    a1.policy.out_point = 6.0f;
    a1.policy.play_mode = PlayMode::Loop;

    MediaLaneConfig a2 = a1;
    a2.nodeId = 33;
    a2.asset.path = "a2.wav";
    a2.offsetSeconds = 1.0;
    a2.pan = -0.5f;
    a2.volumeDb = -6.0f;

    MediaLaneConfig a3 = a1;
    a3.nodeId = 34;
    a3.asset.path = "a3.wav";
    a3.muted = true;

    ClipRuntime runtime;
    runtime.load({videoLane, a1, a2, a3}, 120.0f);
    REQUIRE(runtime.loaded());
    REQUIRE(runtime.laneCount() == 4);
    REQUIRE(runtime.snapshot().laneCount == 4);
    REQUIRE(runtime.hasAudio());

    runtime.play();
    runtime.advance(0.5);
    REQUIRE(runtime.sourceSecondsFor(31) == Catch::Approx(0.5));
    REQUIRE(runtime.sourceSecondsFor(32) == Catch::Approx(2.5));
    // Second lane is still before its offset and holds at its trim In.
    REQUIRE(runtime.sourceSecondsFor(33) == Catch::Approx(2.0));
    REQUIRE_FALSE(runtime.laneSnapshot(33).active);
    runtime.advance(1.0);
    REQUIRE(runtime.sourceSecondsFor(32) == Catch::Approx(3.5));
    REQUIRE(runtime.sourceSecondsFor(33) == Catch::Approx(2.5));
    REQUIRE(runtime.laneSnapshot(33).active);

    // Muting every audio lane leaves a silent video clip.
    a1.muted = true;
    a2.muted = true;
    runtime.load({videoLane, a1, a2}, 120.0f);
    REQUIRE(runtime.hasVideo());
    REQUIRE_FALSE(runtime.hasAudio());
}

TEST_CASE("HAP transcode command builder produces valid MOV HAP presets") {
    REQUIRE(isHapVideoPath("C:/media/clip.mp4"));
    REQUIRE(isHapVideoPath("C:/media/clip.MOV"));
    REQUIRE_FALSE(isHapVideoPath("C:/media/clip.wav"));
    REQUIRE_FALSE(isHapVideoPath("C:/media/clip.tar.mp3"));

    REQUIRE(hapPresetName(HapPreset::HapQ) == "HAP Q");
    REQUIRE(hapPresetFormat(HapPreset::HapQ) == "hap_q");
    REQUIRE(hapPresetFormat(HapPreset::Hap) == "hap");
    REQUIRE(hapPresetName(HapPreset::HapAlpha) == "HAP Alpha");
    REQUIRE(hapPresetFormat(HapPreset::HapAlpha) == "hap_alpha");
    REQUIRE(makeHapOutputPath("C:/media/clip.mp4", HapPreset::HapAlpha) ==
            "C:/media/clip_hap_alpha.mov");
    REQUIRE(makeHapOutputPath("C:/media/clip.mp4", HapPreset::HapQ) ==
            "C:/media/clip_hapq.mov");
    REQUIRE(makeHapOutputPath("C:/media/clip.mp4", HapPreset::Hap) ==
            "C:/media/clip_hap.mov");

    HapTranscodeOptions options;
    options.inputPath = "C:/media/clip.mp4";
    options.outputPath = "C:/media/clip_hapq.mov";
    options.preset = HapPreset::HapQ;
    const auto args = buildHapFfmpegArgs(options, "C:/media/clip_hapq.part.mov");
    auto has = [&](const std::string& value) {
        return std::find(args.begin(), args.end(), value) != args.end();
    };
    REQUIRE(has("-c:v"));
    REQUIRE(has("hap"));
    REQUIRE(has("-format"));
    REQUIRE(has("hap_q"));
    REQUIRE(has("-compressor"));
    REQUIRE(has("snappy"));
    REQUIRE(has("-pix_fmt"));
    REQUIRE(has("rgba"));
    REQUIRE(has("-c:a"));
    REQUIRE(has("aac"));
    REQUIRE(has("48000"));
    REQUIRE(has("2"));
    REQUIRE(has("-progress"));
    REQUIRE(has("pipe:1"));
    REQUIRE(has("-movflags"));
    REQUIRE(has("+faststart"));
    REQUIRE(has("C:/media/clip.mp4"));
    REQUIRE(args.back() == "C:/media/clip_hapq.part.mov");
    REQUIRE(std::find(args.begin(), args.end(), "-vf") != args.end());
    const auto vf = std::find(args.begin(), args.end(), "-vf");
    REQUIRE(vf != args.end());
    REQUIRE(std::next(vf) != args.end());
    const std::string filter = *std::next(vf);
    REQUIRE(filter.find("min(1920,iw)") != std::string::npos);
    REQUIRE(filter.find("min(1080,ih)") != std::string::npos);
    REQUIRE(filter.find("format=rgba") != std::string::npos);
    REQUIRE(filter.find("trunc(iw/4)*4") != std::string::npos);

    options.preset = HapPreset::Hap;
    const auto hapArgs = buildHapFfmpegArgs(options, "C:/media/clip_hap.part.mov");
    REQUIRE(std::find(hapArgs.begin(), hapArgs.end(), "hap_q") == hapArgs.end());
}

TEST_CASE("Batch optimize presets build HAP, H.264 short-GOP and WAV 48k commands") {
    using namespace syntetika::media;
    auto has = [](const std::vector<std::string>& args, const std::string& value) {
        return std::find(args.begin(), args.end(), value) != args.end();
    };
    auto after = [](const std::vector<std::string>& args, const std::string& flag) {
        const auto it = std::find(args.begin(), args.end(), flag);
        if (it == args.end() || std::next(it) == args.end()) return std::string();
        return *std::next(it);
    };

    CHECK(std::string(optimizePresetId(OptimizePreset::Hap)) == "hap");
    CHECK(std::string(optimizePresetId(OptimizePreset::HapAlpha)) == "hap_alpha");
    CHECK(std::string(optimizePresetId(OptimizePreset::HapQ)) == "hap_q");
    CHECK(std::string(optimizePresetId(OptimizePreset::H264_720p30)) == "h264_720p30");
    CHECK(std::string(optimizePresetId(OptimizePreset::Wav48k)) == "wav48k");
    CHECK(optimizePresetIsVideo(OptimizePreset::Hap));
    CHECK_FALSE(optimizePresetIsVideo(OptimizePreset::Wav48k));
    CHECK(optimizePresetUsesHardwareDecode(OptimizePreset::H264_1080p60));
    CHECK_FALSE(optimizePresetUsesHardwareDecode(OptimizePreset::Hap));
    CHECK(optimizeOutputExtension(OptimizePreset::Hap) == ".mov");
    CHECK(optimizeOutputExtension(OptimizePreset::HapAlpha) == ".mov");
    CHECK(optimizeOutputExtension(OptimizePreset::H264_720p30) == ".mp4");
    CHECK(optimizeOutputExtension(OptimizePreset::Wav48k) == ".wav");

    OptimizeOptions options;
    options.inputPath = "C:/in/Beat 001.mov";
    options.outputPath = "C:/out/Beat 001_hap.mov";
    options.preset = OptimizePreset::Hap;
    auto args = buildOptimizeFfmpegArgs(options, "C:/out/part.mov");
    CHECK(has(args, "-an"));
    CHECK(after(args, "-c:v") == "hap");
    CHECK(after(args, "-format") == "hap");
    CHECK(after(args, "-compressor") == "snappy");
    CHECK(after(args, "-progress") == "pipe:1");
    CHECK(args.back() == "C:/out/part.mov");

    options.preset = OptimizePreset::HapAlpha;
    args = buildOptimizeFfmpegArgs(options, "C:/out/part.mov");
    CHECK(after(args, "-format") == "hap_alpha");
    options.preset = OptimizePreset::HapQ;
    args = buildOptimizeFfmpegArgs(options, "C:/out/part.mov");
    CHECK(after(args, "-format") == "hap_q");

    options.preset = OptimizePreset::H264_720p30;
    args = buildOptimizeFfmpegArgs(options, "C:/out/part.mp4");
    CHECK(has(args, "-an"));
    CHECK(after(args, "-c:v") == "libx264");
    CHECK(after(args, "-pix_fmt") == "yuv420p");
    CHECK(after(args, "-g") == "15");
    CHECK(after(args, "-keyint_min") == "15");
    CHECK(after(args, "-sc_threshold") == "0");
    CHECK(after(args, "-f") == "mp4");
    const std::string filter = after(args, "-vf");
    CHECK(filter.find("min(1280,iw)") != std::string::npos);
    CHECK(filter.find("min(720,ih)") != std::string::npos);
    CHECK(filter.find("fps=30") != std::string::npos);
    CHECK(filter.find("yuv420p") != std::string::npos);
    CHECK(args.back() == "C:/out/part.mp4");

    options.preset = OptimizePreset::H264_1080p60;
    args = buildOptimizeFfmpegArgs(options, "C:/out/part.mp4");
    CHECK(after(args, "-g") == "30");
    CHECK(after(args, "-vf").find("fps=60") != std::string::npos);
    CHECK(after(args, "-vf").find("min(1920,iw)") != std::string::npos);

    options.preset = OptimizePreset::Wav48k;
    args = buildOptimizeFfmpegArgs(options, "C:/out/part.wav");
    CHECK(has(args, "-vn"));
    CHECK(after(args, "-ac") == "2");
    CHECK(after(args, "-ar") == "48000");
    CHECK(after(args, "-c:a") == "pcm_s16le");
    CHECK(after(args, "-f") == "wav");
    CHECK(args.back() == "C:/out/part.wav");
}

TEST_CASE("Raw-frame HAP encode builder pipes straight RGBA frames into MOV HAP") {
    REQUIRE(alignHapDimension(1920) == 1920);
    REQUIRE(alignHapDimension(1080) == 1080);
    REQUIRE(alignHapDimension(1921) == 1920);
    REQUIRE(alignHapDimension(1082) == 1080);
    REQUIRE(alignHapDimension(1) == 16);
    REQUIRE(alignHapDimension(99999) == 4096);

    RawHapEncodeOptions options;
    options.width = 1281;
    options.height = 721;
    options.fps = 59.94;
    options.preset = HapPreset::Hap;
    options.threads = 4;
    const auto args = buildRawHapFfmpegArgs(options, "C:/cache/clip.part.mov");
    auto have = [&](const std::string& value) {
        return std::find(args.begin(), args.end(), value) != args.end();
    };
    auto valueAfter = [&](const std::string& flag) -> std::string {
        const auto it = std::find(args.begin(), args.end(), flag);
        if (it == args.end() || std::next(it) == args.end()) return {};
        return *std::next(it);
    };
    REQUIRE(valueAfter("-f") == "rawvideo");
    REQUIRE(have("rgba"));
    REQUIRE_FALSE(have("bgra"));
    REQUIRE(valueAfter("-s") == "1280x720");
    REQUIRE(valueAfter("-r") == "59.94");
    REQUIRE(valueAfter("-i") == "pipe:0");
    REQUIRE(have("-an"));
    REQUIRE(valueAfter("-c:v") == "hap");
    REQUIRE(valueAfter("-format") == "hap");
    REQUIRE(valueAfter("-compressor") == "snappy");
    const auto outPix = std::find(args.rbegin(), args.rend(), "-pix_fmt");
    REQUIRE(outPix != args.rend());
    REQUIRE(*std::prev(outPix) == "rgba");
    REQUIRE(valueAfter("-threads") == "4");
    REQUIRE_FALSE(have("-vf"));
    REQUIRE(args.back() == "C:/cache/clip.part.mov");

    options.preset = HapPreset::HapQ;
    options.fps = 60.0;
    const auto hapQ = buildRawHapFfmpegArgs(options, "C:/cache/clip.part.mov");
    const auto formatIt = std::find(hapQ.begin(), hapQ.end(), "-format");
    REQUIRE(formatIt != hapQ.end());
    REQUIRE(std::next(formatIt) != hapQ.end());
    REQUIRE(*std::next(formatIt) == "hap_q");
    const auto fpsIt = std::find(hapQ.begin(), hapQ.end(), "-r");
    REQUIRE(fpsIt != hapQ.end());
    REQUIRE(std::next(fpsIt) != hapQ.end());
    REQUIRE(*std::next(fpsIt) == "60");

    options.preset = HapPreset::HapAlpha;
    const auto hapAlpha = buildRawHapFfmpegArgs(options, "C:/cache/clip.part.mov");
    const auto alphaFormat = std::find(hapAlpha.begin(), hapAlpha.end(), "-format");
    REQUIRE(alphaFormat != hapAlpha.end());
    REQUIRE(std::next(alphaFormat) != hapAlpha.end());
    REQUIRE(*std::next(alphaFormat) == "hap_alpha");
}

TEST_CASE("HAP movie detection reads stsd sample entries, including moov at the end") {
    // Converted HAP output uses +faststart, but files from other tools may put moov last.
    REQUIRE(movieIsHap(makeMovie("HapY", 600 * 1024)));
    REQUIRE(movieIsHap(makeMovie("Hap1", 0)));
    REQUIRE(movieIsHap(makeMovie("Hap5", 0)));
    REQUIRE(movieIsHap(makeMovie("HapA", 0)));
    REQUIRE(movieIsHap(makeMovie("HapM", 0)));
    REQUIRE_FALSE(movieIsHap(makeMovie("avc1", 0)));
    REQUIRE_FALSE(movieIsHap(makeMovie("hvc1", 600 * 1024)));
    REQUIRE_FALSE(movieIsHap(""));
    REQUIRE_FALSE(movieIsHap("not a quicktime movie HapY in arbitrary bytes"));
    REQUIRE_FALSE(isHapMovieFile(""));
    REQUIRE_FALSE(isHapMovieFile("C:/media/does-not-exist-hap.mov"));

    // Output naming preserves UTF-8 bytes and handles either separator style.
    REQUIRE(makeHapOutputPath("C:\\media\\clip.final.mp4", HapPreset::Hap) ==
            "C:\\media\\clip.final_hap.mov");
    REQUIRE(makeHapOutputPath("clip.mp4", HapPreset::HapQ) == "clip_hapq.mov");
    REQUIRE(makeHapOutputPath("C:/media/vid\xC3\xA9o.mp4", HapPreset::HapQ) ==
            "C:/media/vid\xC3\xA9o_hapq.mov");
}


TEST_CASE("SpectrumTap publishes log-spaced dB bands lock-free") {
    auto& tap = rona::media::SpectrumTap::instance();
    tap.reset();
    std::array<float, rona::media::SpectrumTap::kBandCount> db{};
    uint64_t serial = 0;
    REQUIRE_FALSE(tap.latest(db, &serial));

    // Feed a 0.5-amplitude 1 kHz sine; enough samples to complete several 1024-sample hops.
    const int frames = 48000 / 2; // 0.5 s
    std::vector<float> left(static_cast<size_t>(frames));
    std::vector<float> right(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i) {
        const float sample =
            0.5f * std::sin(2.0f * 3.14159265358979f * 1000.0f * static_cast<float>(i) /
                            48000.0f);
        left[static_cast<size_t>(i)] = sample;
        right[static_cast<size_t>(i)] = sample;
    }
    // Push in 512-sample engine blocks like AudioEngine does.
    for (int pos = 0; pos < frames; pos += 512)
        tap.pushStereoPlanar(left.data() + pos, right.data() + pos,
                             std::min(512, frames - pos));
    REQUIRE(tap.latest(db, &serial));
    REQUIRE(serial > 0);

    auto bandForFreq = [](float hz) {
        constexpr int count = rona::media::SpectrumTap::kBandCount;
        return std::clamp(static_cast<int>(std::log(hz / rona::media::SpectrumTap::kMinHz) /
                                           std::log(rona::media::SpectrumTap::kMaxHz /
                                                    rona::media::SpectrumTap::kMinHz) *
                                           count),
                          0, count - 1);
    };
    const int toneBand = bandForFreq(1000.0f);
    float maxNearTone = -120.0f;
    for (int b = std::max(0, toneBand - 1);
         b <= std::min(rona::media::SpectrumTap::kBandCount - 1, toneBand + 1); ++b)
        maxNearTone = std::max(maxNearTone, db[static_cast<size_t>(b)]);
    // A 0.5 amplitude sine is about -6 dBFS; allow Hann leakage / band power averaging.
    REQUIRE(maxNearTone > -18.0f);
    REQUIRE(maxNearTone < 0.5f);
    const int farBand = bandForFreq(9000.0f);
    REQUIRE(db[static_cast<size_t>(farBand)] < -55.0f);

    // Digital silence publishes the floor and keeps the serial moving.
    tap.pushSilence(8192);
    REQUIRE(tap.latest(db, &serial));
    for (float level : db) REQUIRE(level <= -100.0f);
}
