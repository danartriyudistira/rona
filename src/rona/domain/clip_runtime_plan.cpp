#include "rona/domain/clip_runtime_plan.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace rona::core {
namespace {

std::string lowerExt(const std::string& path) {
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return {};
    std::string ext = path.substr(dot + 1);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

bool isAudioAssetPath(const std::string& path) {
    static const char* kAudioExts[] = {"wav", "mp3", "flac", "ogg", "aiff", "aif",
                                       "m4a", "aac", "opus", "wma"};
    const std::string ext = lowerExt(path);
    return std::any_of(std::begin(kAudioExts), std::end(kAudioExts),
                       [&](const char* e) { return ext == e; });
}

} // namespace

ClipRuntimePlan compileClipRuntimePlan(const Composition& composition, const Clip& clip) {
    ClipRuntimePlan plan;
    plan.clipId = clip.id;
    const std::string sourceId = clip.source.value("id", std::string());
    const bool pureMidi = isPureMidiClipSource(clip.source);

    MidiClipData midi = clip.midi_clip;
    if (midi.notes.empty() && clip.clip_graph) {
        MidiClipData extracted;
        if (clipGraphMidiData(clip, extracted)) midi = std::move(extracted);
    }
    plan.hasMidi = pureMidi || !midi.notes.empty();
    if (plan.hasMidi)
        plan.midiLengthBeats = midi.length_beats > 0.0f ? midi.length_beats : 4.0f;

    // File-backed audio lanes from the ClipGraph compiler / legacy mirror.
    std::vector<ClipGraphAudioLane> lanes;
    if (clipHasSplitMediaGraph(clip))
        clipGraphAudioLanes(clip, composition.bpm, lanes, true);
    for (const ClipGraphAudioLane& lane : lanes)
        if (!lane.lane.asset.path.empty()) plan.audioAssets.push_back(lane.lane.asset.path);
    if (plan.audioAssets.empty()) {
        const std::string legacyAudio = clipPlaybackAudioFile(clip);
        if (!legacyAudio.empty()) plan.audioAssets.push_back(legacyAudio);
    }
    plan.previewAudioAsset = plan.audioAssets.empty() ? std::string() : plan.audioAssets.front();
    // A candidate audio asset is enough to request waveform peaks; AudioEngine reports an
    // empty envelope for silent (video-only) files.
    plan.hasAudio = !plan.previewAudioAsset.empty() && !pureMidi;
    const bool graphAudioLanes = !lanes.empty();
    const bool graphVisual = clipHasSplitMediaGraph(clip) && clipGraphUsesNodeVisuals(clip);

    // Visual capability / assets.
    std::string mediaPath = clipEngineVideoFile(clip);
    if (mediaPath.empty()) mediaPath = clipSourceMediaFile(clip);
    if (clipHasSplitMediaGraph(clip))
        plan.hasVisual = clipEngineHasVideoLane(clip) || graphVisual;
    else if (clip.clip_graph && clipGraphUsesNodeVisuals(clip))
        plan.hasVisual = true;
    else if (pureMidi)
        plan.hasVisual = false;
    else if (!mediaPath.empty())
        plan.hasVisual = !isAudioAssetPath(mediaPath) || sourceId == "rona_media";
    else if (sourceId == "rona_nodes" || sourceId == "ffmpeg_source" ||
             sourceId == "vlc_source" || sourceId == "image_source" ||
             clip.media_secs.value_or(0.0) > 0.0)
        plan.hasVisual = true;
    else
        plan.hasVisual = true; // generators / stills / interactive sources
    if (!mediaPath.empty() && plan.hasVisual) plan.videoAssets.push_back(mediaPath);
    if (plan.hasVisual && !plan.hasAudio && !plan.hasMidi && !mediaPath.empty() &&
        !isAudioAssetPath(mediaPath)) {
        // Video may carry audio: use its media path as waveform candidate too.
        plan.previewAudioAsset = mediaPath;
        plan.audioAssets.push_back(mediaPath);
        plan.hasAudio = true;
    }

    plan.timelineDriven = clipHasSplitMediaGraph(clip) || clip.clip_graph.has_value();
    if (plan.timelineDriven)
        plan.timelineDriven = !clipGraphTimelineLinks(clip).empty();

    plan.loopable = true;

    // Lane contract. Provider keys are the extension seam for engine/nodes; the compiler is
    // the only place that translates legacy clip/ClipGraph details into these keys.
    if (plan.hasVisual) {
        std::string provider = "generic.visual";
        if (graphVisual || sourceId == "rona_nodes")
            provider = "graph.visual";
        else if (!plan.videoAssets.empty())
            provider = "media.video";
        else if (clipHasSplitMediaGraph(clip) && clipEngineHasVideoLane(clip))
            provider = "media.video";
        plan.lanes.push_back(ClipLaneSpec{"visual", provider, "visual"});
    }
    for (size_t i = 0; i < plan.audioAssets.size(); ++i) {
        plan.lanes.push_back(ClipLaneSpec{"audio." + std::to_string(i),
                                          graphAudioLanes ? "graph.audio" : "media.audio",
                                          "audio"});
    }
    if (plan.hasMidi)
        plan.lanes.push_back(ClipLaneSpec{"midi", "midi.clip", "midi"});

    if (plan.hasMidi && plan.midiLengthBeats > 0.0f) {
        plan.durationTicks = timelineBeatToTicks(plan.midiLengthBeats);
        plan.durationSeconds =
            timelineTicksToSeconds(plan.durationTicks, composition.bpm);
    } else {
        const double seconds = clip.media_secs.value_or(clip.duration.value_or(0.0));
        plan.durationSeconds = std::max(0.0, seconds);
        if (seconds > 0.0 && composition.bpm > 1.0f)
            plan.durationTicks =
                timelineBeatToTicks(seconds * static_cast<double>(composition.bpm) / 60.0);
        if (plan.durationTicks <= 0)
            plan.durationTicks = timelineBeatToTicks(8.0);
    }
    return plan;
}

bool clipPlanIsMidiOnly(const ClipRuntimePlan& plan) {
    return plan.hasMidi && !plan.hasVisual && !plan.hasAudio;
}

bool clipPlanIsAudioOnly(const ClipRuntimePlan& plan) {
    return plan.hasAudio && !plan.hasVisual && !plan.hasMidi;
}

ClipPreviewKind clipPlanPreviewKind(const ClipRuntimePlan& plan) {
    if (clipPlanIsMidiOnly(plan)) return ClipPreviewKind::Midi;
    if (clipPlanIsAudioOnly(plan)) return ClipPreviewKind::Audio;
    if (plan.hasVisual)
        return plan.videoAssets.empty() ? ClipPreviewKind::Generator
                                        : ClipPreviewKind::Video;
    if (plan.hasMidi) return ClipPreviewKind::Midi;
    if (plan.hasAudio) return ClipPreviewKind::Audio;
    return ClipPreviewKind::Placeholder;
}

} // namespace rona::core
